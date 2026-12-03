Extension { #name : 'Set' }

{ #category : '*Collections-Compat' }
Set >> remove: oldObject ifAbsent: aBlock [
	"Pharo's, with the gap closed by closeGapAt:, which finds every home
	 before it empties the slot, where fixCollisionsFrom: probed each
	 element after it again once the slot was empty and an error at one
	 of its sends left the cluster cut (Bugs10 SIDE-26)."
	| index |
	index := self findElementOrNil: oldObject.
	(array at: index) == nil ifTrue: [^aBlock value].
	self closeGapAt: index.
	^oldObject
]

{ #category : '*Collections-Compat' }
Set >> homeSlotOf: anElement [
	"Where scanFor: starts: the hash of the element anElement encloses
	 (Bugs10 SIDE-26; see HashedCollection>>closeGapAt:)."
	^anElement enclosedElement hash \\ array size + 1
]

{ #category : '*Collections-Compat' }
Set >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-26; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == Set or: [super homeSlotsMatchScanFor]
]

{ #category : '*Collections-Compat' }
Set >> grow [
	"Pharo's, with the new table filled aside and put in place only when
	 every element is in it, as HashedCollection>>grow is (Bugs11
	 KERNA-4): Pharo's put the empty array in place and set the tally to
	 0 first, and an error at one of the refill's sends left the Set
	 holding only what had been moved."
	| aside |
	aside := self tableAside: (Array new: (HashTableSizes atLeast: array size * 2)) tally: 0.
	array do: [:element |
		element ifNotNil: [aside noCheckAdd: element enclosedElement]].
	aside giveTableTo: self
]
