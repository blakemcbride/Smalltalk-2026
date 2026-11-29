Extension { #name : 'PluggableSet' }

{ #category : '*Collections-Compat' }
PluggableSet >> homeSlotOf: anElement [
	"Where my scanFor: starts: my hashBlock's answer for the element
	 anElement encloses, or its hash when I have none (Bugs10 SIDE-26;
	 see HashedCollection>>closeGapAt:)."
	| element |
	element := anElement enclosedElement.
	^(hashBlock == nil
		ifTrue: [element hash]
		ifFalse: [hashBlock value: element]) \\ array size + 1
]

{ #category : '*Collections-Compat' }
PluggableSet >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs10 SIDE-26; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == PluggableSet or: [super homeSlotsMatchScanFor]
]
