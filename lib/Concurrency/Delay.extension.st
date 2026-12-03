"
Delay, with a timing process that survives a stale signal.

1983's timing process is a loop: wait on TimingSemaphore, take
AccessProtect, resume ActiveDelay, activate the next.  It assumes every
signal on TimingSemaphore is the one it armed for the delay it is about to
resume, and it keeps that true by cancelling the timer when it resumes a
delay early and by initSignals when it arms a new one.  Both are races on
cores.  Two workers waiting on one-millisecond delays hung every run:
worker B, holding AccessProtect, replaced ActiveDelay with an earlier
delay and re-armed the timer while the timing process was already awake
for the old one; the timing process then resumed B's delay before its
time and cancelled a timer that had already fired, and the signal that
firing had queued arrived when ActiveDelay was nil.  `nil delayInProgress:
false' ended the timing process, and every Delay after it waited for ever.
initSignals is the same shape from the other side: a plain store of zero
into a count the VM increments from another thread.

The loop below treats a signal on TimingSemaphore as `look at the clock',
not as `the head is due'.  Holding AccessProtect, it resumes every delay
whose time has come -- the head and whatever behind it is due too -- and
re-arms the timer for whatever is left at the head.  A signal that arrives
with nothing due re-arms and goes round again; a signal that arrives with
ActiveDelay nil cancels the timer and does nothing else.  Nothing resets
the semaphore, and the timer is cancelled in two places only -- retire,
when the delay it takes out was the last, and a pass that leaves nothing
queued -- with AccessProtect held like every arm, so there is nothing to
race.  Re-arming replaces the VM's one outstanding request, which is what
primitive 136 does anyway.  The one arm made without the lock is the
timing process's retry, made by a pass that did not complete -- not
before every pass, where a pass slower than the retry found it fired and
its signal banked, and went round again for it (Bugs10 SIDE-57; see
timingLoopOn:).

The lock is taken with critical: in the timing process, in wait and in
retire, so an error inside any of them -- one the VM tells a section that
runs past the room it is given, say -- cannot leave AccessProtect held and
every later wait behind it.  critical:, and not 1983's `AccessProtect wait ...
ensure: [AccessProtect signal]', which this file kept until Bugs6 SCHED-2:
a process signalled off AccessProtect sits on its ready list with the
lock and no unwind frame yet, and a terminate there ran no ensure: block,
so the signal it had been handed was never given back and every Delay in
the image waited for ever on a lock nobody held -- eleven runs in eleven
of a randomized terminate stress, within three seconds.  Semaphore's
critical: waits inside the protected block and marks that it was had, so
Process>>terminate can tell a process stopped just after the wait from one
stopped just before it (Bugs5 OM-5).  The timing process also catches an
Error per tick and reports it, so one bad Delay cannot stop every other
(Bugs6 SCHED-7).  And wait and retire hold the lock at the timing
priority, the timing process's own (holdingAccessProtect:): a process
holding it at its own priority could be preempted there by the very tick
that wakes the timing process, and went to the back of its ready list,
where with every worker busy at its priority nothing ran it again until
that work ended -- the timing process blocked on the lock meanwhile, and
every Delay in the image with it (Bugs08 SCHED-5).  And the VM puts off
its own two errors, OutOfMemory and RecursionDepthExceeded, while a
process is inside holdingAccessProtect:, which is marked for it, so that
neither reaches a handler with the lock held, where a handler that waited
on a Delay would wait for good (Bugs10 SIDE-11); and no section raises an
error of its own, a refusal being decided inside and raised after the
lock is given back (Bugs10 SIDE-11, the refusal raised outside the
section).  And what is given to delay: is checked there, when the Delay
is made, rather than discovered at armTimer with the lock held and the
class variables half changed: a Float, a negative, or a duration wider
than the timer counts is rounded, floored at zero, or refused with an
error that says so (Bugs3 B12).

delaySemaphore is here for BlockClosure>>valueWithin:onTimeout:, which
signals it directly to retire a watchdog whose job is done.

Three things this file did not know about, all found by Bugs4.

