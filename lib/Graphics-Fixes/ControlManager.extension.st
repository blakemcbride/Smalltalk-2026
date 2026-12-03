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

And the desktop's process stops where nobody can ever be at the run
(Bugs10 SIDE-120).  The desktop's loops -- searchForActiveController's,
and Controller>>controlLoop's while a window holds control -- run until a
person does something, a pass and a yield at a time, and under -serve
nobody ever does: an image saved from a running desktop brings the
desktop's process with it, and a -serve of it resumed that process into
its loop, as a bootstrapped desktop image's own start-up loop is resumed
there too, and it went on round the loop with nobody at it on one worker
for as long as the server ran.  SIDE-117 stopped it taking itself for a
desktop, but not the loop: a desktop image served alone held a core at
full speed (3.99 s of processor in 4 s of a server that served nothing),
and on one worker nothing below the desktop's priority ever ran.  Each
pass of either loop asks suspendWhileNobodyCanBeHere first, which with
InputSensor>>canHaveUser's no suspends the desktop's process where it
stands, before its yield; the run then gives the worker to everything
else, or, with nothing else to run, stops, as a server whose every
process waits does.  Suspended and not ended, and recorded as the
desktop's as before, because the image can still be saved from that run
-- by a request, say -- and the run that resumes it under -run is one a
person is at: SystemDictionary>>snapshotAs:thenQuit: asks
wakeDesktopSuspendedBeforeResume there, and the desktop goes on where it
stopped.  Only the desktop's process is suspended; anything else that
runs a controller's loop with nobody there runs it as before.

