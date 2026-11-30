"
A window that is moved is put down where the click that drops it went
down, not where the pointer was when the image came to look (Bugs10
SIDE-50).

1983's move has the window's label follow the pointer while no button is
pressed and then aligns the label with `sensor cursorPoint', which reads
the pointer live, through primitive 90, after the loop has seen the press
as the input process took it from the queue.  A press with a move after
it in one instant -- a hand that clicks and moves on before the image has
looked, or a script that posts both at once -- is taken in whole before
the loop looks again, so the window was put down where the hand had moved
to: a probe that clicked at 640@420 and jumped to 1000@700 in the same
instant put the label at 1000@700.  The window is aligned with the place
the input stream gives for the press instead (InputSensor>>
buttonEdgePoint; EdgeInputState's class comment says how it is known),
read where 1983 read the cursor, after `showWhile:' has put the cursor
back, so that the cursor's offset is the same one.

A window keeps control while a button is down only where the press now
pending was made, not where the pointer has gone (Bugs10 SIDE-55;
Controller's comment in this package has the fault and the fix).
isControlActive is the only question of this class that reads the
pointer; isControlWanted is Controller's, which asks viewHasCursor.

And a window gives up control for a click outside its view as for a
press there (Bugs10 SIDE-62; InputSensor's comment in this package).
1983's keeps control for as long as no button is held, whatever happens
elsewhere, and a click -- a press of red and its release in one instant,
which nothing sees held -- holds none, so a quick click on another window
gave that window nothing: a probe that clicked so on a word of window B's
text with window A in control left A on top and B's text untouched.  A
click not yet taken counts as a button held here, at its place, so the
dispatch gives the window where it went down control, and that window
hands it to its pane (MouseMenuController>>controlActivity).

And a window that is moved is put down by a click as by a press (Bugs10
SIDE-64; InputSensor's comment in this package).  move's loop follows
the pointer while no button is held, and a click -- a press and its
release in one instant -- holds none when it looks, so a window put down
with one went on following the pointer until a press was made slowly: a
probe that moved a window through its menu and clicked so at 640@420
left it following the pointer for good.  The loop ends for a click made
since it began, the window goes down where the click went down, and the
click is taken there so that nothing acts on it again.  It is a click
made since, whether or not a controller has taken it, as for every modal
wait (Bugs10 SIDE-69; InputSensor's comment in this package).
"
Extension { #name : 'StandardSystemController' }

{ #category : '*Graphics-Fixes' }
StandardSystemController >> isControlActive [
	"Answer whether the receiver keeps control: while it is active and no
	 button is down, and no click is waiting, outside its view.

	 1983's, but a button that is down is placed by controlPoint, where it
	 went down while no controller has taken the press, rather than by the
	 pointer as it is (Bugs10 SIDE-55; Controller's comment), and a click
	 no controller has taken counts as a button down at its place (Bugs10
	 SIDE-62; the comment above), the click of any button (Bugs10
	 SIDE-67)."

	^status == #active
		and: [(sensor anyButtonPressed or: [(sensor pendingClick: #anyButton) notNil])
				ifTrue: [view containsPoint: sensor controlPoint]
				ifFalse: [true]]
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> move [
	"Ask the user to designate a new origin position for the receiver's
	 view: the view follows the pointer, and is put down where a button is
	 pressed.

	 1983's, but aligned with the place of the press rather than the
	 pointer as it is once the press has been seen (see the comment
	 above), and put down by a click as by a press (Bugs10 SIDE-64)."

	| form place start click |
	Sensor cursorPoint: view labelDisplayBox origin.
	view deEmphasize.
	form := Form fromDisplay: (view labelDisplayBox).
	view erase.
	start := sensor lastClick: #anyButton.
	Cursor origin showWhile:
		[form follow: [Sensor cursorPoint] while: [Sensor noButtonPressed
			and: [(click := sensor newClick: #anyButton since: start) isNil]]].
	click isNil
		ifTrue: [place := sensor buttonEdgePoint]
		ifFalse: [
			sensor pressTaken: click.
			place := click key copy].
	view align: view labelDisplayBox origin
		with: (place isNil ifTrue: [sensor cursorPoint] ifFalse: [place]).
	view displayEmphasized
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> isClosed [
	"Answer whether the receiver's window has been closed: close and
	 closeAndUnschedule set it so before they erase the window, and the
	 view is released after.

	 New (Bugs10 SIDE-85), for TextCollectorView>>update:, which a
	 process writing to the Transcript sends and which must not draw into
	 a window the desktop has closed and not yet released."

	^status == #closed
]
