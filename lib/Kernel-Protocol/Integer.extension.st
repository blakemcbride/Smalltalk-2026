Extension { #name : 'Integer' }

{ #category : '*Kernel-Protocol' }
Integer >> isInteger [
	^true
]

{ #category : '*Kernel-Protocol' }
Integer >> hashMultiply [
	"The scrambling step the Smalltalk hashes are built on, in Squeak's
	 exact arithmetic -- 28 bits, times 1664525 -- because ported code
	 compares hashes against values computed elsewhere.

	 The fallback is the same arithmetic written out, so a receiver the
	 primitive declines still answers rather than failing."
	<primitive: 159>
	^(self * 1664525) bitAnd: 16r0FFFFFFF
]

{ #category : '*Kernel-Protocol' }
Integer class >> readFrom: aStreamOrString ifFail: aBlock [
	"Read an integer, answering aBlock's value if there is not one there.

	 1983's readFrom:radix: says in its own comment that it answers zero,
	 not an error, when there are no digits -- which is the right choice for
	 a reader and the wrong one for a parser, because '' and '0' become
	 indistinguishable.  DateParser needs to tell them apart to report which
	 field of a pattern was malformed, so the emptiness is checked here
	 rather than inferred from a zero afterwards."
	| stream |
	stream := aStreamOrString isString
		ifTrue: [aStreamOrString readStream]
		ifFalse: [aStreamOrString].
	stream atEnd ifTrue: [^aBlock value].
	(stream peek isDigit or: [stream peek = $-])
		ifFalse: [^aBlock value].
	^self readFrom: stream
]

{ #category : '*Kernel-Protocol' }
Integer >> printOn: aStream base: base length: minimum padded: zeroPadded [
	"Print me in that base, right-aligned in at least that many characters.

	 The pad is zeros or spaces by the flag, and a minus sign counts toward
	 the width -- it is part of the number, not decoration in front of it.
	 Date and time printing is nothing but this: two digits for the hour,
	 two for the minute, four for the year, each of them zero-padded."
	| text pad |
	text := self printStringRadix: base.
	base = 10 ifTrue: [text := self printString].
	pad := minimum - text size.
	pad > 0 ifTrue: [
		zeroPadded
			ifTrue: [
				"Zeros go AFTER the sign, or -1 padded to three prints as
				 0-1 rather than -01."
				self negative
					ifTrue: [
						aStream nextPut: $-.
						pad timesRepeat: [aStream nextPut: $0].
						aStream nextPutAll: (text copyFrom: 2 to: text size).
						^self]
					ifFalse: [pad timesRepeat: [aStream nextPut: $0]]]
			ifFalse: [pad timesRepeat: [aStream nextPut: $ ]]].
	aStream nextPutAll: text
]

{ #category : '*Kernel-Protocol' }
Integer >> printStringPadded: minimum [
	"My digits, zero-filled on the left to at least that width."
	| stream |
	stream := WriteStream on: (String new: minimum).
	self printOn: stream base: 10 length: minimum padded: true.
	^stream contents
]

{ #category : '*Kernel-Protocol' }
Integer >> numberOfDigits [
	"How many digits I take in base ten, sign not counted.

	 Zero has one digit.  Time class>>nanoSecond: divides by ten raised to
	 this, so answering zero there would scale by a factor of one and put
	 the fraction in the wrong column entirely."
	| n count |
	n := self abs.
	count := 1.
	[n >= 10] whileTrue: [n := n // 10. count := count + 1].
	^count
]

{ #category : '*Kernel-Protocol' }
Integer >> printWithCommasOn: aStream [
	"My digits in groups of three, separated by commas, for reading by eye."
	| text size |
	self negative ifTrue: [aStream nextPut: $-].
	text := self abs printString.
	size := text size.
	1 to: size do: [:i |
		aStream nextPut: (text at: i).
		(size - i) > 0 ifTrue: [
			((size - i) \\ 3) = 0 ifTrue: [aStream nextPut: $,]]]
]

{ #category : '*Kernel-Protocol' }
Integer >> << shiftAmount [
	"Shift left.  Pharo's spelling of bitShift:, and the one that packed
	 formats read naturally in -- a DOS timestamp is built as
	 year << 25 | (month << 21) | ... and says so."
	^self bitShift: shiftAmount
]

{ #category : '*Kernel-Protocol' }
Integer >> >> shiftAmount [
	"Shift right, the inverse of <<."
	^self bitShift: shiftAmount negated
]

{ #category : '*Kernel-Protocol' }
Integer >> & anInteger [
	"Bitwise and.

	 Boolean already answers & as logical and, and that is a different
	 operation on a different class, not an overload of this one -- an
	 Integer receiver can only mean bits.  DosTimestamp>>fromDateAndTime:
	 reads packed fields with `encodedDate >> 5 & 2r1111', which is exactly
	 what the shape is for."
	^self bitAnd: anInteger
]

{ #category : '*Kernel-Protocol' }
Integer >> | anInteger [
	"Bitwise or, the counterpart of &."
	^self bitOr: anInteger
]

{ #category : '*Kernel-Protocol' }
Integer >> isPrime [
	"Whether I am a prime: exactly, for every Integer below
	 3,317,044,064,679,887,385,961,981 (about 3.3 x 10^24), and above that
	 with a chance of under one in 10^14 of calling a composite prime.

	 It was trial division up to my square root, which is all
	 HashTableSizes needs of it, but the manual offers isPrime beside even
	 and odd as everyday protocol, and the cost of trial division is the
	 square root: half a second for a fifteen-digit prime, 83 seconds for
	 2^61 - 1, hours for twenty digits -- a worker held for as long as
	 whoever chose the number liked (Bugs07 KERNA-11).

	 Trial division is kept below a million, where it is a few hundred
	 steps at most.  Above, after a screen by the first primes, this is
	 the Miller-Rabin test: write me - 1 as d * 2^s with d odd; a base a
	 for which a^d is not 1 and no a^(d * 2^r), r < s, is me - 1 proves me
	 composite, and a prime has no such base.  A composite can fool some
	 bases, but none below a bound in bounds fools all of the primes in
	 bases up to the same place (Jaeschke, 1993; Sorenson and Webster,
	 2015), so below the last bound the answer is exact, and a smaller
	 number stops at its own bound.  Beyond it the fixed bases prove
	 nothing, so after 2, which most composites fail, twenty-four bases
	 are drawn at random, each fooled by at most a quarter of composites,
	 and at random so that a number built to fool fixed bases cannot know
	 which ones it will meet.

	 Every step is a modular power, raisedTo:modulo:, whose cost grows
	 with the cube of my length rather than with my square root, and
	 which primitive 211 does in C: 2^127 - 1 takes 14 ms, a 100-digit
	 prime 40 ms, a 300-digit one 0.2 s and a thousand digits 2 s; a
	 composite usually stops at its first base.  Interpreted, over
	 Montgomery multiplication, the 300-digit prime took a minute."
	| d s limit bases bounds minusOne power square witness random bits |
	self < 2 ifTrue: [^false].
	self < 4 ifTrue: [^true].
	self even ifTrue: [^false].
	self < 1000000 ifTrue: [
		limit := self sqrt truncated.
		d := 3.
		[d <= limit] whileTrue: [
			self \\ d = 0 ifTrue: [^false].
			d := d + 2].
		^true].
	bases := #(2 3 5 7 11 13 17 19 23 29 31 37 41).
	bases do: [:p | self \\ p = 0 ifTrue: [^false]].
	bounds := #(2047 1373653 25326001 3215031751 2152302898747 3474749660383
		341550071728321 341550071728321 3825123056546413051
		3825123056546413051 3825123056546413051 318665857834031151167461
		3317044064679887385961981).
	d := self - 1.
	s := 0.
	[d even] whileTrue: [d := d bitShift: -1. s := s + 1].
	minusOne := self - 1.
	power := [:a | a raisedTo: d modulo: self].
	square := [:x | x raisedTo: 2 modulo: self].
	"Whether the base a, 1 < a < me - 1, proves me composite."
	witness := [:a | | x r |
		x := power value: a.
		(x = 1 or: [x = minusOne])
			ifTrue: [false]
			ifFalse: [
				r := 1.
				[r < s and: [x ~= minusOne]] whileTrue: [
					x := square value: x.
					r := r + 1].
				x ~= minusOne]].
	self < bounds last ifTrue: [
		1 to: bases size do: [:i |
			(witness value: (bases at: i)) ifTrue: [^false].
			self < (bounds at: i) ifTrue: [^true]]].
	(witness value: 2) ifTrue: [^false].
	random := Random new.
	24 timesRepeat: [
		bits := 0.
		self highBit + 64 // 32 + 1 timesRepeat: [
			bits := (bits bitShift: 32) + (random nextBits: 32)].
		(witness value: bits \\ (self - 3) + 2) ifTrue: [^false]].
	^true
]

{ #category : '*Kernel-Protocol' }
Integer >> raisedTo: anInteger modulo: aModulus [
	"(self raisedTo: anInteger) \\ aModulus, without the power: each
	 product is reduced as it is made, so the numbers stay as long as the
	 modulus and the work is one or two multiplications per bit of the
	 exponent, where the power itself would be anInteger times my length.
	 Pharo's selector, for the modular arithmetic isPrime is built on
	 (Bugs07 KERNA-11).

	 Primitive 211 does it in C for a receiver that is a SmallInteger or
	 a LargePositiveInteger, an exponent of at least 0 and a modulus
	 above 0 -- every power isPrime asks for -- several hundred times
	 faster than the Smalltalk below.  What it fails for comes here: an
	 odd modulus above 2^30 by Montgomery multiplication, because there a
	 product no longer fits a SmallInteger and reducing it by \\ is
	 1983's LargeInteger division, a byte at a time; any other modulus
	 by \\ after each product.

	 The primitive also fails for more work than it does in about fifty
	 milliseconds, because nothing can stop a primitive: a terminate or a
	 watchdog lands at a bytecode, and on one thread nothing else runs
	 until it answers (Bugs08 FIXES-1).  That comes here too, and is done
	 in steps of the primitive, between which I can be stopped (see
	 modularPowerInSteps:modulo:)."
	| base exponent result ctx k |
	<primitive: 211>
	(anInteger isInteger and: [anInteger >= 0]) ifFalse: [
		^self error: 'the exponent of a modular power must be an Integer of at least 0'].
	(aModulus isInteger and: [aModulus > 0 and: [anInteger highBit > 2]]) ifTrue: [
		result := self modularPowerInSteps: anInteger modulo: aModulus.
		result isNil ifFalse: [^result]].
	(aModulus isInteger and: [aModulus odd and: [aModulus > 16r3FFFFFFF]]) ifTrue: [
		ctx := aModulus montgomeryContext.
		k := (ctx at: 1) size.
		result := Integer
			montgomeryPower: (Integer
				montgomery: ((self \\ aModulus) montgomeryLimbs: k)
				times: (ctx at: 3)
				context: ctx)
			to: anInteger
			context: ctx.
		^Integer fromMontgomeryLimbs: (Integer
			montgomery: result times: (1 montgomeryLimbs: k) context: ctx)].
	result := 1 \\ aModulus.
	base := self \\ aModulus.
	exponent := anInteger.
	[exponent > 0] whileTrue: [
		exponent odd ifTrue: [result := result * base \\ aModulus].
		exponent := exponent bitShift: -1.
		exponent > 0 ifTrue: [base := base * base \\ aModulus]].
	^result
]

{ #category : '*Kernel-Protocol' }
Integer >> modularPowerInSteps: anInteger modulo: aModulus [
	"(self raisedTo: anInteger) \\ aModulus, for raisedTo:modulo: when it
	 is more work than primitive 211 does in one call (Bugs08 FIXES-1).

	 The exponent is taken k bits at a time from the top, each step one
	 call of the primitive's three-argument form, which goes on from the
	 power so far: it answers that power raised to 2^k times me raised
	 to the k bits, which is the primitive's own loop run for k more bits
	 and costs what they would have cost it.  The process runs bytecodes
	 between the steps.  The k bits go under a leading 1 that marks how
	 many there are, so that bits beginning with zeros are squared for.

	 k comes from the same arithmetic as the primitive's own test -- the
	 work of a call is the exponent's bits times the square of the
	 modulus's 32-bit limbs, four times over, at most 2^27 -- so a step is
	 never refused for its size; and it is at least one bit, an exponent
	 of two bits with its mark.  Past about 4,096 limbs even that step is
	 more than the budget, and the primitive refuses it (Bugs09 INTERP-8):
	 it took any exponent of two bits, and one step with a 40,000-limb
	 modulus ran two seconds that a terminate waited for.  Answers nil
	 when a step is refused, and the caller goes on without it, in
	 bytecodes."
	| limbs k base result i n |
	limbs := aModulus highBit + 31 // 32.
	k := (1 bitShift: 27) // (4 * limbs * limbs) - 1 max: 1.
	base := self \\ aModulus.
	result := 1 \\ aModulus.
	i := anInteger highBit.
	[i > 0] whileTrue: [
		n := i min: k.
		result := base
			primPowerStep: (1 bitShift: n)
				+ ((anInteger bitShift: n - i) bitAnd: (1 bitShift: n) - 1)
			modulo: aModulus
			after: result.
		result isNil ifTrue: [^nil].
		i := i - n].
	^result
]

{ #category : '*Kernel-Protocol' }
Integer >> primPowerStep: anExponent modulo: aModulus after: aPower [
	"Primitive 211's three-argument form, for modularPowerInSteps:modulo::
	 with anExponent 2^k plus bits below 2^k, (aPower raisedTo: 2^k) times
	 (self raisedTo: bits), \\ aModulus.  nil when the primitive declines
	 -- a receiver, modulus or power it was not written for, or too much
	 work."
	<primitive: 211>
	^nil
]

{ #category : '*Kernel-Protocol' }
Integer >> montgomeryLimbs: count [
	"My magnitude, which is less than 2^(30 * count), as an Array of count
	 30-bit limbs, least significant first: the form Montgomery
	 multiplication works in, for raisedTo:modulo:'s Smalltalk."
	| limbs v |
	limbs := Array new: count.
	v := self.
	1 to: count do: [:i |
		limbs at: i put: (v bitAnd: 16r3FFFFFFF).
		v := v bitShift: -30].
	^limbs
]

{ #category : '*Kernel-Protocol' }
Integer class >> fromMontgomeryLimbs: limbs [
	"The Integer whose 30-bit limbs, least significant first, limbs is."
	| v |
	v := 0.
	limbs size to: 1 by: -1 do: [:i | v := (v bitShift: 30) + (limbs at: i)].
	^v
]

{ #category : '*Kernel-Protocol' }
Integer >> montgomeryContext [
	"What Montgomery multiplication modulo me needs, for an odd me above
	 1: {my limbs. n'. R^2 mod me. R mod me}, with W = 2^30 the limb, k
	 my count of limbs, R = W^k and n' = -1/me mod W.  R mod me is 1 in
	 Montgomery form, and a number is put into the form by multiplying it
	 by R^2 mod me, which is the one LargeInteger division here.

	 n' is found by Newton's iteration: an odd n0 is its own inverse
	 modulo 8, and each step x := x * (2 - n0 * x) doubles the number of
	 correct low bits, so four reach thirty.  2 - n0 * x is taken as
	 W + 2 - (n0 * x mod W), which is the same modulo W and never
	 negative."
	| k limbs n0 x r2 ctx |
	k := self highBit + 29 // 30.
	limbs := self montgomeryLimbs: k.
	n0 := limbs at: 1.
	x := n0.
	4 timesRepeat: [
		x := x * (16r40000002 - (n0 * x bitAnd: 16r3FFFFFFF)) bitAnd: 16r3FFFFFFF].
	r2 := ((1 bitShift: 60 * k) \\ self) montgomeryLimbs: k.
	ctx := Array with: limbs with: 16r40000000 - x with: r2 with: nil.
	ctx at: 4 put: (Integer montgomery: (1 montgomeryLimbs: k) times: r2 context: ctx).
	^ctx
]

{ #category : '*Kernel-Protocol' }
Integer class >> montgomery: a times: b context: ctx [
	"a * b / R modulo n, for a and b below n, all three as k 30-bit limbs,
	 and ctx n's montgomeryContext.  The word-by-word form (coarsely
	 integrated operand scanning): for each limb of a, add that limb
	 times b, then add the multiple of n that clears the lowest limb and
	 drop it.  Every partial sum is below 2^61 -- a limb, a product of
	 two limbs and a carry of at most a limb -- so it all stays a
	 SmallInteger.  The total is below 2n, and one subtraction of n
	 leaves it below n.  The answer is the working Array itself, k limbs
	 and two zero ones above them, so that every Montgomery number has
	 the same shape and one is equal to another exactly when they are
	 the same number."
	| n np k t c v ai u ge i |
	n := ctx at: 1.
	np := ctx at: 2.
	k := n size.
	t := Array new: k + 2 withAll: 0.
	1 to: k do: [:j |
		ai := a at: j.
		c := 0.
		1 to: k do: [:m |
			v := (t at: m) + (ai * (b at: m)) + c.
			t at: m put: (v bitAnd: 16r3FFFFFFF).
			c := v bitShift: -30].
		v := (t at: k + 1) + c.
		t at: k + 1 put: (v bitAnd: 16r3FFFFFFF).
		t at: k + 2 put: (v bitShift: -30).
		u := (t at: 1) * np bitAnd: 16r3FFFFFFF.
		c := (t at: 1) + (u * (n at: 1)) bitShift: -30.
		2 to: k do: [:m |
			v := (t at: m) + (u * (n at: m)) + c.
			t at: m - 1 put: (v bitAnd: 16r3FFFFFFF).
			c := v bitShift: -30].
		v := (t at: k + 1) + c.
		t at: k put: (v bitAnd: 16r3FFFFFFF).
		t at: k + 1 put: (t at: k + 2) + (v bitShift: -30)].
	ge := (t at: k + 1) > 0.
	ge ifFalse: [
		i := k.
		[i > 0 and: [(t at: i) = (n at: i)]] whileTrue: [i := i - 1].
		ge := i = 0 or: [(t at: i) > (n at: i)]].
	ge ifTrue: [
		c := 0.
		1 to: k do: [:m |
			v := (t at: m) - (n at: m) - c.
			v < 0
				ifTrue: [t at: m put: v + 16r40000000. c := 1]
				ifFalse: [t at: m put: v. c := 0]]].
	t at: k + 1 put: 0; at: k + 2 put: 0.
	^t
]

{ #category : '*Kernel-Protocol' }
Integer class >> montgomeryPower: a to: anInteger context: ctx [
	"a raised to anInteger, both a and the answer in Montgomery form
	 modulo the n of ctx: square for each bit of the exponent from the
	 top, and multiply by a for each bit that is set.  The exponent is
	 read a byte at a time with digitAt:, which costs the same for a
	 LargeInteger as for a SmallInteger, where shifting a LargeInteger
	 right a bit at a time would copy it once per bit."
	| result started byte mask |
	result := ctx at: 4.
	started := false.
	anInteger digitLength to: 1 by: -1 do: [:i |
		byte := anInteger digitAt: i.
		mask := 128.
		[mask > 0] whileTrue: [
			started ifTrue: [result := self montgomery: result times: result context: ctx].
			(byte bitAnd: mask) = 0 ifFalse: [
				started
					ifTrue: [result := self montgomery: result times: a context: ctx]
					ifFalse: [result := a. started := true]].
			mask := mask bitShift: -1]].
	^result
]

{ #category : '*Kernel-Protocol' }
Integer >> digitLogic: arg op: op length: len [
	"bitAnd:, bitOr: and bitXor:, byte by byte, over the two's-complement
	 forms of the receiver and the argument.

	 THE BUG THIS EXISTS FOR.  1983's version drops every interior zero byte
	 of a NEGATIVE result.  `(0 - (2 raisedTo: 70)) bitOr: 1' answered
	 -1162144876643701752063 where the answer is -1180591620717411303423 --
	 off by 1.8e19, about 1.5% of the value, with nothing said.  Comparing
	 900 random bit operations against Python's arbitrary precision found 33
	 wrong, and every one of them had a LargeInteger operand and a negative
	 result.  The same 300 operand pairs came back exact for + - * // \\
	 quo: rem: gcd: < and bitShift:, so the fault was these three operators
	 and nothing else.

	 WHY.  The loop works in two's complement and stores in sign-and-
	 magnitude, so a negative result has to be negated on the way out: from
	 the low end, the first non-zero byte becomes 256 - b and every byte
	 above it becomes 255 - b.  1983 tests `b = 0' FIRST and stores a plain
	 zero, which is right below the first non-zero byte and wrong above it,
	 where a zero byte of the two's-complement form is a 255 of the
	 magnitude.  The 0x00FF0000-shaped differences the comparison produced
	 are exactly that.  rdigits was not extended over such a byte either, so
	 the result was then trimmed to a length that ended below it.

	 Written here rather than in sources/ because nothing in sources/ is
	 ever edited; this is the 1983 method with the store rearranged to
	 compute the stored byte first and to raise rdigits only when that byte
	 is non-zero, which also trims a leading 255 - 255 correctly.

	 AND ONE BYTE MORE FOR A NEGATIVE RESULT (Bugs5 KERN-5).  The callers
	 pass the longer operand's length, which holds every magnitude the
	 result can have but one: a negative result whose two's-complement form
	 is all zeros in those bytes.  -1 bitXor: 2^128 - 1 is ...1 0000...0000
	 in two's complement, sixteen zero bytes over an infinite run of ones,
	 and its magnitude is 2^128 -- a one in the seventeenth byte, which the
	 loop never reached.  Every byte it did reach stored a zero, so the
	 answer was 0.  A 12,500-case comparison against Python found exactly
	 that shape and nothing else.  The extra byte is what the operands'
	 sign extension says it is (digitAt: past the end answers 0, which the
	 negation above turns into 255 for a negative operand), and the trim at
	 the end takes it away again whenever it was not needed."

	| result neg1 neg2 rneg z1 z2 rz b1 b2 b stored rdigits |
	neg1 := self negative.
	neg2 := arg negative.
	rneg := ((neg1 ifTrue: [-1] ifFalse: [0])
		perform: op
		with: (neg2 ifTrue: [-1] ifFalse: [0])) < 0.
	result := Integer new: (rneg ifTrue: [len + 1] ifFalse: [len]) neg: rneg.
	rz := z1 := z2 := true.
	rdigits := 1.
	1 to: result digitLength do: [:i |
		b1 := self digitAt: i.
		neg1 ifTrue: [
			b1 := z1
				ifTrue: [b1 = 0 ifTrue: [0] ifFalse: [z1 := false. 256 - b1]]
				ifFalse: [255 - b1]].
		b2 := arg digitAt: i.
		neg2 ifTrue: [
			b2 := z2
				ifTrue: [b2 = 0 ifTrue: [0] ifFalse: [z2 := false. 256 - b2]]
				ifFalse: [255 - b2]].
		b := b1 perform: op with: b2.
		stored := rneg
			ifTrue: [b = 0
				ifTrue: [rz ifTrue: [0] ifFalse: [255]]
				ifFalse: [rz ifTrue: [rz := false. 256 - b] ifFalse: [255 - b]]]
			ifFalse: [b].
		stored = 0 ifFalse: [rdigits := i].
		result digitAt: i put: stored].
	rdigits ~= result digitLength ifTrue: [^(result growto: rdigits) truncated].
	^result truncated
]

{ #category : '*Kernel-Protocol' }
Integer >> printString: aRadix [
	"My digits in that base, with no radix prefix.

	 Blue Book protocol that this image did not have: 1983 spells it
	 printStringRadix:, and every dialect since spells it printString:.
	 `255 printString: 16' is 'FF'."
	^self printStringRadix: aRadix
]

{ #category : '*Kernel-Protocol' }
Integer >> radix: aRadix [
	"My digits in that base, WITH the radix prefix -- '16rFF'.

	 The pair to printString:, and the difference between them is the same
	 one 1983 draws between printStringRadix: and storeStringRadix:: this
	 answers text the compiler reads back as the same number."
	^self storeStringRadix: aRadix
]

{ #category : '*Kernel-Protocol' }
Integer >> printPaddedWith: aCharacter to: aWidth [
	"My digits in base ten, at least aWidth of them, padded on the left.

	 Blue Book protocol.  A receiver too wide to fit is NOT truncated --
	 the width is a minimum, which is what every caller formatting a table
	 or a timestamp means by it.

	 A zero pad goes AFTER the minus sign, or -1 padded to three prints as
	 `0-1' rather than `-01' -- the same rule printOn:base:length:padded:
	 above already states, and the reason this does not simply prepend."
	| text pad |
	text := self printString.
	pad := aWidth - text size.
	pad <= 0 ifTrue: [^text].
	(aCharacter = $0 and: [self negative]) ifTrue: [
		^'-' , (String new: pad withAll: $0) , (text copyFrom: 2 to: text size)].
	^(String new: pad withAll: aCharacter) , text
]

{ #category : '*Kernel-Protocol' }
Integer >> hash [
	"A hash over every byte of a LargeInteger.

	 SmallInteger>>hash is `self' and never reaches here.  1983's Integer
	 hash is `(self lastDigit bitShift: 8) + (self digitAt: 1)' -- the top
	 byte and the bottom byte, 65,536 values at most and 256 for a run of
	 consecutive numbers, because the top byte does not change.  That was
	 a fair hash when LargeIntegers began at 2^14 and a Set of them was a
	 curiosity; here they begin at 2^62 and a Set of five thousand numbers
	 near 2^70 took eighty-eight seconds to build (Bugs3 B33) --
	 five thousand elements in 256 buckets, every probe walking a chain.

	 The function is String>>hash's, FNV-1a, over the digit bytes from the
	 low end, with the same fold at the end and the same twenty-eight bit
	 width, so that what it answers combines with the rest of the library's
	 hashes on equal terms.  The sign goes in as the seed: a negative number
	 has the same magnitude bytes as its negation and must not hash the
	 same, because it is not equal to it.  See SequenceableCollection>>hash
	 in lib/Collections-Protocol for why the arithmetic never leaves
	 SmallInteger.

	 What = has to be kept consistent with is Float: an integral Float
	 hashes as the Integer it equals (Float>>hash), and since Bugs3 B36 a
	 Float is equal to an Integer only when it is exactly that integer, so
	 hashing the integer's own bytes is the whole of the agreement.  A
	 number of 2^53 or more that a double cannot hold is not equal to any
	 Float, and its hash owes nothing to one."
	| h |
	h := self negative ifTrue: [16r5BD1E995] ifFalse: [2166136261].
	1 to: self digitLength do: [:i |
		h := ((h bitXor: (self digitAt: i)) * 16777619) bitAnd: 16rFFFFFFFF].
	^(h bitXor: (h bitShift: -16)) bitAnd: 16rFFFFFFF
]

{ #category : '*Kernel-Protocol' }
Integer >> asFloat [
	"The nearest Float to me, rounding to nearest and ties to even.

	 SmallInteger's primitive 40 is a C cast and takes precedence; this is
	 the LargeInteger path.  1983's

		1 to: self size do: [:i |
			sum _ (self digitAt: i) * factor + sum.
			factor _ factor * 256.0]

	 adds the bytes up in Float arithmetic, and every one of the `size'
	 additions rounds, so the answer was rounded up to `size' times rather
	 than once: 14 of 200 random conversions were a unit in the last place
	 off against Python's, and 35249751169645885018 asFloat printed as
	 3.5249751169645887e19 where the nearest double is
	 3.5249751169645883e19 (Bugs3 B37).  A conversion that is off by an
	 ulp is not a rounding error; it is a wrong answer that prints like a
	 right one.

	 So the rounding is done ONCE, in exact integer arithmetic, the way
	 Fraction>>asFloat does it: keep the top fifty-four bits -- fifty-three
	 for the mantissa and one to round on -- and let everything below them
	 become a sticky bit that decides a tie.  The fifty-three bits that
	 survive fit a SmallInteger, so the one conversion to Float is exact,
	 and timesTwoPower: puts the exponent back without touching the
	 mantissa.  A number of fifty-three bits or fewer is representable as
	 it stands and takes the primitive through truncated, which normalises
	 a LargeInteger that happens to be small enough into a SmallInteger.

	 A negative receiver converts its magnitude and negates the Float,
	 which is exact.  A receiver too large for any double overflows to an
	 infinity in timesTwoPower:, which is what IEEE 754 says happens; ln,
	 sqrt and log do not go through here for such a number -- see
	 Integer>>ln."
	| magnitude bits shift top guard sticky |
	self negative ifTrue: [^self negated asFloat negated].
	bits := self highBit.
	bits <= 53 ifTrue: [^self truncated asFloat].
	shift := bits - 54.
	top := (self bitShift: shift negated) truncated.
	sticky := (top bitShift: shift) < self.
	guard := top bitAnd: 1.
	top := top bitShift: -1.
	(guard = 1 and: [sticky or: [top odd]]) ifTrue: [top := top + 1].
	^top asFloat timesTwoPower: shift + 1
]

{ #category : '*Kernel-Protocol' }
Integer >> gcd: anInteger [
	"The greatest common divisor of me and anInteger, never negative.

	 THIS IS NO LONGER 1983'S METHOD.  1983 printed Roland Silver's binary
	 gcd -- strip the common factors of two, then subtract the smaller
	 from the larger and shift out the twos, until the two are equal.  On
	 a machine whose large integers were a curiosity that was a fair
	 trade: no division, which the Blue Book's bignums do a byte at a time.
	 But each pass of it is a full-length subtraction and a full-length
	 shift of a LargeInteger, built byte by byte through digitAt:put:, and
	 the passes take away about a bit each -- so when one operand is small
	 it does tens of thousands of passes over the large one.
	 `((10 raisedTo: 5000) + 1) gcd: 7' took 15.3 seconds where `// 7'
	 takes 10 ms, and Fraction>>reduced sends gcd: for every ratio it
	 makes, so `(2/3) + (1/(10 raisedTo: 3000))' took 11 (Bugs5 KERN-6).

	 Now: Euclid, `m \\ n', while the smaller operand is a SmallInteger.
	 Its first division brings the large operand down to the small one's
	 size in one pass over it -- LargeInteger by SmallInteger is the cheap
	 division -- and the rest is SmallInteger primitives.  When both are
	 large it is Lehmer's algorithm, in lehmerGcd: below, which is where
	 the time was really going: Euclid between two large integers would
	 divide by 1983's byte-at-a-time long division thousands of times.

	 Zero is ordinary.  `12 gcd: 0' is 12 and `0 gcd: 0' is 0 -- 1983's
	 `easy test' divided by the smaller magnitude before looking at it and
	 raised ZeroDivide for both (Bugs3 B40); the loop below asks n = 0
	 before it divides by n."
	| m n t |
	m := self abs max: anInteger abs.
	n := self abs min: anInteger abs.
	n digitLength > 8 ifTrue: [^m lehmerGcd: n].
	[n = 0] whileFalse: [
		t := m \\ n.
		m := n.
		n := t].
	^m
]

{ #category : '*Kernel-Protocol' }
Integer >> lehmerGcd: anInteger [
	"The gcd of two positive LargeIntegers, me no smaller than anInteger,
	 by Lehmer's algorithm (Knuth, volume 2, 4.5.2, Algorithm L).  Private
	 to gcd:, which has already taken the signs off and handled zero.

	 WHY NOT EUCLID.  Euclid between two numbers of n bits takes about
	 0.6 n division steps, and a division here is 1983's long division, a
	 byte at a time in Smalltalk: two 2,000-digit numbers would need some
	 four thousand of them at a tenth of a second each.  Lehmer notices
	 that the first several quotients of Euclid depend only on the LEADING
	 bits of the two numbers.  It runs Euclid on the top 58 bits, in
	 SmallInteger arithmetic, for as long as it can prove each quotient is
	 the true one -- Knuth's test, that the bounds x+A / y+C and x+B / y+D
	 agree -- while accumulating the 2-by-2 matrix of cofactors those
	 steps amount to.  Then it applies the whole matrix to the large
	 numbers at once: two linear combinations, each one pass over them,
	 which take away some thirty bits.  No division at all in the common
	 case.

	 THE LARGE NUMBERS ARE ARRAYS OF 24-BIT LIMBS for the whole of the
	 run, unpacked once by gcdLimbs: and packed once at the end -- the same
	 representation, and the same reasoning, as digitMultiply:neg:.  A
	 cofactor is held under 2^31, so a cofactor times a limb, twice, plus
	 a carry, fits a SmallInteger with room to spare; a step that would
	 make a larger cofactor ends the simulation there instead.  The arrays
	 are written in place, and never grow, because neither number ever
	 does.

	 TWO CASES LEHMER CANNOT DO.  When the larger number has many more
	 bits than the smaller, the very first quotient is too big for the
	 simulation to begin.  Then the step is one digit of a long division:
	 a quotient of at most 32 bits is estimated from the top of each number
	 so that it is never too large -- the divisor's top bits are rounded
	 UP -- and that quotient times the smaller number, moved up a whole
	 number of limbs, is subtracted from the larger.  And when the
	 simulation cannot prove even one quotient (B = 0 at the end of it,
	 rare), the step is one exact Euclid step, by packing both numbers and
	 dividing.  Both cases make progress, so the loop ends.

	 The loop stops once the smaller number is under 2^48, and Euclid on
	 Integers finishes: one division by a small divisor, then SmallIntegers.
	 It was checked against Python's math.gcd over random operands of every
	 size from one limb to several thousand, related and unrelated, before
	 it was kept."
	| x y lx ly bx by s e le xh yh qh a b c d q tc td go t v borrow i
	  xi yi cx cy mask limit size |
	mask := 16rFFFFFF.
	limit := 16r7FFFFFFF.
	size := (self digitLength + 2) // 3.
	x := self gcdLimbs: size.
	y := anInteger gcdLimbs: size.
	lx := size.
	[lx > 0 and: [(x at: lx) = 0]] whileTrue: [lx := lx - 1].
	ly := size.
	[ly > 0 and: [(y at: ly) = 0]] whileTrue: [ly := ly - 1].
	[ly > 2] whileTrue: [
		bx := (lx - 1) * 24 + (x at: lx) highBit.
		by := (ly - 1) * 24 + (y at: ly) highBit.
		bx - by >= 32
			ifTrue: [
				"One digit of long division: x := x - (qh * y * 2^e), with
				 qh never more than the true quotient digit, so x stays
				 non-negative."
				s := by - 30.
				yh := (Integer gcdTopOf: y shift: s) + 1.
				le := bx - by - 8 // 24.
				e := le * 24.
				xh := Integer gcdTopOf: x shift: e + s.
				qh := xh // yh.
				borrow := 0.
				1 to: ly do: [:j |
					v := (x at: j + le) - (qh * (y at: j)) + borrow.
					x at: j + le put: (v bitAnd: mask).
					borrow := v bitShift: -24].
				i := ly + le + 1.
				[borrow ~= 0] whileTrue: [
					v := (x at: i) + borrow.
					x at: i put: (v bitAnd: mask).
					borrow := v bitShift: -24.
					i := i + 1]]
			ifFalse: [
				"Euclid on the leading bits, then the matrix on the whole."
				s := bx - 58 max: 0.
				xh := Integer gcdTopOf: x shift: s.
				yh := Integer gcdTopOf: y shift: s.
				a := 1. b := 0. c := 0. d := 1.
				go := true.
				[go] whileTrue: [
					(yh + c <= 0 or: [yh + d <= 0])
						ifTrue: [go := false]
						ifFalse: [
							q := xh + a // (yh + c).
							q = (xh + b // (yh + d))
								ifFalse: [go := false]
								ifTrue: [
									tc := a - (q * c).
									td := b - (q * d).
									(tc abs > limit or: [td abs > limit])
										ifTrue: [go := false]
										ifFalse: [
											a := c. c := tc.
											b := d. d := td.
											t := xh - (q * yh).
											xh := yh.
											yh := t]]]].
				b = 0
					ifTrue: [
						t := (Integer gcdFromLimbs: x size: lx)
							\\ (Integer gcdFromLimbs: y size: ly).
						x := y.
						lx := ly.
						y := t gcdLimbs: size.
						ly := size]
					ifFalse: [
						cx := 0.
						cy := 0.
						1 to: lx do: [:j |
							xi := x at: j.
							yi := y at: j.
							v := (a * xi) + (b * yi) + cx.
							x at: j put: (v bitAnd: mask).
							cx := v bitShift: -24.
							v := (c * xi) + (d * yi) + cy.
							y at: j put: (v bitAnd: mask).
							cy := v bitShift: -24].
						ly := lx]].
		[lx > 0 and: [(x at: lx) = 0]] whileTrue: [lx := lx - 1].
		[ly > 0 and: [(y at: ly) = 0]] whileTrue: [ly := ly - 1].
		"Keep x the larger."
		(lx < ly or: [lx = ly and: [
				i := lx.
				[i > 0 and: [(x at: i) = (y at: i)]] whileTrue: [i := i - 1].
				i > 0 and: [(x at: i) < (y at: i)]]])
			ifTrue: [
				t := x. x := y. y := t.
				t := lx. lx := ly. ly := t]].
	x := Integer gcdFromLimbs: x size: lx.
	y := Integer gcdFromLimbs: y size: ly.
	[y = 0] whileFalse: [
		t := x \\ y.
		x := y.
		y := t].
	^x
]

{ #category : '*Kernel-Protocol' }
Integer >> gcdLimbs: size [
	"My magnitude as an Array of that many 24-bit limbs, least significant
	 first, zero above my top.  The unpacking digitMultiply:neg: does, for
	 lehmerGcd:, which needs room for a number as long as its larger one."
	| limbs |
	limbs := Array new: size.
	1 to: size do: [:k |
		limbs at: k put: (((self digitAt: k * 3) bitShift: 16)
			+ ((self digitAt: k * 3 - 1) bitShift: 8)
			+ (self digitAt: k * 3 - 2))].
	^limbs
]

{ #category : '*Kernel-Protocol' }
Integer class >> gcdFromLimbs: limbs size: count [
	"The non-negative Integer whose 24-bit limbs are the first count of
	 limbs, least significant first, the top one of them not zero.  The
	 packing for lehmerGcd:, sized exactly so that truncated has no
	 leading zero byte to copy the number again to remove."
	| n result v |
	count = 0 ifTrue: [^0].
	v := limbs at: count.
	n := (count - 1) * 3 + (v highBit + 7 // 8).
	result := Integer new: n neg: false.
	1 to: count do: [:k |
		v := limbs at: k.
		1 to: 3 do: [:b |
			(k - 1) * 3 + b <= n ifTrue: [
				result digitAt: (k - 1) * 3 + b put: (v bitAnd: 255)].
			v := v bitShift: -8]].
	^result truncated
]

{ #category : '*Kernel-Protocol' }
Integer class >> gcdTopOf: limbs shift: s [
	"The number limbs stand for, shifted right s bits, for lehmerGcd:,
	 which asks only where that is at most 61 bits -- so it lies within
	 four limbs of the shift, and every partial sum is a SmallInteger."
	| first sh v |
	first := s // 24 + 1.
	sh := 0 - (s \\ 24).
	v := 0.
	first to: (first + 3 min: limbs size) do: [:j |
		v := v + ((limbs at: j) bitShift: sh).
		sh := sh + 24].
	^v
]

{ #category : '*Kernel-Protocol' }
Integer >> lcm: anInteger [
	"The least common multiple of me and anInteger.

	 1983's `self // (self gcd: n) * n' is right whenever neither of us is
	 zero.  `4 lcm: 0' reached gcd: with a zero and raised ZeroDivide
	 (Bugs3 B40); with gcd: fixed it would divide 4 by 4 and answer 0,
	 which is the answer, and `0 lcm: 0' would then divide zero by zero.
	 The multiple of zero and anything is zero, and saying so first is
	 clearer than relying on the arithmetic to arrive there.

	 And the answer is taken as a magnitude.  1983's formula carries the
	 sign of whichever operand it divided, so `-4 lcm: 6' answered -12
	 (Bugs4 NUMBERS-4) -- the only method in the whole differential sweep
	 against Python that disagreed with it, and it disagreed in 63 cases.
	 A common multiple has no sign to speak of: -12 is a common multiple
	 of -4 and 6, but so is 12 and so is -24, and `LEAST' can only mean
	 least in magnitude or the question has no answer at all.  ANSI says
	 non-negative, Python's math.lcm answers 12, and Pharo answers 12."
	(self = 0 or: [anInteger = 0]) ifTrue: [^0].
	^(self // (self gcd: anInteger) * anInteger) abs
]

{ #category : '*Kernel-Protocol' }
Integer >> printOn: aStream base: b [
	"Print me in base b, which must be between 2 and 36.

	 1983's comment promises `2<=b<=256' and its body checks nothing, and
	 Character class>>digitValue: has thirty-six glyphs, so a base above
	 36 indexed past them and printed whatever came next: `40 printString:
	 37' answered '13', `12 printString: 257' answered 'C', and a base of
	 1 or 0 failed three calls down in a message about indices or a
	 ZeroDivide (Bugs3 B41).  A base that cannot be printed is refused
	 here, in one sentence that names it; SmallInteger>>printOn:base: in
	 lib/Concurrency, which does not come through here, refuses the same
	 way.

	 THE BODY IS NO LONGER 1983'S.  Its loop divided the WHOLE magnitude by
	 b to get one digit, a byte at a time in Smalltalk, and did that once
	 per digit -- so printing a number of d digits did d times d/2.4 byte
	 divisions with about seven message sends each.  `(10 raisedTo: 16000)
	 printString' took 26.4 seconds and every doubling of the length
	 multiplied it by four (Bugs4 NUMBERS-3).  printString is on the way
	 out of the image to a person, a log or a socket, so it is one of the
	 two places the bignum layer's quadratic time is visible from outside;
	 Integer class>>valueOfDigits:radix:negated: is the other.

	 The shape of the loop is the same and everything else about it
	 changed.  The magnitude is unpacked ONCE into an Array of limbs of as
	 many bytes as this build's SmallInteger can carry through a
	 division -- four here, so the inner loop runs a quarter as often --
	 and each pass divides by b raised to as many digits as fit beside a
	 limb rather than by b itself, so there are a ninth as many passes in
	 base ten.  Thirty-odd times fewer inner iterations, and every one of
	 them is SmallInteger arithmetic over an Array rather than digitAt:put:
	 into a LargeInteger.  See Integer class>>limbSetupForBase: for how the
	 two numbers are chosen, which is done from SmallInteger maxVal rather
	 than written down, because that is a property of the build.

	 It is still O(d squared): a divide-and-conquer split would need a
	 large-by-large division, and this image's is 1983's Smalltalk
	 digitDiv:neg:, which would cost more than it saved.  What this buys is
	 the constant, and the constant was the whole of the complaint.

	 The most significant chunk is written without its leading zeros and
	 every other chunk with them, which is what makes the pieces join up
	 into one number.  It is written by hand rather than by sending
	 printOn:base: to it: that would be a send to a SmallInteger, and a
	 SmallInteger reaching THIS method -- which it does in any profile that
	 does not load lib/Concurrency -- would recurse for ever."
	| setup limbBits limbBase chunk chunkDigits limbBytes nLimbs limbs
	  high rem t j chunks nChunks buf v i |
	(b isInteger and: [b between: 2 and: 36])
		ifFalse: [^self error: 'a number can be printed in a base from 2 to 36, not ' , b printString].
	setup := Integer limbSetupForBase: b.
	limbBits := setup at: 1.
	limbBase := setup at: 2.
	chunk := setup at: 3.
	chunkDigits := setup at: 4.
	limbBytes := limbBits // 8.
	nLimbs := (self digitLength + limbBytes - 1) // limbBytes max: 1.
	limbs := Array new: nLimbs.
	1 to: nLimbs do: [:k |
		v := 0.
		limbBytes to: 1 by: -1 do: [:t2 |
			v := (v bitShift: 8) + (self digitAt: (k - 1) * limbBytes + t2)].
		limbs at: k put: v].
	high := nLimbs.
	[high > 0 and: [(limbs at: high) = 0]] whileTrue: [high := high - 1].
	high = 0 ifTrue: [^aStream nextPut: $0].
	chunks := OrderedCollection new: 16.
	[high > 0] whileTrue: [
		rem := 0.
		j := high.
		[j > 0] whileTrue: [
			t := rem * limbBase + (limbs at: j).
			limbs at: j put: t // chunk.
			rem := t \\ chunk.
			j := j - 1].
		chunks addLast: rem.
		[high > 0 and: [(limbs at: high) = 0]] whileTrue: [high := high - 1]].
	nChunks := chunks size.
	buf := String new: chunkDigits.
	v := chunks at: nChunks.
	i := chunkDigits.
	[v > 0] whileTrue: [
		buf at: i put: (Character digitValue: v \\ b).
		v := v // b.
		i := i - 1].
	aStream nextPutAll: (buf copyFrom: i + 1 to: chunkDigits).
	nChunks - 1 to: 1 by: -1 do: [:k |
		v := chunks at: k.
		chunkDigits to: 1 by: -1 do: [:d |
			buf at: d put: (Character digitValue: v \\ b).
			v := v // b].
		aStream nextPutAll: buf]
]

{ #category : '*Kernel-Protocol' }
Integer class >> limbSetupForBase: b [
	"How to take a magnitude apart for base b without ever leaving
	 SmallInteger arithmetic: an Array of the limb width in BITS, the limb
	 base, the power of b that is converted in one pass, and how many
	 digits of b that power is.

	 Both conversions between a magnitude and its digits -- printOn:base:
	 and valueOfDigits:radix:negated: -- are a loop over limbs inside a
	 loop over chunks of digits, and both want the same two numbers as
	 large as they can be.  The constraint is one line: the working value
	 is `limb + limbBase * (something below chunk)', so limbBase times
	 chunk must fit a SmallInteger, or the arithmetic promotes to
	 LargeInteger and the method is doing by hand what it was written to
	 avoid.

	 That product is a property of the BUILD, not of this file.  A 62-bit
	 SmallInteger, which is what this system has, takes limbs of four
	 bytes and nine decimal digits a pass; a 30-bit one would take two
	 bytes and four digits.  Writing 4 and 9 down would be right here and
	 silently wrong -- slow, not incorrect -- somewhere else, so they are
	 worked out.  The candidates are whole numbers of bytes because the
	 magnitude is read and written a byte at a time through digitAt:, and
	 the best of them is the one with the largest digits-times-bits, which
	 is the work each pass gets done.

	 Nothing is cached.  The loop runs a few dozen times and the callers
	 run it once each; a class variable holding it would be shared mutable
	 state between workers for a value that is cheaper to compute than to
	 lock.

	 If no candidate fits -- a build whose SmallInteger cannot hold 256
	 times the base -- the smallest is answered anyway.  The arithmetic
	 then promotes to LargeInteger and is slow, which is what it was
	 before; nothing gives a wrong answer."
	| maxV limbBase chunk digits score bestBits bestChunk bestDigits |
	maxV := SmallInteger maxVal + 1.
	score := 0.
	bestBits := 8.
	bestChunk := b.
	bestDigits := 1.
	#(8 16 24 32) do: [:bits |
		limbBase := 1 bitShift: bits.
		limbBase * b <= maxV ifTrue: [
			chunk := b.
			digits := 1.
			[chunk * b * limbBase <= maxV] whileTrue: [
				chunk := chunk * b.
				digits := digits + 1].
			digits * bits > score ifTrue: [
				score := digits * bits.
				bestBits := bits.
				bestChunk := chunk.
				bestDigits := digits]]].
	^Array with: bestBits with: (1 bitShift: bestBits) with: bestChunk with: bestDigits
]

{ #category : '*Kernel-Protocol' }
Integer class >> readFrom: aStream radix: radix [
	"The Integer at the front of that stream, written in that base.

	 1983's loop is `value := value * radix + digit', once per digit, and
	 every one of those multiplications is a LargeInteger multiplied by a
	 SmallInteger through Integer>>digitMultiply:neg:, which walks the
	 whole growing magnitude a byte at a time in Smalltalk and allocates a
	 new LargeInteger for the answer.  Reading a number of d digits
	 therefore cost d passes over d/2.4 bytes: `('1', (String new: 8000
	 withAll: $0)) asNumber' took 59 seconds, the worst constant in the
	 whole bignum layer (Bugs4 NUMBERS-3).  This is the path a number on a
	 socket takes -- Number class>>readFrom: sends it, String>>asNumber
	 and String>>asInteger reach it, and NUMBERS-2 is about a form field
	 doing exactly that before anything has authenticated.

	 The digits are gathered first and converted afterwards, by
	 valueOfDigits:radix:negated:, which does the arithmetic in an Array
	 of SmallInteger limbs.  Gathering them is one pass over the stream
	 and one String; it is what lets the conversion see how long the
	 number is before it starts, which is what a chunked conversion needs.

	 The String is grown by doubling rather than written through a
	 WriteStream, and a short run of digits is converted by
	 valueOfDigits:radix:negated:'s own plain loop rather than by setting
	 up limbs.  Both are there because SHORT numbers are what this method
	 reads nearly every time -- Time class>>readFrom: reads three
	 two-digit fields per call -- and a fixed cost of a couple of hundred
	 sends to save nine tenths of the work on a number that has no work
	 in it is a loss.  It was measured as one: test_image's `every minute
	 of the day survives printString and readFromString:' check ran out
	 of its twenty-million-bytecode budget when the setup was
	 unconditional.

	 Everything else is 1983's, deliberately: base ten by default, an
	 optional leading minus, the first character that is not a digit of
	 the radix pushed back on the stream, and ZERO rather than an error
	 when there are no digits at all -- readFrom:ifFail: in this same file
	 exists to tell those two apart, and Number class>>readFrom: relies on
	 the pushback to find the decimal point.

	 A String is taken as well as a stream, for the reason readFrom: takes
	 one (Bugs3 B51): `Integer readFrom: '42'' is what ported code writes.
	 B51 gave readFrom: and readFrom:ifFail: that courtesy and left this
	 one, two lines below them, sending peekFor: to a String."
	| stream neg buf count c dv |
	"A radix from 2 to 36 and an Integer: `Integer readFrom: '10' radix:
	 2.5' answered 2.5, and any radix at all was taken (Bugs6 KERNA-10);
	 printString: refuses the same ones."
	(radix isInteger and: [radix between: 2 and: 36])
		ifFalse: [^self error: 'the radix must be an Integer from 2 to 36'].
	stream := aStream isString ifTrue: [ReadStream on: aStream] ifFalse: [aStream].
	neg := stream peekFor: $-.
	buf := String new: 24.
	count := 0.
	[stream atEnd] whileFalse: [
		c := stream next.
		dv := c digitValue.
		(dv < 0 or: [dv >= radix])
			ifTrue: [
				stream skip: -1.
				^self valueOfDigits: (buf copyFrom: 1 to: count)
					radix: radix negated: neg]
			ifFalse: [
				count = buf size ifTrue: [buf := buf , (String new: buf size)].
				count := count + 1.
				buf at: count put: c]].
	^self valueOfDigits: (buf copyFrom: 1 to: count) radix: radix negated: neg
]

{ #category : '*Kernel-Protocol' }
Integer class >> valueOfDigits: aString radix: b negated: neg [
	"The Integer those digit characters spell in base b, negated when neg.
	 Zero for no digits, which is what 1983's reader answers and what
	 Number class>>readFrom: is written against.

	 Nine digits or fewer keep the plain loop.  Nine digits of base 36 is
	 under 2^47, so on this build the whole thing stays a SmallInteger and
	 costs nine multiplications, and nearly every number anybody reads is
	 this one.  On a build too narrow to hold it the loop promotes to
	 LargeInteger and is exactly 1983's, which is to say correct and slow.

	 Anything longer is magnitudeOfDigits:radix:'s, primitive 238, which
	 does in C the limb arithmetic limbMagnitudeOfDigits:radix: does here
	 -- see both for why (Bugs07 X-21) -- and the sign goes on after."
	| v |
	aString isEmpty ifTrue: [^0].
	aString size <= 9 ifTrue: [
		v := 0.
		1 to: aString size do: [:k | v := v * b + (aString at: k) digitValue].
		neg ifTrue: [^v negated truncated].
		^v].
	v := self magnitudeOfDigits: aString radix: b.
	neg ifTrue: [^v negated truncated].
	^v
]

{ #category : '*Kernel-Protocol' }
Integer class >> magnitudeOfDigits: aString radix: b [
	"The non-negative Integer the digit characters of aString spell in
	 base b, from 2 to 36.

	 Primitive 238 is the limb loop of limbMagnitudeOfDigits:radix: in C:
	 32-bit limbs and a 64-bit product, the digits copied out first and the
	 arithmetic done where no collection waits for it.  The loop is
	 quadratic in the length of the number however it is written --
	 every chunk of digits is a pass over the limbs so far -- and a
	 divide-and-conquer conversion is only faster with a multiplication
	 faster than schoolbook, which this system does not have.  What can be
	 changed is the constant, and interpreted it was the whole cost:
	 sixteen thousand digits took about a second, a hundred thousand over
	 half a minute, a million an hour, for any caller that converts a
	 stranger's numeral without bounding it first -- String>>asInteger,
	 Integer readFrom:, Number readFrom: and asNumber all come here (Bugs07
	 X-21).  In C a hundred thousand digits take 24 ms and a million two
	 and a half seconds.

	 The primitive fails for what it was not written for -- digits that are
	 not a String, a character that is not a digit of b, a radix outside 2
	 to 36, no memory -- and then the Smalltalk loop answers, as it did.

	 It also fails for more work than it does in about fifty milliseconds,
	 a hundred thousand decimal digits, because nothing can stop a
	 primitive: a terminate or a watchdog lands at a bytecode, and on one
	 thread nothing else runs until it answers (Bugs08 FIXES-1).  Then the
	 digits are converted in pieces (magnitudeOfDigitsInPieces:radix:),
	 between which the process can be stopped."
	<primitive: 238>
	^(self magnitudeOfDigitsInPieces: aString radix: b)
		ifNil: [self limbMagnitudeOfDigits: aString radix: b]
]

{ #category : '*Kernel-Protocol' }
Integer class >> magnitudeOfDigitsInPieces: aString radix: b [
	"The non-negative Integer the digits of aString spell in base b, for
	 magnitudeOfDigits:radix: when they are more work than primitive 238
	 does in one call (Bugs08 FIXES-1): a piece at a time, each piece
	 folded by the primitive's three-argument form into what the pieces
	 before it made, and the process running bytecodes between the calls.

	 A piece is sized by the primitive's own test: its digits times the
	 limbs the answer can need -- the limbs so far, two more, and a limb
	 for each 32 bits the piece's digits can add -- at most 2^31.  The
	 digits still to come stand in for the piece's in the last term,
	 which can only make the piece smaller.  Answers nil if the primitive
	 refuses a piece all the same -- a character that is not a digit of b
	 -- and the caller converts the whole as it would have."
	| bits acc i take |
	(aString isString and: [b isInteger and: [b >= 2 and: [b <= 36]]])
		ifFalse: [^nil].
	bits := (b - 1) highBit.
	acc := 0.
	i := 1.
	[i <= aString size] whileTrue: [
		take := (1 bitShift: 31)
			// ((acc highBit + 31 // 32) + 2 + (aString size - i + 1 * bits // 32))
			max: 1.
		acc := self
			primMagnitudeOfDigits: (aString copyFrom: i to: (i + take - 1 min: aString size))
			radix: b
			after: acc.
		acc isNil ifTrue: [^nil].
		i := i + take].
	^acc
]

{ #category : '*Kernel-Protocol' }
Integer class >> primMagnitudeOfDigits: aString radix: b after: anInteger [
	"anInteger * (b raisedTo: aString size) plus what the digits of
	 aString spell in base b, by primitive 238's three-argument form, for
	 magnitudeOfDigitsInPieces:radix:; nil when the primitive declines."
	<primitive: 238>
	^nil
]

{ #category : '*Kernel-Protocol' }
Integer class >> limbMagnitudeOfDigits: aString radix: b [
	"The non-negative Integer the digits of aString spell in base b, in
	 Smalltalk: what primitive 238 computes, and what answers when it
	 cannot (see magnitudeOfDigits:radix:).

	 The mirror of Integer>>printOn:base:, and the reason is the same: the
	 whole conversion happens in an Array of SmallInteger limbs, chunkDigits
	 digits folded in per pass, so it costs a ninth as many passes over a
	 quarter as many limbs as the digit-at-a-time loop it replaces.  It is
	 still O(d squared), but the constant is thirty-odd times smaller than
	 1983's, which is what Bugs4 NUMBERS-3 measured.

	 The limb array is sized from an upper bound on the answer's bit count:
	 `b highBit' is at least the base-two logarithm of b for every b, so
	 the estimate can be short of nothing, and two spare limbs cover the
	 rounding and the final carry.  The invariant that keeps every value a
	 SmallInteger is limbSetupForBase:'s: the carry stays below chunk, so
	 the working value stays below limbBase times chunk.

	 The answer is built at its exact byte length rather than padded and
	 trimmed.  LargePositiveInteger>>truncated drops a high zero byte by
	 COPYING the whole number and recurring, so handing it a magnitude
	 with a dozen spare bytes would be a dozen copies; what it is asked
	 for here is the other half of its job, normalising a magnitude that
	 fits into a SmallInteger."
	| setup limbBits limbBase chunk chunkDigits limbBytes limbs nLimbs used
	  i end v carry t j scale result nBytes topBytes idx |
	aString isEmpty ifTrue: [^0].
	setup := self limbSetupForBase: b.
	limbBits := setup at: 1.
	limbBase := setup at: 2.
	chunk := setup at: 3.
	chunkDigits := setup at: 4.
	limbBytes := limbBits // 8.
	nLimbs := (aString size * b highBit // limbBits) + 2.
	limbs := Array new: nLimbs.
	1 to: nLimbs do: [:k | limbs at: k put: 0].
	used := 0.
	i := 1.
	[i <= aString size] whileTrue: [
		end := i + chunkDigits - 1 min: aString size.
		v := 0.
		i to: end do: [:k | v := v * b + (aString at: k) digitValue].
		scale := end - i + 1 = chunkDigits
			ifTrue: [chunk]
			ifFalse: [b raisedTo: end - i + 1].
		carry := v.
		j := 1.
		[j <= used] whileTrue: [
			t := (limbs at: j) * scale + carry.
			limbs at: j put: (t bitAnd: limbBase - 1).
			carry := t bitShift: limbBits negated.
			j := j + 1].
		[carry > 0] whileTrue: [
			used := used + 1.
			limbs at: used put: (carry bitAnd: limbBase - 1).
			carry := carry bitShift: limbBits negated].
		i := end + 1].
	used = 0 ifTrue: [^0].
	v := limbs at: used.
	topBytes := 0.
	[v > 0] whileTrue: [
		topBytes := topBytes + 1.
		v := v bitShift: -8].
	nBytes := (used - 1) * limbBytes + topBytes.
	result := Integer new: nBytes neg: false.
	1 to: used do: [:k |
		v := limbs at: k.
		1 to: limbBytes do: [:t2 |
			idx := (k - 1) * limbBytes + t2.
			idx <= nBytes ifTrue: [result digitAt: idx put: (v bitAnd: 255)].
			v := v bitShift: -8]].
	^result truncated
]

{ #category : '*Kernel-Protocol' }
Integer >> ln [
	"My natural logarithm, for a receiver of any size.

	 Number>>ln is `self asFloat ln', and an Integer of 2^1024 or more has
	 no Float -- asFloat overflows to an infinity and ln of that is an
	 infinity, so `(2 raisedTo: 1100) ln' answered inf for a number whose
	 logarithm is 762.46 (Bugs3 B39).  A LargeInteger past 1e308 is not
	 exotic here: factorials, powers and cryptographic moduli all get
	 there, and a wrong answer with nothing said is the worst kind.

	 ln (m * 2^k) is ln m + k ln 2.  Shifting the receiver down until sixty
	 bits are left keeps every bit a double can use, and k ln 2 is exact
	 to the precision of ln 2.  The threshold is set well below the
	 overflow so that the shifted path is never a hair from it; a receiver
	 under 2^1000 converts as before, and a non-positive one reaches
	 Float>>ln and raises exactly as it always did."
	| k |
	(self > 0 and: [self highBit > 1000]) ifFalse: [^self asFloat ln].
	k := self highBit - 60.
	^(self bitShift: k negated) asFloat ln + (k * 0.6931471805599453)
]

{ #category : '*Kernel-Protocol' }
Integer >> log [
	"My base-ten logarithm, for a receiver of any size.

	 Number>>log converts to a Float first, and a receiver past 1e308 has
	 none; see Integer>>ln, which has the same fault and the same fix.
	 A receiver a double can hold goes to Float>>log, which is the
	 machine's log10 and answers 3.0 for 1000 rather than
	 2.9999999999999996 (Bugs3 B39).

	 A larger receiver was `self ln / 2.302585092994046', the quotient of
	 two rounded numbers that Float>>log was written to get away from, and
	 it brought B39 back past 2^1000: `(10 raisedTo: 302) log' was
	 301.99999999999994, 543 of the 699 powers of ten from 10^302 to
	 10^1000 answered a Float one ulp short, and `log floor + 1', the digit
	 count, was one too few for them (Bugs10 KERNA-8).  The receiver is
	 split as frexp splits a double, m * 2^e with m in [0.5, 1) and sixty
	 bits of it kept, and its log10 is the machine's log10 of m plus e
	 log10 2.  That is what Python's math.log10 does for an integer too
	 large for a double, and keeping m below one keeps its logarithm, and
	 so the rounding of the sum, small: over 3,000 random receivers of
	 1,000 to 4,000 bits it agrees with Python's but for 6, where a split
	 that leaves m near 2^60, as ln's does, disagreed at 489.  The sum is
	 still rounded, so an answer within a hair of a whole number n is
	 checked as log: checks one: when 10 raised to n IS the receiver, n is
	 the answer.  The check costs nothing for a receiver that is not near
	 a power of ten, and for one that is it builds a number of the
	 receiver's own size."
	| e result power |
	(self > 0 and: [self highBit > 1000]) ifFalse: [^self asFloat log].
	e := self highBit.
	result := ((self bitShift: 60 - e) asFloat timesTwoPower: -60) log
		+ (e * 0.3010299956639812).
	power := result rounded.
	((result - power) abs < 1.0e-9 and: [(10 raisedTo: power) = self])
		ifTrue: [^power asFloat].
	^result
]

{ #category : '*Kernel-Protocol' }
Integer >> sqrt [
	"My square root as a Float, for a receiver of any size.

	 Number>>sqrt is `self asFloat sqrt', and asFloat of an Integer past
	 1e308 is an infinity, so `(2 raisedTo: 1100) sqrt' answered inf for a
	 number whose root is 3.7e165 -- a Float that exists (Bugs3 B39).

	 sqrt (m * 2^(2k)) is 2^k sqrt m.  The receiver is shifted down by an
	 EVEN number of bits so that the power taken out has an exact root,
	 the sixty bits that remain are converted and rooted as usual, and
	 timesTwoPower: puts 2^k back exactly.  The truncated low bits cost at
	 most an ulp in the root, which is the precision a Float root of such
	 a number can have.  A receiver under 2^1000 goes the way it always
	 went, and a negative one raises in Float>>sqrt as before."
	| k |
	(self > 0 and: [self highBit > 1000]) ifFalse: [^self asFloat sqrt].
	k := self highBit - 60 // 2.
	^((self bitShift: (2 * k) negated) asFloat sqrt) timesTwoPower: k
]

{ #category : '*Kernel-Protocol' }
Integer class >> readFrom: aStreamOrString [
	"The Integer at the front of that stream, or of that String.

	 1983 takes a stream only, and `Integer readFrom: '42'' was a
	 doesNotUnderstand of atEnd sent to a String -- while readFrom:ifFail:
	 in this same file, and Number class>>readFrom:, take either (Bugs3
	 B51).  The rest is 1983's: base ten, an optional minus, and zero
	 rather than an error when there are no digits, which readFrom:ifFail:
	 is there to tell apart."
	^self readFrom: (aStreamOrString isString
			ifTrue: [ReadStream on: aStreamOrString]
			ifFalse: [aStreamOrString])
		radix: 10
]

{ #category : '*Kernel-Protocol' }
Integer >> floorLog: radix [
	"The floor of my logarithm in that base, EXACTLY, for a receiver of
	 any size.

	 Number>>floorLog: is `self asFloat floorLog: radix', and an Integer of
	 2^1024 or more has no Float: asFloat overflows to an infinity, and
	 Float>>floorLog: of an infinity used to recurse for ever squaring an
	 Integer radix -- 10, 100, 10^4, 10^8 -- until the worker was doing a
	 billion-bit multiply and never came back (Bugs4 NUMBERS-1).  Float
	 refuses a non-finite receiver now, so that line would raise rather
	 than hang; but `(2 raisedTo: 4000) floorLog: 10' has a perfectly good
	 answer, 1204, and raising is not it.  This is the same fault and the
	 same fix as Integer>>ln, Integer>>log and Integer>>sqrt (Bugs3 B39):
	 an Integer answers its own question rather than handing it to a
	 double that cannot hold it.

	 Base two is highBit - 1 and nothing else, exactly, at any size.  For
	 any other whole base the logarithm is estimated in Floats -- through
	 Integer>>ln, which is itself exact enough at any size -- and then
	 CORRECTED against exact powers, so the answer never depends on the
	 estimate being right to the last bit.  The correction is a step or
	 two: raisedTo: is repeated squaring and the candidate is bounded by
	 my own bit count, so it can never build a number wildly larger than
	 I am.

	 A base written as a Float but standing for a whole number --
	 `floorLog: 10.0' -- is taken as that whole number, so that it gets
	 the exact path too rather than falling back to a double that cannot
	 hold the receiver; a Fraction that stands for one is already an
	 Integer, since Fraction reduces itself.  A base that is genuinely
	 fractional, 2.5 or 5/2, is answered by Fraction>>floorLog: with the
	 receiver as a Fraction over one, which corrects its estimate against
	 the base's exact powers; it went to Float>>floorLog: before, and
	 since that answers through asExactFraction now -- it is an Integer
	 again -- the two would have handed the question back and forth for
	 ever (Bugs6 KERNA-1).  A non-positive receiver, or a base that has no
	 logarithm, goes to Float>>floorLog: as it always did -- which refuses
	 it by name now rather than answering 1983's 0 for it (Bugs5 KERN-12)."
	| base estimate |
	base := (radix isFloat and: [radix isFinite and: [radix fractionPart = 0.0]])
		ifTrue: [radix truncated]
		ifFalse: [radix].
	(self > 0 and: [base isNumber and: [base > 1 and: [
		base isFloat not or: [base isFinite]]]])
			ifFalse: [^self asFloat floorLog: radix].
	base isInteger
		ifFalse: [^(Fraction numerator: self denominator: 1) floorLog: radix].
	base = 2 ifTrue: [^self highBit - 1].
	estimate := (self ln / base ln) floor.
	estimate < 0 ifTrue: [estimate := 0].
	[estimate > 0 and: [(base raisedTo: estimate) > self]]
		whileTrue: [estimate := estimate - 1].
	[(base raisedTo: estimate + 1) <= self]
		whileTrue: [estimate := estimate + 1].
	^estimate
]

{ #category : '*Kernel-Protocol' }
Integer >> digitMultiply: arg neg: ng [
	"My magnitude times arg's, signed by ng.  The engine under every
	 Integer multiplication that the SmallInteger primitive declines.

	 1983 multiplies a BYTE at a time and splits each byte into two nibbles
	 to do it, because the Blue Book's SmallInteger is thirteen bits and a
	 byte times a byte plus a carry does not fit one:

		high := (arg digitAt: j) * xh.
		low  := (arg digitAt: j) * xl + ((high bitAnd: 15) bitShift: 4)
		           + carry + (prod digitAt: k).

	 -- seven sends and two digitAt:s per byte pair, with a digitAt:put:
	 into a LargeInteger for every one of them.  It is O(m by n) and the
	 constant is enormous: 3^5000 times 7^5000, a thousand bytes each, took
	 1.79 seconds, and `10 raisedTo: 16000' -- which is fifteen squarings
	 and multiplies -- took 11.3 (Bugs4 NUMBERS-3).  That is the whole
	 bignum layer's floor: raisedTo:, printString before it was rewritten,
	 Fraction arithmetic and every cryptographic modulus stand on it.

	 This build's SmallInteger is not thirteen bits.  It is asked how many
	 it has -- SmallInteger maxVal, not a number written down -- and while
	 a product of two 24-bit limbs plus a carry and an accumulator fits it,
	 the multiplication is done THREE BYTES at a time in an Array of
	 SmallIntegers.  Nine times fewer inner iterations than a byte at a
	 time, each of them plain SmallInteger arithmetic over an Array rather
	 than nibble arithmetic through digitAt:put:.  Twenty-four bits is the
	 largest byte-aligned limb whose square leaves room for the carry
	 inside a 62-bit SmallInteger; on a build too narrow for even that, the
	 arithmetic promotes to LargeInteger and is merely slow, which is what
	 it was before.

	 It is still SCHOOLBOOK -- O(m by n) -- and that is a decision.
	 Karatsuba over 1983's byte multiply was measured on paper at three to
	 four times for a thousand-byte operand, against nine here, and it puts
	 a recursion with three sub-multiplies and four large additions under
	 the most fundamental operation in the numeric tower.  This rewrite is
	 provable by a different route: it computes exactly what schoolbook
	 computes, and it was checked against Python over a wide range of
	 lengths, signs and bit patterns before it was kept.

	 Small operands keep 1983's loop, in smallDigitMultiply:neg: below.
	 Unpacking to limbs and packing back is O(m + n), which is free beside
	 a large multiplication and is not free beside an eight-byte one --
	 and an eight-byte one is what SmallInteger>>* falls back to on
	 overflow, which is the commonest arrival here of all."
	| m n am bm ml nl out outLen carry t k high v topBytes nBytes prod idx |
	m := self digitLength.
	n := arg digitLength.
	((arg digitAt: 1) = 0 and: [n = 1]) ifTrue: [^0].
	m * n <= 64 ifTrue: [^self smallDigitMultiply: arg neg: ng].
	ml := (m + 2) // 3.
	nl := (n + 2) // 3.
	am := Array new: ml.
	1 to: ml do: [:x |
		am at: x put: (((self digitAt: (x - 1) * 3 + 3) bitShift: 16)
			+ ((self digitAt: (x - 1) * 3 + 2) bitShift: 8)
			+ (self digitAt: (x - 1) * 3 + 1))].
	bm := Array new: nl.
	1 to: nl do: [:x |
		bm at: x put: (((arg digitAt: (x - 1) * 3 + 3) bitShift: 16)
			+ ((arg digitAt: (x - 1) * 3 + 2) bitShift: 8)
			+ (arg digitAt: (x - 1) * 3 + 1))].
	outLen := ml + nl.
	out := Array new: outLen.
	1 to: outLen do: [:x | out at: x put: 0].
	1 to: ml do: [:i |
		(am at: i) = 0 ifFalse: [
			v := am at: i.
			carry := 0.
			1 to: nl do: [:j |
				t := (out at: i + j - 1) + (v * (bm at: j)) + carry.
				out at: i + j - 1 put: (t bitAnd: 16777215).
				carry := t bitShift: -24].
			k := i + nl.
			[carry > 0] whileTrue: [
				t := (out at: k) + carry.
				out at: k put: (t bitAnd: 16777215).
				carry := t bitShift: -24.
				k := k + 1]]].
	high := outLen.
	[high > 0 and: [(out at: high) = 0]] whileTrue: [high := high - 1].
	high = 0 ifTrue: [^0].
	v := out at: high.
	topBytes := 0.
	[v > 0] whileTrue: [
		topBytes := topBytes + 1.
		v := v bitShift: -8].
	nBytes := (high - 1) * 3 + topBytes.
	prod := Integer new: nBytes neg: ng.
	1 to: high do: [:x |
		v := out at: x.
		1 to: 3 do: [:t2 |
			idx := (x - 1) * 3 + t2.
			idx <= nBytes ifTrue: [prod digitAt: idx put: (v bitAnd: 255)].
			v := v bitShift: -8]].
	^prod truncated
]

{ #category : '*Kernel-Protocol' }
Integer >> smallDigitMultiply: arg neg: ng [
	"1983's digitMultiply:neg:, character for character, for operands
	 small enough that unpacking them into limbs would cost more than it
	 saves.  Copied rather than inherited because sources/ is never edited
	 and there is no way to keep a method and add a case in front of it.
	 See digitMultiply:neg: for why the other case exists."
	| prod pl carry digit k xh xl low high |
	((arg digitAt: 1) = 0 and: [arg digitLength = 1]) ifTrue: [^0].
	pl := self digitLength + arg digitLength.
	prod := Integer new: pl neg: ng.
	1 to: self digitLength do: [:i |
		(digit := self digitAt: i) ~= 0 ifTrue: [
			k := i.
			carry := 0.
			xh := digit bitShift: -4.
			xl := digit bitAnd: 15.
			1 to: arg digitLength do: [:j |
				high := (arg digitAt: j) * xh.
				low := (arg digitAt: j) * xl
					+ ((high bitAnd: 15) bitShift: 4) + carry + (prod digitAt: k).
				carry := (high bitShift: -4) + (low bitShift: -8).
				prod digitAt: k put: (low bitAnd: 255).
				k := k + 1].
			prod digitAt: k put: carry]].
	(prod digitAt: pl) = 0 ifTrue: [^(prod growby: -1) truncated].
	^prod truncated
]

{ #category : '*Kernel-Protocol' }
Integer >> <= aNumber [
	"Compare the receiver with the argument and return true if the receiver
	 is less than or equal to the argument.  Otherwise return false.

	 An Integer argument is decided by > and not, as 1983 decided every
	 argument -- through Magnitude's `(self > aNumber) not' -- and that not
	 is wrong for the one argument that is unordered: `0 >= Float nan' and
	 `9007199254740993 <= Float nan' were true while the same with a
	 Float on both sides is false (Bugs6 KERNA-5).  Anything else is
	 retried with this selector, so that compare:exactlyWith: sees it and
	 answers false for a NaN."

	aNumber isInteger ifTrue: [^(self > aNumber) not].
	^self retry: #<= coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Integer >> >= aNumber [
	"Compare the receiver with the argument and return true if the receiver
	 is greater than or equal to the argument.  Otherwise return false.
	 See <=."

	aNumber isInteger ifTrue: [^(self < aNumber) not].
	^self retry: #>= coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Integer >> \\ aNumber [
	"Modulo: the remainder of the division //, with aNumber's sign.
	 9 \\ 4 = 1, -9 \\ 4 = 3, 9 \\ -4 = -3, -9 \\ -4 = -1.

	 1983's, which repeats Number's formula, with Number>>\\'s one change:
	 a Float argument makes me a Float, so the remainder is Float>>\\'s
	 exact one (Bugs07 KERNA-8).  The SmallInteger and LargePositiveInteger
	 primitives come here when they decline, as before."
	aNumber isFloat ifTrue: [^self retry: #\\ coercing: aNumber].
	^self - (self // aNumber * aNumber)
]
