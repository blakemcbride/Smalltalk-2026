"
A press belongs to the window and the pane where it was made, not to the
ones the pointer has moved onto by the time the image comes to it (Bugs10
SIDE-55).

1983's control loop asks isControlActive, and its controller's activity
asks viewHasCursor and, through controlToNextLevel, each subview's
isControlWanted, on every pass, and every one of them reads the pointer
live, through primitive 90, while the buttons are the ones the input
process has taken from the queue.  A press with a move after it in one
instant -- a hand that clicks and moves on before the image has looked, or
a script that posts both at once -- is taken in whole before any of them
looks again, so the press went to whatever the pointer had moved onto: a
probe that pressed in window B's text and moved back into window A's in
one instant had A, whose text held control, select where the pointer was,
and B was never asked; pressing in the right pane of a window with a move
into its left pane did the same.  And when the press came after the loop
had asked isControlActive but before its activity looked at the button,
the press was taken by the pane that held control however far from it the
press was made.

The questions here answer with InputSensor>>controlPoint, the place of a
press that no controller has taken yet, and the pointer as it is
otherwise; InputSensor's comment says what pending means and why a press
stops being pending where it does.  controlLoop is what says it: a pass
notes the press pending as it begins, runs its activity only if no newer
press has come by the time it would, and marks the press it noted taken
once the activity has run.  The controller that runs such a pass is the
one the press belongs to: every controller above it has handed control
down by the press's place, and one whose view does not hold it gives
control up at the question that begins the pass.  From the pass after,
the questions read the pointer live, as 1983's did, so what a controller
does with a button held -- a switch giving up when the hand leaves it, a
bit editor painting where the pointer goes -- is as it was.

Every 1983 question that reads the pointer in its own body is restated
with controlPoint where it is: here, MouseMenuController>>isControlActive,
StandardSystemController>>isControlActive, ScrollController>>
scrollBarContainsCursor and FormMenuController>>isControlActive.  The
rest -- isControlWanted, ScrollController's and ListController's
isControlActive and the others -- ask viewHasCursor or one of those.
ParagraphEditor>>processMouseButtons, which took any button held as a
press in its text, asks viewHasCursor first now, as MouseMenuController>>
controlActivity always has, and so does BitEditor>>controlActivity, which
painted for any red button held (Bugs10 SIDE-59); FormEditor>>
controlActivity, which asked viewHasCursor before it read the buttons,
reads them first (Bugs10 SIDE-60).

A click -- a press of red and its release in one instant, which no
controller sees held -- is asked about as a press is, at its own place,
until a controller has had a pass with it (Bugs10 SIDE-62; InputSensor's
comment has the fault).  The controllers that act on a red press act on
a click as on a press and a release at that place, each marking it taken
as it acts so that no later pass acts on it again: a text places the
caret or selects (ParagraphEditor>>processMouseButtons, with Paragraph>>
mouseSelect:to: pivoting where the click went down), a list selects
(MouseMenuController>>controlActivity sends redButtonActivity, which is
also how a window hands a click down to its panes), a switch fires
(SwitchController>>isControlWanted and controlTerminate), a scroll bar
scrolls (ScrollController>>scroll, scrollDown, scrollUp and
scrollAbsolute), and a bit editor paints (BitEditor>>controlActivity,
Bugs10 SIDE-61).  StandardSystemController>>isControlActive gives control
up for a click outside the window as for a press there, so that the
dispatch gives the window clicked control, and so does FormEditor's, the
other that keeps control while no button is held; FormEditor>>dragForm
ends for a click as for a press.  A click on a place that no controller
acts on is taken by the pass that knew of it, here, or dropped by
ControlManager>>searchForActiveController if no window wants it, and is
never kept for a controller that comes to control later.

