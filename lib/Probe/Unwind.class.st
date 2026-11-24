"
A fixture for ensure: and ifCurtailed:.

Every case here needs a real method, because in a doIt a ^ targets the doIt
itself and there is nothing left to observe afterwards.  Trace records the
order things happened in, which is the whole question with unwinding.
"
Class {
	#name : 'Unwind',
	#superclass : 'Object',
	#classVars : [ 'Trace', 'Lock' ],
	#category : 'Probe-Core'
}

{ #category : 'class initialization' }
Unwind class >> initialize [
	"Trace is shared by every worker that runs a case, and an
	 OrderedCollection is not safe to share, so it is read and written
	 under Lock (Bugs09 KERNB-2).  Made here, before any case runs; lock
	 makes it for a class that was loaded without running this."
	Lock := Mutex new
]

{ #category : 'tracing' }
Unwind class >> lock [
	"The Mutex Trace is read and written under.  initialize makes it; this
	 makes it for a class loaded without initialize, once, by
	 compare-and-swap on the class variable's binding, so that two first
	 users cannot each make one and each hold their own (the way
	 Measure class>>countMade counts)."
	Lock isNil ifTrue: [
		(Unwind classPool associationAt: #Lock)
			compareAndSwapSlot: 2
			from: nil
			to: Mutex new].
	^Lock
]

{ #category : 'tracing' }
Unwind class >> reset [
	self lock critical: [Trace := OrderedCollection new]
]

{ #category : 'tracing' }
Unwind class >> trace [
	"A copy, so that a reader does not share the collection the cases add
	 to."
	^self lock critical: [
		Trace isNil ifTrue: [OrderedCollection new] ifFalse: [Trace copy]]
]

{ #category : 'tracing' }
Unwind class >> note: aSymbol [
	"Add aSymbol to the trace, on any worker.  This was `self trace add:
	 aSymbol.  Trace := self trace': a read, an add and a store on one
	 OrderedCollection every caller shares, and a store of a fresh one
	 by a caller that read nil.  Eight workers each running `Unwind
	 normal' a thousand times all died in OrderedCollection>>add: with
	 SubscriptOutOfBounds, three of them inside the ensure: blocks their
	 handlers' returns ran, and the run stopped with every process
	 blocked (Bugs09 KERNB-2)."
	self lock critical: [
		Trace isNil ifTrue: [Trace := OrderedCollection new].
		Trace add: aSymbol]
]

{ #category : 'cases' }
Unwind class >> normal [
	"No early exit: the protected block finishes and the ensure block runs
	 after it."
	[self note: #body] ensure: [self note: #unwound].
	self note: #after.
	^#normal
]

{ #category : 'cases' }
Unwind class >> earlyReturn [
	"A ^ out through an ensure:.  The unwind block must run, and #after
	 must not."
	[self note: #body. ^#early] ensure: [self note: #unwound].
	self note: #after.
	^#late
]

{ #category : 'cases' }
Unwind class >> nested [
	"Two ensure: frames between the ^ and its home.  Both run, innermost
	 first."
	[[self note: #body. ^#deep] ensure: [self note: #inner]]
		ensure: [self note: #outer].
	^#late
]

{ #category : 'cases' }
Unwind class >> escapingBlock [
	"Answers a block whose ^ targets THIS method -- which has returned by
	 the time anybody evaluates it.  That is what cannotReturn: is for, and
	 until something implemented it the VM stopped quietly and kept the
	 value, which looks exactly like success."
	^[ ^#escaped ]
]

{ #category : 'cases' }
Unwind class >> contextTakingTwoArgs: a and: b [
	"Two arguments and one temporary, so numArgs is 2 and numTemps is 3.
	 Answers its own frame, which is safe to restart afterwards because
	 restart only assigns fields."
	| t |
	t := a + b.
	^thisContext
]

{ #category : 'cases' }
Unwind class >> fillWeakly: aWeakArray [
	"Make something and put it only in a weak slot.  The object is created
	 in THIS frame, which has returned by the time anybody collects, so
	 nothing but the weak reference is left holding it."
	aWeakArray at: 1 put: Object new
]

{ #category : 'cases' }
Unwind class >> annotated [
	"Three pragmas the compiler has nothing to say about, kept so that the
	 image can read them back."
	<test>
	<deprecated: 'use #normal'>
	<shared: #serialize>
	^#annotated
]

{ #category : 'cases' }
Unwind class >> curtailedNormally [
	"ifCurtailed: runs its block only when the receiver does NOT finish."
	[self note: #body] ifCurtailed: [self note: #curtailed].
	^#normal
]

{ #category : 'cases' }
Unwind class >> curtailedEarly [
	[self note: #body. ^#early] ifCurtailed: [self note: #curtailed].
	^#late
]
