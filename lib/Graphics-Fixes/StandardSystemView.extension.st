"
A window is framed where the red button went down and came up, not where
the pointer was when the image came to look (Bugs10 SIDE-50).

1983's getFrame tracks the pointer live, through primitive 90, and sees
the red button as the input process has taken it from the queue.  A press
or a release with a move after it in one instant -- a hand that clicks and
moves on before the image has looked, or a script that posts both at once
-- is taken in whole before the loop looks again, and the two loops kept
whatever they had last read: the origin loop read the pointer after each
check of the button, so its origin was the pointer's place before the
press or after the move; the corner loop builds the frame from the corner
it read one pass earlier, so a move and its release in one instant framed
the window to where the pointer had been before the move, and a release
followed by a move was framed where the hand had been on the pass before.
A probe that pressed at 200@400 and let go at 300@480, jumping to
1000@700 in the instant of each edge, was framed 1002@702 corner:
1052@752.

So once each loop has seen the button change, getFrame puts the origin,
or builds the frame's corner, from the place the input stream gives for
that change (InputSensor>>buttonEdgePoint; EdgeInputState's class comment
says how it is known), read inside the same `showWhile:' as the loop's own
reads so that the cursor's offset is the same one.  The rubber band while
the button is held is 1983's.  A frame dragged out and let go where the
pointer last was, which is every ordinary drag, comes out as before.

With no desktop getFrame raises and does not wait (Bugs10 SIDE-110).
Its first statement, Sensor waitNoButton, raised already, but a process
that goes on from an error nobody handled -- the one -eval runs its
expression in, which answers nil to the failed send -- went on into the
origin loop, which waits for a red button nothing can press, and held
its worker until -eval's 200,000,000 bytecodes ran out.  The opens that
frame a window ask first whether there is a desktop
(StandardSystemController's comment in this package); this asks for
anything else that frames one, and raises as Rectangle fromUser does.
"
Extension { #name : 'StandardSystemView' }

{ #category : '*Graphics-Fixes' }
StandardSystemView >> getFrame [
	"Ask the user to designate a rectangular area in which the receiver
	 should be displayed: its origin where the red button goes down, its
	 corner where the button comes up, within the minimum and maximum
	 sizes.

	 1983's, with a statement after each tracking loop that takes the place
	 where the button changed (see the comment above), and with no desktop
	 an Error and no wait (Bugs10 SIDE-110; the comment above).  And each
	 loop's yield is Sensor yieldUntilInputSince:, which waits for the next
	 input word, or a frame, while the person decides where the window
	 goes and while the corner is dragged out, where the loops went round
	 as fast as the processor would let them and held a core for as long
	 as the person took (Bugs10 SIDE-123; InputSensor's comment in this
	 package).  The rubber band is drawn a frame at a time, the rate the
	 window is presented at.

	 And the origin loop ends for a click -- a press of red and its
	 release in one instant, which the loop never sees held -- made since
	 it began, whether or not a controller has marked it taken, as Sensor
	 waitButton and Rectangle class>>fromUser: end (Bugs11 GUI-3, which
	 Bugs10 SIDE-64 and SIDE-69 gave those waits and not this one): the
	 loop waited on `Sensor redButtonPressed' alone, so a quick click to
	 place a window opened from the screen menu was passed over, the
	 origin cursor went on following the pointer, and the window went
	 wherever the next slow press was made.  The click is taken here and
	 is the origin; the corner loop then finds the button up and builds
	 the frame from the place it came up, which is the minimum size from
	 there, as fromUser: gives its minimum for a click.

	 And the input is held while the frame is chosen (Bugs11 SIDE-10;
	 ModalInput's comment): a prompt or a yes or no that a process beside
	 the desktop asked meanwhile drew itself over the window being framed
	 and read the mouse beside these loops, so that one click both answered
	 it and placed the window.  The question waits until the frame is
	 chosen."

	| origin minimumCorner maximumCorner frame corner place mark start click |
	self canOpenUserInterface ifFalse: [
		^Error new signal:
			'no display: getFrame would wait forever for a frame nobody can drag out'].
	^ModalInput holdWhile: [
		Sensor waitNoButton.
		Cursor origin
			showWhile:
				[origin := Sensor cursorPoint.
				start := Sensor lastClick: #redButton.
				[Sensor redButtonPressed
					or: [(click := Sensor newClick: #redButton since: start) notNil]]
					whileFalse: [mark := Sensor yieldUntilInputSince: mark.
								 origin := Sensor cursorPoint].
				click isNil
					ifTrue: [place := Sensor buttonEdgePoint]
					ifFalse: [
						Sensor pressTaken: click.
						place := click key copy].
				place isNil ifFalse: [origin := place]].
		minimumCorner := origin + self minimumSize.
		maximumCorner := origin + self maximumSize.
		frame := origin corner: minimumCorner.
		Display fill: frame rule: Form reverse mask: Form gray.
		Display fill: frame rule: Form reverse mask: Form gray.
		minimumCorner = maximumCorner
			ifFalse:
				[Sensor cursorPoint: minimumCorner.
				Cursor corner
					showWhile:
						[corner := Sensor cursorPoint.
						[Sensor redButtonPressed]
							whileTrue:
								[mark := Sensor yieldUntilInputSince: mark.
								frame := origin corner:
											((corner max: minimumCorner)
												min: maximumCorner).
								Display fill: frame rule: Form reverse mask: Form gray.
								Display fill: frame rule: Form reverse mask: Form gray.
								corner := Sensor cursorPoint].
						place := Sensor buttonEdgePoint.
						place isNil ifFalse:
							[frame := origin corner:
										((place max: minimumCorner) min: maximumCorner)]]].
		frame]
]
