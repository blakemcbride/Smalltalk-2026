"
ln and exp, over C's rather than the 1983 Taylor series.

The series in Float>>ln and Float>>exp stops at MathApproximationEpsilon
and carries its own error on top of the representation's.  Pharo's doctest
for ""2 raisedTo: 1/12"" is what noticed -- the answer was wrong in the
seventh digit, which is float32's last.

The primitives fail only for a receiver ln has no answer for, and the 1983
methods already raised for those, so the fallback here loses nothing and
says why rather than answering nonsense.
"
Extension { #name : 'Float' }

{ #category : '*Kernel-Protocol' }
Float >> ln [
	<primitive: 58>
	^self error: 'ln is defined only for positive numbers'
]

{ #category : '*Kernel-Protocol' }
Float >> exp [
	<primitive: 59>
	^self error: 'exp cannot be computed for this number'
]

{ #category : '*Kernel-Protocol' }
Float >> shortestPrintString [
	"The shortest decimal that reads back as me.

	 A unary method, and that is not a stylistic choice: a primitive reads
	 its receiver from the top of the stack, so attaching this to
	 printOn: aStream put the STREAM there instead.  The primitive failed
	 quietly, printOn: fell through to its 1983 fallback, and every Float
	 printed six digits exactly as before -- a fix that changed nothing and
	 said nothing.

	 The digits come from the VM, and that is not laziness.  The obvious
	 fix -- ask absPrintOn:digits: for sixteen instead of six -- was tried
	 and MEASURED, and it does not work: that method builds its digits with
	 Float arithmetic, accurate enough for a twenty-four bit mantissa and
	 not for fifty-three.  Asked for seventeen digits of 3.0/13.0 it
	 answers 0.23076923076923074, which neither this system's compiler nor
	 its own Number>>readFrom: reads back as the number that produced it.
	 Primitive 255 formats with the C library, whose %.*g is correctly
	 rounded and whose strtod is its exact inverse, and tries fifteen
	 digits before sixteen before seventeen -- so 0.1 prints as 0.1 and not
	 as 0.10000000000000001.  At an exact power of two it tries the decimal
	 one unit above the correctly rounded one at each length as well,
	 because there the shortest that reads back can be that one: 2^-24 is
	 5.960464477539063e-8, as Python and Pharo print it, and not the
	 seventeen digits the correctly rounded decimals alone come to (Bugs08
	 KERNA-2; see src/interp/prim.c)."
	<primitive: 255>
	"No primitive: answer what 1983 would have, which is at least a number
	 rather than nothing at all."
	| stream |
	stream := WriteStream on: (String new: 32).
	self printOn: stream digits: 6.
	^stream contents
]

{ #category : '*Kernel-Protocol' }
Float >> printOn: aStream [
	"Enough digits to survive being read back.

	 1983 prints six significant digits, which was right for the Float it
	 had: twenty-four bits of mantissa, about seven decimal digits of
	 information.  This memory's Float is a double, and six threw the rest
	 away silently -- `(1.0 / 3.0) printString' answered '0.333333'.

	 That is worse than untidy, because printing is not only for looking
	 at.  A literal written into a method's source and read back, a
	 storeString, an inspector -- each produced a DIFFERENT number, with
	 nothing to say it had.

	 The Blue Book build never reaches this method: it loads sources/ alone
	 and never lib/, so its Floats stay single precision and keep printing
	 the way Chapter 30 says and trace2 expects."
	aStream nextPutAll: self shortestPrintString
]

{ #category : '*Kernel-Protocol' }
Float class >> initialize [
	"The constants, at the precision this memory's Float actually has.

	 1983's version assigns `Pi _ 3.14159', `Ln2 _ 0.693147', `Sqrt2 _
	 1.41421' and five-digit coefficient tables for sin, tan, exp and ln,
	 and that was RIGHT for the Float Chapter 30 describes: twenty-four bits
	 of mantissa, about seven decimal digits of information.  This memory's
	 Float is a double.

	 What made it a fault rather than a rounding is that the two halves of
	 the tower stopped agreeing.  ln and exp moved onto primitives 58 and 59
	 -- see the note at the top of this file -- so the system answered
	 seventeen correct digits for those and six for everything built on
	 these constants, with nothing to say which one a caller had.  `Float
	 pi' printed 3.14159 in a system whose printer now shows every digit it
	 has, `(Float pi / 2) sin' answered 0.9999986903681781, and `1.0
	 radiansToDegrees' was wrong in the sixth digit.  Anything geometric --
	 a rotation, an angle, a distance on a sphere -- inherited it, and the
	 seventeen printed digits made the wrongness look like precision.

	 The literals are the shortest decimals that read back as the correctly
	 rounded doubles.  The derived ones are computed rather than written
	 out: halving and doubling are exact in binary, and RadiansPerDegree
	 computed as Pi / 180.0 is the same double as the nearest one to the
	 exact quotient, which was checked rather than assumed.

	 The coefficient tables stay.  Nothing reaches them any more -- sin,
	 cos, tan, arcSin, arcCos, arcTan, ln, exp and sqrt are all primitives
	 now -- but they are the fallback if a primitive ever declines, and a
	 table that is present and unused costs five Arrays."

	Pi := 3.141592653589793.
	Halfpi := Pi / 2.0.
	Fourthpi := Pi / 4.0.
	Twopi := Pi * 2.0.
	RadiansPerDegree := Pi / 180.0.
	Ln2 := 0.6931471805599453.
	Sqrt2 := 1.4142135623730951.
	SinCoefficients := #(-0.166667 0.00833333 -1.98409e-4 2.7526e-6 -2.39e-8 ).
	TanCoefficients := #(0.333331 0.133392 0.0533741 0.0245651 0.00290052 0.00951681 ).
	ExpPCoefficients := #(28.8756 2525.04 ).
	ExpQCoefficients := #(1.0 375.022 7285.73 ).
	LnCoefficients := #(0.237625 0.285254 0.400006 0.666667 2.0 )
]

{ #category : '*Kernel-Protocol' }
Float class >> e [
	"The base of the natural logarithms.

	 Pharo has it and 1983 does not, and `Float e' is how ported source
	 spells the constant rather than recomputing `1.0 exp' at every use."
	^2.718281828459045
]

{ #category : '*Kernel-Protocol' }
Float class >> infinity [
	"The positive infinity.

	 Built by overflowing rather than written as a literal, because a
	 literal that overflows is exactly the spelling this system should not
	 encourage: `1e1000' reads as inf with nothing said, which is a
	 separate complaint.  ldexp of one by two thousand is unambiguous and
	 says what it is doing."
	^1.0 timesTwoPower: 2000
]

{ #category : '*Kernel-Protocol' }
Float class >> nan [
	"A quiet NaN.

	 infinity - infinity, because this system's Float division refuses a
	 zero divisor -- 0.0/0.0 raises ZeroDivide rather than answering one --
	 so the usual spelling is not available here."
	^self infinity - self infinity
]

{ #category : '*Kernel-Protocol' }
Float >> isNaN [
	"Whether I am the one Float that is not equal to itself.

	 That IS the definition, not a trick: IEEE 754 says every comparison
	 involving a NaN is false, so `self ~= self' is true for a NaN and for
	 nothing else.  Written this way rather than against Float nan because
	 there are many NaNs and none of them is equal to any other."
	^self ~= self
]

{ #category : '*Kernel-Protocol' }
Float >> isFinite [
	"Whether I am an ordinary number: not an infinity, not a NaN.

	 self - self is 0.0 for every finite Float, a NaN for either infinity,
	 and a NaN for a NaN -- so one subtraction and one comparison answer
	 both questions at once."
	^(self - self) = 0.0
]

{ #category : '*Kernel-Protocol' }
Float >> isInfinite [
	"Whether I am one of the two infinities."
	^self isFinite not and: [self isNaN not]
]

{ #category : '*Kernel-Protocol' }
Float >> truncated [
	"Me without my fractional part, as an Integer, EXACTLY.

	 Primitive 51 answers when the result fits a SmallInteger and fails
	 above it, and 1983's fallback for the rest is

		^(self quo: 16383.0) * 16383 + (self rem: 16383.0) truncated

	 which has two faults, both measured.  It is WRONG: quo: and rem: on a
	 Float are themselves (self / arg) truncated, so every level does its
	 arithmetic in Float and the multiply by 16383 loses bits the double
	 still had.  `1.0e19 truncated' answered 9999999999999999428 for a value
	 that is exactly 10000000000000000000, and every receiver past
	 SmallInteger maxVal was wrong the same way.  And it is EXPONENTIAL:
	 quo: and rem: each recurse, so the call count doubles per level while
	 the level count grows with the exponent -- 1.0e80 took 3.6 seconds,
	 1.0e90 took 20, and 1.0e100 did not finish in two minutes.  rounded,
	 floor, ceiling and asInteger all go through here and inherited both.

	 A double is an integer times a power of two and nothing else, so no
	 iteration is needed.  exponent answers the e in `self = m * 2^e with
	 1 <= |m| < 2', scaling by a power of two is exact, and scaling so that
	 the value lands in [2^52, 2^53) leaves a mantissa that always fits a
	 SmallInteger -- which means the recursive truncated below is one level
	 deep and takes the primitive.  Shifting that integer back is exact
	 arithmetic in LargeInteger, where it belongs.

	 The two arms differ only in which way the shift goes.  Above 2^52 the
	 value has no fractional part left to drop, so a left shift is the whole
	 answer; below it, quo: truncates toward zero, which is what this method
	 means by truncation and what distinguishes it from floor."

	<primitive: 51>
	| exponent mantissa |
	self isFinite ifFalse: [
		^self error: (self isNaN
			ifTrue: ['a NaN has no truncated value']
			ifFalse: ['an infinity has no truncated value'])].
	self = 0.0 ifTrue: [^0].
	exponent := self exponent.
	mantissa := (self timesTwoPower: 52 - exponent) truncated.
	^exponent >= 52
		ifTrue: [mantissa bitShift: exponent - 52]
		ifFalse: [mantissa quo: (1 bitShift: 52 - exponent)]
]

{ #category : '*Kernel-Protocol' }
Float >> sqrt [
	"My square root.

	 1983 does five Newton steps from an exponent-halved guess, which does
	 converge to the last bit for an ordinary receiver -- this was checked
	 before it was replaced, and `2.0 sqrt' was already right.  55 is the
	 Blue Book's own number for the operation and is correctly rounded for
	 every receiver rather than for most of them, and it does not iterate.

	 The primitive declines a negative receiver and a NaN, so the 1983
	 fallback raises exactly the sentence it always raised."
	<primitive: 55>
	| guess |
	self <= 0.0 ifTrue: [
		self = 0.0 ifTrue: [^0.0].
		^self error: 'sqrt invalid for x < 0'].
	guess := self timesTwoPower: 0 - (self exponent // 2).
	5 timesRepeat: [guess := self - (guess * guess) / (guess * 2.0) + guess].
	^guess
]

{ #category : '*Kernel-Protocol' }
Float >> sin [
	"My sine, my receiver being radians.

	 Primitive 56, the Blue Book's number.  The series it replaces carries
	 five-digit coefficients from Computer Approximations and reduces the
	 argument with a six-digit Pi, so `1.0 sin' answered 0.8414706497000001
	 where the answer is 0.8414709848078965.  The fallback is the 1983
	 series, unchanged, for a receiver the primitive somehow declines."
	<primitive: 56>
	| x x2 sum |
	self < 0.0 ifTrue: [^self negated sin negated].
	self > Twopi ifTrue: [^(self \\ Twopi) sin].
	self > Pi ifTrue: [^(self - Pi) sin negated].
	self > Halfpi ifTrue: [^(Pi - self) sin].
	sum := x := self.
	x2 := x * x.
	SinCoefficients do: [:const | sum := const * (x := x * x2) + sum].
	^sum
]

{ #category : '*Kernel-Protocol' }
Float >> cos [
	"My cosine, my receiver being radians.

	 Primitive 224, which is this system's own number: neither the Blue Book
	 nor Squeak has one, because all of them derive cos from sin.  That
	 derivation was measured and is why this is a primitive -- see the note
	 beside the primitives in src/interp/prim.c.  The fallback is 1983's
	 derivation, which is that derivation."
	<primitive: 224>
	self < 0.0 ifTrue: [^(self + Halfpi) sin].
	^(Halfpi - self) sin
]

{ #category : '*Kernel-Protocol' }
Float >> tan [
	"My tangent, my receiver being radians.  Primitive 225, ours.

	 The fallback is 1983's series, which normalises with a six-digit Pi and
	 answered 1.5574124976270378 for `1.0 tan' where the answer is
	 1.5574077246549023."
	<primitive: 225>
	| x x2 sum |
	self < 0.0 ifTrue: [^self negated tan negated].
	self > Pi ifTrue: [^(self \\ Pi) tan].
	self > Halfpi ifTrue: [^(Pi - self) tan negated].
	self > Fourthpi ifTrue: [^1.0 / (Halfpi - self) tan].
	sum := x := self.
	x2 := x * x.
	TanCoefficients do: [:const | sum := const * (x := x * x2) + sum].
	^sum
]

{ #category : '*Kernel-Protocol' }
Float >> arcTan [
	"The angle in radians whose tangent I am.  Primitive 57, the Blue Book's.

	 The fallback is 1983's series, which stops when its term falls below
	 1.0e-4 -- a threshold chosen for a twenty-four bit mantissa -- and so
	 answered 0.7853975 for `1.0 arcTan' where the answer is
	 0.7853981633974483."
	<primitive: 57>
	| theta term y eps i |
	self = 1.0 ifTrue: [^Fourthpi].
	self = -1.0 ifTrue: [^Fourthpi negated].
	self * self > 1.0
		ifTrue: [
			theta := Halfpi.
			y := -1.0 / (self * self).
			term := -1.0 / self abs]
		ifFalse: [
			theta := 0.0.
			y := 0.0 - (self * self).
			term := self abs].
	i := 1.
	eps := 1.0e-4.
	[term abs > eps] whileTrue: [
		theta := theta + term.
		term := term * y * i asFloat / (i + 2) asFloat.
		i := i + 2].
	^self sign asFloat * theta
]

{ #category : '*Kernel-Protocol' }
Float >> arcSin [
	"The angle in radians whose sine I am.  Primitive 226, ours.

	 The primitive declines a receiver outside -1.0 to 1.0, and the fallback
	 -- 1983's, which is arcTan of self / (1 - self squared) sqrt -- raises
	 for it exactly as before.  That identity is also why this is a
	 primitive: it is exact in the middle of the domain and loses six digits
	 near the ends, where 0.99999999 arcSin came out 1.570654905438225 for
	 1.5706549054381862."
	<primitive: 226>
	self abs > 1.0 ifTrue: [^self error: 'Value out of range'].
	self abs = 1.0 ifTrue: [^self > 0.0 ifTrue: [Halfpi] ifFalse: [Halfpi negated]].
	^(self / (1 - (self * self)) sqrt) arcTan
]

{ #category : '*Kernel-Protocol' }
Float >> arcCos [
	"The angle in radians whose cosine I am.  Primitive 227, ours.

	 1983's `Halfpi - self arcSin' is an ulp out at 0.5 -- 1.0471975511965976
	 for 1.0471975511965979 -- and stays the fallback."
	<primitive: 227>
	^Halfpi - self arcSin
]

{ #category : '*Kernel-Protocol' }
Float >> hash [
	"A hash that agrees with = across the numeric tower.

	 The rule a hash has to keep is that equal objects hash equally, and
	 1983's Float hash -- the high bits of the representation -- kept it
	 only among Floats.  `1 = 1.0' is true and `1 hash = 1.0 hash' was
	 false, so `(Set with: 1) includes: 1.0' answered false for a number
	 the Set contains, and a Dictionary keyed by numbers whose class the
	 caller does not control could not be looked up in at all.

	 A Float with no fractional part hashes as the INTEGER it equals, which
	 is what makes 1 and 1.0 agree, and 2^70 and its Float agree with them.
	 One with a fractional part keeps the 1983 hash, and Fraction>>hash is
	 defined as this one applied to asFloat, so `(1/2) hash = 0.5 hash' --
	 they are equal and now they hash equally.

	 +0.0 and -0.0 are equal and their representations differ, which the
	 integral arm settles: both truncate to 0.

	 WHAT WAS STILL NOT FIXED when this was first written, and is now.
	 Comparing an Integer with a Float used to coerce the Integer, so
	 `(2 raisedTo: 70) + 1 = (2 raisedTo: 70) asFloat' was TRUE -- the
	 Integer rounded to the same double -- while the two hashed
	 differently, because one hashed as itself and the other as 2^70.
	 Making those agree meant making = compare EXACTLY rather than by
	 coercion, a change to Number>>retry:coercing: and to what the Blue
	 Book says arithmetic between representations means; it was named here
	 rather than made here because it is a decision about the numeric tower
	 and not about hashing.  Bugs3 B36 made it: a relational selector
	 between a Float and an Integer or Fraction is now decided on the
	 Float's exact value (see Number>>compare:exactlyWith:), so a Float is
	 equal to an Integer only when it IS that integer, and the integral arm
	 above is then the whole of what agreement needs.

	 The arm for a Float WITH a fractional part is Bugs3 B33's.  1983's
	 `(self basicAt: 1) bitAnd: 16383' read the first sixteen-bit word of
	 the representation -- the sign, the eleven exponent bits and the top
	 four bits of the mantissa -- so every Float between 0.5 and 1.0 hashed
	 to one of sixteen values, and a Set of twenty thousand Floats in (0, 1)
	 took sixty-four seconds to build where the same twenty thousand
	 Integers took a tenth of one.  JSON numbers with a decimal point are
	 Floats, so a service keying a Dictionary by them was quadratic.  All
	 four words are read now: the low thirty-two bits, where nearby Floats
	 differ most, are scrambled by an odd constant and shifted so that every
	 one of them reaches the bits a bucket is chosen by, and the high
	 thirty-two -- sign, exponent, top mantissa -- are folded over that.
	 The multiplier is thirty bits so that the product of a thirty-two bit
	 word and it stays inside a SmallInteger, which is what keeps this a
	 handful of arithmetic bytecodes rather than LargeInteger sends.  The
	 answer is masked to thirty-two bits, the width every other hash in the
	 library answers, and Set>>findElementOrNil: does the final mixing
	 before it picks a bucket.

	 A NaN or an infinity has no integer and no useful bits; they answer
	 zero and collide, which is what a hash may always do."
	| low |
	self isFinite ifFalse: [^0].
	self fractionPart = 0.0 ifTrue: [^self truncated hash].
	low := ((self basicAt: 3) bitShift: 16) + (self basicAt: 4).
	^((low * 16r2545F491 bitShift: -16)
		bitXor: (((self basicAt: 1) bitShift: 16) + (self basicAt: 2)))
			bitAnd: 16rFFFFFFFF
]

{ #category : '*Kernel-Protocol' }
Float >> rounded [
	"The integer nearest me, halves rounding away from zero.

	 1983's is `(self + 0.5) truncated', and the addition ROUNDS before the
	 truncation gets to look (Bugs3 B38).  0.49999999999999994 is the
	 largest double below one half, and 0.49999999999999994 + 0.5 is
	 exactly 1.0 in double arithmetic, so it rounded to 1 while being less
	 than a half.  At the other end 4503599627370497.0 is an integer -- it
	 has no fractional part at all -- and 2^52 + 1 + 0.5 is not
	 representable, so the sum rounded to even and `rounded' answered
	 4503599627370498 for a number that was already whole.  Every
	 operation below is exact: truncated is, fractionPart is `self -
	 self truncated' computed by the primitive with no rounding, and the
	 comparison against 0.5 loses nothing.

	 Halves go away from zero, which is what 1983 meant and what
	 Number>>rounded does for a Fraction: 0.5 rounded is 1 and -0.5
	 rounded is -1.  Number>>rounded is left alone for Fractions, because
	 `(self + (self sign / 2)) truncated' is exact arithmetic there and
	 already right.

	 A NaN or an infinity has no nearest integer; truncated says so."
	| truncated |
	truncated := self truncated.
	^self fractionPart abs >= 0.5
		ifTrue: [truncated + self sign]
		ifFalse: [truncated]
]

{ #category : '*Kernel-Protocol' }
Float >> negated [
	"Me with the other sign, the sign bit flipped: -0.0 for 0.0, and 0.0
	 for -0.0, as IEEE 754, C's unary minus and Pharo have it.

	 Number>>negated is `0 - self', and 0 - 0.0 is +0.0 under every
	 rounding mode but one, so `0.0 negated' answered 0.0 and a negated
	 zero was indistinguishable from the one it came from -- its reciprocal
	 the same infinity, its printString without the minus (Bugs08
	 KERNA-13).  Multiplying by -1.0 flips the sign bit of every Float, a
	 NaN stays a NaN and an infinity changes sign.  abs below still
	 answers 0.0 for either zero."
	^self * -1.0
]

{ #category : '*Kernel-Protocol' }
Float >> abs [
	"My magnitude, with the sign bit off.

	 Number>>abs is `self < 0 ifTrue: [self negated]', and -0.0 is not less
	 than zero, so `-0.0 abs' answered -0.0 (Bugs3 B41) -- a magnitude
	 that prints with a minus sign, and a value whose reciprocal is
	 negative infinity.  The equality test catches it, because -0.0 = 0.0
	 is true and the two zeros are the only Floats that are equal and
	 differ, and the answer for either is the positive one.  A NaN is
	 neither equal to zero nor below it and comes back unchanged, which is
	 what every abs of a NaN does."
	self = 0.0 ifTrue: [^0.0].
	^self < 0.0 ifTrue: [self negated] ifFalse: [self]
]

{ #category : '*Kernel-Protocol' }
Float >> asExactFraction [
	"The Integer or Fraction that is EXACTLY my value, not the nearest one.

	 A double is an integer of at most fifty-three bits times a power of
	 two and nothing else, so every finite Float has one: exponent answers
	 the e in `self = m * 2^e with 1 <= |m| < 2', scaling by 2^(52 - e)
	 makes the mantissa a whole number below 2^53 -- which fits a
	 SmallInteger, so truncated takes the primitive and is exact -- and the
	 power of two goes back as a shift or a denominator.  Nothing here
	 rounds.

	 This is what Number>>compare:exactlyWith: compares against (Bugs3
	 B36): the exact value, rather than the Integer rounded to a double.
	 1983's asFraction is a continued-fraction APPROXIMATION that stops at
	 a denominator of ten thousand, which is a different question -- it
	 answers 1/3 for 0.3333333333333333 -- and it stays as it is.

	 An infinity or a NaN has no value to answer, and says so."
	| exponent mantissa |
	self isFinite ifFalse: [
		^self error: (self isNaN
			ifTrue: ['a NaN has no exact value']
			ifFalse: ['an infinity has no exact value'])].
	self = 0.0 ifTrue: [^0].
	exponent := self exponent.
	mantissa := (self timesTwoPower: 52 - exponent) truncated.
	exponent >= 52 ifTrue: [^mantissa bitShift: exponent - 52].
	^(Fraction numerator: mantissa denominator: (1 bitShift: 52 - exponent))
		reduced
]

{ #category : '*Kernel-Protocol' }
Float >> asExactNumberAgainst: aNumber [
	"What I stand for in an exact comparison with aNumber, an Integer or a
	 Fraction: my exact value when I have one, nil when I am a NaN, and for
	 an infinity a number that is on my side of every number there is.

	 An infinity is not an Integer or a Fraction and has no exact value,
	 but the comparison can only ever see whether I am above or below the
	 other side, and for that it is enough to stand in a number of my sign
	 that is farther from zero than aNumber is: aNumber abs + 1.  Every
	 relational selector then answers exactly what it would for the
	 infinity itself -- greater than everything, equal to nothing -- and
	 the six selectors need no six-way case.  See Number>>compare:
	 exactlyWith:, which is the only sender."
	self isNaN ifTrue: [^nil].
	self isFinite ifTrue: [^self asExactFraction].
	^self > 0.0
		ifTrue: [aNumber abs + 1]
		ifFalse: [(aNumber abs + 1) negated]
]

{ #category : '*Kernel-Protocol' }
Float >> log [
	"My base-ten logarithm, through the machine's own log10.

	 1983 derives it: `self ln / 10.0 ln', two correctly rounded numbers
	 whose quotient is not, so `1000.0 log' answered 2.9999999999999996 and
	 `1000 log' with it (Bugs3 B39) -- a wrong answer in the one place a
	 base-ten logarithm is asked for, which is to count digits.  Primitive
	 231 is this system's own number, beside cos, tan, arcSin and arcCos,
	 which are primitives for the same reason.  The fallback is 1983's
	 derivation, for a receiver the primitive somehow declines; a
	 non-positive one raises in ln exactly as it always did."
	<primitive: 233>
	^self ln / 10.0 ln
]

{ #category : '*Kernel-Protocol' }
Float >> isFloat [
	^true
]

{ #category : '*Kernel-Protocol' }
Float >> raisedTo: aNumber [
	"Me raised to that power, through the machine's own pow.

	 1983's Number>>raisedTo: sends `(aNumber * self ln) exp' for a
	 non-integer exponent -- two transcendental functions where one would
	 do -- so `10 raisedTo: 2.0' answered 100.00000000000004 and
	 `2 raisedTo: 0.5' was not equal to `2 sqrt'.  Both are exact now.

	 An integer exponent goes to pow too.  It went to raisedToInteger:,
	 repeated squaring, which is exact for an Integer or a Fraction (whose
	 raisedTo: is Number's, and still does) and is not for me: every
	 squaring and product rounds, and a negative exponent takes the
	 reciprocal of the positive power, which is already an infinity when
	 the answer is under 2^-1024.  So `2.0 raisedTo: -1074' and `10.0
	 raisedTo: -310' answered 0.0 for numbers a Float holds, `10.0
	 raisedTo: 308' was 1.0000000000000006e308, 522 of the 632 powers of
	 ten missed their literals, and `x raisedTo: n' and `x raisedTo: n
	 asFloat' were two Floats (Bugs10 KERNA-21).  pow is correctly rounded
	 where those are exact, and the two exponents now give one answer.

	 raisedToInteger: keeps what pow cannot do as well.  A 0 exponent
	 answers 1983's Integer 1.  An exponent past 2^53 has no exact Float,
	 and asFloat could lose the parity that decides the sign of a negative
	 receiver's power.  A zero receiver with a negative exponent raises
	 ZeroDivide as it did, where the primitive declines and the fallback
	 would take a logarithm of zero; and a NaN or an infinity is left to
	 the arithmetic it always had, since pow of a NaN is a NaN, which the
	 primitive declines as no real answer.

	 The primitive declines a negative receiver with a fractional exponent,
	 where there is no real answer, and 0 raised to a negative power; the
	 body below is then 1983's, unchanged, and raises what it always did."
	aNumber isInteger ifTrue: [
		(aNumber = 0
		 or: [self isFinite not
		 or: [self = 0.0
		 or: [aNumber abs > 9007199254740992]]])
			ifTrue: [^self raisedToInteger: aNumber].
		^self primRaisedTo: aNumber asFloat].
	^self primRaisedTo: aNumber asFloat
]

{ #category : '*Kernel-Protocol' }
Float >> primRaisedTo: aFloat [
	"pow, with 1983's logarithms as the fallback when it declines."
	<primitive: 229>
	aFloat = 0 ifTrue: [^1].
	aFloat = 1 ifTrue: [^self].
	^(aFloat * self ln) exp
]

{ #category : '*Kernel-Protocol' }
Float >> storeOn: aStream [
	"A form the compiler reads back as me -- which, for an infinity or a
	 NaN, printString is not.

	 Number>>storeOn: prints, and primitive 255 prints an infinity as `inf'
	 and a NaN as `nan', which are fine to look at and are not literals:
	 read back, each is an undeclared variable, so `Compiler evaluate:
	 (1.0e308 * 10) storeString' answered nil and left `inf' in Undeclared
	 for the life of the image.  Bugs3 B32.  The three are stored as the
	 expressions that make them, which Float class>>infinity and nan
	 answer; printString keeps its spelling, because printing is for
	 looking at and this is for reading back.  Every finite Float prints
	 as a literal already (see printOn:) and is stored as it prints."
	self isNaN ifTrue: [^aStream nextPutAll: 'Float nan'].
	self isFinite ifFalse:
		[^aStream nextPutAll: (self > 0
			ifTrue: ['Float infinity']
			ifFalse: ['Float infinity negated'])].
	self printOn: aStream
]

{ #category : '*Kernel-Protocol' }
Float >> isLiteral [
	"Whether I can be written into source as I print.

	 1983 answers true for every Float, and Array>>storeOn: believes it:
	 an Array whose elements are all literals is stored as `#( ... )' with
	 each element PRINTED inside, so `(Array with: Float infinity)
	 storeString' was `#(inf )', which reads as an Array holding the
	 Symbol #inf.  An infinity and a NaN have no literal spelling -- see
	 storeOn: -- so they answer false here, and the Array falls back to the
	 general form, which stores each element with storeOn:.  Bugs3 B32."
	^self isFinite
]

{ #category : '*Kernel-Protocol' }
Float >> floorLog: radix [
	"The floor of my logarithm in that base.

	 1983's body is a binary recursion -- answer 0 below the radix, 1 below
	 its square, otherwise recurse on the radix SQUARED and correct -- and
	 it has no termination condition other than the receiver eventually
	 being smaller than the growing radix.  An infinity is smaller than
	 nothing, so `Float infinity floorLog: 10' squared an Integer radix
	 for ever: 10, 100, 10^4, 10^8, and by the thirtieth level a multiply
	 of a number with a billion bits.  The worker never returned, and with
	 `-workers 1' nothing else in the image ran again (Bugs4 NUMBERS-1).
	 A NaN did the same, because a NaN is not less than anything either.

	 There is no integer that is the floor of the logarithm of an infinity
	 or of a NaN, so both are refused by name.  The same runaway is
	 reachable from the other side: a radix of 1 recurses on 1 for ever
	 (1 squared is 1), a radix of 0 on 0, and a negative radix squares to
	 a positive one and quietly answers the logarithm in a DIFFERENT base
	 -- `1000 floorLog: -2' answered 9, which is the logarithm base 4.
	 Those raised RecursionDepthExceeded rather than hanging, which is
	 less bad and still not an answer, so a base that cannot have a
	 logarithm is refused here too.  `radix > 1' is what does it, and it
	 refuses a NaN radix as well, since a NaN is not greater than one.

	 Every other receiver is answered exactly, through the Integer or
	 Fraction it stands for.  1983's first line is `self < radix ifTrue:
	 [^0]', which is right from one up to the radix and wrong below it:
	 `0.001 floorLog: 10' answered 0 for -3, and so did `1.0e-300' and
	 every other positive number under one (Bugs5 KERN-12).  The floor of
	 a negative logarithm is minus the CEILING of the reciprocal's, which
	 differs from minus its floor by one exactly when the reciprocal is
	 not a power of the radix, and that is a question only exact
	 arithmetic answers -- 1/0.001 is not 1000 in a double.  That fix kept
	 1983's recursion for receivers from one up, and it is wrong there
	 too, by the same ulp: every level divides in doubles, and the
	 quotient rounds across a power of the base whenever the receiver is
	 within a rounding of one.  The double written 1.0e23 is
	 99999999999999991611392, below 10^23, so its floorLog is 22; the
	 recursion answered 23, and 103 of the 632 doubles from 1e-323 to
	 1e308 were off by one with the radix 10, 136 with the radix 10.0,
	 whose powers round as well (Bugs6 KERNA-1).  The same number answered
	 three things depending on whether it was a Float, a Fraction or an
	 Integer.  asExactFraction is exact, Integer>>floorLog: and
	 Fraction>>floorLog: correct their estimates against exact powers of
	 the base, and a subnormal, whose reciprocal is an infinity, is a
	 Fraction like any other; so one answer, the exact one, whatever the
	 class.  An infinite base is refused with the rest: no exact power of
	 it exists to compare against.

	 A receiver of zero or less is refused.  1983's line answered 0 for it,
	 which its comment excuses with `self assumed positive'; there is no
	 logarithm of zero or of a negative number, and a 0 there was a wrong
	 answer that looked like a right one.  Integer>>floorLog: and
	 Fraction>>floorLog: send such a receiver here, so all three agree."
	self isFinite ifFalse: [
		^self error: (self isNaN
			ifTrue: ['a NaN has no floorLog:']
			ifFalse: ['an infinity has no floorLog:'])].
	(radix isNumber and: [radix > 1 and: [radix isFloat not or: [radix isFinite]]])
		ifFalse: [^self error: 'floorLog: needs a finite base greater than one, not ' , radix printString].
	self > 0.0 ifFalse: [
		^self error: 'floorLog: needs a positive receiver, not ' , self printString].
	^self asExactFraction floorLog: radix
]

{ #category : '*Kernel-Protocol' }
Float >> isZero [
	"Whether I am zero.  Negative zero is zero; a NaN is not.

	 Number>>isZero would send `= 0', which coerces an Integer against a
	 Float through the exact-comparison machinery of Number>>compare:
	 exactlyWith:.  That answers the same thing and does it the long way
	 round for the one comparison a double can make by itself."
	^self = 0.0
]

{ #category : '*Kernel-Protocol' }
Float >> <= aNumber [
	"Compare the receiver with the argument and return true if the receiver
	 is less than or equal to the argument.  Otherwise return false.  Fail
	 if the argument is not a Float -- and then retry with THIS selector.

	 1983 fell back to `super <= aNumber', which is Magnitude's `(self >
	 aNumber) not', and the not turned the false a NaN earns from every
	 comparison into true: `Float nan <= 2' was true while `Float nan <=
	 2.0' was false, and `Float nan between: 1 and: 0' was true (Bugs6
	 KERNA-5).  Retried with #<= itself, compare:exactlyWith: sees the
	 selector and answers false for a NaN, as it does for < and >."

	<primitive: 45>
	^self retry: #<= coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Float >> >= aNumber [
	"Compare the receiver with the argument and return true if the receiver
	 is greater than or equal to the argument.  Otherwise return false.
	 Fail if the argument is not a Float -- and then retry with this
	 selector, for the reason <= gives."

	<primitive: 46>
	^self retry: #>= coercing: aNumber
]

{ #category : '*Kernel-Protocol' }
Float >> exactRemainderOf: aSelector by: aNumber ifNot: aBlock [
	"rem: or \\ (aSelector) of me by aNumber, a number that is not a
	 Float and that no Float can stand for: worked out exactly, from my
	 exact value, and only the answer made a Float.  aBlock's value for
	 every other argument, which is all the ordinary ones.

	 rem: and \\ make a non-Float argument a Float first, as the rest of
	 Float's arithmetic does, and an Integer past the largest double
	 becomes an infinity: `5.0 \\ (10 raisedTo: 400)' and `5.0 rem: (10
	 raisedTo: 400)' were NaN, where the remainder is 5.0 exactly and `5
	 \\ (10 raisedTo: 400)' is 5 (Bugs08 KERNA-13).  A Fraction below the
	 smallest double became 0.0 and the same remainders were a ZeroDivide,
	 for a divisor that is not zero.  Both are decided in exact arithmetic
	 here instead; a double is a Fraction with a power-of-two denominator
	 (asExactFraction), so nothing is rounded until the answer, and the
	 answer rounds as any Float does -- `-5.0 \\ (10 raisedTo: 400)' is
	 10^400 - 5, which is an infinity as a double, as the divisor itself
	 is.  An infinite or NaN receiver keeps the 1983 arithmetic."
	| float |
	(self isFinite and: [aNumber isNumber and: [aNumber ~= 0]])
		ifFalse: [^aBlock value].
	float := aNumber asFloat.
	(float isFinite and: [float ~= 0.0]) ifTrue: [^aBlock value].
	^(self asExactFraction perform: aSelector with: aNumber) asFloat
]

{ #category : '*Kernel-Protocol' }
Float >> // aNumber [
	"My quotient by aNumber, floored, as an Integer: Number>>//'s
	 `(self / aNumber) floor', except by a number that is not a Float and
	 that no finite non-zero Float can stand for -- an Integer past the
	 largest double, a Fraction below the smallest.  The division made
	 such a divisor a Float first, an infinity or 0.0, so `-5.0 // (10
	 raisedTo: 400)' was 0 where the floor of a small negative quotient is
	 -1, and `5.0 // (1 / (10 raisedTo: 400))' a ZeroDivide for a divisor
	 that is not zero (Bugs08 KERNA-24).  Those are worked out from my
	 exact value instead, as exactRemainderOf:by:ifNot: does for rem: and
	 \\; the answer is an Integer, so nothing is rounded.  An infinite or
	 NaN receiver keeps Number>>//, which refuses to truncate it.

	 And a quotient too small for a double is floored as what it is, not
	 as the zero it rounds to (Bugs11 KERNA-3).  When I am not zero and
	 aNumber is finite and of the other sign, the exact quotient is
	 negative; if the double quotient rounded to -0.0 its floor said 0,
	 where the floor of a negative number above -1 is -1 -- and \\, exact
	 since Bugs07 KERNA-8, moves the remainder by one aNumber for exactly
	 that case, so `5.0e-324 // -2' was 0 beside `5.0e-324 \\ -2' -2.0,
	 and `(a // b) * b + (a \\ b)' missed a by the whole divisor (964 of
	 2,000 such pairs).  Integers, Fractions and a Float by a huge
	 LargeInteger (the exact path above) answer -1 for the same quotient,
	 and so does Python.  A floor of 0 with the signs different can only
	 be that: a negative double quotient that is not -0.0 floors to -1 or
	 less."
	| float q |
	(aNumber isFloat not
		and: [self isFinite
		and: [aNumber isNumber
		and: [aNumber ~= 0]]]) ifTrue: [
			float := aNumber asFloat.
			(float isFinite and: [float ~= 0.0])
				ifFalse: [^self asExactFraction // aNumber]].
	q := super // aNumber.
	(q = 0
		and: [self ~= 0.0
		and: [(self < 0.0) ~= (aNumber < 0)
		and: [aNumber isFloat not or: [aNumber isFinite]]]])
			ifTrue: [^-1].
	^q
]

{ #category : '*Kernel-Protocol' }
Float >> rem: aNumber [
	"The remainder of dividing me by aNumber with the quotient truncated
	 towards zero, carrying my sign -- EXACTLY, as C's fmod computes it.

	 Number>>rem: is `self - ((self quo: aNumber) * aNumber)': the
	 quotient is rounded to a double before it is truncated, multiplied
	 back with a second rounding, and subtracted.  Once the quotient passes
	 2^53 what is left is rounding error, usually 0.0: `1.0e20 rem: 3' was
	 0.0, although 1.0e20 is exactly 10^20 and 10^20 leaves 1; and below
	 2^53 the formula is often an ulp out, or a whole divisor out at the
	 quotient's boundary -- `1.0 \\ 0.1' was 0.0 where the remainder of
	 those two doubles is 0.09999999999999995 (Bugs07 KERNA-8).

	 The remainder of two doubles is itself a double -- it is smaller than
	 the divisor and a multiple of the smaller one's last place -- so it can
	 be had with no rounding at all, in Integers.  A double is a mantissa
	 below 2^53 times a power of two (asExactFraction says how), so with mx
	 and my the two mantissas and k the difference of the exponents, the
	 answer is `(mx * 2^k) \\ my' scaled back by the divisor's power of
	 two.  That product is as long as the quotient, two thousand bits for
	 the widest pair there is, and a LargeInteger division of it costs a
	 third of a millisecond at 2^65; so it is never made.  The remainder is
	 carried instead, a few bits of the shift at a time -- `r := (r
	 bitShift: s) \\ my' -- nine bits a step, because r is below my and
	 so below 2^53, and 2^62 is this build's SmallInteger limit: `1.0e20
	 \\ 3' is eight steps of SmallInteger arithmetic.  The nine is speed,
	 not correctness; on a narrower build the steps promote to
	 LargeInteger and answer the same.

	 A divisor larger than me in magnitude leaves me.  An argument that is
	 not a Float is made one, as every other Float arithmetic does
	 (Number>>retry:coercing:) -- unless it cannot be: see
	 exactRemainderOf:by:ifNot:.  A zero, an infinity or a NaN on either side
	 keeps the 1983 arithmetic, its answers and its errors.  An exact
	 multiple leaves 0.0 whatever my sign, as that arithmetic answered."
	| ex ey my r k |
	aNumber isFloat ifFalse: [
		^self exactRemainderOf: #rem: by: aNumber ifNot: [
			self retry: #rem: coercing: aNumber]].
	(self isFinite and: [aNumber isFinite and: [self ~= 0.0 and: [aNumber ~= 0.0]]])
		ifFalse: [^super rem: aNumber].
	ex := self exponent.
	ey := aNumber exponent.
	ex < ey ifTrue: [^self].
	my := (aNumber abs timesTwoPower: 52 - ey) truncated.
	r := (self abs timesTwoPower: 52 - ex) truncated \\ my.
	k := ex - ey.
	[k > 0] whileTrue: [ | s |
		s := k min: 9.
		r := (r bitShift: s) \\ my.
		k := k - s].
	r = 0 ifTrue: [^0.0].
	r := r asFloat timesTwoPower: ey - 52.
	^self < 0.0 ifTrue: [r negated] ifFalse: [r]
]

{ #category : '*Kernel-Protocol' }
Float >> \\ aNumber [
	"The remainder of dividing me by aNumber with the quotient floored,
	 carrying aNumber's sign: the exact remainder rem: computes, moved
	 into aNumber's direction by one aNumber when the signs differ.

	 That last addition rounds when the sum is not a double -- a tiny
	 negative remainder plus a large divisor -- and can then come to the
	 divisor itself, which is what C, Python and IEEE's floored remainder
	 all answer for it.  Everything else about it is rem:'s, so see there
	 for why this is not Number>>\\ (Bugs07 KERNA-8)."
	| r |
	aNumber isFloat ifFalse: [
		^self exactRemainderOf: #\\ by: aNumber ifNot: [
			self retry: #\\ coercing: aNumber]].
	(self isFinite and: [aNumber isFinite and: [aNumber ~= 0.0]])
		ifFalse: [^super \\ aNumber].
	r := self rem: aNumber.
	(r ~= 0.0 and: [(r < 0.0) ~= (aNumber < 0.0)]) ifTrue: [^r + aNumber].
	^r
]

{ #category : '*Kernel-Protocol' }
Float >> asFraction [
	"A Fraction near me, by continued fractions: 1983's, with one guard.

	 The method takes the reciprocal of my fractional part, and for a
	 subnormal under 2^-1024 that is an infinity, whose truncated raised
	 `an infinity has no truncated value' for a finite receiver: `5.0e-324
	 asFraction', `1.0e-310 asFraction', and with them `(1/3) coerce:
	 1.0e-310', since Fraction>>coerce: is asFraction (Bugs10 KERNA-21).
	 Such a receiver has no continued fraction this method can take, and
	 its answer is the exact Fraction it is, as Pharo's.  Every other
	 receiver gets 1983's answer, digit for digit; see asExactFraction for
	 why the approximation stays."
	| num1 denom1 num2 denom2 int frac newD temp |
	num1 := self truncated.
	denom1 := 1.
	num2 := 1.
	denom2 := 0.
	int := num1.
	frac := self fractionPart.
	[frac = 0] whileFalse: [
		newD := 1.0 / frac.
		newD isFinite ifFalse: [^self asExactFraction].
		int := newD truncated.
		frac := newD fractionPart.
		temp := num2.
		num2 := num1.
		num1 := num1 * int + temp.
		temp := denom2.
		denom2 := denom1.
		denom1 := int * denom1 + temp.
		10000.0 < denom1 ifTrue: [
			num2 = 0.0 ifTrue: [^Fraction numerator: num1 denominator: denom1].
			^Fraction numerator: num2 denominator: denom2]].
	denom1 = 1
		ifTrue: [^num1]
		ifFalse: [^Fraction numerator: num1 denominator: denom1]
]
