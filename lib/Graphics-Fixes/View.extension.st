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
	 with Bugs10 SIDE-75, the pump named by Bugs10 SIDE-78; the comment
	 above)."

	| box |
	[(box := insetDisplayBox) == nil]
		whileTrue: [insetDisplayBox := self computeInsetDisplayBox].
	^box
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
	 (found with Bugs10 SIDE-75, the pump named by Bugs10 SIDE-78; the
	 comment above)."

	| transformation |
	[(transformation := displayTransformation) == nil]
		whileTrue: [displayTransformation := self computeDisplayTransformation].
	^transformation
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
	 could have set to nil between (Bugs10 SIDE-78; the comment above)."

	| rectangle |
	[(rectangle := viewport) == nil]
		whileTrue: [viewport := self transform: self getWindow].
	^rectangle
]
