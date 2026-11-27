"
What happened when a suite ran: how many tests, how many passed, and which
of the rest failed as against which broke.
"
Class {
	#name : 'TestResult',
	#superclass : 'Object',
	#instVars : [ 'runCount', 'passedCount', 'failures', 'errors' ],
	#category : 'SUnit'
}

{ #category : 'initialization' }
TestResult >> initialize [
	runCount := 0.
	passedCount := 0.
	failures := OrderedCollection new.
	errors := OrderedCollection new
]

{ #category : 'accessing' }
TestResult >> runCount [ ^runCount ]

{ #category : 'accessing' }
TestResult >> passedCount [ ^passedCount ]

{ #category : 'accessing' }
TestResult >> failureCount [ ^failures size ]

{ #category : 'accessing' }
TestResult >> errorCount [ ^errors size ]

{ #category : 'accessing' }
TestResult >> failures [ ^failures ]

{ #category : 'accessing' }
TestResult >> errors [ ^errors ]

{ #category : 'testing' }
TestResult >> hasPassed [
	^failures isEmpty and: [errors isEmpty]
]

{ #category : 'running' }
TestResult >> runCase: aTestCase [
	"Run one test, and put it in exactly one of three buckets.

	 TestFailure is an Exception and not an Error (Bugs10 KERNB-13), so
	 the handler for it and the handler for Error catch disjoint things
	 and their order does not decide the bucket.  When TestFailure was an
	 Error the order did -- the TestFailure handler had to be the nearer
	 -- and an `on: Error do:' in the test itself took failures before
	 either handler here saw them.

	 The outcome is recorded in a temporary and the bucket chosen once,
	 after both handlers: a failure's handler used to add to failures and
	 return, the return unwound through runCase's ensure:, tearDown
	 raised, and the outer handler added the same test to errors -- two
	 buckets for one test (Bugs6 KERNB-10).  An error from tearDown after
	 a failure is the failure's; one after a pass is an error.

	 And one after an ERROR is the error's, which needs a third handler
	 (Bugs08 KERNB-15).  After a failure it is the Error handler that
	 catches tearDown's error: the TestFailure handler's return unwinds
	 through runCase's ensure:, and the Error handler is outside it, in
	 service.  After an error it is the Error handler's own return that
	 runs tearDown, and a handler is out of service while it runs, so
	 tearDown's error -- setUp failed part way and tearDown sends close
	 to the nil it left, the commonest fixture mistake there is -- found
	 no handler here at all: it went to whoever was further out, and
	 `[suite run] on: Error do:' abandoned the whole run at that test, or
	 to nobody, and -tests reported it mid-run as unhandled and unwound
	 every ensure: below it.  The outermost handlers take it, and the
	 test's own error is the one reported.  There are two of them, for an
	 Error and for a TestFailure, because a failed assertion in a tearDown
	 that a handler's return runs is no Error and goes past the first.

	 The text is recorded as a String.  signal: takes any object for its
	 text, and the object was kept as it came, so a test failing with
	 `Error new signal: 42' left 42 in errors, report's `, each value'
	 raised `cannot append a SmallInteger to a String' after the summary,
	 and no failing test from there on was named -- the part of -tests'
	 output a developer reads to find out what failed (Bugs10 KERNB-6).
	 displayString is the text itself for a String, a Symbol or a Text,
	 and what printString says for anything else."
	| outcome text late |
	outcome := #passed.
	"Raised while a handler below was returning: its unwinding ran
	 tearDown.  The outcome is set already."
	late := [:e |
		outcome == #passed ifTrue: [
			outcome := #error.
			text := e messageText ifNil: [e class name]].
		e return].
	[[[[aTestCase runCase]
		on: TestFailure
		do: [:e |
			outcome := #failed.
			text := e messageText ifNil: ['failed'].
			e return]]
		on: Error
		do: [:e |
			outcome == #passed ifTrue: [
				outcome := #error.
				text := e messageText ifNil: [e class name]].
			e return]]
		on: Error
		do: late]
		on: TestFailure
		do: late.
	"A test marked <expectedFailure> is meant to go wrong: going wrong
	 is its pass, and passing is its failure, which says the mark can
	 come off."
	aTestCase shouldPass ifFalse: [
		outcome == #passed
			ifTrue: [
				outcome := #failed.
				text := 'passed, and is marked <expectedFailure>']
			ifFalse: [outcome := #passed]].
	(outcome ~~ #passed and: [text isString not])
		ifTrue: [text := text displayString].
	runCount := runCount + 1.
	outcome == #passed ifTrue: [passedCount := passedCount + 1].
	outcome == #failed ifTrue: [failures add: aTestCase -> text].
	outcome == #error ifTrue: [errors add: aTestCase -> text]
]

{ #category : 'printing' }
TestResult >> summary [
	^String streamContents: [:s |
		s << runCount printString << ' run, '
		  << passedCount printString << ' passed, '
		  << self failureCount printString << ' failed, '
		  << self errorCount printString << ' errors']
]

{ #category : 'printing' }
TestResult >> report [
	"The summary, and then a line naming each test that did not pass.

	 On standard error rather than the Transcript, so that it works in a
	 headless image -- which is where a test suite is usually run."
	self reportOnStandardError: self summary.
	failures do: [:each |
		self reportOnStandardError:
			'  FAIL ', each key printString, ': ', each value].
	errors do: [:each |
		self reportOnStandardError:
			'  ERROR ', each key printString, ': ', each value]
]

{ #category : 'printing' }
TestResult >> printOn: aStream [
	aStream nextPutAll: self summary
]
