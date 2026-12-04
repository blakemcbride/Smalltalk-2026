"
Sensor waitButton and Sensor waitNoButton, when there is nobody to press a
button.

Both are 1983's, and both are a spin on the mouse state with no exit but
the mouse: `[self anyButtonPressed] whileFalse'.  In a headless image there
is no mouse, so `st2026 -serve img 'Sensor waitButton'' never answered, never
raised, and never finished; the worker stayed in that loop until the
process was killed, and with one worker configured that was the whole
server (Bugs4, section 11).  Line, Circle, Curve, Spline and LinearFit all
open their examples with `Sensor waitButton', so `Line example' was the
same hang under a different name, and so was `Rectangle fromUser', which is
where `Form fromUser' goes.

Bugs2 B11 settled what the answer is for the Object side of this -- halt,
notify:, confirm: and inspect -- and the rule it arrived at is the rule
here: ask Object>>canOpenUserInterface, and where there is a screen do
exactly what 1983 did.  Where there is not, the two families part company.
B11's methods signal a resumable Warning, because a person dismissing a
notifier IS resumption and there is a sensible unhandled answer -- carry
on.  These have no such answer.  waitButton must produce the point the
person clicked, and there is no point; resuming with nil would put nil into
`aCircle center:' and raise something unrecognisable three sends later.  So
these raise an Error, which under -serve ends the one request that asked
for a click and gives the worker back.

A menu, a FillInTheBlank and a BinaryChoice asked directly are questions
with such an answer -- nothing chosen, 0; never mind, the empty String;
no -- that every sender already has a branch for, so they follow
confirm:'s rule: a resumable Warning, resumed with the answer (Bugs10
SIDE-107; PopUpMenu's, FillInTheBlank's and BinaryChoice's comments in
this package).  They spun with no desktop, waiting for a button or a
key nothing can press, until then.

Both families ask Object>>canAskUser, which is canOpenUserInterface's
desktop or a window open for -run (Bugs10 SIDE-113): each of these waits
reads Sensor in a loop of its own and needs no desktop, only a screen
with the person at it, and asked under -run before the desktop's first
searchForActiveController -- by a start-up before its control loop --
waitButton raised `no display' and a menu answered 0 with the window up.
hasWindow is the question about the window, primitive 210's command 0.
It is Kernel-Exceptions', with canHaveUser, beside the canAskUser and
canOpenUserInterface that ask them, since a profile without this package
asks them too (Bugs10 SIDE-117).

The display path also gained a `Processor yield' inside the spin, which
1983's does not have.  Its loop compiles to a bare backwards jump, and with
native workers that is one core held at 100% for as long as the person
takes to decide.  Every neighbouring 1983 wait loop -- ScrollController's,
Rectangle class>>fromUser:'s -- already yields, so this is the same wait
written the way the code beside it writes one.

buttonEdgePoint and the class side's install are another matter: where a
button changed, as against where the pointer is now, which a menu needs
in order to choose where it was let go (Bugs10 SIDE-42; EdgeInputState's
class comment has the fault).

waitButton and waitNoButton answer that place too (Bugs10 SIDE-50).
1983's answer `self cursorPoint' once the loop has seen the button change,
and the loop sees the button as the input process has taken it from the
queue while cursorPoint reads the pointer live, through primitive 90.
Whatever came into the queue in the same instant as the edge is taken in
with it, before the loop looks again, so a press or a release with a move
after it -- a hand that clicks and moves on before the image has looked, or
a script that posts both at once -- was answered at the place the pointer
had moved to: `Line example', `Sensor waitClickButton', and the place
FillInTheBlank's and BinaryChoice's examples open a prompt at all took a
point the person never clicked.  A probe that pressed at 400@300 and
moved to 1000@700 in one instant had 1000@700 from waitButton, and the
same with a release at 420@320 from waitNoButton.  They answer the place
the input stream gives for the edge that ended the wait -- the press for
waitButton, the release for waitNoButton -- which is where cursorPoint
would have been had the image looked at that instant, and the live cursor
only when nobody has noted one (a plain InputState, or no button yet).

They answer that place only for an edge taken while they wait (Bugs10
SIDE-54).  When the buttons are already as asked as a wait begins --
waitNoButton with nothing pressed, waitButton with a button held -- the
wait is over at once and the last edge is one from before it, and the
place of that edge was answered: a release however long ago, wherever
the hand has gone since, or the press that began a drag that has moved
on.  1983 answers the cursor as it is there, and that is the only answer
that is not stale.  A probe that let go at 420@320, moved the pointer to
700@500 and asked waitNoButton had 420@320; one that pressed at 500@400,
moved to 800@600 with the button held and asked waitButton had 500@400.
Each wait now notes the last edge as it begins and answers an edge's
place only if a later one has been taken by the time the loop ends; the
note is CurrentInputState's own Point, which EdgeInputState makes anew for
every edge and never changes in place, so it is the same object exactly
as long as no edge has been taken.  Path, Spline and LinearFit's examples
send waitButton a second time while the press they have just seen is
still held, and so take the cursor as it is, as they did in 1983.

