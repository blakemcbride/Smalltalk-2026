"
Bag>>add:withOccurrences:, the st2026 rule kept when the Bag is Pharo's.

lib/Collections-Protocol refuses a count below zero and adds nothing for a
count of zero (Bugs02: `add: 3 withOccurrences: -2' made a Bag whose size
was -2).  The two profiles that load this package supersede Bag with
Pharo's, whose add:withOccurrences: stores whatever count it is given, and
the supersession keeps a selector, not a method: the lib one went with the
1983 class.  So under them `add: #a withOccurrences: -2' gave a Bag of
size -2 whose asArray failed with `a primitive has failed', and `add: #z
withOccurrences: 0' stored a count of 0, so that an empty Bag answered
true to includes: #z and remove: #z took it out and left size -1 (Bugs11
KERNA-7).  The method is restated here, which loads after Pharo's Bag,
the way this package restates Pharo's Dictionary>>removeKey:ifAbsent: and
Set>>remove:ifAbsent: for faults of their own.
"
Extension { #name : 'Bag' }

{ #category : '*Collections-Compat' }
Bag >> add: newObject withOccurrences: anInteger [
	"Add newObject anInteger times and answer it, refusing a count below
	 zero; a count of zero adds nothing -- lib/Collections-Protocol's rule
	 (Bugs02), which Pharo's Bag replaced (Bugs11 KERNA-7; see the comment
	 above).  contents is Pharo's Dictionary here, so the count is read
	 once, with at:ifAbsent:."
	anInteger < 0 ifTrue: [
		^self error: 'a Bag cannot hold an element ', anInteger printString,
			' times'].
	anInteger = 0 ifTrue: [^newObject].
	contents at: newObject put: (contents at: newObject ifAbsent: [0]) + anInteger.
	^newObject
]
