"
A semaphore is not copied deeply, and a copy of one has none of its waiters;
nor does the expression its storeString writes.
"
Extension { #name : 'Semaphore' }

{ #category : '*Kernel-Protocol' }
Semaphore >> deepCopy [
	"Myself.  A Semaphore is a LinkedList of the processes waiting on it,
	 and a process reaches the image (Bugs3 B47, and Process>>deepCopy).
	 More to the point, a semaphore is a meeting place: a copy that the
	 signaller holds and the waiter does not is a wait that never ends.
	 Every object that owns one -- Mutex, Monitor, SharedQueue, Delay --
	 keeps the same one in its deep copy."
	^self
]

{ #category : '*Kernel-Protocol' }
Semaphore >> shallowCopy [
	"A Semaphore like me with nobody waiting on it: my excess signals, and
	 any fields a subclass adds, and an empty list.

	 My list is the processes waiting on me, and a process is waiting on
	 ONE semaphore -- its myList says which, and the scheduler takes it off
	 that one.  Sharing the chain made a second list over the same
	 processes; copying its links, as LinkedList>>copy does for a list of
	 Links, made a second schedulable Process over each waiter's own stack
	 (Bugs08 OM-7): signalling me and then the copy ran one stack twice,
	 and the image stopped.  `Process>>deepCopy' answers the process itself
	 for the same reason.  So a copy holds what a new waiter would find --
	 the signals -- and no waiters.  SequenceableCollection's shallowCopy,
	 which LinkedList inherits, answers a copyFrom:to: that does not
	 understand signal, so this is not that either."
	| copy |
	copy := self class basicNew.
	LinkedList instSize + 1 to: self class instSize do:
		[:i | copy instVarAt: i put: (self instVarAt: i)].
	^copy
]

{ #category : '*Kernel-Protocol' }
Semaphore >> copy [
	"See shallowCopy: a Semaphore with my excess signals and none of my
	 waiters.  LinkedList>>copy copies the links, which here are Processes."
	^self shallowCopy postCopy
]


{ #category : '*Kernel-Protocol' }
Semaphore >> storeOn: aStream [
	"An expression for a Semaphore like me with nobody waiting on it: my
	 excess signals, and any fields a subclass adds -- what shallowCopy
	 keeps, for the reason it gives.

	 Collection>>storeOn:, which a Semaphore inherits as a LinkedList,
	 writes `((Semaphore new))' and then the elements -- the waiting
	 processes -- and not the count, which is the whole of a Semaphore's
	 state when nobody waits.  So `Semaphore forMutualExclusion' read back
	 with no signal, and a Mutex, or anything holding one, read back
	 locked for ever: the first critical: on the copy waited on a signal
	 that was never coming (Bugs08 KERNA-19).  A process is not something
	 an expression can make again, and is waiting on ONE semaphore, so no
	 waiter is written."
	aStream nextPutAll: '(('; nextPutAll: self class name; nextPutAll: ' new)'.
	LinkedList instSize + 1 to: self class instSize do: [:i |
		aStream nextPutAll: ' instVarAt: '; print: i; nextPutAll: ' put: '.
		(self instVarAt: i) storeOn: aStream.
		aStream nextPut: $;].
	aStream nextPutAll: ' yourself)'
]
