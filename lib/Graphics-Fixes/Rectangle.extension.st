"
Rectangle>>hash, with a shift between the origin and the corner.

1983's is `origin hash bitXor: corner hash', and a rectangle's corner moves
with its origin: for `i @ i corner: (i + 5) @ (i + 7)' the two hashes
differ in a handful of low bits and the xor cancels the rest, so five
thousand such rectangles produced 58 distinct hashes and thirty-nine
seconds in a Set (Bugs3 B33).  Rectangles are what a window system keys
by -- damage lists, clipping, hit testing -- and every one of them is a
pair of points that move together.

Shifting the origin's hash before the xor puts it in different bits from
the corner's, so the two can no longer cancel; five is enough to clear the
low bits that nearby points differ in and small enough that the answer
stays a SmallInteger for any thirty-two bit Point hash.  Point>>hash in
this package is the other half of the repair.

Rectangle class>>fromUser: is also here, for an unrelated reason: it waits
for a mouse button, and headless there is nobody to press one.  Its own
comment carries that story, and InputSensor>>waitButton in this package
carries the rule the two of them follow.  originFromUser:grid: waits the
same way and follows the same rule (Bugs10 SIDE-53).

fromUser:, fromUserAspectRatio: and originFromUser:grid: are here for a
third: each puts a corner where a button went down or came up, and 1983's
put it where the pointer was when the image came to look (Bugs10 SIDE-50).
Their loops track the pointer live, through primitive 90, and see the
buttons as the input process has taken them from the queue; a press or a
release with a move after it, in one instant -- a hand that clicks and
moves on before the image has looked, or a script that posts both at once
-- is taken in whole before the loop looks again, so the loop's last read
of the pointer was either before the edge, wherever the pointer had been,
or after it, wherever it went.  A probe that pressed at 150@420, let go at
260@500 and jumped to 1000@700 with each edge had `Rectangle fromUser'
answer 1012@712 corner: 1013@713, nowhere near either.  So once a loop has
seen the button change, the corner is put at the place the input stream
gives for that change (InputSensor>>buttonEdgePoint, EdgeInputState's
class comment), and the tracking while the button is held is 1983's.  A
release where the pointer last was, which is every ordinary drag, gives
the corner the loop had already drawn.

