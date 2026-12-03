Extension { #name : 'WeakSet' }

{ #category : '*Collections-Weak-Compat' }
WeakSet >> remove: oldObject ifAbsent: aBlock [
	"Pharo's, with the gap closed by closeGapAt:, which finds every home
	 before it empties the slot (Bugs10 SIDE-34).  Pharo's put flag in
	 the slot and then sent fixCollisionsFrom:, which probes each element
	 after it again with scanFor: -- a hash and an = for every slot it
	 passes -- so an OutOfMemory or a RecursionDepthExceeded the VM raised
	 at one of those sends left the cluster cut by the flag and every
	 element behind the cut that its probe reaches only across it
	 unfindable: thirty of 123 removals from a WeakSet swept around a call
	 ceiling, three from a WeakIdentitySet.  SIDE-26 closed the same gap
	 in Set and left these two theirs, whose empty slot is flag and not
	 nil."
	| index |
	index := self scanFor: oldObject.
	(array at: index) == flag ifTrue: [^aBlock value].
	self closeGapAt: index.
	^oldObject
]

{ #category : '*Collections-Weak-Compat' }
WeakSet >> closeGapAt: index [
	"Take the element at slot index out of array -- the caller has found
	 it there -- lower my tally, and close the gap it leaves, with nothing
	 that can be stopped halfway: HashedCollection>>closeGapAt: (Bugs10
	 SIDE-26), with flag where that has nil, since flag is what marks an
	 empty slot here (Bugs10 SIDE-34).

	 A slot that holds nil holds an element the collector has taken.
	 Pharo's fixCollisionsFrom: made it flag as it passed, a tally lower;
	 here it keeps its slot, as though its home were where it stands, so
	 that it is never moved and the hole moves past it -- a probe passes
	 nil as it passes any element that is not the one it wants -- and is
	 counted until the next rehash or growth takes it out, as it was
	 before the removal.  An element the collector takes while this runs
	 leaves nil behind it, which is moved, if it is moved, as the element
	 would have been: one dead slot, the tally as it was."
	| size count at homes k hole home element |
	size := array size.
	count := 0.
	at := index \\ size + 1.
	[at ~= index and: [(array at: at) ~~ flag]] whileTrue: [
		count := count + 1.
		at := at \\ size + 1].
	count = 0 ifTrue: [
		array at: index put: flag.
		tally := tally - 1.
		^self].
	self homeSlotsMatchScanFor ifFalse: [
		array at: index put: flag.
		tally := tally - 1.
		^self fixCollisionsFrom: index].
	homes := Array new: count.
	k := 0.
	at := index.
	[k < count] whileTrue: [
		k := k + 1.
		at := at \\ size + 1.
		element := array at: at.
		homes at: k put: (element == nil
			ifTrue: [at]
			ifFalse: [self homeSlotOf: element])].
	element := nil.
	"From here on nothing allocates, activates or can be refused."
	array at: index put: flag.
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
				array at: at put: flag.
				hole := at]]
]

{ #category : '*Collections-Weak-Compat' }
WeakSet >> homeSlotOf: anElement [
	"Where scanFor: starts: the hash of the element anElement encloses
	 (Bugs10 SIDE-34; see closeGapAt:)."
	^anElement enclosedElement hash \\ array size + 1
]

{ #category : '*Collections-Weak-Compat' }
WeakSet >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-34; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == WeakSet or: [super homeSlotsMatchScanFor]
]

{ #category : '*Collections-Weak-Compat' }
WeakSet >> growTo: anInteger [
	"Pharo's, with the new table filled aside and put in place only when
	 every live element is in it (Bugs11 KERNA-4; see
	 HashedCollection>>grow in lib/Collections-Compat).  Pharo's put a new
	 WeakArray of flags in place first and refilled it with a scanFor: --
	 a hash and an = -- for each element, so an error at one of those
	 sends left the WeakSet holding only what had been moved: all 18
	 elements of one, when a hash in the refill raised.  grow sends this
	 twice, once at the same size to drop the dead and once to double if
	 that freed too little; each is whole or not done.  The copy's flag is
	 mine, so its empty slots are mine too; its count is the live
	 elements noCheckNoGrowFillFrom: moved."
	| aside |
	aside := self tableAside: (WeakArray new: anInteger withAll: flag) tally: 0.
	aside noCheckNoGrowFillFrom: array.
	aside giveTableTo: self
]
