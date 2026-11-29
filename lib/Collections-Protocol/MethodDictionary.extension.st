Extension { #name : 'MethodDictionary' }

{ #category : '*Collections-Protocol' }
MethodDictionary >> findKeyOrNil: key [
	"1983's IdentityDictionary>>findKeyOrNil:, word for word: the probe
	 starts at `key asOop \\ length + 1'.

	 IdentityDictionary takes its start from a mixed hash now (Bugs08
	 KERNA-8; see its findKeyOrNil:), and a method dictionary must not.
	 The interpreter looks a selector up by probing from `identity hash
	 \\ capacity' (src/interp/interp.c, the method lookup), and the
	 bootstrap places every method it compiles at that slot or the first
	 free one after it (src/boot/bootstrap.c); the image's own
	 includesSelector:, compiledMethodAt: and sourceCodeAt:, and every
	 method compiled in the image, go through this method.  The two must
	 agree, or a method added in the image is one the interpreter cannot
	 find, and one placed by the bootstrap is one the Browser cannot.
	 A method dictionary is keyed by Symbols, whose identity hashes are
	 allocation numbers spread over the table, so the run of consecutive
	 integer keys KERNA-8 is about does not arise here."
	| index length probe pass |
	length := self basicSize.
	pass := 1.
	index := key asOop \\ length + 1.
	[(probe := self basicAt: index) == nil or: [probe == key]]
		whileFalse: [(index := index + 1) > length
				ifTrue:
					[index := 1.
					pass := pass + 1.
					pass > 2 ifTrue: [^self grow findKeyOrNil: key]]].
	^index
]

{ #category : '*Collections-Protocol' }
MethodDictionary >> bucketOf: aKey length: length [
	"The slot findKeyOrNil: starts its probe for aKey at: 1983's,
	 unmixed, as the interpreter's own lookup probes in C (Bugs10 SIDE-19,
	 Set>>closeGapAt:values:)."
	^aKey asOop \\ length + 1
]
