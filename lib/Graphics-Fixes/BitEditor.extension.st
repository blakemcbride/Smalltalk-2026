"
BitEditor class>>locateMagnifiedView:scale:, which lets go of the click
that places the editor before the editor starts, and places it where that
click went down (Bugs10 SIDE-50), and which refuses with a sentence where
there is no desktop to click with (Bugs10 SIDE-53).

controlActivity, which paints only for a press made in the editor's view
(Bugs10 SIDE-59).  1983's paints for as long as it sees the red button
held, relying on the question at the top of the control loop's pass,
isControlActive, having found the pointer in the view.  A press that
comes after that question -- the input process takes it whenever it
outranks the desktop's, which is at any point of a pass, and a press
noted as the pass began is the only one Controller>>controlLoop asks
about (Bugs10 SIDE-55) -- was painted by the editor in control wherever
it had been made, at the place the pointer had moved to: a press in
another window with a move into the editor in the same instant blackened
the cell under the pointer, in the Form the editor accepts.  A probe that
gave an editor at 100@100 such a press, made at 40@300 with the pointer
gone on to 140@140, had cell 5@5 painted.  SIDE-55 closed the same gap in
ParagraphEditor>>processMouseButtons and left this one.  The press is
taken only when viewHasCursor finds its place in the view, asked after
the button as MouseMenuController>>controlActivity asks about the others,
so that a press that comes between the two is asked about by its own
place; the next pass's isControlActive sends one made elsewhere where it
belongs.  What a held button does once taken is 1983's: the cells painted
follow the pointer.