The millisecond clock used to wrap every 12.43 days and every comparison
here read it as though it did not.  `ActiveDelay resumptionTime <= now'
was false for every now after a wrap, so a Delay that straddled one was
never due again: its waiter slept for ever, and the timing process --
the highest priority process in the image -- re-armed, woke, found
nothing due and re-armed, for ever.  On one worker that is the whole
image hung (CHRON-1).  Time class>>millisecondClockValue now answers the
unmasked count, 62 bits of it, so the plain comparisons here are right
again and armTimer below is the one place that still knows about the
modulus -- it reduces the target primitive 136 takes, because THAT is
still four bytes wide.

Nothing re-armed the VM's timer when an image was resumed from a
snapshot.  The timer lives in the VM and a resumed image gets a new one,
disarmed; the head of the queue was by then a delay whose time had
passed, so a fresh `wait' filed itself behind the head without arming
anything, no timer was pending, and the VM stopped with `every process
is blocked' (CHRON-2).  Two answers, because the fault has two halves:
postSnapshot: drains what is due and arms for the rest, which is the
right thing on the path snapshotAs:thenQuit: takes; and wait re-arms for
the head every time, which costs one primitive call and is the answer
for every other path, including a raw snapshotPrimitive.

And terminating a process that was waiting on a Delay left the Delay in
the queue until its own time came -- up to six days for a
`Delay maximumMilliseconds' -- holding its Semaphore and slowing every
later wait through the sorted insert (CHRON-6).  1983 has `disable' for
exactly this and nothing sends it.  wait now retires the Delay in an
ensure:, so terminate runs it on the way out; the same block covers the
watchdog case above, where valueWithin:onTimeout: signals the semaphore
early and the Delay would otherwise sit in the queue to its full term.
"
Extension { #name : 'Delay' }

{ #category : '*Concurrency' }
Delay class >> initializeTimingProcess [
	"Fork the process that resumes delays as their times come.

	 The semaphore it waits on is the one that is TimingSemaphore NOW, read
	 into a temporary before the fork, and not the class variable read
	 each time round the loop.  The bootstrap runs every class initializer
	 twice, and a forked process does not run until it is scheduled: the
	 first pass's process had not yet reached its first wait when the
	 second pass replaced TimingSemaphore, so when it did run it read the
	 NEW semaphore -- and the shipped image had two timing processes
	 waiting on one semaphore, each taking alternate signals, where the
	 comment on initialize promised the first would be parked on an
	 unreachable semaphore and collected (Bugs5 OM-12).  Bound at fork
	 time, a superseded timing process waits on the semaphore it was made
	 for, which nothing signals and nothing reaches once initialize has
	 replaced it, and the collector takes them both.

	 Made whole here, by timingProcessOn:, and only resumed (Bugs10
	 SIDE-31): see that method."
	| semaphore process |
	semaphore := TimingSemaphore.
	process := self timingProcessOn: semaphore.
	process priority: Processor timingPriority.
	process resume
]

{ #category : '*Concurrency' }
Delay class >> timingProcessOn: semaphore [
	"The timing process for semaphore, made and not resumed: its first
	 frame an activation of on:do: whose receiver is the loop timingLoopOn:
	 makes and whose handler is the loop's own, built here by
	 BlockClosure>>newProcessInside:withArguments:, so that nothing the
	 process ever does is outside that handler (Bugs10 SIDE-31).

	 The timing process was forked on `[self runTimingLoopOn: semaphore]',
	 and the loop's one protection was the on:do: around each pass, which
	 is itself a send: the activation of on:do:, a context, made once a
	 tick, outside the handler it installs -- one of the sends the loop's
	 own frame makes.  When the VM found no room for such a context --
	 another process holding the object table full, as SIDE-15's sweep
	 holds it -- it raised OutOfMemory in place of the send, in the loop's
	 own frame, where no handler was.  Bugs07 X-7 knew this
	 and counted on the unhandled report answering nil and the retry timer
	 armed before the pass bringing the loop round again; but an unhandled
	 OutOfMemory ends a forked process since Bugs10 SIDE-16 (OutOfMemory>>
	 carriesOnWhenUnhandled), and this one was forked.  So the timing
	 process ended, nothing resumed a Delay again, and every process that
	 waited on one -- the sweep's own pauses, HttpServer's back-off, every
	 timeout in the image -- waited for good: one run in three of SIDE-15's
	 sweep stopped there, `OutOfMemory: out of room: no object table entry
	 for a method's context' reported from Delay class>>runTimingLoopOn:
	 and nothing after it.

	 Exempting the timing process from SIDE-16's rule by name was the
	 other way, and is not taken: it would leave the process to carry on
	 from a send that never happened, which is what SIDE-16 found does not
	 work, and it would leave every other error outside the pass -- one a
	 pass's own handler raises in reporting, say -- to end it as before.
	 Here there is no frame outside a handler at all.  The process's
	 bottom frame is the on:do:, made by the process that asks, before
	 there is a process: the first bytecode the timing process runs is
	 inside it, as HttpServer's accept process is (Bugs10 SIDE-30).  An
	 Error anywhere in it -- at the per-pass on:do:'s activation, in the
	 pass's handler, at the wait -- reaches the handler, which retries:
	 the loop is entered again from the top, in the same frame, and waits
	 on semaphore, which the retry timer armed before the pass signals.
	 The handler and its retry run on the room the VM gave the process
	 when it told it, which is held while the frame it was told in is on
	 the stack, and the handler runs above that frame; the retry unwinds
	 the frame, and the room is given back at the next collection.  An
	 error made in making any of this is raised here, in the process
	 asking -- Delay's initialize, at the bootstrap -- before there is a
	 timing process."
	| loop |
	loop := self timingLoopOn: semaphore.
	^(loop at: 1)
		newProcessInside: #on:do:
		withArguments: (Array with: Error with: (loop at: 2))
]

{ #category : '*Concurrency' }
Delay class >> timingLoopOn: semaphore [
	"The timing process's loop on semaphore and the handler around it,
	 `{loop. handler}', for timingProcessOn: to run as `loop on: Error do:
	 handler' from a process's first frame (Bugs10 SIDE-31).  The loop:
	 wait on semaphore, then resume whatever is due and arm the timer for
	 the rest -- for ever, whatever a pass meets.

	 Bugs07 X-7.  A pass allocates, as everything does -- a context for
	 every send and a closure for every block -- and when another process
	 holds the object table full the timing process is told OutOfMemory
	 like any other.  It was told where nothing could hear it: the
	 blocks of the pass were made on every round, outside the on: Error
	 do: that guarded it, so the error went unhandled, the pass never
	 ran, and nothing armed the timer again.  The tick that woke it was
	 the only one there would ever be: every Delay already waiting, and
	 every later one queued behind them, waited for ever, and an image
	 with nothing else to do stopped with every process blocked.  An
	 OutOfMemory caught inside the pass was no better: the handler
	 reported it and went back to waiting for a signal nobody would send.

	 So a pass that does not complete arms the timer for a retry, and
	 arms it FIRST, before anything that can allocate: `Processor
	 signal:atTime:', the clock and the arithmetic are primitives that
	 make no object.  The first of those was not (Bugs10 SIDE-32): 1983's
	 signal:atTime: is Smalltalk, five activations and a ByteArray before
	 its primitive, and the VM refused them as it refuses anything while
	 the table is full, so the retry was never armed, the tick that had
	 woken the loop was spent, and the loop went back to its wait with
	 nothing coming -- every Delay in the image waiting for good, in every
	 run of SIDE-15's sweep once SIDE-31 had kept the process alive.  It
	 is primitive 136 now, with 1983's body for a value the primitive
	 does not take (ProcessorScheduler>>signal:atTime:).  A pass that does
	 not complete, for want of room or for an error, ends in one of the
	 two handlers below -- nothing the process does is outside them
	 (SIDE-31) -- and each arms the retry as its first act, on the room
	 the VM gave with the telling, so the queue is looked at again when it
	 fires: ten milliseconds, doubling to a second while passes keep
	 failing, so a table that stays full is not met by a storm of
	 collections at the highest priority in the image, which on one
	 worker would keep out the very process that could give the room
	 back.  A pass that completes arms for the head of the queue or, with
	 nothing waiting, cancels (resumeWhatIsDue), with AccessProtect held,
	 and arms nothing else.

	 The retry used to be armed before every pass, and a pass that
	 completed replaced it (Bugs10 SIDE-57).  Replacing a request takes
	 back a signal not yet made, and not one already made: a pass that ran
	 longer than its retry's ten milliseconds found the retry fired during
	 it and its signal banked on the semaphore, so the loop's next wait
	 returned at once, for a pass nobody had asked for, which armed a
	 retry of its own.  At the table's ceiling every pass is that long --
	 its few dozen entries are refused, and each refusal there is a
	 whole-table collection, three a pass and 31 ms each at
	 ST_MAX_OBJECTS=1048576 -- so each pass's retry fired during it, and
	 the loop went round without waiting for as long as the table stayed
	 full: the storm the doubling is there to prevent, the doubling put
	 back to ten by every pass that completed.  In test_serve_faults'
	 SIDE-15 sweep the timing process asked for 579 of a run's 1,101
	 collections, 456 of them in one trial, and the process that would
	 let the table go, stopped with every worker at each of them, took
	 seconds over forty connections a primitive each: the sweep took 31
	 to 80 s of the 60 the server is given, in five runs.  Armed by the
	 handlers alone, a retry is armed only for a pass that did not
	 complete, and a pass that did leaves no signal behind it: 26 to 35 s
	 in five runs, the timing process asking for a few dozen collections.

	 The blocks are made once, here, while there is room;
	 an OutOfMemory is not reported, being not this process's fault and
	 reported where it is, and every other Error is reported, as it
	 always was (Bugs6 SCHED-7).  A refusal outside the pass -- the
	 on:do: itself -- went to the unhandled-error report, which on this
	 process unwound nothing and answered, and the retry came round the
	 same; since an unhandled OutOfMemory ends a forked process (Bugs10
	 SIDE-16) it ended the timing process instead, and it is the handler
	 answered here, around the whole loop, that takes it now, and retries
	 (Bugs10 SIDE-31; see timingProcessOn:).  That handler arms the retry
	 as the pass's does, reports what the pass's would, and sends nothing
	 else but its retry: an OutOfMemory is met there on the room the VM
	 gave with the telling.

	 The lock is taken through holdingAccessProtect:, which leaves this
	 process's priority as it is, so that the pass runs in the frame the
	 VM puts its own errors off in (Bugs10 SIDE-11): a pass is finished,
	 not cut short, and an OutOfMemory due is raised after it, outside the
	 lock, into the handler below."
	| retry pass failed |
	retry := 10.
	pass := [self holdingAccessProtect: [self resumeWhatIsDue]. retry := 10].
	failed := [:e |
		Processor signal: semaphore atTime: Time millisecondClockValue + retry \\ 1073741824.
		retry < 1000 ifTrue: [retry := retry * 2].
		(e isKindOf: OutOfMemory) ifFalse: [e reportAsText].
		e return: nil].
	^Array
		with: [[true] whileTrue: [
			semaphore wait.
			pass on: Error do: failed]]
		with: [:e |
			Processor signal: semaphore atTime: Time millisecondClockValue + retry \\ 1073741824.
			retry < 1000 ifTrue: [retry := retry * 2].
			(e isKindOf: OutOfMemory) ifFalse: [e reportAsText].
			e retry]
]

{ #category : '*Concurrency' }
Delay class >> holdingAccessProtect: aBlock [
	"Evaluate aBlock with AccessProtect held, at the timing priority, and
	 answer what it answers.  How wait and retire take the lock.

	 Bugs08 SCHED-5.  There is no time slice and no priority inheritance,
	 and a tick is drained by whichever worker reaches a bytecode boundary
	 first: resuming the timing process there preempts what that worker
	 runs, and preempted, a process goes to the BACK of its ready list.
	 When that process was inside schedule or retire it went there
	 holding AccessProtect, the timing process then blocked on the lock,
	 and the holder ran again only when a worker took it from its list --
	 behind every other process ready at its priority, which with every
	 worker busy at that priority is when that work ends.  Until then no
	 Delay in the image fired, of any priority: a priority-6 process that
	 asked for 100 ms woke after 2,950, when the priority-4 computations
	 beside it were done.  At the timing priority the holder is not
	 preempted by the tick -- equal priorities do not preempt -- and the
	 timing process waits for a section a few sends long, on the holder's
	 own worker or another.  Raised before the lock is taken and lowered
	 after it is given back, so the lock is never held below it; a
	 process already at the timing priority or above, the timing process
	 itself, is left as it is.  Lowered only if nothing has changed it
	 meanwhile.  An exception put off to the end of the section by
	 signalException: (a DeferredStop) is raised inside this, so its
	 handler runs at the timing priority until it returns or resumes;
	 that is the price of never holding the lock below it.

	 Raised inside the block the ensure: protects, not before it (Bugs10
	 SIDE-5).  `active priority: timing' came first, and between it and
	 the ensure: frame are the protected block's closure, the unwind
	 block's and the send of ensure: -- allocations and an activation, at
	 which the VM raises OutOfMemory or RecursionDepthExceeded in place
	 of the send.  Raised there, nothing was in place to lower the
	 priority again, and the process ran on at the timing priority for
	 good, outranking everything at its own -- a Delay wait in a loop that
	 kept an object a turn, the table filled to within a few thousand
	 entries of its ceiling, did so at one fill of forty.  Inside, the
	 unwind block lowers it if it is the timing priority, which it is not
	 if the raise never happened, as it is not if somebody changed it
	 meanwhile.

	 Marked 196, a primitive that always fails, so that the VM can tell a
	 process inside the section from the frame (Bugs10 SIDE-11, the
	 owner's decision): it puts off its own two errors, OutOfMemory and
	 RecursionDepthExceeded, while a frame of this method is on the
	 stack, as it puts them off in an unwind block, and raises them at the
	 first refusal or activation over the ceiling after it has returned
	 (put_off_frame in src/interp/interp.c).  Raised inside, an error
	 reached its handler with AccessProtect held, and a handler that
	 waited on a Delay waited on the lock its own process held, a
	 Semaphore nobody takes twice -- for good, and every Delay in the
	 image behind it: a recursion that waited on a Delay at its bottom
	 under `on: RecursionDepthExceeded do:', the handler pausing a
	 millisecond, stopped with every process blocked, told in
	 SmallInteger>>digitLength inside armTimer inside activate, at four
	 depths of 91 around a ceiling of 2000; and a Delay wait in a loop
	 that kept an object a turn, the table filled to within 600 entries of
	 its ceiling, reached its OutOfMemory handler holding the lock at 16
	 trials of 40.  The section is a few sends long and finishes on the
	 room the VM gives it, which is bounded: one that ran away inside it
	 would be told after all.  The whole frame, not only the critical:,
	 so that the raise and the lowering of the priority are covered too,
	 and no frame between the two can be told.

	 And no section raises an error of its own (Bugs10 SIDE-11, the
	 refusal raised outside the section).  An error a section raised
	 itself was not the VM's and was not put off: a second wait on a Delay
	 already waiting was refused inside, by 1983's setResumption, and a
	 handler that waited on a Delay at that refusal stopped the image with
	 every process blocked.  A refusal is decided inside, where the queue
	 cannot change under the decision, and raised after this has given the
	 lock back and put the priority back (scheduleMarking:); what a section
	 is handed is checked before it gets there (delaySemaphore:); and the
	 rest -- the arithmetic of armTimer, whose target is always in the
	 range signal:atTime: takes, the queue's sort and search on resumption
	 times that are integers by then -- has nothing to raise.

	 And nobody else lowers the caller while it is here (Bugs11 SCHED-1).
	 `p priority: 3' from another process stored the field wherever p
	 stood, and lowered inside -- holding the lock, waiting for it, or
	 handed it -- p held it at 3, and with work at 4 to 7 on every worker
	 no Delay in the image fired again.  Process>>priority: now stores a
	 lowering across the timing priority only for a process found outside
	 this section, and waits for one inside it to come out.  The raise is
	 primPriority:floor:, which answers the priority it replaced in the
	 same step as the store, so a priority another process stored after
	 the look at `active priority' and before the raise -- it was then
	 still below the timing priority, so it was stored -- is the one put
	 back at the end, not lost under the one the look saw.  old is nil
	 until the raise is made, and the lowering is then not made either."
	| active old timing |
	<primitive: 196>
	active := Processor activeProcess.
	timing := Processor timingPriority.
	active priority >= timing ifTrue: [^AccessProtect critical: aBlock].
	^[old := active primPriority: timing floor: timing.
	  AccessProtect critical: aBlock] ensure: [
		(old notNil and: [active priority = timing]) ifTrue: [
			active priority: old]]
]

{ #category : '*Concurrency' }
Delay class >> holdingAccessProtectForSnapshot: aBlock thenGiveBack: clocksBlock [
	"Evaluate aBlock with AccessProtect held, as a snapshot holds it --
	 from preSnapshot: to postSnapshot:, across the write of the image --
	 and give the lock back however aBlock ends, after evaluating
	 clocksBlock, still holding it, for what postSnapshot: is to be handed
	 (see SystemDictionary>>snapshotAs:thenQuit:).  Answers what aBlock
	 answers.

	 The other way the lock is held, and a method of its own so that a
	 frame of it on a process's stack says the process holds the lock
	 (Bugs10 SCHED-5).  Process>>suspend lets a process found inside
	 holdingAccessProtect: finish the section before it is suspended
	 (Bugs09 SCHED-3), and knew that one holder only: snapshotAs:thenQuit:
	 took the lock in preSnapshot: and gave it back in postSnapshot:, from
	 its own frame, so a suspend that landed in the tens of milliseconds
	 the write and the changes copy take -- anywhere outside primitive 97
	 itself, during which the suspender is stopped with everyone else --
	 parked the saver holding the lock, and until somebody resumed it no
	 Delay in the image fired: 10 of 11 suspends of a process looping on
	 snapshotAs:thenQuit: left a 5 ms Delay unfired after 300 ms.  Here
	 the whole hold is one frame, from before the wait to after the
	 signal, and Process>>isInTimingSection looks for it as it looks for
	 holdingAccessProtect:.

	 The wait is the first thing inside the protected block and is marked
	 in a cell, as Semaphore>>critical: marks its own, so that the ensure:
	 gives the lock back only if this process got it: stopped while still
	 waiting, it did not; stopped the moment the wait returned,
	 Process>>noteMutexOwnerIn:waiting: marks the cell (Bugs07 SCHED-6).
	 Not raised to the timing priority as holdingAccessProtect: raises its
	 caller: the hold spans a collection and a write of the whole image,
	 and the saver is not to outrank everything for that long.

	 Marked 196 as holdingAccessProtect: is, so that the VM puts off its
	 own errors here too (Bugs10 SIDE-11; see holdingAccessProtect:): a
	 handler that waited on a Delay while the snapshot held the lock would
	 wait for good.  The room given is the same bounded room, so a
	 snapshot that runs out of it is told as before.

	 And an Error aBlock or clocksBlock raises is raised after the lock is
	 given back, not inside the hold (Bugs10 SIDE-11, the refusal raised
	 outside the section).  aBlock is the snapshot itself, which can fail
	 for its own reasons -- primitive 97 refused, the changes copy not put
	 in place, an OutOfMemory past the room above -- and raised inside, the
	 error reached its handler with AccessProtect held, where a handler
	 that waited on a Delay waited for good; raised in clocksBlock, inside
	 the unwind block, it also abandoned postSnapshot: before its own
	 ensure: was entered, and the lock was never given back at all.  So
	 each is caught where it is raised, the hold is finished and the lock
	 given back, and the first error caught is signalled again from here.
	 A handler outside that returns, retries or passes does what it did
	 before; one that resumes a resumable error resumes here, with what
	 this answers, and not inside the snapshot, which would mean running
	 its handler holding the lock.  Errors only: a Warning or Notification
	 is for resuming where it was raised, and the hold raises none."
	| held failure answer |
	<primitive: 196>
	held := Array new: 1.
	answer := [self preSnapshot: held.
		 [aBlock value] on: Error do: [:e | failure := e. e return: nil]]
		ensure: [(held at: 1) == true ifTrue: [ | clocks |
			clocks := [clocksBlock value] on: Error do: [:e |
				failure == nil ifTrue: [failure := e].
				e return: nil].
			self postSnapshot: clocks]].
	failure == nil ifFalse: [^failure signal].
	^answer
]

{ #category : '*Concurrency' }
Delay class >> initialize [
	"Set up the class variables and fork the timing process.  Once.

	 1983's runs whenever it is sent, and the class comment invites it:
	 `Delay initialize.'  Sent a second time in a running image it makes a
	 new TimingSemaphore, a new AccessProtect and a new SuspendedDelays,
	 and forks a second timing process -- so every process already waiting
	 on a Delay is waiting on a semaphore in a queue nothing looks at any
	 more, and the old timing process is parked on a semaphore the VM will
	 never signal again.  Nothing reports it; the waiters simply never
	 return (Bugs4 CHRON-9).

	 The guard is on the QUEUE and not on whether the class variables are
	 already set, because the bootstrap's class-initializer pass runs every
	 initializer twice -- with the text style built in between, and with
	 the first pass allowed to fail silently -- so `already set' is the
	 ordinary state on the pass that matters, and refusing there would
	 leave the image with no timing process at all.  A re-initialization
	 with an empty queue loses nothing: the old timing process is left
	 parked on the old TimingSemaphore, which is unreachable the moment
	 this method replaces it, so the collector takes both.

	 A re-initialization with a queue is refused, because there is no
	 harmless version of it: what a caller who sends this wants is a
	 working Delay, and the only way to give them one is to not have lost
	 the queue they are already waiting in."
	(ActiveDelay notNil or: [SuspendedDelays notNil and: [SuspendedDelays notEmpty]])
		ifTrue: [
			^self error: 'Delay is already initialized: re-initializing it would strand every process now waiting on a Delay'].
	TimingSemaphore := Semaphore new.
	AccessProtect := Semaphore forMutualExclusion.
	SuspendedDelays := SortedCollection sortBlock:
		[:oldDelay :addedDelay |
			oldDelay resumptionTime <= addedDelay resumptionTime].
	ActiveDelay := nil.
	self initializeTimingProcess
]

{ #category : '*Concurrency' }
Delay class >> snapshotClocks [
	"Both clocks at one instant, for postSnapshot: to measure a snapshot's
	 absence by: this VM's monotonic millisecond clock, which every
	 resumptionTime is a reading of, and the wall clock in milliseconds
	 since 1 January 1901, UTC.

	 The host's monotonic clock counts from when the MACHINE started, so
	 on its own it would mean nothing to the image that resumes a file --
	 another machine, or the same one after a reboot.  It is not on its
	 own: an image file of format 8 carries this VM's clock and the wall
	 clock as they stood at the write, and the loader makes the clock read
	 on from there plus the wall clock's time away, floored at none
	 (Bugs10 SCHED-10).  So for such a file the shift postSnapshot:
	 measures with this pair is about nothing -- the few milliseconds
	 between this reading and the write's, by both clocks alike -- and it
	 is kept for what it still does: an image of format 6 or 7, which
	 carries no clock and is loaded with none carried, has every delay
	 moved from the old machine's clock to this one's, as before.  A
	 resume on a host whose wall clock is behind the writer's measures a
	 negative time away, which postSnapshot: floors at none as the loader
	 does (Bugs10 SCHED-10, postSnapshot).  The wall clock is a fact about the world.
	 UTC, not `Time totalSeconds', which 1983 uses and which is corrected
	 for the local zone: an image saved before a daylight-saving change and
	 resumed after it would have every pending delay moved by an hour.
	 (Bugs10 SCHED-10, comment.)

	 Read once, by the run that writes the file, before the write, and
	 used only by a run that resumes it: there the pair says where both
	 clocks stood when the image left, and how long it was away is the
	 wall clock's to say.  Any time before the write will do, as nothing
	 the image does between moves one clock and not the other.  The run
	 that wrote the file does not use them (Bugs08 SCHED-8): the wall
	 clock is the machine's to set, and a step of it during the save --
	 a time server's, an administrator's, a laptop's resume -- read as
	 the image's absence moved every pending Delay of the running image
	 by the size of the step, a 3 s Delay sleeping 63 s after a step back
	 of a minute and an hour's step forward firing every one at once."
	^Array
		with: Time millisecondClockValue
		with: Time utcMicroseconds // 1000
]

