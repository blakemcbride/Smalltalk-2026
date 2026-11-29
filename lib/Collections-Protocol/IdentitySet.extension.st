"
An IdentitySet that can hold nil, which needs one method that Set's does not.

Set's probe loop compares with = and so recognises a CollectionElement
standing in for the nil it encloses -- see Set.extension.st.  IdentitySet's
compares with ==, on purpose, and a wrapper is never identical to what it
wraps.  Left alone it would have accumulated a fresh wrapper on every
`add: nil', reporting a growing size for a Set of one element.

So the identity test is tried first, exactly as before, and only a probe
that fails it is asked whether it is a stand-in.  The cost falls entirely on
collisions, where a second comparison was already happening.
"
Extension { #name : 'IdentitySet' }

{ #category : '*Collections-Protocol' }
IdentitySet >> findElementOrNil: anObject [
	"1983's, with the identity check extended to see through a wrapper."
	| index length probe pass hash |
	length := self basicSize.
	"
	 An IdentitySet with no indexed part is not one of 1983's.
	 profiles/pharo-collections supersedes Set and IdentitySet with Pharo's,
	 which keep their elements in an `array' instance variable, and the walk
	 below would divide by a basicSize of zero -- seven of that profile's
	 867 tests said so, in the ZeroDivide the Bugs2 work had just given
	 Float and LargeInteger.  Handing such a receiver back to its own
	 superclass is not a special case grudgingly admitted: this method
	 exists to teach 1983's probe loop about the nil wrapper, and a Set that
	 is not 1983's does not need teaching -- Pharo's already unwraps at
	 every site that compares.
	"
	length = 0 ifTrue: [^super findElementOrNil: anObject].
	pass := 1.
	"
	 The bucket comes from the IDENTITY hash, because identity is what
	 this class compares by.  1983 took `anObject hash', copying Set's
	 loop and changing only the comparison, and for every class with value
	 equality -- Array, OrderedCollection, Point, Date, a model object with
	 its own = and hash -- that hash is computed from the object's
	 contents.  Two things went wrong, both silently (Bugs08 OM-6):

	 * An element whose contents change after add: now hashes elsewhere,
	   so includes: and remove: probe the wrong cluster and miss it, and
	   add: of the same object stores it a second time.  An Array, an
	   OrderedCollection and a Point were each `not included' once each
	   had changed, and adding two of them again gave a size of 5 for
	   three objects.

	 * Distinct objects that are EQUAL -- precisely what an IdentitySet
	   exists to tell apart -- share one hash, so they share one cluster,
	   and every add: walks all of it: 8,000 empty Arrays took 23 seconds
	   to add, 8,000 Objects 50 ms.

	 identityHash is primitive 75, the number the object memory gives the
	 object for its life, so neither can happen.  A SmallInteger, which
	 has no object to number, answers itself -- its identity IS its value
	 (Object>>basicIdentityHash) -- so an IdentitySet of integers buckets
	 exactly as it did.  This is the hash IdentityDictionary and
	 WeakIdentityKeyDictionary already probe by, and the one Pharo's
	 IdentitySet>>scanFor: takes; asOop answers the same number, and
	 MethodDictionary probes from it unmixed (Bugs10 SIDE-29).

	 The hash is then mixed before it picks a bucket, in exactly the
	 arithmetic Set>>findElementOrNil: uses and for the reason given there
	 (Bugs3 B33).  An IdentitySet of SmallIntegers has the same
	 round-number fault as a Set of them, and an identity hash is an
	 allocation number: sequential, and the better for being spread.

	 And it is the identity hash of what the probe stands for: a
	 CollectionElement, the wrapper nil is stored as, is hashed by the nil
	 it encloses.  Every public path hands this method the raw nil, but
	 1983's fixCollisionsFrom:, re-homing the rest of a cluster after a
	 remove:, hands it a slot's contents -- the wrapper itself -- and the
	 wrapper's own identity hash is its allocation number, so it was moved
	 out of nil's cluster to wherever that number led: from then on
	 `includes: nil' was false, `remove: nil' ran the absent block and
	 `add: nil' stored a second nil beside the lost one, in 90 of 200
	 small sets that held nil and had other elements removed (Bugs10
	 KERNA-15).  Set is not caught, as its probe hashes with hash, which
	 the wrapper forwards; this one's became the identity hash with Bugs08
	 OM-6, which the wrapper rightly does not forward.
	"
	hash := (anObject class == CollectionElement
		ifTrue: [anObject enclosedElement]
		ifFalse: [anObject]) identityHash.
	index := (((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
				bitShift: -16) \\ length + 1.
	[(probe := self basicAt: index) == nil
		or: [probe == anObject
			or: [probe class == CollectionElement
				and: [probe enclosedElement == anObject]]]]
		whileFalse: [
			(index := index + 1) > length
				ifTrue: [
					index := 1.
					pass := pass + 1.
					pass > 2 ifTrue: [^self grow findElementOrNil: anObject]]].
	^index
]

{ #category : '*Collections-Protocol' }
IdentitySet >> bucketOf: anElement length: length [
	"The slot findElementOrNil: starts its probe for anElement at: the
	 mixed identity hash of what it stands for, a CollectionElement by the
	 nil it encloses (Bugs10 SIDE-19, Set>>closeGapAt:values:)."
	| hash |
	hash := (anElement class == CollectionElement
		ifTrue: [anElement enclosedElement]
		ifFalse: [anElement]) identityHash.
	^(((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
		bitShift: -16) \\ length + 1
]
