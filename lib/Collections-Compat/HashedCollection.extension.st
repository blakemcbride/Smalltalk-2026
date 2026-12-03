Extension { #name : 'HashedCollection' }

{ #category : '*Collections-Compat' }
HashedCollection >> closeGapAt: index [
	"Take the element at slot index out of array -- the caller has found
	 it there -- lower my tally, and close the gap it leaves, with nothing
	 that can be stopped halfway (Bugs10 SIDE-26).

	 Pharo's Set>>remove:ifAbsent: and Dictionary>>removeKey:ifAbsent:
	 cleared the slot and then sent fixCollisionsFrom:, which re-probes
	 each element of the cluster after the slot with scanFor: -- a hash
	 and an = for every slot it passes, a frame deeper than the find
	 before it in a Dictionary -- and moves it with swap:with:, a send, so
	 an OutOfMemory or RecursionDepthExceeded the VM raised at one of those
	 sends left the cluster cut by the empty slot, and every entry behind
	 the cut that its probe reaches only across it unfindable: a key gone
	 from at: and its value with it, a second at:put: of it making a
	 second entry.  It is the shape the 1983 Set had until Bugs10 SIDE-19,
	 and closed the same way: each element's home -- the slot its probe
	 starts at, homeSlotOf: -- is found first, into an Array made before
	 anything changes, and only then is the slot cleared and each element
	 a probe would no longer reach moved back into the gap (Knuth's
	 Algorithm R, which puts each where fixCollisionsFrom: put it), with
	 at: and at:put: on Arrays and SmallInteger arithmetic in whileTrue:
	 loops, none of which allocates, activates or can be refused.  A slot
	 with an empty one after it, the common case, needs no homes at all.

	 homeSlotOf: has to start where scanFor: starts, and a class answers
	 its own wherever it answers its own scanFor:.  A class whose scanFor:
	 comes from another class than its homeSlotOf: -- a subclass that
	 probes from a slot of its own and was written without one -- is
	 given Pharo's fixCollisionsFrom:, whose layout is right for any
	 probe, rather than homes that may not be its; homeSlotsMatchScanFor
	 says which."
	| size count at homes k hole home |
	size := array size.
	count := 0.
	at := index \\ size + 1.
	[at ~= index and: [(array at: at) ~~ nil]] whileTrue: [
		count := count + 1.
		at := at \\ size + 1].
	count = 0 ifTrue: [
		array at: index put: nil.
		tally := tally - 1.
		^self].
	self homeSlotsMatchScanFor ifFalse: [
			array at: index put: nil.
			tally := tally - 1.
			^self fixCollisionsFrom: index].
	homes := Array new: count.
	k := 0.
	at := index.
	[k < count] whileTrue: [
		k := k + 1.
		at := at \\ size + 1.
		homes at: k put: (self homeSlotOf: (array at: at))].
	"From here on nothing allocates, activates or can be refused."
	array at: index put: nil.
	tally := tally - 1.
	hole := index.
	at := index.
	k := 0.
	[k < count] whileTrue: [
		k := k + 1.
		at := at \\ size + 1.
		home := homes at: k.
		(hole < at
			ifTrue: [home <= hole or: [home > at]]
			ifFalse: [home <= hole and: [home > at]])
			ifTrue: [
				array at: hole put: (array at: at).
				array at: at put: nil.
				hole := at]]
]

{ #category : '*Collections-Compat' }
HashedCollection >> homeSlotOf: anElement [
	"The slot of array where scanFor: begins its probe for anElement, as
	 array holds it -- wrapped by asCollectionElement in a Set, an
	 Association in a Dictionary.  Each class that answers its own
	 scanFor: answers its own of this; see closeGapAt: (Bugs10 SIDE-26)."
	^self subclassResponsibility
]

{ #category : '*Collections-Compat' }
HashedCollection >> homeSlotsMatchScanFor [
	"Whether my homeSlotOf: answers where my scanFor: starts: whether the
	 two come from one class (Bugs10 SIDE-26; see closeGapAt:).  A class
	 that answers its own homeSlotOf: answers this at once for an
	 instance of exactly itself, by a comparison, and asks here only for
	 a subclass: two walks of method dictionaries on every removal from a
	 cluster made emptying a Set of a thousand SmallIntegers 11% slower."
	^(self class whichClassIncludesSelector: #scanFor:)
		== (self class whichClassIncludesSelector: #homeSlotOf:)
]

{ #category : '*Collections-Compat' }
HashedCollection >> atNewIndex: index put: anObject [
	"Pharo's, with the element taken back out if the growth it sets off
	 is cut short (Bugs11 KERNA-4).

	 Pharo's tables grow when an add: leaves less than a quarter of them
	 free, and one of five, six or seven slots -- every Set new and
	 Dictionary new -- grows only when it is full.  grow builds the new
	 table aside now, so an error that ends it leaves the old table in
	 place, but that table already holds this element, and a full one has
	 no empty slot for a probe to stop at: every later look for something
	 it does not hold, and every add of something new, would have raised.
	 So when fullCheck does not finish -- the error goes past it to
	 whoever sent add:, at:put: or addAll:, as it went before -- the slot
	 is given back what it held and the tally is lowered, and the
	 collection is as it was before the add:, which is what the error
	 says happened.  If the new table was put in place before the error
	 came, the element is in it and stays."
	| table previous |
	table := array.
	previous := table at: index.
	table at: index put: anObject.
	tally := tally + 1.
	[self fullCheck] ifCurtailed: [
		array == table ifTrue: [
			table at: index put: previous.
			tally := tally - 1]]
]

{ #category : '*Collections-Compat' }
HashedCollection >> grow [
	"Pharo's, with the new table filled aside and put in place only when
	 every element is in it (Bugs11 KERNA-4).

	 Pharo's put a new empty array in place, set my tally to 0, and then
	 added the old elements back one noCheckAdd: at a time -- a hash and
	 an = for each, sends at which a timeout delivered by signalException:
	 (what valueWithinMilliseconds:onTimeout: and any watchdog send), a
	 RecursionDepthExceeded or a key's own hash or = can raise.  Whoever
	 handled it had a collection holding only the elements already moved,
	 with a tally that agreed, and the rest were gone without a word:
	 95,923 of a Set's 100,000 after one add: interrupted 40 ms in, all 18
	 of a Dictionary's when one hash in the refill raised, where the 1983
	 classes these profiles replace fill a new instance and become: it and
	 lose none.  Here the elements go into a table that is not mine yet
	 -- the table of a shallow copy, which has my hash block, my flag,
	 whatever I place elements by -- and the table and its count are mine
	 in two stores at the end, with nothing between them that can be
	 refused.  An error anywhere before leaves me as I was."
	| aside |
	aside := self tableAside: (Array new: (HashTableSizes atLeast: array size * 2)) tally: 0.
	array do: [:each | each ifNotNil: [aside noCheckAdd: each]].
	aside giveTableTo: self
]

{ #category : '*Collections-Compat' }
HashedCollection >> growTo: anInteger [
	"Pharo's, filled aside and put in place whole, as grow is (Bugs11
	 KERNA-4): compact and rehash come here, and Pharo's put the new empty
	 array in place first."
	| aside |
	aside := self tableAside: (Array new: anInteger) tally: tally.
	aside noCheckNoGrowFillFrom: array.
	aside giveTableTo: self
]

{ #category : '*Collections-Compat' }
HashedCollection >> tableAside: anArray tally: anInteger [
	"Private: a shallow copy of me with anArray for its table, counting
	 anInteger elements, to fill without touching mine.  Being a copy it
	 places an element where I would: a PluggableSet's blocks and a
	 WeakSet's flag are its own too (Bugs11 KERNA-4; see grow).  grow
	 refills from nothing and counts as it goes; growTo:'s
	 noCheckNoGrowFillFrom: counts nothing, and the count is mine."
	^self shallowCopy table: anArray tally: anInteger; yourself
]

{ #category : '*Collections-Compat' }
HashedCollection >> table: anArray tally: anInteger [
	"Private: make anArray my table, holding anInteger elements, in two
	 stores with no send between them (Bugs11 KERNA-4; see grow)."
	array := anArray.
	tally := anInteger
]

{ #category : '*Collections-Compat' }
HashedCollection >> giveTableTo: aHashedCollection [
	"Private: put my table and my count in place in aHashedCollection, of
	 which I am the copy grow filled aside (Bugs11 KERNA-4; see grow)."
	aHashedCollection table: array tally: tally
]
