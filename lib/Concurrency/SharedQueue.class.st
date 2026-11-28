"
A queue that many native threads may use at once.

The 1983 SharedQueue exists and is not this one.  It guards an
OrderedCollection with a Semaphore counting items and another for mutual
exclusion, which is correct when ''concurrent'' means green processes
interleaved by one interpreter and wrong when eight of them are inside it
at the same instant.

Built on Monitor instead, so there is exactly one lock and one place where
waiting happens.  next blocks until there is something; nextPut: never
blocks and wakes whoever is waiting.

The re-test in the waiting loop is not defensive coding, it is load
bearing: two consumers can be woken by one arrival, and the loser must go
back to sleep rather than remove from an empty collection.
"
Class {
	#name : 'SharedQueue',
	#superclass : 'Object',
	#instVars : [ 'monitor', 'items' ],
	#category : 'Concurrency'
}

{ #category : 'instance creation' }
SharedQueue class >> new: anInteger [
	"Answer a new queue, ignoring the capacity hint.

	 This exists because the 1983 InputState says `SharedQueue new: 50',
	 and this class replaces the 1983 one rather than sitting beside it.
	 The size was a hint to a fixed-size circular buffer; an
	 OrderedCollection grows, so there is nothing to pre-arrange and
	 nothing to overflow."
	^self new
]

{ #category : 'initialization' }
SharedQueue >> initialize [
	monitor := Monitor new.
	items := OrderedCollection new
]

{ #category : 'accessing' }
SharedQueue >> nextPut: anObject [
	"Add anObject and wake anything waiting.  Never blocks.

	 The waiters are woken first and the item added after (Bugs10
	 SIDE-13), as Promise>>fulfill: settles after it wakes.  Added first,
	 an OutOfMemory or RecursionDepthExceeded the VM raised in signalAll
	 left the item in the queue and its consumers asleep, with nothing to
	 wake them until another item came, if one ever did.  Woken first, a
	 consumer takes the monitor back only once this critical: has let it
	 go and finds the item there; an error in the wake leaves the item
	 not added and the consumers not yet woken still waiting, and one in
	 the add -- the collection growing -- leaves it not added and the
	 woken ones re-testing, finding nothing, and waiting again: either
	 way the producer is told and nothing has changed."
	monitor critical: [
		monitor signalAll.
		items addLast: anObject].
	^anObject
]

{ #category : 'accessing' }
SharedQueue >> next [
	"Answer the next item, waiting until there is one."
	^monitor critical: [
		monitor waitUntil: [items isEmpty not].
		items removeFirst]
]

{ #category : 'accessing' }
SharedQueue >> nextOrNil [
	"Answer the next item, or nil at once if there is none."
	^monitor critical: [
		items isEmpty ifTrue: [nil] ifFalse: [items removeFirst]]
]

{ #category : 'accessing' }
SharedQueue >> nextWithin: milliseconds ifNone: aBlock [
	"The next item, waiting up to milliseconds for one; the value of aBlock
	 if none came in that time.

	 The wait is Monitor>>waitUntil:within:, which is woken by an arrival
	 and by the timer alike and re-tests under the lock: an item that
	 arrives as the time runs out is taken, and an item is never taken
	 and then dropped, which a wait cut short from outside could do
	 between removeFirst and the answer.  aBlock runs outside the lock."
	| taken |
	taken := monitor critical: [
		(monitor waitUntil: [items isEmpty not] within: milliseconds)
			ifTrue: [items removeFirst]
			ifFalse: [self]].
	^taken == self ifTrue: [aBlock value] ifFalse: [taken]
]

{ #category : 'accessing' }
SharedQueue >> peek [
	"Answer the next item without removing it, or nil if there is none.

	 The 1983 class this supersedes says in its own comment that peek
	 suspends until an object arrives, and then its code answers nil --
	 and nil is what its one sender wants.  InputState>>keyboardPeek asks
	 whether a key is waiting; a peek that blocked would stop the display
	 on an idle keyboard.  The code is followed and the comment is not.

	 What is answered was true when the lock was held and need not be true
	 now: another process may take that very item before this one looks at
	 it.  That is inherent in asking, not a fault of this implementation --
	 use next or nextOrNil to peek and take as one act."
	^monitor critical: [
		items isEmpty ifTrue: [nil] ifFalse: [items first]]
]

{ #category : 'testing' }
SharedQueue >> isEmpty [
	"True if empty at the moment of asking, which is all that can be
	 promised while others are running."
	^monitor critical: [items isEmpty]
]

{ #category : 'accessing' }
SharedQueue >> size [
	^monitor critical: [items size]
]

{ #category : 'printing' }
SharedQueue >> printOn: aStream [
	aStream nextPutAll: 'a SharedQueue('.
	self size printOn: aStream.
	aStream nextPut: $)
]
