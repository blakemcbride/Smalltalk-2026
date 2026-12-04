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

And a window closed by a process other than the desktop's is not asked
about, nor drawn, by a walk of the scheduled controllers that is going on
as it closes (Bugs10 SIDE-93).  1983 closed a window from the desktop's
own process, between two of its searches.  Here any process may: a do-it
forked at a higher priority, a background job closing its progress
window, a notifier's process handing the desktop back and then closing
the notifier, on another worker.  The desktop's search walks the
collection it read as it began (lib/Concurrency's ControlManager comment,
Bugs10 SIDE-86), so the window closed during the walk is asked once more
whether it wants control, and after its release its view is nil: a probe
that closed 120 windows from a process at user-interrupt priority, one
every three milliseconds, while the desktop searched, had the desktop's
own process fail with `containsPoint:' sent to nil.  And 1983 released a
window before it unscheduled it, so a walk begun between the two met the
released controller in the collection itself, a reader of
`ScheduledControllers scheduledControllers' included.  Each close now
unschedules the window before it releases it -- closeAndUnschedule,
closeAndUnscheduleNoErase and controlTerminate -- so a walk begun once the
release has begun does not meet it; a closed window answers false to
isControlWanted, its status being set to #closed before anything else;
and a released controller answers false too (Controller>>viewHasCursor,
which reads the view once), for a walk that read the window before any
of it.  ControlManager>>restore skips one the same way.

What is not done: the desktop's search can still hand control to a
window that another process closes between the search's choice and the
new controller's first look at its view -- a few sends, against the walk
of every window each time round.  Closing a window from outside the
desktop's process and the desktop giving that window control are not
kept apart; a lock would have the desktop wait on every close.

