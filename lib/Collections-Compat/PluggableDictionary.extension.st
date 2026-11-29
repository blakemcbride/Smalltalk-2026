Extension { #name : 'PluggableDictionary' }

{ #category : '*Collections-Compat' }
PluggableDictionary >> homeSlotOf: anAssociation [
	"Where my scanFor: starts: my hashBlock's answer for the key, or its
	 hash when I have none (Bugs10 SIDE-26; see
	 HashedCollection>>closeGapAt:)."
	| key |
	key := anAssociation key.
	^(hashBlock == nil
		ifTrue: [key hash]
		ifFalse: [hashBlock value: key]) \\ array size + 1
]

{ #category : '*Collections-Compat' }
PluggableDictionary >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-26; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == PluggableDictionary or: [super homeSlotsMatchScanFor]
]
