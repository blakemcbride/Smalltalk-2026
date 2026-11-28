"
Two sorted collections holding the same elements are equal; a nil sortBlock
is the default one; reSort keeps equal elements in their order; a sorted
collection refuses to be told where an element goes; and every copy of one
keeps its sort block.

The last two are one fault seen from two sides (Bugs3 B45).  A
SortedCollection is an OrderedCollection whose order is decided by its
sortBlock, and 1983 stops only at:put: -- addFirst:, addLast:, addAllFirst:,
addAllLast:, add:before: and add:after: are inherited unchanged, so `addFirst:
9' on 1 2 3 answered 9 1 2 3 and the next add: did a binary search over a
sequence that was no longer sorted.  The 1983 image itself refuses those
adders with shouldNotImplement; only this file's sources lost it.

The copies are the other side.  copyFrom:to: (which is also shallowCopy,
first:, last:, allButFirst and allButLast), reverse, copyWithout: and
SequenceableCollection's `,' all build their answer with `self species new:'
and fill it with add: -- and `SortedCollection new:' has the DEFAULT block.
So `copyFrom: 1 to: 2' of a collection sorted descending answered one sorted
ascending, printed in an order its own block contradicts, and the next add:
put the element where the ascending block said.  copy, select:, reject: and
copyWith: were right all along, because they go through copyEmpty.
"
Extension { #name : 'SortedCollection' }

{ #category : '*Collections-Protocol' }
SortedCollection >> = aCollection [
	"Same class, same elements, same order.

	 1983 also requires `sortBlock = aSortedCollection sortBlock', and a
	 block's = is identity -- so two collections built separately, sorted
	 identically, holding identical elements, are never equal, because the
	 two [:a :b | a <= b] blocks are two objects.  That is a distinction
	 without a difference as far as the CONTENTS go, and it is not what any
	 later dialect means by =.

	 The sort block still matters for what a collection DOES; it just does
	 not make two collections with the same elements in the same order
	 unequal."
	self class == aCollection class ifFalse: [^false].
	self size = aCollection size ifFalse: [^false].
	1 to: self size do: [:i |
		(self at: i) = (aCollection at: i) ifFalse: [^false]].
	^true
]

{ #category : '*Collections-Protocol' }
SortedCollection >> sortBlock: aBlock [
	"Make aBlock my ordering, or the default `<=' when it is nil.

	 `SortedCollection sortBlock: nil' is how Pharo asks for the default
	 order, and it is what ported code writes; 1983 sent fixTemps to the
	 nil and the collection died in a doesNotUnderstand at its first add:
	 (Bugs3 B51).  fixTemps is kept because a BlockContext -- the bluebook
	 dialect's block -- still has to copy its home.

	 A Symbol is a sort block too: it answers value:value:, which is why
	 `sort: #<=' sorts, and it was refused only here, with `fixTemps' sent
	 to it (Bugs6 KERNA-22).

	 My elements are sorted by the new block before it is mine, and the
	 block and the order they are in change together.  This stored the
	 block and then sent reSort, whose copy, sort and stores all allocate
	 and activate -- and whose sort runs the new block, which may refuse
	 the elements it is given -- so an error there left me ordered by
	 one block and holding the other, and the next add: searched an order
	 that was not there (Bugs10 SIDE-12, found by the sweep for its
	 shape: under a table filled to within 600 entries of its ceiling, 15
	 of 40 trials of `sortBlock: [:a :b | a >= b]' left 1 2 3 with the
	 descending block).  Now the sorted Array is made first; then a store
	 and one run of primitive 105, which allocate, activate and refuse
	 nothing here, so an error leaves me as I was."
	| block ordered |
	block := aBlock isSymbol
		ifTrue: [aBlock]
		ifFalse: [(aBlock ifNil: [[:x :y | x <= y]]) fixTemps].
	lastIndex > firstIndex ifTrue: [ordered := self asArray sort: block].
	"From here on nothing allocates, activates or can be refused."
	sortBlock := block.
	ordered == nil ifFalse: [
		self basicReplaceFrom: firstIndex to: lastIndex with: ordered startingAt: 1]
]

{ #category : '*Collections-Protocol' }
SortedCollection >> hasDefaultSortBlock [
	"Whether my order is the default `<=': the block 1983's new: makes,
	 or the one sortBlock: makes for nil.  Known by the method the block
	 was made in, which is the one thing a block says about itself that a
	 copy of the text cannot."
	| home |
	sortBlock isNil ifTrue: [^true].
	sortBlock isSymbol ifTrue: [^false].
	home := [sortBlock method] on: Error do: [:e | e return: nil].
	^home == (SortedCollection class compiledMethodAt: #new:)
		or: [home == (SortedCollection compiledMethodAt: #sortBlock:)]
]

{ #category : '*Collections-Protocol' }
SortedCollection >> storeOn: aStream [
	"Text that reads back as me -- or a refusal.

	 1983 wrote `((SortedCollection new) add: 3; add: 2; add: 1; yourself)'
	 whatever the sort block, and the text read back ascending for a
	 collection that was descending (Bugs6 KERNA-16).  The default order
	 stores as it did; a Symbol stores as `sortBlock: #sym'; any other
	 block is refused, since a block has no storeString and text that
	 reads back as a different collection is worse than none."
	| noneYet |
	self hasDefaultSortBlock ifTrue: [^super storeOn: aStream].
	sortBlock isSymbol ifFalse: [
		^self error: 'a SortedCollection with a sort block of its own cannot be stored: the block has no source to write'].
	aStream nextPutAll: '((SortedCollection sortBlock: '.
	sortBlock storeOn: aStream.
	aStream nextPut: $).
	noneYet := true.
	self do: [:each |
		noneYet ifTrue: [noneYet := false] ifFalse: [aStream nextPut: $;].
		aStream nextPutAll: ' add: '.
		aStream store: each].
	noneYet ifFalse: [aStream nextPutAll: '; yourself'].
	aStream nextPut: $)
]

{ #category : '*Collections-Protocol' }
SortedCollection >> addNoSort: anObject [
	"Put anObject at the end, out of order, and answer it.  For filling
	 a collection fast and sorting it once with reSort, which is what
	 Pharo's SmallDictionary>>keysSortedSafely does (Bugs08 KERNB-3).
	 Until reSort the collection is not in order, and add: and
	 indexOf: are wrong in it."
	^super addLast: anObject
]

{ #category : '*Collections-Protocol' }
SortedCollection >> reSort [
	"Put my elements back in order, by a sort that leaves elements the
	 block calls equal in the order they were in.

	 1983's reSort is a quicksort over the underlying Array, and addAll:
	 uses it whenever the addition is large -- which asSortedCollection:
	 always is.  So `sort:' and `sorted:' in this library, both of which
	 came through here, and asSortedCollection: itself, all shuffled
	 elements the block ranked equal: pairs sorted by their first element
	 came back with their second elements in a different order every time
	 the size changed (Bugs3 B51).  A merge sort keeps them as they were,
	 provided the block answers true for equal elements, as `<=' does; a
	 strict `<' says equal elements may go either way, and gets that.

	 The elements are sorted in an Array and put back between firstIndex
	 and lastIndex, which costs one Array and is simpler than merging in
	 place in a collection whose storage starts wherever firstIndex says.

	 Put back in one primitive.  They went back a basicAt:put: at a time
	 inside `1 to: ordered size do:', which is a send with a block, and
	 every turn of it an activation that can be refused: an OutOfMemory
	 or a RecursionDepthExceeded there left some slots sorted and the
	 rest as they were, an element twice and another gone (Bugs10
	 SIDE-12).  Primitive 105 between my own indices and an Array of the
	 same size cannot refuse, so once the sort has run I am all sorted
	 or, if it did not, as I was."
	| ordered |
	self size <= 1 ifTrue: [^self].
	ordered := self asArray sort: sortBlock.
	self basicReplaceFrom: firstIndex to: lastIndex with: ordered startingAt: 1
]

{ #category : '*Collections-Protocol' }
SortedCollection >> grow [
	"Become larger, with my elements in the order they are in and the sort
	 block I have.

	 Bugs07 X-9.  1983's filled the larger collection with `newSelf
	 addAll: self', and addAll: of more than a third of the receiver's
	 size appends and re-sorts -- so every growth sorted again a
	 collection that was in order already: a whole merge sort, the sort
	 block called for every comparison in it, a dozen times on the way to
	 twenty thousand elements added one at a time.  And under a strict
	 block, which leaves the order of equal elements to the sort, a
	 growth put them in another order: (0->9) (0->6) (0->3) came out
	 (0->3) (0->6) (0->9) with nothing added in between.  They are in
	 order, so they are copied, in one primitive, and the block is not
	 called."
	| newSelf |
	newSelf := self species new: self size + self growSize.
	newSelf setSortBlock: sortBlock slotsOf: self from: firstIndex to: lastIndex.
	self become: newSelf
]

{ #category : '*Collections-Protocol' }
SortedCollection >> setSortBlock: aBlock slotsOf: aCollection from: first to: last [
	"Private, for grow, sent to a new and empty collection: take aBlock as
	 my sort block as it is -- it was made one already, and sortBlock:
	 would re-sort -- and aCollection's slots first to last, indices into
	 its underlying Array, as my elements, in that order, from the start
	 of mine."
	sortBlock := aBlock.
	firstIndex := 1.
	lastIndex := last - first + 1.
	lastIndex > 0 ifTrue: [
		self basicReplaceFrom: 1 to: lastIndex with: aCollection startingAt: first]
]

{ #category : '*Collections-Protocol' }
SortedCollection >> addFirst: newObject [
	"Where an element goes is the sortBlock's decision, not the caller's.
	 The class's own add: and addAll: reach OrderedCollection's addLast:
	 with a super send, which this does not intercept."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> addLast: newObject [
	"See addFirst:."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> addAllFirst: aCollection [
	"See addFirst:."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> addAllLast: aCollection [
	"See addFirst:."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> add: newObject before: oldObject [
	"See addFirst:."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> add: newObject after: oldObject [
	"See addFirst:."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> add: newObject beforeIndex: anIndex [
	"See addFirst:.

	 Refused here BY NAME, where it used to be refused by accident.  The
	 index adders are OrderedCollection's, added by this system rather
	 than 1983's, and they used to reach addLast: on their way to doing
	 the work -- so the refusal above caught them without ever being
	 asked to.  Then insert:before: was rewritten to shift the nearer end
	 rather than always the front (Bugs4 COLL-2) and stopped sending
	 addLast: at all, and `add: 9 beforeIndex: 1' on a sorted collection
	 quietly put a 9 at the front of it.  A rule that holds because of
	 how something is implemented holds until somebody implements it
	 differently."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> add: newObject afterIndex: anIndex [
	"See add:beforeIndex:."
	self shouldNotImplement
]

{ #category : '*Collections-Protocol' }
SortedCollection >> addAll: aCollection [
	"1983's, guarded against being given myself.

	 1983 takes the fast path for a large argument -- addLast: each element
	 and re-sort -- and enumerating myself while appending to myself does
	 not stop where the elements stopped: 1 2 3 answered 1 1 1 2 2 3 3
	 (Bugs3 B49).  A copy is what the caller meant.

	 And the fast path sorts before it stores.  It appended the elements
	 and then sent reSort, and between the two I was not in order: an
	 OutOfMemory or a RecursionDepthExceeded at an append, at reSort's
	 copy or sort or stores -- or an element the block refuses to
	 compare, `addAll: #(5 nil 4)' -- left the elements appended and
	 unsorted, and the next add: searched an order that was not there
	 (Bugs10 SIDE-12, found by the sweep for its shape: under a table
	 filled to within 600 entries of its ceiling, 17 of 40 trials of
	 `addAll: #(4 2)' on 1 3 5 left 1 3 5 4 2 or 1 3 5 4).  Now my
	 elements and the new ones are sorted together in an Array first --
	 the same elements in the same order as before, so the same stable
	 sort gives the same answer -- and then put in place: where my slots
	 from firstIndex on hold them, or ending at my last slot, the range
	 holding every slot I used and so leaving none behind, each one run
	 of primitive 105 and the stores into my indices, none of which
	 allocates, activates or can be refused; or, when I am too small, by
	 becoming a larger collection filled from the Array, as grow does.
	 So an error leaves me as I was, and the slow path's adds each leave
	 me in order."
	| ordered size room |
	aCollection == self ifTrue: [self addAll: self copy. ^aCollection].
	aCollection size > (self size // 3)
		ifFalse: ["Faster to add the elements individually in their proper places"
			aCollection do: [:each | self add: each].
			^aCollection].
	"Faster to add the new elements and resort"
	ordered := (self asArray , aCollection asArray) sort: sortBlock.
	size := ordered size.
	room := self basicSize.
	size > room ifTrue: [
		self become: ((self species new: size + self growSize)
			setSortBlock: sortBlock slotsOf: ordered from: 1 to: size;
			yourself).
		^aCollection].
	"From here on nothing allocates, activates or can be refused."
	firstIndex + size - 1 <= room
		ifTrue: [
			self basicReplaceFrom: firstIndex to: firstIndex + size - 1 with: ordered startingAt: 1.
			lastIndex := firstIndex + size - 1]
		ifFalse: [
			self basicReplaceFrom: room - size + 1 to: room with: ordered startingAt: 1.
			firstIndex := room - size + 1.
			lastIndex := room].
	^aCollection
]

{ #category : '*Collections-Protocol' }
SortedCollection >> copyFrom: startIndex to: endIndex [
	"Those of my elements, in my order, in a collection with my block.

	 Through copyEmpty, which is how a copy keeps its sortBlock; 1983's
	 `self species new:' has the default one.  This is also shallowCopy,
	 first:, last:, allButFirst and allButLast, all of which are written on
	 copyFrom:to:.  The elements are handed to addAll: as one Array, which
	 takes them by the append-and-resort path: appended in the right order
	 already, so the sort has nothing to move, where add: one at a time
	 would shift the whole collection down for each element."
	| copy |
	copy := self copyEmpty.
	endIndex < startIndex ifTrue: [^copy].
	copy addAll: ((startIndex to: endIndex) collect: [:index | self at: index]).
	^copy
]

{ #category : '*Collections-Protocol' }
SortedCollection >> reverse [
	"My elements in the opposite order, in a collection that will KEEP
	 them that way: its block is mine with its arguments swapped, so the
	 next add: lands where a reversed sequence says it should.

	 1983's answer was `self species new' filled with add:, which sorts the
	 elements ascending again -- the reverse of a descending collection was
	 itself, and the reverse of an ascending one was ascending too.

	 The block was then mine NEGATED, Squeak's answer, which is strict
	 where mine is not: for two elements that sort equal under a <= block
	 -- 1983's default, and every block that sorts records by one field --
	 the negation answers false both ways, so the stable resort put the
	 reversed pair back in its original order.  Records sorted by key as
	 (0->1 0->2 1->3) reversed to (1->3 0->1 0->2), and `s reverse reverse
	 = s' was false, the one property this comment claimed (Bugs10
	 KERNA-17).  Swapped, the block is non-strict exactly where mine is,
	 so ties keep the reversed order the resort is handed, and swapping
	 twice is my block again.  It holds my block, not me, so a later
	 sortBlock: of mine does not reach into the copy."
	| block reversed |
	block := sortBlock.
	reversed := self species sortBlock: [:a :b | block value: b value: a].
	reversed addAll: self asArray reverse.
	^reversed
]

{ #category : '*Collections-Protocol' }
SortedCollection >> , aCollection [
	"A copy of me with that collection's elements added -- in MY order,
	 which is the only order I have.

	 SequenceableCollection's `,' is copyReplaceFrom:to:with:, which for an
	 OrderedCollection builds `self species new:' and add:s into it -- the
	 default block again.  The library's Collection>>, does the right thing
	 (copy, then add each) and is exactly what this says; it is here
	 because the 1983 SequenceableCollection method sits between the two
	 in the hierarchy and wins."
	| joined |
	joined := self copy.
	joined addAll: aCollection.
	^joined
]

{ #category : '*Collections-Protocol' }
SortedCollection >> copyWithout: oldElement [
	"A copy of me without every element equal to that one, keeping my
	 block.  1983's OrderedCollection version goes through `self species
	 new:'; reject: goes through copyEmpty, which is the whole difference."
	^self reject: [:each | each = oldElement]
]

{ #category : '*Collections-Protocol' }
SortedCollection >> sorted: aBlock [
	"A SortedCollection of my elements ordered by that block.

	 SequenceableCollection>>sorted: builds the answer out of the
	 receiver's species, and `SortedCollection new' has the DEFAULT sort
	 block -- so a collection filled with add: would be re-sorted by `<='
	 and `sorted: [:a :b | a > b]' would answer an ASCENDING collection,
	 which is the same fault the copies in this file were fixed for (Bugs3
	 B45) arriving by another road.  Sorting by a block means the answer
	 is ordered by that block; the only SortedCollection that is, is one
	 whose sortBlock IS that block."
	^(SortedCollection sortBlock: aBlock) addAll: self; yourself
]

{ #category : '*Collections-Protocol' }
SortedCollection >> with: aCollection collect: aBlock [
	"Element by element, in step, answered in an OrderedCollection --
	 which is what collect: answers here, and for the same reason.

	 The inherited method gathers the answers and hands them to
	 speciesFilledWith:, and my species is SortedCollection, so the
	 answers were SORTED: `#(1 2 3) asSortedCollection with: #(30 20 10)
	 collect: [:a :b | b]' answered 10 20 30, the pairing with my
	 elements lost, and answers that cannot be compared with <= -- nil,
	 say -- raised a doesNotUnderstand from inside the sort (Bugs5
	 KERN-9).  What a block computes from my elements is not ordered by
	 my sortBlock; 1983's SortedCollection>>collect: says exactly this and
	 answers an OrderedCollection, and this answers the same thing in the
	 same order."
	| answers |
	aCollection size = self size
		ifFalse: [^self error: 'collections are not the same size'].
	answers := OrderedCollection new: self size.
	1 to: self size do: [:i |
		answers addLast: (aBlock value: (self at: i) value: (aCollection at: i))].
	^answers
]
