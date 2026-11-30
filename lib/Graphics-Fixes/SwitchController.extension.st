"
A switch fires for a click, as for a press and a release of red on it
(Bugs10 SIDE-62; InputSensor's comment in this package has the fault).

1983's isControlWanted takes control only while it sees red held, and its
control loop runs only while a button is, so a click -- a press of red
and its release in one instant, which nothing sees held -- never reached
a switch at all: a probe that clicked so on a switch in a window not in
control left it off.  isControlWanted takes control for a click in the
view too, asked where it went down as a press is (InputSensor>>
controlPoint), and the loop, seeing no button held, ends at once, which
is a press let go; controlTerminate then fires the switch if the click
is in the view, as 1983's fires it if the pointer is when the button
comes up.  The click is marked taken there, before the switch's message
is sent, so that no later pass -- of the view that handed control down,
which may have begun before the click came -- gives the switch control
for it again and fires it twice.  A press held on the switch and let go
before the loop has had a pass with it is a click too, the same object,
so it is marked and fires once, as before.
"
Extension { #name : 'SwitchController' }

{ #category : '*Graphics-Fixes' }
SwitchController >> controlTerminate [
	"Put the switch's indicator back and, if the button came up in the
	 view, send the switch's message.

	 1983's, with a click in the view marked taken before the message is
	 sent (Bugs10 SIDE-62; the comment above)."

	| click |
	click := sensor pendingClick.
	view indicatorReverse.
	self viewHasCursor ifTrue: [
		sensor pressTaken: click.
		self sendMessage]
]

{ #category : '*Graphics-Fixes' }
SwitchController >> isControlWanted [
	"Answer whether the receiver takes control: while the place a press is
	 decided by is in the view and red is held there, or a click no
	 controller has taken went down there; show the receiver's cursor while
	 that place is in the view.

	 1983's, with the click (Bugs10 SIDE-62; the comment above)."

	self viewHasCursor ifTrue: [cursor == nil ifFalse: [cursor show]].
	^self viewHasCursor & (sensor redButtonPressed | sensor pendingClick notNil)
]
