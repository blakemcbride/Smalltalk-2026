"
A press belongs to the pane where it was made (Bugs10 SIDE-55;
Controller's comment in this package has the fault and the fix).
"
Extension { #name : 'MouseMenuController' }

{ #category : '*Graphics-Fixes' }
MouseMenuController >> isControlActive [
	"Answer whether the receiver keeps control: while the place a press is
	 decided by is inside its view.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; Controller's comment)."

	^view containsPoint: sensor controlPoint
]
