"
FormEditor>>controlActivity, which takes a button only for a press made in
the editor's view (Bugs10 SIDE-60).

1983's asks viewHasCursor once and then reads the buttons under it.  A
press that comes between the question and the button it is read by -- the
input process takes it whenever it outranks the desktop's, which is at any
point of a pass, and a press noted as the pass began is the only one
Controller>>controlLoop asks about (Bugs10 SIDE-55) -- was decided by a
question asked before it existed, about where the pointer was then, and
was taken by the editor wherever it had been made: a press in another
window with a move into the editor in the same instant painted the
editor's brush at the pointer, into the picture the editor accepts.  A
probe that made such a press, at 40@300 with the pointer gone on to
160@160 inside an editor at 100@100, come just after that question had
sixteen pixels of the brush painted.  Each button is read first and then
viewHasCursor, as MouseMenuController>>controlActivity always has and as
ParagraphEditor>>processMouseButtons (Bugs10 SIDE-55) and BitEditor>>
controlActivity (Bugs10 SIDE-59) do, so that a press that comes between
the two is asked about by its own place; the next pass's isControlActive
sends one made elsewhere where it belongs.  dragForm, which moves the
brush with the pointer while no button is down, is sent as before when
the place is in the view, and it ends at once for a press that comes
after that question, leaving the press to the next pass.

