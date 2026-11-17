"
The binary readers answer nil at the end of the stream, as next does.

1983's nextNumber: and nextWord read bytes with `self next' and did
arithmetic on what came back, and past the end that is nil: `setToEnd;
nextNumber: 2' died with `a UndefinedObject is not a Number', and nextWord
answered false (Bugs6 FILES-10).  A reader that runs out of bytes answers
nil, which every caller can test and which next has always answered.

And the writer beside them takes any Integer that fits (Bugs08 FILES-8).
"
Extension { #name : 'ExternalStream' }

{ #category : '*Files-Fixes' }
ExternalStream >> nextNumber: n [
	"Answer the next n bytes as a positive Integer or
	 LargePositiveInteger, or nil when fewer than n are left."
	| s byte |
	n <= 2
		ifTrue: [
			s := 0.
			n timesRepeat: [
				byte := self next.
				byte isNil ifTrue: [^nil].
				s := s * 256 + byte].
			^s].
	s := LargePositiveInteger new: n.
	1 to: n do: [:i |
		byte := self next.
		byte isNil ifTrue: [^nil].
		s at: n + 1 - i put: byte].
	"reverse order of significance"
	^s truncated
]

{ #category : '*Files-Fixes' }
ExternalStream >> nextNumber: n put: v [
	"Append v, a non-negative Integer, as the next n bytes, most
	 significant first, padded in front with zeros.

	 1983's method wrote a one-byte value with nextPut:, a two-byte
	 SmallInteger with nextWordPut:, and anything longer by indexing it
	 with at:, which on the Alto meant a LargePositiveInteger.  Here a
	 SmallInteger holds 62 bits, and at: on one is `subscript is out of
	 bounds': every value from 65536 to 2^62 -- a length, an offset, a
	 time stamp -- was refused, after the zeros in front of it had been
	 written (Bugs08 FILES-8).  digitAt: answers a byte of any Integer, so
	 there is one case for every class; and the checks come first, so a
	 value refused writes nothing."
	| vlen |
	(v isKindOf: Integer) ifFalse: [^self error: 'not an integer'].
	v < 0 ifTrue: [^self error: 'number is negative'].
	vlen := v digitLength.
	n < vlen ifTrue: [^self error: 'number too big'].
	n - vlen timesRepeat: [self nextPut: 0].
	vlen to: 1 by: -1 do: [:i | self nextPut: (v digitAt: i)]
]

{ #category : '*Files-Fixes' }
ExternalStream >> nextSignedInteger [
	"Answer the next two bytes as a signed Integer, or nil when there are
	 not two -- what nextWord answers (Bugs08 FILES-8).  1983's answered
	 false at the end, which no caller can do arithmetic with and the
	 readers beside it no longer answer."
	| word |
	word := self nextWord.
	word isNil ifTrue: [^nil].
	^word >= 32768
		ifTrue: [word - 65536]
		ifFalse: [word]
]

{ #category : '*Files-Fixes' }
ExternalStream >> nextWord [
	"Answer the next two bytes from the receiver as an Integer, or nil
	 when there are not two."
	| high low |
	high := self next.
	high isNil ifTrue: [^nil].
	low := self next.
	low isNil ifTrue: [^nil].
	^(high asInteger bitShift: 8) + low asInteger
]
