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
	 step here (Bugs10 KERNB-5; see removeKey:ifAbsent:).

	 This never ran until Bugs11 KERNA-2: compactWithoutBecome sizes the
	 copy by new:, whose asLargerPowerOfTwo nothing answered, and no test
	 sent compact.  And the copy is put in my place only if it holds what
	 I hold.  An error inside compactWithoutBecome that nobody handles
	 answers nil under -serve and the copy goes on being made from
	 whatever came back -- that is how compactAllInstances once handed
	 every class nil for its methods -- and a compile on another worker
	 that adds to me while the copy is made, by someone who sent this
	 without the lock compactAllInstances holds, is in me and not in the
	 copy.  Either way become: would take methods out of a class that
	 every worker is looking methods up in, so it is refused, with the
	 reason, and I am left as I was."
	| newInstance |
	newInstance := self compactWithoutBecome.
	(newInstance class == self class and: [newInstance size = self size])
		ifFalse: [^self error: 'a compacted copy of a method dictionary of '
			, self size printString , ' methods held '
			, (newInstance isNil ifTrue: ['nothing'] ifFalse: [newInstance size printString , ' entries'])
			, '; the dictionary is left as it was'].
	self become: newInstance
]

{ #category : '*Collections-Compat' }
MethodDictionary class >> compactAllInstances [
	"Compact every method dictionary in the image, each by compact, under
	 the lock every method dictionary is written under (Bugs11 KERNA-2).

	 Pharo's made each compacted copy with compactWithoutBecome and then,
	 where the capacity came out the same, wrote it over the live
	 dictionary with copyFrom:, and forwarded the rest to their copies
	 with one elementsForwardIdentityTo: at the end.  copyFrom: is one
	 primitive on Pharo's VM; here it is Object>>copyFrom:, a Smalltalk
	 loop storing tally, then the methods, then the selectors a slot at a
	 time, while the interpreter on every other worker looks methods up
	 with no lock -- the shape Bugs10 KERNB-5 took out of
	 removeKey:ifAbsent:, rehash, compact and removeAll, left here.  A
	 compaction inserts the keys in slot order, which moves the entries
	 of a cluster that wraps past the end of the table, so the two layouts
	 differ exactly where a lookup goes wrong: three workers performing 22
	 methods of one class while its dictionary was compacted this way ran
	 45,604 wrong methods and refused 9,858 sends that had a method in 3
	 s, where compact, ending in become:, gave none.  And the single
	 forward at the end staked every dictionary on every copy: under the
	 missing asLargerPowerOfTwo each copy was nil, and all 858 method
	 dictionaries were forwarded to nil.

	 So this is Pharo's HashedCollection class>>compactAllInstances, each
	 instance compacted by its own compact, and MethodDictionary>>compact
	 ends in become:, an exchange of two bodies made between two bytecodes
	 of every worker, so a lookup sees the old layout or the new and never
	 half of each; and it puts nothing in place that does not hold all the
	 dictionary held.  Each is compacted
	 holding LibraryLocks' method lock, so that a compile on another
	 worker is made before the copy is taken or after the copy is in
	 place, and never into the dictionary that the copy then replaces."
	self allInstances do: [:each |
		LibraryLocks holdingMethods: [each compact]]
]

{ #category : '*Collections-Compat' }
MethodDictionary >> removeAll [
	"Pharo's, finishing with become: rather than copyFrom: (Bugs10
	 KERNB-5; see removeKey:ifAbsent:): the selectors went before the
	 methods, a slot at a time, under lookups on other workers."
	tally = 0 ifTrue: [^self].
	self become: (self species newForCapacity: self basicSize)
]
