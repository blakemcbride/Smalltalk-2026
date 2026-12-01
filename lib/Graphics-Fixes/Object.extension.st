"
Object>>forkEmergencyEvaluatorAt:, the evaluator control-shift-C forks
(1983's InputState>>keyAt:put:, which EdgeInputState's sends every key on
to), waiting for each key without holding a core (Bugs10 SIDE-115).

1983's waited for a key with `[Sensor keyboardPressed] whileFalse.', a
bare backward jump, in a process at the priority it is forked at --
user-interrupt priority from the key, above the desktop's and every user
process's.  It held a core at full speed for as long as the person took
to type, and nothing below it on that core ran at all until a key came: on
one worker a counter at the user priority beside the waiting evaluator
never ran.  A Processor yield would not have mended it, since a yield
gives way only to a process at the same priority, and nothing else runs
at user-interrupt priority.

Each key is waited for in the keyboard queue itself now: Sensor keyboard
takes the next key from it, and SharedQueue>>next waits on its Monitor
until the input process puts one there and wakes it, so the evaluator
holds nothing while it waits.  No key is lost by the change.  The
evaluator is woken as the key is put in the queue and, being above the
desktop, takes it before anything below it runs again, as when it spun;
a wait of some milliseconds between looks would not do, since the
desktop's text editor runs in the gap and takes a key typed for the
evaluator.  A probe on one worker that typed an expression and Escape
into the queue a key at a time, two milliseconds apart, beside a process
at the user priority taking every key it found, had the expression
evaluated and no key taken by the other; the same evaluator looking every
ten milliseconds lost 37 of the 40 keys to it and evaluated nothing.

With no desktop -- a -serve worker, say, where nothing reaches this but a
program that sends it -- the evaluator waits for a key nothing can type,
as before; it waited at full speed and holds nothing now.  It does not
raise as the other waits for the person do: it is the tool for a desktop
that has stopped answering, and asks the system as little as it can.
"
Extension { #name : 'Object' }

{ #category : '*Graphics-Fixes' }
Object >> forkEmergencyEvaluatorAt: priority [
	"Fork a process running a simple Smalltalk evaluator using as little
	 of the system as possible.  Used for desperate debugging.  may be
	 invoked by control-shift-C.

	 1983's, with each key waited for in the keyboard queue, which holds
	 nothing while it waits, rather than asked for in a loop that held a
	 core at user-interrupt priority and starved everything below it
	 (Bugs10 SIDE-115; the comment above)."

	| stream char |
		[Display white: (0@0 extent: 1024@36).
		'EMERGENCY EVALUATOR (priority ', priority printString, ') -- type an expression terminated by ESC' displayAt: 50@0.
		Display reverse: (0@0 extent: 1024@36).
		stream := WriteStream on: String new.
		[(char := Sensor keyboard) = 160 asCharacter] whileFalse:
			[char = Character backspace
				ifTrue: [stream skip: -1.  Display black: (0@18 extent: 1024@18)]
				ifFalse: [stream nextPut: char].
			stream contents displayAt: 50@18].
		Display black: (0@0 extent: 1024@18).
		(Compiler evaluate: stream contents) printString displayAt: 50@0] forkAt: priority
]
