"
LiteralDictionary>>findKeyOrNil:, in step with the Set probe it grows by.

A LiteralDictionary is the compiler's literal frame in the making: a
Dictionary whose keys must match by class as well as by value, so that 0
and 0.0 get two slots.  1983 gives it a findKeyOrNil: of its own, the
Dictionary loop with that class check added, and leaves grow and rehash
inherited -- which place each association through Set>>noCheckAdd: and so
through Set>>findElementOrNil:.  That was consistent in 1983 because both
loops began at `hash \\ length + 1'.

Bugs3 B33 changed where Set>>findElementOrNil: and Dictionary>>findKeyOrNil:
begin -- the hash is mixed first, so that round numbers spread over a
power-of-two table -- and a LiteralDictionary that kept 1983's loop would
then look for a key at one slot after growing had put it at another.  The
miss is not an error, only a second slot for a literal already in the
frame, which is exactly the kind of fault that never fails a test.  So this
is 1983's method with the same mixing written in, and the class check kept.
"
Extension { #name : 'LiteralDictionary' }

{ #category : '*Compiler-Fixes' }
LiteralDictionary >> findKeyOrNil: key [
	"The slot key's association is in, or the empty slot it would go in:
	 Dictionary>>findKeyOrNil: with 1983's class check.  The mixing must
	 stay the arithmetic Set>>findElementOrNil: uses; see the comment at
	 the top of this file.

	 Two literals are one by the C compiler's rule, isLiteral:sameAs:, not
	 by = (Bugs09 COMP-3).  1983's Encoder still compiles a doIt in a
	 context, which is what the Debugger's code pane evaluates, and there
	 0.0 = -0.0 and #(1) = #(1.0) merged the second literal into the
	 first: `{0.0. -0.0}' answered (0.0 0.0) and `{-0.0 printString. 0.0
	 printString}' ('-0.0' '-0.0'), where every other compile keeps them
	 apart (same_literal in compiler.c, since KERNB-3's merge)."
	| location length probe pass hash |
	length := self basicSize.
	length = 0 ifTrue: [^super findKeyOrNil: key].
	pass := 1.
	hash := key hash.
	location := (((hash + (hash bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1)
				bitShift: -16) \\ length + 1.
	[(probe := self basicAt: location) == nil
		or: [self isLiteral: probe key sameAs: key]]
		whileFalse: [
			(location := location + 1) > length
				ifTrue: [
					location := 1.
					pass := pass + 1.
					pass > 2 ifTrue: [^self grow findKeyOrNil: key]]].
	^location
]

{ #category : '*Compiler-Fixes' }
LiteralDictionary >> isLiteral: a sameAs: b [
	"Whether a method that pushes both a and b may push one of them twice:
	 compiler.c's same_literal, so that the two compilers agree on what a
	 literal is (Bugs09 COMP-3).  The class must match as well as the
	 contents -- 3 and 3.0 are =, and a method that pushes both pushes
	 both -- and the contents are the object's own bits, not =: 0.0 and
	 -0.0 are = and are not one literal.  An Array is the same as another
	 whose elements are each the same by this rule, which is stricter than
	 1983's Array = (#(1) = #(1.0) there); any other object with pointer
	 fields only as itself."
	^self isLiteral: a sameAs: b depth: 0
]

{ #category : '*Compiler-Fixes' }
LiteralDictionary >> isLiteral: a sameAs: b depth: depth [
	| n |
	a == b ifTrue: [^true].
	(depth > 16 or: [a class ~~ b class or: [a class == SmallInteger]]) ifTrue: [^false].
	a class isPointers ifTrue: [
		a class == Array ifFalse: [^false].
		(n := a size) = b size ifFalse: [^false].
		1 to: n do: [:i |
			(self isLiteral: (a at: i) sameAs: (b at: i) depth: depth + 1)
				ifFalse: [^false]].
		^true].
	(n := a basicSize) = b basicSize ifFalse: [^false].
	1 to: n do: [:i | (a basicAt: i) = (b basicAt: i) ifFalse: [^false]].
	^true
]
