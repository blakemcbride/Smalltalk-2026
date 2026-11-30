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

Where a menu opens is the place of the press that opens it (Bugs10
SIDE-52).  startUp: and startUp:withHeading: centred the menu on `Sensor
cursorPoint', the pointer as it was when the menu came to be shown, and a
menu is shown once the image has seen the press, which the input process
takes in with whatever came after it in the same instant: a press with a
move after it -- a hand that clicks and moves on before the image has
looked, or a script that posts both at once -- opened the menu where the
hand went.  When the button the menu answers to is already down as it
starts up, the press that put it down is what opened the menu, and the
menu is centred on the place the input stream gives for it
(InputSensor>>buttonEdgePoint); when it is not, as for a menu a program
starts up and waits on, it opens where the pointer is, as it did.
startUpAndWaitForSelectionAt: is told where to open.

And a menu waiting for its button to go down takes a click made while it
waits as a press and a release (Bugs10 SIDE-64; InputSensor's comment in
this package).  A menu a program starts up and waits on -- a correction
the compiler offers, ActionMenu class>>confirm, and the like -- spins
until it sees its button held, and a click -- a press and its release in
one instant, which nothing sees held -- holds none when it looks, so a
quick click on an item chose nothing and left the menu up until a press
was made slowly.  The three loops end for a click of the menu's button
made since the menu was asked for, marked taken there, and the choice is
the item under the place where it came up, as for a press; for
startUpAndWaitForSelectionAt:, which waits for a press inside the menu, a
click outside it is passed by as such a press is.  A click made since is
the menu's whether or not a controller has taken it, so that a menu a
process forked beside the desktop's waits on is answered as well (Bugs10
SIDE-69; InputSensor's comment in this package).

And a menu opened for a click takes that click as the press that opened
it (Bugs10 SIDE-67; InputSensor's comment in this package).  A click of
yellow or blue is acted on by the controller in whose view it was made
as a press of its button, and the menu its activity opens is asked for
after the click is over, so startUp: and startUp:withHeading:, which take
only a click made since they began, would have waited for another with
the menu up.  They ask InputSensor>>clickActedOn: for the click the
activity is acting on, and given one, the menu opens where it went down,
as for the press held that opens it, takes it, and chooses the item
under the place where it came up -- the item it put there, unless the
edge of the screen moved it -- with no wait.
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
	 place where the button changed, or 0 for none (see the comment above).
	 Opened where the button went down if it is down already, the press
	 that opened the menu (Bugs10 SIDE-52; the comment above).  A click
	 made while it waits for the button is a press and a release (Bugs10
	 SIDE-64; the comment above), and so is the click a controller opened
	 it for, at once (Bugs10 SIDE-67; the comment above).  A wait for the
	 person, so the finalization process's work is handed on first if
	 this is it (Bugs10 SIDE-104; Finalizer class>>handOverBeforeWaiting)."

	| start click |
	Finalizer handOverBeforeWaiting.
	click := Sensor clickActedOn: aSymbol.
	start := Sensor lastClick: aSymbol.
	self displayAt: (click isNil ifTrue: [self openingPointFor: aSymbol] ifFalse: [click key copy])
		during: [Sensor cursorPoint: marker center.
				click isNil ifTrue: [
					[(self buttonPressed: aSymbol)
						or: [(click := Sensor newClick: aSymbol since: start) notNil]]
							whileFalse: [].
					[self buttonPressed: aSymbol] whileTrue: [self manageMarker]].
				Sensor pressTaken: click.
				self markAtButtonEdge].
	^selection
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> startUp: aSymbol withHeading: aText [
	"Display and make a selection from the receiver as long as the button
	 denoted by the symbol, aSymbol, is pressed.  Answer the item under the
	 place where the button changed, or 0 for none (see the comment above).
	 Opened where the button went down if it is down already, the press
	 that opened the menu (Bugs10 SIDE-52; the comment above).  A click
	 made while it waits for the button is a press and a release (Bugs10
	 SIDE-64; the comment above), and so is the click a controller opened
	 it for, at once (Bugs10 SIDE-67; the comment above).  The
	 finalization process's work is handed on first, as startUp: does
	 (Bugs10 SIDE-104)."

	| start click |
	Finalizer handOverBeforeWaiting.
	click := Sensor clickActedOn: aSymbol.
	start := Sensor lastClick: aSymbol.
	self displayAt: (click isNil ifTrue: [self openingPointFor: aSymbol] ifFalse: [click key copy])
		withHeading: aText
		during: [Sensor cursorPoint: marker center.
				click isNil ifTrue: [
					[(self buttonPressed: aSymbol)
						or: [(click := Sensor newClick: aSymbol since: start) notNil]]
							whileFalse: [(frame containsPoint: Sensor cursorPoint) ifFalse: [Display flash: frame]].
					[self buttonPressed: aSymbol]
						whileTrue: [self manageMarker]].
				Sensor pressTaken: click.
				self markAtButtonEdge].
	^selection
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> startUpAndWaitForSelectionAt: aPoint [
	"Display the receiver at aPoint, wait for a button to be pressed inside
	 it, and make a selection as long as one is.  Answer the item under the
	 place where the button changed, or 0 for none (see the comment above).
	 A click made inside it while it waits is a press and a release there,
	 and one outside it is passed by (Bugs10 SIDE-64; the comment above).
	 The finalization process's work is handed on first, as startUp:
	 does (Bugs10 SIDE-104)."

	| start click |
	Finalizer handOverBeforeWaiting.
	start := Sensor lastClick: #anyButton.
	self displayAt: aPoint
		during: [[(Sensor anyButtonPressed and: [frame inside containsPoint: Sensor cursorPoint])
					or: [(click := Sensor newClick: #anyButton since: start) notNil
						and: [frame inside containsPoint: click key]]]
					whileFalse: [].
				[self buttonPressed: #anyButton]
					whileTrue: [self manageMarker].
				(click notNil and: [frame inside containsPoint: click key])
					ifTrue: [Sensor pressTaken: click].
				self markAtButtonEdge].
	^selection
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> openingPointFor: aSymbol [
	"Answer where a menu that answers to the button aSymbol names is to be
	 centred: the place where that button went down if it is down now and
	 the place is known, and the pointer as it is otherwise (Bugs10
	 SIDE-52; the comment above)."

	| place |
	(self buttonPressed: aSymbol) ifTrue: [place := Sensor buttonEdgePoint].
	^place isNil ifTrue: [Sensor cursorPoint] ifFalse: [place]
]
