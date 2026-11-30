"
A press belongs to the menu of a form editor's tools where it was made
(Bugs10 SIDE-55; Controller's comment in this package has the fault and
the fix).
"
Extension { #name : 'FormMenuController' }

{ #category : '*Graphics-Fixes' }
FormMenuController >> isControlActive [
	"Answer whether the receiver keeps control: while a key is waiting or
	 the place a press is decided by is inside its view, and the blue
	 button is not pressed.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; Controller's comment), and a
	 click of blue counting as a press of it (Bugs10 SIDE-67;
	 InputSensor's comment)."

	^sensor keyboardPressed |
		(view containsPoint: sensor controlPoint) & sensor blueButtonPressedOrClicked not
]
