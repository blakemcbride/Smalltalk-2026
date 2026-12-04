"
Who holds the mouse and the keyboard while a question is up: a prompt
(FillInTheBlank class>>request:...) or a yes or no (BinaryChoice, which
confirm: opens) asked by a process that is not the desktop's (Bugs11 GUI-7
and GUI-5).

A question is not a window.  It draws itself over whatever is under the
pointer and runs its controller's loop in the process that asked, reading
Sensor until it is answered, and then puts back what it covered.  In 1983
that process was the desktop's -- a menu command, a do-it -- or one of the
same priority, which ran without the desktop's loop ever running beside it.
Here the desktop's loop goes on beside any other process, and since Bugs10
GUI-7 a background process's question opens on the desktop rather than
being answered false or the empty String.  So two loops read the one
keyboard queue and the one mouse.  The window under the question --
under the pointer, which the question is centred on -- kept control, and
its text pane took a key from the queue on each pass exactly as the
prompt's editor did: `hello' typed into a background `FillInTheBlank
request:' came back `hll', and the workspace under it got `eo', where
the person could not see it.  A click made in one instant on `yes' -- a
press and its release taken together -- was a click no scheduled
controller wanted, so the desktop's searchForActiveController marked it
taken (Bugs10 SIDE-55 and SIDE-62) before the yes switch looked, and the
question stayed up; a slow click answered it, and the same press also
reached the window under the dialog, whose text pane collapsed its
selection to a caret where the click was.

So a question holds the input while it is up (holdWhile:), and every
controller's loop and the desktop's search, in any process but the
holder, stands aside at the top of each pass for as long as another
process holds it (waitWhileHeldElsewhere, asked by Controller>>controlLoop
and ControlManager>>searchForActiveController).  The process that asked
is then the only one reading the mouse and the keyboard, as the desktop's
own process was when it asked in 1983.  One question at a time: a second
waits for the first to be answered before it draws, so the one on top is
always the one being answered; a question asked inside another's answer,
in the same process -- a confirm: in a prompt's action -- already holds
the input and goes on at once.  The desktop's own questions hold it too,
so that a background question does not draw itself over one the person is
answering.  Nothing reads the hold while nothing holds it but a test of a
class variable, once a pass.

A process that stops for the person while it holds the input -- in a
notifier for an error in the question's action, a halt, or the interrupt
key -- gives the hold back before its notifier is built and takes it back
when proceed lets it go on (giveBackBeforeWaiting and takeBackAfterWaiting:,
beside LibraryLocks class>>releaseHeldBeforeWaiting), as it gives back
every library lock: a stopped process runs no ensure:, and the desktop
standing aside for a process stopped in a notifier would never run the
notifier.  And the interrupt key goes to the process holding the input,
the one the person is answering, as 1983's went to the desktop's process,
which was the one running the question (ControlManager>>interruptName:):
a question whose action loops for ever holds the input for ever, and the
desktop's process, interrupted, would open a notifier that stands aside
for it.

Not the desktop's process running the question.  A background question
handed to the desktop's loop to run, as a window is, would run its
actions -- confirm:'s `answer := true', a caller's ^ -- in a process that
is not their home's, and would wait to be drawn until the desktop's
process came back from whatever it was doing.  And not a Mutex: the hold
lasts as long as the person takes to answer, and the interrupt key lets a
process inside a critical: section finish it first, for a DeferredStop's
grace (Bugs10 GUI-8).  The holder is one class variable, taken and given
back by compare-and-swap on its binding, and a process that wants it
waits a frame at a time: a waiter needs no count of wake-ups, one
interrupted or ended in its wait leaves nothing behind, and a frame is the
longest a pass of the desktop waits for anything (Bugs10 SIDE-121).

