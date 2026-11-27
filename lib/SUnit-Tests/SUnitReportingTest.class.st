"
Does the runner count what actually happened?

This is the test that would catch SUnit lying.  It runs a class of tests
one of which passes, one of which fails an assertion, and one of which
raises something nobody expected, and then reads the TestResult.
"
Class {
	#name : 'SUnitReportingTest',
	#superclass : 'TestCase',
	#category : 'SUnit-Tests'
}

{ #category : 'tests' }
SUnitReportingTest >> testThreeBuckets [
	| result |
	result := SUnitBrokenTest suite run.
	self assert: result runCount equals: 3.
	self assert: result passedCount equals: 1.
	self assert: result failureCount equals: 1.
	self assert: result errorCount equals: 1.
	self deny: result hasPassed
]

{ #category : 'tests' }
SUnitReportingTest >> testFailureIsNotAnError [
	"A failed assertion is a failure, never an error.  TestFailure is an
	 Exception and not an Error (Bugs10 KERNB-13), so TestResult>>runCase:'s
	 Error handlers never see it."
	| result |
	result := (SUnitBrokenTest selector: #testThatFails) run.
	self assert: result failureCount equals: 1.
	self assert: result errorCount equals: 0
]

{ #category : 'tests' }
SUnitReportingTest >> testErrorIsNotAFailure [
	| result |
	result := (SUnitBrokenTest selector: #testThatErrors) run.
	self assert: result errorCount equals: 1.
	self assert: result failureCount equals: 0
]

{ #category : 'tests' }
SUnitReportingTest >> testTearDownRunsAfterAFailure [
	"The point of ensure: in runCase.  A fixture left standing by a failed
	 test is what makes the NEXT test fail, and then the report names the
	 wrong one."
	| test |
	test := SUnitBrokenTest selector: #testThatFails.
	test run.
	self assert: test tornDown
]

{ #category : 'tests' }
SUnitReportingTest >> testASuiteRunsEveryTest [
	| suite |
	suite := TestSuite new.
	suite addTestCase: SUnitTest.
	self assert: suite tests size equals: SUnitTest testSelectors size.
	self assert: suite run hasPassed
]

{ #category : 'tests' }
SUnitReportingTest >> testSummaryReadsCorrectly [
	self assert: SUnitBrokenTest suite run summary
		equals: '3 run, 1 passed, 1 failed, 1 errors'
]

{ #category : 'tests' }
SUnitReportingTest >> testATextThatIsNoStringIsRecordedAsOne [
	"signal: takes any object, and TestResult kept it as it came, so
	 report's `, each value' raised for a test failing with `Error new
	 signal: 42' and named no failing test after it (Bugs10 KERNB-6)."
	| result |
	result := (SUnitBrokenTest selector: #errsWithANumber) run.
	self assert: result errorCount equals: 1.
	self assert: result errors first value equals: '42'.
	result := (SUnitBrokenTest selector: #failsWithAnArray) run.
	self assert: result failureCount equals: 1.
	self assert: result failures first value equals: '(1 2 )'.
	result := (SUnitBrokenTest selector: #testThatFails) run.
	self assert: result failures first value equals: 'expected 2 but got 1'
]

{ #category : 'tests' }
SUnitReportingTest >> testAFailureGoesPastTheTestsOwnErrorHandlers [
	"TestFailure was an Error, so a failed assertion inside a block the
	 test guards against errors was caught by the test's own guard and
	 the test passed (Bugs10 KERNB-13).  It is an Exception, as in SUnit,
	 and each of these fails."
	#(#failsInsideShouldRaiseError #failsInsideOnError #failsInsideDefaultTestError)
		do: [:selector | | result |
			result := (SUnitBrokenTest selector: selector) run.
			self assert: result failureCount equals: 1.
			self assert: result passedCount equals: 0.
			self assert: result errorCount equals: 0].
	self should: [self assert: false] raise: TestFailure.
	self should: [nil foo] raise: Error.
	self deny: (TestFailure inheritsFrom: Error)
]
