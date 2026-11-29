"
Stopping a process from outside it: what terminate, suspend, resume and
signalException: do to a process that is waiting or ready.  Bugs3 B3, B13
and B16 are the faults; the half of B16 that needs a process running on
another core is tests/unit/test_parallel_shared.c, because a process
spinning on the one worker a test run has would never give this test the
processor back.

Each test says what state its forked process is to be in, and waits for
that state rather than assuming it (Bugs10 SIDE-36).  These tests were
written for one worker, where `Processor yield' parks this process at the
end of its ready list and takes the forked one, which runs until it waits
and hands the worker back -- so one yield was taken to mean `the fork has
reached its wait', and the absence of one to mean `the fork has not run'.
Under -serve neither holds: a yield on a pool hands this process to the
next idle worker at once, beside the fork rather than after it, and a
process made ready is taken by an idle worker before the next bytecode
here.  Run there on two and eight workers, the suite failed in every run --
testSignalExceptionReachesAWaitingProcess looked at its log before the fork
had run its handler, testTerminateReleasesAMutex asked whether the Mutex
was held before the fork had taken it, testTerminateAReadyProcess found
that its `ready' process had already run -- one, two or three tests of
eleven, a different set each time.

So a process that is to be WAITING is waited for: waitUntil: yields until
the Semaphore it waits on has it linked -- a waiter is parked before it is
linked, so a linked process is a waiting one -- or until whatever else
marks the state has happened, for five seconds at most, and the test's
assertions then say what they said.  And a process that is to be READY,
made ready and never run, is made inside withEveryWorkerBusyDo:, where
every other worker of the pool runs a process of this one's priority until
the block returns, and nothing preempts at an equal priority: a process
forked there is ready and nobody takes it, as on one worker.  On one
worker both cost nothing: the first yield finds the fork's state reached,
and there is no other worker to keep busy.
"
Class {
	#name : 'ProcessTest',
	#superclass : 'TestCase',
	#category : 'Concurrency-Tests'
}

{ #category : 'running' }
ProcessTest >> waitUntil: aBlock [
	"Yield until aBlock answers true, or for five seconds at most, and
	 answer whether it did.  How a test lets its forked process reach the
	 state it is to be in: see the class comment.  Read on the clock and
	 not with a Delay, which some of these tests' processes would be
	 waiting beside."
	| deadline |
	deadline := Time millisecondClockValue + 5000.
	[aBlock value] whileFalse: [
		Time millisecondClockValue > deadline ifTrue: [^false].
		Processor yield].
	^true
]

{ #category : 'running' }
ProcessTest >> withEveryWorkerBusyDo: aBlock [
	"Evaluate aBlock with this process raised to a priority above the
	 user's and every other worker of the pool running a process of that
	 priority, so that a process aBlock forks there is ready and stays
	 ready: no worker is idle to take it, and an equal priority does not
	 preempt.  The other workers' processes spin on a flag until aBlock
	 has returned, however it ends, and this process's priority is put
	 back.  On one worker there are none, and aBlock runs at the raised
	 priority alone.  See the class comment (Bugs10 SIDE-36).

	 Each spinner signals as it starts, and this process waits for every
	 signal before aBlock runs: forked, a spinner is only ready, and an
	 idle worker takes it; once all have signalled, each is on a worker of
	 its own.  The spin is a loop on a variable, which makes nothing and
	 reaches a safepoint at every backward jump."
	| active old high others started go |
	active := Processor activeProcess.
	old := active priority.
	high := Processor highIOPriority.
	others := Processor workerCount - 1.
	started := Semaphore new.
	go := false.
	^[active priority: high.
	  others timesRepeat: [[started signal. [go] whileFalse: []] forkAt: high].
	  others timesRepeat: [started wait].
	  aBlock value]
		ensure: [
			go := true.
			active priority: old]
]

{ #category : 'tests' }
ProcessTest >> testTerminateRunsTheEnsureBlocks [
	| log sem p |
	log := OrderedCollection new.
	sem := Semaphore new.
	p := [[[sem wait. log add: #after] ensure: [log add: #inner]]
			ensure: [log add: #outer]] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	p terminate.
	self assert: log asArray equals: #(#inner #outer).
	self assert: p suspendedContext isNil.
	"A second terminate has nothing left to run."
	p terminate.
	self assert: log asArray equals: #(#inner #outer)
]

{ #category : 'tests' }
ProcessTest >> testTerminateReleasesAMutex [
	| m sem p |
	m := Mutex new.
	sem := Semaphore new.
	p := [m critical: [sem wait]] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	self assert: m isHeld.
	p terminate.
	self deny: m isHeld.
	self assert: (m critical: [#acquired]) equals: #acquired
]

{ #category : 'tests' }
ProcessTest >> testTerminateAReadyProcess [
	"One that has never run: on its ready list, with the context it was
	 made with."
	| ran p |
	ran := false.
	self withEveryWorkerBusyDo: [
		p := [ran := true] fork.
		p terminate].
	Processor yield.
	self deny: ran.
	self assert: p suspendedContext isNil
]

{ #category : 'tests' }
ProcessTest >> testAProcessThatEndsIsTerminated [
	| p |
	p := [3 + 4] fork.
	self assert: (self waitUntil: [p suspendedContext isNil]).
	self should: [p resume] raise: Error
]

{ #category : 'tests' }
ProcessTest >> testResumingATerminatedProcessRaises [
	| sem p |
	sem := Semaphore new.
	p := [sem wait] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	p terminate.
	self should: [p resume] raise: Error.
	self assert: ([p resume. nil] on: Error do: [:e | e messageText])
		equals: 'cannot resume a process that has terminated'
]

{ #category : 'tests' }
ProcessTest >> testResumingTheActiveProcessRaises [
	self assert: ([Processor activeProcess resume. nil] on: Error do: [:e | e messageText])
		equals: 'cannot resume a process that is running'
]

{ #category : 'tests' }
ProcessTest >> testResumingAWaitingProcessRaises [
	| sem p |
	sem := Semaphore new.
	p := [sem wait] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	self assert: ([p resume. nil] on: Error do: [:e | e messageText])
		equals: 'cannot resume a process that is already waiting'.
	p terminate
]

{ #category : 'tests' }
ProcessTest >> testSuspendAndResumeAReadyProcess [
	| log p |
	log := OrderedCollection new.
	self withEveryWorkerBusyDo: [
		p := [log add: #ran] fork.
		p suspend.
		Processor yield.
		log add: #between.
		p resume].
	self assert: (self waitUntil: [log size = 2]).
	self assert: log asArray equals: #(#between #ran)
]

{ #category : 'tests' }
ProcessTest >> testSuspendRefusesASemaphoreWaiter [
	"As 1983 refused it: taken out of its wait and resumed, the process
	 would go on past the wait as though the signal had come."
	| sem p |
	sem := Semaphore new.
	p := [sem wait] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	self should: [p suspend] raise: Error.
	p terminate
]

{ #category : 'tests' }
ProcessTest >> testSignalExceptionReachesAWaitingProcess [
	| sem p log |
	sem := Semaphore new.
	log := OrderedCollection new.
	p := [[sem wait. log add: #after] on: Error do: [:e | log add: e messageText]] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	p signalException: (Error new messageText: 'cut short').
	self assert: (self waitUntil: [p suspendedContext isNil]).
	self assert: log asArray equals: #('cut short')
]

{ #category : 'tests' }
ProcessTest >> testTerminateAProcessInsideACriticalSectionOfAnotherSemaphore [
	"The waiter is taken off its Semaphore under the Semaphore's lock;
	 a signal afterwards is an excess for the next waiter, not a signal
	 lost to a dead process."
	| sem p got |
	sem := Semaphore new.
	p := [sem wait] fork.
	self assert: (self waitUntil: [sem isEmpty not]).
	p terminate.
	sem signal.
	got := false.
	[sem wait. got := true] fork.
	self assert: (self waitUntil: [got])
]
