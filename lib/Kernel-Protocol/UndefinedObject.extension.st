"nil answers the other half of the ifNil: family."
Extension { #name : 'UndefinedObject' }

{ #category : '*Kernel-Protocol' }
UndefinedObject >> isEmptyOrNil [
	"Yes: nil is the other half of the question."
	^true
]

{ #category : '*Kernel-Protocol' }
UndefinedObject >> ifNil: aBlock [
	^aBlock value
]

{ #category : '*Kernel-Protocol' }
UndefinedObject >> ifNotNil: aBlock [
	^nil
]

{ #category : '*Kernel-Protocol' }
UndefinedObject >> ifNil: nilBlock ifNotNil: notNilBlock [
	^nilBlock value
]

{ #category : '*Kernel-Protocol' }
UndefinedObject >> ifNotNil: notNilBlock ifNil: nilBlock [
	^nilBlock value
]

{ #category : '*Kernel-Protocol' }
UndefinedObject >> addSubclass: aClass [
	"Ignored: I am the superclass of a class with no superclass, and keep
	 no list of them.

	 Squeak's, `necessary to support disjoint class hierarchies'.  The
	 class-definition code tells a class's superclass when it gains or
	 loses a subclass -- Metaclass>>name:inEnvironment:subclassOf:...,
	 ClassDescription>>subclassOf:oldClass:..., Behavior>>obsolete -- and
	 for a class defined by `nil subclass:' that superclass is nil
	 (Bugs08 KERNB-25)."
	^aClass
]

{ #category : '*Kernel-Protocol' }
UndefinedObject >> removeSubclass: aClass [
	"Ignored, as addSubclass: is."
	^aClass
]
