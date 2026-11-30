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
"
Extension { #name : 'DisplayText' }

{ #category : '*Graphics-Fixes' }
DisplayText class >> example [
	"Continually prints two lines of text wherever you point with the
	 cursor.  Terminate by pressing any mouse button.

	 1983's, raising with no desktop, handing the finalization process's
	 work on and yielding each time round (Bugs10 SIDE-111; the comment
	 above)."

	| t |
	self canOpenUserInterface ifFalse: [
		^Error new signal:
			'no display: DisplayText example would run forever, waiting for a button nothing can press'].
	Finalizer handOverBeforeWaiting.
	t := 'this is a line of characters and
this is the second line.' asDisplayText.
	[Sensor anyButtonPressed]
		whileFalse:
			[t displayOn: Display at: Sensor cursorPoint.
			 Processor yield]

	"DisplayText example."
]
