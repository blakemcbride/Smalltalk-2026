"
A pluggable list -- the browser's panes, the file list's, the
inspector's -- selects the item under the place where the red button was
let go, not the item under the pointer as it was when the image came to
look (Bugs10 SIDE-52).  ListController's comment in this package has the
fault; this is the same loop written again for SelectionInListView, and
the same statement after it.
"
Extension { #name : 'SelectionInListController' }

{ #category : '*Graphics-Fixes' }
SelectionInListController >> redButtonActivity [
	"Track the red button over the list and select the item under the place
	 where it is let go, or deselect if that is the item already selected
	 and the button never left it.

	 1983's, with one statement after the loop: the item under the place of
	 the release is the last trial, not the item under the pointer when the
	 loop last read it (Bugs10 SIDE-52; ListController's comment in this
	 package).  And the loop yields at the end of each pass, so that a
	 process beside the desktop's at its priority runs while the button
	 is held (Bugs10 SIDE-112; Controller's comment in this package):
	 Sensor yieldUntilInputSince:, which waits for the next input word,
	 or a frame, first (Bugs10 SIDE-123; InputSensor's comment in this
	 package)."

	| selectionMovement oldSelection trialSelection nextSelection place mark |
	selectionMovement := false.
	oldSelection := view selection.
	[sensor redButtonPressed]
		whileTrue:
			[trialSelection := view findSelection: sensor cursorPoint.
			trialSelection ~~ nil
				ifTrue:
					[nextSelection := trialSelection.
					view moveSelectionBox: nextSelection.
					nextSelection ~= oldSelection ifTrue: [selectionMovement := true]].
			mark := sensor yieldUntilInputSince: mark].
	place := sensor buttonEdgePoint.
	(place notNil and: [(trialSelection := view findSelection: place) notNil])
		ifTrue:
			[nextSelection := trialSelection.
			view moveSelectionBox: nextSelection.
			nextSelection ~= oldSelection ifTrue: [selectionMovement := true]].
	nextSelection == nil ifTrue: [^self].
	nextSelection = oldSelection ifTrue:
		[selectionMovement ifTrue: [^self].
		nextSelection := 0.
		view moveSelectionBox: nextSelection].
	model changeRequest ifFalse:
			[view moveSelectionBox: oldSelection.
			^ view flash].
	view changeModelSelection: nextSelection
]
