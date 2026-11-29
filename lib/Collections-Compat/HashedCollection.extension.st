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
