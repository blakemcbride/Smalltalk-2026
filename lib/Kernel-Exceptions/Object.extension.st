"
Errors become signals.

Object>>error: opened a NotifierView directly, which is why nothing in a
1983 image can catch anything: the window IS the error handling.  It now
signals an Error, and the window moves down into Error>>defaultAction --
which runs only when nobody was listening.  So every existing caller of
error: is unchanged, an unhandled error still opens the same debugger on
the same context, and [...] on: Error do: [...] now works.

doesNotUnderstand: keeps its tryCopyingCodeFor: step first, because that
step succeeds sometimes and a send that can be repaired should be.  Only
when it cannot does the message become a MessageNotUnderstood.
"
Extension { #name : 'Object' }

{ #category : '*Kernel-Exceptions' }
Object >> reportOnStandardError: aString [
	"Say something without drawing it.

	 Transcript is a TextCollector: it draws, and a headless image has no
	 screen -- so the only way it could report was the one way it did not
	 have.  One line to stderr fixes that.

	 The primitive takes a String and nothing else (Bugs11 INTERP-6): it
	 wrote any object's body as bytes, so `#(1 2 3)' put three raw bytes of
	 an oop on stderr, and a SmallInteger failed into a fallback that
	 printed nothing at all.  What it refuses is printed as its
	 displayString -- a Text's characters, a number's digits -- and what
	 has none it can give, or one that is not a plain String, as its
	 class's name: a plain String is what the primitive takes, so this
	 goes round once and no more, and a plain String it refused all the
	 same is not tried again."
	<primitive: 248>
	| text |
	aString class == String ifTrue: [^self].
	text := [aString displayString] on: Error do: [:e | e return: nil].
	(text notNil and: [text class == String])
		ifFalse: [text := 'a ', aString class name].
	^self reportOnStandardError: text
]

{ #category : '*Kernel-Exceptions' }
Object >> error: aString [
	^Error new signal: aString
]

{ #category : '*Kernel-Exceptions' }
Object >> doesNotUnderstand: aMessage [
	"Try to copy the code down, and failing that signal a
	 MessageNotUnderstood for the send that failed.

	 Only for a Symbol.  A selector that is anything else -- `3 perform:
	 'zork:' with: 4', the String read from a file or a request without
	 asSymbol -- is no compound selector to copy code for, and
	 tryCopyingCodeFor: asked it isCompound, a Symbol's message: the
	 String did not understand that, and the exception the program saw
	 was about the wrong send -- receiver 'zork:', selector #isCompound,
	 no arguments -- hiding the 3 and the 4 (Bugs08 INTERP-5)."
	| status |
	aMessage selector isSymbol ifTrue: [
		status := self class tryCopyingCodeFor: aMessage selector.
		status == #OK ifTrue: [
			^self perform: aMessage selector withArguments: aMessage arguments]].
	^MessageNotUnderstood new
		message: aMessage;
		receiver: self;
		signal
]

{ #category : '*Kernel-Exceptions' }
Object >> handles: anException [
	"I am not an exception class, and somebody wrote me as the guard of an
	 on:do: -- `on: 3 do:', `on: #foo do:', `on: 'oops' do:'.

	 Exception>>findHandlerFrom: asks every guard it passes whether it
	 handles the exception being signalled, and a guard that is not an
	 exception class used to answer with a doesNotUnderstand -- which was
	 correct and useless, because the doesNotUnderstand is itself a signal,
	 and its search went back through the same frame (Bugs3 B4).  The frame
	 is out of service during the question now, so the loop is gone
	 whatever this answers; what this adds is the sentence.  A
	 `3 does not understand #handles:' names the mechanism, and the reader
	 has to know how on:do: works to see that the 3 was the guard.

	 On Object, at the cost of nothing, rather than a test in on:do: --
	 which runs on every protected block, whether or not anything is ever
	 signalled -- or a respondsTo: in the handler search, which runs once
	 per frame per signal.  An object that legitimately answers handles:
	 (an exception class; an ExceptionSet, should one arrive) defines its
	 own and never reaches this."
	^Error new signal: self printString,
		' cannot be the guard of an on:do: -- it is not an exception class'
]


{ #category : '*Kernel-Exceptions' }
Object >> errorSubscriptBounds: index [
	"Raise the index error as its own class.

	 Every indexed access in the image funnels through this one method, so
	 overriding it here gives the whole system a catchable index error
	 without touching the frozen sources or any of the places that detect
	 the condition.

	 Deliberately the same shape as Object>>error: just above, differing
	 only in the class raised.  A first version carried the index in a slot
	 and built its text in a messageText override, and the bootstrap hung:
	 an exception raised out of this method must not do anything that could
	 itself land back in this method, and the plainest possible signal: is
	 the only version that cannot."
	^SubscriptOutOfBounds new signal:
		'subscript is out of bounds: ', index printString
]

{ #category : '*Kernel-Exceptions' }
Object >> at: index [
	"An indexed field of me.  Fail if index is not an Integer or is out of
	 bounds.

	 REWRITTEN BECAUSE THE ERROR RETURNS.  Error>>defaultAction reports,
	 unwinds and then ANSWERS -- see the argument in its comment, which is
	 about not terminating a process that a test runner may be -- and the
	 1983 fallback here was written on the opposite assumption, that the
	 error method never comes back.  It read

		index isInteger ifTrue: [self errorSubscriptBounds: index].
		(index isKindOf: Number)
			ifTrue: [^self at: index truncated]
			ifFalse: [self errorNonIntegerIndex]

	 so `#(1 2 3) at: 99' reported, returned, fell through to `99 truncated'
	 -- which is 99 -- and sent `self at: 99' again.  Forever.  A headless
	 image printed 28,529 identical lines in 25 seconds and never stopped,
	 which in the field is a hang and a growing log rather than a fault.
	 at:put:, basicAt: and basicAt:put: had the same shape.

	 So the error is RETURNED rather than fallen past, and the Number arm is
	 gone with it.  Truncating a Float subscript was the other half of the
	 loop -- `#(1 2 3) at: 1.5' answered 1 -- and Squeak and Pharo both
	 raise there, because an index that is not an integer is a caller's
	 mistake and answering an approximation of it hides that.

	 Nothing about this makes an unhandled error stop the process; anything
	 with a handler behaves exactly as before."

	<primitive: 60>
	index isInteger ifFalse: [^self errorNonIntegerIndex].
	^self errorSubscriptBounds: index
]

{ #category : '*Kernel-Exceptions' }
Object >> at: index put: value [
	"Store value in one of my indexed fields, and answer it.

	 See Object>>at: for why the error is returned rather than fallen past.
	 The extra case here is 1983's: an index that IS in bounds means the
	 primitive refused the value, not the subscript -- a Character into a
	 ByteArray, say -- and that is a different sentence."

	<primitive: 61>
	index isInteger ifFalse: [^self errorNonIntegerIndex].
	(index >= 1 and: [index <= self size]) ifTrue: [^self errorImproperStore].
	^self errorSubscriptBounds: index
]

{ #category : '*Kernel-Exceptions' }
Object >> basicAt: index [
	"An indexed field of me, not to be overridden.  See Object>>at:."

	<primitive: 60>
	index isInteger ifFalse: [^self errorNonIntegerIndex].
	^self errorSubscriptBounds: index
]

{ #category : '*Kernel-Exceptions' }
Object >> basicAt: index put: value [
	"Store into an indexed field of me, not to be overridden.
	 See Object>>at:put:."

	<primitive: 61>
	index isInteger ifFalse: [^self errorNonIntegerIndex].
	(index >= 1 and: [index <= self basicSize]) ifTrue: [^self errorImproperStore].
	^self errorSubscriptBounds: index
]

{ #category : '*Kernel-Exceptions' }
Object >> mustBeBoolean [
	"A conditional jump was given me, and I am neither true nor false.

	 Sent by the interpreter, which rewinds to the jump before sending, so
	 WHAT THIS ANSWERS IS RETESTED by the same bytecode.  1983's version
	 ends `^true' and calls that 'proceed for truth', and that is kept: an
	 unhandled error reports, unwinds and returns here, true goes back, and
	 the conditional takes its true arm rather than losing the process.

	 The two-way answer at the end is not decoration.  Since the value is
	 retested, an answer that is itself not a Boolean would send this again
	 and again -- exactly the shape of loop that made an unhandled
	 `#(1 2 3) at: 99' print 28,529 lines and never stop.  A handler may
	 return anything at all, so whatever comes back is reduced here to one
	 of exactly two objects and the retest is guaranteed to terminate.

	 A receiver whose class does not reach Object is sent this all the
	 same, and gets it through its doesNotUnderstand: (Bugs08 INTERP-6):
	 a proxy forwards it, and Boolean>>mustBeBoolean answers the target."
	| answer |
	answer := NonBooleanReceiver new
		object: self;
		signal: self printString , ' is not a Boolean, so it cannot decide a '
			, 'conditional -- proceed for truth'.
	^answer == false ifTrue: [false] ifFalse: [true]
]

{ #category : '*Kernel-Exceptions' }
Object >> outOfMemory [
	"The interpreter could not allocate the context for a send to me.

	 Sent by the VM in place of the send that failed, so what this answers
	 is what that send answers.  See OutOfMemory for why raising is possible
	 here at all, and for what happens to a program that does not handle it.

	 The message text is deliberately a constant String rather than a
	 report built from the numbers: building one means allocating one, and
	 there is a reserve of exactly enough room to raise this and no more.
	 The numbers go to stderr from the VM if the reserve is spent and the
	 process stops."
	^OutOfMemory new signal: 'out of room: no object table entry for a method''s context'
]

{ #category : '*Kernel-Exceptions' }
Object >> recursionDepthExceeded [
	"The interpreter refused to go deeper on this stack.

	 Sent by the VM in place of the send it would not make, exactly as
	 outOfMemory above is, so what this answers is what that send answers.
	 See RecursionDepthExceeded for why it is a separate class, and
	 ST_MAX_CALL_DEPTH in src/interp/interp.c for where the ceiling is and
	 how to move it.

	 A constant message, like outOfMemory's and for a weaker version of the
	 same reason: there is room here, but this is raised from a stack a
	 quarter of a million frames deep and every object it makes is one more
	 the collector has to walk past."
	^RecursionDepthExceeded new signal:
		'the call stack went too deep -- a method or block that does not stop calling itself; ST_MAX_CALL_DEPTH raises the limit'
]

{ #category : '*Kernel-Exceptions' }
Object >> canOpenUserInterface [
	"Whether there is a user interface that could open a window.

	 Sensor alone does not answer it: an InputSensor exists in every image
	 including a headless one, so `Sensor isNil' is false in exactly the
	 builds that cannot draw.  What is needed is a desktop: a process
	 running ScheduledControllers' control loop.  searchForActiveController
	 records that process as activeControllerProcess the first time the
	 desktop looks for a controller, and every hand-over gives it another;
	 a bootstrap, a test run, `-eval' and `-serve' of an image that is not
	 a desktop never run the loop and answer nil.

	 Not whether a controller holds control this instant (Bugs10 GUI-7),
	 which is what this asked: searchForActiveController sets
	 activeController to nil and keeps it nil for as long as no view wants
	 control, and none does while the pointer rests on the bare desktop --
	 after a click on the background, after a window is closed, and from
	 start-up until the pointer first enters a window.  A background
	 process that failed then was taken for one with no screen: its error
	 went to standard error alone and the failed send answered nil, so the
	 process carried on past `3 zork'; confirm: was answered false for the
	 person and halt and notify: vanished.  The same process failing a
	 second later with the pointer over a window opened a notifier.

	 Error>>canOpenNotifier is this method under its own name.  The methods
	 below, Dictionary>>inspect and the debugger all have to agree about
	 what `there is a screen' means, and agreeing by being one method is the
	 only way that stays true.  The questions that take control themselves
	 -- confirm: below, the menus, the prompts, Sensor waitButton -- ask
	 canAskUser, which is this or a window open for -run: they need no
	 desktop, only a screen (Bugs10 SIDE-113; canAskUser).

	 And a desktop with somebody who can be at it (Bugs10 SIDE-117;
	 InputSensor>>canHaveUser).  The process recorded travels with the
	 image: one saved from a running desktop -- from a workspace, or by a
	 process the desktop forked -- resumes holding it, and under -serve
	 that process is resumed into the desktop's loop, as a desktop
	 image's own startup is there, where it now suspends itself at its
	 first pass (Bugs10 SIDE-120) and is still recorded.  So a -serve of
	 such an image took itself for a desktop: a menu, a prompt or
	 confirm: waited for ever for a click that cannot come, an error, a
	 halt or a notify: in a request opened a notifier nobody could see and
	 stopped its process in it for good, and opening a window ended the
	 process that opened it.  The VM says which runs nobody can be at --
	 -serve and a bootstrap -- and they have no desktop, whatever the image
	 brought; -run's is a desktop as before, from the first bytecode."
	^Sensor notNil
		and: [Sensor canHaveUser
		and: [ScheduledControllers notNil
		and: [ScheduledControllers activeControllerProcess notNil]]]
]

{ #category : '*Kernel-Exceptions' }
Object >> canAskUser [
	"Whether a question can be put to a person on the screen and answered
	 there: a menu, a prompt, a yes or no, a wait for a click or for a
	 rectangle -- the questions that take control themselves until they
	 are answered, rather than handing a window to the desktop to run.

	 Those need a screen and the input process, not a desktop.  Each one
	 draws itself, reads Sensor in a loop of its own and puts back what it
	 covered, and none of them asks ScheduledControllers for anything; so
	 beside canOpenUserInterface's desktop, a window open for -run is
	 enough.  They asked canOpenUserInterface alone until Bugs10 SIDE-113,
	 and a question asked under -run before the desktop's first
	 searchForActiveController -- by a start-up before it reached its
	 control loop, or by a process at a priority above the desktop's that
	 the start-up had made -- was taken for one with nobody to ask, on a
	 screen with the person at it: a menu answered 0, a prompt the empty
	 String and confirm: false, each with a Warning on standard error, and
	 Sensor waitButton raised `no display'.

	 The windows that are scheduled -- a notifier, an inspector,
	 FillInTheBlank's message:displayAt:centered:action:initialAnswer:
	 -- still ask canOpenUserInterface.  One opened before the desktop
	 runs is handed to a control loop that has not started yet, and from
	 a start-up that has not reached its loop it is one that never will:
	 the start-up stops in the notifier, or is terminated by the hand-over,
	 and the desktop never comes up.  Standard error is the better place
	 for that error."
	^self canOpenUserInterface
		or: [Sensor notNil and: [Sensor hasWindow]]
]

{ #category : '*Kernel-Exceptions' }
Object >> halt [
	"Stop here, in a debugger if there is one and in an exception if not.

	 1983 opens a NotifierView and the process then waits on the input
	 semaphore for a click that a headless image will never produce.
	 `[self halt] on: Error do: [...]' did not catch it, because nothing was
	 signalled -- the process simply stopped, and `st2026 -serve' printed
	 `every process is blocked; nothing can run' and exited.  halt is the
	 single most likely thing to be left in code by accident, so of the five
	 methods that did this it is the one that matters most.

	 Signalling a Warning is the headless equivalent of a notifier: it is
	 resumable, so a handler can look and carry on exactly as a person
	 dismissing the window does, and unhandled it writes one line to
	 standard error and resumes -- which is what a breakpoint with nobody
	 watching should do.  Nothing changes where there IS a screen."
	self canOpenUserInterface ifTrue: [
		^NotifierView
			openContext: thisContext
			label: 'Halt encountered.'
			contents: thisContext shortStack].
	^Warning new signal: 'halt'
]

{ #category : '*Kernel-Exceptions' }
Object >> halt: aString [
	"halt, with something to say.  See halt above."
	self canOpenUserInterface ifTrue: [
		^NotifierView
			openContext: thisContext
			label: aString
			contents: thisContext shortStack].
	^Warning new signal: 'halt: ' , aString
]

{ #category : '*Kernel-Exceptions' }
Object >> notify: aString [
	"Say something and carry on.  See halt above.

	 Answers true either way, as 1983's does -- the answer is not the
	 person's, it is `the notification happened'."
	self canOpenUserInterface
		ifTrue: [NotifierView
					openContext: thisContext
					label: 'Notifier'
					contents: aString]
		ifFalse: [Warning new signal: aString].
	^true
]

{ #category : '*Kernel-Exceptions' }
Object >> confirm: aString [
	"Ask a yes-or-no question.  See halt above.

	 Headless there is nobody to ask, so the question is signalled as a
	 resumable Warning and the ANSWER is what resumes it: a handler that
	 says `e resume: true' has answered yes.  Unhandled, the Warning
	 resumes with nil and this answers false, which is the safe reading of
	 an unanswered question -- and which is a great deal safer than 1983's
	 behaviour here, which was to read Sensor cursorPoint, open a
	 BinaryChoice and wait for a click for ever.

	 `Headless' is canAskUser's no, not canOpenUserInterface's: the
	 BinaryChoice takes control itself and needs no desktop, so under
	 -run it is asked before the desktop has started too, where it was
	 answered false with a Warning (Bugs10 SIDE-113; canAskUser)."
	| answer |
	self canAskUser ifFalse: [
		^(Warning new signal: aString) == true].
	answer := false.
	BinaryChoice
		message: aString
		displayAt: Sensor cursorPoint
		centered: true
		ifTrue: [answer := true]
		ifFalse: [answer := false].
	^answer
]

{ #category : '*Kernel-Exceptions' }
Object >> primitiveError: aString [
	"The last resort when opening a notifier has itself raised an error
	 (NotifierView class>>openContext:label:contents:): say so on the
	 Transcript, and then, in the desktop's own process, do what 1983 did,
	 and in any other process stop where it stands (Bugs10 GUI-4).

	 1983's printed **System Error Handling Failed** and three frames,
	 read the keyboard for an `s' asking for more, and then sent
	 searchForActiveController, which makes the process that sends it the
	 desktop's and runs a control loop in it.  Only the desktop's process
	 could get here in 1983.  Here any process can, and the one that did
	 waited in the keyboard queue, took the next key typed in whatever
	 window, and then ran a second control loop beside the desktop's, both
	 polling the one mouse: one menu choice opened two windows.  A process
	 that is not the desktop's suspends itself instead, as a process whose
	 notifier did open is suspended, and the desktop is left alone.

	 The lines are written in a handler, and failing that one literal line
	 goes to standard error by a primitive, as Error's unhandled report
	 does: an error that broke the opening of a notifier may be one the
	 Transcript raises too, and a second one here would come straight back
	 to this method.

	 Every library lock this process holds is given back first (Bugs10
	 SIDE-92 and SIDE-97; LibraryLocks class>>releaseHeldBeforeWaiting):
	 an opening that failed inside a write to the Transcript would
	 otherwise have its own lines refused as a re-entry, and would
	 suspend itself, or read the keyboard, with the lock held, and so
	 would one that failed inside a weak dictionary's at:put: or a
	 removeDependent:.  And so are the mouse and the keyboard, if a
	 question this process is answering holds them (Bugs11 GUI-7;
	 ModalInput's comment), for the desktop stands aside while another
	 process holds them."
	| context key me |
	context := thisContext sender sender.
	LibraryLocks releaseHeldBeforeWaiting.
	ModalInput giveBackBeforeWaiting.
	[Transcript cr; show: '**System Error Handling Failed** '; show: aString; cr.
	 3 timesRepeat: [context == nil ifFalse: [Transcript print: (context := context sender); cr]]]
		on: Error
		do: [:e | self reportOnStandardError: '**System Error Handling Failed**'].
	me := Processor activeProcess.
	(ScheduledControllers notNil and: [ScheduledControllers activeControllerProcess == me])
		ifFalse: [^me suspend].
	[Transcript show: '**type <s> for more stack; anything else restarts scheduler**'.
	 Transcript cr.
	 key := Sensor keyboard.
	 key = $s | (key = $S)]
		whileTrue:
			[5 timesRepeat:
				[context == nil ifFalse: [Transcript print: (context := context sender); cr]]].
	ScheduledControllers searchForActiveController
]

{ #category : '*Kernel-Exceptions' }
Object >> inspect [
	"Open an inspector on me, or say what I am when there is nowhere to
	 open one.  See halt above.

	 printString is guarded because inspect is reached for objects that
	 cannot print -- a half-built one, a recursive structure -- and an
	 inspect that raises while reporting that it cannot inspect is the
	 least useful failure available."
	self canOpenUserInterface ifTrue: [^self basicInspect].
	Warning new signal: 'inspect: no display; ',
		([self printString] on: Error do: [:e | 'a ' , self class name]).
	^self
]

{ #category : '*Kernel-Exceptions' }
Object >> basicInspect [
	"The inspector 1983 opens directly, guarded the same way inspect is.

	 Dictionary>>inspect and DictionaryInspector open an InspectorView
	 without going through inspect, so guarding inspect alone leaves two
	 doors into the same hang."
	self canOpenUserInterface ifFalse: [^self inspect].
	InspectorView open: (Inspector inspect: self)
]

{ #category : '*Kernel-Exceptions' }
Object >> cannotInterpret: aMessage [
	"A message I do not understand, sent to me when nothing up my class
	 chain implements doesNotUnderstand: either (Bugs3 B7).

	 The interpreter looks for doesNotUnderstand: first and this second,
	 both up the receiver's own chain, and Object has both so that removing
	 one -- `Object removeSelector: #doesNotUnderstand:' is a line anybody
	 can type -- leaves the other to raise the same catchable error.  Before
	 there was a second, the VM printed a line and cleared its running flag,
	 which under -serve ended the worker and so the pool: one reflective
	 expression in one request took every other request down.

	 The Blue Book reserves the selector for a class whose method dictionary
	 is nil; Squeak sends it with the Message.  Here it is what a class
	 chain with no doesNotUnderstand: gets, which is the same idea one step
	 further out.  A receiver whose chain does not reach Object at all --
	 `Behavior new new' -- gets neither, and the interpreter then sends
	 Object's doesNotUnderstand: to it directly; see send_does_not_understand
	 in src/interp/interp.c."
	^MessageNotUnderstood new
		message: aMessage;
		receiver: self;
		signal
]

{ #category : '*Kernel-Exceptions' }
Object >> corruptMethod [
	"The interpreter could not execute the method it was running on me
	 (Bugs3 B11): a bytecode named a literal past the method's literal
	 frame, the instruction pointer ran past the method's end, or a context
	 it was asked to resume had an instruction or stack pointer outside its
	 bounds.

	 Sent in place of the ANSWER of that activation, which has already been
	 abandoned -- the bytes that would have come next are the bytes that
	 were wrong -- so what this answers is what the sender receives.  A
	 handler around the call sees a CorruptMethod; unhandled, it reports
	 and the sender gets nil.  Not resumable: there is nothing to resume.

	 A CompiledMethod's bytes are written through at:put:, which is how the
	 1983 compiler writes them, so the writing cannot be refused; the check
	 is made when the bytes are run, where before it there was a segfault.
	 A constant message, like recursionDepthExceeded's: the VM has already
	 named the method on stderr."
	^CorruptMethod new signal:
		'the running method cannot be executed: its bytecodes or its context''s registers are outside their bounds'
]
