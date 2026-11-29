Extension { #name : 'WeakIdentityValueDictionary' }

{ #category : '*Collections-Weak-Compat' }
WeakIdentityValueDictionary >> homeSlotOf: anAssociation [
	"Where my scanFor: starts: the identityHash of the key, so that
	 Dictionary>>removeKey:ifAbsent: closes my gaps as it closes a
	 Dictionary's, homes first (Bugs10 SIDE-26; see
	 HashedCollection>>closeGapAt: in lib/Collections-Compat)."
	^anAssociation key identityHash \\ array size + 1
]

{ #category : '*Collections-Weak-Compat' }
WeakIdentityValueDictionary >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-26; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == WeakIdentityValueDictionary or: [super homeSlotsMatchScanFor]
]
