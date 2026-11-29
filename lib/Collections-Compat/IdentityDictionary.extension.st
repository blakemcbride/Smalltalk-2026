Extension { #name : 'IdentityDictionary' }

{ #category : '*Collections-Compat' }
IdentityDictionary >> homeSlotOf: anAssociation [
	"Where my scanFor: starts: the identityHash of the key (Bugs10
	 SIDE-26; see HashedCollection>>closeGapAt:)."
	^anAssociation key identityHash \\ array size + 1
]

{ #category : '*Collections-Compat' }
IdentityDictionary >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-26; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == IdentityDictionary or: [super homeSlotsMatchScanFor]
]
