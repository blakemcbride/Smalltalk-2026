"
RunArray class>>new:, which every other ArrayedCollection has.

A RunArray stores two ordinary Arrays -- run lengths and the value each run
repeats -- so it has named instance variables and no indexed ones, and
`Behavior>>new:' hands an unindexable class straight to a primitive that
fails.  `RunArray new: 0' therefore answered `Error: a primitive has
failed' (Bugs4, section 11), which says nothing about what went wrong and
is the same message a caller gets for a dozen unrelated faults.  It is
reachable from ordinary collection code: `species new: size' is how
ArrayedCollection builds its answers.

The class already knows how to make one of a given size -- `new: size
withAll: value' is 1983's, and it is one run of that length -- so `new:' is
that with nil, which is exactly what `Array new: 5' means by five slots.
`new: 0' answers an empty RunArray, the same object `RunArray new' answers.

Filling with nil rather than raising is the honest reading of the request,
but it does not make a RunArray writable: the class has no `at:put:', in
1983 or here, and the sender that wanted to fill one in gets told so at the
store instead of at the allocation.  That is a better place to be told,
because the message names the operation the class actually lacks.

A RunArray's indexes are checked as every other collection's are (Bugs10
KERNA-1): at: and copyFrom:to: hold to 1..size, the walk the runs are read
by tolerates one past each end and nothing further, and new:withAll:
refuses a negative size.
"
Extension { #name : 'RunArray' }

{ #category : '*Collections-Protocol' }
RunArray class >> new: size [
	"Answer a RunArray of size nils -- one run, exactly as `new: size
	 withAll: nil'.  See the comment above."

	^self new: size withAll: nil
]

{ #category : '*Collections-Protocol' }
RunArray class >> new: size withAll: value [
	"Answer a RunArray of size elements, every one value.

	 1983's, with a negative size refused.  1983 took the size as the
	 length of the one run without looking at it, so `new: -1 withAll: 7'
	 made a RunArray whose size was -1 -- an object no other collection
	 can be, which every walk over its runs then read wrongly (Bugs10
	 KERNA-1).  Array new: -1 is refused, and so is this."

	size < 0 ifTrue:
		[^self error: 'a RunArray cannot have ', size printString, ' elements'].
	size = 0 ifTrue: [^self new].
	^self runs: (Array with: size) values: (Array with: value)
]

{ #category : '*Collections-Protocol' }
RunArray >> at: index [
	"Answer my element at index, which has to be one of my elements.

	 1983's at: is the walk below with nothing checked, and the walk puts
	 every index past the end in the last run and every index below 1 in
	 the first, so `(RunArray new: 3 withAll: 7) at: 100' answered 7 and
	 `at: -5' answered 7 where every other SequenceableCollection, and
	 Text>>at: for the same index, raises SubscriptOutOfBounds (Bugs10
	 KERNA-1).  The walk keeps the one-past-each-end tolerance it was
	 written with, for the scanners that ask Text>>emphasisAt: and
	 runLengthFor: about the place after the last character; the public
	 at: is an element or an index error."

	(index isInteger and: [index >= 1 and: [index <= self size]])
		ifFalse: [^self errorSubscriptBounds: index].
	^self at: index setRunOffsetAndValue: [:run :offset :value | value]
]

{ #category : '*Collections-Protocol' }
RunArray >> at: index setRunOffsetAndValue: aBlock [
	"Supply all run information to aBlock: the run index lies in, its
	 zero-based offset in that run, and the run's value.

	 1983's, with its bounds checked.  1983's comment says it `Tolerates
	 index=0 and index=size+1 for copyReplace:', and it did that by checking
	 nothing at all: any index past the end fell into the last run, any
	 index below 1 into the first, and a RunArray with no runs answered
	 an index error for index 0 whatever it was asked.  So at: answered a
	 value for every index, runLengthAt: answered a negative length, and
	 copyFrom:to: with a stop past the end built elements the receiver
	 never had -- `copyFrom: 3 to: 4' of a three-element RunArray answered
	 two -- and `'abc' asText emphasisAt: 4000' answered 1 (Bugs10
	 KERNA-1).

	 The two indexes the comment names are still answered, because the
	 text scanners and the editor ask about them: one past the last
	 character is where a line that ends the text begins, and where the
	 cursor sits after the last character typed, and its emphasis is the
	 last run's.  Index 0 answers the first run with offset -1, as 1983
	 did.  Anything further out is SubscriptOutOfBounds, as it is for
	 every other collection."

	| run limit position |
	limit := runs size.
	(limit = 0 or: [index < 0]) ifTrue: [^self errorSubscriptBounds: index].
	run := 1.
	position := index.
	[run <= limit and: [position > (runs at: run)]]
		whileTrue:
			[position := position - (runs at: run).
			run := run + 1].
	run > limit
		ifTrue:
			["adjustment for size+1, and nothing further"
			run := run - 1.
			position := position + (runs at: run).
			position > ((runs at: run) + 1)
				ifTrue: [^self errorSubscriptBounds: index]].
	^aBlock
		value: run	"an index into runs and values"
		value: position - 1	"zero-based offset from beginning of this run"
		value: (values at: run)	"value for this run"
]
