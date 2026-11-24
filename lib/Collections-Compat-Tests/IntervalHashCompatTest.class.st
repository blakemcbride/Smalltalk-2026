"
What lib/Collections-Compat changes underneath the rest of the library,
checked where it changes it.  Collections-Compat makes SmallInteger>>hash a
mix of the number (Bugs08 KERNA-9), and anything that assumed a
SmallInteger hashes as itself is right under every other profile and wrong
under this one: test_image.c, which runs st2026, could not see it.  Loaded
by pharo-collections and pharo-weak, the two profiles that load
Collections-Compat, and scored with them in tests/profiles.expected.
"
Class {
	#name : 'IntervalHashCompatTest',
	#superclass : 'TestCase',
	#category : 'Collections-Compat-Tests'
}

{ #category : 'tests' }
IntervalHashCompatTest >> testIntervalHashesAsItsArray [
	"An Interval of more than thirty-two SmallIntegers hashes its sample
	 without sending at:, and folded in the numbers themselves where the
	 Array of the same elements folds in their hashes; with the hash
	 mixed, the two -- equal both ways -- hashed apart and neither a Set
	 nor a Dictionary found the one holding the other (Bugs09 KERNA-2).
	 Thirty-two takes the shared body and always agreed; the rest
	 straddle it, step by three, go backwards and cross zero."
	| i a |
	self deny: 5 hash = 5.
	#(32 33 40 1000) do: [:n |
		i := 1 to: n.
		a := i asArray.
		self assert: a equals: i.
		self assert: a hash equals: i hash].
	{1 to: 100 by: 3. 100 to: 1 by: -1. -50 to: 50} do: [:each |
		self assert: each asArray hash equals: each hash].
	i := 1 to: 40.
	a := i asArray.
	self assert: ((Set with: a) includes: i).
	self assert: ((Set with: i) includes: a).
	self assert: ((Dictionary new at: a put: 1; yourself) at: i ifAbsent: [0]) equals: 1
]
