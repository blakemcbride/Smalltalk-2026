Extension { #name : 'MethodDictionary' }

{ #category : '*Collections-Compat' }
MethodDictionary >> methodArray [
	"My values -- the CompiledMethods -- as an Array, positionally matched
	 with my keys.

	 1983 answers its `valueArray' instance variable; Pharo's holds the same
	 thing in `array', with the selectors in the indexed part.  The two
	 layouts agree exactly where it matters, which is why this is one line
	 rather than a copy: both keep one array of selectors and one of
	 methods, for the same reason, and it is the one class the interpreter
	 could not afford to have change.

	 The live sender is Behavior>>whichSelectorsReferTo:special:byte:, which
	 is how the Browser answers `senders of'.  Without this it is a
	 doesNotUnderstand the first time anyone asks."
	^array
]

{ #category : '*Collections-Compat' }
MethodDictionary >> removeKey: key ifAbsent: errorBlock [
	"Pharo's, with its last step made what its comment says it is: the
	 removal is made in a copy, and the copy then takes my place in one
	 step, become: -- as 1983's MethodDictionary>>removeKey:ifAbsent:
	 does, `to effect an atomic update'.

	 Pharo writes `self copyFrom: copy', which on its VM is primitive 168,
	 one indivisible copy with one interpreter thread.  Here
	 Object>>copyFrom: is Smalltalk storing a field at a time -- tally,
	 then array, the methods, then the selectors one slot at a time -- and
	 the interpreter on every other worker looks methods up with no lock,
	 reading the selector at a slot and the method at the same slot of
	 array.  From the store of array until the walk had passed the
	 removed key's cluster, the two halves came from different
	 dictionaries: a send of a selector nobody was removing ran the
	 method of the entry that moved into its slot, or found nil there and
	 went to doesNotUnderstand: for a method that existed -- 8,945 and
	 13,410 wrong methods and 6,227 and 8,074 such refusals in two six-
	 second runs of 11,000 removals, under pharo-collections and
	 pharo-weak, where the 1983 dictionary had none (Bugs10 KERNB-5).
	 become: is primitive 72, an exchange of two bodies made between two
	 bytecodes of every worker, so a lookup sees the old dictionary or the
	 new one and never half of each.  The removed copy's body goes with
	 the copy, which nothing holds."
	| copy removedValue |
	copy := self copy.
	removedValue := copy removeDangerouslyKey: key ifAbsent: [^errorBlock value].
	self become: copy.
	key flushCache.
	^removedValue
]

{ #category : '*Collections-Compat' }
MethodDictionary >> rehash [
	"Pharo's, finishing with become: rather than copyFrom:, for the reason
	 removeKey:ifAbsent: gives (Bugs10 KERNB-5): a rehash moves entries,
	 and a lookup on another worker must not see the selectors of one
	 layout beside the methods of the other."
	| newInstance |
	newInstance := self species newForCapacity: self basicSize.
	1 to: self basicSize do: [:index |
		(self basicAt: index) ifNotNil: [:key |
			newInstance at: key put: (array at: index)]].
	self become: newInstance
]

{ #category : '*Collections-Compat' }
MethodDictionary >> compact [
	"Pharo's, finishing with become: whatever the new capacity, where it
	 sent copyFrom: when the capacity was the same: copyFrom: is not one
	 step here (Bugs10 KERNB-5; see removeKey:ifAbsent:)."
	self become: self compactWithoutBecome
]

{ #category : '*Collections-Compat' }
MethodDictionary >> removeAll [
	"Pharo's, finishing with become: rather than copyFrom: (Bugs10
	 KERNB-5; see removeKey:ifAbsent:): the selectors went before the
	 methods, a slot at a time, under lookups on other workers."
	tally = 0 ifTrue: [^self].
	self become: (self species newForCapacity: self basicSize)
]
