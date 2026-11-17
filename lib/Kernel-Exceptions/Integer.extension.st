"
Dividing a LargeInteger by zero signals ZeroDivide.

Integer>>// is where every integer division by zero ends up that the
SmallInteger primitives do not catch -- which is every receiver past 2^62 --
and \\ is built on it, so both were raising a plain Error where a
SmallInteger receiver raised ZeroDivide:

	[(2 raisedTo: 70) // 0] on: ZeroDivide do: [:e | 'caught']
	    ERR Error: division by 0

The message was already the right one; it had been copied from the fixed
SmallInteger method.  It was the class that was wrong, and the class is the
part a handler can name.  Integer>>/ needs nothing: it reaches the divide
through quo:, which SmallInteger already guards, and a LargeInteger
numerator over a zero denominator goes to Fraction>>reduced.

The body is Xerox's, unchanged but for the first two lines.

The second is the Float argument, which makes me a Float as \\ and rem:
do since Bugs07 KERNA-8, so that the answer is Number>>//'s floor of the
Float quotient -- what a Float receiver of the same value answers and what
the manual describes.  Xerox's body truncates with quo: and asks whether
the truncation dropped anything by multiplying back, `q * aNumber ~= self'.
With a Float argument quo: has already rounded me to a double, so q is the
quotient of the ROUNDED receiver and `q * aNumber' a Float; and since Bugs3
B36 decides `~=' between an Integer and a Float exactly, an Integer that is
not a double never equals it.  So `(10 raisedTo: 30) // -1.0' answered one
less than the floor of the quotient, `9007199254740993 // -1.0' differed
from `9007199254740993 asFloat // -1.0', and `x // y' no longer agreed with
`x \\ y' (Bugs08 KERNA-1).
"
Extension { #name : 'Integer' }

{ #category : '*Kernel-Exceptions' }
Integer >> // aNumber [
	"Divide the receiver by the argument and return the result.
	 Round the result down towards negative infinity to make it a whole
	 integer."
	| q |
	aNumber = 0 ifTrue: [^ZeroDivide new signal: 'division by 0'].
	aNumber isFloat ifTrue: [^self retry: #// coercing: aNumber].
	self = 0 ifTrue: [^0].
	q := self quo: aNumber.
	(q negative
		ifTrue: [q * aNumber ~= self]
		ifFalse: [q = 0 and: [self negative ~= aNumber negative]])
		ifTrue: [^q - 1"Truncate towards minus infinity"]
		ifFalse: [^q]
]
