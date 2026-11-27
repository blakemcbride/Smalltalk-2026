"
Proceeding a process that is not the desktop's (Bugs10 GUI-6).

1983's proceed assumes the process being resumed is the one that was running
the desktop: an error or a halt could only happen in the user-interface
process, the notifier ran in a new one, and resumeProcess handed the desktop
back to the old process and ended the new.  Here a notifier is opened as
often from a process of some other priority or worker -- every halt,
notify: and unhandled resumable error in a forked block, a Delay-driven job,
a server's handler in the desktop's image -- and resumeProcess did the same
for it: it made the forked process the desktop's, resumed it, and ended the
process that was running the desktop.  The forked process went on with its
own work and finished, nothing called searchForActiveController again, and
nothing read the mouse or the keyboard from then on; the interrupt key then
interrupted the finished process and stacked up notifiers about nil.  The
debugger's proceed, restart and correct: come through the same method.

So the handle records which of the two it is, and only the desktop's own
process is given the desktop back.  1983 recorded the controller that was
active when the process was the desktop's and nil otherwise, which cannot
tell a forked process from the desktop's process caught with no controller
active -- the idle desktop, in searchForActiveController, which is where the
interrupt key most often finds it.  The controller slot says that too now:
#none for the desktop's process with no controller active.  Only
resumeProcess reads the slot.
"
Extension { #name : 'ProcessHandle' }

{ #category : '*Kernel-Methods-Fixes' }
ProcessHandle class >> on: aProcess at: aContext interrupted: aBoolean [
	"1983's, with the desktop's own process caught with no active controller
	 recorded as #none rather than as nil, which means a process that was not
	 the desktop's (Bugs10 GUI-6; see the head of this file)."
	| aController |
	aController := ScheduledControllers activeControllerProcess == aProcess
		ifTrue: [ScheduledControllers activeController ifNil: [#none]]
		ifFalse: [nil].
	^self new
		process: aProcess
		controller: aController
		interrupted: aBoolean
		resumeContext: aContext
]

{ #category : '*Kernel-Methods-Fixes' }
ProcessHandle >> resumeProcess [
	"Let the process go on from resumeContext and close the window that was
	 showing it.

	 The desktop's own process is given the desktop back and the process
	 running this window ends, as in 1983.  Any other process is resumed
	 where it was, and the process running this window stays the desktop's:
	 the window is closed and it goes back to finding the controller that
	 wants control (Bugs10 GUI-6; see the head of this file)."
	| aScheduledController resumed |
	aScheduledController := ScheduledControllers activeController.
	aScheduledController view erase.
	process suspendedContext method == (Process compiledMethodAt: #terminate)
		ifFalse:
			[resumeContext == process suspendedContext ifFalse:
				[process popTo: resumeContext].
			 controller isNil
				ifTrue: [resumed := process]
				ifFalse:
					[ScheduledControllers
						activeControllerNoTerminate: (controller == #none ifFalse: [controller])
						andProcess: process]].
	"if old process was terminated, just terminate current one"
	controller isNil
		ifTrue:
			[self release.
			 aScheduledController closeAndUnscheduleNoErase.
			 resumed isNil ifFalse: [resumed resume].
			 ScheduledControllers searchForActiveController]
		ifFalse:
			[self release.  "must precede close because it tries to terminate"
			 aScheduledController closeAndUnscheduleNoErase.
			 Processor terminateActive]
]
