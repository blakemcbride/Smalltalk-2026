"
A press no window wants is not kept for a window to come (Bugs10 SIDE-55;
Controller's comment in this package has the fault and the fix).

The controllers ask about the place of a press until one has taken it,
and searchForActiveController asks every scheduled controller whether it
wants control.  A red or blue press on the bare desktop is wanted by none
of them -- the screen's controller takes only yellow -- so no controller
would ever take it, and the place of the press would answer for the held
button until it came up: a hand that pressed on the desktop and dragged
into a window would find the window deaf to the button it holds, where
1983 gave the window the held button as a press of its own.  So a search
that finds nobody wanting a press marks it taken, as a controller does
once it has had a pass with one, and goes on asking about the pointer as
it is, as 1983's did.  The Concurrency package extends this class too,
with the interrupt key; this does not touch it.

A click no controller has taken is asked about and marked the same way
(Bugs10 SIDE-62; InputSensor's comment in this package): the window where
it went down is given control for it, and one on the bare desktop is
dropped rather than kept for a window opened over the place later, which
took it then -- a bit editor opened there after the click, with the
pointer moved into it, painted the cell under the old click.
"
Extension { #name : 'ControlManager' }

{ #category : '*Graphics-Fixes' }
ControlManager >> searchForActiveController [
	"Find a scheduled controller that wants control and give control to it.
	 If none wants control, then see if the System Menu has been
	 requested.

	 1983's, with a press that no controller wants marked taken (Bugs10
	 SIDE-55), and a click (Bugs10 SIDE-62); the comment above has both."

	| aController press |
	activeController := nil.
	activeControllerProcess := Processor activeProcess.
	[Processor yield.
	 press := Sensor controlPress.
	 aController := scheduledControllers
		detect: [:each | each isControlWanted and: [each ~~ screenController]]
		ifNone: [screenController isControlWanted
					ifTrue: [screenController]
					ifFalse: [nil]].
	 aController isNil ifTrue: [Sensor pressTaken: press].
	 aController isNil]
		whileTrue.
	self activeController: aController.
	Processor terminateActive
]
