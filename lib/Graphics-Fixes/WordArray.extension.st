"
WordArray's ceiling is every collection's, not the Alto's, and its count
of on bits counts every bit of a word rather than the lowest one over and
over (Bugs08 GUI-14).
"
Extension { #name : 'WordArray' }

{ #category : '*Graphics-Fixes' }
WordArray class >> maxSize [
	"The largest number of words one of my instances may hold: what every
	 collection answers (Collection>>maxSize), not the 64,640 of a machine
	 that no longer exists.  Form>>extent: was the one sender, and it
	 clamped every big Form's bitmap to a size the Form could not use
	 (Bugs6 GUI-5); it no longer asks."
	^self new maxSize
]

{ #category : '*Graphics-Fixes' }
WordArray >> countBits [
	"Answer the number of on bits (1's) in me.

	 1983's set `bitMask _ 1' for each word and then tested `word bitAnd:
	 bitMask' `word highBit' times without ever shifting the mask, so it
	 counted bit 0 -- a Form's sixteenth pixel of the word -- highBit times
	 and nothing else: 2, 16r80 and 16rAAAA counted 0 and 16r5555 counted
	 15; only an all-black word came out right.  Form>>isAllWhite trusts a
	 count of 0, so a Form whose ink missed every sixteenth column was
	 white, and Form>>shapeFill:interiorPoint:, which asks isAllWhite
	 whether ten smears changed anything, stopped with most of the region
	 unfilled -- a 200x40 box filled 1,938 of its 7,524 interior pixels
	 (Bugs08 GUI-14).

	 Each word is counted by clearing its lowest set bit until none is
	 left, which goes round once per on bit, so the mostly white Forms
	 isAllWhite is asked about cost a test per word."

	| count |
	count := 0.
	self do: [:word | | rest |
		rest := word.
		[rest = 0] whileFalse: [
			count := count + 1.
			rest := rest bitAnd: rest - 1]].
	^count
]
