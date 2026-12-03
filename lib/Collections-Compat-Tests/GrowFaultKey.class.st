"
A key whose hash can be made to raise, for HashedCollectionGrowCompatTest.

Its fuse is a one-element Array shared by every key of one test: while the
number in it is above zero each hash counts it down, and the hash that
brings it to zero raises an Error, as a key's hash or =, a timeout
delivered by signalException: or a RecursionDepthExceeded raises in the
middle of a table's refill (Bugs11 KERNA-4).  The fuse is the test's and
not a class variable, so that nothing here is shared between processes.
"
Class {
	#name : 'GrowFaultKey',
	#superclass : 'Object',
	#instVars : [
		'value',
		'fuse'
	],
	#category : 'Collections-Compat-Tests'
}

{ #category : 'instance creation' }
GrowFaultKey class >> value: anInteger fuse: anArray [
	^self new setValue: anInteger fuse: anArray
]

{ #category : 'private' }
GrowFaultKey >> setValue: anInteger fuse: anArray [
	value := anInteger.
	fuse := anArray
]

{ #category : 'accessing' }
GrowFaultKey >> value [
	^value
]

{ #category : 'comparing' }
GrowFaultKey >> hash [
	"My value's hash, unless my fuse is lit; see the class comment."
	(fuse at: 1) > 0 ifTrue: [
		fuse at: 1 put: (fuse at: 1) - 1.
		(fuse at: 1) = 0 ifTrue: [^self error: 'GrowFaultKey: a hash that raises']].
	^value hash
]

{ #category : 'comparing' }
GrowFaultKey >> = anObject [
	^(anObject isKindOf: GrowFaultKey) and: [value = anObject value]
]

{ #category : 'printing' }
GrowFaultKey >> printOn: aStream [
	aStream nextPutAll: 'GrowFaultKey '; print: value
]
