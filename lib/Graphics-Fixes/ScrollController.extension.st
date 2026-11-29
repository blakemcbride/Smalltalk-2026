"
A scroll bar's marker, dragged and let go, scrolls to where it was let go,
not to where the pointer was when the image came to look (Bugs10 SIDE-52).

1983's scrollAbsolute moves the marker to the pointer's height, read live
through primitive 90, on every pass of a loop that runs while it sees a
button down -- the button as the input process has taken it from the
queue -- and scrolls to the marker once the loop has seen the release.  A
release and a move that arrive together -- a hand that lets go and moves
on before the image has looked, or a script that posts both in one instant
-- are taken in by the input process at the start of the next slice, and
when the slice before had ended with the loop between its question about
the button and its read of the pointer, the marker went to the height the
hand moved to and the view scrolled there: SIDE-42's race, in a scroll
bar.  So once the loop has seen the release, the marker is moved once more,
to the height of the place the input stream gives for it (InputSensor>>
buttonEdgePoint; EdgeInputState's class comment says how it is known),
read under the same marker cursor as the loop's reads so that the cursor's
offset is the same one.  A marker let go where the pointer last was, which
is every ordinary drag, does not move again.

Whether the scroll bar holds the cursor is one of the questions that
decide which pane a press belongs to -- isControlActive asks it, and
controlActivity asks it before it scrolls -- so it asks about the place of
a press no controller has taken yet, not the pointer as it is (Bugs10
SIDE-55; Controller's comment in this package).  markerContainsCursor,
which nothing sends, is left as it was.

The Scroll-Wheel package extends this class too; its methods are the
wheel's and the controlActivity that asks about it, which this does not
touch.
"
Extension { #name : 'ScrollController' }

{ #category : '*Graphics-Fixes' }
ScrollController >> scrollBarContainsCursor [
	"Answer whether the place a press is decided by is anywhere within the
	 scroll bar: where the button went down while no controller has taken
	 the press, the cursor as it is otherwise.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; the comment above)."

	^scrollBar containsPoint: sensor controlPoint
]

{ #category : '*Graphics-Fixes' }
ScrollController >> scrollAbsolute [
	"Move the marker with the pointer while a button is down, and then
	 scroll the view to where the marker was let go.

	 1983's, with its marker move taken into a block so that it can be made
	 once more after the loop, to the height of the release rather than of
	 wherever the loop last read the pointer (Bugs10 SIDE-52; the comment
	 above)."

	| oldMarker moveTo place |
	self changeCursor: Cursor marker.
	moveTo := [:y |
		oldMarker := marker.
		marker := marker translateBy:
			0@((y - marker center y min:
				scrollBar inside bottom - marker bottom) max: scrollBar inside top - marker top).
		(oldMarker areasOutside: marker), (marker areasOutside: oldMarker) do:
			[:region | Display fill: region rule: Form reverse mask: Form gray]].
	self canScroll & sensor anyButtonPressed ifTrue:
		[[sensor anyButtonPressed] whileTrue: [moveTo value: sensor cursorPoint y].
		place := sensor buttonEdgePoint.
		place isNil ifFalse: [moveTo value: place y].
		self scrollView.
		scrollBar display.
		self moveMarker]
]
