"
Exact conversion from a ratio to a Float.
"
Extension { #name : 'Fraction' }

{ #category : '*Kernel-Protocol' }
Fraction >> asFloat [
	"The nearest Float to me, rounding to nearest and ties to even.  See
	 Fraction class>>floatOfNumerator:denominator:, which does the work."
	^Fraction floatOfNumerator: numerator denominator: denominator
]

{ #category : '*Kernel-Protocol' }
Fraction class >> floatOfNumerator: n denominator: d [
	"The nearest Float to n / d, rounding to nearest and ties to even --
	 Fraction>>asFloat's work, taken out so that a ratio can be converted
	 without first being a Fraction.  Number class>>readFrom: is why: a
	 Fraction reduces itself, and reducing a 256-digit numerator against a
	 power of ten by gcd: took 300 ms of an unauthenticated REST worker
	 for one form field (Bugs5 NET-2); this division needs no reduced
	 terms.

	 1983 answers `numerator asFloat / denominator asFloat', which converts
	 BOTH terms before dividing -- so above 2^53 the low bits are gone
	 before the division ever happens.  9090909090909091 asFloat is
	 9090909090909092.0, which is why 0.09090909090909091 could not read
	 back as the 1/11 that printed it however exactly the reader assembled
	 the Fraction.  It reaches every ratio the image computes, not only the
	 ones it reads.

	 So the division is done in EXACT integer arithmetic and rounded once.
	 The pair is scaled until the quotient has 54 significant bits -- 53 for
	 the mantissa and one to round on -- the remainder supplies the sticky
	 bit that decides a tie, and timesTwoPower: applies the exponent without
	 touching the mantissa.  Nothing here converts to Float until the
	 mantissa is small enough to convert exactly.

	 ONCE, below the normal range too.  A Float under 2^-1022 has fewer
	 than 53 bits of mantissa, so a quotient rounded to 53 and then scaled
	 by timesTwoPower: was rounded a second time by the scaling -- the
	 classic double rounding, one ulp off whenever the first landed on the
	 second's tie: `'2.2250738585072011e-308' asNumber' was the smallest
	 normal, `'2.4703282292062328e-324' asNumber' was 0.0 (Bugs6 FIXES-6).
	 The number of bits kept is chosen from where the value will land --
	 53 for a normal, 1075 + the top bit's exponent for a subnormal -- so
	 that the scaling is exact."
	| a b shift quotient remainder top keep drop guard sticky |
	n = 0 ifTrue: [^0.0].
	a := n abs.
	b := d abs.
	shift := 54 - a highBit + b highBit.
	shift > 0
		ifTrue: [a := a bitShift: shift]
		ifFalse: [b := b bitShift: shift negated].
	quotient := a // b.
	remainder := a - (quotient * b).
	"The scaling can land one bit high; fold that bit back into the
	 remainder rather than dropping it, or the tie test below is blind."
	quotient highBit > 54 ifTrue: [
		(quotient bitAnd: 1) = 1 ifTrue: [remainder := remainder + b].
		quotient := quotient bitShift: -1.
		shift := shift - 1].
	"The quotient has 54 bits and the value is quotient * 2^(shift negated),
	 so its top bit is 2^top.  A normal keeps 53 of the 54; a subnormal
	 keeps as many as fit above 2^-1074; below 2^-1075 nothing fits."
	top := 53 - shift.
	top < -1075 ifTrue: [^n negative ~= d negative ifTrue: [-0.0] ifFalse: [0.0]].
	keep := top < -1022 ifTrue: [top + 1075] ifFalse: [53].
	drop := 54 - keep.
	guard := (quotient bitShift: (drop - 1) negated) bitAnd: 1.
	sticky := remainder > 0
		or: [(quotient bitAnd: (1 bitShift: drop - 1) - 1) > 0].
	quotient := quotient bitShift: drop negated.
	shift := shift - drop.
	"Nearest, ties to even: round up on a guard bit only when something is
	 left over or the mantissa would otherwise end odd.  A carry out of
	 the top bit is still exact -- 2^53 is a Float -- so only the normal
	 case needs its exponent put right."
	(guard = 1 and: [sticky or: [quotient odd]])
		ifTrue: [
			quotient := quotient + 1.
			(keep = 53 and: [quotient highBit > 53]) ifTrue: [
				quotient := quotient bitShift: -1.
				shift := shift - 1]].
	^(n negative ~= d negative
		ifTrue: [quotient negated]
		ifFalse: [quotient]) asFloat timesTwoPower: shift negated
]

{ #category : '*Kernel-Protocol' }
Fraction >> hash [
	"My Float's hash, because that is what = decides on.

	 `(1/2) = 0.5' is true, because comparing a Fraction with a Float
	 coerces the Fraction, and `(1/2) hash = 0.5 hash' was false -- 1983
	 hashes a Fraction as `numerator bitXor: denominator', which is a fine
	 hash of a ratio and unrelated to the hash of the number it equals.  So
	 `(Set with: 1/2) includes: 0.5' answered false.

	 Answering asFloat's hash makes every Fraction agree with the Float it
	 compares equal to, at the cost of one division per hash and of two
	 different Fractions that round to the same double colliding -- which
	 is what a hash may do, where disagreeing is not.

	 Since Bugs3 B36 the comparison the other way is exact -- a Float is
	 equal to a Fraction only when its exact value IS that Fraction -- and
	 this still agrees with it: such a Fraction converts to that Float
	 without rounding, so both sides hash the same bits.  Two Fractions
	 that round to one double are no longer equal to it and merely
	 collide.  And since Bugs3 B33 the Float hash they inherit reads all
	 sixty-four bits rather than fourteen, so a Set of Fractions is no
	 longer quadratic on top of being slow."
	^self asFloat hash
]

{ #category : '*Kernel-Protocol' }
Fraction >> isFraction [
	^true
]

{ #category : '*Kernel-Protocol' }
Fraction >> setNumerator: n denominator: d [
	"Become the ratio n/d, in lowest terms and with the sign in the
	 numerator.

	 1983 stores whatever it is handed.  `/' reduces afterwards and every
	 arithmetic method sends `reduced', so a Fraction that came out of
	 arithmetic was always in lowest terms and the fault never showed
	 there; a Fraction built BY NAME was not.  `Fraction numerator: 2
	 denominator: 4' answered (2/4), and Fraction>>= compares the two
	 fields rather than the value, so it was not equal to (1/2) -- while
	 Fraction>>hash is `numerator bitXor: denominator', which for 2/4 and
	 for 1/2 is 6 either way.  Two objects that hash alike and answer
	 false to = are two objects a Set holds both of and a Dictionary
	 cannot find by the other (Bugs4 NUMBERS-5).  Reducing here is what
	 Pharo does, and it makes = mean what it says for every Fraction
	 however it was made.

	 The zero test now runs AFTER the coercion rather than before it.
	 1983 asks `d = 0' of the argument as given and only then truncates
	 it, so a denominator of (1/2) passed the test -- (1/2) is not zero --
	 and then truncated to zero, leaving a Fraction (3/0) that raised
	 somewhere else entirely, in whatever later asked it for a value
	 (Bugs4 NUMBERS-6).  A denominator that truncates to nothing is a
	 denominator of zero, whatever it was written as, and it signals
	 ZeroDivide because that is what `1/0' signals in this image and a
	 caller cannot write one handler for two names.

	 The reduction leaves a Fraction even when the denominator comes to
	 one: `Fraction numerator: 4 denominator: 2' is (2/1), not the Integer
	 2, which is Pharo's answer too.  A constructor named for a class
	 answers that class; `reduced' is the method that collapses a whole
	 ratio to an Integer, and with this one reducing there is nothing else
	 left for it to do."
	| num den gcd |
	num := n truncated.
	den := d truncated.
	den = 0 ifTrue: [^ZeroDivide new signal: 'denominator cannot be zero'].
	den < 0 ifTrue: [
		num := num negated.
		den := den negated].
	gcd := num gcd: den.
	gcd = 1
		ifTrue: [
			numerator := num.
			denominator := den]
		ifFalse: [
			numerator := num // gcd.
			denominator := den // gcd]
]

{ #category : '*Kernel-Protocol' }
Fraction class >> coprimeNumerator: n denominator: d [
	"The ratio n/d for a caller that has already PROVED the two share no
	 factor, and that positive d.

	 numerator:denominator: reduces, and reducing is a gcd -- Euclid on two
	 numbers of several hundred digits, in an image whose large integers
	 are divided a byte at a time.  JSONParser>>fractionFrom:k: knows the
	 denominator is a power of ten and divides the 2s and 5s out by hand
	 for exactly that reason: its comment measured 130 of the 162
	 milliseconds a 256-digit fraction cost, and nine seconds of the nine
	 and a half a four-thousand-digit one cost.  Making the constructor
	 reduce would have handed that back, so the caller that has done the
	 work by other means says so here and the gcd is not repeated.

	 Nothing else should use this.  A ratio built through it that is NOT
	 in lowest terms is the fault NUMBERS-5 describes, put back by hand."
	^self new setCoprimeNumerator: n denominator: d
]

{ #category : '*Kernel-Protocol' }
Fraction >> setCoprimeNumerator: n denominator: d [
	"Store the two as given.  See Fraction class>>coprimeNumerator:
	 denominator: for what the caller is promising."
	d = 0 ifTrue: [^ZeroDivide new signal: 'denominator cannot be zero'].
	numerator := n.
	denominator := d
]

{ #category : '*Kernel-Protocol' }
Fraction >> reduced [
	"Me as an Integer when my denominator is one, and otherwise myself.

	 1983 divides both fields by their gcd and builds a new Fraction, which
	 is what kept every arithmetic method correct while the constructor
	 stored whatever it was given.  setNumerator:denominator: now reduces,
	 so by the time anything can send this the gcd is already one, and
	 computing it again would be the second of two Euclids on every add
	 and every multiply -- the expensive half of Fraction arithmetic, paid
	 twice.

	 What is left is the part 1983 did here that the constructor
	 deliberately does not do: collapse a whole ratio to an Integer.  A
	 zero numerator is the same case, since a reduced 0/d is 0/1."
	denominator = 1 ifTrue: [^numerator].
	^self
]

{ #category : '*Kernel-Protocol' }
Fraction >> isZero [
	"Whether I am zero.

	 I am reduced, so a zero value is a zero numerator and nothing else
	 need be looked at.  Number>>isZero sends `= 0', which coerces the
	 Integer up to a Fraction and compares two fields to learn what one
	 field already says."
	^numerator = 0
]

"
Logarithms, roots and floorLog: for a Fraction of any size.

Number>>ln, log and sqrt are `self asFloat ...', and a Fraction whose value
is past 1e308, or under the smallest normal double, has no Float to ask:
`((10 raisedTo: 400) / 3) sqrt' answered inf for a number whose root is
5.8e199, `(1/(10 raisedTo: 400)) ln' raised `ln is defined only for positive
numbers' because asFloat was 0.0, and `log' did both (Bugs5 KERN-13).  Bugs2
B39 fixed exactly this for Integer -- Integer>>ln, log and sqrt answer at any
size -- and Fraction was left going the old way.

A Fraction whose terms differ by fewer than a thousand bits has a normal
Float, correctly rounded, and goes the way it always went: that is the
precise path and nearly every Fraction takes it.  Outside that, ln is the
difference of the two terms' logarithms, each of which Integer answers at
any size, and sqrt takes an even power of two out of the ratio, roots what is
left as a normal Float, and puts half the power back with timesTwoPower:,
which is how Integer>>sqrt does it.  A receiver of zero or less still goes to
the Float, which refuses it as before.
"

{ #category : '*Kernel-Protocol' }
Fraction >> hasNormalFloat [
	"Whether asFloat is a normal double, near enough to be the precise
	 way to ask me a transcendental question.  The bound is on the terms'
	 bit counts, so it costs no division; a thousand bits is well inside
	 the double's 1022 either way."
	^(numerator highBit - denominator highBit) abs < 1000
]

{ #category : '*Kernel-Protocol' }
Fraction >> ln [
	"My natural logarithm, for a Fraction of any size.  See above."
	(self > 0 and: [self hasNormalFloat not]) ifFalse: [^self asFloat ln].
	^numerator ln - denominator ln
]

{ #category : '*Kernel-Protocol' }
Fraction >> log [
	"My base-ten logarithm, for a Fraction of any size.  See above.

	 This was `self ln / 2.302585092994046', the quotient Integer>>log
	 had, and as there it was an ulp short at a power of ten: `(1 /
	 (10 raisedTo: 400)) log' was -399.99999999999994 (Bugs10 KERNA-8).
	 It is the difference of the two terms' base-ten logarithms, as ln is
	 of their natural ones, and Integer>>log answers a power of ten
	 exactly."
	(self > 0 and: [self hasNormalFloat not]) ifFalse: [^self asFloat log].
	^numerator log - denominator log
]

{ #category : '*Kernel-Protocol' }
Fraction >> sqrt [
	"My square root as a Float, for a Fraction of any size.  See above.

	 sqrt (n / d) is 2^k sqrt (n / (d * 2^(2k))), with k half the
	 difference of the terms' bit counts, so that what is rooted is
	 within a factor of four of one.  The ratio is converted with
	 floatOfNumerator:denominator:, which rounds once and needs no
	 reduced terms -- reducing a Fraction of a thousand-bit numerator is
	 the cost Bugs5 NET-2 took out of the number reader."
	| k |
	(self > 0 and: [self hasNormalFloat not]) ifFalse: [^self asFloat sqrt].
	k := numerator highBit - denominator highBit // 2.
	^(k > 0
		ifTrue: [Fraction floatOfNumerator: numerator
					denominator: (denominator bitShift: 2 * k)]
		ifFalse: [Fraction floatOfNumerator: (numerator bitShift: -2 * k)
					denominator: denominator]) sqrt timesTwoPower: k
]

{ #category : '*Kernel-Protocol' }
Fraction >> floorLog: radix [
	"The floor of my logarithm in that base, exactly.

	 Number>>floorLog: is `self asFloat floorLog: radix', and below one
	 that reached 1983's `self < radix ifTrue: [^0]': `(1/1000) floorLog:
	 10' answered 0 for -3 (Bugs5 KERN-12).  A Fraction is exact, so the
	 answer is too: an estimate from the logarithms -- Fraction>>ln, good
	 at any size -- CORRECTED against exact powers of the base, as
	 Integer>>floorLog: does.  `10 raisedTo: -3' is the Fraction 1/1000,
	 so the comparisons are between exact numbers on both sides of one.

	 A whole base, an Integer or a Float that stands for one, is corrected
	 exactly at any size.  A fractional base is corrected through its own
	 exact Fraction while the exponent stays within a double's range of
	 powers; past that the estimate stands, since raising a base that
	 near one to such a power is the cost and not the answer.  Anything
	 that has no logarithm -- a receiver of zero or less, a base of one or
	 less, a NaN -- goes to Float>>floorLog:, which refuses it by name."
	| base estimate |
	(self > 0 and: [radix isNumber and: [radix > 1 and: [
		radix isFloat not or: [radix isFinite]]]])
			ifFalse: [^self asFloat floorLog: radix].
	base := radix isFloat ifTrue: [radix asExactFraction] ifFalse: [radix].
	estimate := (self ln / base ln) floor.
	(base isInteger or: [estimate abs < 1100]) ifFalse: [^estimate].
	[(base raisedTo: estimate) > self] whileTrue: [estimate := estimate - 1].
	[(base raisedTo: estimate + 1) <= self] whileTrue: [estimate := estimate + 1].
	^estimate
]

{ #category : '*Kernel-Protocol' }
Fraction >> < aNumber [
	"Less than, by cross-multiplying.

	 1983 answers whether the DIFFERENCE is negative, and the difference is
	 a whole Fraction sum -- an lcm, two exact divisions, two products and
	 the gcd that reduces the result -- built to learn one sign: (1/3) <
	 (2/7) took 26 microseconds where two products take one, sorting two
	 thousand small Fractions took 0.6 s, and every Integer or Float
	 compared with a Fraction is coerced to one and paid the same (Bugs08
	 KERNA-17).  The sign needs none of it.  A denominator is positive --
	 setNumerator:denominator: puts the sign in the numerator, and
	 coprimeNumerator:denominator:'s caller promises it -- so n1/d1 < n2/d2
	 exactly when n1*d2 < n2*d1, which is Pharo's Fraction>><.  An Integer
	 is n2/1.  Anything else -- a Float, a NaN, something that is not a
	 number -- is retried as before, so the coercions and refusals stay
	 what they were."

	(aNumber isMemberOf: Fraction) ifTrue: [
		^numerator * aNumber denominator < (aNumber numerator * denominator)].
	aNumber isInteger ifTrue: [^numerator < (aNumber * denominator)].
	^self retry: #< coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Fraction >> > aNumber [
	"Greater than, by cross-multiplying.  See <.  Magnitude's is `aNumber
	 < self', which is the same sum reached from the other side, and which
	 sent < to a non-number: `(1/2) > nil' was nil's doesNotUnderstand
	 rather than the refusal `(1/2) < nil' gives."

	(aNumber isMemberOf: Fraction) ifTrue: [
		^numerator * aNumber denominator > (aNumber numerator * denominator)].
	aNumber isInteger ifTrue: [^numerator > (aNumber * denominator)].
	^self retry: #> coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Fraction >> <= aNumber [
	"Less than or equal: decided against another Fraction by > and not, as
	 1983 decided every argument through Magnitude, and against anything
	 else by retrying with this selector -- so that a NaN gets the false
	 that compare:exactlyWith: answers for it, where the not gave it true:
	 `(1/2) <= Float nan' was true (Bugs6 KERNA-5).  See Integer>><=."

	(aNumber isMemberOf: Fraction) ifTrue: [^(self > aNumber) not].
	^self retry: #<= coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Fraction >> >= aNumber [
	"Greater than or equal.  See <=."

	(aNumber isMemberOf: Fraction) ifTrue: [^(self < aNumber) not].
	^self retry: #>= coercing: aNumber
]
