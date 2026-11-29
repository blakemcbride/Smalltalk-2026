"
A queue is itself and nothing else: LinkedList compares and hashes by identity.

LinkedList is a SequenceableCollection, so it inherited
SequenceableCollection>>= -- same species, same size, element by element --
and that is the wrong contract for what a LinkedList IS here.  Semaphore is
one, and a Semaphore's `elements' are the processes waiting on it at this
instant: they arrive and leave from other threads, and two Semaphores that
nobody is waiting on are both empty.  `Semaphore new = Semaphore new'
answered TRUE, which has been so since 1983 and did no harm only because
LinkedList had Object's identity hash, so a Set could still hold both.

Giving SequenceableCollection a structural hash -- which is what a
sequenceable collection with a structural = has to have -- would have made
the two agree in the wrong direction: two fresh Semaphores would have become
one element of a Set, and a Semaphore's hash would have changed every time a
process waited on it or was woken.  A hashed collection cannot hold a key
whose hash moves under it.

So the pair is fixed here rather than half-fixed there.  A LinkedList is
equal to itself alone, and hashes as itself, which is what every user of one
in this system already assumed.

The adders, at:, and copy are here too, for a different reason: 1983's
LinkedList trusted whatever it was handed.  A Link added twice pointed at
itself and size never returned; a non-Link went into the chain and the next
walk was a doesNotUnderstand; at: indexed the list object's own slots; and
copy shared one chain between two lists (Bugs3 B51).  checkLink: says what
is refused and why the last link of another list cannot be.
"
Extension { #name : 'LinkedList' }

{ #category : '*Collections-Protocol' }
LinkedList >> = anObject [
	"Identity.  See the comment above: my contents are a queue, not a value."
	^self == anObject
]

{ #category : '*Collections-Protocol' }
LinkedList >> hash [
	"My identity hash, which is what Object would have answered.

	 Object>>hash's body, written out, because SequenceableCollection>>hash
	 now stands between us and there is no way to reach past it by name."
	<primitive: 75>
	^self identityHash
]

{ #category : '*Collections-Protocol' }
LinkedList >> addFirst: aLink [
	"Add aLink at my front, if it is a Link that is not already in a
	 list.  See checkLink: for what happened when it was not."
	self checkLink: aLink.
	self isEmpty ifTrue: [lastLink := aLink].
	aLink nextLink: firstLink.
	firstLink := aLink.
	^aLink
]

{ #category : '*Collections-Protocol' }
LinkedList >> addLast: aLink [
	"Add aLink at my end, if it is a Link that is not already in a list.
	 See checkLink: for what happened when it was not."
	self checkLink: aLink.
	self isEmpty
		ifTrue: [firstLink := aLink]
		ifFalse: [lastLink nextLink: aLink].
	lastLink := aLink.
	^aLink
]

{ #category : '*Collections-Protocol' }
LinkedList >> checkLink: aLink [
	"Refuse what 1983 accepted and was broken by.

	 A LinkedList is a chain of Links, each pointing at the next, and it
	 has no other record of what it holds -- size walks the chain.  So
	 adding something that is not a Link put an object into the chain
	 that could not answer nextLink, and the next size or do: was a
	 doesNotUnderstand; and adding a Link that was ALREADY the last one
	 pointed it at itself, after which size never returned at all (Bugs3
	 B51).  A Link is in a list when its nextLink is set, or when it is
	 my last -- the last link of some OTHER list has nextLink nil and
	 cannot be told from a free one, which is what a singly linked list
	 costs; a Link that remove: has taken out has nextLink nil again and
	 may come back."
	(aLink isKindOf: Link)
		ifFalse: [^self error: 'a LinkedList holds Links, not a ' , aLink class name].
	(aLink nextLink notNil or: [aLink == lastLink])
		ifTrue: [^self error: 'that Link is already in a list']
]

{ #category : '*Collections-Protocol' }
LinkedList >> at: index [
	"The index-th Link, walking the chain, since there is no other way to
	 the middle of one.  1983 left this to Object>>at:, which indexes the
	 receiver's own slots, of which a LinkedList has none past its two
	 named ones -- so at: 1 was a SubscriptOutOfBounds (Bugs3 B51)."
	| link |
	index < 1 ifTrue: [^self errorSubscriptBounds: index].
	link := firstLink.
	index - 1 timesRepeat: [link isNil ifTrue: [^self errorSubscriptBounds: index]. link := link nextLink].
	link isNil ifTrue: [^self errorSubscriptBounds: index].
	^link
]

{ #category : '*Collections-Protocol' }
LinkedList >> copy [
	"A new list of copies of my Links.

	 The Links have to be copied, not shared: a Link's nextLink is its
	 place in ONE chain, so a shallow copy of the list -- which is what
	 Object>>copy gave -- had two lists over one chain, and adding to
	 either altered both.  Each copy has its nextLink cleared before it
	 is added, which is what addLast: now requires of a Link."
	| copy |
	copy := self species new.
	self do: [:each | copy addLast: (each shallowCopy nextLink: nil; yourself)].
	^copy
]

{ #category : '*Collections-Protocol' }
LinkedList >> do: aBlock [
	"Evaluate aBlock with each of my links, first to last -- the last
	 being the one that was last when the walk began.

	 1983's followed nextLink until it found nil, so a block that added a
	 link was always one ahead of the walk and the walk never ended
	 (Bugs08 KERNA-21); the manual's rule for a collection changed inside
	 its own do: is that the walk is bounded when it starts, which Bugs6
	 KERNA-20 made true for OrderedCollection and this makes true here.
	 The bound is the link, not a count, because size walks the whole
	 chain and the walk would then cost two.  What a block that removes
	 links sees is unspecified, as the manual says: a walk past a removed
	 last link runs to the end of the chain as it then stands."
	| aLink last |
	last := lastLink.
	aLink := firstLink.
	[aLink == nil] whileFalse: [
		aBlock value: aLink.
		aLink == last ifTrue: [^self].
		aLink := aLink nextLink]
]

{ #category : '*Collections-Protocol' }
LinkedList >> collect: aBlock [
	"An OrderedCollection of the answers, as Pharo gives for a LinkedList:
	 the SequenceableCollection method builds its answer with `species
	 new:', which no LinkedList has, so collect:, select:, reject:,
	 reverse, first:, copyFrom:to: and , all died with `a primitive has
	 failed' (Bugs6 KERNA-21).  An OrderedCollection holds whatever the
	 block answers; a LinkedList could hold only Links, and adding a Link
	 to a second list unlinks it from the first."
	^self asOrderedCollection collect: aBlock
]

{ #category : '*Collections-Protocol' }
LinkedList >> select: aBlock [
	"An OrderedCollection of the links that pass; see collect:."
	^self asOrderedCollection select: aBlock
]

{ #category : '*Collections-Protocol' }
LinkedList >> reject: aBlock [
	"An OrderedCollection of the links that do not pass; see collect:."
	^self asOrderedCollection reject: aBlock
]

{ #category : '*Collections-Protocol' }
LinkedList >> reverse [
	"An OrderedCollection of my links, last first; see collect:."
	^self asOrderedCollection reverse
]

{ #category : '*Collections-Protocol' }
LinkedList >> first: anInteger [
	"An OrderedCollection of my first anInteger links; see collect:."
	^self asOrderedCollection first: anInteger
]

{ #category : '*Collections-Protocol' }
LinkedList >> copyFrom: start to: stop [
	"An OrderedCollection of my links from start to stop; see collect:."
	^self asOrderedCollection copyFrom: start to: stop
]

{ #category : '*Collections-Protocol' }
LinkedList >> , aCollection [
	"An OrderedCollection of my links then aCollection's elements; see
	 collect:.  The elements are added with addAll:, which walks
	 aCollection with do:; OrderedCollection>>, copies them by index, and
	 when aCollection is a LinkedList too every at: walked its chain from
	 the head (Bugs08 KERNA-13; see asArray)."
	^self asOrderedCollection addAll: aCollection; yourself
]

{ #category : '*Collections-Protocol' }
LinkedList >> copyWith: newElement [
	"An OrderedCollection of my links then newElement; see collect:.
	 SequenceableCollection's makes `self species new: self size + 1',
	 which no LinkedList has, and died with `a primitive has failed'
	 (Bugs08 KERNA-25)."
	^self asOrderedCollection addLast: newElement; yourself
]

{ #category : '*Collections-Protocol' }
LinkedList >> with: aCollection collect: aBlock [
	"An OrderedCollection of aBlock's answers for my links and
	 aCollection's elements in step; see collect:.  The inherited method
	 fills a collection of my species with the answers, and a block that
	 answers my own links -- `[:a :b | a]' -- tried to add each to a second
	 list: `that Link is already in a list' (Bugs08 KERNA-25)."
	^self asOrderedCollection with: aCollection collect: aBlock
]

{ #category : '*Collections-Protocol' }
LinkedList >> sequenceForIndexing [
	"My links in an Array: at: on me walks the chain from its head, so a
	 method that indexes another collection element by element reads a
	 LinkedList through this once instead (Bugs08 KERNA-25)."
	^self asArray
]

{ #category : '*Collections-Protocol' }
LinkedList >> asArray [
	"My links in an Array, walked once.

	 SequenceableCollection's asArray, indexOf:ifAbsent:, doWithIndex:,
	 withIndexDo:, keysAndValuesDo:, reverseDo:, findFirst: and findLast:
	 are loops over at:, which is O(1) in an Array and walks the chain from
	 the head here, so each of them was quadratic: on 4,000 links asArray,
	 indexOf:, doWithIndex: and reverseDo: took five seconds each where
	 do: took five milliseconds (Bugs08 KERNA-13).  Each is written again
	 below over do:, the one walk a LinkedList has."
	| result index |
	result := Array new: self size.
	index := 0.
	self do: [:each | result at: (index := index + 1) put: each].
	^result
]

{ #category : '*Collections-Protocol' }
LinkedList >> indexOf: anElement ifAbsent: exceptionBlock [
	"The index of my first link equal to anElement, or exceptionBlock's
	 value: one walk.  See asArray."
	| index |
	index := 0.
	self do: [:each |
		index := index + 1.
		each = anElement ifTrue: [^index]].
	^exceptionBlock value
]

{ #category : '*Collections-Protocol' }
LinkedList >> doWithIndex: aBlock [
	"aBlock with each link and its index, in one walk.  See asArray."
	| index |
	index := 0.
	self do: [:each | aBlock value: each value: (index := index + 1)]
]

{ #category : '*Collections-Protocol' }
LinkedList >> withIndexDo: aBlock [
	"doWithIndex:, by its Pharo name."
	self doWithIndex: aBlock
]

{ #category : '*Collections-Protocol' }
LinkedList >> keysAndValuesDo: aBlock [
	"aBlock with each index and its link -- the index first, as
	 SequenceableCollection's -- in one walk.  See asArray."
	| index |
	index := 0.
	self do: [:each | aBlock value: (index := index + 1) value: each]
]

{ #category : '*Collections-Protocol' }
LinkedList >> reverseDo: aBlock [
	"aBlock with each link, last first: the chain runs one way only, so it
	 is walked once into an Array and the Array backwards.  See asArray."
	self asArray reverseDo: aBlock
]

{ #category : '*Collections-Protocol' }
LinkedList >> findFirst: aBlock [
	"The index of my first link for which aBlock is true, or 0: one walk.
	 See asArray."
	| index |
	index := 0.
	self do: [:each |
		index := index + 1.
		(aBlock value: each) ifTrue: [^index]].
	^0
]

{ #category : '*Collections-Protocol' }
LinkedList >> findLast: aBlock [
	"The index of my last link for which aBlock is true, or 0: one walk,
	 remembering the last that passed.  See asArray."
	| index found |
	index := 0.
	found := 0.
	self do: [:each |
		index := index + 1.
		(aBlock value: each) ifTrue: [found := index]].
	^found
]

{ #category : '*Collections-Protocol' }
LinkedList >> remove: aLink ifAbsent: aBlock [
	"Remove aLink from the receiver.  If it is not there, answer the
	 result of evaluating aBlock.

	 1983's, asking first that aLink be a Link: `remove: nil ifAbsent:'
	 on an empty list found nil == firstLink true and sent nextLink to
	 nil (Bugs6 KERNA-21)."
	| tempLink |
	(aLink isKindOf: Link) ifFalse: [^aBlock value].
	aLink == firstLink
		ifTrue: [firstLink := aLink nextLink.
				aLink == lastLink
					ifTrue: [lastLink := nil]]
		ifFalse: [tempLink := firstLink.
				[tempLink == nil ifTrue: [^aBlock value].
				 tempLink nextLink == aLink]
					whileFalse: [tempLink := tempLink nextLink].
				tempLink nextLink: aLink nextLink.
				aLink == lastLink
					ifTrue: [lastLink := tempLink]].
	aLink nextLink: nil.
	^aLink
]