controlPoint, pendingPress and pressTaken: are where the controllers ask
which window and which pane a press belongs to (Bugs10 SIDE-55).  Every
control loop asks on every pass whether its controller keeps control and
which controller under it wants control -- isControlActive,
isControlWanted, viewHasCursor, scrollBarContainsCursor -- and 1983's
answers read the pointer live, through primitive 90, while the buttons
they see are the ones the input process has taken from the queue.  A
press with a move after it in one instant -- a hand that clicks and moves
on before the image has looked, or a script that posts both at once -- is
taken in whole before any of them looks again, so the press went to
whatever the pointer had moved onto, and a press in one pane with a move
into another was taken by the other: a probe that pressed in window B's
text with a move back into window A's in one instant had A, which held
control, select from the pointer, and B was never asked, and the same
with the two panes of one window.  The fix at the window level alone was
tried, and changed nothing: the pane in control answers first, from the
pointer, and takes the press before its window is asked.

So the questions answer with controlPoint, which is the place of the press
for as long as it is pending, and the pointer as it is otherwise.  A press
is pending from the moment the input process takes its button's going
down (EdgeInputState notes it) until the button comes up or a controller
has taken it, and Controller>>controlLoop says when that is: once a
controller that knew of the press when its pass began has run a pass of
its activity with it.  That is the controller the press belongs to -- every
controller above it has handed control down to it by the press's place,
and every one beside it has given control up -- and from then on the
questions read the pointer live, as in 1983, so that the drags made with
the button held behave as they did: a switch that the hand leaves before
letting go gives up, a bit editor paints where the pointer goes, a press
on nothing but a window's label or the desktop is a held button that the
pane or the window the hand drags it into takes, as it was.  A press
nobody wants at all is marked taken by ControlManager>>
searchForActiveController for the same reason.  What changes is only the
instant of the press: the controllers that would have been asked had the
image looked when the button went down are asked about the place where it
went down.  The release that ends a press is a release wherever it was:
whether a switch fires is still decided by the pointer as it is when the
image comes to the release.

pendingClick answers a press of the red button that came up before any
controller had taken it, which is to say before any saw it held (Bugs10
SIDE-61): a press and its release in one instant.  A bit editor paints
the cell where such a click went down; EdgeInputState's class comment
says how long one is kept.

And a click is a press for the questions too, until a controller has
taken it (Bugs10 SIDE-62).  SIDE-61 made the bit editor alone read it,
and every other controller passed it by, as 1983's do: a quick click --
a hand that clicks before the image has looked, or a script that posts
the press and the release at once -- placed no caret in a text, selected
no item in a list, fired no switch, scrolled no scroll bar, and gave no
window control, for the window in control keeps it while no button is
held.  A probe that clicked so on a word of an inactive text, on an item
of a list and on a switch, each in another window, and in a text's scroll
bar, had none of them act and the first window keep control throughout.
And a click no controller took was kept until the next press, so a
controller that came to control later without a press, with the click
in its view, took it then: a click on the bare desktop, with a bit editor
opened over the place afterwards and the pointer moved into it, painted
the cell under the old click.  controlPress answers the press pending
while its button is held, as before, and otherwise the click pending, and
controlPoint answers its place; Controller>>controlLoop notes controlPress
as a pass begins and marks it taken once the pass has run, and
ControlManager>>searchForActiveController marks it taken when no
controller wants it, so that a click is asked about where it was made by
the controllers that would have been asked about a press held there, is
taken by the one it belongs to, and is dropped by the dispatch if it
belongs to none.  The controllers that act on a press act on a click as
on a press and a release at once (Controller's comment in this package
says which); one that keeps control with no button held,
StandardSystemController, gives it up for a click outside its view as for
a press.  And a press that anything saw held -- a controller, a modal
wait such as waitButton, a do-it that asks buttons -- is not a click when
it comes up, so that nothing but a click is acted on afterwards as one
(EdgeInputState>>mouseButtons and its class comment).