{ #category : '*Concurrency' }
Delay class >> preSnapshot: aCell [
	"About to be written to a file: take AccessProtect, so that the queue
	 cannot change while the image is being written, and note in aCell
	 that it was taken.  postSnapshot: gives it back.

	 Marked through Semaphore>>waitAndMark:, as Semaphore>>critical:
	 marks, so that the caller's ensure: knows whether there is a lock to
	 give back -- and so that Process>>noteMutexOwnerIn:waiting: marks the
	 cell for a process stopped after the wait returned and before the
	 mark, which is the place SCHED-2's probe stops a process in: handed
	 the lock and taken off its ready list before it has run again.

	 Bugs07 SCHED-6.  This was `AccessProtect wait' followed by a walk of
	 the whole queue putting each resumption time on the wall clock, and
	 the ifCurtailed: that gave the lock back was entered only after both.
	 A process terminated anywhere in between -- handed the lock and
	 stopped on its ready list, or anywhere in the walk -- kept
	 AccessProtect for ever, and every Delay in the image waited on it:
	 `every process is blocked', the timing process among them, the same
	 fault Bugs6 SCHED-2 took out of Delay>>wait.  Stopped in the walk, it
	 also left the queue half on the wall clock, some resumption times
	 4*10^12 and never due.  So the lock is taken inside the caller's
	 protected block, and nothing is converted here at all: the queue is
	 written as it stands, on this VM's clock, and postSnapshot: moves it
	 by how far the clocks moved, in one pass that runs as an unwind
	 block, which a terminate lets finish."
	AccessProtect waitAndMark: aCell
]

{ #category : '*Concurrency' }
Delay class >> postSnapshot: clocks [
	"Written, or resumed: put every resumption time on this VM's clock,
	 resume whatever is already due, arm the timer, and give AccessProtect
	 back.  clocks is what snapshotClocks answered in the run that wrote
	 the file, for a run that resumed it, and nil for the run that wrote
	 it, whose queue is on this VM's clock already and stays as it is
	 (Bugs08 SCHED-8; see snapshotClocks).

	 Every delay is moved by one amount: how far this VM's clock has moved
	 since clocks was read, less how far the wall clock has.  That carries
	 each resumption time from the old VM's clock to this one's and takes
	 off the time the file sat on disk.  A time that has gone by is floored
	 at now: the honest reading of a delay whose time went by while the
	 image was not running is `due now', and resumeWhatIsDue, straight
	 after, acts on it.
	 One shift keeps the queue in order, so it needs no sorting again.
	 1983 converted each delay to the wall clock in preSnapshot and back
	 here, which is the same arithmetic done twice, reading the wall clock
	 in whole seconds: a snapshot that straddled a second's tick woke
	 every delay of the run that wrote it up to a second early.

	 The arming is the part 1983 could take for granted and this system
	 cannot.  The timer is in the VM, and an image resumed from a file gets
	 a new VM with no timer armed at all; the head of the queue is by then
	 a delay whose time went by while the file sat on disk.  Nothing woke
	 it: a fresh `wait' filed itself behind that head, no timer was
	 pending, and the VM stopped with `every process is blocked; nothing
	 can run' -- a hundred processes waiting on five-second Delays, saved
	 and reloaded seven seconds later, all dead (Bugs4 CHRON-2).

	 resumeWhatIsDue is exactly the right thing to send: it is the timing
	 process's own body, so a stale head is drained by the same code that
	 drains a live one, and it arms for whatever is left.  1983 sent
	 `ActiveDelay reactivate' instead, which arms for a head it does not
	 first check the time of.

	 THE WALL CLOCK'S TIME AWAY IS FLOORED AT NONE, as the image loader
	 floors it (Bugs10 SCHED-10, postSnapshot).  A host whose wall clock
	 is behind the writer's -- another machine set wrong, or one stepped
	 back since -- measures a negative time away, and the loader, which
	 makes the clock read on from the saved reading plus that time, takes
	 none rather than run the clock backwards; this took the negative
	 figure as it came, so the shift was the step back itself, and every
	 delay the file held was pushed later by it -- a five-second Delay
	 resumed on a host a day behind waited a day and five seconds.  With
	 the floor the two agree, and the shift for an image of format 8 is
	 about nothing whichever way the wall clock went."
	[ActiveDelay notNil ifTrue: [ | now shift |
		clocks notNil ifTrue: [
			now := Time millisecondClockValue.
			shift := now - (clocks at: 1)
				- ((Time utcMicroseconds // 1000 - (clocks at: 2)) max: 0).
			ActiveDelay shiftResumptionBy: shift notBefore: now.
			SuspendedDelays do: [:delay |
				delay shiftResumptionBy: shift notBefore: now]].
		self resumeWhatIsDue]]
			ensure: [AccessProtect signal]
]

{ #category : '*Concurrency' }
Delay class >> resumeWhatIsDue [
	"With AccessProtect held: resume every delay whose time has come, and
	 arm the timer for the earliest that has not -- or, with none left,
	 cancel it.

	 In an order that a pass cut short anywhere loses nothing (Bugs07
	 X-7): the timing process can be told OutOfMemory at any send here,
	 and it comes round again (timingLoopOn:).  The head is resumed
	 BEFORE it is replaced: replaced first, a pass stopped at `resume'
	 had taken it out of the queue and woken nobody, and its waiter slept
	 for ever.  Resumed first, a pass stopped after the resume finds it
	 at the head again next time, and resume is a no-op for a Delay no
	 longer waiting; its waiter, scheduling it again before then, takes
	 it off the head itself (schedule).  The cancel is what lets go a
	 retry the timing process armed for a pass that did not complete:
	 left with nothing waiting it would fire for a pass with nothing to
	 do, and a timer always pending is a run the scheduler never calls
	 blocked (Bugs07 SCHED-7); and while the retry was armed before every
	 pass, until Bugs10 SIDE-57, it would have fired, found nothing,
	 armed again and fired again for good."
	| now |
	now := Time millisecondClockValue.
	[ActiveDelay notNil and: [ActiveDelay resumptionTime <= now]] whileTrue: [
		ActiveDelay resume.
		ActiveDelay := SuspendedDelays isEmpty
			ifTrue: [nil]
			ifFalse: [SuspendedDelays removeFirst]].
	ActiveDelay notNil
		ifTrue: [ActiveDelay armTimer]
		ifFalse: [Processor signal: nil atTime: 0]
]

{ #category : '*Concurrency' }
Delay >> delaySemaphore [
	"The semaphore this Delay's waiter is suspended on.
	 Signalling it wakes that waiter without cancelling the delay, which is
	 what a watchdog wants on the path where the thing it was watching
	 finished in time."
	^delaySemaphore
]

{ #category : '*Concurrency' }
Delay >> wait [
	"Suspend the active process until my resumption time.

	 Nothing shared is changed until the timer is armed.  This used to
	 move the old ActiveDelay onto SuspendedDelays and then activate,
	 which stored ActiveDelay before arming; an armTimer that raised --
	 for a Float duration, or one wider than the primitive takes -- left
	 ActiveDelay pointing at a delay with no timer behind it, and every
	 later, shorter delay was filed behind it in SuspendedDelays, where
	 nothing would ever fire it (Bugs3 B12).  delay: now refuses what the
	 timer cannot count, so armTimer cannot raise; the order here is what
	 keeps the class variables consistent should it ever learn to.

	 Queueing and waiting are two methods: schedule is the first half,
	 on its own for a waiter that waits on a Semaphore of its own (see
	 delaySemaphore:)."
	"Retired on the way out however the wait ends.  Terminate runs unwind
	 blocks, so a process killed while waiting takes its Delay out of the
	 queue with it instead of leaving it there until its own time comes
	 (Bugs4 CHRON-6); and a waiter woken early by a direct signal on
	 delaySemaphore -- which is what valueWithin:onTimeout: does to retire
	 a watchdog -- takes it out too.  delayInProgress is already false on
	 the ordinary path, where the timing process cleared it before
	 signalling, so the ordinary wait pays one field read and no lock.

	 Queued inside the block the ensure: protects, not before it (Bugs10
	 SIDE-5).  `self schedule' came first, and an OutOfMemory or
	 RecursionDepthExceeded raised at the closure or the send of ensure:
	 after it left the Delay queued with nothing to retire it: it kept a
	 place in the queue and a timer armed until its time came, refused
	 every wait on it meanwhile as already waiting, and fired then on a
	 Semaphore nobody was waiting on, so that the next wait on the same
	 Delay returned at once.  Inside, the unwind block retires what this
	 wait got as far as queueing, and nothing if it never began: the cell
	 is marked as soon as the Delay is claimed for this wait
	 (scheduleMarking:), and retire takes out of the queue only what
	 is in it.  Marked, and not read off delayInProgress, because a second
	 process waiting on a Delay already waiting is refused by
	 scheduleMarking: with delayInProgress set by the first, and its unwind
	 block would have retired the first one's wait, which then slept for
	 good."
	| queued |
	queued := Array new: 1.
	[self scheduleMarking: queued. delaySemaphore wait]
		ensure: [((queued at: 1) == true and: [delayInProgress]) ifTrue: [self retire]]
]

{ #category : '*Concurrency' }
Delay >> schedule [
	"Put me in the queue, armed: my semaphore is signalled at my
	 resumption time, and nobody waits here.  The first half of wait, and
	 what Monitor>>waitForChangeWithin: sends after making its own wakeup
	 Semaphore mine (delaySemaphore:), so that one wait on that Semaphore
	 ends at a signal or at the time, whichever comes first (Bugs6
	 FILES-8).  Such a waiter sends retire when it is done, which is
	 nothing if my time has come already.  The class variables are
	 changed as wait's comment says.  The lock is held at the timing
	 priority (holdingAccessProtect:)."
	self scheduleMarking: nil
]

{ #category : '*Concurrency' }
Delay >> scheduleMarking: aCell [
	"schedule, marking aCell, an Array of one or nil, as soon as this
	 schedule has claimed me -- once it has set delayInProgress, and
	 before anything is queued -- so that an unwind block can tell a
	 schedule cut short after that from one refused before it, a Delay
	 already waiting, whose delayInProgress is somebody else's (Bugs10
	 SIDE-5, wait).  Nothing between the claim and the mark can be
	 refused: the return from claim allocates nothing, the store into the
	 block's temporary is a bytecode, == and the conditionals are compiled
	 inline, and at:put: is a primitive that does not activate.

	 Refused outside the section, not inside it (Bugs10 SIDE-11, the
	 refusal raised outside the section).  The section began with 1983's
	 `self setResumption', which raises `This Delay is already waiting'
	 for a Delay another wait has queued and `uninitialized Delay' for one
	 with neither a duration nor a time -- or, for one made with new,
	 NonBooleanReceiver, its delayInProgress being nil -- and raised
	 there, the error reached its handler with AccessProtect held and at
	 the timing priority: a handler that waited on a Delay, `[d wait] on:
	 Error do: [:e | (Delay forMilliseconds: 1) wait]' for a d already
	 waiting, waited for good on the lock its own process held, and the
	 image stopped with every process blocked.  The decision is still
	 setResumption's, made inside by claim, where no other wait can claim
	 me between the test and the claim; claim answers a refusal as a
	 sentence, nil for none, the section answers it, and the error is
	 raised here once holdingAccessProtect: has given the lock back and
	 put the priority back."
	| refusal |
	refusal := self class holdingAccessProtect: [ | why |
	 why := self claim.
	 why == nil ifTrue: [
	 aCell == nil ifFalse: [aCell at: 1 put: true].
	 ActiveDelay == self ifTrue: [
		"Still the head although no longer waiting: resumed by a pass
		 of the timing process that was cut short before it replaced
		 me (Bugs07 X-7; see resumeWhatIsDue).  Replaced here, so that
		 I am not the head and queued behind it at once."
		ActiveDelay := SuspendedDelays isEmpty
			ifTrue: [nil]
			ifFalse: [SuspendedDelays removeFirst]].
	 (ActiveDelay isNil or: [resumptionTime < ActiveDelay resumptionTime])
		ifTrue: [self activate]
		ifFalse: [
			"Filed behind the head, and the head re-armed anyway.  1983
			 armed the timer only when a delay BECAME the head, which
			 assumes the timer that was armed for the head is still
			 armed -- true within one run of the VM and false across a
			 snapshot, where the image comes back with a queue and the
			 VM comes back with no timer at all.  A wait that files
			 itself behind a stale head then armed nothing, no timer was
			 pending, and the VM stopped with every process blocked
			 (Bugs4 CHRON-2).  Re-arming is idempotent -- primitive 136
			 has one outstanding request and this replaces it with the
			 same one -- so the cost is a primitive call per wait and
			 the queue can no longer be left with nothing counting it."
			SuspendedDelays add: self.
			ActiveDelay armTimer]].
	 why].
	refusal == nil ifFalse: [self error: refusal]
]

{ #category : '*Concurrency' }
Delay >> claim [
	"Claim me for a wait -- set my resumption time and delayInProgress, as
	 1983's setResumption does -- and answer nil; or, if I cannot be
	 claimed, change nothing and answer why, as a sentence.  With
	 AccessProtect held, from scheduleMarking:, which raises the refusal
	 once the lock is given back (Bugs10 SIDE-11, the refusal raised
	 outside the section).  setResumption's two refusals, in its words: a
	 Delay another wait has claimed, and one with neither a duration nor a
	 time.  `== true', so that a Delay made with new, whose
	 delayInProgress is nil, is refused as uninitialized, which is what it
	 is, where setResumption's `delayInProgress ifTrue:' raised
	 NonBooleanReceiver.  setResumption is left as 1983 wrote it, raising,
	 for whoever sends it directly."
	delayInProgress == true ifTrue: [^'This Delay is already waiting'].
	delayDuration == nil
		ifTrue: [resumptionTime == nil ifTrue: [^'uninitialized Delay']]
		ifFalse: [resumptionTime := Time millisecondClockValue + delayDuration].
	delayInProgress := true.
	^nil
]

{ #category : '*Concurrency' }
Delay >> delaySemaphore: aSemaphore [
	"Signal aSemaphore when my time comes, instead of one of my own.

	 For a waiter with one Semaphore and two reasons to wake: a Monitor's
	 timed wait (waitForChangeWithin:) is woken by a signal on the
	 Semaphore it put on the waiters list, and by me on the same one, so
	 it waits once and nothing has to interrupt it -- which is what makes
	 an item taken in the moment the time runs out an item taken, not one
	 lost.  Before schedule, never after; and disable, which terminates
	 whoever waits on my semaphore, is not for a Delay made this way.

	 Refused here if it is not a Semaphore (Bugs10 SIDE-11, the refusal
	 raised outside the section): the Semaphore is signalled by resume,
	 inside the timing process's section, and anything else raised there,
	 a MessageNotUnderstood that reached the pass's handler with
	 AccessProtect held and cut the pass short."
	(aSemaphore isKindOf: Semaphore) ifFalse: [
		^self error: 'a Delay signals a Semaphore when its time comes, not '
			, aSemaphore printString].
	delaySemaphore := aSemaphore
]

{ #category : '*Concurrency' }
Delay >> activate [
	"Become the delay the timer is armed for, in front of the one that
	 was, which goes onto SuspendedDelays.  With AccessProtect held.
	 Armed first and published last, so that a delay the VM would not
	 time is never the delay everything else queues behind.

	 And the old head queued before I am published, so that it is never
	 in neither place (Bugs10 SIDE-10).  scheduleMarking: published me and
	 queued the old head after -- `displaced := ActiveDelay.  self
	 activate.  displaced isNil ifFalse: [SuspendedDelays add:
	 displaced]' -- and an OutOfMemory or RecursionDepthExceeded raised at
	 the add, at its sends or where the collection grows, left the
	 displaced head neither ActiveDelay nor queued: the wait cut short
	 retired me, which took me off the head and armed for whatever was
	 queued, and nothing would ever fire the one displaced, whose waiter
	 slept for good.  A 60-second Delay waited on by one process, displaced
	 over and over by zero-millisecond Delays waited on in a loop that
	 kept an object a turn, the table filled to within 600 entries of its
	 ceiling, was lost at 6 to 8 fills of 40, the OutOfMemory told at the
	 add, inside it, or at the send before it.  Now each step leaves the
	 queue whole if the next is refused.  Refused at the arm, nothing has
	 changed.  Refused at the add, the timer is armed for me while the old
	 head is still the head and queued nowhere else: it fires early, the
	 timing process finds nothing due and arms for the head again, and the
	 wait cut short retires me, which is in neither place, as nothing.
	 Past the add the rest is a store.  (The add is whole only because the
	 VM puts its own errors off inside this section, Bugs10 SIDE-11: an
	 OrderedCollection that makes room moves its slots and only then
	 makes the Array it clears the vacated ones with, so a refusal there
	 would leave the queue's slots moved and its indices not.)"
	self armTimer.
	ActiveDelay isNil ifFalse: [SuspendedDelays add: ActiveDelay].
	ActiveDelay := self
]

{ #category : '*Concurrency' }
Delay >> delay: millisecondCount [
	"Set my duration, checked.  1983 stored whatever it was given and
	 found out at armTimer, inside wait, with AccessProtect held and the
	 class variables half changed: `Delay forMilliseconds: 0.5' was a
	 doesNotUnderstand of digitLength on the Float and then no Delay in
	 the image ever returned (Bugs3 B12)."
	delayDuration := self class checkedMilliseconds: millisecondCount.
	delayInProgress := false.
	delaySemaphore := Semaphore new
]

{ #category : '*Concurrency' }
Delay >> resumption: millisecondCount [
	"Set the clock value I resume at, checked the same way."
	delayDuration := nil.
	resumptionTime := self class checkedClockValue: millisecondCount.
	delayInProgress := false.
	delaySemaphore := Semaphore new
]

{ #category : '*Concurrency' }
Delay class >> maximumMilliseconds [
	"The longest delay the timer can count: 2^29 - 1, six days and change.
	 The VM's millisecond clock wraps at 2^30, and primitive 136 reads a
	 target more than half a wrap ahead as already past -- so a longer
	 delay would not be refused, it would return at once."
	^536870911
]

{ #category : '*Concurrency' }
Delay class >> checkedMilliseconds: aNumber [
	"aNumber as a duration the timer can count, or an error that says why.

	 Rounded to the millisecond rather than truncated, because that is
	 the clock's grain and forSeconds: already rounds: half a millisecond
	 asked for is a millisecond, not nothing.  A negative duration is a
	 delay that is already over, and is zero."
	| count |
	aNumber isNumber ifFalse: [
		^self error: 'a Delay is made from a number of milliseconds, not ' , aNumber printString].
	count := aNumber rounded.
	count < 0 ifTrue: [^0].
	count > self maximumMilliseconds ifTrue: [
		^self error: 'a Delay of ' , count printString , ' milliseconds is longer than the timer can count (' , self maximumMilliseconds printString , ')'].
	^count
]

{ #category : '*Concurrency' }
Delay class >> checkedClockValue: aNumber [
	"aNumber as a value of the millisecond clock.

	 The upper bound this used to carry -- 2^30, where the Blue Book's
	 clock wraps -- was right when Time class>>millisecondClockValue
	 answered a wrapped clock and wrong the moment it stopped: the
	 documented way to build one of these is `Delay untilMilliseconds:
	 Delay millisecondClockValue + 1000', and on a machine up for a
	 fortnight that sum is over 2^30 and was refused as `not a value of
	 the millisecond clock' (Bugs4 CHRON-1).  Any non-negative Integer is
	 a value of the wide clock; how far ahead of NOW it is cannot be
	 checked here, because it is asked when the Delay is made and answered
	 when it waits, and armTimer clamps it then."
	| value |
	aNumber isNumber ifFalse: [
		^self error: 'a Delay resumes at a millisecond clock value, not ' , aNumber printString].
	value := aNumber rounded.
	value < 0 ifTrue: [
		^self error: value printString , ' is not a value of the millisecond clock'].
	^value
]

{ #category : '*Concurrency' }
Delay >> armTimer [
	"Ask the VM to signal TimingSemaphore at my resumption time.  There is
	 one request outstanding; this replaces it.

	 This is the only place left in the image that knows the millisecond
	 clock has a modulus.  Primitive 136 takes a four-byte target and the
	 VM compares it against the clock's low thirty bits, reading more than
	 half a wrap ahead as already past; resumptionTime is on the wide
	 clock, which does not wrap at all.  So the wait is worked out here, in
	 the wide arithmetic where it is a plain subtraction, and only the
	 target handed over is reduced.

	 Clamped at both ends before it is reduced.  A resumption time already
	 past arms for now, which fires at once and lets resumeWhatIsDue drain
	 it -- that is how a queue resumed from a snapshot with stale times
	 gets cleared.  One further ahead than the timer counts arms for the
	 furthest it does count, which fires, finds nothing due and re-arms:
	 the timing process's loop is written to take a signal as `look at the
	 clock', so a premature one is a wasted trip round it and not a bug.
	 Without the top clamp such a target would reduce to a time in the past
	 and fire immediately, over and over."
	| now remaining |
	now := Time millisecondClockValue.
	remaining := ((resumptionTime - now max: 0)
					min: self class maximumMilliseconds).
	Processor signal: TimingSemaphore atTime: now + remaining \\ 1073741824
]

{ #category : '*Concurrency' }
Delay >> reactivate [
	"After a snapshot: arm the timer again if I was waiting."
	delayInProgress ifTrue: [self armTimer]
]

{ #category : '*Concurrency' }
Delay >> shiftResumptionBy: milliseconds notBefore: now [
	"Move my resumption time by milliseconds, to no earlier than now, if
	 I am waiting.  With AccessProtect held; for postSnapshot:.

	 Answers quietly for a Delay that is not waiting, where 1983's
	 preSnapshot raised `This Delay is not waiting' -- out of the middle
	 of a class-side walk that held AccessProtect -- for nothing: a Delay
	 in the queue is by definition waiting, and one that is not is not in
	 it."
	delayInProgress ifTrue: [
		resumptionTime := resumptionTime + milliseconds max: now]
]

{ #category : '*Concurrency' }
Delay >> resume [
	"My time has come: release my waiter.  With AccessProtect held.  Once:
	 a Delay no longer waiting -- resumed already, by a pass of the timing
	 process cut short after it (Bugs07 X-7), or retired -- signals
	 nothing, since a second signal would end its waiter's next wait at
	 once."
	delayInProgress ifFalse: [^self].
	delayInProgress := false.
	delaySemaphore signal
]

{ #category : '*Concurrency' }
Delay >> retire [
	"Take me out of the queue.  Wakes nobody and terminates nobody.

	 This is disable's first half, split out because it is what an ended
	 wait needs: the waiter is already gone, or already awake, and all
	 that is left is a Delay in the queue with nobody behind it.  Left
	 there it costs its Semaphore and its entry until its own time comes,
	 which for a `Delay maximumMilliseconds' is six days, and every wait
	 in between pays for it in the sorted insert (Bugs4 CHRON-6).

	 The head is replaced and the timer re-armed for whatever is behind
	 it, so retiring the delay everything else is queued behind does not
	 leave the queue with nothing counting it.

	 And retiring the LAST delay cancels the timer (Bugs07 SCHED-7).  It
	 used to leave it armed for the delay just taken out, and an armed
	 timer is what the scheduler reads as `a wait somebody will end':
	 it will not say that every process is blocked while one is
	 pending.  So the queue was empty and the verdict still held off for
	 the rest of the retired delay's term -- after every timed socket
	 wait that ended early, which is every successful timed read, and
	 after a process terminated in one.  A five-minute read that
	 answered in a millisecond kept an image that had then really
	 stopped silent for five minutes, which is the silence CHRON-6
	 retired the watchdog to end.  The cancel is safe for the reason the
	 timing process is: every arm and this cancel happen with
	 AccessProtect held, so no arm for a newer head can be undone by it,
	 and a signal the timer had already sent before the cancel finds
	 ActiveDelay nil, or a head not yet due that it re-arms for, and is a
	 wasted trip round the loop.  The lock is held at the timing
	 priority (holdingAccessProtect:).

	 `== true', so that retiring a Delay made with new, whose
	 delayInProgress is nil -- `Delay new disable' -- is nothing, as for
	 any Delay not waiting, rather than a NonBooleanReceiver raised
	 inside the section, which reached its handler with AccessProtect
	 held (Bugs10 SIDE-11, the refusal raised outside the section)."
	self class holdingAccessProtect: [
		delayInProgress == true ifTrue: [
			delayInProgress := false.
			ActiveDelay == self
				ifTrue: [
					ActiveDelay := SuspendedDelays isEmpty
						ifTrue: [nil]
						ifFalse: [SuspendedDelays removeFirst].
					ActiveDelay notNil
						ifTrue: [ActiveDelay armTimer]
						ifFalse: [Processor signal: nil atTime: 0]]
				ifFalse: [self leaveQueue]]]
]

{ #category : '*Concurrency' }
Delay >> leaveQueue [
	"With AccessProtect held: take me out of SuspendedDelays, where I am
	 queued behind the head.

	 Bugs07 X-9.  Found by a binary search on my resumption time, which
	 is what the queue is sorted by, and then by identity among the
	 delays due in the same millisecond.  This was `SuspendedDelays
	 remove: self ifAbsent: []', a walk from the front comparing each
	 delay with = in the interpreter: the one operation on the queue that
	 was not a binary search and a move in C, and the one every timed
	 wait that ends early does -- on a server, every socket read answered
	 before its timeout.  Ten thousand pending delays retired in random
	 order took ten seconds on one worker; they take a third of one.

	 The queue stays a sorted collection rather than becoming a heap:
	 adding is a binary search and one move in C, taking the head is
	 removeFirst, and taking any other delay out is this, so a heap would
	 buy nothing and cost every Delay a slot for its place in it.

	 The walk is kept for a delay not found where its time says.  Nothing
	 moves a queued delay's time but postSnapshot:, which moves them all
	 by one amount and keeps the order; a delay that is somehow out of
	 place is still taken out, not left in the queue."
	| low high mid index |
	low := 1.
	high := SuspendedDelays size.
	[low <= high] whileTrue: [
		mid := low + high // 2.
		(SuspendedDelays at: mid) resumptionTime < resumptionTime
			ifTrue: [low := mid + 1]
			ifFalse: [high := mid - 1]].
	index := low.
	[index <= SuspendedDelays size
		and: [(SuspendedDelays at: index) resumptionTime = resumptionTime]]
			whileTrue: [
				(SuspendedDelays at: index) == self ifTrue: [
					SuspendedDelays removeIndex: index.
					^self].
				index := index + 1].
	SuspendedDelays remove: self ifAbsent: []
]

{ #category : '*Concurrency' }
Delay >> disable [
	"Terminate the process waiting on me, and take me out of the queue.
	 The timer is left armed for the head: a signal that finds nothing due
	 is ignored.

	 The two halves are done in that order and NOT under one hold of
	 AccessProtect.  terminateProcess terminates the waiter, terminate
	 runs the unwind blocks of the process it terminates, and the block
	 wait leaves behind asks to retire this very Delay -- which wants the
	 lock.  Holding it across the terminate, as this method used to,
	 deadlocked the terminator against the process it was killing.
	 Retiring first also clears delayInProgress, so the waiter's own
	 unwind block finds nothing to do."
	self retire.
	delaySemaphore terminateProcess
]
