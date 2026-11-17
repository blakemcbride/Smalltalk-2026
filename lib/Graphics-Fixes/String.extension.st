"
String>>oldRunEncoded, the run-length encoder Form>>storeOn: writes each
scan line with, held to the one-byte length its own format has.
"
Extension { #name : 'String' }

{ #category : '*Graphics-Fixes' }
String >> oldRunEncoded [
	"Answer a String with equal consecutive bytes encoded as <0> <count>
	 <val>.  Single zeroes are encoded as <0> <0>.  oldRunDecodeOn: reads
	 it back.

	 The count is one byte, so a run may be at most 255 long.  1983's loop
	 went on counting while `count < 255', `count' being the repeats after
	 the first byte, so it let a run reach 256 and then wrote `Character
	 value: 256', which is refused.  256 equal bytes are 128 equal words: a
	 white, black or grey scan line of any Form 2,033 pixels wide or wider,
	 so `Display storeOn:' -- the example in storeOn:'s own comment --
	 failed on every desktop that wide, and so did storeString of any wide
	 Form.  It also read `self at: 1' before asking whether there was one,
	 so the empty scan lines of a Form 0 pixels wide failed too (Bugs08
	 GUI-11).  A run stops at 255 here, and the next byte starts a new one,
	 which the decoder already reads; an empty String encodes as empty."

	| stream count previousByte byte |
	self isEmpty ifTrue: [^String new].
	stream := WriteStream on: (String new: self size).
	count := 0.
	previousByte := self at: 1.
	2 to: self size do: [:i |
		byte := self at: i.
		(byte = previousByte and: [count < 254])
			ifTrue: [count := count + 1]
			ifFalse: [
				count > 0
					ifTrue: [
						stream nextPut: (Character value: 0);
							nextPut: (Character value: count + 1);
							nextPut: previousByte.
						count := 0]
					ifFalse: [
						stream nextPut: previousByte.
						previousByte asInteger = 0
							ifTrue: [stream nextPut: previousByte]].
				previousByte := byte]].
	count > 0
		ifTrue: [
			stream nextPut: (Character value: 0);
				nextPut: (Character value: count + 1);
				nextPut: previousByte]
		ifFalse: [
			stream nextPut: previousByte.
			previousByte asInteger = 0 ifTrue: [stream nextPut: previousByte]].
	^stream contents
]