And a modal wait for a button takes a click made while it waits as a
press and a release at its place (Bugs10 SIDE-64).  waitButton, the
loop StandardSystemController>>move follows the pointer with, Rectangle
class>>fromUser: and originFromUser:grid:, BitEditor class>>
locateMagnifiedView:scale:, where `aForm bitEdit' is placed, and a menu
waiting for its button to go down (PopUpMenu>>startUp: and the two
beside it) each spin until they see a button held, and a click -- a
press and its release in one instant, which nothing sees held -- holds
none when they look: a probe that clicked so at 300@200 while a process
waited in waitButton and then pressed slowly at 500@400 had 500@400 from
it, and a do-it that ran fromUser, fromUserAspectRatio: 2@1, a bit
editor's placing, a menu, originFromUser: 40@30 and waitButton one after
another, each given a click in one instant, and then moved its own
window and put it down with one, never finished, the first wait taking
the first press made slowly afterwards and the moved window following
the pointer for good.  Each of them notes as it begins the
click pending then, if any, and ends for a click of its button that is
not that one -- newClick:since:, with pendingClick: saying which button
a click was made with -- as for a press: the place is where the click
went down, its release is where it came up, and the wait marks it taken
so that no controller acts on it afterwards.  A click made before the
wait began is not an answer to it, as a press made and let go before it
began is not: that one is left to the controllers, who drop it.

And the click a wait ends for is a click made since it began, whether or
not a controller has taken it (Bugs10 SIDE-69).  The waits noted the click
pending with pendingClick: and asked newClick:since: for another that no
controller had taken, which is the controllers' question and not the
wait's.  A wait in the desktop's own process runs inside a controller's
activity, with no controller running beside it, and was answered; but a
wait in a process forked beside the desktop's at the desktop's priority
shares the processor with it, and the desktop looks at a click as soon as
its turn comes -- ControlManager>>searchForActiveController marks taken a
click no window wants, and a controller in control marks taken the click
its pass knew of -- so a click the desktop looked at first was gone when
the wait looked, and the wait took the next press made slowly, which both
see held.  A probe that forked `Rectangle originFromUser: 20@10 grid:
1@1', `Sensor waitButton' and `Rectangle fromUser' one at a time at
priority 4 and clicked once on the bare desktop for each had five, one and
three of ten lost, and a process that ran nine such waits in turn, three
of each, lost five of them in one run and three in the next.  The waits
note lastClick:, the click last made taken or not, and newClick:since:
answers the click last made if it is not that one, so the wait ends for
a click as for a press held, whichever process looks first.  It takes
the click as before, so no controller acts on it after the wait has; a
controller that looked first has acted on it already, as it acts on a
press held while such a wait sees it too.

And a click of yellow or blue is a press and a release of its button too
(Bugs10 SIDE-67).  Only red's were kept, so a quick click of the others
-- a hand that clicks before the image has looked, a script that posts
both edges at once -- did nothing: a probe that clicked yellow so on an
item of a list and on a text, and blue on the text of a window, had no
menu open and nothing chosen, where a slow click of each, let go where
it went down, chose the item the menu put there.  The click of every
button is kept now (EdgeInputState's class comment), and pendingClick:
answers the one its button names, pendingClick still red's alone;
controlPress answers a click of any button, so that the windows and the
panes are asked about it where it went down, as about a press held
there.  The controllers whose yellow and blue activities open menus act
on such a click as on a press of its button: MouseMenuController>>
controlActivity and ParagraphEditor>>processMouseButtons, and a pane
gives up control for a blue click as for a blue press, so that its
window's menu is opened (Controller, ListController, ParagraphEditor,
BitEditor, FormEditor and FormMenuController>>isControlActive, with
blueButtonPressedOrClicked), and the screen's menu is opened for a
yellow click on the desktop (ScreenController>>isControlWanted and
isControlActive).  A controller acts on one through actOnClick:by:during:,
which keeps it as the click being acted on while the activity runs, for
two reasons.  The menu the activity opens is asked for after the click
is over, and a click made before a menu was asked for is not an answer to
it (SIDE-64), so the menu asks clickActedOn: for the one that opened it,
opens where it went down and chooses where it came up, as for a press
held, and takes it.  And an activity may send controlActivity again: a
window with no yellow menu passes control to the pane under the click,
which is to act on it, and a text or a list with no menu flashes and does
the same, and would act on it again, for ever; clickToActOn:by: answers
the click to a controller that is not already acting on it.  The click is
marked taken once the outermost activity is over, as a red press is.

And showing a cursor of another offset undid a move made while it was
shown (Bugs10 SIDE-71).  1983's currentCursor: keeps the hot spot where it
is by putting the pointer the difference of the two offsets away from where
it reads it, `self primCursorLocPut: self cursorPoint + newCursor offset':
a read through primitive 90 and a warp through primitive 91 some twenty
bytecodes later.  On the Alto nothing moved the pointer in between.  Here
the desktop's interpreter runs in slices and the pointer moves between them
-- the pump delivers a hand's motion, -inject a script's -- so a slice that
ended after the read and before the warp put the pointer back where it had
been read, and the move was lost.  It is the race Cursor>>showGridded: had
(Bugs10 SIDE-68), and every Cursor>>show and showWhile: of a cursor whose
offset differs runs it: a scroll bar's cursors as the hand moves over it,
and the end of every gesture that put up a cursor of its own.  A process
that showed the cross-hair and then the arrow in a loop while a script
moved the pointer three hundred times, two slices apart, had 87 of the
moves undone, and none when the two cursors had the same offset.  No order
of statements here closes the gap, since a slice can end between any two
of them, so currentCursor: moves the pointer by the difference through
primCursorLocMoveBy:, primitive 216, which reads the pointer and moves it
from there inside one bytecode: a move made before it is moved by the
difference with the rest, and one made after it stands.

