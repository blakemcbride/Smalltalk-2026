"
A Set that can hold nil.

1983's Set>>add: opens with

	newObject == nil ifTrue: [^newObject]

because a nil slot is how the table says `empty', and it ANSWERS its
argument -- so a caller checking the return value of `aSet add: nil' sees a
successful add and gets a Set that grew by nothing.  It is data loss with a
success code:

	| s | s := Set new. s add: nil. s size            0
	(Array with: 1 with: nil with: 2) asSet size      2, want 3

and it reached Dictionary, which stores a nil key perfectly well and then
could not enumerate it, because `keys' builds a Set.

lib/Collections-Protocol/CollectionElement was already in the tree as the
answer to exactly this, with Object>>asCollectionElement and
Object>>enclosedElement as its other half in lib/Kernel-Protocol, and the
image's own Set used none of it.  Its class comment said so: `a system with
the wrapper and no unwrapping stores elements it can never read back.'

Four methods wrap on the way in and unwrap on the way out.  The PROBE loop
-- findElementOrNil:, which is the hottest thing in a hashed collection --
was deliberately untouched by this: CollectionElement answers = and hash
for what it encloses, so a wrapper standing in a slot compares equal to the
object it stands for and lands in the bucket that object hashes to.
Nothing outside this file's four methods ever sees a wrapper.  The probe
loop is overridden below all the same, for a different fault -- Bugs3 B33,
round numbers in a power-of-two table -- and still knows nothing about
wrappers.

