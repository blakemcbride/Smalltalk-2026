"
DisplayText class>>example, which ran until a mouse button went down,
when there is nobody to press one (Bugs10 SIDE-111).

1983's prints its two lines wherever the cursor points until any button
is pressed, and with no desktop -- a bootstrap, an -eval, a -serve
worker -- nothing can press one: `st2026 -serve img 'DisplayText
example'' held its worker for as long as the server ran, and under -eval
it ran out the 200,000,000 bytecodes.  Its loop is a bare backward jump,
so where there is a desktop it held its worker from every other process
at its priority for as long as it ran -- on one worker a counter beside
it never ran.  It asks first whether there is a desktop and with none
raises an Error, as Sensor waitButton and Rectangle fromUser do
(InputSensor's comment in this package), hands the finalization
process's work on as every wait for the person does (Bugs10 SIDE-104),
and yields each time round.  Form class>>exampleMagnify and
exampleShrink, the same loop, are restated beside Form's other repairs.

And a click ends it as a press does (Bugs10 SIDE-116).  It ended only for
a button seen held when it looked, and a click -- a press and its release
in one instant -- is taken in whole by the input process between two
looks, so nothing saw it held and the example ran on until a press made
slowly: the fault SIDE-64 mended in every other wait for a button.  It
notes the click last made as it begins (Sensor lastClick:) and ends for a
click of any button made since, taken by a controller or not (newClick:
since:, SIDE-69), and takes it, as Sensor waitButton does; Form's comment
in this package has the probe.
"
Extension { #name : 'DisplayText' }

{ #category : '*Graphics-Fixes' }
DisplayText class >> example [
	"Continually prints two lines of text wherever you point with the
	 cursor.  Terminate by pressing any mouse button.

	 1983's, raising with no desktop, handing the finalization process's
	 work on and yielding each time round (Bugs10 SIDE-111; the comment
	 above), and ending for a click of any button made since it began as
	 for a press, taking it (Bugs10 SIDE-116; the comment above).  Each
	 time round waits for the next input word, or a frame, before it
	 yields (Bugs10 SIDE-123; InputSensor's comment in this package)."

	| t start click mark |
	self canOpenUserInterface ifFalse: [
		^Error new signal:
			'no display: DisplayText example would run forever, waiting for a button nothing can press'].
	Finalizer handOverBeforeWaiting.
	t := 'this is a line of characters and
this is the second line.' asDisplayText.
	start := Sensor lastClick: #anyButton.
	[Sensor anyButtonPressed
		or: [(click := Sensor newClick: #anyButton since: start) notNil]]
			whileFalse:
				[t displayOn: Display at: Sensor cursorPoint.
				 mark := Sensor yieldUntilInputSince: mark].
	Sensor pressTaken: click

	"DisplayText example."
]