And two processes changing the cursor at once moved the pointer by a
difference neither change made (Bugs10 SIDE-74).  currentCursor: read
CurrentCursor, a class variable every process shares, for the offset it
was leaving, moved the pointer by the difference, and stored newCursor
after it, so a process that changed the cursor between the read and the
store -- another worker, or under -run a process of higher priority --
had its change counted twice: the second process moved the pointer away
from the cursor the first was replacing, and the first then moved it
from that same cursor again.  The hot spot is kept still by those moves
alone, and nothing put it back.  Eight workers under -serve, each showing
the cross-hair, the origin cursor and the arrow three thousand times,
left `Sensor cursorPoint' at -370@-372 and at 70@10 from where it began
in two runs, the arrow shown at the end; and on the desktop's one thread a
process at user-interrupt priority that showed the origin cursor or the
arrow every millisecond, beside one showing the cross-hair and the arrow
in a loop, moved it 135@75 in three thousand wakes.  1983's had the same
race between priorities, which are preemptive in the Blue Book too.  The
change is now made by compare-and-swap on CurrentCursor's binding, the
Association every method that names it holds, as Measure counts (Bugs07
KERNB-10), and the pointer is moved by the difference between newCursor
and the cursor the swap took out: each change moves it by the step that
change made, so whatever order the moves come in, and they commute, they
add up to the difference between the first cursor and the last, and the
hot spot ends where it began.  For that the moves have to be whole as
well: primitive 216 read the pointer and stored the moved place under
two holds of the VM's input lock, one step on -run's one thread and two
among workers, and with this half alone eight workers still moved the
hot spot -50@-50, -55@-55 and -144@-144 in three runs; it is one hold
now (src/gfx/display.c, GFX_move_pointer_by).  Lock-free rather than
under a Mutex because every Compiler evaluate: on every worker shows the
execute cursor and then the arrow, and a lock there would be one every
compile waits on.  The cursor handed to the display (Cursor class>>
currentCursor:) is read again until it is still current after it has
been shown, so the shape shown is not one another change has replaced.
What this does not do is make Cursor>>showWhile: right for two blocks
that overlap without nesting: each puts back the cursor it found, and
the one that ends last puts back a cursor the other put up, as in 1983;
no lock mends that without holding it across the block.

And the desktop's loops wait for input between passes where nothing has
happened (Bugs10 SIDE-121).  ControlManager>>searchForActiveController
and Controller>>controlLoop note inputMark as a pass begins and send
waitForInputSince: with it as the pass ends, which waits until the next
input word is taken, or a frame, unless one has been taken since the mark
-- EdgeInputState's class comment has the fault and the wait -- and only
where the VM says this run may wait (mayWaitForInput, primitive 210's
command 4): under -run, unless the run is timed in bytecodes, by a
bytecode limit, -wiggle or an -inject script still to post.  Everywhere
else the loops go round a pass and a yield at a time, as 1983's did.

And so do the waits for the person (Bugs10 SIDE-123).  waitButton and
waitNoButton, a menu waiting for its button and then following it, a
window's frame being placed and dragged out, a list, a text selection or
a scroll bar following a held button, a bit editor or a form editor at
work, a window's label following the pointer -- every loop that goes
round until the person presses, moves or lets go -- went round a pass
and a yield at a time while it waited, as the desktop's loops had, so a
desktop sitting in one held a core at full speed for as long as the
person took.  A desktop image whose start-up forked, at the desktop's
priority, waitButton, waitNoButton with a button held, a menu waiting
for its button and then following it, and a window's frame being
placed and then dragged out took 2.13 s of processor in 3.3 s, each
wait found ready to go round again every time it was looked at.  Each
such loop ends its pass with yieldUntilInputSince: instead, the
desktop's wait and SIDE-112's yield in one: it waits for the next input
word, or a frame, unless a word has been taken since the mark it is
given, where the run may wait (waitForInputSince:); then gives the
processes at its priority a turn, as the yield did, so a process forked
beside the loop still runs between its passes; and answers the mark for
the next pass, taken before the next pass asks its first question, so a
word taken while a pass runs sends the loop round again at once.  A
loop begins with no mark, nil, and its first pass goes round at once,
as the desktop's first pass does.  What a pass asks is unchanged, so a
click made while one waits ends it as before, at the place it went down
(Bugs10 SIDE-64 and SIDE-69); and where the run may not wait -- an
-inject script still to post, a bytecode limit, -wiggle, -serve -- the
pass is the yield it was.  A loop that follows the pointer while the
person moves it with a button held is woken by each move: where the
loops wait, the pump that sees the hand move the pointer puts its place
in the stream (GFX_pump in src/gfx/display.c), where the VM held a move
until the next edge or key and such a loop, woken only by its frame, saw
the pointer sixty times a second.  The loops whose pass flashes -- Rectangle
class>>fromUser:'s corner, fromUserAspectRatio:'s, and a menu with a
heading while the pointer is outside it -- sleep 120 ms in
DisplayScreen>>flash: each pass already, and are left as they were.
"
Extension { #name : 'InputSensor' }

{ #category : '*Graphics-Fixes' }
InputSensor >> currentCursor: newCursor [
	"Set newCursor to be the displayed Cursor form.

	 1983's, with the pointer moved by the difference of the two offsets
	 from wherever it is as it moves, in one step, so that a move made
	 while this runs is kept and not put back (Bugs10 SIDE-71; the comment
	 above).  The offset is still applied here alone, once (Bugs10
	 SIDE-70; Cursor>>showGridded:).

	 And with the cursor it replaces taken in the same step as the store,
	 by compare-and-swap on CurrentCursor's binding, so that the pointer
	 moves by the difference between newCursor and the cursor it really
	 replaced, and the moves of processes changing the cursor at once add
	 up to the difference between the first cursor and the last; then the
	 cursor shown is the one current when it is shown (Bugs10 SIDE-74; the
	 comment above)."

	| binding old shown |
	binding := InputSensor classPool associationAt: #CurrentCursor.
	[old := binding value.
	 binding compareAndSwapSlot: 2 from: old to: newCursor] whileFalse.
	old offset = newCursor offset
		ifFalse: [self primCursorLocMoveBy: newCursor offset - old offset].
	[shown := CurrentCursor.
	 Cursor currentCursor: shown.
	 CurrentCursor == shown] whileFalse
]

{ #category : '*Graphics-Fixes' }
InputSensor >> primCursorLocMoveBy: delta [
	"Move the cursor by delta, a Point, from wherever it is: the VM reads
	 the pointer and moves it from that reading in one step, between which
	 no slice ends and no move comes in (Bugs10 SIDE-71; the comment
	 above).  Where the primitive fails -- a delta that is not two
	 SmallIntegers, a VM without it -- the read and the move are two steps,
	 as 1983's were, and a move made between them is undone."

	<primitive: 216>
	self primCursorLocPut: self primMousePt + delta rounded
]

{ #category : '*Graphics-Fixes' }
InputSensor >> primCursorLocGrid: gridPoint offset: offsetPoint [
	"Put the cursor point -- the pointer less offsetPoint, the offset of
	 the cursor shown -- on the point of the grid gridPoint nearest it,
	 from wherever the pointer is: the VM reads the pointer, grids it as
	 Point>>grid: does and warps it there in one step, warping only if
	 that moves it (Bugs10 SIDE-72; Cursor>>showGridded:, which sends
	 this).  Where the primitive fails -- a grid or an offset that is not
	 two SmallIntegers, a VM without it -- the read and the warp are two
	 steps, as 1983's were, and a move made between them is undone."

	<primitive: 217>
	| here there |
	here := self primMousePt.
	there := (here - offsetPoint grid: gridPoint) + offsetPoint.
	there = here ifFalse: [self primCursorLocPut: there]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> buttonEdgePoint [
	"Answer where the cursor was when a mouse button last went down or came
	 up -- what cursorPoint would have answered at that instant, wherever
	 the pointer has gone since -- or nil if no button has changed, or the
	 installed InputState keeps no such place (Bugs10 SIDE-42).

	 The place is whole on a display of any size.  A location word carries
	 a coordinate of at most 4095, and this used to take a coordinate
	 noted at 4095 from the pointer as it was, which had moved on by the
	 time anyone asked; EdgeInputState notes the whole coordinates the VM
	 keeps beside the words instead (Bugs10 SIDE-51).

	 The place is a cursor point of the cursor that was shown when the
	 button changed.  This used to take the offset of the cursor shown as
	 it was asked off the pointer's place, and a gesture that changes the
	 cursor in between -- StandardSystemController>>move, which asks once
	 the origin cursor has been put away -- was answered a place off by
	 the difference; EdgeInputState takes the offset off as it takes the
	 edge instead (Bugs10 SIDE-58; its class comment has the fault).  The
	 answer is a copy, a new Point on every ask as the subtraction made
	 it, so that a sender that changes it in place cannot change the
	 place noted, which the waits below and the next sender read."

	^CurrentInputState buttonEdgePoint copy
]

{ #category : '*Graphics-Fixes' }
InputSensor >> controlPoint [
	"Answer the place the controllers ask about when they decide which of
	 them a press belongs to: where the button went down while that press
	 is held and no controller has taken it (Bugs10 SIDE-55), or where a
	 click went down while no controller has taken it and no button is
	 held (Bugs10 SIDE-62), the cursor as it is otherwise; the comment
	 above has both.  The place is the cursor point of the cursor that was
	 shown when the button went down."

	| current |
	current := self controlPress.
	^current isNil
		ifTrue: [self cursorPoint]
		ifFalse: [current key]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> controlPress [
	"Answer the press whose place controlPoint answers, or nil: the press
	 now held that no controller has taken yet, or, while none is, the
	 click a button last made that no controller has taken (Bugs10
	 SIDE-62; the comment above) -- the click of any button (Bugs10
	 SIDE-67).  An object to hand back to pressTaken: once a controller
	 has had a pass with it, and nothing else.  A press puts the click
	 before it away, so the two are never pending at once."

	| current |
	current := CurrentInputState pendingPress.
	(current notNil and: [self anyButtonPressed]) ifTrue: [^current].
	^CurrentInputState pendingClick: 7
]

{ #category : '*Graphics-Fixes' }
InputSensor >> pendingPress [
	"Answer the press now held that no controller has taken yet, or nil:
	 an object to hand back to pressTaken: and nothing else (Bugs10
	 SIDE-55; the comment above)."

	^CurrentInputState pendingPress
]

{ #category : '*Graphics-Fixes' }
InputSensor >> pendingClick [
	"Answer the click the red button last made that no controller has
	 taken -- a press that came up before any controller had taken it,
	 which no controller saw held -- or nil: an object whose key is the
	 cursor point where the button went down, to hand back to pressTaken:
	 once acted on (Bugs10 SIDE-61; EdgeInputState's class comment)."

	^CurrentInputState pendingClick
]

{ #category : '*Graphics-Fixes' }
InputSensor >> pendingClick: aSymbol [
	"Answer the click no controller has taken that the button aSymbol
	 names made -- #redButton, #yellowButton, #blueButton or #anyButton,
	 as PopUpMenu>>buttonPressed: takes them -- or nil (Bugs10 SIDE-64;
	 the comment above).  The click of every button is kept (Bugs10
	 SIDE-67; EdgeInputState's class comment)."

	^CurrentInputState pendingClick: (self buttonMask: aSymbol)
]

{ #category : '*Graphics-Fixes' }
InputSensor >> lastClick: aSymbol [
	"Answer the click last made, by the button aSymbol names as
	 pendingClick: takes them, whether a controller has taken it or not,
	 or nil: what a modal wait notes as it begins, to hand to
	 newClick:since: (Bugs10 SIDE-69; the comment above)."

	^CurrentInputState lastClick: (self buttonMask: aSymbol)
]

{ #category : '*Graphics-Fixes' }
InputSensor >> buttonMask: aSymbol [
	"Answer the bits of the buttons aSymbol names -- #redButton 4,
	 #yellowButton 2, #blueButton 1, #anyButton all three -- as bitState
	 has them (Bugs10 SIDE-64 and SIDE-69)."

	^aSymbol == #redButton
		ifTrue: [4]
		ifFalse: [aSymbol == #yellowButton
			ifTrue: [2]
			ifFalse: [aSymbol == #blueButton ifTrue: [1] ifFalse: [7]]]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> blueButtonPressedOrClicked [
	"Answer whether the blue button is held or has made a click no
	 controller has taken: what a pane gives up control for, so that its
	 window's menu is opened (Bugs10 SIDE-67; the comment above)."

	^self blueButtonPressed or: [(self pendingClick: #blueButton) notNil]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> clickToActOn: aSymbol by: aController [
	"Answer the click of the button aSymbol names that no controller has
	 taken, for aController to act on as on a press of that button and its
	 release, unless aController is acting on it already; nil otherwise
	 (Bugs10 SIDE-67; the comment above)."

	| current acting |
	current := self pendingClick: aSymbol.
	current isNil ifTrue: [^nil].
	acting := CurrentInputState acting.
	^(acting notNil and: [acting key == current
		and: [acting value includes: aController]])
			ifTrue: [nil]
			ifFalse: [current]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> actOnClick: aClick by: aController during: aBlock [
	"Evaluate aBlock, aController's activity for the click aClick, keeping
	 aClick as the click being acted on, and aController among those
	 acting on it, while it runs; then mark aClick taken.  Answer what
	 aBlock answers (Bugs10 SIDE-67; the comment above)."

	| outer |
	outer := CurrentInputState acting.
	CurrentInputState acting: aClick ->
		((outer notNil and: [outer key == aClick])
			ifTrue: [outer value copyWith: aController]
			ifFalse: [Array with: aController]).
	^aBlock ensure: [
		CurrentInputState acting: outer.
		self pressTaken: aClick]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> clickActedOn: aSymbol [
	"Answer the click a controller is acting on, if no controller has
	 taken it and the button aSymbol names made it, or nil: the click
	 that opened the menu asking, which is to take it (Bugs10 SIDE-67;
	 the comment above)."

	| acting |
	acting := CurrentInputState acting.
	^(acting notNil and: [(self pendingClick: aSymbol) == acting key])
		ifTrue: [acting key]
		ifFalse: [nil]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> newClick: aSymbol since: aClick [
	"Answer the click the button aSymbol names last made, if it is not
	 aClick, which a modal wait noted with lastClick: as it began; nil
	 otherwise (Bugs10 SIDE-64; the comment above).  Every press makes a
	 new object, so a click that is not aClick was made since.  It is the
	 wait's whether or not a controller has taken it, as a press held is
	 seen by the wait and the controllers alike (Bugs10 SIDE-69; the
	 comment above)."

	| current |
	current := self lastClick: aSymbol.
	^current == aClick ifTrue: [nil] ifFalse: [current]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> pressTaken: aPress [
	"Note that a controller has taken aPress, which pendingPress answered,
	 so that controlPoint answers the cursor as it is again.  A press that
	 is no longer the pending one is marked all the same, which changes
	 nothing (Bugs10 SIDE-55; the comment above)."

	aPress isNil ifFalse: [aPress value: true]
]

{ #category : '*Graphics-Fixes' }
InputSensor class >> install [
	"Create the InputState that reads the hardware, keep it in the class
	 variable CurrentInputState, and start its process.

	 1983's, but an EdgeInputState rather than a plain InputState, so that
	 the place each mouse button changed is known and a menu can choose
	 where it was let go (Bugs10 SIDE-42).  The bootstrap sends this when
	 it builds an image, and so does 1983's SystemDictionary>>install."

	CurrentInputState := EdgeInputState new.
	CurrentInputState install
]

{ #category : '*Graphics-Fixes' }
InputSensor >> waitButton [
	"Wait for the user to press any mouse button and then answer the place
	 where the cursor was when it went down (Bugs10 SIDE-50), or where it
	 is if no button went down while this waited -- one was held already
	 -- or that place is not known (Bugs10 SIDE-54).  See the comment
	 above for why that place and not the cursor as it is, and for what
	 happens when there is no user.  A click made while this waits -- a
	 press and its release in one instant -- ends it as a press does, at
	 the place where it went down (Bugs10 SIDE-64), whether or not a
	 controller has taken it (Bugs10 SIDE-69).  A wait for the person, so
	 the finalization process's work is handed on first if this is it
	 (Bugs10 SIDE-104; Finalizer class>>handOverBeforeWaiting).  Under
	 -run it waits before the desktop has started too (Bugs10 SIDE-113;
	 Object>>canAskUser).  And it waits for the next input word, or a
	 frame, between looks, where it went round as fast as the processor
	 would let it (Bugs10 SIDE-123; yieldUntilInputSince:).

	 And the input is held while it waits (Bugs11 SIDE-11; ModalInput's
	 comment): sent from a process beside the desktop it read the mouse
	 beside the desktop's loops, and the press it answered was a press in
	 the window under the pointer too.  A press still down when it answers
	 leaves the desktop standing aside until it comes up."

	| last place start click mark |
	self canAskUser ifFalse: [
		^Error new signal:
			'no display: waitButton would wait forever for a mouse button nothing can press'].
	^ModalInput holdWhile: [
		Finalizer handOverBeforeWaiting.
		last := CurrentInputState buttonEdgePoint.
		start := self lastClick: #anyButton.
		[self anyButtonPressed
			or: [(click := self newClick: #anyButton since: start) notNil]]
				whileFalse: [mark := self yieldUntilInputSince: mark].
		"A click made while this waited is a press at its own place, and is
		 taken here so that no controller acts on it after (Bugs10 SIDE-64;
		 the comment above)."
		click isNil ifFalse: [
			self pressTaken: click.
			^click key copy].
		place := CurrentInputState buttonEdgePoint == last
			ifTrue: [nil]
			ifFalse: [self buttonEdgePoint].
		place isNil ifTrue: [self cursorPoint] ifFalse: [place]]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> waitNoButton [
	"Wait for the user to release any mouse button and then answer the
	 place where the cursor was when the last one came up (Bugs10 SIDE-50),
	 or where it is if none came up while this waited -- none was held --
	 or that place is not known (Bugs10 SIDE-54).  See the comment above.

	 waitClickButton is waitButton followed by this one, so it needs no
	 repair of its own.  The finalization process's work is handed on
	 first, as waitButton does (Bugs10 SIDE-104), and it waits under -run
	 before the desktop has started, as waitButton does (Bugs10 SIDE-113),
	 and waits between looks as waitButton does (Bugs10 SIDE-123)."

	| last place mark |
	self canAskUser ifFalse: [
		^Error new signal:
			'no display: waitNoButton would wait forever for a mouse button nothing can release'].
	Finalizer handOverBeforeWaiting.
	last := CurrentInputState buttonEdgePoint.
	[self anyButtonPressed] whileTrue: [mark := self yieldUntilInputSince: mark].
	place := CurrentInputState buttonEdgePoint == last
		ifTrue: [nil]
		ifFalse: [self buttonEdgePoint].
	^place isNil ifTrue: [self cursorPoint] ifFalse: [place]
]

{ #category : '*Graphics-Fixes' }
InputSensor >> inputMark [
	"Answer the mark a pass of the desktop's loops notes as it begins and
	 hands to waitForInputSince: as it ends: the count of input words
	 taken so far, or nil where the InputState does not count them
	 (Bugs10 SIDE-121; the comment above)."

	^CurrentInputState wordsTaken
]

{ #category : '*Graphics-Fixes' }
InputSensor >> waitForInputSince: aMark [
	"Wait until the next input word is taken, or a frame has passed --
	 sixteen milliseconds -- unless one has been taken since inputMark
	 answered aMark; sent as a pass of the desktop's loops ends (Bugs10
	 SIDE-121; the comment above).  Answer at once where the VM says this
	 run does not wait (mayWaitForInput) or the InputState does not count
	 its words, and the loop goes round as 1983's did.

	 A frame is the longest a pass waits for what no word announces: the
	 wheel, which the VM counts apart from the queue, a window another
	 process opens, moves or closes, a pointer another process warps, a
	 controller that does something of its own each pass.  An idle desktop
	 goes round sixty times a second and no more, where it went round as
	 fast as the processor would let it."

	aMark isNil ifTrue: [^self].
	self mayWaitForInput ifFalse: [^self].
	CurrentInputState waitForInputSince: aMark within: 16
]

{ #category : '*Graphics-Fixes' }
InputSensor >> yieldUntilInputSince: aMark [
	"End a pass of a loop that waits for the person -- waitButton, a menu,
	 a frame being dragged out -- and answer the mark for its next pass
	 (Bugs10 SIDE-123; the comment above).  Wait for the next input word,
	 or a frame, unless one has been taken since inputMark answered aMark,
	 as the desktop's loops wait (waitForInputSince:); then give the
	 processes at this priority a turn, the yield these loops had (Bugs10
	 SIDE-112); then note the mark, before the next pass asks anything.

	 A loop begins with nil, so its first pass does not wait; nor does a
	 pass where the VM says this run may not wait, or the InputState does
	 not count its words, and the pass is then the yield it was.  A loop
	 that does not wait for the person -- one that waits for anything
	 else, or none -- has no business here: a pass would be held up to a
	 frame for nothing."

	self waitForInputSince: aMark.
	Processor yield.
	^self inputMark
]

{ #category : '*Graphics-Fixes' }
InputSensor >> mayWaitForInput [
	"Whether the desktop's loops may wait for input between passes: the
	 VM's primitive 210, command 4, says yes under -run with its window
	 open, unless the run is timed in bytecodes -- given a bytecode limit,
	 -wiggle, or an -inject script still to post, whose waits count
	 slices of bytecodes a waiting desktop would take seconds to run
	 (Bugs10 SIDE-121; the comment above).  A failed primitive is nil,
	 which reads as no."

	^(self primWindowCommand: 4 with: nil) == true
]
