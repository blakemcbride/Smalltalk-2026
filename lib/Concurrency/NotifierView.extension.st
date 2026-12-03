"
A notifier's guard against an error raised while it is being opened, kept for
each process (Bugs10 GUI-4).

1983's openContext:label:contents: set the class variable ErrorRecursion,
built and drew the notifier, and cleared the flag; an opening that found it
set took itself for an error raised inside an opening and went to
primitiveError:.  One flag for every process was safe while no process of the
same priority could run between the set and the clear.  Here one can, and
building and drawing a notifier is tens of thousands of bytecodes: of five
forked processes failing together the fifth found the first one's flag,
printed **System Error Handling Failed**, took the next key typed anywhere,
and started a second control loop beside the desktop's, after which one menu
choice opened two windows.

An opening is a recursion when the process making it is already inside one,
and that process's own stack says whether it is.  Nothing is shared, so one
process's opening is never taken for another's.  ErrorRecursion is left in
Object, unread.
"
Extension { #name : 'NotifierView' }

{ #category : '*Concurrency' }
NotifierView class >> openContext: haltContext label: aString contents: contentsString [
	"1983's: open a notifier on a Debugger viewing haltContext, labelled
	 aString and showing contentsString, and suspend the process that
	 asked until the debugger lets it go.  The recursion test asks this
	 process's stack rather than a flag every process shares (Bugs10
	 GUI-4; see the comment above).

	 The active controller is read once.  1983 read it twice, testing it
	 for nil and then asking it for its view, and the desktop's process
	 sets it to nil whenever no window wants control, which for a
	 notifier opened from any other process can fall between the two
	 reads: the opening would fail on `nil view' and be taken for a
	 recursion.

	 And every library lock the process holds is given back before the
	 notifier is built (LibraryLocks class>>releaseHeldBeforeWaiting):
	 `Transcript show: 3', or a Transcript dependent whose update: fails,
	 opens its notifier inside the Transcript's lock (Bugs10 SIDE-92), a
	 weak dictionary's key whose = or hash fails opens it inside the weak
	 dictionaries' lock (Bugs10 SIDE-97), and the notifier held the lock
	 for as long as it was open.  Before the building, because building a
	 notifier makes views dependents of their models, under the
	 dependents table's lock, which refused a process failing in a
	 removeDependent: as a re-entry: its notifier never opened and it
	 stopped in primitiveError: with the lock held.

	 And the mouse and the keyboard are given back if a question this
	 process is answering holds them, and taken back when the debugger
	 lets it go on (Bugs11 GUI-7; ModalInput's comment): the desktop
	 stands aside while another process's question holds them, and would
	 never have run the notifier of an error in a background question's
	 action."
	| active displayPoint held |
	LibraryLocks releaseHeldBeforeWaiting.
	held := ModalInput giveBackBeforeWaiting.
	(self isOpeningANotifierBelow: thisContext sender) ifTrue: [
		^self primitiveError: aString].
	active := ScheduledControllers activeController.
	displayPoint := active == nil
		ifTrue: [Display boundingBox center]
		ifFalse: [active view displayBox center].
	self openDebugger: (Debugger context: haltContext)
		contents: contentsString
		label: aString
		displayAt: displayPoint.
	Processor activeProcess suspend.
	ModalInput takeBackAfterWaiting: held
]

{ #category : '*Concurrency' }
NotifierView class >> isOpeningANotifierBelow: aContext [
	"Whether aContext or a frame below it is opening a notifier: is a frame
	 of openContext:label:contents:, which halt, notify: and an unhandled
	 error come through, or of openDebugger:contents:label:displayAt:,
	 which builds every notifier, the interrupt key's included (Bugs10
	 GUI-4).  The stack walked is the one process's own, so another
	 process's opening is never seen.

	 A notifier's process that a debugger proceeds or restarts is cut back
	 below these frames first, and one that its notifier has never let go
	 is suspended and asks nothing, so a frame found here is an opening
	 still in progress."
	| opening building ctx |
	opening := NotifierView class compiledMethodAt: #openContext:label:contents:.
	building := NotifierView class compiledMethodAt: #openDebugger:contents:label:displayAt:.
	ctx := aContext.
	[ctx isNil] whileFalse: [
		(ctx method == opening or: [ctx method == building]) ifTrue: [^true].
		ctx := ctx sender].
	^false
]
