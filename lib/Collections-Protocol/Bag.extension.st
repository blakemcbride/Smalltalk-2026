"
The third member of the family, given the comparison the other two have.

Set>>= and Set>>hash were added to lib/Collections-Protocol/Collection's
extension for one reason: 1983 leaves a Set with Object's identity =, so two
Sets built the same way are never equal.  Dictionary compares structurally
too.  Bag -- the third unordered collection, holding the same elements at
the same multiplicities -- still answered Object>>=:

	(Bag withAll: #(1 1 2)) = (Bag withAll: #(1 1 2))       false

so no Bag could be a Dictionary key or a Set element, and `assert: x equals:
y' on two Bags could only fail.

add:withOccurrences: is here for a different reason.  It took any Integer,
including a negative one, and stored it -- so `(Bag new add: 3
withOccurrences: -2; yourself) size' answered -2, a collection with fewer
than no elements in it.  Every count in a Bag is a count of times something
was added; there is no adding a thing minus twice.
"
Extension { #name : 'Bag' }

{ #category : '*Collections-Protocol' }
Bag >> = aCollection [
	"Same class, same elements, same number of each.

	 Through occurrencesOf: rather than by comparing the two dictionaries,
	 because a Bag's dictionary is private and two Bags that agree about
	 every element and count are equal however each got there."
	self == aCollection ifTrue: [^true].
	self class == aCollection class ifFalse: [^false].
	self size = aCollection size ifFalse: [^false].
	contents keysAndValuesDo: [:element :count |
		(aCollection occurrencesOf: element) = count ifFalse: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
Bag >> hash [
	"Derived from my elements and their counts, so that it agrees with =.

	 Combined with bitXor:, which is commutative, because a Bag has no
	 order; the count is mixed into each element's hash rather than
	 xor-ed separately, so that two elements swapping counts is a
	 different Bag with a different hash."
	| h |
	h := self size hash.
	contents keysAndValuesDo: [:element :count |
		h := h bitXor: ((element hash bitAnd: 16rFFFFFFFF) + (count * 31))].
	^h bitAnd: 16rFFFFFFF
]

{ #category : '*Collections-Protocol' }
Bag >> add: newObject withOccurrences: anInteger [
	"1983's, refusing a count below zero.

	 Zero is allowed and does nothing, which is what `add: x withOccurrences:
	 n' means when n is the size of something empty."
	anInteger < 0 ifTrue: [
		^self error: 'a Bag cannot hold an element ', anInteger printString,
			' times'].
	anInteger = 0 ifTrue: [^newObject].
	(self includes: newObject)
		ifTrue: [contents at: newObject put: anInteger + (contents at: newObject)]
		ifFalse: [contents at: newObject put: anInteger].
	^newObject
]

{ #category : '*Collections-Protocol' }
Bag >> postCopy [
	"Give the copy a dictionary of its own.

	 A Bag is one instance variable, the Dictionary from element to count,
	 and a shallow copy shares it: `s2 := s copy. s2 add: 2' counted the 2
	 in s as well, and `s2 remove: 1' took it out of both (Bugs3 B43).
	 Set and OrderedCollection copies were already independent; this was
	 the one unordered collection whose copy was not.  Dictionary>>postCopy
	 makes the inner copy's Associations its own, so the two counts really
	 are two."
	super postCopy.
	contents := contents copy
]

{ #category : '*Collections-Protocol' }
Bag class >> new: anInteger [
	"An empty Bag with room for anInteger different elements before it
	 grows -- elements, as in Pharo, not slots: its dictionary is made
	 `new: anInteger * 4 // 3 + 2' (Bugs08 KERNA-11; see
	 Set>>makeRoomFor:)."
	^self new roomFor: anInteger
]

{ #category : '*Collections-Protocol' }
Bag >> roomFor: anInteger [
	"Private: replace my empty dictionary with one of the same kind that
	 holds anInteger keys without growing; answer myself."
	contents := contents species new: anInteger * 4 // 3 + 2
]

{ #category : '*Collections-Protocol' }
Bag >> select: aBlock [
	"Collection's, into a Bag sized for all my different elements (Bugs08
	 KERNA-11; see Set>>makeRoomFor:)."
	| newCollection |
	newCollection := self species new: contents size.
	self do: [:each | (aBlock value: each) ifTrue: [newCollection add: each]].
	^newCollection
]

{ #category : '*Collections-Protocol' }
Bag >> collect: aBlock [
	"Collection's, into a Bag sized for all my different elements (Bugs08
	 KERNA-11; see Set>>makeRoomFor:)."
	| newCollection |
	newCollection := self species new: contents size.
	self do: [:each | newCollection add: (aBlock value: each)].
	^newCollection
]

{ #category : '*Collections-Protocol' }
Bag >> asBag [
	"A new Bag of my elements at my counts, sized for them and filled a
	 count at a time rather than an occurrence at a time (Bugs08 KERNA-11;
	 see Set>>makeRoomFor:)."
	| aBag |
	aBag := Bag new: contents size.
	contents keysAndValuesDo: [:element :count |
		aBag add: element withOccurrences: count].
	^aBag
]

{ #category : '*Collections-Protocol' }
Bag >> removeAllSuchThat: aBlock [
	"Remove every occurrence aBlock accepts and answer them, in a Bag, as
	 Collection>>removeAllSuchThat: answers.

	 With nothing that can be stopped halfway (Bugs10 SIDE-25).
	 Collection's took the accepted occurrences out one remove:ifAbsent:
	 at a time, and an error the VM raised at one left some taken and the
	 rest not.  Here the block is asked once for each occurrence, as do:
	 would ask it, and the answer and a new table of what is kept are made
	 from what it said; then the table is mine, in one store."
	| accepted removed kept |
	accepted := contents species new: contents size.
	removed := self species new.
	contents keysAndValuesDo: [:element :count | | n |
		n := 0.
		count timesRepeat: [(aBlock value: element) ifTrue: [n := n + 1]].
		n > 0 ifTrue: [
			accepted at: element put: n.
			removed add: element withOccurrences: n]].
	accepted isEmpty ifTrue: [^removed].
	kept := contents species new: contents size.
	contents keysAndValuesDo: [:element :count | | n |
		n := count - (accepted at: element ifAbsent: [0]).
		n > 0 ifTrue: [kept at: element put: n]].
	contents := kept.
	^removed
]
