"
A list selects the item under the place where the red button was let go,
not the item under the pointer as it was when the image came to look
(Bugs10 SIDE-52).

1983's redButtonActivity tracks the pointer live, through primitive 90,
for as long as it sees the red button down, and the button it sees is the
one the input process has taken from the queue.  Its loop,

	[sensor redButtonPressed] whileTrue:
		[trialSelection := view findSelection: sensor cursorPoint. ...]

asks about the button first and the pointer after, with nothing between
them that yields.  A release and a move that arrive together -- a hand
that lets go and moves on before the image has looked, or a script that
posts both in one instant -- are taken in by the input process, which
outranks the desktop's, at the start of the next slice; and when the slice
before had ended with the loop between the two questions, the button
having answered `down' and the pointer not yet read, the loop read the
pointer's new place, moved the selection to the item there, and then saw
the button up and chose that item.  It is PopUpMenu's fault, SIDE-42's,
in a list: which item was chosen was decided by where a slice ended, and
so by the bytecodes run before it.

So once the loop has seen the button come up, the item under the place
the input stream gives for the release (InputSensor>>buttonEdgePoint;
EdgeInputState's class comment says how it is known) is taken as the
loop's last trial, as though the loop had read the pointer at that
instant: the selection moves there if it is an item, and stays where the
loop left it if it is not.  An ordinary click or drag is let go where the
pointer last was, and its trial changes nothing.  SelectionInListController's
own redButtonActivity, the pluggable lists' (the browser's panes), does
the same.

The press needs no such repair here.  A list's controller sees a press only
when the pointer, read live, is over the list -- its isControlActive and
MouseMenuController>>controlActivity ask -- and from then on the loop
follows the hand, which is what a drag is; where the press itself went down
matters to which pane takes it, which this does not decide.  (Which pane
takes a press is decided by where it went down: Bugs10 SIDE-55,
Controller's comment in this package.)

How far a press in the top or the bottom zone of the scroll bar scrolls is
read from the place of the press, not the pointer as it is (Bugs10
SIDE-56; ScrollController's comment in this package), and this class has
its own scrollAmount, restated with it.
"
Extension { #name : 'ListController' }

{ #category : '*Graphics-Fixes' }
ListController >> scrollAmount [
	"Answer how far a press in the scroll bar scrolls the list: from the top
	 of the bar's inside to the place a press is decided by.

	 1983's, reading the place of a press not yet taken rather than the
	 pointer as it is (Bugs10 SIDE-56; the comment above)."

	^sensor controlPoint y - scrollBar inside top
]

{ #category : '*Graphics-Fixes' }
ListController >> redButtonActivity [
	"Track the red button over the list and select the item under the place
	 where it is let go.

	 1983's, with one statement after the loop: the item under the place of
	 the release is the last trial, not the item under the pointer when the
	 loop last read it (Bugs10 SIDE-52; the comment above).  And the loop
	 yields at the end of each pass, so that a process beside the
	 desktop's at its priority runs while the button is held (Bugs10
	 SIDE-112; Controller's comment in this package): Sensor
	 yieldUntilInputSince:, which waits for the next input word, or a
	 frame, first, where the loop went round as fast as the processor
	 would let it for as long as the button was held (Bugs10 SIDE-123;
	 InputSensor's comment in this package)."

	| noSelectionMovement oldSelection trialSelection nextSelection place mark |
	noSelectionMovement := true.
	oldSelection := view selection.
	[sensor redButtonPressed]
		whileTrue:
			[trialSelection := view findSelection: sensor cursorPoint.
			trialSelection ~~ nil
				ifTrue:
					[nextSelection := trialSelection.
					view moveSelectionBox: nextSelection.
					nextSelection ~= oldSelection ifTrue: [noSelectionMovement := false]].
			mark := sensor yieldUntilInputSince: mark].
	place := sensor buttonEdgePoint.
	(place notNil and: [(trialSelection := view findSelection: place) notNil])
		ifTrue:
			[nextSelection := trialSelection.
			view moveSelectionBox: nextSelection.
			nextSelection ~= oldSelection ifTrue: [noSelectionMovement := false]].
	nextSelection ~~ nil & (nextSelection = oldSelection
			ifTrue: [noSelectionMovement]
			ifFalse: [true]) ifTrue: [self changeModelSelection: nextSelection]
]

{ #category : '*Graphics-Fixes' }
ListController >> isControlActive [
	"Answer whether the list keeps control: while the place a press is
	 decided by is in it or its scroll bar and the blue button is neither
	 held nor has made a click no controller has taken.

	 1983's, with the click of blue counting as a press of it, so that the
	 window's menu is opened (Bugs10 SIDE-67; InputSensor's comment)."

	^super isControlActive & sensor blueButtonPressedOrClicked not
]
