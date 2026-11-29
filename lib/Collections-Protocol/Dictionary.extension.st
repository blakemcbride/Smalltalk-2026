Extension { #name : 'Dictionary' }

{ #category : '*Collections-Protocol' }
Dictionary >> at: key ifAbsentPut: aBlock [
	"Answer the value, adding the block's answer first if there is none.

	 Under threads this is check-then-act and two workers can each build
	 one: a Dictionary is a base collection and guarding it is the
	 caller's, as doc/CONCURRENCY.md says.  `The audit, and what it found'
	 there is the ledger of the shared dictionaries the library guards
	 itself, and Smalltalk's is one of them.  Single-threaded it is the
	 idiom every cache is written with."
	^self at: key ifAbsent: [self at: key put: aBlock value]
]

{ #category : '*Collections-Protocol' }
Dictionary >> keysAndValuesDo: aBlock [
	self associationsDo: [:each | aBlock value: each key value: each value]
]

{ #category : '*Collections-Protocol' }
Dictionary >> keysSortedSafely [
	"My keys in an Array, sorted by a rule that can compare any two.

	 This was `self keys asSortedCollection asArray', which raises for any
	 two keys <= cannot compare -- a Symbol and an Integer, a String and an
	 Integer, nil and anything -- so a mixed Dictionary, an ordinary thing,
	 refused the one message whose name says it will not (Bugs10
	 KERNA-18).  The rule is Pharo's, the one profiles/pharo-collections
	 runs and its test trait calls: Strings (Symbols among them) with
	 Strings and Numbers with Numbers by <=, two keys of one class by
	 their printString, and anything else by its class's name."
	^(self keys asSortedCollection: [:x :y |
		((x isString and: [y isString]) or: [x isNumber and: [y isNumber]])
			ifTrue: [x <= y]
			ifFalse: [x class == y class
				ifTrue: [x printString <= y printString]
				ifFalse: [x class name <= y class name]]]) asArray
]

{ #category : '*Collections-Protocol' }
Dictionary >> associationsSortedByKey [
	^(self associations asSortedCollection: [:a :b | a key <= b key]) asArray
]

{ #category : '*Collections-Protocol' }
Dictionary >> , aDictionary [
	"Both dictionaries merged, the argument's bindings winning.

	 Overridden from Collection>>, because that one appends what do: yields,
	 and a Dictionary's do: yields VALUES -- so the generic version added
	 values where associations belong and the result then sent #key to a
	 SmallInteger.  Concatenating two dictionaries means merging their
	 KEYS, and the tests say the later one wins: `dictionary1 , dictionary2'
	 has dictionary2's size when the keys coincide.

	 The result is made with room for both before either goes in, rather
	 than as a copy of me that then grows by what the argument brings in
	 the argument's own order (Bugs08 KERNA-11; see Set>>makeRoomFor:).
	 Each binding is a new Association, as in a copy of me."
	| merged |
	merged := self species new: (self size + aDictionary size) * 4 // 3 + 2.
	self associationsDo: [:each |
		merged at: each key put: each value].
	aDictionary associationsDo: [:each |
		merged at: each key put: each value].
	^merged
]

{ #category : '*Collections-Protocol' }
Dictionary >> intersection: aCollection [
	"The bindings I share with that collection, as a dictionary of my kind:
	 a key it binds to an equal value, when it is a Dictionary, and
	 otherwise an Association equal to one of its elements.

	 Collection>>intersection: gathers what do: yields, and a Dictionary's
	 do: yields VALUES, which no Dictionary can be built from -- the
	 result sent #key to the first one (Bugs08 KERNA-18), the trap
	 copyWithout:'s comment describes.  Pharo's Dictionary>>intersection:
	 is over associations, and so is this; under the pharo-collections
	 profile that one is Pharo's own."
	| result |
	result := self species new.
	self associationsDo: [:each |
		((aCollection isKindOf: Dictionary)
			ifTrue: [(aCollection includesKey: each key)
				and: [(aCollection at: each key) = each value]]
			ifFalse: [aCollection includes: each])
				ifTrue: [result at: each key put: each value]].
	^result
]

{ #category : '*Collections-Protocol' }
Dictionary >> union: aCollection [
	"My bindings and that collection's -- another Dictionary's, or its
	 Associations -- the argument's winning where we bind one key, as in
	 Pharo, whose union: is a copy of me with the argument added.

	 Collection>>union: gathers values into a Set and builds my species
	 from them, which sent #key to the first value (Bugs08 KERNA-18).  An
	 element that is not an Association cannot be a binding, and is
	 refused by name rather than by its doesNotUnderstand of #key."
	| merged |
	merged := self copy.
	(aCollection isKindOf: Dictionary)
		ifTrue: [aCollection keysAndValuesDo: [:key :value | merged at: key put: value]]
		ifFalse: [aCollection do: [:each |
			(each isKindOf: Association) ifFalse: [
				^self error: 'a Dictionary''s union: takes a Dictionary or Associations, and '
					, each printString , ' is not one'].
			merged at: each key put: each value]].
	^merged
]

{ #category : '*Collections-Protocol' }
Dictionary >> inspect [
	"Open an inspector on me, or say what I am when there is nowhere to
	 open one.

	 Object>>inspect and Object>>basicInspect are guarded in
	 lib/Kernel-Exceptions for the reason given there -- an InspectorView
	 opened with no screen parks the process on the input semaphore for
	 ever -- and this is the second door into the same room: 1983's
	 Dictionary>>inspect opens a DictionaryInspector directly rather than
	 going through either of them."
	self canOpenUserInterface ifFalse: [^super inspect].
	InspectorView open: (DictionaryInspector inspect: self)
]

{ #category : '*Collections-Protocol' }
Dictionary >> findKeyOrNil: key [
	"The slot key's association is in, or the empty slot it would go in.

	 1983's loop with the hash mixed before it picks a bucket, exactly as
	 Set>>findElementOrNil: does and for the reason given there (Bugs3
	 B33): the table's capacity is a power of two and `key hash \\ length'
	 puts every round number in one slot.  Ten thousand Float keys took
	 fifty-five seconds to put in a Dictionary.  The arithmetic is copied
	 rather than shared because this is the hottest loop in the image and
	 a send in it is measurable; the two copies are asserted equal by the
	 check in tests/unit/test_image.c that fills a Set and a Dictionary
	 with the same round numbers.

	 A receiver with no indexed part is Pharo's Dictionary, under
	 profiles/pharo-collections, which probes with scanFor: and never
	 sends this; it is handed back to its own class rather than divided
	 by zero, as Set>>findElementOrNil: explains."
	| location length probe pass hash |
	length := self basicSize.
	length = 0 ifTrue: [^super findKeyOrNil: key].
	pass := 1.
	hash := key hash.
	location := (((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
				bitShift: -16) \\ length + 1.
	[(probe := self basicAt: location) == nil or: [probe key = key]]
		whileFalse: [
			(location := location + 1) > length
				ifTrue: [
					location := 1.
					pass := pass + 1.
					pass > 2 ifTrue: [^self grow findKeyOrNil: key]]].
	^location
]

{ #category : '*Collections-Protocol' }
Dictionary >> = aDictionary [
	"Same class, same keys, and the same value under each key.

	 Set>>= in Collection.extension.st gives a Set value equality and says
	 in its comment that it is defined on Set and not higher up because
	 `equality for a Dictionary has to consider keys as well as values'.
	 A Dictionary is a Set here, though, and INHERITED that =, which walks
	 do: -- the values -- and asks includes: -- also the values -- so two
	 Dictionaries with the same values under different keys were equal:
	 `(Dictionary new at: 1 put: 2; yourself) = (Dictionary new at: 3
	 put: 2; yourself)' answered true.  Bugs3 B34 needed a Dictionary hash
	 built from the keys alone, and a hash from the keys is only lawful
	 when = looks at the keys, so this is the = that hash goes with.

	 at:ifAbsent: rather than includesKey: and at:, so that a key held with
	 a nil value is told apart from a key not held, and one probe per key
	 rather than two.  A Dictionary is equal to itself without a walk."
	self == aDictionary ifTrue: [^true].
	self class == aDictionary class ifFalse: [^false].
	self size = aDictionary size ifFalse: [^false].
	self associationsDo: [:each |
		(aDictionary at: each key ifAbsent: [^false]) = each value
			ifFalse: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
Dictionary >> hash [
	"From my size and my KEYS, never my values.

	 Set>>hash xors the hash of every element, and a Dictionary's elements
	 -- what do: yields -- are its values.  TextConstants holds itself
	 under the key #TextConstants and Smalltalk holds Smalltalk, so hashing
	 either recursed until RecursionDepthExceeded, and so did anything that
	 hashed them: `Set new add: TextConstants' failed, and with it 1983's
	 Class>>sharing:, which adds each pool to a Set -- so no class could
	 name TextConstants as a pool at run time, and a Tonel class with
	 `#pools : [ 'TextConstants' ]' could not be loaded (Bugs3 B34).

	 Keys are what a Dictionary is looked up by, and a key that holds the
	 Dictionary it is a key of is not something anyone has done.  Values
	 are where a self-reference lives, and leaving them out costs nothing
	 a hash needs: two Dictionaries that differ only in a value collide,
	 which a hash may do.  xor because a Dictionary has no order, and the
	 size folded in so that key sets that cancel are still told apart --
	 the same two rules as Set>>hash.  keysDo: rather than the slots,
	 because under profiles/pharo-collections the receiver is Pharo's
	 Dictionary and keeps its associations somewhere else."
	| h |
	h := self size hash.
	self keysDo: [:key | h := h bitXor: key hash].
	^h
]

{ #category : '*Collections-Protocol' }
Dictionary class >> newFrom: aCollection [
	"One of me holding what that collection holds: another Dictionary's
	 bindings, or a collection of Associations.

	 Collection class>>newFrom: says in its own comment that Dictionary
	 overrides it, and Dictionary did not: `Dictionary newFrom:
	 aDictionary' went to withAll:, whose do: walks a Dictionary's VALUES,
	 and the first value was sent #key (Bugs3 B51).  A Dictionary is
	 copied binding by binding into fresh Associations -- not by adding
	 its own, which are the objects at:put: writes through, so sharing
	 them would make the copy write the original.

	 Sized to a power of two above the source's size, not to the size:
	 IdentityDictionary accepts no other capacity -- `size must be a power
	 of 2', or `>= 1' for an empty source -- so `{1->2. 3->4. 5->6} as:
	 IdentityDictionary' raised, four pairs did not, and `IdentityDictionary
	 newFrom: #()' raised; as:, newFromArray: and <- all come through here
	 (Bugs6 KERNA-6).  A Dictionary of any other kind is as happy with a
	 power of two as with the count, and grows anyway as it fills."
	| dictionary |
	dictionary := self new: (1 bitShift: (aCollection size max: 1) highBit).
	(aCollection isKindOf: Dictionary)
		ifTrue: [aCollection keysAndValuesDo: [:key :value | dictionary at: key put: value]]
		ifFalse: [aCollection do: [:each | dictionary at: each key put: each value]].
	^dictionary
]

{ #category : '*Collections-Protocol' }
Dictionary >> postCopy [
	"Give the copy Associations of its own.

	 Object>>copy is shallowCopy followed by postCopy, and the shallow copy
	 of a 1983 Dictionary is a new slot Array holding the SAME Association
	 objects: `d2 := d copy. d2 at: #k put: 2' wrote 2 into the Association
	 both dictionaries held, and `d at: #k' answered 2 (Bugs3 B42).  The
	 library's own Dictionary>>, below begins with `self copy' and so
	 modified its receiver.  Pharo's Dictionary has exactly this method,
	 which is why profiles/pharo-collections was never bitten: there its
	 own postCopy is installed after this one and wins.

	 By the slots and not by public protocol, because there is no public
	 way to replace an Association in place, and rebuilding through at:put:
	 would rehash a dictionary whose layout is already right.  `copy' on
	 each Association rather than `key -> value' so that a subclass of
	 Association -- a LookupKey with more in it -- stays what it was."
	super postCopy.
	1 to: self basicSize do: [:index | | each |
		each := self basicAt: index.
		each == nil ifFalse: [self basicAt: index put: each copy]]
]

{ #category : '*Collections-Protocol' }
Dictionary >> select: aBlock [
	"The associations whose VALUE the block accepts, in a new dictionary
	 of my kind.

	 1983's built the new dictionary with `newCollection add: each' -- the
	 receiver's own Association -- so the result shared every Association
	 it kept with the receiver, and a store into the selection was a store
	 into the original (Bugs3 B42).  at:put: makes a fresh Association in
	 the new dictionary, which is what a selection has to be.  reject: is
	 1983's `self select: [... == false]' and is fixed by this too.

	 And the new dictionary is sized for all of me before anything goes
	 in: filled from an unsized one in my own order, a selection that kept
	 most of 40,000 String keys took 24 s (Bugs08 KERNA-11; see
	 Set>>makeRoomFor:)."
	| newCollection |
	newCollection := self species new: self size * 4 // 3 + 2.
	self associationsDo: [:each |
		(aBlock value: each value)
			ifTrue: [newCollection at: each key put: each value]].
	^newCollection
]

{ #category : '*Collections-Protocol' }
Dictionary >> valuesDo: aBlock [
	"Evaluate aBlock with each of my values.

	 1983's do: already iterates the values and keysDo: the keys, so the
	 ANSI and Pharo name for the first was the one the manual's selector
	 table listed and nothing answered (Bugs3 B64).  Pharo's own Dictionary
	 in profiles/pharo-collections supersedes this class whole, methods of
	 this file included, and defines the selector itself."
	self do: aBlock
]

{ #category : '*Collections-Protocol' }
Dictionary >> declare: key from: aDictionary [
	"Add key to me.  If I already have it, do nothing.  If aDictionary has
	 it, MOVE it here -- taking its Association, not a copy of its value --
	 and remove it there.

	 Taking the ASSOCIATION rather than the value is the whole point and is
	 not a detail: a compiled method that already refers to the undeclared
	 name holds that Association, so moving the object is what makes the
	 method see the value once the name is declared.  Copying the value
	 into a new Association would leave every existing reference bound to
	 the old one forever.

	 1983's, which lib/Collections-Compat repeats for the profiles where a
	 superseding Dictionary has lost it.

	 aDictionary is Undeclared at the sender that comes here,
	 Class>>declare:, which is how a class gains a class variable (Smalltalk
	 has a declare:from: of its own), and Undeclared is written by every
	 worker that compiles: the removal here raced those stores and lost
	 entries either way (Bugs6 KERNB-6).  So the move -- find the
	 Association, take it out of Undeclared, add it here -- runs under the
	 lock Smalltalk's own writers hold, the whole of it.  The add was made
	 after the lock was let go, once, as a class pool is the class's own;
	 but a compile holds the same lock across its look at the class pool,
	 Smalltalk and Undeclared (Bugs10 KERNB-12), and one that looked
	 between the removal and the add found the name in none of them,
	 declared it in Undeclared afresh and bound its method to that: a
	 second variable beside the class's, which the class's methods never
	 set -- 109 of 200 compiles racing addClassVarName: into a class pool
	 slow to add.  Smalltalk, whose declare:from: is its own method, holds
	 the lock for the whole of it already (Bugs10 KERNB-12, class
	 variables)."
	(self includesKey: key) ifTrue: [^self].
	LibraryLocks holdingGlobals: [ | found |
		(self includesKey: key) ifFalse: [
			found := aDictionary associationAt: key ifAbsent: [nil].
			found isNil
				ifTrue: [self at: key put: nil]
				ifFalse: [
					aDictionary removeKey: key.
					self add: found]]]
]

{ #category : '*Collections-Protocol' }
Dictionary >> addAll: aCollection [
	"Every binding of another Dictionary, or every Association of any
	 other collection, added to me; answer the argument as 1983 does.

	 A Dictionary's do: yields values, so `d addAll: otherDictionary'
	 handed each VALUE to add:, which sent it key (Bugs6 KERNA-23).  Pharo
	 walks the associations; so does this, with room made for them first
	 (Bugs08 KERNA-11; see Set>>makeRoomFor:)."
	(aCollection isKindOf: Dictionary)
		ifTrue: [
			aCollection == self ifFalse: [self makeRoomFor: aCollection size].
			aCollection keysAndValuesDo: [:key :value | self at: key put: value]]
		ifFalse: [super addAll: aCollection].
	^aCollection
]

{ #category : '*Collections-Protocol' }
Dictionary >> keys [
	"1983's, a Set of my keys, sized so that it never grows while they go
	 in.  1983 sized it at exactly my size, and a Set grows at three
	 quarters full: at 8,192 keys the copy took ten times as long as at
	 6,000 (Bugs08 KERNA-11; see Set>>makeRoomFor:)."
	| aSet |
	aSet := Set new: self size * 4 // 3 + 2.
	self keysDo: [:key | aSet add: key].
	^aSet
]

{ #category : '*Collections-Protocol' }
Dictionary >> values [
	"1983's, a Bag of my values, sized for them (Bugs08 KERNA-11; see
	 Set>>makeRoomFor:)."
	| aBag |
	aBag := Bag new: self size.
	self do: [:value | aBag add: value].
	^aBag
]

{ #category : '*Collections-Protocol' }
Dictionary >> collect: aBlock [
	"1983's, a Bag of what the block answers for each value, sized for
	 them (Bugs08 KERNA-11; see Set>>makeRoomFor:)."
	| newCollection |
	newCollection := Bag new: self size.
	self do: [:each | newCollection add: (aBlock value: each)].
	^newCollection
]

{ #category : '*Collections-Protocol' }
Dictionary >> flatCollect: aBlock [
	"What the block answers for each of my values, flattened one level,
	 in an OrderedCollection -- Pharo's Dictionary>>flatCollect:.

	 Collection>>flatCollect: gathers into `self species withAll:', and a
	 Dictionary's species is Dictionary, whose withAll: takes what it is
	 given for Associations: `(Dictionary new at: 1 put: #(2 3);
	 yourself) flatCollect: [:v | v]' raised `key' not understood by a
	 SmallInteger (Bugs10 KERNA-11).  A Dictionary has no shape that
	 flattened values fit, and an OrderedCollection is what the Pharo
	 profiles answer."
	^self flatCollect: aBlock as: OrderedCollection
]

{ #category : '*Collections-Protocol' }
Dictionary >> errorKeyNotFound [
	"A key asked for is not here: raised as NotFound, in 1983's words.

	 1983's is `self error: 'key not found'', a plain Error, so at:,
	 removeKey: and associationAt: of a missing key could be caught only
	 by `on: Error do:', which catches everything else as well, or by
	 matching the text -- the two wrong choices SubscriptOutOfBounds was
	 made to remove for a bad index -- and `[d at: #absent] on: NotFound
	 do: [...]', the handler NotFound was added for, never ran (Bugs10
	 KERNA-13).  Pharo raises KeyNotFound, a NotFound, for the same
	 sends.  NotFound is an Error, so every handler that caught this
	 before still does."
	^NotFound new collection: self; signal: 'key not found'
]

{ #category : '*Collections-Protocol' }
Dictionary >> errorValueNotFound [
	"A value asked for is not here (keyAtValue:): NotFound, in 1983's
	 words.  See errorKeyNotFound (Bugs10 KERNA-13)."
	^NotFound new collection: self; signal: 'value not found'
]

{ #category : '*Collections-Protocol' }
Dictionary >> removeKey: key ifAbsent: aBlock [
	"Remove key from the receiver and answer the association it was in,
	 or aBlock's value if it is not here.  1983's, closing the gap with
	 Set>>closeGapAt:values: where it cleared the slot and sent
	 fixCollisionsFrom:, whose re-probes, raised in, left the entries
	 behind the cleared slot unfindable (Bugs10 SIDE-19).  No receiver of
	 Pharo's shape comes here: Pharo's Dictionary has a removeKey:ifAbsent:
	 of its own, which is the one its class keeps under pharo-collections,
	 and SystemDictionary and LiteralDictionary inherit it there."
	| index element |
	index := self findKey: key ifAbsent: [^aBlock value].
	element := self basicAt: index.
	self closeGapAt: index values: nil.
	^element
]

{ #category : '*Collections-Protocol' }
Dictionary >> removeAllSuchThat: aBlock [
	"Refused, as remove: is: a Dictionary removes by key.  Set's
	 removeAllSuchThat:, which a Dictionary would otherwise inherit, works
	 on the slots of a Set of elements, and Collection's, which it reached
	 before (Bugs10 SIDE-25), asked the block about every value and was
	 then refused by remove:.  Refused here before the block is asked."
	^self shouldNotImplement
]