And the first cell a press paints is the one where it went down (Bugs10
SIDE-61).  1983's loop paints the cell under the pointer as it is each
time round, read live, while the button is the one the input process has
taken from the queue, so a press with a move after it in one instant --
a hand that clicks and moves on before the image has looked, or a script
that posts both at once -- painted the cell the pointer had moved to and
never the one pressed; and a press and its release in one instant, taken
in whole before the editor looked again, painted nothing at all, the loop
never seeing the button down.  A probe that pressed at the cell 6@1 of an
editor in control with a move to 1@6 in one instant, and then clicked at
6@6 in one instant, had only 1@6 painted.  The activity paints the place
of the press first -- the press's own place while no controller has
taken it, which the editor then marks taken, or the pointer for a press
dragged in from elsewhere that has been taken already -- and then
follows the pointer as 1983's does; and when no red button is held, it
paints the cell of a click the red button made in the view that no
controller saw held (InputSensor>>pendingClick, EdgeInputState's class
comment) and marks that taken.
"
Extension { #name : 'BitEditor' }

{ #category : '*Graphics-Fixes' }
BitEditor >> controlActivity [
	"Paint the cell of a click in the view that nothing saw held; or, for
	 a red press in the view, paint the cell where it went down and then,
	 for as long as it is held, the cell under the pointer, in the chosen
	 color; or offer the menu of the yellow or the blue button pressed in
	 the view; or pass control on.

	 1983's sends MouseMenuController's activity and then paints for as
	 long as it sees the red button held.  The red button is taken only
	 when the press is in the view (Bugs10 SIDE-59), and the press's own
	 place and a click that came and went in one instant are painted
	 (Bugs10 SIDE-61); the comment above has both.  MouseMenuController's
	 activity is written out here rather than sent (Bugs10 SIDE-62): it
	 acts on a click in the view with redButtonActivity and marks it
	 taken, and a bit editor's red button is this method, not
	 redButtonActivity, which for an editor only passes control on to
	 subviews it has none of -- so a click that came while this ran was
	 taken there and never painted (test_image's SIDE-61 check, run in
	 full, lost its click so).  And the painting loop yields at the end of
	 each pass, so that a process beside the desktop's at its priority
	 runs while the button is held (Bugs10 SIDE-112; Controller's comment
	 in this package).  The yield is Sensor yieldUntilInputSince:, which
	 waits for the next input word, or a frame, while the button rests and
	 nothing moves, where the loop went round as fast as the processor
	 would let it (Bugs10 SIDE-123; InputSensor's comment in this
	 package).

	 And a click of yellow in the view opens the editor's menu, as a press
	 of yellow does (Bugs11 GUI-2): the copy of MouseMenuController's
	 activity here was made before Bugs10 SIDE-67 gave that one its
	 branches for the clicks of yellow and blue, so a quick yellow click
	 fell through to controlToNextLevel, was marked taken by
	 Controller>>controlLoop after the pass, and nothing was accepted.
	 Yellow's branch only: a click of blue gives control up at
	 isControlActive, as a press of blue does, and the window's menu
	 opens for it."

	| press click mark |
	click := sensor pendingClick.
	(click notNil and: [view containsPoint: click key]) ifTrue: [
		sensor pressTaken: click.
		^self paintAt: click key].
	(sensor redButtonPressed and: [self viewHasCursor]) ifTrue: [
		press := sensor pendingPress.
		self paintAt: (press isNil ifTrue: [sensor cursorPoint] ifFalse: [press key]).
		sensor pressTaken: press.
		[sensor redButtonPressed] whileTrue: [
			self paintAt: sensor cursorPoint.
			mark := sensor yieldUntilInputSince: mark].
		^self].
	(sensor yellowButtonPressed and: [self viewHasCursor])
		ifTrue: [^self yellowButtonActivity].
	(sensor blueButtonPressed and: [self viewHasCursor])
		ifTrue: [^self blueButtonActivity].
	click := sensor clickToActOn: #yellowButton by: self.
	(click notNil and: [view containsPoint: click key]) ifTrue: [
		^sensor actOnClick: click by: self during: [self yellowButtonActivity]].
	self controlToNextLevel
]

{ #category : '*Graphics-Fixes' }
BitEditor >> paintAt: aPoint [
	"Paint the cell of the magnified view under the cursor point aPoint in
	 the chosen color, on the screen and in the Form being edited.

	 The body of 1983's painting loop in controlActivity, taken out so that
	 the place of a press and of a click can be painted as well as the
	 pointer's (Bugs10 SIDE-61; the comment above)."

	| formPoint displayPoint |
	formPoint := (view inverseDisplayTransform: aPoint - (scale // 2)) rounded.
	displayPoint := view displayTransform: formPoint.
	squareForm
		displayOn: Display
		at: displayPoint
		clippingBox: view insetDisplayBox
		rule: Form over
		mask: (Form perform: color).
	view changeValueAt: formPoint put: (#(white black gray) indexOf: color) - 1
]

{ #category : '*Graphics-Fixes' }
BitEditor class >> locateMagnifiedView: aForm scale: scaleFactor [
	"Answer a rectangle at the place where the scaled view of aForm is to be
	 displayed: the pointer's place when the red button goes down, the
	 magnified extent outlined under the pointer until then.

	 1983's answered on the PRESS and never waited for the release.
	 openOnForm: then builds the window and schedules it, the scheduler
	 centres the pointer in it (ControlManager>>scheduled:from:, which
	 really moves the pointer here), and the editor's controlActivity paints
	 the cell under the pointer for as long as red is down.  An ordinary
	 click lasts far longer than the window takes to build, so the click
	 that placed the editor was still held when it took control, and a black
	 cell appeared at the window's centre where the user never clicked --
	 and went into the Form at accept (Bugs08 GUI-15).  The release is
	 waited for here, so the placing click is over before the editor runs.

	 The wait is the loop beside it written the other way round rather than
	 Sensor waitNoButton, which asks first whether a desktop is driving the
	 screen: a press has just been read, so there is a mouse to let go of.

	 The rectangle is put at the place where the press happened, which the
	 input stream gives (InputSensor>>buttonEdgePoint), and not where the
	 loop last read the pointer: the loop reads it live and sees the button
	 as the input process has taken it, so a press with a move after it in
	 one instant, taken in whole before the loop looked again, was placed
	 before the press or after the move, as Rectangle class>>
	 originFromUser:grid:, this loop's 1983 original, was (Bugs10 SIDE-50;
	 Rectangle's class comment in this package has it at length).  It is
	 gridded as the loop's reads are, by `scaleFactor asPoint': the loop
	 never runs when red is down already, so a SmallInteger scale, which
	 the loop's own `grid: scaleFactor' would not take, has been answered
	 here all along, and test_image's Bugs08 GUI-15 check asks with 4.

	 The first line and the yield in the first loop are Rectangle class>>
	 originFromUser:grid:'s (Bugs10 SIDE-53).  That loop waits on `Sensor
	 redButtonPressed' with no other way out, so headless -- an -eval or a
	 -serve request of `aForm bitEdit', which comes here through
	 openOnForm: -- it spun until it ran out of bytecodes or the process
	 was killed, holding a core; and 1983's never yields, which holds one
	 where there is a screen too.  It raises an Error with a sentence where
	 no desktop could press the button, as Rectangle class>>fromUser: and
	 Sensor waitButton do, and yields while it waits.

	 And the first loop ends for a click made while it waits -- a press
	 and its release in one instant, which it never sees held -- as
	 originFromUser:grid:'s does, the editor going where the click went
	 down and the click taken here (Bugs10 SIDE-64; InputSensor's comment
	 in this package).  A click lost here left the outline following the
	 pointer until a press was made slowly.  The click is one made since
	 the loop began, whether or not a controller has taken it, so that a
	 wait in a process forked beside the desktop's is answered as well
	 (Bugs10 SIDE-69; InputSensor's comment).  And the finalization
	 process's work is handed on before the wait, as Rectangle class>>
	 fromUser:'s is (Bugs10 SIDE-104).

	 And both loops end each pass in Sensor yieldUntilInputSince: rather
	 than a bare yield, so that while the person decides where the editor
	 goes, and then lets go, they wait for the next input word, or a
	 frame, where they went round as fast as the processor would let them
	 (Bugs10 SIDE-123; InputSensor's comment in this package)."

	| tempExtent tempRect place start click mark |
	self canAskUser ifFalse: [
		^Error new signal:
			'no display: a BitEditor would wait forever for a place nobody can click'].
	Finalizer handOverBeforeWaiting.
	tempExtent :=aForm extent * scaleFactor + (0 @ 50).
	tempRect := Sensor cursorPoint extent: tempExtent.
	start := Sensor lastClick: #redButton.
	[Sensor redButtonPressed
		or: [(click := Sensor newClick: #redButton since: start) notNil]] whileFalse: [
			mark := Sensor yieldUntilInputSince: mark.
			Display reverse: tempRect.
			Display reverse: tempRect.
			tempRect := (Sensor cursorPoint grid: scaleFactor) extent: tempExtent].
	click isNil
		ifTrue: [place := Sensor buttonEdgePoint]
		ifFalse: [
			Sensor pressTaken: click.
			place := click key copy].
	place isNil ifFalse: [tempRect := (place grid: scaleFactor asPoint) extent: tempExtent].
	[Sensor anyButtonPressed] whileTrue: [mark := Sensor yieldUntilInputSince: mark].
	^tempRect
]

{ #category : '*Graphics-Fixes' }
BitEditor >> isControlActive [
	"Answer whether the editor keeps control: as a Controller does, and
	 while the blue button is neither held nor has made a click no
	 controller has taken.

	 1983's, with the click of blue counting as a press of it, so that the
	 window's menu is opened (Bugs10 SIDE-67; InputSensor's comment)."

	^super isControlActive & sensor blueButtonPressedOrClicked not
]
