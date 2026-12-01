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

Which zone of the bar a press lands in, and how far a press in the top
or the bottom zone scrolls, are decided by the place of the press too
(Bugs10 SIDE-56).  1983's scroll loop, which runs for as long as the
pointer is in the bar, read the pointer live for the zone on every pass,
and scrollAmount read it again for the distance, so a press with a move
after it in one instant was taken where the pointer had moved to: a press
in the zone that scrolls toward the beginning with a move into the text
scrolled toward the end, by the height the hand had moved to.  SIDE-55
kept the loop running for such a press; this makes it act on the press.
Each pass reads whether a button is down before it reads the place, and
reads the place with controlPoint, so that the place is the press's
whenever the button it saw is that press; a place outside the bar ends
nothing but that pass -- the loop's own question then sees it -- and a
pass that saw no button only shows the zone's cursor, as scrollDown,
scrollUp and scrollAbsolute do with no button down, rather than sending
them, so that a press that comes after the place was read is not taken
for a press in the zone the pointer was in before it.  scrollAmount reads
controlPoint too, here and in ListController and ParagraphEditor, which
restate it.  A press in the middle zone is a drag of the marker, which
follows the pointer as it is (scrollAbsolute, above).

A click in the bar scrolls as a press and a release there do (Bugs10
SIDE-62; InputSensor's comment in this package).  The scroll loop and the
three zones' actions asked whether a button was down, and a click -- a
press of red and its release in one instant, which nothing sees held --
holds none, so a quick click in a zone scrolled nothing: a probe that
clicked so in the zone that scrolls toward the end of a text of sixty
lines left it where it was, where a slow click scrolls it five lines.
A click not yet taken is a button down for scroll, scrollDown, scrollUp
and scrollAbsolute, at the place where it went down, which controlPoint
and so scrollAmount answer; the press or the click a pass of the loop has
scrolled for is marked taken once it has, so that the next pass does not
scroll for it again -- a press let go inside scrollDown's wait is a click
from then on, the same object.  The press or click is read once, after
the button and before the place, and that one is what the pass acts on
and marks: read again for the mark, a click that came between the reads
was scrolled for and left pending, and the next pass scrolled for it a
second time (a probe had a text scroll ten lines for one click).  And while a click is not yet taken, the place the loop's own
question asks about is the click's, so a loop that did not take it would
never end.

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
ScrollController >> scroll [
	"Check to see whether the user wishes to jump, scroll up, or scroll
	 down, for as long as the scroll bar holds the cursor.

	 1983's, but the zone is read from the place a press is decided by,
	 after the button, and a pass that saw no button down only shows the
	 zone's cursor (Bugs10 SIDE-56); a click in the bar is a button down
	 there, and the press or the click a pass has scrolled for is marked
	 taken (Bugs10 SIDE-62); the comment above has both.  And the yield
	 that begins each pass is Sensor yieldUntilInputSince:, which waits for
	 the next input word, or a frame: with the pointer resting in the bar
	 the loop went round as fast as the processor would let it, one more
	 wait for the person that held a core while it waited (Bugs10 SIDE-123;
	 InputSensor's comment in this package)."

	| savedCursor regionPercent pressed place press mark |
	savedCursor := sensor currentCursor.
	[self scrollBarContainsCursor]
		whileTrue:
			[mark := sensor yieldUntilInputSince: mark.
			pressed := sensor anyButtonPressed.
			press := sensor controlPress.
			pressed := pressed or: [press notNil].
			place := press isNil ifTrue: [sensor controlPoint] ifFalse: [press key].
			(scrollBar containsPoint: place) ifTrue:
				[regionPercent := 100 * (place x - scrollBar left) // scrollBar width.
				pressed
					ifTrue:
						[regionPercent <= 40
							ifTrue: [self scrollDown]
							ifFalse: [regionPercent >= 60
										ifTrue: [self scrollUp]
										ifFalse: [self scrollAbsolute]].
						sensor pressTaken: press]
					ifFalse:
						[self changeCursor: (regionPercent <= 40
							ifTrue: [Cursor down]
							ifFalse: [regionPercent >= 60
										ifTrue: [Cursor up]
										ifFalse: [Cursor marker]])]]].
	savedCursor show
]

{ #category : '*Graphics-Fixes' }
ScrollController >> scrollAmount [
	"Answer the number of bits of y-coordinate should be scrolled: from the
	 top of the scroll bar to the place a press is decided by, in the
	 view's coordinates.

	 1983's, reading the place of a press not yet taken rather than the
	 pointer as it is (Bugs10 SIDE-56; the comment above)."

	^((view inverseDisplayTransform: sensor controlPoint)
		- (view inverseDisplayTransform: scrollBar inside topCenter)) y
]

{ #category : '*Graphics-Fixes' }
ScrollController >> scrollAbsolute [
	"Move the marker with the pointer while a button is down, and then
	 scroll the view to where the marker was let go.

	 1983's, with its marker move taken into a block so that it can be made
	 once more after the loop, to the height of the release rather than of
	 wherever the loop last read the pointer (Bugs10 SIDE-52; the comment
	 above), and a click in the bar taken as a button down, let go where
	 it came up (Bugs10 SIDE-62).  And the loop yields at the end of each
	 pass, so that a process beside the desktop's at its priority runs
	 while the marker is dragged (Bugs10 SIDE-112; Controller's comment in
	 this package): Sensor yieldUntilInputSince:, which waits for the next
	 input word, or a frame, first, where the loop went round as fast as
	 the processor would let it (Bugs10 SIDE-123; InputSensor's comment in
	 this package)."

	| oldMarker moveTo place mark |
	self changeCursor: Cursor marker.
	moveTo := [:y |
		oldMarker := marker.
		marker := marker translateBy:
			0@((y - marker center y min:
				scrollBar inside bottom - marker bottom) max: scrollBar inside top - marker top).
		(oldMarker areasOutside: marker), (marker areasOutside: oldMarker) do:
			[:region | Display fill: region rule: Form reverse mask: Form gray]].
	self canScroll & (sensor anyButtonPressed or: [sensor pendingClick notNil]) ifTrue:
		[[sensor anyButtonPressed] whileTrue: [
			moveTo value: sensor cursorPoint y.
			mark := sensor yieldUntilInputSince: mark].
		place := sensor buttonEdgePoint.
		place isNil ifFalse: [moveTo value: place y].
		self scrollView.
		scrollBar display.
		self moveMarker]
]

{ #category : '*Graphics-Fixes' }
ScrollController >> scrollDown [
	"Show the cursor of the zone that scrolls toward the beginning and,
	 for a button down or a click, scroll that way by scrollAmount; then
	 wait for the button to come up.

	 1983's, with a click taken as a button down (Bugs10 SIDE-62; the
	 comment above)."

	self changeCursor: Cursor down.
	(sensor anyButtonPressed or: [sensor pendingClick notNil])
		ifTrue: [self canScroll
					ifTrue:
						[self scrollViewDown.
						self moveMarker]].
	sensor waitNoButton
]

{ #category : '*Graphics-Fixes' }
ScrollController >> scrollUp [
	"Show the cursor of the zone that scrolls toward the end and, for a
	 button down or a click, scroll that way by scrollAmount; then wait for
	 the button to come up.

	 1983's, with a click taken as a button down (Bugs10 SIDE-62; the
	 comment above)."

	self changeCursor: Cursor up.
	(sensor anyButtonPressed or: [sensor pendingClick notNil])
		ifTrue: [self canScroll
					ifTrue:
						[self scrollViewUp.
						self moveMarker]].
	sensor waitNoButton
]