And where somebody can be at the run, the loops wait for the person (Bugs10
SIDE-121).  They went round a pass and a yield at a time whether anything
had happened or not, so an idle desktop under -run held a core at full
speed for as long as its window was up: 3.98 s of processor in 4 s with
the pointer on the bare desktop, and the same with it resting in a
workspace, where Controller>>controlLoop goes round instead.  What a pass
asks about changes only with input -- every button, key and move a word
the input process takes -- or by another process, which changes and draws
the windows itself.  So a pass notes Sensor inputMark as it begins, and a
pass of the search that finds nobody wanting control, like every pass of
a controller's loop, ends with Sensor waitForInputSince: the mark: round
again at once if a word was taken since, and otherwise a wait for the
next word, or for a frame, which bounds how late a pass sees what no word
announces (InputSensor's comment, and EdgeInputState's, have the rest).
The first pass of a loop never waits, so a controller given control runs
at once, and a window and the pane under it take control in the instant
the word that sends them there is taken.  The VM says where the loops may
wait: under -run, unless the run is timed in bytecodes, by a bytecode
limit, -wiggle or an -inject script still to post, whose slices a waiting
desktop would stretch to seconds; everywhere else they go round as
before.  An idle desktop goes round some sixty times a second, and took
0.16 s of processor in 13 s under SDL's dummy driver, the VM's own turns
of the window's pump included (src/sched/st_sched.c, IDLE_PUMP_WAIT_NS).
"
Extension { #name : 'ControlManager' }

{ #category : '*Graphics-Fixes' }
ControlManager >> searchForActiveController [
	"Find a scheduled controller that wants control and give control to it.
	 If none wants control, then see if the System Menu has been
	 requested.

	 1983's, with a press that no controller wants marked taken (Bugs10
	 SIDE-55), and a click (Bugs10 SIDE-62); the comment above has both.
	 And each pass first suspends this process for as long as nobody can
	 be at the run (Bugs10 SIDE-120; suspendWhileNobodyCanBeHere): first
	 in the pass and not before the loop, because an image saved from a
	 running desktop resumes its desktop's process inside the loop.  And
	 a pass that finds no controller wanting control waits for the next
	 input word, or a frame, unless one was taken while it ran (Bugs10
	 SIDE-121; the comment above): the mark is taken after the yield and
	 before the first question, so that whatever the questions saw came
	 before it.

	 And while a question asked by another process is up -- a prompt or a
	 yes or no -- a pass stands aside until it is answered, after its
	 yield and before its first question (Bugs11 GUI-5 and GUI-7;
	 ModalInput's comment): a click made in one instant on the question's
	 yes was a click no scheduled controller wanted, and was marked taken
	 here before the question's switch saw it."

	| aController press mark |
	activeController := nil.
	activeControllerProcess := Processor activeProcess.
	[self suspendWhileNobodyCanBeHere.
	 Processor yield.
	 ModalInput waitWhileHeldElsewhere.
	 mark := Sensor inputMark.
	 press := Sensor controlPress.
	 aController := scheduledControllers
		detect: [:each | each isControlWanted and: [each ~~ screenController]]
		ifNone: [screenController isControlWanted
					ifTrue: [screenController]
					ifFalse: [nil]].
	 aController isNil ifTrue: [
		Sensor pressTaken: press.
		Sensor waitForInputSince: mark].
	 aController isNil]
		whileTrue.
	self activeController: aController.
	Processor terminateActive
]

{ #category : '*Graphics-Fixes' }
ControlManager >> scheduleActive: aController [
	"Make aController be scheduled as the active controller.  Presumably
	 the active scheduling process asked to schedule this controller and
	 that a new process associated this controller takes control.  So
	 this is the last act of the active scheduling process.

	 1983's, after asking whether there is a desktop to take the window
	 (Bugs10 SIDE-109; StandardSystemController's comment in this
	 package): with none, the window went to nobody and the process that
	 opened it was ended here, with no answer, no error and no word.  It
	 raises instead, and the process is not ended."

	self canOpenUserInterface ifFalse: [^aController signalNoDesktop].
	Cursor normal show.
	self scheduleActiveNoTerminate: aController.
	Processor terminateActive
]

{ #category : '*Graphics-Fixes' }
ControlManager >> scheduleActiveNoTerminate: aController [
	"Make aController be the active controller.  Presumably the process
	 that requested the new active controller wants to keep control to do
	 more activites before the new controller can take control.
	 Therefore, do not terminate the currently active process.

	 1983's, after asking whether there is a desktop to take the window
	 (Bugs10 SIDE-109; StandardSystemController's comment in this
	 package): with none, the window was scheduled for a desktop that
	 never asks it anything, and kept there.

	 And a process other than the desktop's, which draws the window itself
	 (scheduled:from:), schedules it and draws it holding the windows' lock
	 (Bugs11 GUI-4; LibraryLocks' comment): notifiers opened by several
	 processes at once were scheduled in one order and drawn in another,
	 and drawn into each other, so the one a click went to was not always
	 the one on top.  The desktop's own process hands the window to a new
	 process of its loop, which draws it as it takes control, and takes no
	 lock."

	| me |
	self canOpenUserInterface ifFalse: [^aController signalNoDesktop].
	me := Processor activeProcess.
	activeControllerProcess == me
		ifTrue: [
			self schedulePassive: aController.
			self scheduled: aController from: me]
		ifFalse: [
			LibraryLocks holdingWindows: [
				self schedulePassive: aController.
				self scheduled: aController from: me]]
]

{ #category : '*Graphics-Fixes' }
ControlManager >> suspendWhileNobodyCanBeHere [
	"Suspend the desktop's process -- the one running this, recorded as
	 activeControllerProcess -- for as long as nobody can ever be at this
	 run, and answer when it is resumed in a run somebody can be at.  Asked
	 at the top of each pass of the desktop's two loops,
	 searchForActiveController's and Controller>>controlLoop's, which went
	 round with nobody at them, a pass and a yield at a time, for the life
	 of a -serve (Bugs10 SIDE-120; the comment above).

	 InputSensor>>canHaveUser is the VM's word for the run, and the run
	 does not change its mind: a resume within it suspends again.  The
	 process that resumes this one is the one that resumes an image saved
	 while it waited, in a run with a person at it
	 (wakeDesktopSuspendedBeforeResume).  Any other process asking -- one
	 running a controller's loop of its own -- is not the desktop's and
	 goes on.  canHaveUser first, which -run's every pass answers yes to
	 at once."

	[Sensor canHaveUser or: [activeControllerProcess ~~ Processor activeProcess]]
		whileFalse: [Processor activeProcess suspend]
]

{ #category : '*Graphics-Fixes' }
ControlManager >> wakeDesktopSuspendedBeforeResume [
	"Resume the desktop's process if it was suspended for want of a
	 person in the run that wrote this image and somebody can be at this
	 one (Bugs10 SIDE-120; suspendWhileNobodyCanBeHere).  Sent by
	 SystemDictionary>>snapshotAs:thenQuit: in the run that resumed the
	 image, before the process that saved it goes on.

	 An image a -serve saves -- from a request, while the desktop's process
	 waits -- is still a desktop image, and under -run its desktop has to
	 come up: nothing else there would ever resume it.  Only a process
	 that stands in suspendWhileNobodyCanBeHere and is on no list is
	 resumed, so a desktop that was running when the image was written,
	 or one a notifier holds, is left as it is; and under -serve, where
	 nobody can be at the run either, the desktop stays where it is."

	| process context |
	Sensor canHaveUser ifFalse: [^self].
	process := activeControllerProcess.
	process isNil ifTrue: [^self].
	context := process suspendedContext.
	(context notNil
		and: [process suspendingList isNil
		and: [context method == (ControlManager compiledMethodAt: #suspendWhileNobodyCanBeHere)]])
			ifTrue: [process resume]
]
