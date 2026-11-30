"
Mutual exclusion between native threads.

Semaphore already does this correctly -- primitives 85 and 86 are atomic,
and Phase H made the test-then-add in wait a single critical section, which
is the bug that made a signal landing at the wrong moment vanish.  So this
class is not new mechanism.  It is the two things a bare Semaphore gets
wrong when a human uses it.

The first is that a critical block which does not finish keeps the lock for
ever.  A non-local return out of it, or an exception through it, leaves
excessSignals at zero and every other worker waiting on nothing.  So the
release is in an ensure: and cannot be skipped, which is why this class
could not be written before exceptions existed.

The second is re-entry.  A Semaphore has no idea who holds it, so a process
that takes the same one twice waits for itself, for ever, with no
diagnostic -- the single most common way to deadlock a Smalltalk image.
The owner is recorded here, so that case is DETECTED and raises an error
naming it.  It is not made to work: a recursive mutex is a different
promise, and one that hides the design mistake rather than reporting it.

The nil check in acquire is not defensive noise.  Processor activeProcess
answers nil wherever no Process has been nominated -- during the bootstrap,
and in any worker running a method that was not entered through the
scheduler -- and `owner == me' with both of them nil reads as re-entry.  A
free Mutex then refuses its very FIRST acquire, reporting a deadlock that
cannot exist.  The gate found it on the first native-thread run.

A non-blocking tryCritical: belongs here and is deliberately absent.  It
needs a wait that can fail, and there is no primitive for one; writing it
in Smalltalk means testing excessSignals and then decrementing it, which is
the exact test-then-act race Phase H removed from Semaphore>>wait.  It
waits for VM support rather than for a plausible-looking version of it.
"
Class {
	#name : 'Mutex',
	#superclass : 'Object',
	#instVars : [ 'semaphore', 'owner' ],
	#category : 'Concurrency'
}

{ #category : 'initialization' }
Mutex >> initialize [
	semaphore := Semaphore forMutualExclusion.
	owner := nil
]

{ #category : 'accessing' }
Mutex >> owner [
	"The process holding this, or nil.  For diagnostics; by the time the
	 answer is read it may already be stale, which is in the nature of the
	 question."
	^owner
]

{ #category : 'accessing' }
Mutex >> isHeld [
	^owner notNil
]

{ #category : 'evaluating' }
Mutex >> critical: aBlock [
	"Evaluate aBlock with this held, and answer what it answers.  The
	 release happens however aBlock leaves -- normally, by non-local
	 return, or through a signalled exception -- and only if this process
	 got the lock.

	 The wait is INSIDE the protected block, and the ensure: block asks
	 the owner field rather than assuming.  It was `self acquire. ^aBlock
	 ensure: [self release]', and a process terminated after its wait had
	 returned but before ensure: was entered held the lock with no unwind
	 block to give it back: forty processes looping on one Mutex, one
	 terminated every 5 ms, left it locked for ever seven runs in seven
	 (Bugs5 OM-5).  With the wait inside, a process stopped anywhere
	 between entering the block and recording itself in owner is covered:
	 before the wait or taken out of it, owner is not this process and
	 nothing is released; after it, Process>>terminate records the owner
	 that waitFor: had not yet written (see noteOwner:stoppedIn:waiting:).

	 The re-entry check stays outside, where an error it raises unwinds
	 through nothing of ours: inside, its unwind would release the lock
	 the OUTER critical: holds.

	 And a process ending another is the other process here, for as long
	 as it runs that process's cleanup (Bugs10 KERNB-8), as it is in
	 Monitor>>critical: (Bugs09 KERNB-4).  terminate takes its victim's
	 stack and runs the victim's ensure: blocks on itself, so a cleanup
	 that took the Mutex the victim holds asked `owner == Processor
	 activeProcess', found the terminator, and queued for the victim's
	 own lock, which only the next unwind block out of the stack being
	 unwound would have released: terminate never returned, the rest of
	 the cleanup never ran, and the Mutex stayed held by a process that
	 had ended -- the silent deadlock this class exists to turn into an
	 error.  The same cleanup run by the victim itself, unwound by an
	 exception of its own, got the error.  So it gets it here too, and
	 the critical: outside, whose ensure: the unwind runs next, lets go.
	 The owner is read once: another process can release between two
	 reads."
	| me holder |
	me := Processor activeProcess.
	holder := owner.
	(me notNil and: [holder notNil
		and: [holder == me or: [holder isBeingUnwoundByActiveProcess]]]) ifTrue: [
			^Error new signal: 'Mutex is already held by this process'].
	^[self waitFor: me.
	  aBlock value]
		ensure: [owner == me ifTrue: [self release]]
]

{ #category : 'locking' }
Mutex >> acquire [
	"Take this, waiting if another process holds it.

	 Public because Monitor has to release and retake the lock around a
	 wait, which critical: alone cannot express.  Anything that calls this
	 owes a release on every path out, which is what critical: exists to
	 guarantee -- prefer it.

	 Re-entry is refused as critical: refuses it, a terminator running
	 the holder's cleanup included (Bugs10 KERNB-8)."
	| me holder |
	me := Processor activeProcess.
	holder := owner.
	(me notNil and: [holder notNil
		and: [holder == me or: [holder isBeingUnwoundByActiveProcess]]]) ifTrue: [
			^Error new signal: 'Mutex is already held by this process'].
	self waitFor: me
]

{ #category : 'private' }
Mutex >> waitFor: aProcess [
	"Wait for the semaphore and record aProcess as the owner, and nothing
	 else -- the shape is the point.

	 A process can be stopped at any bytecode, so there is a moment, after
	 the wait has handed it the lock and before owner says so, when it
	 holds the lock and nothing records it.  In a method of its own that
	 moment is recognisable from outside: the top context is this method,
	 stopped after its send of wait, and the process was not taken off the
	 semaphore.  noteOwner:stoppedIn:waiting: is the outside that looks."
	semaphore wait.
	owner := aProcess
]

{ #category : 'private' }
Mutex >> noteOwner: aProcess stoppedIn: aContext waiting: wasWaiting [
	"aProcess has been stopped, with aContext on top, by a terminate or a
	 signalException: that is about to unwind it.  If it was stopped in
	 waitFor: after its wait had returned, it holds this and owner does not
	 yet say so: record it, so that the ensure: in critical: gives it back.

	 wasWaiting is whether the stop took it OFF the semaphore -- then the
	 wait never completed, the pc is past the send all the same, and the
	 lock belongs to somebody else."
	wasWaiting ifTrue: [^self].
	aContext method == (Mutex compiledMethodAt: #waitFor:) ifFalse: [^self].
	aContext isPastFirstSend ifTrue: [owner := aProcess]
]

{ #category : 'locking' }
Mutex >> release [
	"Give this up.  Answers the receiver.

	 Two sends, and a process can be stopped between them: with owner
	 already nil and the signal not yet sent, nothing that unwinds the
	 process afterwards sees a lock to give back -- critical:'s ensure:
	 asks `owner == me' -- and the semaphore stays at zero for ever
	 (Bugs6 FIXES-2, found through Monitor>>waitForChange, which sends
	 this outside any unwind block).  Process>>terminate and
	 >>signalException: now let a process finish the section or the
	 unwind block it is running in, which covers every release the
	 library sends; this shape covers a release sent from anywhere, by
	 making the signal an unwind action of the store: stopped before the
	 store, owner still says who holds it; stopped after, the ensure:
	 frame is on the stack and whoever unwinds the process signals.

	 And the signal asks whether the store was made (Bugs10 SIDE-6).
	 ensure: makes two sends of its own, `self value' and `thisContext
	 runUnwindBlock', and the VM raises OutOfMemory or RecursionDepth
	 Exceeded in place of a send: refused at `self value', the block that
	 clears owner never ran, the frame was armed all the same, and the
	 unwind signalled -- a Mutex whose owner still named its holder with
	 its semaphore free, at one depth in seventy-one of a sweep under a
	 ceiling of 300 (`m acquire.  m release' at the bottom of a
	 recursion), so that the next process in ran beside the holder and
	 the holder's next critical: raised `already held'.  Signalled only
	 once owner is nil, a release cut short before its store leaves the
	 Mutex as it was, held and saying so.  The other send, which left
	 owner nil with the signal still to come until the error's unwind,
	 the VM no longer refuses (put_off_frame in src/interp/
	 interp.c).  owner is written only by the holder, and by a waiter
	 once this signal has let it in, so what the unwind block reads is
	 this release's own store or nothing."
	[owner := nil] ensure: [owner == nil ifTrue: [semaphore signal]]
]

