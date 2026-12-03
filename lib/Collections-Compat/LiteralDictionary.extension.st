"
LiteralDictionary's class rule, kept when its Dictionary is Pharo's.

A LiteralDictionary is the 1983 Encoder's literal frame in the making, and
two literals are one in it only if they are the same by the C compiler's
rule, isLiteral:sameAs: in lib/Compiler-Fixes -- the same class and the
same bits -- so that 2 and 2.0, or 0.0 and -0.0, get two slots (Bugs09
COMP-3).  1983 keeps that rule in findKeyOrNil:, which lib/Compiler-Fixes
restates.  But LiteralDictionary is `Dictionary variableSubclass:', and
under the two profiles that supersede Dictionary it inherits Pharo's,
whose at:put:, at:ifAbsent: and includesKey: probe through
findElementOrNil: and scanFor:, never findKeyOrNil:, and scanFor: matches
by =.  So a doIt evaluated in a context -- the Debugger's code pane, and
every caller of Compiler>>evaluate:in:to:notifying:ifFail: with one, which
1983's Encoder compiles -- found 2.0 already in the frame as the standard
literal 2 and pushed that: `2.0' answered the SmallInteger 2, `0.0' and
`-0.0' 0, `{3. 3.0}' (3 3), and `2.0 / 4' the Fraction 1/2 (Bugs11
KERNA-1).  Compiler evaluate:, the C compiler, was right throughout.

So LiteralDictionary answers its own scanFor: for Pharo's shape: Pharo's
Dictionary>>scanFor:, the same start and the same linear probe, with the
class rule in place of =.  homeSlotOf: answers where it starts, so that a
removal closes its gap by HashedCollection>>closeGapAt: (Bugs10 SIDE-26).
Only pharo-collections and pharo-weak load this package; every other
profile's LiteralDictionary inherits 1983's Dictionary and keeps
findKeyOrNil:.
"
Extension { #name : 'LiteralDictionary' }

{ #category : '*Collections-Compat' }
LiteralDictionary >> scanFor: anObject [
	"The slot of array holding the association whose key is the same
	 literal as anObject by isLiteral:sameAs:, or the empty slot where it
	 would go, or 0 if there is neither: Pharo's Dictionary>>scanFor:
	 with the class rule in place of = (Bugs11 KERNA-1; see the comment
	 above)."
	| element start finish |
	finish := array size.
	start := anObject hash \\ finish + 1.
	start to: finish do: [:index |
		((element := array at: index) == nil
			or: [self isLiteral: element key sameAs: anObject])
			ifTrue: [^index]].
	1 to: start - 1 do: [:index |
		((element := array at: index) == nil
			or: [self isLiteral: element key sameAs: anObject])
			ifTrue: [^index]].
	^0
]

{ #category : '*Collections-Compat' }
LiteralDictionary >> homeSlotOf: anAssociation [
	"Where my scanFor: starts: the hash of the key (Bugs11 KERNA-1; see
	 HashedCollection>>closeGapAt:)."
	^anAssociation key hash \\ array size + 1
]

{ #category : '*Collections-Compat' }
LiteralDictionary >> homeSlotsMatchScanFor [
	"At once for an instance of exactly me, whose scanFor: and
	 homeSlotOf: are both mine (Bugs11 KERNA-1; see
	 HashedCollection>>homeSlotsMatchScanFor)."
	^self class == LiteralDictionary or: [super homeSlotsMatchScanFor]
]
