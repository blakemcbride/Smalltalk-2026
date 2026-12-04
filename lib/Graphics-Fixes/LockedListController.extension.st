"
A locked list flashes for a click as for a press (Bugs10 SIDE-65).

A list whose model is locked -- changed in some way that still has to be
finished, as a change list with an edit not accepted -- refuses a new
selection, and 1983's controlActivity says so by flashing the view while
feedbackResponseTest answers true, which it does while a button is held
or the pointer is in the scroll bar.  A click -- a press and its release
in one instant, which nothing sees held (InputSensor's comment in this
package, Bugs10 SIDE-62) -- holds no button when the list looks, so a
quick click on a locked list did nothing at all: no selection, which is
right, and no flash, so the person was not told why.  A probe that
clicked so on an item of a locked list in a window that held control had
the view flash no times, where a slow click flashed it for every pass the
button was held.

feedbackResponseTest also answers true for a click in the view that no
controller has taken, and controlActivity, having flashed, marks that
click taken, as the controllers that act on a press do, so that the next
pass does not flash for it again.  The click of any button counts, as a
held press of any button does.

And the click controlActivity marks taken is the one feedbackResponseTest
answered for (Bugs11 SIDE-21).  controlActivity read the click pending,
then asked feedbackResponseTest, which read it again, and a click taken
by the input process between the two reads -- a press and its release
posted at once, coming in at whatever bytecode the activity had reached
-- was flashed for by the test and not marked taken by the activity,
which held the nil it had read first; so the next pass found it still
pending and flashed for it again, twice for one click.  SIDE-65's check
in test_image, whose quick click comes in between two of the
interpreter's slices, at whatever bytecode the activity has reached,
answered `F (flash flash )' for it in 6 runs of 100, at three of twenty
lengths of the name of the directory that holds its image, which moves
the image's objects and so where a slice ends.  The activity now reads the
click once the test has answered, before it flashes: a click taken by
then is the one the test saw, or one newer that this flash is for too.
"
Extension { #name : 'LockedListController' }

{ #category : '*Graphics-Fixes' }
LockedListController >> controlActivity [
	"Select as a list does while the model is unlocked; otherwise flash the
	 view while the user asks for something.

	 1983's, with the click flashed for marked taken (Bugs10 SIDE-65; the
	 comment above); the click is read once feedbackResponseTest has
	 answered, and before the flash, so that it is the click the test
	 flashed for and not one read before the test (Bugs11 SIDE-21; the
	 comment above)."

	| click |
	self normalResponseTest ifTrue: [^super controlActivity].
	self feedbackResponseTest ifTrue: [
		click := sensor pendingClick: #anyButton.
		view flash.
		(click notNil and: [view containsPoint: click key])
			ifTrue: [sensor pressTaken: click]]
]

{ #category : '*Graphics-Fixes' }
LockedListController >> feedbackResponseTest [
	"Answer whether the receiver should respond to any user button
	 requests: a button held, a click in the view that no controller has
	 taken, or the pointer in the scroll bar.

	 1983's, with the click (Bugs10 SIDE-65; the comment above)."

	| click |
	click := sensor pendingClick: #anyButton.
	^sensor anyButtonPressed
		| (click notNil and: [view containsPoint: click key])
		| self scrollBarContainsCursor
]
