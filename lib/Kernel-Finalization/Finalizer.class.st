"
The process that tells an ephemeron its key has died.

An ephemeron -- a class declared `#type : 'ephemeron'' in a Tonel header --
holds its first named field weakly and everything else strongly for exactly
as long as that first field is reachable some other way.  The collector
works that out; the fixed point is in om_mt.c and it has been right for a
while.  What was missing is the sentence at the end of it.

Pharo's WeakKeyDictionary keeps a WeakKeyAssociation per entry, and the
association remembers the dictionary.  When the key goes, the ONLY thing
that can take the entry out of the dictionary is the association, in
Smalltalk, sending `container removeKey: key'.  A collector cannot do that:
it runs with every worker parked, and there is no process to run a send in.
So a WeakKeyDictionary kept every entry it had ever been given, for ever --
the keys were correctly reclaimed and the dictionary was never told, which
is a leak sitting on top of a correct collector (Bugs4 MEM-2).

So the collector queues each such ephemeron in C and signals MournSemaphore,
and this process wakes at userInterruptPriority, takes them one at a time
and sends each one #mourn.  The queue holds what is in it alive -- the
ephemeron AND its key, which is the reason the message can say which entry
to remove -- until the send has been made.  The collection AFTER that finds
nothing holding either and reclaims both, so an entry costs one extra cycle
and not two.

Why a process rather than a drain at the end of garbageCollect: #mourn is
arbitrary Smalltalk written by whoever declared the ephemeron.  It allocates
(removeKey: rehashes), it can raise, and it can take as long as it likes.
None of that can happen inside a collection, and none of it should happen on
whichever process happened to allocate the object that triggered one.

Where the semaphore lives is worth one paragraph, because it is the one
thing about this that an image file does not carry.  The collector holds the
Semaphore in C, counted for as long as it is registered, told to it by
primNextMournedObjectSignalling:, and the image format stores objects and not
the VM's variables -- so an image
written by -bootstrap comes back with the process still on the ready list,
which runs a drain and re-arms it before anything else happens, while an image
snapshotted from a LIVE run comes back with the process asleep and the VM with
nowhere to signal.  The debt is kept rather than dropped, so the first drain
from anywhere re-arms it and delivers whatever piled up; `Finalizer restart' is
that drain, and SystemDictionary>>snapshotAs:thenQuit: signals the process once
in the run that resumes, which sends it round to one (Bugs5 OM-9).  The delay timer has the same shape of hole for the same reason --
primitive 136's outstanding request is C state too -- and it is what
SystemDictionary>>install was for in 1983.

WeakArray, WeakSet and WeakValueDictionary need nothing here and are the
reason it took an audit to notice this was missing.  They are `#type :
'weak'': the collector nils the dead slot in place and the collection is
correct the instant the sweep ends, with nobody to tell.  An ephemeron is
the case where nilling a slot is not enough, because the object that has to
change is not the one holding the reference.

And an object a #mourn changes can ask to be told when the drain is over,
which is how a WeakKeyDictionary takes out every entry one collection
killed in one pass instead of one at a time (afterMourning:, Bugs07
FIXES-2).  Each removal on its own walked the rest of its cluster with the
owner's writes waiting on the lock; thirty thousand of them at once, in a
table whose clusters had grown thousands long, stalled the owner for
minutes.

And somebody else's code cannot end the process (Bugs10 SIDE-102).  A
#mourn, a #finalize and a weak key's hash all run on it, and the guards
take every failure, but on the desktop a halt or a notify: in one of them
opens a notifier on this process and stops it there: nothing was mourned
anywhere while the notifier was open, and closing it terminated the
process, after which nothing was mourned for the rest of the run.  A
finalization process about to stop to wait for the person hands its work
to a new one first (handOverBeforeWaiting), and one that ends while it is
still the finalization process -- terminated from outside, or by code of
somebody's that terminates the active process -- is replaced as it ends
(workerEnded:).  restart is the one way to end it, and it starts the next.

