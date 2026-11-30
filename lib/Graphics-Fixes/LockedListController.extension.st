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
"
Extension { #name : 'LockedListController' }

{ #category : '*Graphics-Fixes' }
LockedListController >> controlActivity [
	"Select as a list does while the model is unlocked; otherwise flash the
	 view while the user asks for something.

	 1983's, with the click flashed for marked taken (Bugs10 SIDE-65; the
	 comment above)."

	| click |
	self normalResponseTest ifTrue: [^super controlActivity].
	click := sensor pendingClick: #anyButton.
	self feedbackResponseTest ifTrue: [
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
