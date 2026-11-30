"
View>>insetDisplayBox, View>>displayTransformation and View>>getViewport,
which answer the value they made sure of rather than the instance
variable read again (the first two found with Bugs10 SIDE-75, the third
by the audit of Bugs10 SIDE-78).

Both are caches, computed when nil and set back to nil by View>>unlock,
which a view is sent with all its subviews whenever the display
transformation they depend on may have changed.  1983's computes in a
loop until the variable is not nil and then answers the variable, read a
second time; a process that unlocks the view between the loop and the
answer -- under -run another at the desktop's priority, which shares its
slices, or one of higher priority, or on workers another worker -- makes
it answer nil, and the sender fails on nil.  The desktop's own loop does
this: ScreenController>>isControlWanted asks the screen's FormView whether
it holds the cursor, through displayBox, `self insetDisplayBox expandBy:
borderWidth', and while another process opened a notifier a background
error put up a second notifier, `expandBy:' not understood by nil, from
FormView(View)>>displayBox under ScreenController(Controller)>>
isControlWanted.  It took the four bytecodes Cursor class>>currentCursor:
gained for Bugs10 SIDE-75 to move a slice's end into that gap on the
desktop test_image drives, and then it was there every time: GUI-4's five
failing processes left six notifiers, and GUI-7's one left two.  Each
method now reads the variable into a temporary, computes while that is
nil, and answers the temporary, which nothing else writes, so a view
unlocked meanwhile answers the box or transformation it had and computes
a new one at its next use.

What set the variable to nil on that desktop was not another process,
as said here first, but the VM (Bugs10 SIDE-78).  The window's pump
fits the display to the window -- at the start of every -run whose
window is not the size of the screen the image was saved with, and
whenever the host window is resized -- and tells the image through
screen_follows_display in src/main.c, which does to the screen's
FormView what View>>setWindow: does: a new window, the viewport nil, and
the view and its subviews unlocked.  The pump runs between slices of
the desktop's interpreter, and a slice can end between any two
bytecodes.  1983's insetDisplayBox in an image of this tree put up the
`expandBy:' notifier at start-up with no input at all, in the start-up
process's first searchForActiveController, in each of seven runs, and
not with ST_DISPLAY_FIT=off, which keeps the image's screen and so never
calls the hook; the only other processes then were the finalizer's, the
Delay timer's and InputState's, and none of them touches a view.  A process
that unlocks a view another reads -- a forked do-it moving a window, or
`ScheduledControllers restore' forked -- makes the same gap, so the
reading stays the fix for both.