Nor can it keep the process waiting for the person (Bugs10 SIDE-104).  A
#finalize or a #mourn that asks something -- confirm:, FillInTheBlank's
request:, a menu, a wait for a click -- runs the question's control loop
on this process, and nothing was finalized or mourned anywhere until the
person answered, which is a wait and not a stop, so the hand-over above
was never asked for.  Every wait for the person hands the work on as it
begins, through the same handOverBeforeWaiting.
"
Class {
	#name : 'Finalizer',
	#superclass : 'Object',
	#classVars : [ 'FinishLock', 'MournSemaphore', 'RestartLock', 'Unfinished', 'Worker' ],
	#category : 'Kernel-Finalization'
}

{ #category : 'instance creation' }
Finalizer class >> new [
	"There is nothing to make.  One queue, one process, both class-side.

	 Written out rather than inherited because the loader synthesizes
	 `new ^super new initialize' for any class that inherits #initialize
	 and defines no new of its own, and a class whose only initialize is
	 the class initializer below would get one that means something else."
	^self error: 'Finalizer is not instantiated; the finalization process is class-side'
]

{ #category : 'class initialization' }
Finalizer class >> initialize [
	"Called by the bootstrap, and safe to call again from a Workspace."
	MournSemaphore isNil ifTrue: [MournSemaphore := Semaphore new].
	RestartLock isNil ifTrue: [RestartLock := Mutex new].
	FinishLock isNil ifTrue: [FinishLock := Mutex new].
	Unfinished isNil ifTrue: [Unfinished := IdentitySet new].
	self restart
]

{ #category : 'accessing' }
Finalizer class >> mournSemaphore [
	"The Semaphore the collector signals.  For tests, which have to be able
	 to run a drain themselves rather than wait on a process."
	^MournSemaphore
]

{ #category : 'accessing' }
Finalizer class >> process [
	"The finalization process, or nil before initialize has run."
	^Worker
]

{ #category : 'private' }
Finalizer class >> restart [
	"Fork the process, replacing any earlier one.

	 At userInterruptPriority, above anything a user writes and below the
	 timer and the I/O processes, which is Pharo's choice and for the same
	 reason: mourning is the tail of a collection and every process in the
	 image is waiting on the memory it releases, so it should not queue
	 behind ordinary work -- and it is Smalltalk of unknown cost, so it
	 must not sit above the clock.

	 Under a lock, and the old process terminated AFTER the new one is
	 stored: eight workers restarting at once each terminated whichever
	 process Worker held when they read it and each forked a new one, so
	 only the last store survived and the others went on draining (Bugs6
	 KERNB-9).  One queue, one process, as the class comment says."
	| old |
	RestartLock isNil ifTrue: [RestartLock := Mutex new].
	RestartLock critical: [
		old := Worker.
		self startWorker.
		old isNil ifFalse: [old terminate]]
]

{ #category : 'private' }
Finalizer class >> startWorker [
	"Make a new finalization process the one, and start it.  Sent with
	 RestartLock held.

	 The process goes round its loop for as long as it is the one, and no
	 longer: one that has handed its work on (handOverBeforeWaiting) and
	 is let go by the person finishes the drain it was in and ends,
	 instead of becoming a second process waiting on MournSemaphore and
	 taking signals meant for the first.  It looks before it waits, not
	 only after, so that it never takes one.  So the process is stored
	 before it runs: forked at userInterruptPriority from anything below
	 it, it would run its first test before forkAt: had answered, find
	 Worker still the old one, and end.

	 And a process that ends while it is still the one -- terminated from
	 outside, or by a #mourn or #finalize of somebody's that terminates
	 the active process -- is replaced as it ends (workerEnded:), so that
	 a running image is never left without one (Bugs10 SIDE-102).  Its
	 ensure:
	 runs on whoever terminates it, which is restart itself when restart
	 does, with Worker already the new one."
	| process |
	process := [[[Worker == process] whileTrue: [
				self drain.
				Worker == process ifTrue: [MournSemaphore wait]]]
			ensure: [self workerEnded: process]] newProcess.
	process priority: Processor userInterruptPriority.
	Worker := process.
	process resume
]

{ #category : 'private' }
Finalizer class >> workerEnded: aProcess [
	"aProcess, a finalization process, has ended or is being ended.  If
	 it was still the one, start another in its place (Bugs10 SIDE-102;
	 see startWorker).

	 Worker is looked at before RestartLock is taken, because restart
	 terminates the process it replaces with the lock held, and this then
	 runs on restart's own process, inside the lock, which a Mutex refuses
	 as a re-entry -- by then Worker is the new process and the lock is
	 never asked for.  Looked at again under the lock, so that two ends
	 seen at once start one process."
	Worker == aProcess ifFalse: [^self].
	RestartLock critical: [
		Worker == aProcess ifTrue: [self startWorker]]
]

{ #category : 'private' }
Finalizer class >> handOverBeforeWaiting [
	"If the active process is the finalization process, make a new one
	 the finalization process, and answer whether it was.  Sent by a
	 process about to stop and wait for the person -- in a notifier for a
	 halt, a notify:, an error nobody handled or the interrupt key, or in
	 primitiveError: -- through LibraryLocks class>>releaseHeldBeforeWaiting,
	 which every one of those sends before it stops.

	 Bugs10 SIDE-102.  A #mourn, a #finalize and a weak key's hash are
	 somebody else's code run on this process, and the guards in
	 drainSignalling: and finishMourning take every failure, but a halt is
	 not a failure: on the desktop it opens a notifier on the process
	 that ran it and stops it there, and so does notify:.  A halt in the
	 hash of a weak dictionary's key, met by the rebuild at the end of a
	 drain, stopped the finalization process in its notifier: nothing was
	 mourned anywhere while the notifier was open, and closing it
	 terminated the process, after which nothing was mourned again for
	 the rest of the run -- every weak dictionary in the image kept its
	 dead entries and every registered finalizer went untold.

	 So the stopping process stops being the finalization process before
	 its notifier is built, and a new one takes up the work: the drain
	 left half done, since the queue is the VM's and the dictionaries
	 waiting for finishMourning are in the shared set, and every drain
	 after it.  The stopped one is somebody's halt from then on, like any
	 other process in a notifier.  Closed, it ends, and nothing else does;
	 proceeded, it finishes the #mourn or the rebuild it stopped in, and
	 the rest of its drain beside the new process, as two drains run
	 beside each other already, and then ends instead of going round the
	 loop again.  The one dictionary whose rebuild a closed notifier
	 abandons keeps its dead entries until another of its keys dies and
	 it is rebuilt again: put back at once, it would be rebuilt at once,
	 and a hash that halts every time would open the next notifier as
	 the last one closed.

	 And sent by every wait for the person as it begins (Bugs10
	 SIDE-104): Controller>>startUp, which confirm: and FillInTheBlank's
	 request: come to, PopUpMenu's startUps, Sensor waitButton and
	 waitNoButton, and the places Rectangle and BitEditor have the person
	 click.  A #finalize or a #mourn that asked confirm: on the desktop
	 held the finalization process in the question's control loop, and
	 nothing was finalized or mourned anywhere until the person answered
	 -- for as long as the dialog stood under some other window, or
	 nobody was at the screen.  That is a wait, not a stop: no notifier
	 opens and nothing above was sent.  The waiting process goes on as a
	 proceeded one does: answered, it finishes its #finalize and the rest
	 of its drain beside the new process, and ends.  The library's locks
	 are not given back across a wait, as they are before a stop
	 (LibraryLocks class>>releaseHeldBeforeWaiting says why), so a
	 question asked from inside a weak key's hash or = in an at:put:
	 still holds the weak dictionaries' writers, the new finalization
	 process among them, until it is answered.  For any other process
	 this is one comparison and nothing changes."
	| me |
	me := Processor activeProcess.
	(me notNil and: [Worker == me]) ifFalse: [^false].
	RestartLock critical: [
		Worker == me ifTrue: [self startWorker]].
	^true
]

{ #category : 'private' }
Finalizer class >> drain [
	"Send #mourn to everything the collector has queued, and answer how
	 many there were.

	 The semaphore goes with every request, because the two facts belong to
	 the same process: the VM cannot signal before it has been told where,
	 and this is the only place that knows.  Answering nil is what ends the
	 loop; a signal that arrives between that nil and the wait is not lost,
	 since a Semaphore counts its excess signals."
	^self drainSignalling: MournSemaphore
]

{ #category : 'private' }
Finalizer class >> drainSignalling: aSemaphoreOrNil [
	"As drain, but arming the collector to signal aSemaphoreOrNil rather
	 than the one this class waits on.  The VM keeps the Semaphore alive
	 until the next registration replaces it, so the caller need not
	 (Bugs07 OM-3): an entry freed while the collector still named it was
	 reused, and the next Semaphore allocated there took its signals.

	 nil disarms it: the collector queues as before and wakes nobody, so
	 the only thing that will ever mourn is whoever calls this again.  That
	 is what a caller driving the queue itself wants -- tests/unit's image
	 harness runs its doIts on a bare context with no Process behind it, so
	 a preemption there has nowhere to park what it interrupted, and a
	 finalization process waking in the middle of one takes the run with
	 it.  The process above never passes nil."
	| each count |
	count := 0.
	[each := self primNextMournedObjectSignalling: aSemaphoreOrNil.
	 each isNil] whileFalse: [
		count := count + 1.
		"An error in one #mourn must not end the process.  It would stop
		 finalization for the rest of the run, and the next symptom would
		 be a dictionary that grows without bound -- a very long way from
		 the method that raised.  Said on stderr, because a headless image
		 has no Transcript to draw on.  Any failure, a failed assertion's
		 TestFailure as well as an Error: it is an Exception and not an
		 Error, and went past `on: Error do:' to its default action, which
		 unwinds and can end this process as an unhandled Error does
		 (Bugs10 KERNB-13, termination guard)."
		[each mourn]
			on: AnyFailure
			do: [:e |
				self reportOnStandardError:
					'st2026: ', e class name, ' mourning ',
					each class name, ': ',
					(e messageText ifNil: ['<no message>'])]].
	self finishMourning.
	^count
]