{ #category : 'locking' }
Mutex >> releaseIfHeldByActiveProcess [
	"Give this up if the process asking holds it, and answer whether it
	 did.  For a process about to stop and wait for the person at the
	 screen inside a critical: of mine, which a stopped process never
	 leaves (Bugs10 SIDE-97; LibraryLocks class>>releaseHeldBeforeWaiting).

	 The critical: it stopped in is left by an unwind if the process is
	 abandoned, and its ensure: asks `owner == me' before it releases, so
	 nothing is given back twice or from under the process that took this
	 next.  `owner == me' is exact for the asker: only the holder can find
	 itself there."
	| me |
	me := Processor activeProcess.
	(me notNil and: [owner == me]) ifFalse: [^false].
	self release.
	^true
]

{ #category : 'printing' }
Mutex >> printOn: aStream [
	aStream nextPutAll: 'a Mutex('.
	aStream nextPutAll: (owner isNil ifTrue: ['free'] ifFalse: ['held']).
	aStream nextPut: $)
]


{ #category : 'printing' }
Mutex >> storeOn: aStream [
	"`(Mutex new)': a free Mutex, whatever state I am in.

	 Object>>storeOn: wrote my Semaphore and my owner.  The Semaphore's
	 storeString dropped its signal (Bugs08 KERNA-19, mended in
	 Semaphore>>storeOn:), so every stored Mutex read back held by nobody
	 and the first critical: on it waited for ever; and a held one wrote
	 its owner, a Process, whose storeString is its whole stack and did
	 not finish.  Who holds a lock is a fact about a running process, not
	 something an expression can make again: the copy a reader gets is a
	 lock of its own, as JSONObject>>postCopy gives a copy a new Mutex.
	 So every object holding one -- a JSONObject, a JSONArray, a
	 connection, a cache -- stores into one that can be entered."
	aStream nextPutAll: '(Mutex new)'
]
