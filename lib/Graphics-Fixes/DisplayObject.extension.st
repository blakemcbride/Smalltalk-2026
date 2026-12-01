Extension { #name : 'DisplayObject' }

{ #category : '*Graphics-Fixes' }
DisplayObject >> follow: locationBlock while: durationBlock [
	"Move the receiver's image around on the Display, to each location
	 locationBlock supplies, restoring the background without flashing,
	 for as long as durationBlock answers true; then put the background
	 back.  See (or run) OpaqueForm example.

	 1983's, with a yield at the end of each pass (Bugs10 SIDE-112;
	 Controller's comment in this package).  StandardSystemController>>
	 move has a window's label follow the pointer with it until a button
	 goes down, and that wait for the person was a bare backward jump that
	 held the desktop's priority from every other process at it for as
	 long as the person took to put the window down."

	| location background |
	location := locationBlock value.
	background := self backgroundAt: location.
	self displayAt: location.
	[durationBlock value] whileTrue:
		[self moveTo: locationBlock value restoring: background.
		Processor yield].
	background display
]
