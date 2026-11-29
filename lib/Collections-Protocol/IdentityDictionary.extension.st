"
An IdentityDictionary that copies its values and refuses nil as a key.

1983's IdentityDictionary is the one Dictionary that is not a Set of
Associations: its keys live in the indexed slots, as a Set's elements do,
and its values in a parallel `valueArray'.  Two things follow from that
shape, and both of them went wrong.

A shallow copy shares the valueArray.  1983 knew, and gave the class its
own `copy' that copies it; but Object>>copy in this system is `shallowCopy
postCopy', and Dictionary>>postCopy -- which walks the slots replacing
Associations -- is inherited here, where the slots hold KEYS.  So
IdentityDictionary answers postCopy for itself: copy the valueArray, and
nothing else.

And a nil key looks exactly like an empty slot.  `at: nil put:' found the
first empty slot, counted a new entry, and stored nil into a slot that
already held nil -- so `size' said 1, `keys' said none, `at: nil ifAbsent:'
said absent, and a second `at: nil put:' found a DIFFERENT empty slot and
counted again, until fullCheck grew the table and rehashed the ghosts away
to a size of 0 (Bugs3 B44).  Bugs2's nil work gave Set and Dictionary a
wrapper for exactly this case; it did not reach here because this class
overrides at:put: and findKeyOrNil: and never saw the wrapper.