The audit SIDE-78 asked for, of every 1983 interface method that checks
a variable another process or the pump can reset and then answers it
read again, found one more cache of the shape on the same resetter.
View>>getViewport computes the viewport when it is nil and answers
viewport read again, and the hook sets the screen view's viewport to nil
as setWindow: does, so `ScheduledControllers scheduledControllers last
view viewport', the screen view's, asked while the host window is being
resized, can answer nil.  Nothing in the system asks the screen view for
its viewport, so it takes a do-it, but it is the same gap on the same
view: a process of higher priority standing in for the pump, setting a
view's viewport to nil every millisecond beside a loop asking for it,
made 1983's answer nil 21, 24 and 13 times in some 300 wakes, and none
now (test_image's SIDE-78 check).  The other methods of the shape are not reachable: getWindow's
window is never set back to nil (the hook stores a new Rectangle);
View>>controller and topView, and the senders that test superView or
controller and read it again, see nil only after View>>release, when the
window is closed and the old value is no use either; DisplayText>>form is
reset by text: and textStyle: on DisplayTexts made for one use, and
Paragraph answers its own form; the menus Browser, Debugger, FileList,
FileModel, Inspector and DictionaryInspector keep in class variables are
emptied only by flushMenus, which nothing sends; ControlManager's
activeController is set to nil only by the process that reads it again
(scheduled:from:, activeController:andProcess:), or while that process
is suspended (interruptSuspendedName:); and the rest -- Form>>offset,
Path>>form, the labels, colours, masks and message selectors of views
and switches -- are set when the object is made, or belong to one
controller and are read and written by the process that runs it.

Answering the value made sure of left the other half of the gap: the
store (Bugs10 SIDE-84).  A computation the pump or an unlock lands in the
middle of was worked out from the old window, or the old transformation
or superView, and 1983's stored it after the reset had set the variable
to nil, so the cache kept the old value until something unlocked the view
again.  On the desktop that is the screen view's box, and with it the
region in which the desktop takes control and opens its menu, left at
the 640x480 the image was saved with on a display fitted to 1024x768: a
start-up process asking the screen view for its box in a loop at the
first fit kept the old box in 10 of 20 runs, and none now; and a
process at user-interrupt priority setting the window of the top of a
chain of fifty views every few milliseconds, each time letting a process
that asks the bottom one for its box go, found the old box kept 96 and
81 times in 200, and none now (test_image's SIDE-84 check).  A reset is
a store of nil, so a computation cannot see from the variable alone that
one came while it worked: nil before, nil after.  So each of the three
caches is filled by cacheAt:computing:, which before it computes puts in
the variable a
mark of its own -- a bare Object, which none of the caches ever holds as
a value -- and afterwards stores the value only over that same mark, by
compare-and-swap; an unlock, or the pump through screen_follows_display
in src/main.c, stores nil over the mark, the swap fails, and the value is
answered to its asker and not kept, so the next use computes it again
from what is there then.  A mark is what nil was to everything that
reads these variables: isLocked, isUnlocked, lock and the accessors take
a mark for nil, unlock stores nil over one, and TextView>>updateRequest,
the one other method that read insetDisplayBox raw, asks for it instead.
A mark left behind by a computation that never finished -- its process
terminated, or an error in computeInsetDisplayBox -- is computed over
at the next use.  Lock-free, as the cursors in this package are,
because the pump is not a process and cannot be made to wait for a lock.
"
Extension { #name : 'View' }

{ #category : '*Graphics-Fixes' }
View >> insetDisplayBox [
	"Answer the receiver's inset display box. The inset display box is the
	 intersection of the receiver's window, tranformed to display
	 coordinates, and the inset display box of the superView, inset by the
	 border width. The inset display box represents the region of the
	 display screen in which the inside of the receiver (all except the
	 border) is displayed. If the receiver is totally clipped by the display
	 screen and its superView, the resulting Rectangle will be invalid.

	 1983's, answering the box it read or computed rather than the instance
	 variable read again, which the window's pump resizing the screen, or
	 an unlock by another process, could have set to nil between (found
	 with Bugs10 SIDE-75, the pump named by Bugs10 SIDE-78), and keeping a
	 box it computed only if nothing reset the variable meanwhile (Bugs10
	 SIDE-84; the comment above)."

	| box |
	box := insetDisplayBox.
	(box == nil or: [box class == Object]) ifFalse: [^box].
	"9: insetDisplayBox, in 1983's View; see cacheAt:computing:."
	^self cacheAt: 9 computing: [self computeInsetDisplayBox]
]

{ #category : '*Graphics-Fixes' }
View >> displayTransformation [
	"Answer a WindowingTransformation that is the result of composing all
	 local transformations in the receiver's superView chain with the
	 receiver's own local transformation. The resulting transformation
	 transforms objects in the receiver's coordinate system into objects in
	 the display screen coordinate system.

	 1983's, answering the transformation it read or computed rather than
	 the instance variable read again, which the window's pump resizing the
	 screen, or an unlock by another process, could have set to nil between
	 (found with Bugs10 SIDE-75, the pump named by Bugs10 SIDE-78), and
	 keeping one it computed only if nothing reset the variable meanwhile
	 (Bugs10 SIDE-84; the comment above).  It computes once, as 1983's
	 did: SIDE-75's loop computed until it had a transformation, which for
	 a top view whose own transformation is nil was for ever, where 1983's
	 answered nil."

	| transformation |
	transformation := displayTransformation.
	(transformation == nil or: [transformation class == Object])
		ifFalse: [^transformation].
	"8: displayTransformation, in 1983's View; see cacheAt:computing:."
	^self cacheAt: 8 computing: [self computeDisplayTransformation]
]

{ #category : '*Graphics-Fixes' }
View >> getViewport [
	"Returns the Rectangle representing the View's viewport (in the
	 coordinate system of the superclass). If no viewport has been
	 specified, the View's window transformed into the superView's
	 coordinate system is saved and returned. It should be used by methods
	 of View and subclasses (instead of directly referring to the viewport)
	 unless it is known that a viewport actually exists. It should not be
	 used outside of View or subclasses because the viewport is not
	 sharable.

	 1983's, answering the viewport it read or computed rather than the
	 instance variable read again, which the window's pump resizing the
	 screen, or a setWindow: or setTransformation: by another process,
	 could have set to nil between (Bugs10 SIDE-78), and keeping one it
	 computed only if nothing reset the variable meanwhile (Bugs10
	 SIDE-84; the comment above)."

	| rectangle |
	rectangle := viewport.
	(rectangle == nil or: [rectangle class == Object]) ifFalse: [^rectangle].
	"6: viewport, in 1983's View; see cacheAt:computing:."
	^self cacheAt: 6 computing: [self transform: self getWindow]
]

{ #category : '*Graphics-Fixes' }
View >> cacheAt: index computing: aBlock [
	"Answer what aBlock computes for the cache held in the receiver's
	 field index, keeping it there only if nothing reset the cache while
	 aBlock ran (Bugs10 SIDE-84; the comment above).

	 The field is nil, a value, or the mark of a computation: a bare
	 Object, which none of the three caches holds as a value.  A value
	 already there, put by another process since the accessor looked, is
	 answered.  Otherwise a fresh mark goes in over what was read, by
	 compare-and-swap so as not to put back the nil or mark of a reset or
	 a computation that came in between, and the computed value goes in
	 over the mark, by compare-and-swap again: a reset meanwhile stored
	 nil over it, a second computation its own mark, and either way the
	 value is not kept.  It is answered all the same, as a value read
	 just before a reset is; the next use computes the cache again.

	 The field is given by its number, as Process's and ContextPart's
	 compare-and-swaps in this library give theirs: View is 1983's class,
	 which sources/ never changes, and test_image's SIDE-84 check holds
	 the three numbers to its instance variables' names.  Looked up by
	 name at each computation, through View instVarNames, it tripled the
	 cost of computing a box -- 1983's String = takes some three
	 microseconds a name."

	| value mark |
	[value := self instVarAt: index.
	 (value == nil or: [value class == Object]) ifFalse: [^value].
	 self compareAndSwapSlot: index from: value to: (mark := Object new)]
		whileFalse.
	value := aBlock value.
	self compareAndSwapSlot: index from: mark to: value.
	^value
]

{ #category : '*Graphics-Fixes' }
View >> isLocked [
	"Answer whether the receiver is locked: whether its display
	 transformation and inset display box are both computed.

	 1983's, taking the mark of a computation in progress for the nil it
	 stands in for (Bugs10 SIDE-84; the comment above)."

	^((displayTransformation == nil or: [displayTransformation class == Object])
		or: [insetDisplayBox == nil or: [insetDisplayBox class == Object]]) not
]

{ #category : '*Graphics-Fixes' }
View >> isUnlocked [
	"Answer whether the receiver is unlocked: whether neither its display
	 transformation nor its inset display box is computed.

	 1983's, taking the mark of a computation in progress for the nil it
	 stands in for (Bugs10 SIDE-84; the comment above)."

	^(displayTransformation == nil or: [displayTransformation class == Object])
		and: [insetDisplayBox == nil or: [insetDisplayBox class == Object]]
]

{ #category : '*Graphics-Fixes' }
View >> lock [
	"'Lock' the receiver and all of its subViews: compute and keep the
	 display transformation and inset display box of each.

	 1983's, through the accessors (Bugs10 SIDE-84; the comment above):
	 it stored what it computed directly, the store a reset meanwhile
	 must stop.  Nothing in the system sends it."

	self isLocked ifTrue: [^self].
	self displayTransformation.
	self insetDisplayBox.
	subViews do: [:aSubView | aSubView lock]
]

{ #category : '*Graphics-Fixes' }
View >> unlock [
	"'Unlock' the receiver and all of its subViews, so that their display
	 transformations and inset display boxes are computed again the next
	 time they are asked for.

	 1983's, leaving a view alone only when both variables are nil
	 (Bugs10 SIDE-84; the comment above).  It asked isUnlocked, which
	 takes the mark of a computation in progress for nil, and a mark is
	 exactly what an unlock has to store nil over, or the computation
	 keeps a value worked out from what this unlock is about."

	(displayTransformation == nil and: [insetDisplayBox == nil]) ifTrue: [^self].
	displayTransformation := nil.
	insetDisplayBox := nil.
	subViews do: [:aSubView | aSubView unlock]
]
