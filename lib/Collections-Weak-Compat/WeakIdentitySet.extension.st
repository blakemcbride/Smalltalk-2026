Extension { #name : 'WeakIdentitySet' }

{ #category : '*Collections-Weak-Compat' }
WeakIdentitySet >> homeSlotOf: anElement [
	"Where my scanFor: starts: the identityHash of the element anElement
	 encloses (Bugs10 SIDE-34; see WeakSet>>closeGapAt:)."
	^anElement enclosedElement identityHash \\ array size + 1
]

{ #category : '*Collections-Weak-Compat' }
WeakIdentitySet >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-34; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == WeakIdentitySet or: [super homeSlotsMatchScanFor]
]
