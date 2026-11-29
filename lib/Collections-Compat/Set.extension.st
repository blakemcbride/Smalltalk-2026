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
