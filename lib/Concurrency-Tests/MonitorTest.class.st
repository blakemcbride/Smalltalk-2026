"
Monitor, single-threaded: the re-entry it promises, and the depth a
waiter must give up.  Bugs3 B60 found the promise unkept -- critical:
was a Mutex's, and a Mutex refuses its holder -- and these hold the
shape of the fix where any profile can run them.
"
Class {
	#name : 'MonitorTest',
	#superclass : 'TestCase',
	#category : 'Concurrency-Tests'
}

{ #category : 'tests' }
MonitorTest >> testCriticalIsReentrant [
	| m |
	m := Monitor new.
	self assert: (m critical: [m critical: [m critical: [#deep]]]) equals: #deep
]

{ #category : 'tests' }
MonitorTest >> testTheOutermostExitReleases [
	| m |
	m := Monitor new.
	m critical: [m critical: [self assert: m isHeldByActiveProcess]].
	self deny: m isHeldByActiveProcess.
	"And through an exception out of the inner block."
	[m critical: [m critical: [Error new signal: 'out']]] on: Error do: [:e | nil].
	self deny: m isHeldByActiveProcess.
	self assert: (m critical: [#free]) equals: #free
]

{ #category : 'tests' }
MonitorTest >> testWaitForChangeGivesUpTheWholeDepth [
	"A waiter two levels in must let the signaller into the monitor, or
	 nothing could ever change; and it must come back two levels in."
	| m log p |
	m := Monitor new.
	log := OrderedCollection new.
	p := [m critical: [m critical: [
		m waitUntil: [log includes: #go].
		log add: (m isHeldByActiveProcess ifTrue: [#wokenHolding] ifFalse: [#wokenFree])]]] fork.
	Processor yield.
	m critical: [log add: #go. m signalAll].
	Processor yield.
	self assert: log asArray equals: #(#go #wokenHolding).
	self deny: m isHeldByActiveProcess
]

{ #category : 'tests' }
MonitorTest >> testAnotherProcessIsKeptOut [
	| m log p |
	m := Monitor new.
	log := OrderedCollection new.
	m critical: [
		p := [m critical: [log add: #in]] fork.
		Processor yield.
		log add: #stillOut].
	Processor yield.
	self assert: log asArray equals: #(#stillOut #in)
]

{ #category : 'tests' }
MonitorTest >> testATimedWaitOutlastsAResumedException [
	"waitUntil:within: took waitForChangeWithin:'s false for the time
	 running out, and a resumed exception in the wait answers false too,
	 so `q nextWithin: 600 ifNone: [#none]' poked at 50 ms gave up at
	 50 ms (Bugs10 KERNB-7).  The wait goes on to its deadline, or to an
	 item."
	| q m done got waited mid p |
	q := SharedQueue new.
	m := Monitor new.
	got := Array new: 2.
	waited := Array new: 2.
	done := Semaphore new.
	p := [| t0 |
		t0 := Time millisecondClockValue.
		got at: 1 put: ([q nextWithin: 600 ifNone: [#none]]
			on: Warning do: [:e | e resume]).
		waited at: 1 put: Time millisecondClockValue - t0.
		done signal] fork.
	(Delay forMilliseconds: 50) wait.
	p signalException: (Warning new messageText: 'poke').
	(Delay forMilliseconds: 150) wait.
	mid := got first.
	done wait.
	self assert: mid isNil.
	self assert: got first equals: #none.
	self assert: waited first >= 550.
	p := [| t0 |
		t0 := Time millisecondClockValue.
		got at: 2 put: ([m critical: [m waitUntil: [false] within: 400]]
			on: Warning do: [:e | e resume]).
		waited at: 2 put: Time millisecondClockValue - t0.
		done signal] fork.
	(Delay forMilliseconds: 50) wait.
	p signalException: (Warning new messageText: 'poke').
	done wait.
	self assert: got last equals: false.
	self assert: waited last >= 350.
	p := [(Delay forMilliseconds: 100) wait. q nextPut: #item] fork.
	self assert: (q nextWithin: 2000 ifNone: [#none]) equals: #item.
	self assert: (SharedQueue new nextWithin: 30 ifNone: [#none]) equals: #none
]