{ #category : '*Collections-Protocol' }
LinkedList >> removeAllSuchThat: aBlock [
	"Remove every link aBlock accepts and answer them, in a list of my
	 species, in the order they were in, as Collection>>removeAllSuchThat:
	 answers.

	 With nothing that can be stopped halfway (Bugs10 SIDE-25).
	 Collection's took the accepted links out one remove:ifAbsent: at a
	 time, each a walk and three stores, and an error the VM raised at one
	 left some out and the rest in.  Here the block is asked about every
	 link, and my links and its answers are kept in two Arrays; then the
	 two chains -- what I keep and what is answered -- are relinked in one
	 walk of those Arrays, with instVarAt:put: on each link and stores into
	 the two lists, none of which allocates, activates or can be refused:
	 a link's nextLink: is a send and is not used for it.  A block that
	 changes me while it is asked is answered as Collection answers, a link
	 at a time, from what I hold when it is done."
	| all marks removed link n i firstKept lastKept firstGone lastGone same |
	all := OrderedCollection new.
	link := firstLink.
	[link == nil] whileFalse: [all addLast: link. link := link nextLink].
	all := all asArray.
	marks := Array new: all size.
	n := 0.
	1 to: all size do: [:k |
		(aBlock value: (all at: k)) ifTrue: [marks at: k put: true. n := n + 1]].
	removed := self species new.
	n = 0 ifTrue: [^removed].
	same := all isEmpty
		ifTrue: [firstLink == nil]
		ifFalse: [firstLink == all first and: [lastLink == all last]].
	i := 0.
	link := firstLink.
	[same and: [i < all size]] whileTrue: [
		i := i + 1.
		same := link == (all at: i).
		link := link nextLink].
	(same and: [link == nil]) ifFalse: [
		1 to: all size do: [:k | (marks at: k) == true ifTrue: [
			self remove: (all at: k) ifAbsent: [nil].
			removed add: (all at: k)]].
		^removed].
	"From here on nothing allocates, activates or can be refused."
	i := 0.
	[i < all size] whileTrue: [
		i := i + 1.
		link := all at: i.
		(marks at: i) == true
			ifTrue: [
				lastGone == nil
					ifTrue: [firstGone := link]
					ifFalse: [lastGone instVarAt: 1 put: link].
				lastGone := link]
			ifFalse: [
				lastKept == nil
					ifTrue: [firstKept := link]
					ifFalse: [lastKept instVarAt: 1 put: link].
				lastKept := link]].
	lastKept == nil ifFalse: [lastKept instVarAt: 1 put: nil].
	lastGone instVarAt: 1 put: nil.
	firstLink := firstKept.
	lastLink := lastKept.
	removed instVarAt: 1 put: firstGone.
	removed instVarAt: 2 put: lastGone.
	^removed
]
