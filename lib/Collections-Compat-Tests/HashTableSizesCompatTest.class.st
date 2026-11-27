"
lib/Collections-Compat answers every hash table capacity of these two
profiles from a written-down table and says it is the answer of Pharo's
search.  Here the search is run and the table compared with it, so that the
claim is checked and not only made: the table first written there shared 8
of its 52 sizes with the search's 115, and nothing said so (Bugs10
TESTS-3).  Pharo's own HashTableSizesTest checks atLeast: against the
search's basicAtLeast: for sizes up to a thousand, and runs beside this.
Loaded by pharo-collections and pharo-weak, the two profiles that load
Collections-Compat, and scored with them in tests/profiles.expected.
"
Class {
	#name : 'HashTableSizesCompatTest',
	#superclass : 'TestCase',
	#category : 'Collections-Compat-Tests'
}

{ #category : 'tests' }
HashTableSizesCompatTest >> testTheTableIsThePharoSearchsAnswer [
	"Every entry, against HashTableSizes class>>sizes, which runs Pharo's
	 computeSizes once and keeps it -- about seven seconds, and
	 HashTableSizesTest's basicAtLeast: then finds it kept.  The search
	 puts a 0 first for its binary search, and the table leaves it out."
	| searched |
	searched := HashTableSizes sizes.
	self assert: searched first equals: 0.
	self
		assert: HashTableSizes goodSizes asArray
		equals: (searched copyFrom: 2 to: searched size) asArray
]