{ #category : 'mourning' }
Finalizer class >> afterMourning: anObject [
	"Send anObject #finishMourning once the drain that is running has sent
	 its last #mourn -- once, however many of its #mourns ask.

	 For a #mourn whose work is cheaper done for the whole of a collection
	 at once: a weak dictionary marks each dead entry as it is mourned and
	 rebuilds its table once, when told, rather than closing a gap in the
	 table per entry (Bugs07 FIXES-2).  Any drain that ends after this
	 sends it -- this one, or another running beside it -- so nothing
	 asked for is left waiting for a collection that may never come."
	FinishLock critical: [Unfinished add: anObject]
]

{ #category : 'private' }
Finalizer class >> finishMourning [
	"Send #finishMourning to everything afterMourning: was given since the
	 last time.  Each is taken out of the set under the lock and sent to
	 outside it, so that a #mourn on another drain is never kept waiting
	 by a rebuild; an error in one is said as an error in a #mourn is,
	 and the rest are still told.

	 Taken one at a time, and not the whole set at once, so that a
	 process stopped in one of them -- a halt in a weak key's hash, in a
	 notifier, its work handed to a new process (handOverBeforeWaiting)
	 -- holds only that one: the new process's first drain finishes the
	 rest, where they were in a set only the stopped process could reach,
	 and a closed notifier left every one of them with its dead entries
	 (Bugs10 SIDE-102)."
	| each |
	[each := FinishLock critical: [
		Unfinished isEmpty
			ifTrue: [nil]
			ifFalse: [Unfinished remove: Unfinished anyOne]].
	 each isNil] whileFalse: [
		[each finishMourning]
			on: AnyFailure
			do: [:e |
				self reportOnStandardError:
					'st2026: ', e class name, ' finishing the mourning of ',
					each class name, ': ',
					(e messageText ifNil: ['<no message>'])]]
]

{ #category : 'private' }
Finalizer class >> primNextMournedObjectSignalling: aSemaphore [
	"Answer the oldest ephemeron the collector has queued for #mourn, or
	 nil when there is none, and remember aSemaphore as the one to signal
	 when it queues another.

	 Answers nil when the primitive is absent, which is a VM with no
	 ephemerons in it and therefore nothing that could ever be queued."
	<primitive: 236>
	^nil
]
