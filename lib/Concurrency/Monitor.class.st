"
Mutual exclusion with a condition to wait on.

A Mutex answers ''nobody else is in here''.  A Monitor answers the question
that always follows: ''and I cannot go on until something changes''.  A
consumer holding the lock over an empty queue must release it -- otherwise
no producer could ever fill it -- and take it back once told, and those two
have to be arranged so that a notification cannot land in the gap between
them and be lost.

That gap is the whole difficulty, and it is why this is a class rather than
an idiom.  waitForChange puts this process on the waiters list BEFORE it
releases the lock, so a signaller arriving immediately afterwards finds it
there.  And because each waiter waits on its own Semaphore, a signal that
arrives even before the wait begins is not lost either -- it is counted,
and the wait returns at once.  There is no ordering of the two that drops
a wakeup.

waitUntil: re-tests in a loop rather than trusting one wakeup.  A woken
waiter is not promised that what it waited for is still true, because
another worker may have taken it in between; on eight cores that is not a
corner case but the ordinary outcome of two consumers and one item.

Reentrant, which a Mutex deliberately is not.  A Monitor is the lock a
class puts round its whole protocol, and a method of that protocol that
sends another is the ordinary case, not the mistake Mutex refuses to hide;
doc/CONCURRENCY.md and the manual promised it and the class did not keep
the promise -- `m critical: [m critical: [...]]' raised 'Mutex is already
held' (Bugs3 B60).  So the owner and a depth are kept here, above the
Mutex: a process that already holds the monitor goes straight in, one
deeper, and lets go only when the outermost critical: does.  waitForChange
has to give up the WHOLE depth, or a waiter two levels in would sleep with
the monitor still held and nothing could ever change; it remembers the
depth and puts it back once it has the monitor again.

Thread-safe by the shape of the test rather than by another lock: `owner'
is written only by the process that holds the mutex, so a process that
reads its own identity there is the holder and nothing can have changed
that between the read and the increment; a process that reads anything
else takes the mutex, which orders it after the last release.  The nil
guard is the one Mutex>>acquire explains: Processor activeProcess answers
nil where no Process is nominated -- the bootstrap -- and nil == nil would
read as re-entry into a free monitor.
"
Class {
	#name : 'Monitor',
	#superclass : 'Object',
	#instVars : [ 'mutex', 'waiters', 'owner', 'depth' ],
	#category : 'Concurrency'
}

