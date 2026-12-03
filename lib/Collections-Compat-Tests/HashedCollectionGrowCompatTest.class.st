"
Pharo's hashed collections, growing when an error comes in the middle.

Pharo's HashedCollection>>grow, Set>>grow and WeakSet>>growTo: put the new
empty table in place first and then added the elements back one at a time,
so an Error raised at one of the refill's sends -- a key's hash, a timeout
delivered by signalException:, a RecursionDepthExceeded -- and handled by
whoever sent add: left the collection holding only what had been moved, a
tally that agreed, and no word of the rest (Bugs11 KERNA-4).
lib/Collections-Compat and lib/Collections-Weak-Compat fill the new table
aside and put it in place whole, and take the new element back out when
its add: does not finish.  Each test fills a collection to the add: that
grows it, makes the third hash of that add: raise -- the add's own probe
is the first, so the third is in the refill, one element moved -- and asks
that every element it held is still in it, the new one not, and that it
takes the new one once the hash is mended.  Loaded by pharo-collections
and pharo-weak, the two profiles that load Collections-Compat, and scored
with them in tests/profiles.expected.
"
Class {
	#name : 'HashedCollectionGrowCompatTest',
	#superclass : 'TestCase',
	#category : 'Collections-Compat-Tests'
}

{ #category : 'private' }
HashedCollectionGrowCompatTest >> check: newBlock add: addBlock includes: includesBlock size: sizeBlock [
	^self check: newBlock add: addBlock includes: includesBlock size: sizeBlock
		capacity: [:c | c capacity]
]

{ #category : 'private' }
HashedCollectionGrowCompatTest >> check: newBlock add: addBlock includes: includesBlock size: sizeBlock capacity: capacityBlock [
	"Fill the collection newBlock answers to one key short of the add:
	 that grows it, found by filling another first; then make that add:'s
	 third hash raise, and check what is left."
	| fuse probe keys capacity n coll extra raised |
	fuse := Array with: 0.
	probe := newBlock value.
	keys := OrderedCollection new.
	capacity := capacityBlock value: probe.
	[(capacityBlock value: probe) = capacity] whileTrue: [ | k |
		k := GrowFaultKey value: keys size + 1 fuse: fuse.
		keys add: k.
		addBlock value: probe value: k].
	n := keys size - 1.
	coll := newBlock value.
	(keys first: n) do: [:k | addBlock value: coll value: k].
	self assert: (capacityBlock value: coll) equals: capacity.
	extra := keys last.
	fuse at: 1 put: 3.
	raised := false.
	[addBlock value: coll value: extra]
		on: Error
		do: [:e | raised := true. e return: nil].
	self assert: raised.
	fuse at: 1 put: 0.
	self assert: (sizeBlock value: coll) equals: n.
	(keys first: n) do: [:k | self assert: (includesBlock value: coll value: k)].
	self deny: (includesBlock value: coll value: extra).
	addBlock value: coll value: extra.
	self assert: (sizeBlock value: coll) equals: n + 1.
	keys do: [:k | self assert: (includesBlock value: coll value: k)].
	self deny: (capacityBlock value: coll) = capacity
]

{ #category : 'tests' }
HashedCollectionGrowCompatTest >> testSetGrow [
	self
		check: [Set new]
		add: [:s :k | s add: k]
		includes: [:s :k | s includes: k]
		size: [:s | s size]
]

{ #category : 'tests' }
HashedCollectionGrowCompatTest >> testDictionaryGrow [
	self
		check: [Dictionary new]
		add: [:d :k | d at: k put: k value]
		includes: [:d :k | (d at: k ifAbsent: [nil]) = k value]
		size: [:d | d size]
]

{ #category : 'tests' }
HashedCollectionGrowCompatTest >> testBagGrow [
	"A Bag counts in a Dictionary, its first instance variable, which
	 grows as testDictionaryGrow's does."
	self
		check: [Bag new]
		add: [:b :k | b add: k]
		includes: [:b :k | b includes: k]
		size: [:b | b size]
		capacity: [:b | (b instVarAt: 1) capacity]
]

{ #category : 'tests' }
HashedCollectionGrowCompatTest >> testWeakSetGrow [
	"The keys are held by the test, so none is collected; WeakSet>>grow
	 first refills at the same size, and the third hash is in that."
	self
		check: [WeakSet new]
		add: [:s :k | s add: k]
		includes: [:s :k | s includes: k]
		size: [:s | s size]
]

{ #category : 'tests' }
HashedCollectionGrowCompatTest >> testWeakKeyDictionaryGrow [
	self
		check: [WeakKeyDictionary new]
		add: [:d :k | d at: k put: k value]
		includes: [:d :k | (d at: k ifAbsent: [nil]) = k value]
		size: [:d | d size]
]

{ #category : 'tests' }
HashedCollectionGrowCompatTest >> testCompactAndRehashAreWholeOrNotDone [
	"growTo:, which compact and rehash come to, refills aside too: the
	 third hash of a compact raises and the Set is as it was."
	| fuse s keys |
	fuse := Array with: 0.
	s := Set new: 200.
	keys := (1 to: 10) collect: [:i | GrowFaultKey value: i fuse: fuse].
	keys do: [:k | s add: k].
	fuse at: 1 put: 3.
	self should: [s compact] raise: Error.
	fuse at: 1 put: 0.
	self assert: s size equals: 10.
	keys do: [:k | self assert: (s includes: k)].
	fuse at: 1 put: 3.
	self should: [s rehash] raise: Error.
	fuse at: 1 put: 0.
	self assert: s size equals: 10.
	keys do: [:k | self assert: (s includes: k)].
	s compact.
	self assert: s capacity < 200.
	keys do: [:k | self assert: (s includes: k)]
]
