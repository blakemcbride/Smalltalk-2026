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

processMouseButtons acts on a click in the text as on a press and a
release of red there (Bugs10 SIDE-62; InputSensor's comment in this
package).  1983's acts only on a button it sees held, and a click -- a
press of red and its release in one instant, which nothing sees held --
placed no caret and selected no word: a probe that clicked so twice on a
word of a text, with time between, had nothing selected, where two slow
clicks select the word.  processRedButton is sent for the click, as for a
press, and Paragraph>>mouseSelect:to: pivots where the click went down
and ends where it came up; the click is marked taken once that has run,
so that the next pass does not take it again.  And a red press is marked
taken once processRedButton has run for it, which lets it go: a press
that comes up untaken is a click, and the click check that follows would
otherwise take the press just selected with for a second click on the
same place, which selects the word -- every slow click a double click.
A press that anything saw held is not a click when it comes up
(EdgeInputState>>mouseButtons, which takes back a press it answers held
whose release was taken as it asked, Bugs10 SIDE-66), which closes that
too; the mark stays, since the press is the editor's to let go of.

And a click of yellow in the text is the yellow button's activity, the
text's menu, as a press of it held there is (Bugs10 SIDE-67; InputSensor's
comment in this package has the fault), sent inside InputSensor>>
actOnClick:by:during: as MouseMenuController>>controlActivity sends it:
the menu takes the click, and a text with no menu, which flashes and
sends controlActivity again, does not act on it twice.  A text gives up
control for a click of blue as for a press of it held, so that its
window's menu is opened (isControlActive).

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
	 (Bugs10 SIDE-55), and a click in the view taken as red (Bugs10
	 SIDE-62), or as yellow (Bugs10 SIDE-67); the comment above has
	 them."

	| press click |
	(sensor redButtonPressed and: [self viewHasCursor]) ifTrue: [
		press := sensor controlPress.
		self processRedButton.
		sensor pressTaken: press].
	(sensor yellowButtonPressed and: [self viewHasCursor])
		ifTrue: [self processYellowButton].
	(sensor blueButtonPressed and: [self viewHasCursor])
		ifTrue: [self processBlueButton].
	click := sensor pendingClick.
	(click notNil and: [view containsPoint: click key]) ifTrue: [
		self processRedButton.
		sensor pressTaken: click].
	click := sensor clickToActOn: #yellowButton by: self.
	(click notNil and: [view containsPoint: click key]) ifTrue: [
		sensor actOnClick: click by: self during: [self processYellowButton]]
]

{ #category : '*Graphics-Fixes' }
ParagraphEditor >> isControlActive [
	"Answer whether the text keeps control: while the place a press is
	 decided by is in it or its scroll bar and the blue button is neither
	 held nor has made a click no controller has taken.

	 1983's, with the click (Bugs10 SIDE-67; the comment above)."

	^super isControlActive & sensor blueButtonPressedOrClicked not
]
