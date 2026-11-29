"
Forty years of collection protocol that 1983 does not have.

One decision runs through all of it and is worth stating once rather than
apologising for repeatedly: where Pharo answers `self species` -- so that
collecting over an OrderedCollection gives you an OrderedCollection -- the
methods here that CHANGE the shape of the result answer an **Array**.

flatCollect: is the clearest case.  A sorted Set is not a Set,
and a flattened Bag is not a Bag, so `species` is already the wrong answer
for two of the three most interesting receivers; Pharo works around that
with a family of `as:` variants.  An Array is what every one of them can
answer honestly and it is predictable without knowing the receiver.

sorted and sorted: are the exception, and Pharo's own doctest is what
pointed it out: a SEQUENCEABLE collection has an obvious species to answer,
because order is what it is for, so SequenceableCollection overrides both
and 'hello' sorted is 'ehllo'.  The Array answer stands for everything
else, where there is nothing better.  The methods that PRESERVE shape
-- select:, reject:, collect:, copyWithout: -- go on using species, because
there the 1983 answer was already right.
"
Extension { #name : 'Collection' }

{ #category : '*Collections-Protocol' }
Collection >> do: elementBlock separatedBy: separatorBlock [
	"Run the separator between elements, never before the first and never
	 after the last -- which is the whole reason this is not a do: with an
	 nextPutAll: at the end."
	| first |
	first := true.
	self do: [:each |
		first
			ifTrue: [first := false]
			ifFalse: [separatorBlock value].
		elementBlock value: each]
]

{ #category : '*Collections-Protocol' }
Collection >> asArray [
	| result index |
	result := Array new: self size.
	index := 0.
	self do: [:each | result at: (index := index + 1) put: each].
	^result
]

{ #category : '*Collections-Protocol' }
Collection >> sorted [
	"An Array, sorted.  See the class comment on why not the species."
	^self asSortedCollection asArray
]

{ #category : '*Collections-Protocol' }
Collection >> sorted: aBlock [
	^(self asSortedCollection: aBlock) asArray
]

{ #category : '*Collections-Protocol' }
Collection >> count: aBlock [
	| n |
	n := 0.
	self do: [:each | (aBlock value: each) ifTrue: [n := n + 1]].
	^n
]

{ #category : '*Collections-Protocol' }
Collection >> anySatisfy: aBlock [
	"Stops at the first one that does, which is why it is a non-local
	 return out of the block rather than a flag."
	self do: [:each | (aBlock value: each) ifTrue: [^true]].
	^false
]

{ #category : '*Collections-Protocol' }
Collection >> allSatisfy: aBlock [
	self do: [:each | (aBlock value: each) ifFalse: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
Collection >> noneSatisfy: aBlock [
	self do: [:each | (aBlock value: each) ifTrue: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
Collection >> notEmpty [
	^self isEmpty not
]

{ #category : '*Collections-Protocol' }
Collection >> ifEmpty: aBlock [
	^self isEmpty
		ifTrue: [aBlock cull: self]
		ifFalse: [self]
]

{ #category : '*Collections-Protocol' }
Collection >> ifNotEmpty: aBlock [
	"What aBlock answers for me, or me when I am empty.

	 This answered nil for an empty receiver, where ifEmpty: beside it
	 answers the receiver when its block is not run, as Pharo has both:
	 `(names ifNotEmpty: [:n | n sorted]) do: [...]', the idiom the pair
	 exists for, was a doesNotUnderstand on nil for an empty names
	 (Bugs10 KERNA-12)."
	^self isEmpty
		ifTrue: [self]
		ifFalse: [aBlock cull: self]
]

{ #category : '*Collections-Protocol' }
Collection >> ifEmpty: emptyBlock ifNotEmpty: notEmptyBlock [
	^self isEmpty
		ifTrue: [emptyBlock cull: self]
		ifFalse: [notEmptyBlock cull: self]
]

{ #category : '*Collections-Protocol' }
Collection >> ifNotEmpty: notEmptyBlock ifEmpty: emptyBlock [
	^self isEmpty
		ifTrue: [emptyBlock cull: self]
		ifFalse: [notEmptyBlock cull: self]
]

{ #category : '*Collections-Protocol' }
Collection >> anyOne [
	"Some element, unspecified which.  Meaningful for a Set, where there
	 is no first."
	self do: [:each | ^each].
	^self emptyCheck
]

{ #category : '*Collections-Protocol' }
Collection >> sum [
	"Signals on an empty collection rather than answering zero: the sum of
	 nothing depends on what was going to be added, and this collection
	 cannot say."
	| total first |
	total := nil.
	first := true.
	self do: [:each |
		first
			ifTrue: [total := each. first := false]
			ifFalse: [total := total + each]].
	first ifTrue: [^self emptyCheck].
	^total
]

{ #category : '*Collections-Protocol' }
Collection >> sum: aBlock [
	"The sum of aBlock's value over every element, signalling on an empty
	 collection as sum does.

	 It walks the receiver, as Pharo's does.  It was `(self collect:
	 aBlock) sum', and collect: answers a collection of the receiver's own
	 kind, which is not a list of values: a Set keeps one of each equal
	 value, so every element whose block value repeated an earlier one
	 dropped out of the total -- `aSet sum: [:x | 1]' answered 1 and
	 `(Set withAll: #(1 -1 2 -2)) sum: [:e | e abs]' 3 -- and a String or
	 a ByteArray holds only Characters or bytes, so `'abc' sum: [:c | c
	 asInteger]' raised in a message that needs no second collection
	 (Bugs10 KERNA-3)."
	| total first |
	total := nil.
	first := true.
	self do: [:each |
		first
			ifTrue: [total := aBlock value: each. first := false]
			ifFalse: [total := total + (aBlock value: each)]].
	first ifTrue: [^self emptyCheck].
	^total
]

{ #category : '*Collections-Protocol' }
Collection >> average [
	^self sum / self size
]

{ #category : '*Collections-Protocol' }
Collection >> max [
	| best first |
	best := nil.
	first := true.
	self do: [:each |
		(first or: [each > best]) ifTrue: [best := each. first := false]].
	first ifTrue: [^self emptyCheck].
	^best
]

{ #category : '*Collections-Protocol' }
Collection >> min [
	| best first |
	best := nil.
	first := true.
	self do: [:each |
		(first or: [each < best]) ifTrue: [best := each. first := false]].
	first ifTrue: [^self emptyCheck].
	^best
]

{ #category : '*Collections-Protocol' }
Collection >> contents [
	"My elements, as a collection of my own kind.

	 A copy rather than the receiver: contents is what a caller asks for
	 when it wants the values without holding on to the thing that owns
	 them, and answering self makes that caller's later mutation somebody
	 else's surprise.  Streams answer contents too, meaning the same thing
	 -- what has been accumulated -- which is why the name is worth having
	 on both."
	^self copy
]

{ #category : '*Collections-Protocol' }
Set >> = aCollection [
	"Same class, same size, same elements.

	 1983 leaves Set with Object's identity =, so two Sets built the same
	 way are never equal and `assert: x equals: y' on them can only fail --
	 which it did, reporting `expected Set (1 7 ) but got Set (1 7 )', a
	 message that reads like a bug in the printer.

	 Defined on Set and not on HashedCollection, which is where Pharo puts
	 it, because Dictionary is a HashedCollection here too and equality for
	 a Dictionary has to consider keys as well as values.  Getting that
	 wrong quietly is worse than not answering it."
	self == aCollection ifTrue: [^true].
	self class == aCollection class ifFalse: [^false].
	self size = aCollection size ifFalse: [^false].
	self do: [:each | (aCollection includes: each) ifFalse: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
Set >> hash [
	"Derived from my elements, so that it agrees with the = above.

	 Added in the same breath as Set>>= and for the same reason that
	 Symbol>>hash had to follow Symbol>>=: giving a class value equality and
	 leaving it Object's identity hash produces objects that are equal and
	 hash differently, which is precisely the pair a hashed collection
	 cannot hold.  Defining = without hash does not leave things as they
	 were -- it breaks them in a new place, one indirection further away.

	 Combined with bitXor:, which is commutative, because a Set has no
	 order and two Sets that are equal must hash the same however they were
	 built up.  The size is folded in so that sets whose elements happen to
	 cancel are still told apart.

	 A Set that holds ITSELF is skipped over rather than recursed into
	 (Bugs3 B34): its own hash is what is being computed, so there is
	 nothing to ask it for, and asking recursed until
	 RecursionDepthExceeded.  Dictionary, which inherits everything else
	 here, has a hash of its own over its keys, because a Dictionary's
	 self-reference lives in a value -- TextConstants under #TextConstants,
	 Smalltalk under #Smalltalk -- and do: yields the values."
	| h |
	h := self size hash.
	self do: [:each | each == self ifFalse: [h := h bitXor: each hash]].
	^h
]

{ #category : '*Collections-Protocol' }
Collection class >> with: a with: b with: c with: d with: e [
	"1983 stops at four.  Pharo's collection tests build five-element
	 literals constantly -- it is the smallest size at which an ordering
	 bug shows -- so the fifth is worth having."
	^(self with: a with: b with: c with: d) add: e; yourself
]

{ #category : '*Collections-Protocol' }
Collection class >> with: a with: b with: c with: d with: e with: f [
	^(self with: a with: b with: c with: d with: e) add: f; yourself
]

{ #category : '*Collections-Protocol' }
Collection >> copyEmpty [
	"An empty collection of my kind.  Pharo asks this of a receiver rather
	 than of its class, so that a collection carrying extra state -- a
	 sort block, an equality block -- can hand that state on."
	^self species new
]

{ #category : '*Collections-Protocol' }
Collection >> as: aClass [
	"Me, converted to that class.

	 Through newFrom: and not withAll:, and the difference is not stylistic.
	 withAll: adds my elements one at a time, which is right for a Set and
	 wrong for a Dictionary: `{2 -> 10. 100 -> 5} as: Dictionary' has to
	 UNWRAP each Association into a key and a value, and adding them as
	 elements produced a Dictionary whose values were Associations.  It did
	 not fail -- `at: 2' answered `100->5', a wrong value of a wrong type,
	 and the tests then sent it #+.

	 newFrom: is where a class says how to be built from a collection, and
	 Dictionary answers it properly.  Collection class>>newFrom: below
	 falls back to withAll: for everything that does not care."
	^aClass newFrom: self
]

{ #category : '*Collections-Protocol' }
Collection class >> withAll: aCollection [
	"A new collection of my kind holding all of those elements."
	^self new addAll: aCollection; yourself
]

{ #category : '*Collections-Protocol' }
Collection >> identityIncludes: anObject [
	"Whether anObject is one of my elements, by identity rather than by =.
	 Two equal Strings are one element to includes: and two to this."
	self do: [:each | anObject == each ifTrue: [^true]].
	^false
]

{ #category : '*Collections-Protocol' }
Collection >> flatCollect: aBlock as: aClass [
	"Collect, then flatten one level, into a collection of that class."
	| all |
	all := OrderedCollection new.
	self do: [:each | all addAll: (aBlock value: each)].
	^aClass withAll: all
]

{ #category : '*Collections-Protocol' }
Collection >> flatCollect: aBlock [
	^self flatCollect: aBlock as: self species
]

{ #category : '*Collections-Protocol' }
Collection >> select: selectBlock thenCollect: collectBlock [
	"Filter then map: what collect: answers for what select: kept.

	 This collected the mapped elements into an OrderedCollection and
	 handed them to `self species withAll:', and for a Dictionary, whose
	 do: yields its values, that is `Dictionary withAll:' of values, which
	 adds each as though it were an Association: `(Dictionary new at: 1
	 put: 2; yourself) select: [:v | true] thenCollect: [:v | v * 2]'
	 raised `key' not understood by a SmallInteger -- the fault
	 copyWithout:'s comment below describes (Bugs10 KERNA-11).  Written
	 as the two sends it means, the answer is the receiver's own
	 collect:'s, a Bag for a Dictionary, as this comment always said it
	 was, and a Pharo profile's Dictionary, whose collect: keeps the keys,
	 answers what Pharo answers.  The selected copy is one extra
	 collection, which is the price of an answer that never disagrees
	 with collect:."
	^(self select: selectBlock) collect: collectBlock
]

{ #category : '*Collections-Protocol' }
Collection >> collect: collectBlock thenSelect: selectBlock [
	"Map then filter: what select: keeps of what collect: answered.  Two
	 sends, for the reason select:thenCollect: gives (Bugs10 KERNA-11)."
	^(self collect: collectBlock) select: selectBlock
]

{ #category : '*Collections-Protocol' }
Collection >> reject: rejectBlock thenCollect: collectBlock [
	"The other half of select:thenCollect:.  Written through it rather than
	 beside it, so that a species that overrides one gets both."
	^self select: [:each | (rejectBlock value: each) not]
		thenCollect: collectBlock
]

{ #category : '*Collections-Protocol' }
Collection >> collect: collectBlock thenDo: doBlock [
	"Map, then run doBlock over each mapped value, and answer the RECEIVER.

	 The three thenDo: methods answer self and build nothing, which is what
	 separates them from their thenCollect: and thenSelect: siblings: the
	 point of them is a pass that allocates no intermediate collection.
	 Pharo answers the receiver from all three and its own tests check it --
	 `self assert: result equals: self collection' is the assertion in every
	 one -- so this is protocol and not an accident of do: answering self."
	self do: [:each | doBlock value: (collectBlock value: each)].
	^self
]

{ #category : '*Collections-Protocol' }
Collection >> select: selectBlock thenDo: doBlock [
	"Filter, then run doBlock over what passed.  Answers the receiver; see
	 collect:thenDo:."
	self do: [:each |
		(selectBlock value: each) ifTrue: [doBlock value: each]].
	^self
]

{ #category : '*Collections-Protocol' }
Collection >> reject: rejectBlock thenDo: doBlock [
	"Filter out, then run doBlock over what is left.  Answers the receiver;
	 see collect:thenDo:."
	^self select: [:each | (rejectBlock value: each) not] thenDo: doBlock
]

{ #category : '*Collections-Protocol' }
Collection >> sumNumbers: aBlock [
	"The sum of aBlock over my elements, and ZERO for an empty receiver.

	 That is the whole difference from inject:into: written out by hand, and
	 the reason Pharo has both this and sum:: sum: raises on an empty
	 collection, because the sum of nothing has no unit to be -- and this
	 one names the unit in its selector, so it can answer it."
	^self inject: 0 into: [:sum :each | sum + (aBlock value: each)]
]

{ #category : '*Collections-Protocol' }
Collection >> reduce: aBlock [
	"Fold with no initial value, the first element being the seed.

	 Collection, not SequenceableCollection: a Set has no order, and reduce:
	 is defined for it anyway because the block is meant to be associative.
	 Answering the elements in whatever order do: gives them is the honest
	 reading of that.

	 Answered through reduceLeft: rather than a do: loop of value:value:,
	 because the block need not take two arguments -- `reduce: [:a :b :c |
	 a + b + c]' folds three at a time, and a do: loop can only ever send
	 one selector."
	^self asOrderedCollection reduceLeft: aBlock
]

{ #category : '*Collections-Protocol' }
Collection >> includesAny: aCollection [
	"True if any element of that collection is one of mine."
	aCollection do: [:each | (self includes: each) ifTrue: [^true]].
	^false
]

{ #category : '*Collections-Protocol' }
Collection >> includesAll: aCollection [
	aCollection do: [:each | (self includes: each) ifFalse: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
Collection class >> newFrom: aCollection [
	"Build one of me from that collection.

	 The default is to add the elements one at a time, which is what most
	 classes want.  Dictionary overrides it, because an Association is a
	 pair to be unwrapped and not an element to be added."
	^self withAll: aCollection
]

{ #category : '*Collections-Protocol' }
Collection >> copyWith: anObject [
	"A copy of me with that added.

	 On Collection, not only on SequenceableCollection where 1983 puts it: a
	 Set and a Bag answer copyWith: too, and for them `added' means whatever
	 add: means -- absorbed for a Set, counted again for a Bag."
	| copy |
	copy := self copy.
	copy add: anObject.
	^copy
]

{ #category : '*Collections-Protocol' }
Collection >> copyWithout: anObject [
	"A copy of me with every occurrence of that removed.

	 Through reject: rather than by adding to `self species new', and the
	 difference is a Dictionary.  Its do: yields VALUES, so rebuilding it by
	 adding what do: gives adds values where associations belong -- the
	 dictionary then sends #key to a SmallInteger and the failure surfaces
	 nowhere near here.  reject: is the operation each class already
	 implements correctly for its own shape."
	^self reject: [:each | each = anObject]
]

{ #category : '*Collections-Protocol' }
Collection >> sequenceForIndexing [
	"Me, for a method about to index me element by element with at:.  A
	 LinkedList answers an Array of its links instead, because its at:
	 walks the chain from the head and indexing it costs the square of
	 its size (Bugs08 KERNA-25)."
	^self
]

{ #category : '*Collections-Protocol' }
Collection >> , aCollection [
	"My elements followed by that collection's.

	 For an unordered receiver `followed by' has no meaning beyond union
	 with repetition, which is what adding them one after another gives --
	 and is what a Bag's tests expect.

	 Through addAll:, Pharo's way, and not by adding what do: yields one
	 at a time.  A keyed collection that is not a Dictionary -- Pharo's
	 SmallDictionary -- inherits this, and its do: yields values: adding
	 them sent #key to a SmallInteger.  Its own addAll: takes a keyed
	 collection key by key (Bugs08 KERNB-3)."
	^self copy addAll: aCollection; yourself
]

{ #category : '*Collections-Protocol' }
Collection >> copyWithAll: aCollection [
	"A copy of me with every element of that collection added, as
	 addAll: adds them.  ArrayedCollection answers the two joined."
	^self copy addAll: aCollection; yourself
]

{ #category : '*Collections-Protocol' }
Collection >> copyWithoutFirstOccurrenceOf: anObject [
	"A copy of me without the first element equal to that one, and with
	 every other.  `First' is my order: for an unordered collection, one
	 of them."
	| done |
	done := false.
	^self reject: [:each |
		(done not and: [each = anObject]) and: [done := true]]
]

{ #category : '*Collections-Protocol' }
Collection >> copyWithoutFirst: anObject [
	"Pharo's older name for copyWithoutFirstOccurrenceOf:.  Not `without
	 my first element' -- that is allButFirst."
	^self copyWithoutFirstOccurrenceOf: anObject
]

{ #category : '*Collections-Protocol' }
Collection >> detect: aBlock ifFound: foundBlock ifNone: noneBlock [
	"Evaluate foundBlock with the first element for which aBlock is true
	 -- or with nothing, if it takes no argument -- and answer what it
	 answers; or noneBlock's value if there is none."
	self do: [:each | (aBlock value: each) ifTrue: [^foundBlock cull: each]].
	^noneBlock value
]

{ #category : '*Collections-Protocol' }
Collection >> detect: aBlock ifFound: foundBlock [
	"As detect:ifFound:ifNone:, answering nil when there is none."
	^self detect: aBlock ifFound: foundBlock ifNone: [nil]
]

{ #category : '*Collections-Protocol' }
Collection >> isEmptyOrNil [
	"Whether I am empty.  Object answers false and nil true, so the
	 question can be asked of something that may not be there yet."
	^self isEmpty
]

{ #category : '*Collections-Protocol' }
Collection >> asMultilineString [
	"My elements as Strings, one to a line: #(a b c) and 'abc' both give
	 a, b and c on lines of their own.  The line end is a carriage return,
	 which is what this system's text and a literal string written across
	 lines both use."
	^String new: self size * 2 streamContents: [:stream |
		self
			do: [:each | stream nextPutAll: each asString]
			separatedBy: [stream cr]]
]

{ #category : '*Collections-Protocol' }
Collection >> intersection: aCollection [
	"The elements I share with that collection, each once and in my order,
	 as a collection of my species.

	 Gathered into an OrderedCollection and handed to withAll:, as union:
	 below does.  It added to `self species new', and add: on a collection
	 of fixed size is shouldNotImplement -- an Array's species is Array, a
	 String's String, an Interval's Array -- so the commonest receiver, a
	 literal Array, failed at its first common element with `This message
	 is not appropriate for this object', and so did every String, Symbol,
	 ByteArray and Interval (Bugs08 KERNA-18).  Pharo answers `#(2 3)' and
	 `'bc'' for those, and so does this.  A Set notes what has been taken,
	 so a repeated element is taken once, as before, without a search of
	 what has been gathered; and the argument is asked through a Set of its
	 own elements, so a long Array argument is not walked once per element
	 of mine.  A Dictionary answers its own; see Dictionary>>intersection:."
	| members taken gathered |
	members := aCollection asSet.
	taken := Set new.
	gathered := OrderedCollection new.
	self do: [:each |
		((members includes: each) and: [(taken includes: each) not]) ifTrue: [
			taken add: each.
			gathered addLast: each]].
	^self species withAll: gathered
]

{ #category : '*Collections-Protocol' }
Collection >> union: aCollection [
	"Everything in either of us, without repetition.

	 The Set is sized for both of us before either goes in (Bugs08
	 KERNA-11; see Set>>makeRoomFor:).

	 Handed to withAll: as an Array, as Pharo hands it, unless my species
	 is a Set.  A keyed species that is not a Dictionary -- Pharo's
	 SmallDictionary -- builds itself with addAll:, which walks its
	 argument with keysAndValuesDo:; an Array answers that, index and
	 element, and a Set does not, so the union of two SmallDictionaries
	 was a doesNotUnderstand (Bugs08 KERNB-3).  A Set keeps the Set,
	 because Set>>addAll: makes room first for another Set and not for
	 an Array, and an Array of a Set's elements is in the order of its
	 table -- the order that, into a table still growing, is quadratic."
	| result |
	result := Set new: (self size + aCollection size) * 4 // 3 + 2.
	self do: [:each | result add: each].
	aCollection do: [:each | result add: each].
	^self species withAll: ((self species includesBehavior: Set)
		ifTrue: [result]
		ifFalse: [result asArray])
]

{ #category : '*Collections-Protocol' }
Collection >> difference: aCollection [
	"What I have that it does not."
	^self reject: [:each | aCollection includes: each]
]

{ #category : '*Collections-Protocol' }
Collection >> associationsDo: aBlock [
	"Evaluate aBlock with each of my elements, which are Associations.

	 A Dictionary answers this from its own storage.  A plain COLLECTION of
	 Associations has to answer it too, and the reason is not hypothetical:
	 Dictionary>>intersection: is `self species newFrom: (self associations
	 asSet intersection: ...)', so the intermediate is a Set of Associations
	 and newFrom: walks it with exactly this message."
	self do: aBlock
]

{ #category : '*Collections-Protocol' }
Collection >> copyWithoutAll: aCollection [
	"A copy of me with every element of that collection removed.
	 Through reject:, for the reason given at copyWithout: above."
	^self reject: [:each | aCollection includes: each]
]

{ #category : '*Collections-Protocol' }
Collection >> isCollection [
	^true
]

{ #category : '*Collections-Protocol' }
Collection >> addIfNotPresent: anObject [
	"Add it unless I already have it, and answer it either way.

	 Meaningless for a Set, which absorbs duplicates anyway, and not for a
	 Bag or an OrderedCollection -- which is why it is worth having on
	 Collection rather than being written off as a Set synonym."
	(self includes: anObject) ifFalse: [self add: anObject].
	^anObject
]

{ #category : '*Collections-Protocol' }
Collection >> asByteArray [
	"My elements as a ByteArray.  Every element must be an integer 0..255,
	 which is the point of asking: it fails loudly on anything else rather
	 than truncating."
	| bytes index |
	bytes := ByteArray new: self size.
	index := 0.
	self do: [:each | bytes at: (index := index + 1) put: each].
	^bytes
]

{ #category : '*Collections-Protocol' }
Collection >> collect: aBlock as: aClass [
	"Collect into a collection of that class rather than of my species.

	 `#(1 2 3) collect: [:e | e * 2] as: Set' -- the point being to choose
	 the answer's class at the call site instead of accepting whatever the
	 receiver's species happens to be."
	| result |
	result := OrderedCollection new.
	self do: [:each | result add: (aBlock value: each)].
	^aClass newFrom: result
]

{ #category : '*Collections-Protocol' }
Collection >> removeAllSuchThat: aBlock [
	"Remove every element the block accepts, and answer them, in a
	 collection of my species.

	 Gathered first and removed afterwards, because removing from a
	 collection while enumerating it is undefined for a Set -- the scan
	 relocates on every removal.

	 THE ANSWER IS WHAT WAS REMOVED (Bugs10 SIDE-25), as
	 OrderedCollection's is: 1983 gave that answer to the one class that
	 had the message, Path>>removeAllSuchThat: is built on it, and this
	 answered me, so the one selector answered two things by the class of
	 its receiver.  Pharo's answers the receiver, which its caller already
	 has; no sender in the library or in Pharo's packages here uses this
	 one's answer at all.

	 And the block sees every element, and the answer is made whole,
	 before the first removal, so that the block's own error, or one the
	 VM raises while it runs or while the answer is made, leaves me as I
	 was.  What is left is the removals, one remove:ifAbsent: each, which
	 is all a collection known only as a Collection offers: an error the
	 VM raises in one leaves some removed and the rest not.  The
	 collections of the library that come here and can remove -- Set and
	 IdentitySet, Bag, LinkedList -- each do the whole of it with nothing
	 that can be stopped halfway; see their own."
	| doomed removed |
	doomed := OrderedCollection new.
	self do: [:each | (aBlock value: each) ifTrue: [doomed add: each]].
	removed := self species new.
	doomed do: [:each | removed add: each].
	doomed do: [:each | self remove: each ifAbsent: [nil]].
	^removed
]

{ #category : '*Collections-Protocol' }
Collection >> addAll: aCollection [
	"1983's, guarded against being given myself.

	 `aCollection do: [:each | self add: each]' enumerates the argument
	 while adding to the receiver, and when they are the same object the
	 enumeration walks over what it is adding: an OrderedCollection of
	 1 2 3 answered 1 2 3 1 2 3 1, stopping only when its growth happened
	 to move the elements out from under the walk (Bugs3 B49).  What
	 `addAll: self' can only mean is `add every element I had', so the
	 argument is copied first, once, and the answer is still the argument
	 as 1983 promises.  OrderedCollection and SortedCollection have their
	 own addAll: and carry the same guard."
	aCollection == self ifTrue: [self addAll: self copy. ^aCollection].
	aCollection do: [:each | self add: each].
	^aCollection
]

{ #category : '*Collections-Protocol' }
Collection >> removeAll: aCollection [
	"1983's, guarded against being given myself.

	 Removing from the receiver while enumerating it is undefined for
	 every kind of collection here -- an OrderedCollection shifts the rest
	 down over the index being walked, so `removeAll: self' on 1 2 3 4
	 removed 1 and 3 and left 2 4 (Bugs3 B49); a Set relocates on every
	 removal.  The copy makes the enumeration walk something that stays
	 put, which is the same thing removeAllSuchThat: below does by
	 gathering first."
	aCollection == self ifTrue: [self removeAll: self copy. ^aCollection].
	aCollection do: [:each | self remove: each].
	^aCollection
]

{ #category : '*Collections-Protocol' }
Collection >> removeAllFoundIn: aCollection [
	"Remove whichever of that collection's elements I have, ignoring the
	 ones I do not -- which is the whole difference from removeAll:."
	aCollection do: [:each | self remove: each ifAbsent: [nil]].
	^aCollection
]

{ #category : '*Collections-Protocol' }
Collection >> printNameOn: aStream [
	"How I name myself before my elements.  Split out from printOn: so a
	 subclass can change the name and keep the listing, which is the mirror
	 of printElementsOn:."
	aStream nextPutAll: self class name article;
		nextPut: $ ;
		nextPutAll: self class name
]

{ #category : '*Collections-Protocol' }
Collection class >> newFromArray: anArray [
	"One of me built from that array, and the receiver decides what its
	 elements mean.

	 Through newFrom: and not withAll:, for the same reason as Collection>>as:
	 above: an Array of Associations means one thing to a Set and another to
	 a Dictionary, and only the class being built knows which.  Sent
	 withAll:, a Dictionary answered its addAll:, which reads an Array as a
	 KEYED collection -- index 1, index 2 -- and built `1 -> (#a->1)'.  The
	 result printed almost right and answered nil to `at: #a'."
	^self newFrom: anArray
]

{ #category : '*Collections-Protocol' }
Collection >> printOn: aStream [
	"My name, then my elements.

	 Split in two where 1983 has one method, because Pharo's collections
	 override the halves separately: Dictionary and SmallDictionary each
	 define printElementsOn: and neither defines printOn:, so with 1983's
	 single method their printing was simply never reached.  The name half
	 also carries the article -- `a Set(1 2 3 )', not `Set (1 2 3 )' -- which
	 is what the printing tests split on."
	self printNameOn: aStream.
	self printElementsOn: aStream
]

{ #category : '*Collections-Protocol' }
Collection >> printElementsOn: aStream [
	"My elements, parenthesised and space separated.

	 Factored out of printOn: in Pharo so that a subclass can keep the
	 element listing and change what surrounds it -- which is why the tests
	 send it directly rather than reading printString.

	 The maxPrint ceiling is 1983's and is kept: printing an unbounded
	 collection into a debugger transcript is how a slow inspector becomes a
	 hung one."
	| tooMany |
	tooMany := aStream position + self maxPrint.
	aStream nextPut: $(.
	self do: [:element |
		aStream position > tooMany
			ifTrue: [aStream nextPutAll: '...etc...)'. ^self].
		element printOn: aStream.
		aStream space].
	aStream nextPut: $)
]

{ #category : '*Collections-Protocol' }
Collection class >> <- anArray [
	"Literal-ish construction: `Set <- #(1 2 3)'.  Pharo's shorthand, and
	 the reason the lexer had to accept binary selectors longer than the two
	 characters Chapter 30 allows."
	^self newFromArray: anArray
]

{ #category : '*Collections-Protocol' }
Collection class >> empty [
	^self new
]

{ #category : '*Collections-Protocol' }
Collection >> do: aBlock without: anObject [
	"Every element except that one."
	self do: [:each | each = anObject ifFalse: [aBlock value: each]]
]

{ #category : '*Collections-Protocol' }
Collection >> maxSize [
	"The largest basicSize a collection of my kind may have.

	 1983 answers 65486 and says why in its own comment: `for VM3
	 interpreter DoradoST80Aug19'.  It is a sixteen-bit machine's limit,
	 written down in 1983 for a machine that no longer exists, and it is
	 wrong here by four orders of magnitude -- this object memory keeps an
	 object's size in a 32-bit field and its real ceiling is how much the
	 allocator will give.

	 It is not a dormant number.  A SharedQueue is an OrderedCollection
	 underneath, and OrderedCollection grows by doubling, so a queue that
	 reaches 32768 items asks for 65536 and is refused -- `unable to grow
	 this collection', raised inside Mutex>>critical:, inside ensure:,
	 while holding the lock.  Every other worker then blocks on a mutex
	 nobody will release.  test_parallel_lib queues workers x 2000 items,
	 so it passed at 32 workers and deadlocked at 40, and passed at 31 on
	 an idle machine while failing there under load -- which reads exactly
	 like a race and is a constant.

	 A billion rather than the 32-bit maximum: the point is to stop being
	 the binding limit, not to promise an allocation nothing could satisfy."
	^1073741823
]

{ #category : '*Collections-Protocol' }
Collection >> asSet [
	"1983's, a Set of my distinct elements, sized so that it never grows
	 while they go in.  1983 sized it at exactly my size, and a Set grows
	 at three quarters full: a Set of 8,192 Strings took ten times as long
	 to copy as one of 6,000 (Bugs08 KERNA-11; see Set>>makeRoomFor:)."
	| aSet |
	aSet := Set new: self size * 4 // 3 + 2.
	self do: [:each | aSet add: each].
	^aSet
]

{ #category : '*Collections-Protocol' }
Collection >> asBag [
	"1983's, a Bag of my elements, sized for them (Bugs08 KERNA-11; see
	 Set>>makeRoomFor:)."
	| aBag |
	aBag := Bag new: self size.
	self do: [:each | aBag add: each].
	^aBag
]

{ #category : '*Collections-Protocol' }
Collection >> errorNotFound [
	"An element asked for is not here (remove:, detect:, a Dictionary's
	 removeAssociation:): raised as NotFound, in 1983's words.

	 1983's is a plain `self error:', so `on: NotFound do:' never caught
	 a failed detect: or remove: (Bugs10 KERNA-13; see Dictionary>>
	 errorKeyNotFound).  NotFound is an Error, so `on: Error do:' still
	 catches it."
	^NotFound new collection: self; signal: 'Object is not in the collection.'
]