And fromUser: and originFromUser:grid: take a click made while they wait
for the red button as a press and a release at its place (Bugs10
SIDE-64; InputSensor's comment in this package).  Their first loops wait
to see red held, and a click -- a press and its release in one instant
-- holds none when they look, so the click was lost and the next press
made slowly was taken instead.  fromUserAspectRatio: waits with Sensor
waitButton, which takes a click the same way, and its second loop, like
fromUser:'s, finds the release made already and puts the corner where
the click came up.  The click is one made since the loop began, whether
or not a controller has taken it: run in a process forked beside the
desktop's, originFromUser:grid: lost half the clicks it was given to the
desktop, which had dropped them first (Bugs10 SIDE-69; InputSensor's
comment in this package).
"
Extension { #name : 'Rectangle' }

{ #category : '*Graphics-Fixes' }
Rectangle >> hash [
	"See the comment above."
	^(origin hash bitShift: 5) bitXor: corner hash
]

{ #category : '*Graphics-Fixes' }
Rectangle class >> fromUser: gridPoint [
	"Answer an instance of me that the user designates by dragging out its
	 two corners, gridded by gridPoint: the origin where the red button
	 went down and the corner where it came up.

	 The 1983 body is below with two statements added, each after a loop:
	 the origin and the corner are put at the place the button changed,
	 not where the pointer was when the image came to look (Bugs10
	 SIDE-50; the comment above).  The first loop also ends for a click
	 made while it waits (Bugs10 SIDE-64).

	 What is new before them is the first line.  Its two loops wait on
	 `Sensor redButtonPressed', and headless that is a button nothing can
	 press: `st2026 -serve img 'Rectangle fromUser'' spun until the
	 process was killed, and `Form fromUser' -- which is `Rectangle
	 fromUser:' followed by `fromDisplay:' -- did the same (Bugs4, section
	 11).  Unlike Sensor waitButton this one never sends a wait method, so
	 it needs the guard in its own right.

	 InputSensor>>waitButton in this package carries the reasoning for
	 raising an Error rather than resuming with something invented.

	 And a wait for the person, so the finalization process's work is
	 handed on before it, as waitButton's is (Bugs10 SIDE-104; Finalizer
	 class>>handOverBeforeWaiting).

	 The first loop's yield is Sensor yieldUntilInputSince:, which waits
	 for the next input word, or a frame, while the person decides where
	 the origin goes, where the loop went round as fast as the processor
	 would let it (Bugs10 SIDE-123; InputSensor's comment in this
	 package).  The second loop flashes the rectangle each pass, which
	 sleeps 120 ms in DisplayScreen>>flash:, and is left as it was.

	 And the input is held while the person answers (Bugs11 SIDE-11;
	 ModalInput's comment): sent from a process beside the desktop it read
	 the mouse beside the desktop's loops, and the window under the pointer
	 took the same press and drag for a selection of its own."

	| originPoint newSelf minCorner oldCursor place start click mark |
	self canAskUser ifFalse: [
		^Error new signal:
			'no display: fromUser would wait forever for a rectangle nobody can drag out'].
	^ModalInput holdWhile: [
		Finalizer handOverBeforeWaiting.
		oldCursor := Sensor currentCursor.
		Cursor cursorLink: false.
		originPoint := Sensor cursorPoint grid: gridPoint.
		start := Sensor lastClick: #redButton.
		[Sensor redButtonPressed
			or: [(click := Sensor newClick: #redButton since: start) notNil]] whileFalse: [
				mark := Sensor yieldUntilInputSince: mark.
				Cursor origin showGridded: gridPoint.
				originPoint := Sensor cursorPoint grid: gridPoint].
		"A click is a press at its own place and a release where it came up,
		 which the second loop then finds already made (Bugs10 SIDE-64; the
		 comment above)."
		click isNil
			ifTrue: [place := Sensor buttonEdgePoint]
			ifFalse: [
				Sensor pressTaken: click.
				place := click key copy].
		place isNil ifFalse: [originPoint := place grid: gridPoint].
		newSelf := self new origin: originPoint.
		minCorner := originPoint + gridPoint.
		Sensor cursorPoint: minCorner.
		[Sensor redButtonPressed] whileTrue: [
			Processor yield.
			Cursor corner showGridded: gridPoint.
			newSelf corner: ((Sensor cursorPoint grid: gridPoint) max: minCorner).
			Display flash: newSelf].
		place := Sensor buttonEdgePoint.
		place isNil ifFalse: [newSelf corner: ((place grid: gridPoint) max: minCorner)].
		Cursor cursorLink: true.
		oldCursor show.
		newSelf]
]

{ #category : '*Graphics-Fixes' }
Rectangle class >> fromUserAspectRatio: aspectPoint [
	"Answer an instance of Rectangle that is determined by having the user
	 designate the top left and bottom right corners, constrained so the
	 aspect ratio is determined by aspectPoint: the origin where a button
	 went down and the corner where the last one came up.

	 1983's, with its constraint taken into a block so that it can be
	 applied once more after the loop, to the place where the button came
	 up rather than to wherever the loop last read the pointer (Bugs10
	 SIDE-50; the comment above).  The origin is Sensor waitButton's,
	 which answers the place of the press.  And the loop that follows the
	 corner yields at the end of each pass, as fromUser:'s do, so that a
	 process beside this one at its priority runs while the button is
	 held (Bugs10 SIDE-112; Controller's comment in this package).

	 And the input is held while the person answers (Bugs11 SIDE-11;
	 ModalInput's comment): sent from a process beside the desktop it read
	 the mouse beside the desktop's loops, and the window under the pointer
	 took the same press and drag for a selection of its own."

	| rectangle ratio place constrainTo |
	^ModalInput holdWhile: [
		Cursor origin showWhile:
			[rectangle := Sensor waitButton extent: 1@1].
		ratio := aspectPoint y / aspectPoint x.
		constrainTo := [:point | | extent |
			extent := point - rectangle origin max: 1@1.
			(extent y * aspectPoint x) > (aspectPoint y * extent x)
				ifTrue: [extent x: (extent y / ratio) rounded]		"constrain width"
				ifFalse: [extent y: (extent x * ratio) rounded].	"constrain height"
			rectangle extent: extent].
		Cursor corner showWhile:
			[Sensor cursorPoint: rectangle corner.
			[Sensor anyButtonPressed] whileTrue:
				[constrainTo value: Sensor cursorPoint.
				Display flash: rectangle.
				Processor yield].
			place := Sensor buttonEdgePoint.
			place isNil ifFalse: [constrainTo value: place]].
		rectangle]

	"Rectangle fromUserAspectRatio: Sensor waitButton"
]

{ #category : '*Graphics-Fixes' }
Rectangle class >> originFromUser: extentPoint grid: scaleFactor [
	"Answer an instance of me that is determined by having the user
	 designate the top left corner, where the red button goes down.  The
	 width and height are determined by extentPoint.  The gridding for user
	 selection is scaleFactor.  Assumes that the sender has determined an
	 extent that is a proper multiple of scaleFactor.

	 1983's, with one statement after the loop: the origin is put at the
	 place where the button went down, not where the pointer was when the
	 loop last read it (Bugs10 SIDE-50; the comment above), and the loop
	 ends for a click made while it waits (Bugs10 SIDE-64).

	 And with the first line and the yield, for fromUser:'s reason (Bugs10
	 SIDE-53).  The loop waits on `Sensor redButtonPressed' and has no
	 other way out, and headless that is a button nothing can press: an
	 -eval of `Rectangle originFromUser: 10@10 grid: 1@1' -- or of
	 originFromUser:, which is this with a grid of 1@1 -- ran out its
	 200,000,000 bytecodes in the loop, and under -serve it would hold its
	 worker until the process was killed.  fromUser: had been given the
	 guard in Bugs4 and this, the same wait written a third way, had not;
	 it raises the same kind of Error now, with a sentence that says why.
	 1983's loop also never yields, which with native workers is a core
	 held at full speed for as long as the person takes to click even
	 where there is a screen; it yields as fromUser:'s loops do.  And the
	 finalization process's work is handed on before the wait, as
	 fromUser:'s is (Bugs10 SIDE-104).  And the yield is Sensor
	 yieldUntilInputSince:, which waits for the next input word, or a
	 frame, between passes, where a yield let the loop go round as fast as
	 the processor would let it (Bugs10 SIDE-123; InputSensor's comment
	 in this package).

	 And the input is held while the person answers (Bugs11 SIDE-11;
	 ModalInput's comment): sent from a process beside the desktop it read
	 the mouse beside the desktop's loops, and the window under the pointer
	 took the same press and drag for a selection of its own."

	| tempRect place start click mark |
	self canAskUser ifFalse: [
		^Error new signal:
			'no display: originFromUser would wait forever for a place nobody can click'].
	^ModalInput holdWhile: [
		Finalizer handOverBeforeWaiting.
		tempRect :=(Sensor cursorPoint grid: scaleFactor) extent: extentPoint.
		start := Sensor lastClick: #redButton.
		[Sensor redButtonPressed
			or: [(click := Sensor newClick: #redButton since: start) notNil]] whileFalse:
				[mark := Sensor yieldUntilInputSince: mark.
				Display reverse: tempRect.
				Display reverse: tempRect.
				tempRect := (Sensor cursorPoint grid: scaleFactor) extent: extentPoint].
		"A click is a press at its own place (Bugs10 SIDE-64; the comment
		 above)."
		click isNil
			ifTrue: [place := Sensor buttonEdgePoint]
			ifFalse: [
				Sensor pressTaken: click.
				place := click key copy].
		place isNil ifFalse: [tempRect := (place grid: scaleFactor) extent: extentPoint].
		tempRect]
]
