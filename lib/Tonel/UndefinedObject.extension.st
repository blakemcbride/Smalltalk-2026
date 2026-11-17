"
The class-definition message sent to nil: a class with no superclass.
"
Extension { #name : 'UndefinedObject' }

{ #category : '*Tonel' }
UndefinedObject >> subclass: t instanceVariableNames: f classVariableNames: d poolDictionaries: s category: cat [
	"Define or redefine a class whose superclass is nil -- the usual way
	 to write a proxy, which answers doesNotUnderstand: for everything it
	 does not define -- with its metaclass under Class, as Object's is.

	 1983 made Object that way and had no message for anything else, so
	 `nil subclass: #Root ...' was not understood, and the one way to get
	 such a class was Behavior new, which has no name, no category and no
	 metaclass of its own (Bugs08 KERNB-25).  Squeak and Pharo understand
	 it.  The definition goes through the same Metaclass method as
	 Class>>basicSubclass:... does: it starts a new class as a subclass of
	 Object -- which is why Object class is the receiver -- and
	 ClassDescription>>subclassOf:oldClass:... moves it, and its metaclass,
	 to nil and Class.  The write-back hook is Class>>subclass:'s."

	| newClass |
	TonelSource checkChangeTo: (Smalltalk at: t asSymbol ifAbsent: [nil]) source: nil.
	newClass := Object class
		name: t
		inEnvironment: Smalltalk
		subclassOf: nil
		instanceVariableNames: f
		variable: false
		words: true
		pointers: true
		classVariableNames: d
		poolDictionaries: s
		category: cat
		comment: nil
		changed: false.
	(newClass isKindOf: Class) ifTrue: [TonelSource noteChangeIn: newClass].
	^newClass
]
