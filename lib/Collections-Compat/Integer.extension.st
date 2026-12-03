"
The powers of two Pharo's MethodDictionary sizes itself by.

Pharo's MethodDictionary class>>sizeFor: is `(n * 4 // 3 max: 1)
asLargerPowerOfTwo', and nothing in the 1983 library, in lib/ or in the
imported Pharo packages defined asLargerPowerOfTwo -- it is the one
selector the imported Collections-Support, Collections-Unordered,
Collections-Weak and Kernel-CodeModel methods send that no class answered.
So under the two profiles that supersede MethodDictionary every path
through new: raised: `MethodDictionary new: 5', newFrom:,
compactWithoutBecome, and the compact Bugs10 KERNB-5 rewrote to end in
become:, which had therefore never run.  MethodDictionary new asks
newForCapacity: 32 itself, which is why nothing else noticed.  Pharo's own
cleanup, HashedCollection compactAll, reaches compactWithoutBecome for
every method dictionary in the image: under -serve each unhandled error
answered nil, nil was taken for every dictionary's compacted copy, and the
elementsForwardIdentityTo: that ends it made every class's method
dictionary nil -- the image could find no method at all (Bugs11 KERNA-2).

Pharo's definitions: a power of two is a positive number with one bit
set, and the larger power of two of anything else is the 1 one place above
its high bit.  0 answers 1, as in Pharo; a negative number has no high bit
and raises, as highBit does.  Only pharo-collections and pharo-weak load
this package.
"
Extension { #name : 'Integer' }

{ #category : '*Collections-Compat' }
Integer >> isPowerOfTwo [
	"Whether I am 2 raised to a whole power: positive, with one bit set
	 (Bugs11 KERNA-2)."
	^self > 0 and: [(self bitAnd: self - 1) = 0]
]

{ #category : '*Collections-Compat' }
Integer >> asLargerPowerOfTwo [
	"The least power of two not less than me -- Pharo's, which
	 MethodDictionary class>>sizeFor: sends (Bugs11 KERNA-2; see the
	 comment above)."
	^self isPowerOfTwo
		ifTrue: [self]
		ifFalse: [1 bitShift: self highBit]
]
