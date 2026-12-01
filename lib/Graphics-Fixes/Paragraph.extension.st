"
The caret points where the next character will appear.  1983's does not.

Text class>>initialize builds CaretForm with `offset: 8@0', and
Form>>displayOn:at:clippingBox:rule:mask: ADDS the offset to the point it is
given -- `at: aDisplayPoint + offset'.  So the sixteen-wide form's left edge
lands eight pixels RIGHT of the insertion point, and its ink is a small
up-arrow whose tip sits at columns 7 and 8 of that form, so the tip lands
fifteen pixels right of the place the next character will be drawn.

Measured, before this: type HELLO and the O ends at x=216, the caret tip is
at x=233, and the X you type next appears at x=218.  At this face that is a
character and a half, which is how Blake reported it.

The sign is the whole of the fault.  Because displayOn:at: adds, a hot spot
INSIDE the form has to be written as a negative, and every other one in the
family is: Cursor class>>initialize has -2@-2, -5@-7, -7@-7, -8@-8 and 0@-7,
and 0@0 where the hot spot really is the top left.  8@0 is the only positive
offset anywhere in that family and it is the only one that misbehaves.
-8@0 puts the tip on the insertion point -- the same -8 that the other
sixteen-wide cursor uses to centre itself.

sources/ is never edited, so this corrects the value after the fact rather
than at the line that sets it.  It goes in Paragraph class>>initialize
because that initializer already exists for this class and needs no new
call site, and because the bootstrap runs initializers in load order:
Text is line 23 of the manifest and Paragraph is line 49, so this runs after
the value it corrects on both of the bootstrap's two passes.  Correcting
rather than replacing also means the 100-line literal in Text class>>
initialize is not duplicated here, where it would rot.

CaretForm is reached as a pool variable -- TextConstants is one of
Paragraph's poolDictionaries -- so mutating the Form the pool already holds
is what every reference sees, and there is no second copy to keep in step.

The bluebook profile does not load lib/, so the museum piece keeps 1983's
caret and trace2 is untouched.