A click of yellow or blue is the same, a press and a release of its
button (Bugs10 SIDE-67; InputSensor's comment has the fault): the window
and the pane are asked about it where it went down, MouseMenuController>>
controlActivity and ParagraphEditor>>processMouseButtons open the
button's menu for it, and isControlActive here, and in the panes that
restate it, gives control up for a blue one as for a blue press, so that
the window's menu opens.

The loops that follow the hand yield on each pass (Bugs10 SIDE-112).
controlLoop yields once a pass, as 1983's does, but a pass's activity
can be a loop of its own that runs until the person lets a button go or
presses one, and 1983 wrote most of those as bare backward jumps: a list
following a held button (ListController>>redButtonActivity and
SelectionInListController's), a text selection being dragged (Paragraph>>
mouseSelect:to:), a scroll-bar marker being dragged (ScrollController>>
scrollAbsolute), a bit editor painting (BitEditor>>controlActivity), a
form editor's brush following the pointer, copying or rubber-banding
(FormEditor>>dragForm, trackFormUntil:, repeatCopy, rubberBandFrom:until:
and rubberBandCurve:to:until:), a window being moved (DisplayObject>>
follow:while:, which StandardSystemController>>move sends), and Rectangle
class>>fromUserAspectRatio:'s corner.  -run runs every process on one
thread, and a process is not preempted by one of its own priority, so
for as long as the person held the button -- or, in a form editor, merely
rested the pointer in it -- no other process at the desktop's priority
ran, a do-it's `[...] fork' among them.  On a desktop of seven windows a
counter forked beside it, at its priority and yielding on every pass,
ran three times in the 6,000,000 bytecodes a list was held for, and no
more than five in any of the others (test_image's SIDE-112 check).
Each yields now, as 1983's own Rectangle class>>fromUser: and
StandardSystemView>>getFrame always did and as the menus' loops do
(Bugs10 SIDE-107).  The yield is the last thing in each pass, after the
pointer has been read, so that the loop's question about the button and
its read of the pointer stay as close together as they were (SIDE-52's
race, ListController's comment); and it is in the loops and not in
Sensor's questions about the buttons, which every isControlWanted and
isControlActive asks too: a yield there would hand the processor to a
busy process beside the desktop several times in each pass of its
search, where once a pass is 1983's rule.

A yield gives way only to a process at the same priority, so each of
those loops, with the waits for the person beside them -- waitButton,
waitNoButton, a menu, a window's frame -- still held a core at full speed
while it waited, and a process below the desktop's priority did not run
at all.  The yield in each is Sensor yieldUntilInputSince: now, which
waits for the next input word, or a frame, and then yields, so the pass
and the yield stay where SIDE-112 put them (Bugs10 SIDE-123;
InputSensor's comment in this package).
"
Extension { #name : 'Controller' }

{ #category : '*Graphics-Fixes' }
Controller >> controlLoop [
	"Run the receiver's activity for as long as it keeps control.

	 1983's, but a pass notes the press pending as it begins, runs the
	 activity only if no newer press has come by the time it would, and
	 marks the press it noted taken once the activity has run with it
	 (Bugs10 SIDE-55; the comment above).  A press that came while the
	 pass asked isControlActive, or while it yielded, was not asked about
	 by that question, and is left for the next pass to ask; one that came
	 while the activity ran is marked by the pass after, which asks about
	 it from the beginning.  What is noted is controlPress, so a click no
	 controller has taken is noted, asked about and marked the same way
	 (Bugs10 SIDE-62): the pass that knew of it from the beginning is the
	 last it is kept for.

	 And a pass in the desktop's own process first suspends it for as long
	 as nobody can be at the run (Bugs10 SIDE-120; ControlManager>>
	 suspendWhileNobodyCanBeHere): an image saved from a running desktop
	 with a window holding control resumes its desktop's process here,
	 and under -serve this loop went round with nobody at it for the life
	 of the server, the window's activity and a yield at a time.

	 And each pass ends waiting for the next input word, or a frame,
	 unless one was taken since the pass began (Bugs10 SIDE-121;
	 ControlManager's comment in this package): this loop went round as
	 fast as the processor would let it while the pointer rested in a
	 window and nothing happened.  The mark is taken before the first
	 question of the pass, so whatever the pass saw came before it, and a
	 word taken while it ran -- while its activity ran a loop of its own
	 until a button came up, say -- sends it round again at once.

	 And a pass in a process that is not answering the question up -- a
	 prompt or a yes or no asked by another process -- stands aside until
	 it is answered, after its yield and before it asks about a press or
	 its activity reads a key (Bugs11 GUI-7 and GUI-5; ModalInput's
	 comment): the window under a background question took some of the
	 keys typed for it, and the clicks made on it.  After the yield,
	 because the yield is where a question asked beside this loop begins
	 to be drawn."

	| press current mark |
	[mark := sensor inputMark.
	 press := sensor controlPress.
	 self isControlActive] whileTrue: [
		ScheduledControllers suspendWhileNobodyCanBeHere.
		Processor yield.
		ModalInput waitWhileHeldElsewhere.
		current := sensor controlPress.
		(current isNil or: [current == press]) ifTrue: [
			self controlActivity.
			sensor pressTaken: press].
		sensor waitForInputSince: mark]
]

{ #category : '*Graphics-Fixes' }
Controller >> startUp [
	"Give control to the receiver: 1983's control sequence, initialize,
	 loop and terminate, after handing the finalization process's work to
	 a new process if this one is it (Bugs10 SIDE-104).

	 A controller started up by a program, and not by the desktop's
	 search, is a wait for the person: confirm: starts a
	 BinaryChoiceController and FillInTheBlank's request: its own, and
	 each runs its loop on the process that asked until the person
	 answers.  Asked from a #finalize or a #mourn, that was the
	 finalization process, and nothing was finalized or mourned anywhere
	 until the answer came.  Finalizer class>>handOverBeforeWaiting says
	 what becomes of the waiting process; for any other, the desktop's
	 included, it is one comparison."

	Finalizer handOverBeforeWaiting.
	self controlInitialize.
	self controlLoop.
	self controlTerminate
]

{ #category : '*Graphics-Fixes' }
Controller >> isControlActive [
	"Answer whether the receiver keeps control: while the place a press is
	 decided by is inside its view and the blue button is not pressed.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; the comment above), and giving
	 control up for a click of blue as for a press of it, so that the
	 window's menu is opened (Bugs10 SIDE-67; InputSensor's comment)."

	^(view containsPoint: sensor controlPoint) & sensor blueButtonPressedOrClicked not
]

{ #category : '*Graphics-Fixes' }
Controller >> viewHasCursor [
	"Answer whether the place a press is decided by lies inside the inset
	 display box of the receiver's view: where the button went down while
	 no controller has taken the press, the cursor as it is otherwise.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; the comment above).

	 And answering false for a controller that has been released, whose
	 view is nil (Bugs10 SIDE-93).  The desktop's search asks every
	 scheduled controller isControlWanted, which asks this, over the
	 collection it read as it began (ControlManager's comment in
	 lib/Concurrency), so a window that another process closes while the
	 search is going on -- a process of a higher priority, which preempts
	 the desktop's, or any other on a second worker -- is asked once more
	 after its release: `containsPoint:' was sent to nil, in the
	 desktop's own process, whose notifier then took the screen.  The
	 view is read once, so that a release between a test and a use
	 cannot make the use fail; a view released after the read is still a
	 view, and answers about the place it had."

	| v |
	v := view.
	v isNil ifTrue: [^false].
	^v containsPoint: sensor controlPoint
]

{ #category : '*Graphics-Fixes' }
Controller >> signalNoDesktop [
	"Raise the Error that says my view's window cannot be opened, there
	 being no desktop to open it on, and answer what the signal answers
	 (Bugs10 SIDE-109; StandardSystemController's comment in this
	 package says why an Error).  Sent by the opens and by ControlManager>>
	 scheduleActive: and scheduleActiveNoTerminate: before they draw or
	 schedule anything.  The window's label is in the sentence when it has
	 one, since the sentence may be all that is seen of it, on standard
	 error."

	| label |
	label := (view isKindOf: StandardSystemView)
		ifTrue: [view label]
		ifFalse: [''].
	^Error new signal: 'no desktop: the window ',
		(label isEmpty ifTrue: [''] ifFalse: ['labelled ' , label , ' ']),
		'is not opened; there is no desktop to open it on'
]
