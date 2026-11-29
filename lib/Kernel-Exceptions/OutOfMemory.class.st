"
There was no room to enter a method.

Sent by the interpreter, which could not allocate the context for a method
it had already found.  Before this class the VM printed a line on stderr and
cleared its running flag: no send, so nothing for a handler to catch, and one
runaway recursion took every other worker's work down with it.  Two ordinary
mistakes reach it -- a recursion with no base case, and printString of a
structure that contains itself.

WHAT MAKES IT POSSIBLE TO RAISE AT ALL is worth stating, because raising an
error costs objects and this is raised at the moment there are none.  The
object memory keeps an emergency reserve of table entries and releases it
once, here, to the process being told, so that the Exception, its text and
the contexts a handler search walks through all have somewhere to live.  Once
to EACH process: released once for the whole image, the first process to run
out took it, and the others -- allocating from the same reserve while that
one's handler unwound -- reached the raised ceiling with nothing left and
stopped the image although every one of them handled this (Bugs6 OM-5).  A
handler that unwinds gives the frames back and the collector re-arms the
reserves; a process that ignores the error and allocates on reaches the
raised ceiling with its own reserve already spent, and THAT is where it
stops.  The rope is finite on purpose, and it is each process's own.  A
forked process that does not handle this does not take the rope at all: it
ends once the report is out and its unwind blocks have run, rather than
going on from the failed send with nil (Bugs10 SIDE-16; see
carriesOnWhenUnhandled).

So a handler is not decoration.  A REST worker isolating one request, or a
test runner, can catch this and go on serving; without one the report is the
last thing the image says.
"
Class {
	#name : 'OutOfMemory',
	#superclass : 'Error',
	#category : 'Kernel-Exceptions'
}

{ #category : 'accessing' }
OutOfMemory >> description [
	^'there was no room to enter a method'
]

{ #category : 'handling' }
OutOfMemory >> carriesOnWhenUnhandled [
	"No: a forked process that does not handle me ends, once my report is
	 out and its unwind blocks have run, as it ends when the unwinding
	 tore something down (Bugs10 SIDE-16).

	 I am raised in place of a send there was no room for, so the nil an
	 unhandled error answers is the answer of nothing -- not a method that
	 ran and failed, as a doesNotUnderstand is, but one never entered or
	 an object never made.  A forked process with no unwind block in sight
	 went on with it, at the ceiling, and failed again at once: `nil
	 primitive' from the terminate a forkParallel: task ends with, told
	 inside its walk for unwind blocks; `subscript is out of bounds' from
	 a loop that took the nil for the Array it had asked for; nil is not
	 a Boolean.  Each was another report and another error counted
	 unhandled, until the process allocated past its reserve and the VM
	 ended it, which is where the rope always ran out (see the class
	 comment) -- and what it stored from the nil on the way stayed stored.
	 Ending it at the first tell ends it where it was going to end, less
	 the noise and the damage.  A top-level evaluator -- -eval, a doIt,
	 the -serve run's own process -- still answers, as for every Error:
	 ending the run's own process would end the pool."
	^false
]
