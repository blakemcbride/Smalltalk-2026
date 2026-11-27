"
The guard of an on:do: that must take every failure: an Error, and
anything else that, nobody taking it, is treated as an unhandled Error is.

    [cleanup value] on: AnyFailure do: [:e | ... e errorWhenUnhandled ...]

A guard is anything that answers #handles:, and this one answers it with
the exception's own errorWhenUnhandled, which is nil for an Exception, the
Error itself for an Error, and for a failed assertion -- a TestFailure,
which is an Exception and not an Error, so that a test's own `on: Error
do:' goes past it to the runner (Bugs10 KERNB-13) -- the AssertionFailure
its default action reports.  A Warning, which its default action resumes,
is not taken.

It exists for the few guards that run code on somebody else's behalf and
stand between that code and a process the failure does not belong to: the
unwind blocks a terminate runs on the terminator, a forkParallel: task
whose promise carries its failure to the asker, a #mourn on the
finalization process.  Each was `on: Error do:', and once TestFailure left
Error a failed assertion went past every one of them -- in a victim's
ensure: block it was caught by a handler of the TERMINATOR's or, with none,
ended the terminator; in a parallel task it ended the task unreported to
the asker, whose test then failed as an error about a promise; in a
#mourn it could end finalization for the rest of the run (Bugs10
KERNB-13, termination guard).  TestFailure is SUnit's, and these guards
are in packages loaded before SUnit and in images without it, so it is
not named: it says what it is, as every exception does.

Not an exception class: it is never signalled, and signal is not
understood.  An ExceptionSet is the general form of the same idea, and
there is none here.
"
Class {
	#name : 'AnyFailure',
	#superclass : 'Object',
	#category : 'Kernel-Exceptions'
}

{ #category : 'testing' }
AnyFailure class >> handles: anException [
	"Whether anException, nobody taking it, would be reported as an
	 unhandled Error."
	^anException errorWhenUnhandled notNil
]
