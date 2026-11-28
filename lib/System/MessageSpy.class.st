"
What one MessageTally spy keeps while it runs: the process it watches, how
often it looks, the block it runs, and the timer that looks.

1983 kept these four in class variables of MessageTally -- HowOften,
ObservedProcess, TargetBlock and Timer -- which made the profiler one spy
at a time per image, and nothing said so or enforced it (Bugs08 KERNB-16).
On workers a second spyOn: overwrote the first's block before the first ran
it, so the first ran and answered the second's: eight spies at once
answered (8 8 2 8 8 8 8 8).  Each timer sampled whichever process was set
last, and the first spy to finish terminated the timer it found there,
which was the other's; its own sampled for the life of the image, sixty
`suspendedContext not understood' a second once a close had set the
process to nil.

So each spy has one of these, found by the MessageTally it belongs to.
They live here, in a table under a lock, and not in MessageTally, because
a class in sources/ cannot be given an instance or class variable from
lib/ (see LibraryLocks).  spyEvery:on: makes one, continueSpying runs it,
and close forgets it, as 1983's protocol already asked of a spy: a spy
that is never closed keeps its entry, which holds the tree of tallies and
the block, and nothing else.
"
Class {
	#name : 'MessageSpy',
	#superclass : 'Object',
	#instVars : [ 'observed', 'interval', 'block', 'timer' ],
	#classVars : [ 'Lock', 'Spies' ],
	#category : 'System-Runtime'
}

{ #category : 'class initialization' }
MessageSpy class >> initialize [
	"MessageSpy initialize"
	Lock := Mutex new.
	Spies := IdentityDictionary new
]

{ #category : 'registry' }
MessageSpy class >> for: aTally observing: aProcess every: milliseconds on: aBlock [
	"Make aTally's spy, replacing any it had: one that sees aProcess every
	 milliseconds while it runs aBlock.  Identity, because MessageTally>>=
	 compares the methods tallied and two spies on one method are equal."
	| spy old |
	spy := self new
		setObserved: aProcess
		interval: milliseconds
		block: aBlock.
	Lock critical: [
		old := Spies at: aTally ifAbsent: [nil].
		Spies at: aTally put: spy].
	old isNil ifFalse: [old stop].
	^spy
]

{ #category : 'registry' }
MessageSpy class >> of: aTally [
	"aTally's spy, or nil if it has none."
	^Lock critical: [Spies at: aTally ifAbsent: [nil]]
]

{ #category : 'registry' }
MessageSpy class >> forget: aTally [
	"aTally is closed: stop its timer, if one is running, and drop it.
	 Looked up before it is removed: 1983's IdentityDictionary>>removeKey:
	 ifAbsent: answers the dictionary, not the value it removed."
	| spy |
	Lock critical: [
		spy := Spies at: aTally ifAbsent: [nil].
		spy isNil ifFalse: [Spies removeKey: aTally]].
	spy isNil ifFalse: [spy stop]
]

{ #category : 'private' }
MessageSpy >> setObserved: aProcess interval: milliseconds block: aBlock [
	observed := aProcess.
	interval := milliseconds.
	block := aBlock
]

{ #category : 'running' }
MessageSpy >> runFor: aTally [
	"Run the block with a timer tallying into aTally what the observed
	 process is doing, and answer the block's value.  The timer is this
	 run's own, kept in a temporary as well as here, so that the ensure:
	 stops the one it started whatever another run has put in its place.

	 It samples only a process that is parked -- under -serve the
	 observed process may be running on another worker, and has no
	 suspendedContext to tally (Bugs6 KERNB-8).

	 Started inside the block the ensure: protects, not before it (Bugs10
	 SIDE-5): started first, an OutOfMemory or RecursionDepthExceeded the
	 VM raised at the closures or at the send of ensure: left the timer
	 sampling for good, at the user-interrupt priority, with nothing to
	 terminate it.  A timer never started is a process nobody holds, and
	 terminating it does nothing."
	| myDelay myTimer |
	myDelay := Delay forMilliseconds: interval.
	myTimer := [[true] whileTrue: [ | context |
			myDelay wait.
			(context := observed suspendedContext) isNil
				ifFalse: [aTally tally: context]]] newProcess.
	myTimer priority: Processor userInterruptPriority.
	^[timer := myTimer.
	  myTimer resume.
	  block value] ensure: [
		myTimer terminate.
		timer == myTimer ifTrue: [timer := nil]]
]

{ #category : 'running' }
MessageSpy >> stop [
	"Stop the timer of a run still going, if any."
	| running |
	running := timer.
	timer := nil.
	running isNil ifFalse: [running terminate]
]
