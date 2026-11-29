"
A menu chooses the item under the place where its button was let go
(Bugs10 SIDE-42).

1983's startUp: tracks the pointer while the button is down and answers
what it marked last:

	[self buttonPressed: aSymbol] whileTrue: [self manageMarker]

The button is the input process's account of it and the pointer is live,
so the two can disagree for the length of one pass: a release and a move
that arrive together were taken in between the loop's question about the
button and manageMarker's read of the pointer, and the menu marked, and
chose, the item under the pointer's new place, or nothing when it had
left the menu.  EdgeInputState's class comment has the whole of it, and
how the place of each button's edge is known.

So the three ways of starting a menu up -- startUp:, startUp:withHeading:
and startUpAndWaitForSelectionAt: -- are 1983's, with one statement after
the tracking loop: markAtButtonEdge, which marks the item under the place
the button changed, or no item when that place is outside the menu.
While the button is held nothing is different; the mark follows the
pointer as before, and only the choice is made where the hand let go.  A
menu let go where it was pressed without the pointer having moved, as a
script that opens one twice does, chooses exactly what it chose before.
"
Extension { #name : 'PopUpMenu' }

{ #category : '*Graphics-Fixes' }
PopUpMenu >> markAtButtonEdge [
	"Mark the item under the place where the mouse button that ended the
	 selection changed, or no item if that place is outside me, whatever
	 manageMarker last found under the pointer (see the comment above).
	 Nothing changes if the Sensor does not know the place."

	| place |
	place := Sensor buttonEdgePoint.
	place isNil ifTrue: [^self].
	(frame inside containsPoint: place)
		ifTrue: [self markerOn: place]
		ifFalse: [self markerOff]
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> startUp: aSymbol [
	"Display and make a selection from the receiver as long as the button
	 denoted by the symbol, aSymbol, is pressed.  Answer the item under the
	 place where the button changed, or 0 for none (see the comment above)."

	self displayAt: Sensor cursorPoint
		during: [Sensor cursorPoint: marker center.
				[self buttonPressed: aSymbol] whileFalse: [].
				[self buttonPressed: aSymbol] whileTrue: [self manageMarker].
				self markAtButtonEdge].
	^selection
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> startUp: aSymbol withHeading: aText [
	"Display and make a selection from the receiver as long as the button
	 denoted by the symbol, aSymbol, is pressed.  Answer the item under the
	 place where the button changed, or 0 for none (see the comment above)."

	self displayAt: Sensor cursorPoint withHeading: aText
		during: [Sensor cursorPoint: marker center.
				[self buttonPressed: aSymbol]
					whileFalse: [(frame containsPoint: Sensor cursorPoint) ifFalse: [Display flash: frame]].
				[self buttonPressed: aSymbol]
					whileTrue: [self manageMarker].
				self markAtButtonEdge].
	^selection
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> startUpAndWaitForSelectionAt: aPoint [
	"Display the receiver at aPoint, wait for a button to be pressed inside
	 it, and make a selection as long as one is.  Answer the item under the
	 place where the button changed, or 0 for none (see the comment above)."

	self displayAt: aPoint
		during: [[(Sensor anyButtonPressed and: [frame inside containsPoint: Sensor cursorPoint])]
					whileFalse: [].
				[self buttonPressed: #anyButton]
					whileTrue: [self manageMarker].
				self markAtButtonEdge].
	^selection
]
