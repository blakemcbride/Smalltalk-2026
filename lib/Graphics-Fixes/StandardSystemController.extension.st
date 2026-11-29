"
A window that is moved is put down where the click that drops it went
down, not where the pointer was when the image came to look (Bugs10
SIDE-50).

1983's move has the window's label follow the pointer while no button is
pressed and then aligns the label with `sensor cursorPoint', which reads
the pointer live, through primitive 90, after the loop has seen the press
as the input process took it from the queue.  A press with a move after
it in one instant -- a hand that clicks and moves on before the image has
looked, or a script that posts both at once -- is taken in whole before
the loop looks again, so the window was put down where the hand had moved
to: a probe that clicked at 640@420 and jumped to 1000@700 in the same
instant put the label at 1000@700.  The window is aligned with the place
the input stream gives for the press instead (InputSensor>>
buttonEdgePoint; EdgeInputState's class comment says how it is known),
read where 1983 read the cursor, after `showWhile:' has put the cursor
back, so that the cursor's offset is the same one.

A window keeps control while a button is down only where the press now
pending was made, not where the pointer has gone (Bugs10 SIDE-55;
Controller's comment in this package has the fault and the fix).
isControlActive is the only question of this class that reads the
pointer; isControlWanted is Controller's, which asks viewHasCursor.
"
Extension { #name : 'StandardSystemController' }

{ #category : '*Graphics-Fixes' }
StandardSystemController >> isControlActive [
	"Answer whether the receiver keeps control: while it is active and no
	 button is down outside its view.

	 1983's, but a button that is down is placed by controlPoint, where it
	 went down while no controller has taken the press, rather than by the
	 pointer as it is (Bugs10 SIDE-55; Controller's comment)."

	^status == #active
		and: [sensor anyButtonPressed
				ifTrue: [view containsPoint: sensor controlPoint]
				ifFalse: [true]]
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> move [
	"Ask the user to designate a new origin position for the receiver's
	 view: the view follows the pointer, and is put down where a button is
	 pressed.

	 1983's, but aligned with the place of the press rather than the
	 pointer as it is once the press has been seen (see the comment
	 above)."

	| form place |
	Sensor cursorPoint: view labelDisplayBox origin.
	view deEmphasize.
	form := Form fromDisplay: (view labelDisplayBox).
	view erase.
	Cursor origin showWhile:
		[form follow: [Sensor cursorPoint] while: [Sensor noButtonPressed]].
	place := sensor buttonEdgePoint.
	view align: view labelDisplayBox origin
		with: (place isNil ifTrue: [sensor cursorPoint] ifFalse: [place]).
	view displayEmphasized
]
