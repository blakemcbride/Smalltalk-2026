"
BitEditor class>>locateMagnifiedView:scale:, which lets go of the click
that places the editor before the editor starts.
"
Extension { #name : 'BitEditor' }

{ #category : '*Graphics-Fixes' }
BitEditor class >> locateMagnifiedView: aForm scale: scaleFactor [
	"Answer a rectangle at the place where the scaled view of aForm is to be
	 displayed: the pointer's place when the red button goes down, the
	 magnified extent outlined under the pointer until then.

	 1983's answered on the PRESS and never waited for the release.
	 openOnForm: then builds the window and schedules it, the scheduler
	 centres the pointer in it (ControlManager>>scheduled:from:, which
	 really moves the pointer here), and the editor's controlActivity paints
	 the cell under the pointer for as long as red is down.  An ordinary
	 click lasts far longer than the window takes to build, so the click
	 that placed the editor was still held when it took control, and a black
	 cell appeared at the window's centre where the user never clicked --
	 and went into the Form at accept (Bugs08 GUI-15).  The release is
	 waited for here, so the placing click is over before the editor runs.

	 The wait is the loop beside it written the other way round rather than
	 Sensor waitNoButton, which asks first whether a desktop is driving the
	 screen: a press has just been read, so there is a mouse to let go of."

	| tempExtent tempRect |
	tempExtent := aForm extent * scaleFactor + (0 @ 50).
	tempRect := Sensor cursorPoint extent: tempExtent.
	[Sensor redButtonPressed] whileFalse: [
		Display reverse: tempRect.
		Display reverse: tempRect.
		tempRect := (Sensor cursorPoint grid: scaleFactor) extent: tempExtent].
	[Sensor anyButtonPressed] whileTrue: [Processor yield].
	^tempRect
]
