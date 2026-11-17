"
Point>>hash, so that points along a line spread across a table.

1983's is `(x hash bitShift: 2) bitXor: y hash'.  For `i @ i' that is 4i
xor i, which is distinct enough; for `i @ 0' it is 4i, every value a
multiple of four, so a Set whose capacity is a power of two -- which
1983's Set always is -- uses a quarter of its slots and probes through the
rest.  And Rectangle>>hash was built on it, xor-ing an origin and a corner
that move together, so five thousand rectangles of the shape
`i @ i corner: (i + 5) @ (i + 7)' hashed to 58 values and took thirty-nine
seconds to put in a Set (Bugs3 B33).

Multiply-and-add rather than shift-and-xor: x's hash times an odd
constant plus y's, masked to thirty-two bits.  The odd multiplier keeps
every bit of x alive in the sum, the addition of y keeps x and y from
cancelling when they are equal, and the mask keeps the answer the width of
every other hash in the library.  Each coordinate's hash is masked to
thirty-two bits first, because a hash may be negative (`-5 hash' is -5) and
because a SmallInteger's hash is itself and may be sixty-two bits wide.
Coordinates that are Floats get Float>>hash, which agrees with the Integer
hash for an integral Float, so `1 @ 2' and `1.0 @ 2.0' -- which are equal --
hash the same.

Point>>theta is also here, for an unrelated reason: 1983 answers a printed
five-digit constant on the two axes and a full precision arcTan everywhere
else.  Its own comment carries that story.  So are dotProduct: and
pointNearestLine:to:, two pieces of 1983 geometry that answered the wrong
number (Bugs08 GUI-13); their comments say how.
"
Extension { #name : 'Point' }

{ #category : '*Graphics-Fixes' }
Point >> hash [
	"See the comment above."
	^((x hash bitAnd: 16rFFFFFFFF) * 1664525 + (y hash bitAnd: 16rFFFFFFFF))
		bitAnd: 16rFFFFFFFF
]

{ #category : '*Graphics-Fixes' }
Point >> dotProduct: aPoint [
	"Answer the dot product of the receiver and aPoint: the coordinates
	 multiplied pairwise and the two products summed.

	 1983's summed the ABSOLUTE products, `temp x abs + temp y abs', which
	 throws away the one thing a dot product is for: its sign.  It is zero
	 exactly when the two vectors are perpendicular and negative when they
	 point apart, so `(3@4) dotProduct: (4@-3)' is 0 and `(1@0) dotProduct:
	 (-1@0)' is -1 -- where 1983 answered 24 and 1 (Bugs08 GUI-13).  This is
	 the definition every geometry text and Pharo's Point>>dotProduct: use,
	 and so what code ported from Pharo expects.  The image's own two
	 senders are unchanged by it: Point>>r dots a point with itself (a sum
	 of squares, never negative), and Form's spread loop dots an extent,
	 which is never negative, with 1@0 or 0@1."
	^(x * aPoint x) + (y * aPoint y)
]

{ #category : '*Graphics-Fixes' }
Point >> pointNearestLine: point1 to: point2 [
	"Answer the closest integer point to the receiver on the line through
	 point1 and point2, moving the receiver along the line's minor axis:
	 straight up or down onto a line more horizontal than not, straight
	 across onto one more vertical.

	 1983's normalized the receiver to `relPoint', the offset from point1,
	 and used it on the vertical branch, but the horizontal branch
	 multiplied the receiver's absolute `x' by the slope, so its answer was
	 off by `point1 x * delta y // delta x' whenever the line did not start
	 at x = 0: `(30@20) pointNearestLine: 10@10 to: 110@60', a point ON
	 that line, answered 30@25 (Bugs08 GUI-13).  Both branches use the
	 offset now, and 30@20 is answered."

	| relPoint delta |
	delta := point2 - point1.
	relPoint := self - point1.
	delta x = 0 ifTrue: [^point1 x @ y].
	delta y = 0 ifTrue: [^x @ point1 y].
	^delta x abs > delta y abs
		ifTrue: [x @ (point1 y + (relPoint x * delta y // delta x))]
		ifFalse: [(point1 x + (relPoint y * delta x // delta y)) @ y]
]

{ #category : '*Graphics-Fixes' }
Point >> theta [
	"Answer the angle the receiver makes with the origin, in radians.
	 Right is 0, down is pi/2.

	 1983's version answers `arcTan' off the axes and a five-digit decimal
	 literal on them: `1.5708' for a point straight down and `4.71239' for
	 one straight up, with the exact values written beside them in comments
	 as `90.0 degreesToRadians' and `270.0 degreesToRadians'.  Those
	 literals are what an Alto's printed table gave, and on a machine with
	 doubles they are simply wrong: `(0@1) theta' came back 3.67e-6 short of
	 pi/2, while `(1@1) theta' is correct to the last bit.  So the answer
	 was accurate everywhere except the two directions a person is most
	 likely to ask about, and `(0@1) theta * 2 = (0@1) theta + (0@1) theta'
	 held while `(0@1) theta = ((0@1) theta cos arcCos)' did not.

	 Same branches, same answers to five digits, the constants computed
	 instead of quoted.  Nothing that rounds an angle to a pixel can see the
	 difference; anything that compares one to a computed right angle now
	 can.  `(0@0) theta' still answers pi/2, which is 1983's reading of an
	 angle that has none -- a point at the origin makes no angle, and there
	 is no better answer to invent for it here."

	| tan theta |
	x = 0 ifTrue: [
		^y >= 0
			ifTrue: [Float pi / 2]
			ifFalse: [Float pi * 3 / 2]].
	tan := y asFloat / x asFloat.
	theta := tan arcTan.
	x >= 0 ifFalse: [^Float pi + theta].
	^y >= 0
		ifTrue: [theta]
		ifFalse: [Float pi * 2 + theta]
]
