"
The interrupt key, never stopping the desktop's process inside a lock (Bugs10
GUI-8; see UserInterrupt).
"
Extension { #name : 'ControlManager' }

{ #category : '*Concurrency' }
ControlManager >> interruptName: title [
	"Stop the active scheduling process in a notifier labelled title, as
	 1983's did -- the interrupt key, and Smalltalk's low-space warning --
	 but where the process stands between two bytecodes and outside every
	 critical: section, so that the notifier and the debugger after it hold
	 no lock the rest of the desktop needs (Bugs10 GUI-8).

	 The process is handed a UserInterrupt with signalException:, and
	 opens the notifier on itself.  Running inside a section, it finishes
	 the section first, for as long as a DeferredStop's grace allows; a
	 loop that stays inside a lock longer than that is stopped inside it
	 all the same.  Waiting on a Semaphore, it is taken out of the wait,
	 shows the notifier, and goes back into the wait if proceed lets it go
	 on.  1983's interrupt took it off the Semaphore for good, so proceed
	 let it past a wait nothing had signalled.

	 A process that has suspended itself, or one that has never run, is
	 not running anything.  A frame spliced onto it would wait for a resume
	 that may never come, and the person pressing the key would see
	 nothing.  So it is stopped from outside and shown as 1983 showed it
	 (interruptSuspendedName:).  The stop that asks where it is lets it go
	 again as it found it.

	 Sent by the process itself, it raises the interrupt in itself.
	 1983's suspended itself before it had opened anything, and nothing
	 was left that could resume it."
	| process where |
	process := activeControllerProcess.
	process isNil ifTrue: [^nil].
	process == Processor activeProcess ifTrue: [
		^(UserInterrupt new messageText: title) signal].
	where := process stopTakingFromSemaphore: false thenDo: [:at |
		process restoreStoppedAt: at].
	where = 0 ifTrue: [^self interruptSuspendedName: title].
	process signalException: (UserInterrupt new messageText: title)
]

{ #category : '*Concurrency' }
ControlManager >> interruptSuspendedName: title [
	"1983's interruptName:, for an active scheduling process that is
	 suspended and so not running anything (see interruptName:): open a
	 notifier on it from outside and make the notifier the active
	 controller."
	| newActiveController |
	activeControllerProcess suspendedContext isNil ifTrue: [^nil].
	newActiveController :=
		(NotifierView openInterrupt: title onProcess: activeControllerProcess) controller.
	activeController ~~ nil ifTrue: [activeController controlTerminate].
	newActiveController centerCursorInView.
	self activeController: newActiveController
]
