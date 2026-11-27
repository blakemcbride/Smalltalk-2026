"
What a failed assertion signals.

The distinction SUnit rests on is between a FAILURE and an ERROR.  A failure
is the test saying 'the thing I checked was not so' -- the test worked, and
the answer was no.  An error is anything else: the code under test, or the
test itself, broke in a way nobody predicted.  Both stop the test; they mean
very different things to whoever reads the bar, and a runner that reported
them as one number would be throwing away the more useful half.

That is the whole reason TestFailure is its own class and TestResult catches
it separately.

It is an Exception and not an Error, as in SUnit, Squeak and Pharo, so that
it goes past the `on: Error do:' of the code under test and of the test
itself to the runner.  As an Error it was caught by the nearest of them:
`self should: [self assert: false] raise: Error', `[self assert: 1 = 2] on:
Error do: [:e | nil]' and `self should: [self deny: true] raise: self
defaultTestError' each took the failed assertion for the error the test
expected, and passed with the failure said nowhere (Bugs10 KERNB-13).
Tests imported from Pharo are written against this hierarchy.  Unhandled
it is treated as an unhandled Error is; see defaultAction.
"
Class {
	#name : 'TestFailure',
	#superclass : 'Exception',
	#category : 'SUnit'
}

{ #category : 'accessing' }
TestFailure >> description [
	^'Test failed'
]

{ #category : 'handling' }
TestFailure >> defaultAction [
	"No runner took me: a failed assertion outside a TestResult, in a
	 doIt or on a process a test forked.

	 It gets what an unhandled Error gets, as it did when TestFailure was
	 one: offered to an `on: UnhandledError do:', then reported, counted as
	 unhandled -- so a failure on a process the test forked still fails
	 the -tests run, and an -eval exits 1 (Bugs08 KERNB-4) -- shown in a
	 notifier where there is a desktop, and otherwise unwound, ending a
	 forked process.  Exception's default action answers nil and the
	 assertion would go on as though it had held.

	 The work is Error's, done by an AssertionFailure standing in for me,
	 carrying my text and my signal context: what Object>>assert: signals,
	 the same thing said outside a runner, so the report reads
	 `AssertionFailure: ''expected 2 but got 1'''.  A stand-in rather than
	 a copy of Error's methods, which a Debugger's step and -eval's count
	 recognise by their identity (ContextPart>>stopsSimulation, primitive
	 239's one sender)."
	^self errorWhenUnhandled defaultAction
]

{ #category : 'testing' }
TestFailure >> errorWhenUnhandled [
	"The AssertionFailure that stands in for me when nobody takes me (see
	 defaultAction): what AnyFailure's guards report and count, so that a
	 failed assertion in a victim's ensure: block, a parallel task or a
	 #mourn is said there as an unhandled Error is and does not get past
	 the guard to a process it does not belong to (Bugs10 KERNB-13,
	 termination guard)."
	^AssertionFailure new
		messageText: self messageText;
		signalContext: signalContext;
		yourself
]
