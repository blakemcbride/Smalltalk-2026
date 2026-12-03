"
Pharo's MethodDictionary as these two profiles run it.  Its sizing sends
asLargerPowerOfTwo, which nothing answered until lib/Collections-Compat
did, so new:, newFrom:, compactWithoutBecome and compact all raised, and
nothing had sent the last of them since Bugs10 KERNB-5 rewrote it (Bugs11
KERNA-2).  These run each, and compact on a dictionary of methods.
MethodDictionary class>>compactAllInstances, which works on every class in
the image while other workers look methods up in them, is checked in
test_serve_faults.c, in an image of its own.  Loaded by pharo-collections
and pharo-weak, the two profiles that load Collections-Compat, and scored
with them in tests/profiles.expected.
"
Class {
	#name : 'MethodDictionaryCompatTest',
	#superclass : 'TestCase',
	#category : 'Collections-Compat-Tests'
}

{ #category : 'private' }
MethodDictionaryCompatTest >> someMethodsOfObject: n [
	"n selectors of Object's, each with its method, as Associations."
	| sels |
	sels := Object selectors asSortedCollection asArray first: n.
	^sels collect: [:s | s -> (Object compiledMethodAt: s)]
]

{ #category : 'tests' }
MethodDictionaryCompatTest >> testAsLargerPowerOfTwo [
	"The least power of two not less than the receiver, Pharo's (Bugs11
	 KERNA-2), for SmallIntegers and a LargePositiveInteger."
	| big |
	#(0 1 2 3 4 5 7 8 9 1000 1024 1025)
		with: #(1 1 2 4 4 8 8 8 16 1024 1024 2048)
		do: [:n :want | self assert: n asLargerPowerOfTwo equals: want].
	big := 1 bitShift: 70.
	self assert: big asLargerPowerOfTwo equals: big.
	self assert: (big + 1) asLargerPowerOfTwo equals: (1 bitShift: 71).
	self assert: 64 isPowerOfTwo.
	self deny: 0 isPowerOfTwo.
	self deny: 12 isPowerOfTwo.
	self deny: -4 isPowerOfTwo
]

{ #category : 'tests' }
MethodDictionaryCompatTest >> testNewSizesForItsElements [
	"new: makes room for that many methods in a power of two with a
	 quarter free; each raised `asLargerPowerOfTwo not understood' (Bugs11
	 KERNA-2)."
	self assert: (MethodDictionary new: 5) capacity equals: 8.
	self assert: (MethodDictionary new: 24) capacity equals: 32.
	self assert: (MethodDictionary new: 25) capacity equals: 64.
	self assert: (MethodDictionary sizeFor: 0) equals: 1.
	self assert: (MethodDictionary new: 5) isEmpty
]

{ #category : 'tests' }
MethodDictionaryCompatTest >> testNewFrom [
	"newFrom: a collection of Associations, through new: (Bugs11
	 KERNA-2)."
	| assocs d |
	assocs := self someMethodsOfObject: 6.
	d := MethodDictionary newFrom: assocs.
	self assert: d size equals: 6.
	assocs do: [:a | self assert: (d at: a key) == a value].
	self assert: d isHealthy
]

{ #category : 'tests' }
MethodDictionaryCompatTest >> testCompactWithoutBecome [
	"A copy at the load factor new: gives, holding every entry; the
	 receiver is left as it was (Bugs11 KERNA-2)."
	| assocs d c |
	assocs := self someMethodsOfObject: 5.
	d := MethodDictionary new.
	assocs do: [:a | d at: a key put: a value].
	c := d compactWithoutBecome.
	self deny: c == d.
	self assert: c capacity equals: 8.
	self assert: d capacity equals: 32.
	self assert: c size equals: 5.
	assocs do: [:a | self assert: (c at: a key) == a value].
	self assert: c isHealthy
]

{ #category : 'tests' }
MethodDictionaryCompatTest >> testCompactIsInPlace [
	"compact, Bugs10 KERNB-5's, which ends in become: and had never run
	 (Bugs11 KERNA-2): the same object, smaller, with every entry."
	| assocs d same |
	assocs := self someMethodsOfObject: 5.
	d := MethodDictionary new.
	assocs do: [:a | d at: a key put: a value].
	same := d.
	d compact.
	self assert: d == same.
	self assert: d capacity equals: 8.
	self assert: d size equals: 5.
	assocs do: [:a | self assert: (d at: a key) == a value].
	self assert: d isHealthy
]

{ #category : 'tests' }
MethodDictionaryCompatTest >> testCompactOfAClassStillFindsItsMethods [
	"A class's own method dictionary compacted in place, as
	 compactAllInstances compacts it, under the lock its writers hold: the
	 class answers every method it answered (Bugs11 KERNA-2)."
	| c before |
	c := Object subclass: #MethodDictionaryCompatProbe
		instanceVariableNames: '' classVariableNames: ''
		poolDictionaries: '' category: 'Collections-Compat-Tests-Probe'.
	[1 to: 7 do: [:i | c compile: 'k', i printString, ' ^', i printString classified: 'x'].
	 before := c methodDict capacity.
	 LibraryLocks holdingMethods: [c methodDict compact].
	 self assert: before equals: 32.
	 self assert: c methodDict capacity equals: 16.
	 1 to: 7 do: [:i |
		self assert: (c new perform: ('k', i printString) asSymbol) equals: i]]
		ensure: [c removeFromSystem]
]
