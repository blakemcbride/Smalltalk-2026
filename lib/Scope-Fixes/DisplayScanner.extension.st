"
The central display routine answers the last line it displayed through the
do: block's argument, named after a temporary: recompiled in the closures
dialect -- by an instance variable added to CharacterScanner, for one -- it
answered nil (Bugs10 COMP-1; see RunArray.extension.st).
"
Extension { #name : 'DisplayScanner' }

{ #category : '*Scope-Fixes' }
DisplayScanner >> displayLines: linesInterval in: aParagraph clippedBy: visibleRectangle [
	"The central display routine.  The call on the primitive (scanCharactersFrom:to:in:rightX:) will be interrupted according to the StopConditions array passed to the primitive at which time the code to handle the stopCondition is run and the call on the primitive continued until a stopCondition returns true which means the line has terminated.

	 1983's own, its do: block now writing lineIndex (Bugs10 COMP-1), and
	 one stray period after a comment dropped: it made an empty statement."

	| runLength done lineGrid lineIndex stopCondition displaying|

	self initializeFromParagraph: aParagraph clippedBy: visibleRectangle.
	rightMargin := aParagraph rightMarginForDisplay.
	lineGrid := textStyle lineGrid.
	"assume outputMedium Display"
	lineY := destY :=
					aParagraph topAtLineIndex: linesInterval first.
	displaying := self doesDisplaying.
	linesInterval do:
		[:each |
		lineIndex := each.
		runX := destX := leftMargin :=
			aParagraph leftMarginForDisplayForLine: lineIndex.
		line := aParagraph lineAt: lineIndex.
		text := aParagraph textAt: lineIndex.
		lastIndex := line first.
		self setStopConditions.	"also sets the font"
		destY := lineY + self fontAscentDelta.		"fontAscent delta"

		runLength := text runLengthFor: line first.
		(runStopIndex := lastIndex + (runLength - 1)) > line last
			ifTrue: [runStopIndex := line last].
		spaceCount := 0.
		done := false.
		[done]
			whileFalse:
				[stopCondition :=
								self scanCharactersFrom: lastIndex
									to: runStopIndex
									in: text string
									rightX: rightMargin
									stopConditions: stopConditions
									displaying: displaying.
				"see setStopConditions for stopping conditions for displaying."
				done := self perform: stopCondition].
			"Y origin upper left -- increases as moving down page."
					lineY := lineY + lineGrid].
		^lineIndex
]
