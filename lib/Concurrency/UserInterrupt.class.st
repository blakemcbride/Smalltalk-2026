"
The interrupt key, carried out by the process it interrupts (Bugs10 GUI-8).

1983's ControlManager>>interruptName: suspended the desktop's process from
outside, at whatever bytecode it was on, and opened a notifier on it.  In
1983 nothing was lost by that.  Here a process can be in the middle of one
of LibraryLocks' critical sections, and it keeps the lock for as long as it
stays stopped, which for an interrupted do-it means for as long as the
'User Interrupt' notifier and then the debugger are open.  A looping do-it
spends most of its time in one: `Smalltalk at:put:' holds the globals lock,
`Transcript show:' holds the Transcript's while it draws the line.  The
desktop went on in a new process, and the first time that process needed
the same lock it waited for a process that the debugger was holding.  With
the globals lock that was the next do it, print it or accept anywhere,
since every compile looks the receiver's class up in Smalltalk; with the
Transcript's it was any write to the Transcript.  After that no window
answered, the debugger that could have let the lock go included.

So the interrupt is now delivered with Process>>signalException:, which
already knows how to wait for a process to leave a section.  A process
caught running inside a critical: section is let finish it and gets the
interrupt as it leaves (DeferredStop), and one caught anywhere else gets it
at once.  Either way it is stopped where it stands between two bytecodes,
holding no library lock.  An instance of me is what gets delivered, and my
signal does in the interrupted process what halt does: it opens a notifier
on that process and suspends it.  proceed then answers nil out of signal,
and the process goes on from where it was interrupted.

signal does not look for a handler.  An `on: Exception do:' around a
runaway loop would otherwise have caught the interrupt key, and the loop
could not be stopped.  1983's interrupt went past every handler, and this
one does too.  findHandlerFrom: answers nil for the same reason, so a
section left by another exception's unwind never drops an interrupt that
was waiting for its end.

The debugger shows two frames of this machinery on top of the interrupted
code, the way a halt shows halt: my signal, and the frame that raised it,
which is Process>>signalFrameFor:over:'s block or, at the end of a section,
DeferredStop>>raiseAfter:'s.
"
Class {
	#name : 'UserInterrupt',
	#superclass : 'Exception',
	#category : 'Concurrency'
}

{ #category : 'signalling' }
UserInterrupt >> signal [
	"Stop the process running this, the one the interrupt key was pressed
	 for, in a notifier labelled with my messageText, and answer nil when
	 proceed lets it go on.  No handler is looked for (see the class
	 comment).

	 The debugger's frame is this one, and the suspend is one frame
	 higher, in openNotifierOn:, for the reason halt has the same shape:
	 proceed pops the stack down to the debugger's frame and pushes the
	 answer of the send that frame was in.  That is right only for a
	 frame stopped at a send, and the frame the interrupt landed in was
	 stopped between two bytecodes."
	^self openNotifierOn: thisContext
]

{ #category : 'private' }
UserInterrupt >> openNotifierOn: aContext [
	"Open a notifier whose debugger shows aContext and the frames below it,
	 and suspend the active process until the debugger resumes it.

	 openDebugger:contents:label:displayAt: and not openContext:label:
	 contents:, which halt uses.  openContext: raises primitiveError:, and
	 so stops the image, if it finds itself inside another opening of a
	 notifier, and an interrupt can land in the middle of one: the
	 desktop's process opening a notifier for an error is a process
	 running like any other.  At the centre of the screen, where 1983's
	 interrupt put its notifier.

	 A process stopped inside a section after all -- one that stayed in it
	 longer than a DeferredStop's grace -- gives back every library lock
	 it holds before its notifier is built, as a notifier for an error
	 does (Bugs10 SIDE-92 and SIDE-97; LibraryLocks class>>
	 releaseHeldBeforeWaiting).  And a process answering a question gives
	 back the mouse and the keyboard the question holds, and takes them
	 back when proceed lets it go on, as a notifier for an error does
	 (Bugs11 GUI-7; ModalInput's comment): the interrupt key goes to the
	 process answering a question, and the desktop stands aside while it
	 holds them."
	| held |
	LibraryLocks releaseHeldBeforeWaiting.
	held := ModalInput giveBackBeforeWaiting.
	NotifierView
		openDebugger: (Debugger context: aContext)
		contents: aContext shortStack
		label: self messageText
		displayAt: Display boundingBox center.
	Processor activeProcess suspend.
	ModalInput takeBackAfterWaiting: held.
	^nil
]

{ #category : 'accessing' }
UserInterrupt >> description [
	"The notifier's label when nobody gave one: the interrupt key's."
	^'User Interrupt'
]

{ #category : 'private' }
UserInterrupt >> findHandlerFrom: aContext [
	"No handler is mine (see the class comment).  Asked by DeferredStop
	 when the section an interrupt is waiting for is left by another
	 exception's unwind.  The answer means the interrupt is raised all the
	 same, from inside that unwind."
	^nil
]
