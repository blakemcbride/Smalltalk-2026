"
A text takes a press only where the press was made in it (Bugs10 SIDE-55;
Controller's comment in this package has the fault and the fix).

1983's processMouseButtons, which a text's activity sends on every pass
where the pointer is not in the scroll bar, takes any button it sees held
as a press in the text: it relies on isControlActive, asked at the top of
the pass, having found the pointer in the view.  A press that comes after
that question -- the input process takes it whenever it outranks the
desktop's, which is at any point of a pass -- was taken by the text that
held control wherever it had been made, and selected from the pointer: a
press in another window with a move back into this text in the same
instant made a selection here.  Each button is taken only when
viewHasCursor finds the press's place in the view, asked after the button
so that a press that comes between the two is asked about by its own
place; MouseMenuController>>controlActivity has always asked both.  The
next pass's isControlActive sends a press made elsewhere where it belongs.

How far a press in the top or the bottom zone of the scroll bar scrolls is
read from the place of the press, not the pointer as it is (Bugs10
SIDE-56; ScrollController's comment in this package), and this class has
its own scrollAmount, restated with it.
"
Extension { #name : 'ParagraphEditor' }

{ #category : '*Graphics-Fixes' }
ParagraphEditor >> scrollAmount [
	"Answer how far a press in the scroll bar scrolls the text: from the top
	 of the bar to the place a press is decided by.

	 1983's, reading the place of a press not yet taken rather than the
	 pointer as it is (Bugs10 SIDE-56; the comment above)."

	^sensor controlPoint y - scrollBar top
]

{ #category : '*Graphics-Fixes' }
ParagraphEditor >> processMouseButtons [
	"Determine whether the user pressed any mouse button in the text.  For
	 each possible button, determine what actions to take.

	 1983's, with each button taken only when the press is in the view
	 (Bugs10 SIDE-55; the comment above)."

	(sensor redButtonPressed and: [self viewHasCursor])
		ifTrue: [self processRedButton].
	(sensor yellowButtonPressed and: [self viewHasCursor])
		ifTrue: [self processYellowButton].
	(sensor blueButtonPressed and: [self viewHasCursor])
		ifTrue: [self processBlueButton]
]
