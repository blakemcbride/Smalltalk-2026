"
View>>insetDisplayBox and View>>displayTransformation, which answer the
value they made sure of rather than the instance variable read again
(found with Bugs10 SIDE-75).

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
	 variable read again, which an unlock by another process could have set
	 to nil between (found with Bugs10 SIDE-75; the comment above)."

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
	 the instance variable read again, which an unlock by another process
	 could have set to nil between (found with Bugs10 SIDE-75; the comment
	 above)."

	| transformation |
	[(transformation := displayTransformation) == nil]
		whileTrue: [displayTransformation := self computeDisplayTransformation].
	^transformation
]