{ #category : 'initialization' }
Monitor >> initialize [
	mutex := Mutex new.
	waiters := OrderedCollection new.
	owner := nil.
	depth := 0
]

{ #category : 'evaluating' }
Monitor >> critical: aBlock [
	"Evaluate aBlock holding the monitor.  Reentrant: from inside
	 critical: this goes one level deeper and lets go when that level
	 does; the monitor is released when the outermost block ends, however
	 it ends.

	 The outermost level is Mutex>>critical:, and its ensure: releases the
	 mutex only if this process holds it, which is the whole of Bugs5
	 OM-6.  It was `mutex acquire ... ensure: [mutex release]', and
	 waitForChange gives the mutex up in the middle: a process terminated
	 while it waited -- or unwound by a timeout -- released a second time
	 a mutex it no longer held, and the semaphore under it counted 2 from
	 then on.  Killing one consumer blocked in SharedQueue>>next let two
	 processes into the queue at once for the rest of the image's life.
	 Mutex>>critical: also closes the window between taking the mutex and
	 entering the ensure: (OM-5).

	 For the same reason the inner ensure: clears owner and depth only if
	 they are still this process's: a waiter unwound out of waitForChange
	 must not wipe the record of whoever holds the monitor now.

	 And a process ending another is the other process here, for as long
	 as it runs that process's cleanup (Bugs09 KERNB-4).  terminate of a
	 process waiting inside critical: takes its stack and runs its ensure:
	 blocks on the terminator, and a block that took the same monitor
	 again -- the reason to have a reentrant monitor rather than a Mutex
	 is that cleanup need not know whether the lock is held -- was taken
	 for a second process and queued for the victim's own lock, which only
	 the next unwind block out would have released: terminate never
	 returned, the cleanup never ran, and the monitor stayed locked.  So
	 an owner whose stack the active process is unwinding counts as the
	 active process; see isUnwinding:.

	 And owner and depth are written inside the block the ensure:
	 protects, never before it is entered (Bugs10 SIDE-2).  They were
	 written first -- `owner := me.  depth := 1.  aBlock ensure: [...]',
	 and `depth := depth + 1.  ^aBlock ensure: [...]' for re-entry -- and
	 between the stores and the ensure: frame are two sends' worth of
	 room for an error: the unwind block's closure, an allocation, and the
	 send of ensure:, an activation.  The VM raises OutOfMemory and
	 RecursionDepthExceeded in place of either, and the error unwound
	 through Mutex>>critical:, which let the mutex go, and past nothing
	 that cleared owner: a recursion that reached the depth ceiling at a
	 critical: left the monitor with its owner set to a process that was
	 no longer inside -- at one depth of the seventy-one from 230 to 300
	 under a ceiling of 300, and at one of ninety-one around a ceiling of
	 2000.  That process's next critical: took the re-entry branch and
	 ran its block without the mutex, beside whoever else took it; its
	 signal and waitForChange were let through from outside the monitor.
	 Now the ensure: is entered first and asks, as Mutex>>critical: asks
	 `owner == me', whether this entry made the stores: owner == me for
	 the first entry, as before, and `raised' for a re-entry, set once
	 the depth is raised -- an error at the send of ensure: has made no
	 store and leaves nothing to take back.  A stop that lands between the
	 raise and `raised := true', two stores with no send between, leaves
	 the depth one high until the outermost critical: puts it to 0, and
	 depth decides nothing but what waitForChange gives up and puts back.
	 The entry test, and so Bugs09 KERNB-4's terminator and Bugs10
	 KERNB-8's, are as they were.

	 And a process that holds the mutex is inside, whether or not owner
	 says so yet (Bugs10 SIDE-17).  Between Mutex>>waitFor:, which hands
	 this process the mutex, and the store of owner are the activation of
	 the block below, its two closures, the send of ensure: and ensure:'s
	 `self value' -- four allocations and activations, at any of which the
	 VM raises OutOfMemory or RecursionDepthExceeded in place of the send.
	 A handler runs before anything unwinds, on top of that stack, so a
	 handler that takes the same monitor -- forkParallel:'s, which breaks
	 its task's Promise under the Promise's monitor when the task's
	 fulfill: is told inside its own critical: -- found owner nil, took
	 itself for a second process and went for the mutex, which refused it
	 as a re-entry: `Mutex is already held by this process', raised inside
	 the handler, where its on:do: no longer guards, so the error was
	 reported and the promise broken by the task's last-resort unwind
	 block with a text about a task that ended unsettled, the OutOfMemory
	 lost (2 trials of 40 of a sweep that fills the table and then enters a
	 Monitor in a loop with a handler that enters it again, and at depth
	 1973 of 91 around a ceiling of 2000).  A reentrant monitor is to be
	 taken again by the process inside it, and that one is.  Such an entry
	 is this process's first in the monitor's books, so it makes the
	 stores a first entry makes, inside its ensure:, and undoes them on the
	 way out, the mutex left to the Mutex>>critical: that took it.  The
	 mutex's owner is read only when owner is not this process, and is a
	 quick return: no context, nothing the VM can refuse.  owner can only
	 be nil then, since only the mutex's holder writes it and every way
	 out clears it before the mutex is given back; a stop or a
	 signalException: is put off to the end of the Mutex's section, so it
	 is only the VM's own errors that land in that gap."
	| me raised |
	me := Processor activeProcess.
	(me notNil and: [owner == me or: [owner notNil and: [self isUnwinding: owner]]]) ifTrue: [
		raised := false.
		^[depth := depth + 1.
		  raised := true.
		  aBlock value]
			ensure: [raised ifTrue: [depth := depth - 1]]].
	(me notNil and: [mutex owner == me]) ifTrue: [
		^[owner := me.
		  depth := 1.
		  aBlock value]
			ensure: [
				owner == me ifTrue: [
					depth := 0.
					owner := nil]]].
	^mutex critical: [
		[owner := me.
		 depth := 1.
		 aBlock value]
			ensure: [
				owner == me ifTrue: [
					depth := 0.
					owner := nil]]]
]

{ #category : 'waiting' }
Monitor >> waitUntil: aConditionBlock [
	"Answer once aConditionBlock answers true, holding the monitor both
	 while it is tested and when this returns.  Send only from inside
	 critical:."
	[aConditionBlock value] whileFalse: [self waitForChange]
]

{ #category : 'waiting' }
Monitor >> waitForChange [
	"Release the monitor, wait until something signals a change, and take
	 the monitor back.  Send only from inside critical:.

	 The whole depth is given up, not one level: a waiter that entered
	 critical: twice still has to let everyone else in while it sleeps.
	 The depth comes back with the monitor.

	 'Send only from inside critical:' was documented and unguarded, and
	 Bugs4 PROC-4 is what that cost: sent from outside, this releases a Mutex
	 the sender never took, and a Mutex release is an unconditional signal.
	 Every process queued on the monitor's semaphore was let through, and the
	 section that admits one process at a time admitted two hundred and five
	 at once -- silently, and nowhere near the line that did it.  An
	 unbalanced release cannot be undone once it has been spent, so the
	 precondition is checked before anything is released rather than
	 diagnosed afterwards.

	 A terminator running the owner's cleanup is let into critical: and
	 may signal (isHeldByActiveProcess), but is refused here, with a
	 sentence that says why (Bugs10 KERNB-1): what it would give up is
	 its victim's lock, which the victim's own critical: lets go of as
	 the unwind leaves it, and a terminator that released it and took it
	 back would hold the lock of a process that is gone."
	| me mine savedDepth back abandoned woken |
	self isHeldByActiveProcess ifFalse: [
		^Error new signal: 'waitForChange must be sent from inside critical:'].
	me := Processor activeProcess.
	owner == me ifFalse: [
		^Error new signal: 'waitForChange cannot be sent from the cleanup of a process being terminated: the monitor is that process''s, and only it can give the monitor up'].
	mine := Semaphore new.
	"Curtailed in here -- terminated, or unwound by a timeout -- this
	 process holds nothing once the mutex is released, and Mutex>>critical:
	 outside will not release what it does not hold.  What is left is the
	 waiters list (abandonWait:of:).  From the add, not from the wait: a
	 process stopped between the two was unwound with its Semaphore still
	 listed, and a later signal was spent on it.

	 And to the end, not to the wait (Bugs08 KERNB-5).  A waiter a signal
	 has chosen still has to take the monitor back, and queues for it for
	 as long as the signaller stays inside its critical:; stopped there,
	 or let finish to the stopIfDeferred after it, it was unwound with
	 nothing to pass on the one wakeup the signal gave out, and the other
	 waiters slept on with the condition true.  Its claim lasts until it
	 has the monitor and has come back from the stable point.

	 And an exception raised in the wait is raised holding the monitor
	 (Bugs09 KERNB-1).  signalException: raises it at the wait, and a
	 handler inside the section -- `[m waitUntil: [ready]] on: TimedOut
	 do: [...]', a consumer that gives up waiting and carries on -- ran,
	 and so did everything after it in the section, holding nothing:
	 another process took the monitor and ran the same section beside
	 it, and a shared collection updated there raised `this collection
	 is empty'.  So the waiter gives its claim up (abandonWait:of:),
	 takes the monitor back, and only then lets the exception go on, as
	 Java's wait re-acquires before it throws and a cancelled
	 pthread_cond_wait before its cleanup runs.  A handler outside the
	 section unwinds through critical:, which lets go of what is held.
	 It goes on by outer and not by pass: an exception the handler
	 resumes comes back here, and this returns, holding the monitor, as
	 a wakeup with nothing changed -- which waitUntil: tests for and
	 waits again.  pass would resume it inside the wait, which would
	 then sleep holding the monitor that its waker needs.  The claim is
	 given up before the monitor is taken back, as an unwound waiter
	 gives it up, and the curtailing below has nothing left to give.  A
	 terminate is not an exception: it unwinds straight out, or lets the
	 section finish, and the claim goes as before.

	 And the take-back is inside the guarded region, not after it
	 (Bugs10 KERNB-3).  A waiter is in `mine wait' only until a signal
	 chooses it; from then until it has the monitor again it waits in
	 Mutex>>waitFor:, for as long as the signaller and everyone queued
	 ahead stay inside -- every woken waiter passes through that state,
	 and with signalAll all of them at once.  An exception signalled
	 into it there was raised with no handler of this method in force: a
	 handler inside the section ran beside the process that held the
	 monitor (at 101 ms, held=false, while the signaller stayed in until
	 151), and so did the rest of the section after it.  Now the handler
	 finishes the take-back -- the acquire the exception cut short, or
	 none if the stop found the mutex already handed over and recorded
	 it -- and keeps the claim, since the wakeup was this waiter's and
	 it is used: resumed, this returns as that wakeup; unwound, the
	 curtailing passes it on.  Once the mutex is held again a
	 signalException: is put off to the end of the section, and the
	 stopIfDeferred below raises it there, holding the monitor.

	 And the handler's take-back is not cut short by a second exception
	 (Bugs10 KERNB-2).  It waits for the mutex too -- twice, in
	 abandonWait:of: and in the acquire -- for as long as whoever is in
	 the monitor stays there, and a handler block is not guarded by its
	 own on:do:, so a second signalException: landing then went straight
	 to the caller's handler: two timeouts 50 ms apart, or a timeout and
	 a cancel, and a handler inside the section ran the rest of the
	 section holding nothing, `isHeldByActiveProcess' false.  So the
	 take-back runs inside takeBack:, a frame Process>>deliver:stoppedAt:
	 lets finish before it raises anything signalled meanwhile, as it lets an
	 unwind block finish: the exception is raised where takeBack:
	 returns, here, with the monitor held, and goes to the caller's
	 handler from there.

	 And the monitor is given up inside the guarded region, not before
	 it is entered (Bugs10 SIDE-3).  `depth := 0.  owner := nil.  mutex
	 release' came first, and between the release and the guard's
	 on:do: frame are the guarded block's closure, the handler's, and
	 the send of on:do: -- an allocation, another, and an activation, at
	 any of which the VM raises OutOfMemory or RecursionDepthExceeded in
	 place of the send, and so does the release itself.  Raised there,
	 the error went to the caller's handler with the monitor given up:
	 a handler inside the section ran the rest of it holding nothing,
	 Bugs09 KERNB-1's fault for the VM's own errors -- at two depths of
	 seventy-one under a ceiling of 300, waitForChange at the bottom of
	 a recursion inside critical:.  Inside, the handler takes back what
	 was given up, whichever store or send the error landed on: before
	 the release the mutex is still this process's and is not taken
	 again (`mutex owner == me'), owner and depth are put back, and the
	 waiter's Semaphore comes off the list as for a wait cut short.  A
	 release cut short in its ensure:'s `self value' leaves the mutex
	 held and does not signal it (Bugs10 SIDE-6, Mutex>>release), and
	 the VM does not refuse that ensure:'s send of runUnwindBlock, so
	 the one state the handler could not take back from -- owner nil,
	 the signal still to come when the error unwinds, and the handler's
	 acquire waiting for it for good -- does not arise from the VM's
	 own errors.  savedDepth is read before the guard, so a handler that
	 runs before the first store finds the depth to put back.

	 Nor from an exception another process signals into me (Bugs11
	 KERNB-1).  Mutex>>release makes its signal an unwind action of its
	 store, which holds for terminate, which unwinds first; but an
	 exception is handled on top of the frame it lands in, before
	 anything below it unwinds.  One that landed between the store and
	 the signal -- a timeout from valueWithinMilliseconds:onTimeout:,
	 any signalException: -- was handled here with the mutex's owner nil
	 and its semaphore not yet signalled, the signal still armed in the
	 release's ensure: frame beneath the handler; abandonWait:of: found
	 nobody holding the mutex and went for it, and waited for good on a
	 signal that only the unwind it was holding up would send.  The
	 monitor was dead: every later critical: queued behind it, a
	 SharedQueue's or a Promise's included (forced: 2 of 2 runs, both
	 waits).  So the monitor is given up inside giveUp, a frame that
	 Process>>deliver:stoppedAt: lets finish as it lets takeBack: finish: an
	 exception signalled into me there is raised where giveUp returns,
	 with the mutex released and signalled, and the handler takes the
	 monitor back from there."
	back := abandoned := woken := false.
	[waiters addLast: mine.
	 savedDepth := depth.
	 [self giveUp.
	  me stopIfDeferred.
	  mine wait.
	  woken := true.
	  mutex acquire.
	  owner := me.
	  depth := savedDepth.
	  back := true]
		on: Exception
		do: [:e |
			back ifFalse: [
				self takeBack: [
					woken ifFalse: [
						self abandonWait: mine of: me.
						abandoned := true].
					mutex owner == me ifFalse: [mutex acquire].
					owner := me.
					depth := savedDepth.
					back := true]].
			e outer].
	 me stopIfDeferred]
		ifCurtailed: [abandoned ifFalse: [self abandonWait: mine of: me]]
]

{ #category : 'waiting' }
Monitor >> waitForChangeWithin: milliseconds [
	"waitForChange with a limit: release the monitor, wait until something
	 signals a change OR milliseconds have passed, take the monitor back,
	 and answer whether it was a signal.  Send only from inside critical:.

	 One wait, not a wait and an interruption.  The timer is a Delay told
	 to signal the very Semaphore a signal would (Delay>>delaySemaphore:),
	 so the waiter sleeps on one Semaphore for either reason and nothing
	 unwinds it -- where a timeout that interrupted the waiter, as
	 valueWithin:onTimeout: does, could land between a queue's removeFirst
	 and its answer and lose the item.  Which reason woke me is whether my
	 Semaphore is still on the waiters list: a signal takes it off, the
	 timer does not; both at once is a signal, with a wakeup to spare on a
	 Semaphore nobody will wait on again.  The Delay is retired on the way
	 out whichever way the wait ends, which is nothing if it has fired.
	 No longer than Delay maximumMilliseconds, which is six days."
	| me mine savedDepth timer signalled back abandoned woken |
	self isHeldByActiveProcess ifFalse: [
		^Error new signal: 'waitForChangeWithin: must be sent from inside critical:'].
	me := Processor activeProcess.
	owner == me ifFalse: [
		^Error new signal: 'waitForChangeWithin: cannot be sent from the cleanup of a process being terminated: the monitor is that process''s, and only it can give the monitor up'].
	mine := Semaphore new.
	timer := Delay forMilliseconds: milliseconds.
	timer delaySemaphore: mine.
	"As waitForChange: everything from the add to the stable point after
	 the monitor is back is curtailed into abandonWait:of:, and a stop put
	 off to the end of the section is taken before the wait, not after
	 it.  For a waiter its timer woke, that takes its Semaphore off the
	 list: stopped while it queued for the monitor, it never reached the
	 remove below, and the next signal was spent on a process that was
	 gone (Bugs08 KERNB-5).

	 And an exception raised in the wait is raised holding the monitor,
	 as in waitForChange (Bugs09 KERNB-1); resumed, this answers false,
	 as a wait that no signal ended.  The take-back is guarded with the
	 wait, as in waitForChange (Bugs10 KERNB-3), and an exception that
	 lands in it keeps the claim: the wake, by a signal or the timer, was
	 this waiter's, and resumed, this answers which it was.  And the
	 handler's take-back is not cut short by a second exception, as in
	 waitForChange (Bugs10 KERNB-2).  And the monitor is given up inside
	 the guarded region, as in waitForChange (Bugs10 SIDE-3), and inside
	 giveUp, so that an exception signalled into me while the mutex is
	 being released is raised once it is (Bugs11 KERNB-1).

	 The timer is scheduled before the monitor is given up, outside the
	 guard, and retired after it, never inside (Bugs10 SIDE-4).  Both
	 take Delay's AccessProtect, a Semaphore, which nobody takes twice,
	 and an exception is handled before anything unwinds: an error the
	 VM raised inside the section -- RecursionDepthExceeded at a send in
	 schedule's armTimer, 1962 of 1920 to 2010 under a ceiling of 2000 --
	 reached the guard's handler with AccessProtect still this process's,
	 and the handler's `timer retire' waited on it for good, with every
	 Delay in the image behind it: every process blocked.  And the
	 handler takes the mutex, which a process inside the monitor may hold
	 while it waits for AccessProtect in a Delay of its own, so a handler
	 run holding AccessProtect would deadlock with that process as well;
	 nothing in the guarded region takes it now.  Scheduled first, an
	 error in schedule is raised holding the monitor and goes to the
	 caller's handler, as an error in any send inside critical: does, and
	 the ifCurtailed: retires what was scheduled once the section has
	 unwound and AccessProtect is given back.  The timer may fire before
	 the wait, which finds the signal and returns as from a timeout; and
	 it may fire while a waiter a signal woke queues for the mutex, a
	 wakeup on a Semaphore nobody waits on again."
	back := abandoned := woken := false.
	[timer schedule.
	 waiters addLast: mine.
	 savedDepth := depth.
	 [self giveUp.
	  me stopIfDeferred.
	  mine wait.
	  woken := true.
	  mutex acquire.
	  owner := me.
	  depth := savedDepth.
	  back := true]
		on: Exception
		do: [:e |
			back ifFalse: [
				self takeBack: [
					woken ifFalse: [
						self abandonWait: mine of: me.
						abandoned := true].
					mutex owner == me ifFalse: [mutex acquire].
					owner := me.
					depth := savedDepth.
					back := true]].
			e outer].
	 timer retire.
	 me stopIfDeferred]
		ifCurtailed: [timer retire. abandoned ifFalse: [self abandonWait: mine of: me]].
	abandoned ifTrue: [^false].
	signalled := (waiters includes: mine) not.
	signalled ifFalse: [waiters remove: mine].
	^signalled
]

{ #category : 'waiting' }
Monitor >> waitUntil: aConditionBlock within: milliseconds [
	"waitUntil: with a limit: answer true once aConditionBlock answers
	 true, or false when milliseconds have passed and it still does not --
	 holding the monitor either way, and re-testing after every wake as
	 waitUntil: does.  Send only from inside critical:.

	 waitForChangeWithin:'s answer is not asked.  It is false for the
	 timer, and false too for a wait a resumed exception came back from
	 (Bugs09 KERNB-1) -- a Warning nobody handles, whose default action
	 prints and resumes, or anything sent with signalException: -- and
	 false was taken for the time running out: `q nextWithin: 3000
	 ifNone: [#none]' poked at 100 ms answered #none at 100 ms, and a
	 consumer with a deadline gave up on work that would have come in
	 time (Bugs10 KERNB-7).  Every wake is a re-test, as in waitUntil:,
	 and the deadline, recomputed each time round, says when the time is
	 spent."
	| deadline left |
	deadline := Time millisecondClockValue + milliseconds.
	[aConditionBlock value] whileFalse: [
		left := deadline - Time millisecondClockValue.
		left <= 0 ifTrue: [^false].
		self waitForChangeWithin: left].
	^true
]

{ #category : 'private' }
Monitor >> giveUp [
	"Give the monitor up for a waiter about to sleep: the whole depth,
	 the owner, and the mutex.  A frame of its own so that Process>>
	 deliver:stoppedAt: can tell it by its method and let it finish before it
	 raises an exception signalled into the waiter meanwhile, as it lets
	 takeBack: finish (Process>>deferringFrameFrom:).

	 Bugs11 KERNB-1.  Mutex>>release clears the mutex's owner and then,
	 in an unwind block, signals its semaphore; an exception that landed
	 between the two was handled on top of the release, with the owner
	 nil and the signal still to come, and the wait's handler, taking the
	 monitor back, went for the mutex and waited for good on the signal
	 its own handling was holding up.  Put off to here, the exception is
	 raised with the mutex released and signalled, and the handler takes
	 the monitor back as from anywhere else in the wait.  A terminate is
	 not put off: it unwinds, and the release's ensure: signals on the
	 way out, as Mutex>>release says."
	depth := 0.
	owner := nil.
	mutex release
]

{ #category : 'private' }
Monitor >> takeBack: aBlock [
	"Evaluate aBlock, which takes the monitor back for a waiter that an
	 exception has cut out of its wait, and answer what it answers.  A
	 signalException: of the active process while aBlock runs is raised
	 where this returns, not inside it: Process>>deliver:stoppedAt: finds a frame of
	 this method on the stack it stops and lets it finish, as it lets an
	 unwind block finish (Process>>deferringFrameFrom:).  A frame of its
	 own so that the stop can tell it by its method, as it tells
	 runUnwindBlock and detach:thenDo:.

	 Bugs10 KERNB-2: the take-back waits for the mutex, for as long as
	 the process inside the monitor stays there, and a second exception
	 signalled into the waiter then was raised inside its wait's handler,
	 which that handler's on:do: does not guard, and went to the caller's
	 handler with the monitor not yet taken back.  A terminate is not put
	 off: it unwinds out of here, and the waits' ifCurtailed: does what
	 it does for a waiter terminated anywhere else in them."
	^aBlock value
]

{ #category : 'private' }
Monitor >> isUnwinding: aProcess [
	"Whether the active process is running aProcess's unwind blocks for
	 terminate: a frame of Process>>runUnwindBlocksFrom: whose receiver
	 is aProcess is on the active stack (Bugs09 KERNB-4).  The frame is
	 the one DeferredStop>>howLeftFrom: reads for the same question.
	 Asked only when the monitor is held by another process, the path on
	 which the active one is about to wait anyway.  The walk is Process>>
	 isBeingUnwoundByActiveProcess, which Mutex's re-entry check asks too
	 (Bugs10 KERNB-8); aProcess may be nil, read from owner a moment ago."
	^aProcess notNil and: [aProcess isBeingUnwoundByActiveProcess]
]

{ #category : 'private' }
Monitor >> abandonWait: mine of: aWaiter [
	"aWaiter is leaving waitForChange without its wakeup having been
	 used.  Take its Semaphore off the list, or a later signal spends
	 itself on a process that is gone and the one still waiting sleeps
	 on.  If it is not on the list, a signal already chose it: pass that
	 wakeup on to the next waiter instead of losing it.

	 Under the mutex, which guards the list -- taken here unless the
	 process running this already holds it, as a terminator inside the
	 same monitor does, or aWaiter holds it.  aWaiter can, now that the
	 re-acquire is curtailed too (Bugs08 KERNB-5): handed the mutex and
	 then terminated, it is unwound by itself when it is let finish, and
	 from outside when the grace for that runs out, and a terminator
	 that went for the mutex then would wait for good on a process it is
	 ending.  Holding it, aWaiter is stopped or is this process, so the
	 list is this one's to change; the Mutex>>critical: outside lets the
	 mutex go after."
	| holder |
	holder := mutex owner.
	(holder == Processor activeProcess
	 or: [aWaiter notNil and: [holder == aWaiter]])
		ifTrue: [self dropWaiter: mine]
		ifFalse: [mutex critical: [self dropWaiter: mine]]
]

{ #category : 'private' }
Monitor >> dropWaiter: mine [
	"Under the mutex, but not always by the process holding it -- see
	 abandonWait:of: -- so the wakeup is passed on by wakeOne, which does
	 not ask who is sending, rather than by signal, which does."
	(waiters includes: mine)
		ifTrue: [waiters remove: mine]
		ifFalse: [self wakeOne]
]

{ #category : 'waiting' }
Monitor >> signalAll [
	"Wake everything waiting.  Send from inside critical: -- refused from
	 outside it, as signal is.

	 Every waiter rather than one, because a Monitor cannot know whose
	 condition a given change satisfies; waking one risks waking the wrong
	 one and stalling with work available.  The others re-test and go back
	 to sleep, which is cheap and cannot deadlock.

	 Each waiter comes off the list as it is woken, and none before
	 (Bugs10 SIDE-13).  This was `woken := waiters.  waiters :=
	 OrderedCollection new.  woken do: [:each | each signal]', which took
	 every waiter off the list at once and then woke them a block
	 activation at a time, after an allocation and a closure; the VM
	 raises OutOfMemory or RecursionDepthExceeded in place of any of
	 those, and raised there the error left every waiter not yet woken
	 on no list and asleep on a Semaphore only the list could reach: no
	 later signal or signalAll found it, and it slept for good -- a
	 Promise's asker or a SharedQueue's consumer, with the promise
	 settled late or a later item put, in 3 of 40 trials of a sweep that
	 fills the table to within 300 entries of its ceiling and tells a
	 fulfill: or a nextPut: OutOfMemory, once those two woke before they
	 changed anything.  Now a waiter is on the list until removeFirst's last
	 store, and the Semaphore's signal, a primitive, follows it with
	 nothing between that allocates or activates; an error raised at the
	 test or the removal leaves the waiters still to wake on the list,
	 where the next signal finds them.  Those already woken re-test, as
	 every woken waiter does.  A caller that changes what its waiters
	 wait for wakes them first and changes it after, as Promise and
	 SharedQueue do, so that an error here leaves nothing changed for a
	 waiter to have missed.  No list is made,
	 so a signalAll with nobody waiting -- every fulfill: whose asker had
	 not yet asked -- allocates nothing."
	self isHeldByActiveProcess ifFalse: [
		^Error new signal: 'signalAll must be sent from inside critical:'].
	[waiters isEmpty] whileFalse: [waiters removeFirst signal]
]

{ #category : 'waiting' }
Monitor >> signal [
	"Wake one waiter, if any.  Correct only where every waiter is waiting
	 for the same thing; when in doubt send signalAll.  Send from inside
	 critical:.

	 Refused from outside it, as waitForChange is (Bugs4 PROC-4), and for
	 the same reason: the misuse is silent and lands far from the line
	 that did it.  The waiters list is the mutex's to guard, and a waiter
	 adds itself to it holding the mutex; `m critical: [q add: x].  m
	 signal' -- a producer that wakes others after letting go -- took
	 the list apart under that add on another worker: a removeFirst that
	 answered the nil an addLast: had not yet replaced, or found the list
	 empty after isEmpty had said otherwise, and signalAll swapped in a
	 new list while a waiter was adding itself to the old one, a wakeup
	 lost for good (Bugs08 KERNB-18).  Pharo's Monitor refuses the same
	 sends (checkOwnerProcess)."
	self isHeldByActiveProcess ifFalse: [
		^Error new signal: 'signal must be sent from inside critical:'].
	self wakeOne
]

{ #category : 'private' }
Monitor >> wakeOne [
	"Wake the first waiter, if any.  The caller holds the mutex."
	waiters isEmpty ifTrue: [^self].
	waiters removeFirst signal
]

{ #category : 'testing' }
Monitor >> hasWaiters [
	^waiters isEmpty not
]

{ #category : 'testing' }
Monitor >> isHeldByActiveProcess [
	"Whether the process asking holds me -- what a method that must be
	 sent from inside critical: can assert.  Exact for the asker, since
	 only the holder can find itself in owner.

	 And a process running the unwind blocks of the process that holds
	 me counts as holding me, as critical: counts it (Bugs09 KERNB-4):
	 it is that process, for as long as it runs that process's cleanup,
	 and the holder is stopped while it does, so nobody else can be
	 inside.  critical: let a terminator into a monitor its victim held,
	 and signal, signalAll, waitForChange and waitForChangeWithin: asked
	 this, which said no: the cleanup that exists to tell the waiters --
	 `m critical: [done := true.  m signalAll]' in an ensure: -- raised
	 `signalAll must be sent from inside critical:' when the victim was
	 terminated, the error was reported and swallowed by the unwind, and
	 every waiter slept on with its condition true (Bugs10 KERNB-1).
	 The same cleanup run by the victim itself, unwound by an exception
	 of its own, woke them.  The stack walk is made only when the asker
	 is not the owner, which a correct caller always is but here."
	| me |
	me := Processor activeProcess.
	me isNil ifTrue: [^false].
	owner == me ifTrue: [^true].
	^owner notNil and: [self isUnwinding: owner]
]

{ #category : 'locking' }
Monitor >> releaseIfHeldByActiveProcess [
	"Give me up, the whole depth, if the process asking holds me, and
	 answer whether it did.  For a process about to stop and wait for the
	 person at the screen inside a critical: of mine, which a stopped
	 process never leaves (Bugs10 SIDE-97; LibraryLocks class>>
	 releaseHeldBeforeWaiting).

	 What waitForChange gives up, and nothing put back: owner and depth
	 cleared, then the mutex.  The critical: frames the process stopped in
	 are left by an unwind if it is abandoned: the outermost's ensure:
	 clears owner and depth only if owner is still this process, and
	 Mutex>>critical:'s releases the mutex only if it is still this
	 process's, so nothing is given back twice or from under whoever took
	 me next.  A re-entered level's ensure: takes one off the depth of
	 whoever holds me then, which decides nothing but what waitForChange
	 gives up and puts back, and the next outermost entry sets it again.
	 A process that holds the mutex with owner not yet stored -- Bugs10
	 SIDE-17's gap, between Mutex>>waitFor: and the store -- holds me too,
	 and its mutex is let go as well.  Only the holder can find itself in
	 owner or in the mutex's owner, so the test is exact for the asker; a
	 terminator running the holder's cleanup is not the holder here,
	 since what it would give up is its victim's lock."
	| me held |
	me := Processor activeProcess.
	me isNil ifTrue: [^false].
	held := false.
	owner == me ifTrue: [
		depth := 0.
		owner := nil.
		held := true].
	mutex owner == me ifTrue: [
		mutex release.
		held := true].
	^held
]

{ #category : 'printing' }
Monitor >> storeOn: aStream [
	"`(Monitor new)': a free Monitor, whatever state I am in, as
	 Mutex>>storeOn: stores a free Mutex and for the same reason.

	 Object>>storeOn: wrote my instance variables, and owner is a Process
	 of my own, outside my Mutex: a Monitor any process was inside wrote
	 that process, whose storeString is its whole stack and did not
	 finish in three seconds -- and so did a SharedQueue or a Promise
	 whenever another worker happened to be in nextPut: or fulfill:
	 (Bugs09 KERNB-5).  Who is inside, how deep, and who waits are facts
	 about running processes, not something an expression can make
	 again; the copy a reader gets is a Monitor of its own."
	aStream nextPutAll: '(Monitor new)'
]
