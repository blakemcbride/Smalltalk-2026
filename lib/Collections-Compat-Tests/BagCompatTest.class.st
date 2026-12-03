"
Bag>>add:withOccurrences: under Pharo's Bag.

lib/Collections-Protocol refuses a count below zero and adds nothing for
zero (Bugs02); the two profiles that load Collections-Compat replace Bag
with Pharo's, which stored any count, and lib/Collections-Compat restates
the rule (Bugs11 KERNA-7).  Loaded by pharo-collections and pharo-weak and
scored with them in tests/profiles.expected.
"
Class {
	#name : 'BagCompatTest',
	#superclass : 'TestCase',
	#category : 'Collections-Compat-Tests'
}

{ #category : 'tests' }
BagCompatTest >> testANegativeCountIsRefused [
	"Pharo's made a Bag of size -2 whose asArray failed (Bugs11
	 KERNA-7)."
	| b |
	b := Bag new.
	self should: [b add: #a withOccurrences: -2] raise: Error.
	self assert: b size equals: 0.
	self assert: b asArray equals: #().
	self deny: (b includes: #a)
]

{ #category : 'tests' }
BagCompatTest >> testACountOfZeroAddsNothing [
	"Pharo's stored the 0, so an empty Bag included #z and remove: #z
	 left it of size -1 (Bugs11 KERNA-7)."
	| b |
	b := Bag new.
	self assert: (b add: #z withOccurrences: 0) equals: #z.
	self assert: b size equals: 0.
	self assert: b isEmpty.
	self deny: (b includes: #z).
	self assert: (b occurrencesOf: #z) equals: 0.
	self should: [b remove: #z] raise: Error.
	self assert: b size equals: 0
]

{ #category : 'tests' }
BagCompatTest >> testAPositiveCountAdds [
	| b |
	b := Bag new.
	b add: #a withOccurrences: 3.
	b add: #a withOccurrences: 2.
	b add: #b.
	self assert: (b occurrencesOf: #a) equals: 5.
	self assert: b size equals: 6
]
