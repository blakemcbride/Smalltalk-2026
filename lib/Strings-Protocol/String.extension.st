"
String protocol that forty years of use added and 1983 does not have.

Two notes.

substrings answers an OrderedCollection of Strings, and it never answers an
empty one for a run of separators -- 'a,,b' substrings: ',' is two pieces,
not three.  That is the behaviour every caller of a split actually wants,
and it is what Pharo does.

format: takes {1}-style positions rather than %1 or printf's %s, because a
position that names its argument survives being reordered by a translator
and a positional %s does not.
"
Extension { #name : 'String' }

{ #category : '*Strings-Protocol' }
String >> startsWith: aString [
	^self beginsWith: aString
]

{ #category : '*Strings-Protocol' }
String >> beginsWith: aString [
	aString size > self size ifTrue: [^false].
	aString size = 0 ifTrue: [^true].
	1 to: aString size do: [:i |
		(self at: i) = (aString at: i) ifFalse: [^false]].
	^true
]

{ #category : '*Strings-Protocol' }
String >> endsWith: aString [
	| offset |
	aString size > self size ifTrue: [^false].
	aString size = 0 ifTrue: [^true].
	offset := self size - aString size.
	1 to: aString size do: [:i |
		(self at: offset + i) = (aString at: i) ifFalse: [^false]].
	^true
]

{ #category : '*Strings-Protocol' }
String >> includesSubstring: aString [
	^(self indexOfSubstring: aString startingAt: 1) > 0
]

{ #category : '*Strings-Protocol' }
String >> indexOfSubstring: aString startingAt: start [
	"Where aString next appears at or after start, or 0.

	 IN C, AND THE SMALLTALK BELOW IS THE FALLBACK.  This was the plain
	 quadratic search, written for callers looking through a selector or a
	 line of text, where the constant matters more than the exponent -- and
	 its inner loop did not even stop at the first mismatch, so every
	 position cost the whole pattern whatever the bytes were.  Then
	 HttpRequest>>parseParts began looking through a stranger's body for a
	 stranger's boundary with it, before anything had been authenticated.
	 A 100 KB body and a 50-character boundary cost 2.4 seconds of a
	 worker; a 300 KB body and a 2,000-character boundary, both inside
	 every limit the server has, left the worker still scanning at the
	 sixty-second mark with no reply, and maxConnections of them pin every
	 worker (Bugs6 NET-1).

	 Primitive 220 walks the bytes in C -- to the next byte that could
	 begin a match, then the pattern against it -- so a mismatch costs one
	 comparison and a megabyte is milliseconds.  It fails, and this body
	 runs, for anything that is not a String or a Symbol on both sides, so
	 a subclass or a stranger argument still gets 1983's answer by 1983's
	 rules: `=' on the elements, one at a time.  The fallback stops at the
	 first mismatch too now, which is the other half of the finding.

	 The two agree on every input: an empty pattern is found at start, a
	 start past the last possible match is 0, and the first occurrence at
	 or after start is the one answered."
	<primitive: 220>
	| limit |
	aString size = 0 ifTrue: [^start].
	limit := self size - aString size + 1.
	"A start before the beginning means the beginning (Bugs6 KERNA-12)."
	(start max: 1) to: limit do: [:i |
		| j |
		j := 1.
		[j <= aString size and: [(self at: i + j - 1) = (aString at: j)]]
			whileTrue: [j := j + 1].
		j > aString size ifTrue: [^i]].
	^0
]

{ #category : '*Strings-Protocol' }
String >> substrings [
	"My words: the pieces between runs of separators -- space, tab,
	 carriage return, line feed and form feed, the five isSeparator
	 answers true for -- with no empty piece.

	 It was `substrings: ' '', the space alone, so a tab or a line end
	 stayed inside a word: `'a<TAB>b' substrings' was one piece and
	 `'aa<LF>' substrings' kept the line feed, while trimBoth and lines in
	 this file and Character>>isSeparator treat all five alike, and
	 Pharo's substrings splits on all of them (Bugs08 KERNA-13)."
	| pieces start |
	pieces := OrderedCollection new.
	start := nil.
	1 to: self size do: [:i |
		(self at: i) isSeparator
			ifTrue: [
				start isNil ifFalse: [
					pieces add: (self copyFrom: start to: i - 1).
					start := nil]]
			ifFalse: [start isNil ifTrue: [start := i]]].
	start isNil ifFalse: [pieces add: (self copyFrom: start to: self size)].
	^pieces
]

{ #category : '*Strings-Protocol' }
String >> substrings: separators [
	"Split on any of the separator characters.

	 A run of separators is one break, not several, so no piece is ever
	 empty -- which is what a caller splitting a line into words means,
	 and what makes 'a,,b' substrings: ',' answer two pieces."
	| pieces current |
	pieces := OrderedCollection new.
	current := WriteStream on: (String new: 16).
	self do: [:ch |
		(separators includes: ch)
			ifTrue: [
				current contents isEmpty ifFalse: [
					pieces add: current contents.
					current := WriteStream on: (String new: 16)]]
			ifFalse: [current nextPut: ch]].
	current contents isEmpty ifFalse: [pieces add: current contents].
	^pieces
]

{ #category : '*Strings-Protocol' }
String >> join: aCollection [
	"The receiver is the separator: ', ' join: #('a' 'b') is 'a, b'."
	^String streamContents: [:stream |
		aCollection
			do: [:each | stream << each]
			separatedBy: [stream << self]]
]

{ #category : '*Strings-Protocol' }
String >> trimLeft [
	| first |
	first := 1.
	[first <= self size and: [(self at: first) isSeparator]]
		whileTrue: [first := first + 1].
	^self copyFrom: first to: self size
]

{ #category : '*Strings-Protocol' }
String >> trimRight [
	| last |
	last := self size.
	[last >= 1 and: [(self at: last) isSeparator]]
		whileTrue: [last := last - 1].
	^self copyFrom: 1 to: last
]

{ #category : '*Strings-Protocol' }
String >> trimBoth [
	^self trimLeft trimRight
]

{ #category : '*Strings-Protocol' }
String >> trimmed [
	^self trimBoth
]

{ #category : '*Strings-Protocol' }
String >> format: aCollection [
	"Substitute {1}, {2} ... with the collection's elements.

	 Positions rather than printf's %s because a position survives being
	 reordered -- which is the whole reason a message ever gets formatted
	 rather than concatenated."
	| out i |
	out := WriteStream on: (String new: self size + 16).
	i := 1.
	[i <= self size] whileTrue: [
		| ch |
		ch := self at: i.
		(ch = ${ and: [i < self size])
			ifTrue: [
				| close digits |
				close := self indexOfSubstring: '}' startingAt: i.
				digits := close > 0
					ifTrue: [self copyFrom: i + 1 to: close - 1]
					ifFalse: [''].
				(close > 0 and: [digits notEmpty
					and: [digits allSatisfy: [:d | d isDigit]]])
					ifTrue: [
						out nextPutAll:
							(aCollection at: digits asNumber) displayString.
						i := close]
					ifFalse: [out nextPut: ch]]
			ifFalse: [out nextPut: ch].
		i := i + 1].
	^out contents
]

{ #category : '*Strings-Protocol' }
String >> asInteger [
	"The leading integer, or nil when there is not one.

	 nil rather than 0, because '0' and 'banana' are different answers and
	 a caller that cannot tell them apart has a bug waiting.

	 The digits are found first and converted together, by Integer
	 class>>valueOfDigits:radix:negated: -- the conversion Integer
	 readFrom: uses, in an Array of SmallInteger limbs (Bugs4 NUMBERS-3).
	 This folded them in one at a time, `value * 10 + digit', which is a
	 LargeInteger multiplication per digit once the number passes
	 SmallInteger: 1,000 digits took 0.55 s, 8,000 took 35, and a
	 Content-Length header of 8,000 nines held a server worker for all of
	 it before the length was compared with anything (Bugs07 NET-2 and
	 KERNA-1).  The limb conversion is still quadratic -- every
	 conversion here is, over a schoolbook multiply -- but forty times
	 cheaper: 8,000 digits in about a quarter of a second.  A caller
	 reading a stranger's numeral should still bound its digits before
	 asking, as HttpRequest and HttpBodyStream do."
	| text index start negative |
	text := self trimBoth.
	index := 1.
	negative := false.
	(index <= text size and: [(text at: index) = $-])
		ifTrue: [negative := true. index := index + 1].
	"An explicit plus is a sign too, and skipping it is not cosmetic:
	 Duration's ANSI format writes '+0:01:02:55', and a reader that answers
	 nil for the plus form makes every signed duration unparseable while
	 the negative one works."
	(index <= text size and: [(text at: index) = $+]) ifTrue: [index := index + 1].
	start := index.
	[index <= text size and: [(text at: index) isDigit]] whileTrue: [index := index + 1].
	index = start ifTrue: [^nil].
	^Integer
		valueOfDigits: (text copyFrom: start to: index - 1)
		radix: 10
		negated: negative
]

{ #category : '*Strings-Protocol' }
String >> lines [
	"My lines, without their endings, in an Array.

	 It was `self splitOn: Character nl', which knows one convention of
	 the three: a CR LF line kept its CR, and text broken with CR alone --
	 Smalltalk-80's own line ending, what WriteStream>>cr writes and what
	 every Paragraph breaks on -- came back as one line (Bugs5 KERN-14).
	 It is PositionableStream>>nextLine, which takes all three, until the
	 end.  An ending at the very end does not start another, empty, line,
	 which is what Pharo's lines answers and what splitOn: did not."
	| in out line |
	in := ReadStream on: self.
	out := WriteStream on: (Array new: 8).
	[(line := in nextLine) isNil] whileFalse: [out nextPut: line].
	^out contents
]

{ #category : '*Strings-Protocol' }
String >> beginsWith: aPrefix caseSensitive: aBoolean [
	"Whether the receiver starts with aPrefix, optionally ignoring case.

	 Pharo's Date class>>indexOfMonth: asks this of a month name, so
	 anything that parses a date reaches it.  An empty prefix matches
	 everything, which is Pharo's documented answer and the one the callers
	 rely on.

	 The type is checked before that, and the order matters.  Object>>size
	 answers 0 for anything not indexable, so `'January' beginsWith: 1'
	 reached the empty-prefix shortcut and answered TRUE -- which made
	 Month class>>indexOfMonth: answer 1 for the integer 1 instead of
	 refusing it, and the test that asks it to refuse saw nothing raised.
	 An argument of the wrong type is a fault to report, not an empty
	 sequence to agree with."
	| n |
	(aPrefix isKindOf: String)
		ifFalse: [^self error: 'a prefix must be a String, not a ',
			aPrefix class name].
	n := aPrefix size.
	n = 0 ifTrue: [^true].
	n > self size ifTrue: [^false].
	1 to: n do: [:i |
		| a b |
		a := self at: i.
		b := aPrefix at: i.
		aBoolean
			ifTrue: [a = b ifFalse: [^false]]
			ifFalse: [a asUppercase = b asUppercase ifFalse: [^false]]].
	^true
]

{ #category : '*Strings-Protocol' }
String >> padLeftTo: width with: aCharacter [
	"Me, widened on the left with that character until I am at least that
	 wide.  Already wide enough answers a copy of me, never a truncation --
	 a pad that could shorten its argument would silently corrupt the very
	 fields it is used to line up."
	| pad |
	pad := width - self size.
	pad <= 0 ifTrue: [^self copy].
	^(String new: pad withAll: aCharacter), self
]

{ #category : '*Strings-Protocol' }
String >> padLeftTo: width [
	"Character space, not $ followed by a space: a method whose source
	 ends in a separator has it trimmed when the source is shown, and a
	 bare $ at the end then took the newline after it as its character --
	 'abc' padLeftTo: 6 answered three carriage returns and abc after a
	 Tonel write-back and reload (Bugs5 COMP-2).  The trimming is fixed
	 too; this no longer depends on it."
	^self padLeftTo: width with: Character space
]

{ #category : '*Strings-Protocol' }
String >> padRightTo: width with: aCharacter [
	| pad |
	pad := width - self size.
	pad <= 0 ifTrue: [^self copy].
	^self, (String new: pad withAll: aCharacter)
]

{ #category : '*Strings-Protocol' }
String >> padRightTo: width [
	"Character space, for the reason padLeftTo: gives."
	^self padRightTo: width with: Character space
]

{ #category : '*Strings-Protocol' }
String >> asPluralBasedOn: aNumber [
	"Me, with an s if that count is not one.

	 Duration>>humanReadablePrintString builds '2 hours 1 minute' from
	 singular nouns, so the noun must not know the count in advance."
	^aNumber = 1 ifTrue: [self copy] ifFalse: [self, 's']
]

{ #category : '*Strings-Protocol' }
String >> trimBoth: aBlock [
	"Me without leading or trailing characters the block accepts."
	| first last |
	first := 1.
	last := self size.
	[first <= last and: [aBlock value: (self at: first)]]
		whileTrue: [first := first + 1].
	[last >= first and: [aBlock value: (self at: last)]]
		whileTrue: [last := last - 1].
	^self copyFrom: first to: last
]

{ #category : '*Strings-Protocol' }
String >> findBetweenSubstrings: delimiters [
	"My substrings, split on any of those delimiters, empty pieces dropped
	 -- which is what distinguishes it from splitOn:.

	 A delimiter may be a Character or a String, and the callers mix them:
	 Pharo's collection printing test splits on `{ ' '. '('. ')' }', three
	 one-character STRINGS.  Testing `delimiters includes: aCharacter'
	 against those never matches, so the whole input came back as a single
	 piece -- which is what `expected 6 but got 1' was."
	| pieces current marks |
	marks := Set new.
	delimiters do: [:each |
		(each isKindOf: Character)
			ifTrue: [marks add: each]
			ifFalse: [each do: [:c | marks add: c]]].
	pieces := OrderedCollection new.
	current := WriteStream on: (String new: 16).
	self do: [:c |
		(marks includes: c)
			ifTrue: [
				current contents isEmpty ifFalse: [pieces add: current contents].
				current := WriteStream on: (String new: 16)]
			ifFalse: [current nextPut: c]].
	current contents isEmpty ifFalse: [pieces add: current contents].
	^pieces
]

{ #category : '*Strings-Protocol' }
String >> article [
	"`a' or `an', by whether I begin with a vowel.

	 Wrong for `an hour' and `a unicorn', and right often enough that every
	 Smalltalk prints `an OrderedCollection' this way."
	| first |
	self isEmpty ifTrue: [^'a'].
	first := (self at: 1) asUppercase.
	^('AEIOU' includes: first) ifTrue: ['an'] ifFalse: ['a']
]

{ #category : '*Strings-Protocol' }
String >> tokenize: aSeparator [
	"My pieces between runs of the separator, with no empty piece among
	 them.

	 The name is Squeak's and Pharo's, and the receiver is what ported code
	 sends it to.  aSeparator may be a Character or a String of characters,
	 either of which is what substrings: takes -- so this is substrings:
	 under the name the other dialects use, and the only reason it exists
	 is that the other name is the one ported source writes.

	 Pharo's version is a regular-expression split, and this is not: there
	 is no regular-expression engine here, and pretending otherwise by
	 accepting the syntax and treating it as literal characters would be a
	 wrong answer rather than a doesNotUnderstand.  A separator of '\\s+'
	 splits on backslash and s and plus, which is exactly what it says it
	 does."
	^self substrings: (aSeparator isCharacter
		ifTrue: [String with: aSeparator]
		ifFalse: [aSeparator])
]

{ #category : '*Strings-Protocol' }
String >> trimSeparators [
	"trimBoth under the name Pharo and Squeak give it, which is the name
	 forty years of ported code writes."
	^self trimBoth
]

{ #category : '*Strings-Protocol' }
String >> asNumber [
	"The number this text spells, or NIL when it does not spell one.

	 1983 answers `Number readFromString: self', and that reader answers 0
	 for anything it cannot read -- so `'abc' asNumber' was 0 and could not
	 be told from a parse of `'0''.  A parse failure that answers a number
	 is the worst possible answer, because every caller downstream treats
	 it as data.  String>>asInteger in this same file already answers nil
	 for the same reason, in the same words; the two disagreeing about the
	 same text was the odd part.

	 A leading number followed by other text still parses -- `'12abc'
	 asNumber' is 12, as it is in Pharo -- because that is the reader's
	 documented behaviour and callers rely on it.  Only text with no
	 number at the front at all answers nil."
	| stream text |
	text := self trimLeft.
	stream := ReadStream on: text.
	"A plus is a sign to asInteger and to the compiler, and the reader does
	 not read one: the guard let `'+5'' through and the reader answered 0,
	 the one answer this method exists never to give (Bugs6 KERNA-9).  So
	 the plus is dropped here and the rest is read."
	(stream atEnd not and: [stream peek = $+])
		ifTrue: [stream next. text := text copyFrom: 2 to: text size].
	(stream atEnd not and: [stream peek = $-])
		ifTrue: [stream next].
	(stream atEnd not and: [stream peek isDigit]) ifFalse: [^nil].
	^Number readFromString: text
]

{ #category : '*Strings-Protocol' }
String >> subStrings: separators [
	"My pieces between runs of any of those characters -- substrings:
	 under the capital Squeak and Pharo give it, which is the spelling
	 ported code writes and the one that was missing (Bugs3 B51).  The
	 same answer as substrings:, so that the two spellings can never
	 disagree about what a piece is."
	^self substrings: separators
]

{ #category : '*Strings-Protocol' }
String >> subStrings [
	"My words, split on runs of separators: substrings under its other
	 spelling."
	^self substrings
]

{ #category : '*Strings-Protocol' }
String >> asDate [
	"The Date this text spells, or an error naming the text when it does
	 not spell one.

	 Written because a Date could not be stored and read back.  Pharo's
	 Date>>storeOn: writes `'29 February 2024' asDate' and the port carries
	 asDateAndTime, asDuration and asTime but not asDate, so in
	 profiles/pharo-time every Date's storeString was an expression that
	 did not evaluate (Bugs4 CHRON-8).  1983's Date>>storeOn: writes
	 `(Date readFromString: '...')' instead and needed nothing, which is
	 why nobody had noticed.

	 Date class>>readFrom: -- lib/Kernel-Protocol's, which is the reader in
	 both profiles because Pharo's Date has no readFrom: of its own -- takes
	 all four forms and refuses what is not a date, so this adds a name and
	 no policy.  It is `Date readFromString:' spelt the way the port spells
	 its own asTime, which is `Time fromString:' and nothing else."
	^Date readFromString: self
]

{ #category : '*Strings-Protocol' }
String >> findString: subString startingAt: start [
	"The index at or after start where subString first occurs in me, or 0.

	 1983 opens the scan with `start to: self size - subString size + 1
	 do:', so a start of 0 or less makes the first thing the loop does
	 `self at: 0', and `'abc' findString: 'b' startingAt: 0' raised
	 SubscriptOutOfBounds (Bugs4 COLL-5).  A start PAST my end answers 0
	 cleanly, because the loop's upper bound is already below its lower
	 one and the body never runs -- so the method already had an answer
	 for a start outside the string, and gave it on one side only.

	 A start before the beginning means the same thing a start of 1 means:
	 search me from the beginning.  There is nothing before my first
	 character for a match to be found in, so clamping loses nothing and
	 turns the asymmetry into an answer.  ParagraphEditor sends this with
	 an index it got from a selection, which is where a zero comes from in
	 practice.

	 The rest is 1983's, character for character."
	| aCharacter index first |
	subString isEmpty ifTrue: [^0].
	aCharacter := subString first.
	first := start max: 1.
	first to: self size - subString size + 1 do: [:startIndex |
		(self at: startIndex) = aCharacter ifTrue: [
			index := 1.
			[(self at: startIndex + index - 1) = (subString at: index)] whileTrue: [
				index = subString size ifTrue: [^startIndex].
				index := index + 1]]].
	^0
]

{ #category : '*Strings-Protocol' }
String >> = aCollection [
	"Equal to a Text with my characters, as it is to me.

	 Text>>= compares strings, so `'abc' asText = 'abc'' was true while
	 `'abc' = 'abc' asText' was false -- SequenceableCollection's rule,
	 the same species -- and a Set holding the one found the other by one
	 direction of the probe and not the other (Bugs6 KERNA-13).  Anything
	 that is not a Text is compared as 1983 compared it."
	(aCollection isMemberOf: Text) ifTrue: [^self = aCollection string].
	^super = aCollection
]

{ #category : '*Strings-Protocol' }
String >> < aString [
	"Whether I collate before aString: 1983's, ASCII with case ignored,
	 for a String, a Symbol or a Text, and refused by name for anything
	 else.

	 1983's compare: asks its argument only for size and at:, and
	 Object>>size answers 0 for anything without indexed fields, so nil, a
	 number, a Boolean or a plain object compared as the empty string:
	 `'abc' > 3' and `'abc' > nil' were true, `'' <= nil' was true, and
	 an Array got as far as asUppercase sent to its first element (Bugs08
	 KERNA-23).  The other way round refuses -- `3 < 'abc'' is the Number
	 refusal lib/Kernel-Protocol gives, `nil < 'abc'' a doesNotUnderstand
	 -- so a sort block over a field that was sometimes nil misordered or
	 failed depending on which side the nil landed.  The refusal is the
	 Number one's, in its words.  <=, > and >= are the same."
	(aString isString or: [aString isKindOf: Text]) ifFalse: [
		^self error: 'a ' , aString class name , ' is not a String, so '
			, self printString , ' < it has no answer'].
	^(self compare: aString) = 1
]

{ #category : '*Strings-Protocol' }
String >> <= aString [
	"Whether I collate before aString or with it.  See <."
	(aString isString or: [aString isKindOf: Text]) ifFalse: [
		^self error: 'a ' , aString class name , ' is not a String, so '
			, self printString , ' <= it has no answer'].
	^(self compare: aString) <= 2
]

{ #category : '*Strings-Protocol' }
String >> > aString [
	"Whether I collate after aString.  See <."
	(aString isString or: [aString isKindOf: Text]) ifFalse: [
		^self error: 'a ' , aString class name , ' is not a String, so '
			, self printString , ' > it has no answer'].
	^(self compare: aString) = 3
]

{ #category : '*Strings-Protocol' }
String >> >= aString [
	"Whether I collate after aString or with it.  See <."
	(aString isString or: [aString isKindOf: Text]) ifFalse: [
		^self error: 'a ' , aString class name , ' is not a String, so '
			, self printString , ' >= it has no answer'].
	^(self compare: aString) >= 2
]