mouseSelect:to: is here for an unrelated reason: a text selection runs
from where the red button went down to where it came up, which 1983 read
from the pointer as it was when the image came to look (Bugs10 SIDE-52).
Its own comment has the fault, and the pivot of a click (Bugs10 SIDE-62).
"
Extension { #name : 'Paragraph' }

{ #category : '*Graphics-Fixes' }
Paragraph class >> initialize [
	"1983's one line, and then the caret."
	DefaultCompositionRectangle := 0@0 corner: 10000@10000.
	self repairCaretOffset
]

{ #category : '*Graphics-Fixes' }
Paragraph class >> repairCaretOffset [
	"Turn the caret's offset into the hot spot it was meant to be.

	 Guarded on the sign rather than assigning unconditionally, so that
	 running the initializers twice -- which the bootstrap does -- cannot
	 negate it back."
	| caret |
	caret := TextConstants at: #CaretForm ifAbsent: [^self].
	caret offset x > 0 ifTrue: [
		caret offset: caret offset x negated @ caret offset y]
]

{ #category : '*Graphics-Fixes' }
Paragraph >> mouseSelect: previousStartBlock to: previousStopBlock [
	"Answer an Array of two CharacterBlocks that represent the text
	 selection the user makes with the red button: from the place where it
	 went down to the place where it came up, the selection following the
	 pointer while it is held and scrolling to extend it.

	 1983's, with a statement before the loop and one after it (Bugs10
	 SIDE-52).  1983's took the pivot -- the end of the selection that
	 stays put -- from `Sensor cursorPoint' as it began, and the end that
	 moves from the pointer as its loop last read it.  Both read the pointer
	 live, through primitive 90, while the loop sees the red button as the
	 input process has taken it from the queue, so a press or a release
	 with a move after it in one instant -- a hand that clicks and moves on
	 before the image has looked, or a script that posts both at once -- is
	 taken in whole before the image reads the pointer again: a press at
	 the start of `alpha' with a move to `gamma' made the pivot `gamma', and
	 the press selected nothing where it went down; a release followed by a
	 move ended the selection where the hand went, whenever the slice
	 before had ended with the loop between its question about the button
	 and its read of the pointer -- SIDE-42's race, in text.

	 So the pivot is put at the place the input stream gives for the press
	 (InputSensor>>buttonEdgePoint; EdgeInputState's class comment says how
	 it is known), and once the loop has seen the button come up the end is
	 put at the place of the release, as one more pass of the loop that
	 does not scroll.  Each only when the place is inside the visible text:
	 a press outside it was not made in this text -- it reached here because
	 the pointer was dragged in with the button held -- and starts where
	 the pointer is, as it did; and a release outside it leaves the end
	 where the loop's scrolling left it.  An ordinary press and release,
	 where the pointer is when the image looks, come out as before.

	 A click -- a press and its release in one instant, which the text's
	 editor acts on as on a press (Bugs10 SIDE-62; ParagraphEditor's
	 comment) -- has come up before this begins, so the last edge is its
	 release; the pivot is put where it went down, which the click keeps
	 (InputSensor>>pendingClick), and the end where it came up, by the
	 statement after the loop, which does not run.

	 And the loop yields at the end of each pass, so that a process
	 beside the desktop's at its priority runs while the button is held
	 (Bugs10 SIDE-112; Controller's comment in this package): Sensor
	 yieldUntilInputSince:, which waits for the next input word, or a
	 frame, first, where the loop went round as fast as the processor
	 would let it while the button was held (Bugs10 SIDE-123;
	 InputSensor's comment in this package).  Scrolling past the text's
	 edge goes on at its own pace, a step each 250 ms."

	| pivotBlock startBlock stopBlock showingCaret dy pt okToScroll scrollDelay word place click mark |
	click := Sensor pendingClick.
	place := click isNil ifTrue: [Sensor buttonEdgePoint] ifFalse: [click key].
	(place notNil and: [clippingRectangle containsPoint: place])
		ifFalse: [place := Sensor cursorPoint].
	startBlock := stopBlock := pivotBlock := self characterBlockAtPoint: place.
	self displayCaretForBlock: pivotBlock.
	showingCaret := true.
	okToScroll := true.
	scrollDelay := Delay forMilliseconds: 250. "For Dorados"
	[Sensor redButtonPressed] whileTrue: [
		pt := Sensor cursorPoint.
		(okToScroll
		 and: [(dy := self dyForPoint: pt) ~= 0]) ifTrue: [
			[okToScroll := false. scrollDelay wait. okToScroll := true]
				forkAt: Processor userInterruptPriority.
			showingCaret
				ifTrue: [
					self displayCaretForBlock: pivotBlock.
					showingCaret := false]
				ifFalse: [self reverseFrom: startBlock to: pivotBlock].
			self scrollBy: dy.
			pt := dy < 0
				ifTrue: [clippingRectangle topLeft]
				ifFalse: [clippingRectangle bottomRight].
			pivotBlock := self characterBlockForIndex: pivotBlock stringIndex.
			startBlock := pivotBlock ].
		stopBlock := self characterBlockAtPoint: pt.
		stopBlock = startBlock ifFalse: [
			showingCaret ifTrue: [
				self displayCaretForBlock: pivotBlock. showingCaret := false].
			self reverseFrom: startBlock to: stopBlock.
			startBlock := stopBlock].
		mark := Sensor yieldUntilInputSince: mark].
	place := Sensor buttonEdgePoint.
	(place notNil and: [clippingRectangle containsPoint: place]) ifTrue: [
		stopBlock := self characterBlockAtPoint: place.
		stopBlock = startBlock ifFalse: [
			showingCaret ifTrue: [
				self displayCaretForBlock: pivotBlock. showingCaret := false].
			self reverseFrom: startBlock to: stopBlock.
			startBlock := stopBlock]].
	(showingCaret not and: [pivotBlock = stopBlock])
		ifTrue: [self displayCaretForBlock: pivotBlock].
	scrollDelay disable.
	(previousStartBlock = previousStopBlock and:
		[pivotBlock = stopBlock and: [stopBlock = previousStopBlock]])
		ifTrue:  "select a word or bracketed range"
			[word := self selectWord: pivotBlock stringIndex.
			word first = word last ifFalse:
				[self displayCaretForBlock: pivotBlock.
				pivotBlock := self characterBlockForIndex: word first.
				stopBlock := self characterBlockForIndex: word last.
				self reverseFrom: pivotBlock to: stopBlock]].
	stopBlock < pivotBlock
		ifTrue: [^Array with: stopBlock with: pivotBlock]
		ifFalse: [^Array with: pivotBlock with: stopBlock]
]