The desktop's own waits for the person are held too (Bugs11 SIDE-10).
The hold is asked between passes, not inside them, and a wait the
desktop's process was already in when a background question opened -- a
window being framed or moved, a menu up, a selection followed with a
button held -- went on reading the mouse beside the question: one click
both answered the question and placed the window being framed.  So
StandardSystemView>>getFrame, StandardSystemController>>move and the
menus' startUp: hold the input as a question does, in whatever process
they run, and a question waits for them.  And a question -- a prompt or
a yes or no, which hold with holdQuestionWhile: -- asked by a process
other than the desktop's takes the hold only while no mouse button is
down: a button held is a gesture the desktop's process is in the middle
of, and a selection being dragged is a loop inside a controller's
activity that asks nothing about the hold.  Only a question: a menu, or
a wait for a button, that such a process opens while a button is down
is opened for that press (Bugs10 SIDE-52 and SIDE-54), and takes the
hold at once.

A process beside the desktop in a wait of its own for the person holds
the input too (Bugs11 SIDE-11): Sensor waitButton, and Rectangle class>>
fromUser:, fromUserAspectRatio: and originFromUser:grid:, which every
other fromUser in the library comes to.  Sent from a forked process they
read the mouse beside the desktop's loops, and one press was both the
answer and a press in the window under the pointer: a selection there
collapsed to a caret, or was dragged out again with the rectangle.  And
such a wait that ends with a button still down -- waitButton answers at
the press -- leaves the desktop's loops standing aside until the button
comes up (Lingering, asked by waitWhileHeldElsewhere), since the press is
the waiting process's and the window under it would take the rest of it
for a press of its own.
"
Class {
	#name : 'ModalInput',
	#superclass : 'Object',
	#classVars : [ 'Holder', 'Lingering' ],
	#category : 'Interface-Framework'
}

{ #category : 'holding' }
ModalInput class >> holdWhile: aBlock [
	"Evaluate aBlock -- a question's drawing, its loop and the putting back
	 of what it covered -- with the mouse and the keyboard the active
	 process's alone, and answer what aBlock answers (Bugs11 GUI-7 and
	 GUI-5; the class comment).  Wait first for any other process's
	 question to be answered.  A process that already holds the input --
	 a question asked in another's answer -- goes on at once, and the
	 hold is given back when the outer one ends.

	 The finalization process's work is handed on first, as Controller>>
	 startUp hands it on (Bugs10 SIDE-104), since the wait for another
	 question's answer is a wait for the person too.  The take is inside
	 the ensure:, so that a process ended while it waits, or between
	 taking the hold and running aBlock, leaves no hold behind; the give
	 back is a compare-and-swap from this process, and so takes nothing
	 from a process that holds it since.

	 A process other than the desktop's that gives the hold back with a
	 mouse button still down leaves it lingering, noted before the hold
	 goes, so that the desktop's loops stand aside until the button comes
	 up (Bugs11 SIDE-11; the class comment)."

	^self holdWhile: aBlock waitingForNoButton: false
]

