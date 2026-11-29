Extension { #name : 'IdentitySet' }

{ #category : '*Collections-Compat' }
IdentitySet >> homeSlotOf: anElement [
	"Where my scanFor: starts: the identityHash of the element anElement
	 encloses (Bugs10 SIDE-26; see HashedCollection>>closeGapAt:)."
	^anElement enclosedElement identityHash \\ array size + 1
]

{ #category : '*Collections-Compat' }
IdentitySet >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-26; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == IdentitySet or: [super homeSlotsMatchScanFor]
]