And a window is not opened where there is no desktop to open it on
(Bugs10 SIDE-109 and SIDE-110).  Every way of opening a window comes to
one of the four opens below, and two of them end in ControlManager>>
scheduleActive:, whose last act is `Processor terminateActive': 1983's
desktop opened a window from its own process, which handed the screen
to the window's new process and ended.  With no desktop -- a bootstrap,
an -eval, a -serve worker, where no process runs ScheduledControllers'
loop (Object>>canOpenUserInterface) -- the window was handed to nobody
and the process that opened it was ended with no answer, no error and
no word: under -eval `every process is blocked', and under -serve the
request was never answered.  open and openNoTerminate ask the person to
frame the window first (StandardSystemView>>getFrame), whose Sensor
waitNoButton raises with no desktop; a process that goes on from an
unhandled error -- the one -eval runs its expression in, which answers
nil to the failed send and carries on -- then waited in getFrame's own
loop for a red button nothing can press, until -eval's 200,000,000
bytecodes ran out: `StringHolderView open: StringHolder new label: 'x''
took sixteen seconds to fail.  And the two that do not terminate
scheduled the window for a desktop that never asks it anything, one
more controller kept in ScheduledControllers for every window opened.

So each of the four asks first whether there is a desktop, and with
none raises an Error saying there is no desktop to open the window on
(Controller>>signalNoDesktop) before it frames, draws or schedules
anything; ControlManager>>scheduleActive: and scheduleActiveNoTerminate:
ask too, for a controller handed to them by anything else, and getFrame
raises in place of its loops.  An Error and not a Warning, as Sensor
waitButton, Rectangle fromUser and a BitEditor's opening raise one and
not as confirm: asks (InputSensor's comment in this package): an open
has no answer a handler could resume it with, and what follows an open
in 1983's desktop process never ran.  A process that does not handle
it is not ended by it either: the error is reported and the process
goes on, or ends, as for any other error nobody handled (Error>>
unhandledErrorDefaultAction).  Where there is a desktop nothing here
changes.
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
	 above), and put down by a click as by a press (Bugs10 SIDE-64).

	 And the input is held while the window follows the pointer (Bugs11
	 SIDE-10; ModalInput's comment), so that a question a process beside the
	 desktop asks meanwhile waits until the window is put down, rather than
	 reading the click that puts it down beside this loop."

	| form place start click |
	ModalInput holdWhile: [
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
		view displayEmphasized]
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

{ #category : '*Graphics-Fixes' }
StandardSystemController >> isControlWanted [
	"Answer whether the receiver's window wants control: not once it has
	 been closed, and otherwise when the place a press is decided by is
	 inside its view.

	 Controller's, answering false for a window that is closed (Bugs10
	 SIDE-93; the comment above).  close, closeAndUnschedule and
	 closeAndUnscheduleNoErase set the status before they erase,
	 unschedule or release anything, so a walk that read the window
	 before another process closed it does not give it control."

	status == #closed ifTrue: [^false].
	^super isControlWanted
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> controlTerminate [
	"Give up control: unschedule and release a window that has been
	 closed, put one sent under below the others, and draw the window
	 without emphasis otherwise.

	 1983's, unscheduling a closed window before releasing it rather than
	 after (Bugs10 SIDE-93; the comment above), and reading the view once."

	| v |
	status == #closed ifTrue: [
		ScheduledControllers unschedule: self.
		v := view.
		v ~~ nil ifTrue: [v release].
		^self].
	status == #inactive ifTrue: [
		view deEmphasize.
		ScheduledControllers pullBottomToTop.
		^self].
	view deEmphasize
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> closeAndUnschedule [
	"Erase the receiver's view and remove it from the collection of
	 scheduled controllers, and release it.

	 1983's, unscheduling before releasing rather than after (Bugs10
	 SIDE-93; the comment above)."

	status := #closed.
	view erase.
	ScheduledControllers unschedule: self.
	view release
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> closeAndUnscheduleNoErase [
	"Remove the receiver from the collection of scheduled controllers and
	 release its view, setting its status to closed but not erasing it.

	 1983's, unscheduling before releasing rather than after (Bugs10
	 SIDE-93; the comment above)."

	status := #closed.
	ScheduledControllers unschedule: self.
	view release
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> open [
	"Create an area on the screen in which the receiver's scheduled
	 controller can be displayed.  Make it the active controller.

	 1983's, after asking whether there is a desktop to open it on (Bugs10
	 SIDE-109 and SIDE-110; the comment above): with none, the person was
	 asked to frame it, which nobody can, and then it was handed to nobody
	 and the process that opened it ended."

	self canOpenUserInterface ifFalse: [^self signalNoDesktop].
	view resize.
	status := #open.
	ScheduledControllers scheduleActive: self
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> openDisplayAt: aPoint [
	"Create an area with origin aPoint in which the receiver's scheduled
	 view can be displayed.  If necessary, translate so the view is
	 completely on the screen.  Make it the active view.

	 1983's, after asking whether there is a desktop to open it on (Bugs10
	 SIDE-109; the comment above): with none, it was handed to nobody and
	 the process that opened it ended."

	self canOpenUserInterface ifFalse: [^self signalNoDesktop].
	view align: view viewport center with: aPoint.
	view translateBy:
		(view displayBox amountToTranslateWithin: Display boundingBox).
	status := #open.
	ScheduledControllers scheduleActive: self
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> openNoTerminate [
	"Create an area in which the receiver's scheduled view can be
	 displayed.  Make it the active view.  Do not terminate the currently
	 active process.

	 1983's, after asking whether there is a desktop to open it on (Bugs10
	 SIDE-109 and SIDE-110; the comment above): with none, the person was
	 asked to frame it, which nobody can, and then it was scheduled for a
	 desktop that never asks it anything."

	self canOpenUserInterface ifFalse: [^self signalNoDesktop].
	view resize.
	status := #open.
	ScheduledControllers scheduleActiveNoTerminate: self
]

{ #category : '*Graphics-Fixes' }
StandardSystemController >> openNoTerminateDisplayAt: aPoint [
	"Create an area with origin aPoint in which the receiver's scheduled
	 view can be displayed.  Make it the active view.  Do not terminate the
	 currently active process.

	 1983's, after asking whether there is a desktop to open it on (Bugs10
	 SIDE-109; the comment above): with none, it was scheduled for a
	 desktop that never asks it anything."

	self canOpenUserInterface ifFalse: [^self signalNoDesktop].
	view resizeMinimumCenteredAt: aPoint.
	status := #open.
	ScheduledControllers scheduleActiveNoTerminate: self
]
