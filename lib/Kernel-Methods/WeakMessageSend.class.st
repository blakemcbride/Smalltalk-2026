"
A MessageSend that does not keep its receiver alive.

The receiver is the one indexed field of a weak object, so the collector
does not follow it and sets it to nil once nothing else holds the receiver;
from then on the send is not made and every value answers nil.  This is
what a weak subscription to an Announcer is built on -- `anAnnouncer weak
when: Foo send: #bar to: aView' and `aSubscription makeWeak' both make
one -- so that an observer nobody else refers to can be collected rather
than being kept for ever by the thing it observes.

It is Pharo's arrangement: a weak subclass of MessageSend whose inherited
`receiver' variable is left empty and whose receiver lives at index 1.  The
arguments are held strongly, as an Array.  Pharo keeps them in a WeakArray
too and says beside it that there is no reason it should be; nothing that
sends this class passes any, and a send whose argument could vanish under
it is a send that answers nil for a reason the caller cannot see.

The receiver is read once into a temporary before it is sent to, and the
send goes to the temporary.  Read twice -- once to ask whether it is there
and again to send -- a collection between the two reads would leave the
send going to nil.

Pharo's Announcements-Core asked for this class, for
MessageSend>>asWeakMessageSend and for Object>>finalizationRegistry, and
none of the three existed, so every way of subscribing weakly raised
doesNotUnderstand before anything was subscribed (Bugs08 BB-1).
"
Class {
	#name : 'WeakMessageSend',
	#superclass : 'MessageSend',
	#type : 'weak',
	#category : 'Kernel-Methods'
}

{ #category : 'instance creation' }
WeakMessageSend class >> new [
	"One weak field, for the receiver.  Written out because the inherited
	 new makes an object with no indexed fields, and receiver: would have
	 nowhere to put it."
	^self basicNew: 1
]

{ #category : 'private' }
WeakMessageSend >> setReceiver: anObject selector: aSymbol arguments: anArray [
	"The inherited one stores the receiver in the strong variable, which
	 would make this a MessageSend under another name."
	self basicAt: 1 put: anObject.
	selector := aSymbol.
	arguments := anArray
]

{ #category : 'accessing' }
WeakMessageSend >> receiver [
	"The receiver, or nil once it has been collected."
	^self basicAt: 1
]

{ #category : 'accessing' }
WeakMessageSend >> receiver: anObject [
	self basicAt: 1 put: anObject
]

{ #category : 'testing' }
WeakMessageSend >> isReceiverGarbage [
	"Whether the receiver has gone -- or was nil, which is the same thing
	 to a send that has nobody to go to."
	^self receiver isNil
]

{ #category : 'evaluating' }
WeakMessageSend >> value [
	| strong |
	strong := self receiver.
	strong isNil ifTrue: [^nil].
	^strong perform: selector
		withArguments: (arguments isNil ifTrue: [#()] ifFalse: [arguments])
]

{ #category : 'evaluating' }
WeakMessageSend >> value: anArgument [
	| strong |
	self numArgs = 0 ifTrue: [^self value].
	strong := self receiver.
	strong isNil ifTrue: [^nil].
	^strong perform: selector withArguments: (Array with: anArgument)
]

{ #category : 'evaluating' }
WeakMessageSend >> value: firstArgument value: secondArgument [
	| strong |
	self numArgs = 2 ifFalse: [^self value: firstArgument].
	strong := self receiver.
	strong isNil ifTrue: [^nil].
	^strong perform: selector
		withArguments: (Array with: firstArgument with: secondArgument)
]

{ #category : 'evaluating' }
WeakMessageSend >> valueWithArguments: anArray [
	| strong |
	strong := self receiver.
	strong isNil ifTrue: [^nil].
	^strong perform: selector withArguments: anArray
]

{ #category : 'converting' }
WeakMessageSend >> asMessageSend [
	"A strong send to the same receiver, or to nil once it has gone."
	^MessageSend receiver: self receiver selector: selector
		arguments: (arguments isNil ifTrue: [#()] ifFalse: [arguments])
]

{ #category : 'converting' }
WeakMessageSend >> asWeakMessageSend [
	^self
]

{ #category : 'printing' }
WeakMessageSend >> printOn: aStream [
	aStream nextPutAll: 'a WeakMessageSend('.
	selector printOn: aStream.
	aStream nextPut: $)
]
