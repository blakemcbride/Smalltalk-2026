"
A block argument used outside its block.

Eight methods of the 1983 library are written like this:

    special := Smalltalk hasSpecialSelector: aLiteral ifTrueSetByte: [:byte ].
    ... whichSelectorsReferTo: aLiteral special: special byte: byte

The block is meant to hand `byte' back.  It cannot: its parameter's scope
ends at the bracket, so the `byte' on the next line is a different name
altogether -- an undeclared global, created by the loader the way a real
fileIn creates one, holding nil for ever.  Nothing reports it at run time;
the method simply passes nil where the byte belonged.

That is what the bootstrap's `4 lower-case (probable source bugs)' line has
always been pointing at.  Of the eighty names it counts, seventy-three are
filled in later by design -- Sensor and Transcript and the pool variables do
not exist when the code referring to them is compiled -- and of the seven
that stay nil, three are Xerox Alto disk constants in code that cannot run
here.  These four are the rest: byte, firstByte, secondByte and response.

The correction is the same in every case and is one line: declare a real
temporary and let the block assign to it.  sources/ is never edited, so the
methods are re-stated here in full with that one line changed, and nothing
else touched -- not the underscore-for-assignment, which the closures
dialect reads as an identifier, so those become `:=' of necessity.

The byte only matters when the selector IS special -- the sixteen arithmetic
and the sixteen common ones have their own bytecodes -- so what was broken
is finding the senders of `+', `at:put:', `do:' and their kin.  Which is
exactly the search a Browser runs, and it was quietly answering as though no
method sent any of them.
"
Extension { #name : 'Behavior' }

{ #category : '*Scope-Fixes' }
Behavior >> allCallsOn: aLiteral [
	"Answer a SortedCollection of all the methods in my hierarchy, both
	 sides of it, that call on aLiteral -- each method once.

	 1983's walks my superclasses and allSubclasses and searches each one
	 and its metaclass.  For Object, Behavior, ClassDescription and Class
	 allSubclasses holds every METACLASS as well: `Object class
	 superclass' is Class, and the subclass graph has that link (Bugs08
	 FILES-14).  So each class-side method was listed twice, once as the
	 metaclass and once as the class's `class class', and every method of
	 Metaclass once for each metaclass in the system.  A metaclass in the
	 walk is taken as its class here, and each class is searched, with
	 its metaclass, the first time it is met."

	| aSortedCollection special byte seen |
	aSortedCollection := SortedCollection new.
	special := Smalltalk hasSpecialSelector: aLiteral ifTrueSetByte: [:b | byte := b].
	seen := IdentitySet new.
	(self withAllSuperclasses reverse) , self allSubclasses do:
		[:each | | class |
		class := each isMeta ifTrue: [each soleInstance] ifFalse: [each].
		(seen includes: class) ifFalse: [
			seen add: class.
			(Array with: class with: class class) do: [:behavior |
				(behavior whichSelectorsReferTo: aLiteral special: special byte: byte) do:
					[:sel | sel ~~ #DoIt ifTrue: [aSortedCollection add: behavior name , ' ' , sel]]]]].
	^aSortedCollection
]

{ #category : '*Scope-Fixes' }
Behavior >> whichSelectorsReferTo: literal [
	"Answer a set of selectors whose methods access the argument as a literal."

	| special byte |
	special := Smalltalk hasSpecialSelector: literal ifTrueSetByte: [:b | byte := b].
	^self whichSelectorsReferTo: literal special: special byte: byte
]

{ #category : '*Scope-Fixes' }
Behavior >> whichSelectorsReferTo: literal special: specialFlag byte: specialByte [
	"Answer a collection of selectors whose methods access the argument as
	 a literal.

	 1983's, asking only CompiledMethods.  Anything can be put in a method
	 dictionary -- addSelector:withMethod: does not ask, and the VM runs
	 or refuses whatever it finds there (Bugs5) -- and an object that is
	 not a CompiledMethod has no literals and refers to nothing.  1983
	 asked it anyway, so `Smalltalk allCallsOn:' either listed it for
	 every literal or stopped at it with a doesNotUnderstand, depending
	 on what the object was: in test_image every answer named the
	 ByteArray test_bugs5 installs as Bugs5NotMethod>>bugs5Zork (Bugs08
	 KERNB-26).

	 And the selectors and the methods are taken together, under the lock
	 their writers hold.  1983 read the methods array once and the
	 selectors one at a time afterwards, and a method dictionary that
	 grows or loses a key is replaced by become: -- so a compile into the
	 class meanwhile could pair a method with another method's selector.
	 The scan itself runs outside the lock."

	| who selectors methods |
	LibraryLocks holdingMethods: [ | dictionary |
		dictionary := methodDict.
		selectors := (1 to: dictionary basicSize)
			collect: [:index | dictionary basicAt: index].
		methods := dictionary methodArray copy].
	who := OrderedCollection new.
	1 to: (selectors size min: methods size) do: [:index | | method |
		method := methods at: index.
		((method isKindOf: CompiledMethod)
		  and: [(method refersToLiteral: literal)
		  or: [specialFlag and: [method scanFor: specialByte]]])
			ifTrue: [who add: (selectors at: index)]].
	^who
]
