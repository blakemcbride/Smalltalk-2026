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
	 it from the beginning."

	| press current |
	[press := sensor pendingPress.
	 self isControlActive] whileTrue: [
		Processor yield.
		current := sensor pendingPress.
		(current isNil or: [current == press]) ifTrue: [
			self controlActivity.
			sensor pressTaken: press]]
]

{ #category : '*Graphics-Fixes' }
Controller >> isControlActive [
	"Answer whether the receiver keeps control: while the place a press is
	 decided by is inside its view and the blue button is not pressed.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; the comment above)."

	^(view containsPoint: sensor controlPoint) & sensor blueButtonPressed not
]

{ #category : '*Graphics-Fixes' }
Controller >> viewHasCursor [
	"Answer whether the place a press is decided by lies inside the inset
	 display box of the receiver's view: where the button went down while
	 no controller has taken the press, the cursor as it is otherwise.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; the comment above)."

	^view containsPoint: sensor controlPoint
]
