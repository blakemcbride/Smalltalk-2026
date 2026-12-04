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

And a menu with nobody to choose from it is asked as confirm: asks a
question with no screen (Bugs10 SIDE-107).  The three loops wait for a
button, and with no desktop -- a bootstrap, an -eval, a -serve worker --
nothing can press one: `(PopUpMenu labels: 'a') startUp' under -serve, or
any of the other two, or ActionMenu class>>confirm, never answered and
never raised, and the worker it ran on was held for as long as the
server ran, where Sensor waitButton, Rectangle fromUser and confirm:
each answer at once.  A menu is a question with an answer that means
`nothing chosen', 0, which every sender already has a branch for, since
a menu let go outside itself answers it; so it is confirm:'s rule and not
waitButton's (InputSensor's comment in this package says where the two
part): with no desktop each of the three signals a resumable Warning
before it draws or waits (selectionWithoutUser:), a handler that resumes
it with an item's index has chosen that item, and unhandled the Warning
says so on standard error and the menu answers 0.

`With no desktop' is Object>>canAskUser's no (Bugs10 SIDE-113): a menu
draws itself and reads Sensor in its own loops, so a window open for -run
is enough to ask on, and one started under -run before the desktop's
first searchForActiveController -- by a start-up before its control loop
-- was answered 0 with a Warning on standard error while the person sat
at the window, where it now waits for them as it does after.

And the loops yield (Bugs10 SIDE-107).  1983's `whileFalse: []' and
`whileTrue: [self manageMarker]' compile to bare backward jumps, and with
native workers that is one core held at full speed for as long as the
menu is up, and a menu started from a process of its own on a server
with one worker held that worker from every other process at its
priority: a probe with a menu up and a counter at the same priority on
one worker had the counter never run.  waitButton's loop and every
other wait for the person in this package yield on each pass already.

And the loops wait for input between passes (Bugs10 SIDE-123).  A yield
gives way only to a process at the same priority, so a menu up on the
desktop -- waiting for its button, or following it while it is held --
still went round as fast as the processor would let it, a core held at
full speed until the person chose.  Each pass ends in Sensor
yieldUntilInputSince:, which waits for the next input word, or a frame,
unless one was taken while the pass ran, and yields as before
(InputSensor's comment in this package).  startUp:withHeading:'s wait
for its button flashes the menu while the pointer is outside it, which
sleeps 120 ms a pass; with the pointer inside, it went round flat out
as the others did, and it waits as they do now, before it looks where
the pointer is.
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
	 this is it (Bugs10 SIDE-104; Finalizer class>>handOverBeforeWaiting).
	 With no desktop it is asked as confirm: asks, and its loops yield
	 (Bugs10 SIDE-107; the comment above); a window open for -run is a
	 desktop to ask on, started or not (Bugs10 SIDE-113).  Its loops wait
	 for input between passes (Bugs10 SIDE-123; the comment above).

	 And the input is held while the menu is up (Bugs11 SIDE-10;
	 ModalInput's comment): a question asked beside the desktop while the
	 desktop's menu was up read the mouse beside the menu's loops until the
	 button came up, and a menu a process beside the desktop opens is a
	 wait for the person as a question is."

	| start click mark |
	self canAskUser ifFalse: [^self selectionWithoutUser: nil].
	^ModalInput holdWhile: [
		Finalizer handOverBeforeWaiting.
		click := Sensor clickActedOn: aSymbol.
		start := Sensor lastClick: aSymbol.
		self displayAt: (click isNil ifTrue: [self openingPointFor: aSymbol] ifFalse: [click key copy])
			during: [Sensor cursorPoint: marker center.
					click isNil ifTrue: [
						[(self buttonPressed: aSymbol)
							or: [(click := Sensor newClick: aSymbol since: start) notNil]]
								whileFalse: [mark := Sensor yieldUntilInputSince: mark].
						[self buttonPressed: aSymbol]
							whileTrue: [
								mark := Sensor yieldUntilInputSince: mark.
								self manageMarker]].
					Sensor pressTaken: click.
					self markAtButtonEdge].
		selection]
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
	 (Bugs10 SIDE-104), and with no desktop it is asked as startUp: asks
	 it, the heading saying what (Bugs10 SIDE-107 and SIDE-113).  Its
	 loops wait for input between passes as startUp:'s do (Bugs10
	 SIDE-123; the comment above).

	 And the input is held while the menu is up (Bugs11 SIDE-10;
	 ModalInput's comment): a question asked beside the desktop while the
	 desktop's menu was up read the mouse beside the menu's loops until the
	 button came up, and a menu a process beside the desktop opens is a
	 wait for the person as a question is."

	| start click mark |
	self canAskUser ifFalse: [^self selectionWithoutUser: aText].
	^ModalInput holdWhile: [
		Finalizer handOverBeforeWaiting.
		click := Sensor clickActedOn: aSymbol.
		start := Sensor lastClick: aSymbol.
		self displayAt: (click isNil ifTrue: [self openingPointFor: aSymbol] ifFalse: [click key copy])
			withHeading: aText
			during: [Sensor cursorPoint: marker center.
					click isNil ifTrue: [
						[(self buttonPressed: aSymbol)
							or: [(click := Sensor newClick: aSymbol since: start) notNil]]
								whileFalse: [
									mark := Sensor yieldUntilInputSince: mark.
									(frame containsPoint: Sensor cursorPoint) ifFalse: [Display flash: frame]].
						[self buttonPressed: aSymbol]
							whileTrue: [
								mark := Sensor yieldUntilInputSince: mark.
								self manageMarker]].
					Sensor pressTaken: click.
					self markAtButtonEdge].
		selection]
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> startUpAndWaitForSelectionAt: aPoint [
	"Display the receiver at aPoint, wait for a button to be pressed inside
	 it, and make a selection as long as one is.  Answer the item under the
	 place where the button changed, or 0 for none (see the comment above).
	 A click made inside it while it waits is a press and a release there,
	 and one outside it is passed by (Bugs10 SIDE-64; the comment above).
	 The finalization process's work is handed on first, as startUp:
	 does (Bugs10 SIDE-104), and with no desktop it is asked as startUp:
	 asks it (Bugs10 SIDE-107 and SIDE-113).  Its loops wait for input
	 between passes as startUp:'s do (Bugs10 SIDE-123; the comment
	 above).

	 And the input is held while the menu is up (Bugs11 SIDE-10;
	 ModalInput's comment): a question asked beside the desktop while the
	 desktop's menu was up read the mouse beside the menu's loops until the
	 button came up, and a menu a process beside the desktop opens is a
	 wait for the person as a question is."

	| start click mark |
	self canAskUser ifFalse: [^self selectionWithoutUser: nil].
	^ModalInput holdWhile: [
		Finalizer handOverBeforeWaiting.
		start := Sensor lastClick: #anyButton.
		self displayAt: aPoint
			during: [[(Sensor anyButtonPressed and: [frame inside containsPoint: Sensor cursorPoint])
						or: [(click := Sensor newClick: #anyButton since: start) notNil
							and: [frame inside containsPoint: click key]]]
						whileFalse: [mark := Sensor yieldUntilInputSince: mark].
					[self buttonPressed: #anyButton]
						whileTrue: [
							mark := Sensor yieldUntilInputSince: mark.
							self manageMarker].
					(click notNil and: [frame inside containsPoint: click key])
						ifTrue: [Sensor pressTaken: click].
					self markAtButtonEdge].
		selection]
]

{ #category : '*Graphics-Fixes' }
PopUpMenu >> selectionWithoutUser: aHeading [
	"Answer the item chosen from me when there is no desktop to show me on
	 and nobody to choose (Bugs10 SIDE-107; the comment above): the
	 question is signalled as a resumable Warning, as Object>>confirm:
	 signals its own, and the index it is resumed with is the choice.
	 Unhandled, it is resumed with nil, and that is nothing chosen, 0;
	 so is anything that is not the index of one of my items, since a
	 sender looks its answer up in its own list -- ActionMenu's
	 selectors, Behavior>>showVariableMenu:collect:'s variables -- and 0
	 is the one answer every sender already tests for.  The selection is
	 kept as a person's would be, for a sender that asks for it
	 afterwards.

	 The Warning's text is the heading, if there is one, and the items,
	 one line of them, so that the line an unhandled one writes on
	 standard error says which menu went unanswered."

	| items answer count |
	items := labelString asString
		collect: [:c | (c = Character cr or: [c = Character lf]) ifTrue: [$/] ifFalse: [c]].
	answer := Warning new signal: (aHeading isNil
		ifTrue: ['menu: ' , items]
		ifFalse: [aHeading asString , ': ' , items]).
	count := frame inside height // marker height.
	selection := (answer isInteger and: [answer between: 1 and: count])
		ifTrue: [answer]
		ifFalse: [0].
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
