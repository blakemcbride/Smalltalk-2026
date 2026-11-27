"
Choosing a hash table size without computing one.

Pharo picks capacities from HashTableSizes, which searches for primes that
are not close to dividing the hashMultiply constant and do not divide
256**k +- a for small k -- Andres Valloud's criteria, and good ones.  It
computes that table at class-initialization time.

In the bootstrap it does not finish.  The twenty million bytecodes the
loader gives a class initializer are not enough for the search, nor are the
two hundred million an -eval is given, so HashTableSizes class>>initialize
never completes, sizes stays nil, sizeFor: answers nil, and every collection
created through new: is built with a nil capacity.  That is where `Smalltalk
size' being nil came from, and then `Smalltalk at: #Object' dumping core: the
whole image was full of half-made dictionaries.

So the table is written down instead of derived, and its class initializer
is on the loader's skip list (src/boot/bootstrap.c).  A constant that costs
seconds to recompute on every image build is a constant, not a computation.

The table is the search's own answer, every entry of it: Pharo's
computeSizes, run unchanged here under -tests' budget (about seven seconds),
less the 0 it puts first for its binary search.  That was claimed and not
so.  The table first written here was a geometric series of ratio about 4/3,
5 7 11 17 23 31 43 59 ... 19321921, sharing 8 of its 52 sizes with the
search's 115 and holding 8191, a prime next to a power of two, the first kind
the search rejects; and the one test that compares the two,
HashTableSizesTest, was excluded from both profiles on the ground that the
search does not finish, which it does.  With the test put back it failed on
its first assertion, `atLeast: -1000' answering 5 where Pharo's search
answers 7 (Bugs10 TESTS-3).  The test runs now, and
HashTableSizesCompatTest>>testTheTableIsThePharoSearchsAnswer compares the
whole table with the search.
"
Extension { #name : 'HashTableSizes' }

{ #category : '*Collections-Compat' }
HashTableSizes class >> atLeast: lowerLimit [
	"The next good table size at or above that, from a written-down table.

	 atLeast: and not sizeFor:, which was the first attempt and the wrong
	 hook: HashedCollection>>grow and >>growSize consult HashTableSizes
	 DIRECTLY, so overriding sizeFor: left every collection able to be made
	 and unable to grow.  It failed as `There is no free space in this
	 set!' -- a message from the scan that finds no empty slot, three steps
	 downstream of the method that should have enlarged the array."
	| sizes |
	sizes := HashTableSizes goodSizes.
	lowerLimit <= 0 ifTrue: [^sizes first].
	sizes do: [:each | each >= lowerLimit ifTrue: [^each]].
	"Past the table, answer an odd number, which is what Pharo's own
	 atLeast: does out here."
	^lowerLimit odd ifTrue: [lowerLimit] ifFalse: [lowerLimit + 1]
]

{ #category : '*Collections-Compat' }
HashTableSizes class >> goodSizes [
	"The sizes Pharo's HashTableSizes>>computeSizes answers, without the 0
	 it begins with: primes not close to a power of two, not close to
	 dividing the hashMultiply constant, not dividing 256**k +- a for small
	 k and a, about five to each power of two up to 2**30.  Written down
	 rather than searched for, and checked against the search by
	 HashTableSizesCompatTest (see the class comment, and Bugs10 TESTS-3).
	 An Array literal, never written into, so every worker may read it."
	^#(7 11 13 17 23 29 31 37 41 47 53 61 73 79 97 107 137 163 181 211
	    239 293 347 367 463 557 643 727 859 1097 1279 1451 1663 2213 2531
	    2897 3329 3823 4391 5051 5801 6659 7643 8783 10091 11587 13313
	    15287 17569 20173 23173 26627 35129 40343 46349 53233 70241 80687
	    92683 106487 140521 161377 185369 212969 244589 280963 322747
	    370759 425857 489179 561923 645481 741457 851723 1123841 1290983
	    1482919 1703437 2247673 2581907 2965847 3406841 4495357 5163797
	    5931649 6813673 8990687 10327627 11863289 13627357 17981399
	    20655181 23726569 27254671 35962753 41310361 47453149 54509341
	    71925533 82620719 94906297 109018691 143851009 165241457 189812533
	    218037343 287702021 330482857 379625083 436074697 575404003
	    660965629 759250133 872149373 1001836547)
]