isControlActive and dragForm take a click not yet taken -- a press of red
and its release in one instant, which nothing sees held -- as a button
down (Bugs10 SIDE-62; InputSensor's comment in this package).  The place
the questions ask about is the click's until a controller has taken it,
and dragForm moves the brush until a button goes down or that place
leaves the view, so a click in the view while it ran pinned the place in
the view and the drag never ended, however far the pointer went, until
the next press or key; it ends for a click as for a press now, and the
pass that follows takes the click.  For a click of any button (Bugs11
GUI-1): red's alone ended it, while the place a press is decided by is a
click of yellow's or blue's too until a controller takes it (Bugs10
SIDE-67), so a quick yellow click pinned the drag in the same way, and the
brush was drawn at the pointer over the desktop wherever it went; and a
click of yellow opens the editor's menu, as a press of it does and as
MouseMenuController's does for one, where it was dropped.  And 1983's isControlActive keeps
control for as long as no button is down, wherever the pointer is, so a
click on another window was taken by the editor's pass and the window
clicked never had control; a click counts as a button down there, so
the editor gives control up for one outside its view and its tool menu.

And the editor's loops wait for input between passes (Bugs10 SIDE-123).
dragForm, trackFormUntil:, repeatCopy, rubberBandFrom:until: and
rubberBandCurve:to:until: each go round until the person presses, lets
go, types or leaves the view, and SIDE-112 gave them a yield, which gives
way only to a process at the same priority: with the pointer resting in
an editor the brush's loop went round as fast as the processor would let
it for as long as it rested there.  Each pass ends in Sensor
yieldUntilInputSince: instead, which waits for the next input word, or a
frame, and then yields (InputSensor's comment in this package); the
blocks the three that take one are given all ask about the person.
"
Extension { #name : 'FormEditor' }

{ #category : '*Graphics-Fixes' }
FormEditor >> controlActivity [
	"Give control to the tool menu if it wants it; otherwise act on the
	 button pressed in the view, or move the brush with the pointer while
	 none is.

	 1983's, with each button read before viewHasCursor is asked about it
	 rather than after (Bugs10 SIDE-60; the comment above).  And with a
	 click of yellow in the view -- a press and its release in one
	 instant, which no pass sees held -- opening the editor's menu as a
	 press of yellow does, as MouseMenuController>>controlActivity's does
	 (Bugs11 GUI-1, which Bugs10 SIDE-67 gave that one and not this; the
	 comment above).  A click of blue gives control up at isControlActive,
	 for the window's menu, and needs nothing here."

	| click |
	(toolMenu notNil "Galley compatibility" and: [toolMenu isControlWanted])
		ifTrue: [^toolMenu startUp].
	(sensor redButtonPressed and: [self viewHasCursor])
		ifTrue: [^self redButtonActivity].
	(sensor yellowButtonPressed and: [self viewHasCursor])
		ifTrue: [^self yellowButtonActivity].
	(sensor blueButtonPressed and: [self viewHasCursor])
		ifTrue: [^self blueButtonActivity].
	click := sensor clickToActOn: #yellowButton by: self.
	(click notNil and: [view containsPoint: click key]) ifTrue: [
		^sensor actOnClick: click by: self during: [self yellowButtonActivity]].
	self viewHasCursor ifTrue: [self dragForm]
]

{ #category : '*Graphics-Fixes' }
FormEditor >> dragForm [
	"Move the brush with the pointer, or for the block tool only follow
	 it, until a button goes down, a key is typed or the place a press is
	 decided by leaves the view; answer the cursor point it was left at.

	 1983's, with a click taken as a button down (Bugs10 SIDE-62; the
	 comment above) -- a click of any button (Bugs11 GUI-1): it ended for
	 red's alone, and a click of yellow or blue, whose place answers for
	 the place a press is decided by until a controller takes it (Bugs10
	 SIDE-67), kept viewHasCursor true wherever the pointer went, and the
	 brush was drawn at the pointer over the desktop and the other windows
	 until the next press or key.  The block tool's loop, 1983's `whileFalse: []',
	 yields on each pass, and so does trackFormUntil:'s, so that a process
	 beside the desktop's at its priority runs while the pointer rests in
	 the editor (Bugs10 SIDE-112; Controller's comment in this package),
	 waiting for the next input word, or a frame, as it does (Bugs10
	 SIDE-123; the comment above)."

	| mark |
	tool = #block
		ifTrue:
			[Cursor origin showWhile:
			[[sensor anyButtonPressed
				or: [(sensor pendingClick: #anyButton) notNil
				or: [sensor keyboardPressed
				or: [self viewHasCursor not]]]]
				whileFalse: [mark := sensor yieldUntilInputSince: mark]].
			^ self cursorPoint]
		ifFalse:
			[^Cursor blank showWhile:
			[self trackFormUntil:
				[sensor anyButtonPressed
					or: [(sensor pendingClick: #anyButton) notNil
					or: [sensor keyboardPressed
					or: [self viewHasCursor not]]]]]]
]

{ #category : '*Graphics-Fixes' }
FormEditor >> isControlActive [
	"Answer whether the receiver keeps control: while its tool menu wants
	 control, while no button is down and no click is waiting, or while
	 the place a press is decided by is in the view and the blue button
	 is not down.

	 1983's, with a click taken as a button down (Bugs10 SIDE-62; the
	 comment above) -- a click of any button, blue's giving control up as
	 a press of blue does, so that the window's menu is opened (Bugs10
	 SIDE-67; InputSensor's comment)."

	^(toolMenu notNil "Galley compatibility" and: [toolMenu isControlWanted])
		or: [(sensor noButtonPressed and: [(sensor pendingClick: #anyButton) isNil])
			or: [sensor blueButtonPressedOrClicked not and: [self viewHasCursor]]]
]

{ #category : '*Graphics-Fixes' }
FormEditor >> trackFormUntil: aBlock [
	"Move the brush, reversed onto the screen, with the gridded pointer
	 until aBlock answers true; take it off the screen and answer the
	 point it was left at.

	 1983's, with a yield at the end of each pass (Bugs10 SIDE-112;
	 Controller's comment in this package): it is what dragForm runs for
	 as long as the pointer rests in the editor with no button down, and
	 what the curve tool runs while its first button is held, and it was
	 a bare backward jump that held the desktop's priority from every
	 other process at it.  The yield is Sensor yieldUntilInputSince:,
	 which waits for the next input word, or a frame, first (Bugs10
	 SIDE-123; the comment above)."

	| previousPoint cursorPoint mark |
	previousPoint := self cursorPoint.
	form displayOn: Display at: previousPoint rule: Form reverse.
	[aBlock value] whileFalse:
		[cursorPoint := self cursorPoint.
		(FlashCursor or: [cursorPoint ~= previousPoint])
			ifTrue:
			[form displayOn: Display at: previousPoint rule: Form reverse.
			form displayOn: Display at: cursorPoint rule: Form reverse.
			previousPoint := cursorPoint].
		mark := Sensor yieldUntilInputSince: mark].
	form displayOn: Display at: previousPoint rule: Form reverse.
	^ previousPoint
]

{ #category : '*Graphics-Fixes' }
FormEditor >> repeatCopy [
	"As long as the red button is pressed, copy the source form onto the
	 display screen.

	 1983's, with a yield at the end of each pass (Bugs10 SIDE-112;
	 Controller's comment in this package), which waits for the next
	 input word, or a frame, first (Bugs10 SIDE-123; the comment above)."

	| mark |
	[sensor redButtonPressed]
		whileTrue:
			[form
				displayOn: Display
				at: self cursorPoint
				clippingBox: view insetDisplayBox
				rule: mode
				mask: color.
			mark := sensor yieldUntilInputSince: mark]
]

{ #category : '*Graphics-Fixes' }
FormEditor >> rubberBandFrom: startPoint until: aBlock [
	"Show an xor line from startPoint to the cursor point until aBlock
	 evaluates to true, then remove the line and answer the endPoint.

	 1983's, with a yield at the end of each pass (Bugs10 SIDE-112;
	 Controller's comment in this package): the line tool runs it for as
	 long as the button is held.  The yield waits for the next input
	 word, or a frame, first (Bugs10 SIDE-123; the comment above)."

	| line endPoint mark |
	line := Line from: startPoint to: startPoint withForm: form.
	line displayOn: Display at: 0@0 clippingBox: view insetDisplayBox
		rule: Form reverse mask: nil.		"display"
	[aBlock value] whileFalse:
		[(endPoint := self cursorPoint) = line endPoint ifFalse:
			[line displayOn: Display at: 0@0 clippingBox: view insetDisplayBox
				rule: Form reverse mask: nil.		"erase"
			line endPoint: endPoint.
			line displayOn: Display at: 0@0 clippingBox: view insetDisplayBox
				rule: Form reverse mask: nil.		"display"
			].
		mark := Sensor yieldUntilInputSince: mark].
	line displayOn: Display at: 0@0 clippingBox: view insetDisplayBox
		rule: Form reverse mask: nil.		"erase"
	^line endPoint
]

{ #category : '*Graphics-Fixes' }
FormEditor >> rubberBandCurve: startPoint to: endPoint until: aBlock [
	"Show a reversed curve from startPoint to endPoint through the
	 gridded pointer until aBlock answers true; take it off the screen and
	 answer it.

	 1983's, with a yield at the end of each pass (Bugs10 SIDE-112;
	 Controller's comment in this package): the curve tool runs it, with
	 no button down, until the red button is pressed for the apex.  The
	 yield waits for the next input word, or a frame, first (Bugs10
	 SIDE-123; the comment above)."

	| curve previousApex apex mark |
	curve := Curve new.
	curve firstPoint: startPoint.
	curve secondPoint: (previousApex := self cursorPoint).
	curve thirdPoint: endPoint.
	curve form: form.
	curve
		displayOn: Display
		at: 0 @ 0
		clippingBox: view insetDisplayBox
		rule: Form reverse
		mask: Form black.
	[aBlock value] whileFalse:
		[(apex := self cursorPoint) = previousApex
			ifFalse:
			[curve
				displayOn: Display
				at: 0 @ 0
				clippingBox: view insetDisplayBox
				rule: Form reverse
				mask: Form black.
			curve secondPoint: apex.
			curve
				displayOn: Display
				at: 0 @ 0
				clippingBox: view insetDisplayBox
				rule: Form reverse
				mask: Form black.
			previousApex := apex].
		mark := Sensor yieldUntilInputSince: mark].
	curve
		displayOn: Display
		at: 0 @ 0
		clippingBox: view insetDisplayBox
		rule: Form reverse
		mask: Form black.
	^ curve
]