{ #category : 'private' }
ModalInput class >> holdWhile: aBlock waitingForNoButton: aBoolean [
	"holdWhile:, and holdQuestionWhile: if aBoolean, which then takes the
	 hold in a process other than the desktop's only while no mouse button
	 is down (Bugs11 SIDE-10; holdQuestionWhile:)."

	| me |
	me := Processor activeProcess.
	Holder == me ifTrue: [^aBlock value].
	Finalizer handOverBeforeWaiting.
	^[self takeFor: me waitingForNoButton: aBoolean.
	  aBlock value]
		ensure: [
			(Holder == me and: [(self isDesktop: me) not and: [Sensor anyButtonPressed]])
				ifTrue: [Lingering := me].
			self giveBackFrom: me]
]

{ #category : 'holding' }
ModalInput class >> holdQuestionWhile: aBlock [
	"Evaluate aBlock as holdWhile: does, but in a process other than the
	 desktop's take the hold only while no mouse button is down (Bugs11
	 SIDE-10; the class comment).  For a question -- a prompt, a yes or no
	 -- which a press already down cannot be meant for: that press is the
	 desktop's, a selection being dragged or a scroll bar held, whose loop
	 reads the mouse until the button comes up and does not ask about the
	 hold, so a question drawn then shared the mouse with it.  The
	 desktop's own questions are asked from its own gestures and are taken
	 at once."

	^self holdWhile: aBlock waitingForNoButton: true
]

{ #category : 'holding' }
ModalInput class >> waitWhileHeldElsewhere [
	"Wait for as long as a process other than the active one holds the
	 input.  Asked at the top of each pass of Controller>>controlLoop and
	 of ControlManager>>searchForActiveController, before the pass asks
	 about a button or reads a key (Bugs11 GUI-7 and GUI-5; the class
	 comment): the desktop's loop, and any controller's loop in a process
	 that is not answering the question up, stands aside for it.  And
	 while a button another process's wait ended with is still down
	 (Bugs11 SIDE-11; the class comment), the first pass to find it up
	 forgetting it.  Two reads of class variables when nothing holds the
	 input."

	| holder lingering me |
	me := Processor activeProcess.
	[holder := Holder.
	 (holder notNil and: [holder ~~ me])
		or: [(lingering := Lingering) notNil
			and: [lingering ~~ me
			and: [Sensor anyButtonPressed
				or: [(self classPool associationAt: #Lingering)
						compareAndSwapSlot: 2 from: lingering to: nil.
					false]]]]]
		whileTrue: [self waitAFrame]
]

{ #category : 'holding' }
ModalInput class >> holder [
	"Answer the process whose question holds the input, or nil (Bugs11
	 GUI-7; the class comment).  ControlManager>>interruptName: sends the
	 interrupt key to it."

	^Holder
]

{ #category : 'holding' }
ModalInput class >> giveBackBeforeWaiting [
	"Give the input back if the active process holds it, and answer
	 whether it did.  Sent, beside LibraryLocks class>>
	 releaseHeldBeforeWaiting, by a process about to stop and wait for
	 the person in a notifier, so that the desktop, which stands aside
	 while another process holds the input, runs the notifier (Bugs11
	 GUI-7; the class comment).  What it answers is handed to
	 takeBackAfterWaiting: when the notifier lets the process go on."

	^(self classPool associationAt: #Holder)
		compareAndSwapSlot: 2 from: Processor activeProcess to: nil
]

{ #category : 'holding' }
ModalInput class >> takeBackAfterWaiting: wasHolding [
	"Take the input back, waiting for any other process's question to be
	 answered first, if wasHolding -- what giveBackBeforeWaiting answered
	 before the active process stopped in a notifier that proceed has now
	 let go (Bugs11 GUI-7; the class comment): the question it was
	 answering, or whose action failed, is still up and reads the input
	 again."

	wasHolding == true ifTrue: [
		self takeFor: Processor activeProcess waitingForNoButton: false]
]

{ #category : 'private' }
ModalInput class >> takeFor: aProcess waitingForNoButton: aBoolean [
	"Make aProcess the holder once nobody holds the input and, if
	 aBoolean and aProcess is not the desktop's, no mouse button is down
	 (Bugs11 SIDE-10; holdQuestionWhile:)."

	| binding buttons |
	binding := self classPool associationAt: #Holder.
	buttons := aBoolean and: [(self isDesktop: aProcess) not].
	[(buttons not or: [Sensor anyButtonPressed not])
		and: [binding compareAndSwapSlot: 2 from: nil to: aProcess]]
			whileFalse: [self waitAFrame]
]

{ #category : 'holding' }
ModalInput class >> giveBackFrom: aProcess [
	"Let the input go if aProcess holds it, and only then.  Sent as a
	 question ends, and by ControlManager>>interruptName: for a holder it
	 finds suspended, which is answering nothing."

	(self classPool associationAt: #Holder)
		compareAndSwapSlot: 2 from: aProcess to: nil
]

{ #category : 'private' }
ModalInput class >> isDesktop: aProcess [
	"Answer whether aProcess is the desktop's, whose questions are asked
	 from its own gestures and so do not wait for a button to come up
	 (Bugs11 SIDE-10; holdQuestionWhile:), and whose waits that end with a
	 button down leave nothing lingering (Bugs11 SIDE-11; holdWhile:)."

	^ScheduledControllers notNil
		and: [ScheduledControllers activeControllerProcess == aProcess]
]

{ #category : 'private' }
ModalInput class >> waitAFrame [
	"Wait a frame, the longest a pass of the desktop's loops waits for
	 what no input word announces (Bugs10 SIDE-121), before the hold is
	 asked about again.  A Delay and not a yield, so that a question
	 asked at a priority below the waiter's runs meanwhile."

	(Delay forMilliseconds: 16) wait
]