Dictionary and IdentitySet are Set subclasses here, so both inherit these.
Dictionary is unaffected -- its slots hold Associations, which are their own
asCollectionElement, and it overrides do:, collect:, grow and rehash with
versions that speak in associations.  IdentitySet needs one method of its
own; see IdentitySet.extension.st.
"
Extension { #name : 'Set' }

{ #category : '*Collections-Protocol' }
Set >> add: newObject [
	"Add newObject, INCLUDING nil, and answer it."
	| index |
	index := self findElementOrNil: newObject.
	(self basicAt: index) == nil
		ifTrue: [self atNewIndex: index put: newObject asCollectionElement].
	^newObject
]

{ #category : '*Collections-Protocol' }
Set >> do: aBlock [
	"1983's, unwrapping each slot on the way out."
	tally = 0 ifTrue: [^self].
	1 to: self basicSize do: [:index | | element |
		element := self basicAt: index.
		element == nil ifFalse: [aBlock value: element enclosedElement]]
]

{ #category : '*Collections-Protocol' }
Set >> collect: aBlock [
	"1983's, unwrapping each slot before the block sees it.  It reads the
	 slots directly rather than going through do:, which is why overriding
	 do: alone is not enough."
	| newSet size index element |
	tally = 0 ifTrue: [^self species new: 2].
	"My species, not Set: an IdentitySet's collect: answered a Set and
	 merged elements that were = but not == (Bugs6 KERNA-19)."
	newSet := self species new: (size := self basicSize).
	index := 0.
	[(index := index + 1) <= size] whileTrue: [
		(element := self basicAt: index) == nil
			ifFalse: [newSet add: (aBlock value: element enclosedElement)]].
	^newSet
]

{ #category : '*Collections-Protocol' }
Set >> noCheckAdd: anObject [
	"Store without probing for a duplicate -- what grow and rehash use.

	 They take their elements from do:, which has just unwrapped them, so
	 this has to wrap again or a nil element would vanish on the first
	 growth of the Set that holds it."
	self basicAt: (self findElementOrNil: anObject)
		put: anObject asCollectionElement.
	tally := tally + 1
]

{ #category : '*Collections-Protocol' }
Set >> findElementOrNil: anObject [
	"The slot anObject is in, or the empty slot it would go in.

	 1983's loop with one change: the hash is MIXED before it picks a
	 bucket.  A Set starts at two slots and doubles, so its capacity is
	 always a power of two, and 1983 takes `anObject hash \\ length + 1'
	 with SmallInteger>>hash being the number itself -- so every element
	 that is a multiple of 2^k lands in one slot until the table is bigger
	 than 2^k.  Twenty thousand multiples of 65536 took forty-seven seconds
	 to put in a Set, and twenty thousand consecutive integers took a tenth
	 of a second (Bugs3 B33).  Round numbers are the common case, not the
	 exception: sizes in bytes, addresses, timestamps rounded to a second,
	 flags, anything shifted into a field.  Pharo avoids it by choosing
	 prime capacities, which is why the Pharo Set that
	 profiles/pharo-collections loads does not need this.

	 The mixing is Fibonacci hashing.  The hash's high bits are folded
	 into its low thirty -- a SmallInteger may be sixty-two bits wide and
	 `i bitShift: 40' has its information nowhere else -- the thirty bits
	 are multiplied by 2^32 / phi, whose product depends on every bit of
	 the input, and the low sixteen bits of the product are discarded, so
	 that a run of zeros at the bottom of the hash cannot come through as
	 a run of zeros in the bucket.  Everything is SmallInteger arithmetic:
	 thirty bits times thirty-two stays below 2^62, and each step is a
	 special-selector bytecode with a SmallInteger fast path, so the whole
	 of it costs less than the one `probe = anObject' send it precedes.
	 This is the hottest loop in the image, which is why the mixing is
	 written out here rather than sent as a method of its own.

	 Dictionary>>findKeyOrNil:, IdentitySet>>findElementOrNil: and
	 IdentityDictionary>>findKeyOrNil: do the same arithmetic, the last two
	 on the identity hash, and must: a collection is only consistent with
	 itself if every probe into it chooses buckets the same way.  Only
	 MethodDictionary>>findKeyOrNil: starts at `key asOop \\ length + 1',
	 1983's start unmixed, because the interpreter's own method lookup
	 probes from there in C.  This comment said that IdentityDictionary
	 probed by asOop, which it did until Bugs08 KERNA-8 gave it the mixed
	 identity hash (Bugs10 SIDE-29).

	 A Set with no indexed part is not one of 1983's: profiles/
	 pharo-collections supersedes Set with Pharo's, which keeps its
	 elements in an `array' instance variable and inherits a
	 findElementOrNil: of its own from HashedCollection.  This extension
	 still lands on that class, so a receiver with a basicSize of zero is
	 handed back to it rather than dividing by that zero -- the same rule
	 IdentitySet>>findElementOrNil: states, for the same reason."
	| index length probe pass hash |
	length := self basicSize.
	length = 0 ifTrue: [^super findElementOrNil: anObject].
	pass := 1.
	hash := anObject hash.
	index := (((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
				bitShift: -16) \\ length + 1.
	[(probe := self basicAt: index) == nil or: [probe = anObject]]
		whileFalse: [
			(index := index + 1) > length
				ifTrue: [
					index := 1.
					pass := pass + 1.
					pass > 2 ifTrue: [^self grow findElementOrNil: anObject]]].
	^index
]

{ #category : '*Collections-Protocol' }
Set >> makeRoomFor: anInteger [
	"Grow now, if I have to, so that anInteger more elements go in
	 without my growing while they do; answer myself.

	 WHY A COPY IS PRESIZED (Bugs08 KERNA-11).  A hashed collection is a
	 table probed linearly from the element's bucket, and do: walks the
	 table from the first slot, so it hands its elements out in the order
	 of their buckets.  Put them in that order into a table that starts at
	 two slots and doubles, and while the new table is the smaller, each
	 stretch of the old one is swept across all of the new: every sweep
	 lands on the runs the sweeps before it left, the table is a few long
	 clusters until it next grows, and an insertion probes to the end of
	 one.  Copying 40,000 String keys took 24 s; the same keys in any other
	 order 0.4 s.  It is the GROWING that does it.  A table that has the
	 room before the first element arrives never grows during the copy,
	 and in linear probing the total probing over a set of insertions does
	 not depend on their order -- the slots filled and the buckets aimed
	 at are the same whichever came first -- so the order costs nothing.
	 So every copy the library makes from a hashed collection into a new
	 one sizes the new one first: `new: n * 4 // 3 + 2', which holds n
	 without reaching the three-quarters at which fullCheck grows, here and
	 in Pharo's collections (whose new: counts elements, not slots) alike.
	 This is the same for a collection that already exists: addAll: of a
	 Set or a Dictionary asks for the room first, through this.

	 A Set of another shape -- the pharo-collections profile's keeps its
	 table in an instance variable and has no indexed slots -- sizes
	 itself, and is left alone."
	self basicSize = 0 ifTrue: [^self].
	[self basicSize - (self size + anInteger) <= (self basicSize // 4)]
		whileTrue: [self grow]
]

{ #category : '*Collections-Protocol' }
Set >> addAll: aCollection [
	"Collection's, with room made first for another Set or Dictionary --
	 whose elements arrive in the order of its table; see makeRoomFor:."
	((aCollection isKindOf: Set) and: [aCollection ~~ self])
		ifTrue: [self makeRoomFor: aCollection size].
	^super addAll: aCollection
]

{ #category : '*Collections-Protocol' }
Set >> select: aBlock [
	"Collection's, into a collection of my kind sized for all of me; see
	 makeRoomFor: for why it is sized."
	| newCollection |
	newCollection := self species new: self size * 4 // 3 + 2.
	self do: [:each | (aBlock value: each) ifTrue: [newCollection add: each]].
	^newCollection
]

{ #category : '*Collections-Protocol' }
Set >> remove: oldObject ifAbsent: aBlock [
	"1983's, closing the gap with closeGapAt:values: where it cleared the
	 slot and sent fixCollisionsFrom: (Bugs10 SIDE-19).  No receiver of
	 Pharo's shape comes here: Pharo's Set has a remove:ifAbsent: of its
	 own, which is the one its class keeps under pharo-collections."
	| index |
	index := self find: oldObject ifAbsent: [^aBlock value].
	self closeGapAt: index values: nil.
	^oldObject
]

{ #category : '*Collections-Protocol' }
Set >> closeGapAt: index values: anArrayOrNil [
	"Take my element at index out -- and anArrayOrNil's slot index with
	 it, the values an IdentityDictionary keeps beside its keys -- and
	 close the gap as 1983's fixCollisionsFrom: did, so that every element
	 is found again from where its probe starts.

	 This is the common case, a slot with an empty one after it, which no
	 probe crosses, and so nothing moves; the rest goes to
	 closeClusterAt:values:, whose many temporaries take a large context,
	 and a large context on every removal made Set>>remove: 7% slower
	 (Bugs10 SIDE-19).  The send to it is made before anything changes,
	 so a refusal there leaves me as I was."
	| length |
	length := self basicSize.
	(self basicAt: index \\ length + 1) == nil
		ifFalse: [^self closeClusterAt: index values: anArrayOrNil].
	self basicAt: index put: nil.
	anArrayOrNil == nil ifFalse: [anArrayOrNil at: index put: nil].
	tally := tally - 1
]

{ #category : '*Collections-Protocol' }
Set >> closeClusterAt: index values: anArrayOrNil [
	"Take my element at index out, and anArrayOrNil's slot index with it,
	 and move back each element of the cluster after it that a probe
	 would no longer reach once the slot is empty -- Knuth's Algorithm R,
	 which puts each element where 1983's fixCollisionsFrom: put it, the
	 first slot from its home that is empty or its own.

	 Every send is made before the first store, and after it none is
	 (Bugs10 SIDE-19).  1983's remove: cleared the slot and counted the
	 element gone, and then fixCollisionsFrom: re-probed each element of
	 the cluster after it with findElementOrNil: -- a hash and an = for
	 every slot it passed, sends the VM raises OutOfMemory and
	 RecursionDepthExceeded at -- and moved it a store at a time.  An error
	 there left the cluster cut by the empty slot, and every element
	 behind the cut that its probe reaches only across the cut unfindable:
	 in a Dictionary, its key no longer there for at:, its value lost,
	 and a second at:put: of the key making a second entry; in a Set, the
	 element not includes:d and added again.  The re-probe goes deeper than
	 the find that came before it -- an Association's hash and = are its
	 key's one frame further down, a String's hash deeper than a
	 SmallInteger's -- so at the bottom of a recursion it was the re-probe
	 that crossed the ceiling: removeKey: on a Dictionary of twenty and
	 remove: on a Set of ten numbers and their printStrings left an entry
	 unfindable at five of 91 depths around a ceiling of 2000.
	 IdentityDictionary's removal did the same with findKeyOrNil: and
	 swap:with:, which moves the key and then, a send later, the value.

	 Now the cluster is counted and, for each of its elements, its home
	 found first -- by bucketOf:length:, the slot findElementOrNil: or
	 findKeyOrNil: starts its probe for it at -- as a distance past the
	 cleared slot, nought for a home at or before it.  The distances are
	 kept four bits each in a SmallInteger for a cluster of up to fifteen,
	 which is nearly every one, and in an Array made before anything
	 changes for a longer one.  Then the slot is cleared and the cluster
	 walked once: an element whose home is at or before the gap is not
	 reached across it and moves into it, and its slot becomes the gap;
	 one whose home is past the gap is reached as it was, and stays.  The
	 walk is basicAt:, basicAt:put:, at:put: on the values Array,
	 bitShift:, bitAnd: and arithmetic the interpreter makes without a
	 send, in whileTrue: loops, which are jumps -- none of which
	 allocates, activates or can be refused.  An error before the first
	 store leaves me as I was, the element still mine.  It asks nothing of
	 an element but its home, so one that is not equal to itself (a NaN)
	 is moved as any other, where 1983's re-probe, whose = never met it,
	 carried it on to the next empty slot -- past the end of the cluster
	 when its home was past the gap -- and left a second gap behind it."
	| length count slot starts packed n old p next start gap shift |
	length := self basicSize.
	packed := 0.
	shift := 0.
	n := 0.
	slot := index \\ length + 1.
	[slot = index or: [(next := self basicAt: slot) == nil]]
		whileFalse: [
			n := n + 1.
			n <= 15 ifTrue: [
				start := (self bucketOf: next length: length) - index \\ length.
				start > n ifTrue: [start := 0].
				packed := packed + (start bitShift: shift).
				shift := shift + 4].
			slot := slot \\ length + 1].
	count := n.
	count > 15 ifTrue: [
		starts := Array new: count.
		slot := index.
		n := 0.
		[n < count] whileTrue: [
			slot := slot \\ length + 1.
			n := n + 1.
			start := (self bucketOf: (self basicAt: slot) length: length) - index \\ length.
			start > n ifTrue: [start := 0].
			starts at: n put: start]].
	"From here on nothing allocates, activates or can be refused."
	self basicAt: index put: nil.
	anArrayOrNil == nil ifFalse: [anArrayOrNil at: index put: nil].
	tally := tally - 1.
	gap := 0.
	p := index.
	n := 0.
	[n < count] whileTrue: [
		n := n + 1.
		starts == nil
			ifTrue: [
				start := packed bitAnd: 15.
				packed := packed bitShift: -4]
			ifFalse: [start := starts at: n].
		start <= gap ifTrue: [
			old := index + n - 1 \\ length + 1.
			self basicAt: p put: (self basicAt: old).
			self basicAt: old put: nil.
			anArrayOrNil == nil ifFalse: [
				anArrayOrNil at: p put: (anArrayOrNil at: old).
				anArrayOrNil at: old put: nil].
			p := old.
			gap := n]]
]

{ #category : '*Collections-Protocol' }
Set >> bucketOf: anElement length: length [
	"The slot findElementOrNil: starts its probe for anElement at, in a
	 table of length slots: its hash, mixed (Bugs10 SIDE-19, closeGapAt:
	 values:).  It must make findElementOrNil:'s arithmetic, and a class
	 that probes another way says so here too.  A Dictionary's element is
	 an Association, which hashes as its key, so its findKeyOrNil: starts
	 where this does."
	| hash |
	hash := anElement hash.
	^(((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
		bitShift: -16) \\ length + 1
]

{ #category : '*Collections-Protocol' }
Set >> removeAllSuchThat: aBlock [
	"Remove every element aBlock accepts and answer them, in a collection
	 of my species, as Collection>>removeAllSuchThat: answers.

	 With nothing that can be stopped halfway (Bugs10 SIDE-25).
	 Collection's took each accepted element out with remove:ifAbsent:, a
	 probe and a closing of the gap each, so an error the VM raised at one
	 left some removed and the rest not.  Here the block sees every
	 element of a copy of my slots and the answer is made before anything
	 of mine changes; then the elements I keep are placed afresh in an
	 Array of my size, each from the slot its probe starts at
	 (bucketOf:length:), which is a layout findElementOrNil: finds every
	 one of them in; and only then are my slots written from it and my
	 tally lowered, with basicAt:put:, at: and SmallInteger arithmetic in
	 whileTrue: loops, none of which allocates, activates or can be
	 refused -- the way OrderedCollection's has done it since Bugs10
	 SIDE-18.  A block that changes me while it is asked is answered as
	 Collection answers, an element at a time, from what I hold when it is
	 done: a layout made from what I held before would undo what it did.

	 A Set with no indexed slots is Collection's to answer: Pharo's Set,
	 under the pharo profiles, keeps its elements in an `array' and not in
	 me, and inherits this, Pharo's having none; asked of its slots, it
	 removed nothing and answered nothing, which test_image's KERNA-9
	 check of pharo-weak caught.  makeRoomFor: asks the same question."
	| length slots marks removed fresh i element home n |
	length := self basicSize.
	length = 0 ifTrue: [^super removeAllSuchThat: aBlock].
	slots := Array new: length.
	i := 0.
	[i < length] whileTrue: [i := i + 1. slots at: i put: (self basicAt: i)].
	marks := Array new: length.
	removed := self species new.
	n := 0.
	i := 0.
	[i < length] whileTrue: [
		i := i + 1.
		element := slots at: i.
		element == nil ifFalse: [
			(aBlock value: element enclosedElement) ifTrue: [
				marks at: i put: true.
				removed add: element enclosedElement.
				n := n + 1]]].
	n = 0 ifTrue: [^removed].
	self basicSize = length ifTrue: [
		i := 0.
		[i < length and: [(self basicAt: i + 1) == (slots at: i + 1)]]
			whileTrue: [i := i + 1]].
	(self basicSize = length and: [i = length]) ifFalse: [
		removed do: [:each | self remove: each ifAbsent: [nil]].
		^removed].
	fresh := Array new: length.
	i := 0.
	[i < length] whileTrue: [
		i := i + 1.
		element := slots at: i.
		(element == nil or: [(marks at: i) == true]) ifFalse: [
			home := self bucketOf: element length: length.
			[(fresh at: home) == nil] whileFalse: [home := home \\ length + 1].
			fresh at: home put: element]].
	"From here on nothing allocates, activates or can be refused."
	i := 0.
	[i < length] whileTrue: [i := i + 1. self basicAt: i put: (fresh at: i)].
	tally := tally - n.
	^removed
]
