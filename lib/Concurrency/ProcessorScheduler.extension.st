"
Asking the system about the workers underneath it.

Processor>>activeProcess reads one instance variable, and one variable
cannot answer a question that now has a different answer per thread.  The
variable stays -- a snapshot carries it, and a freshly loaded image has
nothing else to say -- but these ask the VM, which asks the caller.
"
Extension { #name : 'ProcessorScheduler' }

{ #category : '*Concurrency' }
ProcessorScheduler >> activeProcess [
	"The process THIS worker is running.  Falls back to the instance
	 variable, which is what a single-threaded image has always used and
	 what a snapshot carries."
	<primitive: 241>
	^activeProcess
]

{ #category : '*Concurrency' }
ProcessorScheduler >> activeWorkerIndex [
	"Which worker is asking, counting from zero.  Answers 0 when nothing
	 is running in a worker pool at all, which is the honest answer for a
	 single-threaded image rather than an error."
	<primitive: 243>
	^0
]

{ #category : '*Concurrency' }
ProcessorScheduler >> workerCount [
	"How many native threads are running Smalltalk.  One, if no pool has
	 been started."
	<primitive: 244>
	^1
]

{ #category : '*Concurrency' }
ProcessorScheduler >> primRemoveReadyProcess: aProcess [
	"Take aProcess off the ready list it is waiting on, and answer whether
	 it was there.  Fails, and answers false, if there is no VM support."
	<primitive: 252>
	^false
]

{ #category : '*Concurrency' }
ProcessorScheduler >> primFirstReadyProcessAt: aPriority [
	"The first process waiting for the processor at that priority, or nil."
	<primitive: 253>
	^nil
]

{ #category : '*Concurrency' }
ProcessorScheduler >> remove: aProcess ifAbsent: aBlock [
	"Remove aProcess from the list on which it is waiting for the
	 processor.  If it is not waiting, evaluate aBlock.

	 The 1983 version walked quiescentProcessLists from here, field by
	 field, with no lock and no idea that another worker might be walking
	 the same chain.  Asking the VM does the same job under the same lock
	 every other list operation takes -- and it is what lets the VM keep
	 the ready processes somewhere other than that one array, which is the
	 prerequisite for ever splitting them per worker."
	(self primRemoveReadyProcess: aProcess) ifFalse: [^aBlock value].
	^aProcess
]

{ #category : '*Concurrency' }
ProcessorScheduler >> suspendFirstAt: aPriority ifNone: noneBlock [
	"Suspend the first Process waiting to run at aPriority.  If none is
	 waiting, evaluate noneBlock."
	| first |
	first := self primFirstReadyProcessAt: aPriority.
	first isNil ifTrue: [^noneBlock value].
	^first suspend
]

{ #category : '*Concurrency' }
ProcessorScheduler >> forkParallel: aBlock [
	"Run aBlock as its own Process and answer a Promise for its value.

	 fork answers nothing and swallows what the block raises, which is
	 tolerable when a green process is a background chore and not when it
	 is a share of a computation somebody is waiting on.  This answers a
	 Promise instead, so the value comes back and so does the failure --
	 in the process that asks for it, which is the one able to act.

	 Where it RUNS is the scheduler's business.  This says the work may
	 proceed independently, not which native thread takes it.

	 The unwind block is not belt and braces.  `on: Error do:' settles the
	 promise for a task that RAISES; a task that is TERMINATED raises
	 nothing, and Bugs4 PROC-3 is what that cost: the promise stayed pending
	 for ever, and Promise>>value -- and parallelCollect:, which asks every
	 promise -- waited on a process that no longer existed, with no timeout
	 and no diagnostic.  terminate runs the unwind blocks of the process it
	 ends, so an unwind block here is reached on that path as well as on a
	 non-local return out of the block, and breakIfUnsettled: says nothing
	 when the two lines above have already had their say.

	 An error the block does not handle is also REPORTED, where it is
	 raised, as fork's is (Bugs07 X-29).  It was only kept in the promise,
	 and a promise nobody asks for keeps it for ever: `Processor
	 forkParallel: [1/0]' said nothing at all where `[1/0] fork' printed
	 ZeroDivide, and a share of a computation that failed that way left
	 whoever was counting the shares waiting, with nothing to say why.
	 Nothing here can know whether the promise will be asked for, so the
	 report is made either way; an asker that then handles the error has
	 had it reported once already.  forkParallel:reportingErrors: with
	 false is for an asker that will always ask, as parallelCollect: does."
	^self forkParallel: aBlock reportingErrors: true
]

{ #category : '*Concurrency' }
ProcessorScheduler >> forkParallel: aBlock reportingErrors: aBoolean [
	"Run aBlock as its own Process and answer a Promise for its value,
	 reporting what it raises and does not handle when aBoolean is true.

	 The report is the one an unhandled error gets, made by passing the
	 error on from the handler that caught it, once the promise holds it:
	 there is no handler further out on a process this has just made, so
	 it reaches Error>>defaultAction as it would have with no handler here
	 at all.  The line goes to the standard error, the notifier opens
	 where there is a screen for it, and the unwinding runs every unwind
	 block down to this one's.  That is something torn down, so by fork's rule
	 the process then ENDS rather than carrying on from the failed send --
	 as it must here, because the promise already holds the failure, and a
	 block that went on would only have a second answer that a settled
	 promise refuses.  The promise is settled first, so an asker is never
	 kept waiting by the report.  (An `on: UnhandledError do:' inside the
	 block never sees the error, now or before: the `on: Error do:' here
	 takes it first, and a handler runs where its own on:do: stands, out
	 of reach of the handlers inside the block.)

	 With false, the error goes to the asker alone: the promise holds it
	 and the process ends, and nothing is said unless the asker says it.

	 Every failure is the asker's, a failed assertion among them (Bugs10
	 KERNB-13, termination guard).  TestFailure is an Exception and not
	 an Error, and went past `on: Error do:': unhandled on the task's
	 process it was reported there and ended it, the ensure: broke the
	 promise with the text below, and a test asserting inside
	 parallelCollect: was counted an ERROR about a promise where the
	 assertion was a failure.  AnyFailure takes it, the promise holds it,
	 and value raises it in the asker, where the test's runner takes it
	 as the failure it is.

	 The unwind frame is made here, by the process asking, and the
	 task's process starts life inside it (Bugs10 SIDE-9).  Written
	 `[[...] ensure: [...]] fork', the task's process made its block's
	 activation, the two closures and the ensure: frame before it was
	 inside the ensure:, and an OutOfMemory told at any of them was
	 raised with no ensure: and no on:do: in sight: reported, and, with
	 nothing torn down, the process carried on from the failed send with
	 nil and ended having settled nothing, and the asker's value waited
	 for good -- one trial in forty of a sweep that fills the table and
	 then forks tasks until it is told, Bugs4 PROC-3's fault by another
	 road.  A task terminated before it first ran ended the same way,
	 since a terminate runs the unwind blocks of frames that exist.
	 newProcessIfCurtailed: builds the frame before the process exists,
	 so an error at the task's first allocation is raised inside it, a
	 terminate finds it, and an error in building it is raised here, to
	 the asker, before there is a task at all.  An ifCurtailed: where
	 this was an ensure:, because the task's every normal end settles
	 the promise -- the block's value fulfils it, and a handler that
	 finishes has broken it -- and breakIfUnsettled: had nothing to do
	 there: run anyway, through runUnwindBlock, it was what the frame
	 built by hand is paid for with.

	 The handler settles only what nothing has settled (Bugs10 SIDE-13).
	 It sent signalError:, which refuses a settled promise, and the
	 promise can be settled when the handler runs: an error the VM puts
	 off in the unwind blocks that let the monitor go once fulfill: has
	 settled it is raised at the first activation after them, still
	 inside this on:do:, and so was one raised in fulfill:'s wake while
	 it settled before it woke.  The handler then raised `Promise is
	 already settled', which was reported in place of the error that
	 came, and the error itself was not.  A promise fulfilled before the
	 error keeps its value, which its askers have or will have; the
	 error is reported as any other."
	| promise |
	promise := Promise new.
	([[promise fulfill: aBlock value]
		on: AnyFailure
		do: [:e |
			promise breakIfUnsettled: e.
			aBoolean ifTrue: [e pass]]]
			newProcessIfCurtailed: [promise breakIfUnsettled: (Error new messageText:
				'the process computing this Promise ended without settling it')]) resume.
	^promise
]

{ #category : '*Concurrency' }
ProcessorScheduler >> parallelCollect: aCollection do: aBlock [
	"Evaluate aBlock for each element, possibly at the same time, and
	 answer the results in order.  Every promise is asked for, so a
	 failure anywhere arrives here rather than being lost -- which is why
	 the tasks do not report their errors themselves: the first failure in
	 order is raised here, and reported here if nothing here handles it."
	| promises |
	promises := aCollection collect: [:each |
		self forkParallel: [aBlock value: each] reportingErrors: false].
	^promises collect: [:each | each value]
]

{ #category : '*Concurrency' }
ProcessorScheduler >> activePriority [
	"The priority of the process THIS worker is running.

	 1983 read the activeProcess instance variable, which several workers
	 running processes leave holding whichever switched last.  Every fork
	 asks this for the new process's priority, so a process forked on one
	 worker took the priority of a process on another -- the timing
	 process's, sometimes -- and ran ahead of everything it should have
	 waited behind."
	^self activeProcess priority
]

{ #category : '*Concurrency' }
ProcessorScheduler >> terminateActive [
	"Terminate the process THIS worker is running.

	 1983 terminated the activeProcess instance variable's process, which
	 on cores is whichever switched last, on any worker.  Processor yield
	 forks a helper that ends by sending this, so with twenty-four workers
	 yielding at once the helpers were terminating each other's callers:
	 a Delay waited on twice, a mutual-exclusion Semaphore signalled by a
	 process that had never taken it, and a worker's run ending inside
	 somebody else's yield.  Sixteen workers never showed it and
	 twenty-four always did."
	self activeProcess terminate
]

{ #category : '*Concurrency' }
ProcessorScheduler >> yield [
	"Give other Processes at my priority a chance to run.

	 Primitive 167, this system's own implementation of Squeak's number:
	 the VM parks the active process at the end of its ready list and
	 switches to whatever is ready, or does nothing when nothing is.
	 1983's body -- fork a helper that signals a semaphore, then wait on it
	 -- is kept as the fallback.  It creates a process per call whose block
	 context is shared between the caller and the helper, and on many
	 workers that sharing was the last fault left after every semaphore
	 race had been closed: thirty-one workers yielding in a loop failed
	 one run in two.  The primitive shares nothing."
	<primitive: 167>
	| semaphore |
	semaphore := Semaphore new.
	[semaphore signal] fork.
	semaphore wait
]

{ #category : '*Concurrency' }
ProcessorScheduler >> highestPriority: newHighestPriority [
	"The number of priority levels is fixed (Bugs10 SCHED-8).

	 1983's method, the Blue Book's protocol for changing it, had three
	 faults in fourteen lines.  Its guard asked anyProcessesAbove:, which
	 answered whether NO process stood above the new top, so a shrink was
	 refused exactly when it was safe and accepted when processes stood
	 above -- and one always does here, the Delay timing process at 8:
	 `Processor highestPriority: 6' was accepted, the timing process was
	 dropped the next time it was made ready (SCHED_sleep queues nothing on
	 a list that is not there), and from then on no Delay fired, and
	 Delay>>wait itself raised `priority too high' from holdingAccessProtect:.
	 It counted dead processes as well as live ones.  And a grow filled the
	 new lists from the old size rather than one past it, so the old top
	 list was replaced by an empty one and a process ready on it was never
	 run.  Done right it is still a become: of the Array every worker reads
	 its ready lists from, raced by any fork or priority: on another worker
	 between the check and the swap.  Nothing in this system changes the
	 number of levels, so the request is refused, and asking for the number
	 there is already is answered as done."
	newHighestPriority = self highestPriority ifTrue: [^self].
	^self error: 'the number of priority levels is fixed at ',
		self highestPriority printString
]

{ #category : '*Concurrency' }
ProcessorScheduler >> anyProcessesAbove: aPriority [
	"Whether a live process has a priority above aPriority (Bugs10 SCHED-8).

	 1983 answered the opposite -- `(... select: [...]) isEmpty', true when
	 there were none -- and counted processes that had ended and were not
	 yet collected.  A process that has ended has no suspendedContext; the
	 one asking is live whatever its field says."
	^(Process allInstances
		detect: [:each |
			each priority > aPriority
				and: [each suspendedContext notNil or: [each == self activeProcess]]]
		ifNone: [nil]) notNil
]

{ #category : '*Concurrency' }
ProcessorScheduler >> signal: aSemaphore atTime: timeInterval [
	"Signal aSemaphore when the millisecond clock reaches timeInterval, an
	 Integer, or with aSemaphore nil cancel the request outstanding; there
	 is one, and this replaces it.  Primitive 136, which takes the value
	 as a SmallInteger, and 1983's body when the primitive fails, for a
	 value of any other kind, which spells the number out in four bytes
	 for primitive 100 as 1983 did.

	 A primitive, and not 1983's method, because the Delay timing process
	 arms its retry with this before anything else can be refused -- then
	 before every pass, outside the pass's protection, and since Bugs10
	 SIDE-57 as the first act of the handler a pass that did not complete
	 reaches -- on the promise that it makes no object and so cannot be
	 refused (Bugs07 X-7), and the promise was false (Bugs10 SIDE-32).
	 1983's signal:atTime: is Smalltalk: it activates digitLength, negative
	 and digitAt: four times and makes a ByteArray before it reaches
	 primitive 100, and every one of those is an activation or an
	 allocation the VM refuses with OutOfMemory while another process
	 holds the object table full.  Refused there, the retry was never
	 armed and the tick that had woken the timing process was spent: with
	 the loop's handler around it (Bugs10 SIDE-31) the process went back to
	 its wait with no tick coming, the head of the queue already due, and
	 every Delay in the image waited for good -- the timer's own trace of
	 SIDE-15's sweep shows the last tick delivered to the timing process
	 and its next wait made with no arm between, and every run of the
	 sweep stopped so, after two to eleven of its twenty trials.  Before
	 SIDE-31 the same refusal ended the timing process, the commoner of
	 SIDE-31's two shapes.  As a primitive the arm is one call that
	 allocates nothing and activates nothing, so there is nothing to
	 refuse, on the timing process or anywhere else: Delay>>armTimer and
	 every cancel of the timer in the queue's section send it too, where
	 the VM puts its errors off but the section had to be given room for
	 the ByteArray and the five activations."
	| milliseconds |
	<primitive: 136>
	(timeInterval digitLength > 4 or: [timeInterval negative])
		ifTrue: [^self error: 'Can''t convert time to double word'].
	milliseconds := ByteArray new: 4.
	milliseconds at: 1 put: (timeInterval digitAt: 1).
	milliseconds at: 2 put: (timeInterval digitAt: 2).
	milliseconds at: 3 put: (timeInterval digitAt: 3).
	milliseconds at: 4 put: (timeInterval digitAt: 4).
	^self signal: aSemaphore atMilliseconds: milliseconds
]
