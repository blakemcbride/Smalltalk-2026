"
Tests that are supposed to go wrong.

Not run as part of any suite anyone reads: SUnitReportingTest runs them on
purpose, into a TestResult of its own, and checks the counts.
"
Class {
	#name : 'SUnitBrokenTest',
	#superclass : 'TestCase',
	#instVars : [ 'tornDown' ],
	#category : 'SUnit-Tests'
}

{ #category : 'testing' }
SUnitBrokenTest class >> shouldRunInAllTests [
	"These are supposed to go wrong, so a whole-image run leaves them
	 out.  SUnitReportingTest runs them on purpose and reads the counts."
	^false
]

{ #category : 'running' }
SUnitBrokenTest >> tearDown [
	tornDown := true
]

{ #category : 'accessing' }
SUnitBrokenTest >> tornDown [
	^tornDown == true
]

{ #category : 'tests' }
SUnitBrokenTest >> testThatPasses [
	self assert: true
]

{ #category : 'tests' }
SUnitBrokenTest >> testThatFails [
	self assert: 1 equals: 2
]

{ #category : 'tests' }
SUnitBrokenTest >> testThatErrors [
	nil thisIsNotAMessageAnyoneImplements
]

{ #category : 'fixtures' }
SUnitBrokenTest >> errsWithANumber [
	"Not a test, so the suite's counts are the three above:
	 SUnitReportingTest>>testATextThatIsNoStringIsRecordedAsOne runs it by
	 name."
	Error new signal: 42
]

{ #category : 'fixtures' }
SUnitBrokenTest >> failsWithAnArray [
	"Not a test either; see errsWithANumber."
	TestFailure new signal: #(1 2)
]

{ #category : 'fixtures' }
SUnitBrokenTest >> failsInsideShouldRaiseError [
	"Fixtures for SUnitReportingTest>>testAFailureGoesPastTheTestsOwnErrorHandlers,
	 run by name: a failed assertion inside a guard against errors."
	self should: [self assert: false] raise: Error
]

{ #category : 'fixtures' }
SUnitBrokenTest >> failsInsideOnError [
	[self assert: 1 = 2] on: Error do: [:e | nil]
]

{ #category : 'fixtures' }
SUnitBrokenTest >> failsInsideDefaultTestError [
	self should: [self deny: true] raise: self defaultTestError
]