A third thing went wrong later, and it is the bucket.  findKeyOrNil: began
at `key asOop \\ length + 1', so the keys 1 to n of a counter sat in one
unbroken run, and removing them in order was quadratic (Bugs08 KERNA-8).
It takes the mixed hash Set, Dictionary and IdentitySet take now; see
findKeyOrNil: below, and MethodDictionary>>findKeyOrNil:, which keeps
1983's start because the interpreter probes from it.

Every method here that reaches 1983's shape begins by asking `self
basicSize = 0', and hands a receiver with no indexed part to super.  That
is the same test IdentitySet>>findElementOrNil: makes, for the same reason: profiles/pharo-collections supersedes this class
with Pharo's, whose IdentityDictionary is a Dictionary of Associations kept in
an `array' variable and defines none of these selectors -- so an extension
on IdentityDictionary is the most specific method there is for it, and it
would run 1983's body against Pharo's shape.  Pharo's Dictionary already
answers both questions correctly for Pharo's shape; super is it.

And both reach the valueArray as `self instVarAt: 2' rather than by name.
The name would be right, and it would be compiled once against the Pharo
class too, where no such variable exists; the loader then reports a
lower-case name nothing defines on every pharo-collections build, as a
block argument escaping its block, which it is not.  The second named
variable of a 1983 IdentityDictionary is valueArray -- tally is Set's and
comes first -- and the class definition it comes from is in sources/, which
does not change.
"
Extension { #name : 'IdentityDictionary' }

{ #category : '*Collections-Protocol' }
IdentityDictionary >> postCopy [
	"Copy the valueArray, and only that.

	 Not `super postCopy' for a 1983 receiver: Dictionary's walks the
	 indexed slots replacing each Association with a copy of itself, and
	 my slots hold keys, which have no `copy' worth making and must stay
	 identical -- identity is what this class looks them up by.  The slot
	 Array itself was already copied by shallowCopy; the values were not.
	 1983's own copy method, which is still here and still used by `copy',
	 does the same thing in its own way; this is for the callers that
	 reach postCopy directly, which is how Pharo code copies (Bugs3 B42)."
	self basicSize = 0 ifTrue: [^super postCopy].
	self instVarAt: 2 put: (self instVarAt: 2) copy
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> at: key put: value [
	"1983's, refusing nil as a key.

	 Refused rather than wrapped, and the choice was made on purpose.
	 Set and Dictionary wrap nil in a CollectionElement (Bugs2) because
	 their probe loop compares with =, which a wrapper can answer.  This
	 class probes with ==, and a wrapper is never identical to the nil it
	 wraps -- IdentitySet paid for that with a second comparison on every
	 collision, and here the same price would have to be paid in
	 findKeyOrNil:, associationsDo:, keyAtValue:ifAbsent:,
	 removeDangerouslyKey:ifAbsent: and noCheckAdd:with:, the whole of the
	 class's private machinery, for one key.  And it is a key nobody
	 needs here: nil is one object, so a Dictionary looks it up by
	 identity already.  A clear refusal, and `use a Dictionary', is the
	 whole of what the caller has to know (Bugs3 B44)."
	| index |
	self basicSize = 0 ifTrue: [^super at: key put: value].
	key == nil ifTrue: [
		^self error: 'an IdentityDictionary cannot hold nil as a key; a Dictionary can'].
	index := self findKeyOrNil: key.
	(self basicAt: index) == nil
		ifTrue:
			[tally := tally + 1.
			self basicAt: index put: key].
	(self instVarAt: 2) at: index put: value.
	self fullCheck.
	^value
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> findKeyOrNil: key [
	"The slot that holds key, or the empty slot where it would go.

	 1983's probe, with the bucket taken from a MIXED hash, as Set,
	 Dictionary and IdentitySet have taken theirs since Bugs3 B33 (Bugs08
	 KERNA-8).  1983 started at `key asOop \\ length + 1', and a
	 SmallInteger's oop is its value, so keys 1 to n sat in slots 2 to
	 n + 1: one unbroken run.  Adding and finding do not mind -- each key
	 is in its home slot -- but removing does.  removeDangerouslyKey:
	 ifAbsent: empties the slot and then walks on to the next nil, asking
	 this method of every key it passes whether it belongs further back;
	 with one run that is the rest of the table for every removal, so
	 removing the keys in ascending order, the order keys and keysDo: hand
	 them out in, is quadratic.  4,000 removeKey:s took 8.3 seconds and
	 20,000 did not finish in 100, where a Dictionary of the same keys took
	 a tenth of a second.  A registry keyed by a counter and emptied in
	 order is ordinary use.

	 The arithmetic is IdentitySet>>findElementOrNil:'s, on the identity
	 hash, which is what this class compares by: the same number asOop
	 answers, spread so that consecutive numbers land apart.

	 MethodDictionary, which inherits this, keeps 1983's start: the
	 interpreter probes a method dictionary from `identity hash \\
	 capacity' and the bootstrap places every method it compiles there
	 (src/interp/interp.c, src/boot/bootstrap.c), so its lookups must start
	 where they do.  See MethodDictionary>>findKeyOrNil:.

	 A receiver with no indexed part is Pharo's IdentityDictionary, under
	 profiles/pharo-collections; super is the method for that shape, as the
	 class comment says of the other two."
	| index length probe pass hash |
	length := self basicSize.
	length = 0 ifTrue: [^super findKeyOrNil: key].
	pass := 1.
	hash := key identityHash.
	index := (((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
				bitShift: -16) \\ length + 1.
	[(probe := self basicAt: index) == nil or: [probe == key]]
		whileFalse: [
			(index := index + 1) > length
				ifTrue: [
					index := 1.
					pass := pass + 1.
					pass > 2 ifTrue: [^self grow findKeyOrNil: key]]].
	^index
]

{ #category : '*Collections-Protocol' }
IdentityDictionary class >> new: size [
	"A new instance with room for size entries: 1983's, with a capacity
	 that is not a power of two rounded up to the next one instead of
	 refused.

	 1983 refused one -- `size must be a power of 2' -- and nothing that
	 sized an IdentityDictionary by its contents could call this without
	 knowing that.  Bugs08 KERNA-11 sized Dictionary>>select: and
	 Dictionary>>, by their contents, `n * 4 // 3 + 2', and an
	 IdentityDictionary inherits both, so a select:, a reject: or a `,'
	 of almost any size raised where it had answered (Bugs09 KERNA-1).
	 Set class>>new: takes any size; this one takes any size too, and
	 keeps the power of two 1983 asked for by rounding up to it.  A size
	 under 1 is 1, as Set's is.

	 Under profiles/pharo-collections the class is Pharo's, and this,
	 an extension, is still its most specific new: -- see the class
	 comment.  Pharo's new: takes a size as the room wanted and chooses
	 the capacity itself, so a size rounded up only asks it for more
	 room; the answer is the same kind of dictionary."
	| capacity |
	capacity := (size isInteger and: [size > 1])
		ifTrue: [1 bitShift: (size - 1) highBit]
		ifFalse: [1].
	^super new: capacity
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> removeKey: key ifAbsent: aBlock [
	"Dictionary's answer, the association removed, where 1983's answered
	 the receiver: its one statement, `self removeDangerouslyKey: key
	 ifAbsent: [^errorBlock value]', has no ^, so `(d removeKey: #a)
	 value' was the dictionary (Object>>value) on an IdentityDictionary
	 and 1 on a Dictionary (Bugs09 KERNA-3).  1983's comment on
	 Dictionary's says the value; its code, and chapter 13 of the manual,
	 say the association, and this follows the code.  The association is
	 made here, since an IdentityDictionary keeps keys and values in two
	 arrays and holds none.  Pharo's shape goes to super, as at the top
	 of this file: under pharo-collections this answered 1983's way for
	 Pharo's class and left the key in it.

	 The association is made BEFORE the key is taken out, and the key is
	 taken out by Set>>closeGapAt:values:, which moves the values beside
	 the keys and changes nothing until it can no longer be stopped
	 (Bugs10 SIDE-19).  Made after, an OutOfMemory at its allocation, or a
	 RecursionDepthExceeded at its send, left the key gone and its value
	 with it, the answer that held them never handed back.  The one probe
	 finds both the value and the slot, where at:ifAbsent: and then
	 removeDangerouslyKey:ifAbsent: probed twice, so the removal costs
	 what it did before."
	| location answer |
	self basicSize = 0 ifTrue: [^super removeKey: key ifAbsent: aBlock].
	location := self findKeyOrNil: key.
	(self basicAt: location) == nil ifTrue: [^aBlock value].
	answer := Association key: key value: ((self instVarAt: 2) at: location).
	self closeGapAt: location values: (self instVarAt: 2).
	^answer
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> includesAssociation: anAssociation [
	"Whether I hold anAssociation's key, by identity, with a value equal
	 to its value.  Dictionary's asks Set>>includes: for an equal
	 Association in the indexed part, where an IdentityDictionary keeps
	 its keys and none, so it answered false for every pair it held
	 (Bugs09 KERNA-3).  Pharo's shape goes to super, as at the top of
	 this file."
	| value |
	self basicSize = 0 ifTrue: [^super includesAssociation: anAssociation].
	value := self at: anAssociation key ifAbsent: [^false].
	^value = anAssociation value
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> removeAssociation: anAssociation ifAbsent: aBlock [
	"Remove anAssociation's key if I hold it with that value, and answer
	 anAssociation; otherwise aBlock's value.  Dictionary's is Set's
	 remove:ifAbsent: of the Association, which an IdentityDictionary
	 never finds, so this ran aBlock and removeAssociation: raised `Object
	 is not in the collection' for a pair it held (Bugs09 KERNA-3).
	 Pharo's shape goes to super, as at the top of this file."
	self basicSize = 0 ifTrue: [
		^super removeAssociation: anAssociation ifAbsent: aBlock].
	(self includesAssociation: anAssociation) ifFalse: [^aBlock value].
	self removeKey: anAssociation key ifAbsent: [^aBlock value].
	^anAssociation
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> removeDangerouslyKey: key ifAbsent: errorBlock [
	"Take key and its value out, or answer errorBlock's value if key is
	 not here.  1983's, closing the gap with Set>>closeGapAt:values:,
	 which moves the values beside the keys (Bugs10 SIDE-19).  1983's
	 cleared the two slots and then re-probed every key of the cluster
	 after them with findKeyOrNil:, moving each with swap:with:, which
	 swaps the keys and then, a send later, the values -- an error at the
	 re-probe left keys unfindable, and one between the two swaps a key
	 beside another key's value.  A MethodDictionary comes here on the
	 copy its removeKey: makes and becomes, so its own entries never were
	 at risk; the copy now is not either.  Pharo's IdentityDictionary, under
	 pharo-collections, has no method of this name, and one of its shape is
	 handed to its removeKey:ifAbsent:."
	| location |
	self basicSize = 0 ifTrue: [self removeKey: key ifAbsent: [^errorBlock value]. ^self].
	location := self findKeyOrNil: key.
	(self basicAt: location) == nil ifTrue: [^errorBlock value].
	self closeGapAt: location values: (self instVarAt: 2)
]

{ #category : '*Collections-Protocol' }
IdentityDictionary >> bucketOf: aKey length: length [
	"The slot findKeyOrNil: starts its probe for aKey at: its identity
	 hash, mixed (Bugs10 SIDE-19, Set>>closeGapAt:values:)."
	| hash |
	hash := aKey identityHash.
	^(((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
		bitShift: -16) \\ length + 1
]
