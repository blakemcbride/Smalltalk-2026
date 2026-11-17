"
Objects whose death somebody wants to hear about.

`aRegistry add: anObject finalizer: aFinalizer' registers anObject without
keeping it alive; once nothing else refers to it and a collection has
noticed, aFinalizer is sent #finalize.  `remove: anObject' takes a
registration back before that happens.  Object>>finalizationRegistry
answers the one every object shares, which is what Pharo's code asks for:
a weak subscription to an Announcer registers its subscriber here, and its
#finalize takes the subscription out of the announcer.

Each registration is a FinalizationRegistryEntry, an ephemeron whose key is
the object and whose value is the finalizer.  The collector decides when
the key has died and queues the entry; the Finalizer process sends it
#mourn, and it asks this registry to drop it and finalize its value.  So
the registry holds its entries strongly and their objects not at all, and
the finalizer, held by the entry, lives until it has been told.

An object may be registered more than once -- one subscriber to two
announcers is two registrations -- and each is finalized.  remove: takes
back the oldest registration of the object and leaves the rest, which is
Pharo's rule; the protocol names the object and not the registration, so
that is as precise as a caller can be.

The entries are kept in buckets by identity hash, so a registration, a
remove: and a mourning each touch one bucket however many registrations
there are.  A Mutex guards the buckets, because registrations come from
every process and every worker and mourning comes from the Finalizer
process; #finalize is sent outside it, so a finalizer that registers or
removes something does not wait on itself.

The registry every object shares is made by the class initializer, at
bootstrap, rather than on first use: two workers asking at once for one
that did not exist yet would each make one and register into different
registries.

Pharo's Announcements-Core asked for this through Object>>finalizationRegistry
and nothing answered, so a weak subscription raised doesNotUnderstand before
it was made (Bugs08 BB-1).
"
Class {
	#name : 'FinalizationRegistry',
	#superclass : 'Object',
	#instVars : [ 'buckets', 'lock' ],
	#classVars : [ 'Default' ],
	#category : 'Kernel-Finalization'
}

{ #category : 'class initialization' }
FinalizationRegistry class >> initialize [
	"Called by the bootstrap.  Safe to call again: the registry, and every
	 registration in it, is kept."
	Default isNil ifTrue: [Default := self new]
]

{ #category : 'instance creation' }
FinalizationRegistry class >> new [
	^self basicNew setUp
]

{ #category : 'accessing' }
FinalizationRegistry class >> default [
	"The registry Object>>finalizationRegistry answers."
	^Default
]

{ #category : 'private' }
FinalizationRegistry >> setUp [
	buckets := Dictionary new.
	lock := Mutex new
]

{ #category : 'adding' }
FinalizationRegistry >> add: anObject finalizer: aFinalizer [
	"Send aFinalizer #finalize once anObject has been collected.  Answers
	 anObject."
	| entry |
	entry := FinalizationRegistryEntry new.
	entry key: anObject value: aFinalizer container: self.
	lock critical: [
		(buckets at: entry keyHash
			ifAbsent: [buckets at: entry keyHash put: OrderedCollection new])
				addLast: entry].
	^anObject
]

{ #category : 'removing' }
FinalizationRegistry >> remove: anObject ifAbsent: aBlock [
	"Take back the oldest registration of anObject, so that its finalizer
	 is not told; answer anObject, or aBlock's value if it has none."
	| found |
	lock critical: [ | bucket |
		bucket := buckets at: anObject identityHash ifAbsent: [nil].
		bucket isNil ifFalse: [
			found := bucket detect: [:each | each key == anObject] ifNone: [nil].
			found isNil ifFalse: [self drop: found]]].
	found isNil ifTrue: [^aBlock value].
	^anObject
]

{ #category : 'removing' }
FinalizationRegistry >> remove: anObject [
	^self remove: anObject
		ifAbsent: [self error: 'not registered for finalization']
]

{ #category : 'accessing' }
FinalizationRegistry >> size [
	"How many registrations are waiting."
	^lock critical: [
		buckets inject: 0 into: [:sum :bucket | sum + bucket size]]
]

{ #category : 'testing' }
FinalizationRegistry >> isEmpty [
	^self size = 0
]

{ #category : 'finalization' }
FinalizationRegistry >> finalizeEphemeron: anEntry [
	"anEntry's object has died: drop the registration and tell its
	 finalizer.  Sent by the entry's #mourn, on the Finalizer process,
	 which reports and survives an error in #finalize.

	 An entry that remove: has already taken out is not told -- a
	 registration taken back while its entry was waiting to be mourned
	 is still taken back."
	| present |
	present := lock critical: [self drop: anEntry].
	present ifTrue: [anEntry value finalize]
]

{ #category : 'private' }
FinalizationRegistry >> drop: anEntry [
	"Take anEntry out of its bucket, with the lock held, and answer
	 whether it was there.

	 By identity throughout.  Two registrations of one object with one
	 finalizer are equal Associations and still two registrations, so
	 neither includes: nor remove: -- which compare with = -- can tell
	 which one is meant."
	| bucket rest |
	bucket := buckets at: anEntry keyHash ifAbsent: [^false].
	rest := bucket reject: [:each | each == anEntry].
	rest size = bucket size ifTrue: [^false].
	rest isEmpty
		ifTrue: [buckets removeKey: anEntry keyHash]
		ifFalse: [buckets at: anEntry keyHash put: rest].
	^true
]
