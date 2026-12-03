"
The interrupt key, never stopping the desktop's process inside a lock (Bugs10
GUI-8; see UserInterrupt).

The scheduled controllers, changed by copying (Bugs10 SIDE-86).  The
desktop's process walks scheduledControllers -- searchForActiveController
asks each controller in it whether it wants control, every time round its
loop, and restore redisplays them -- with nothing held, while any process
that opens a window adds to it: a notifier for an error in a forked
process, or `[BrowserView openOn: ...] fork', goes through
scheduleActive: to schedulePassive:, an addFirst:, and the interrupt key's
process promotes the notifier it opens, a remove: and an addFirst:.  The
walk and the change were on one OrderedCollection.  An addFirst: that
found no room at the front slid every element along its Array, under a
walk whose indices were fixed when it began, and the walk read the
emptied slots: `isControlWanted' sent to nil, in the desktop's own
process, so that its notifier took the screen.  A remove: closed up the
gap from the front and the walk asked the controller it had just asked
again; from the back it would ask none of the ones moved.  And two
processes adding at once on two workers each read the same first index
and stored into the same slot, one window lost from the schedule while
it stood on the screen.  1983's processes were never preempted by one of
their own priority, and nothing else changed the collection in a walk.

The collection a process walks is now never changed.  Every change --
promote:, pullBottomToTop, scheduleOnBottom:, schedulePassive: and
unschedule: -- is made on a copy, which takes the original's place by
compare-and-swap (changeScheduledControllers:), and one that finds another
process got there first makes its change again on a copy of what that
process put there.  A walk reads the variable once and goes on over the
collection it read, as 1983's methods already did, so every one of them
is left as it was: a window scheduled during a walk is seen the next time
round, and one unscheduled is asked once more.  That one can have been
released by then (Bugs10 SIDE-93): this comment said it could not, since
only the desktop's own process closed a window, and any process can --
a do-it forked at a higher priority closing windows had the desktop's
search send containsPoint: to the nil view of one it had read before
the close.  A closed window answers false to isControlWanted, a
released controller answers false too, a window is unscheduled before
it is released, and restore skips one released or closed (lib/
Graphics-Fixes' StandardSystemController comment).  A lock was the other way,
and was not taken: the desktop's search asks every controller each time
round a loop that runs between every two of its slices, and a lock there
would make the desktop wait on any process opening a notifier, and on
one that failed inside it.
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
	 was left that could resume it.

	 While a question -- a prompt, a yes or no -- that a process other
	 than the desktop's asked holds the mouse and the keyboard, the
	 process stopped is that one, the process the person is answering
	 (Bugs11 GUI-7; ModalInput's comment).  1983's question ran in the
	 desktop's process, so the key stopped the process running it; here
	 the desktop's process stands aside until the question is answered,
	 and a notifier opened on it would stand aside too, while a question
	 whose action never ends held the input for good.  One found
	 suspended -- by anything but a notifier, which gives the input back
	 first -- is answering nothing: the hold is taken from it and the key
	 goes to the desktop's process as before."
	| process where |
	process := ModalInput holder.
	process isNil ifTrue: [process := activeControllerProcess].
	process isNil ifTrue: [^nil].
	process == Processor activeProcess ifTrue: [
		^(UserInterrupt new messageText: title) signal].
	where := process stopTakingFromSemaphore: false thenDo: [:at |
		process restoreStoppedAt: at].
	where = 0 ifTrue: [
		process == activeControllerProcess ifTrue: [
			^self interruptSuspendedName: title].
		ModalInput giveBackFrom: process.
		^self interruptName: title].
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

{ #category : '*Concurrency' }
ControlManager >> changeScheduledControllers: aBlock [
	"Change the scheduled controllers, or their order, by evaluating aBlock
	 with a copy of the collection of them, and put the copy in the
	 collection's place; answer what aBlock answers.  When another process
	 has put a collection of its own there since the copy was made, the
	 change is made again on a copy of that one, so that neither is lost.
	 The collection a process is walking is never changed (Bugs10 SIDE-86;
	 the comment above).  aBlock may be evaluated more than once, and must
	 change nothing but the copy it is given; a ^ in it leaves the
	 collection as it is."

	| old new answer |
	[old := scheduledControllers.
	 new := old copy.
	 answer := aBlock value: new.
	 "1: scheduledControllers, in 1983's ControlManager."
	 self compareAndSwapSlot: 1 from: old to: new] whileFalse.
	^answer
]

{ #category : '*Concurrency' }
ControlManager >> promote: aController [
	"Make aController be the first scheduled controller in the ordered
	 collection.  1983's, made on a copy (Bugs10 SIDE-86)."

	self changeScheduledControllers: [:list |
		list remove: aController.
		list addFirst: aController]
]

{ #category : '*Concurrency' }
ControlManager >> pullBottomToTop [
	"Make the last scheduled view which wants control be the first one.
	 Used for implementing the message under to a scheduled controller.

	 1983's, made on a copy (Bugs10 SIDE-86).  The controller is chosen
	 from the collection as it stands, and is not moved when another
	 process has unscheduled it before the move."

	| found |
	found := scheduledControllers reverse
		detect: [:controller |
			controller isControlWanted and: [controller ~~ screenController]]
		ifNone: [^self].
	^self changeScheduledControllers: [:list |
		list remove: found ifAbsent: [^self].
		list addFirst: found]
]

{ #category : '*Concurrency' }
ControlManager >> scheduleOnBottom: aController [
	"Make aController be scheduled as a scheduled controller, but not the
	 active one.  Put it at the end of the ordered collection of
	 controllers.  1983's, made on a copy (Bugs10 SIDE-86)."

	self changeScheduledControllers: [:list | list addLast: aController]
]

{ #category : '*Concurrency' }
ControlManager >> schedulePassive: aController [
	"Make aController be scheduled as a scheduled controller, but not the
	 active one.  Put it at the beginning of the ordered collection of
	 controllers.  1983's, made on a copy (Bugs10 SIDE-86)."

	self changeScheduledControllers: [:list | list addFirst: aController]
]

{ #category : '*Concurrency' }
ControlManager >> unschedule: aController [
	"Remove the view, aController, from the collection of scheduled
	 controllers.  1983's, made on a copy (Bugs10 SIDE-86)."

	self changeScheduledControllers: [:list |
		list remove: aController ifAbsent: []]
]

{ #category : '*Concurrency' }
ControlManager >> restore [
	"Clear the screen to gray and then redisplay all the scheduled views.

	 1983's, passing over a window that another process has closed or
	 released since this read the collection (Bugs10 SIDE-93; the comment
	 above).  Redrawing every window is the longest walk of the
	 collection there is, and a window closed during it was drawn again
	 where its close had erased it, or, released, failed the walk with
	 `display' sent to nil.  The view is read once.  A close that begins
	 while this is drawing that very window is not waited for, and the
	 drawing can fail on what the release has taken away, as it can for
	 any process drawing a window another process closes."

	self unschedule: screenController.
	self scheduleOnBottom: screenController.
	screenController view window: Display boundingBox.
	scheduledControllers reverseDo: [:aController | | v |
		v := aController view.
		(v isNil or: [(aController isKindOf: StandardSystemController)
				and: [aController isClosed]])
			ifFalse: [v display; deEmphasize]].
	Cursor normal show
]
