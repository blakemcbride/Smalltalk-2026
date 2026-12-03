"
A Text takes a String where it asked for a Text.

The manual presents a Text as a String with emphasis -- the thing a view
hands you, to which `,' and copyReplaceAll:with: apply as they do to any
collection -- and 1983's Text>>replaceFrom:to:with: assumed its argument
was a Text and sent it `runs', a doesNotUnderstand on a String (Bugs6
KERNA-13).  The String is given the emphasis of plain text, which is what
asText does.

A Text is equal to a Text or a String with its characters and unequal to
anything else, without raising (Bugs07 KERNA-10), and hashes as that String
does (Bugs10 KERNA-16).

A Text displays as its characters, as a String does (Bugs10 KERNA-6).

emphasisAt: answers for one past the last character and refuses an index
further out (Bugs10 KERNA-1).

select:, reject:, collect:, reverse, copyWith: and copyWithout: keep each
character's emphasis, as copyFrom:to: does (Bugs10 KERNA-7).

A Text compares with <, <=, > and >= as its String does (Bugs10 KERNA-12).

emphasizeFrom:to:with: refuses a range outside the Text, so its runs stay
as long as its string (Bugs11 KERNA-5).
"
Extension { #name : 'Text' }

{ #category : '*Strings-Protocol' }
Text >> replaceFrom: start to: stop with: aTextOrString [
	"1983's, with the argument taken asText first: `aView text , 'more''
	 reached here with a String and died sending it runs (Bugs6
	 KERNA-13).  A Text answers asText with itself."
	| aText |
	aText := aTextOrString asText.
	string := string copyReplaceFrom: start to: stop with: aText string.
	runs := runs copyReplaceFrom: start to: stop with: aText runs
]

{ #category : '*Strings-Protocol' }
Text >> emphasizeFrom: start to: stop with: emphasis [
	"Set the emphasis of my characters start to stop -- an empty range
	 when stop is start - 1 -- refusing a range that is not inside me.

	 1983's rebuilt the runs with RunArray>>copyReplaceFrom:to:with:,
	 which checks no bound, and never asked the string, so a range outside
	 the Text was taken without a word and left runs of another length
	 than the characters: `'abc' asText emphasizeFrom: 2 to: 10 with: 2'
	 gave three characters and ten runs, `emphasizeFrom: 0 to: 1' four,
	 and `'' asText emphasizeFrom: 1 to: 1' one on an empty Text.
	 Every other Text method takes `runs size = string size' for granted,
	 so reverse, asUppercase and replaceFrom:to:with: carried the excess
	 on, and a later edit failed far from the cause with `only integers
	 should be used as indices' or SubscriptOutOfBounds (Bugs11 KERNA-5).
	 The range is checked as replaceFrom:to:with: has it checked by its
	 String, before anything changes; 1983's own senders -- allBold,
	 makeSelectorBoldIn:, FileModel's literal ranges -- are inside it.
	 A stop before start - 1 is refused by RunArray new:, as it was."
	(start isInteger and: [start >= 1 and: [start <= (string size + 1)]])
		ifFalse: [^self errorSubscriptBounds: start].
	(stop isInteger and: [stop <= string size])
		ifFalse: [^self errorSubscriptBounds: stop].
	runs := runs
		copyReplaceFrom: start
		to: stop
		with: (RunArray new: stop - start + 1 withAll: emphasis)
]

{ #category : '*Strings-Protocol' }
Text >> = anObject [
	"Whether anObject is a Text or a String with my characters.

	 1983's is `^string = anotherText string', which sends string to
	 whatever it is given: `aText = 3', `aText = nil' and `aText = #(1 2)'
	 raised doesNotUnderstand, so `(OrderedCollection with: aText) indexOf:
	 nil' failed, and so did any hashed collection whose probe compared a
	 Text with something that is not text (Bugs07 KERNA-10).  Equality
	 must never raise -- it is what Set, Dictionary and every includes: are
	 built on -- so anything that is not text is simply unequal.  A Text is
	 compared by its characters, emphasis aside, as 1983 compared it, and a
	 String, a Symbol included, by its characters too, which String>>= and
	 Symbol>>= answer the same way from the other side."
	(anObject isKindOf: Text) ifTrue: [^string = anObject string].
	^(anObject isKindOf: String) and: [string = anObject]
]

{ #category : '*Strings-Protocol' }
Text >> hash [
	"What a String with my characters answers, since = says I am equal to
	 it.

	 A Text hashed through SequenceableCollection>>hash, which folds each
	 element's hash into FNV-1a as String's primitive 223 folds each byte
	 -- the same number for as long as every element is walked, which is
	 to thirty-two -- and past that mixes in the size and sixteen sampled
	 elements (Bugs3 B33's bound), while String>>hash walks every
	 character.  So from thirty-three characters on, `=' said equal and
	 hash said different, the one pair a hashed collection cannot hold: a
	 Set holding 'The quick brown fox jumps over the lazy dog' did not
	 include it asText, a Dictionary keyed by the String or the Symbol did
	 not find it, and 168 of the lengths 1 to 200 disagreed (Bugs10
	 KERNA-16).  Bugs07 KERNA-10 made the three equal; this makes all
	 three hash through primitive 223, and the emphasis, which = ignores,
	 is ignored here too."
	^string hash
]

{ #category : '*Strings-Protocol' }
Text >> displayString [
	"My characters: text for a person to read, as a String's and a
	 Symbol's displayString are.

	 Object>>displayString is printString, which for a Text is `Text for
	 ''abc''', its class and its quoted characters -- so `'x{1}' format:
	 {aText}' was `xText for ''abc''', `', ' join: {aText. ''b''}' began
	 `Text for', and displayNl printed the same (Bugs10 KERNA-6).  A Text
	 stands where a String is expected in `,', `=' and copyReplaceAll:with:
	 (Bugs6 KERNA-13, Bugs07 KERNA-10), and here too.  The String is mine,
	 as asString answers it."
	^string
]

{ #category : '*Strings-Protocol' }
Text >> emphasisAt: characterIndex [
	"Answer the code for characters in the run beginning at characterIndex.

	 1983's sends my runs at:, which answered a value for any index at all,
	 so `'abc' asText emphasisAt: 4000' was 1 (Bugs10 KERNA-1).  RunArray>>
	 at: holds to its elements now, but the scanners and the editor ask
	 for the emphasis one past my last character -- where a line that ends
	 me begins, and where the cursor stands after the last character typed
	 -- and that is the last run's.  So this reads the runs through the
	 walk that tolerates that index and refuses anything further, and an
	 empty Text answers 1 for any index, as 1983's `null text tolerates
	 access' has it."
	self size = 0 ifTrue: [^1].
	^runs at: characterIndex setRunOffsetAndValue: [:run :offset :value | value]
]

{ #category : '*Strings-Protocol' }
Text >> select: aBlock [
	"A Text of my characters for which aBlock answers true, each with the
	 emphasis it has in me.

	 The inherited select: -- and copyWith:, copyWithout:, reverse,
	 collect: and reject:, which are here for the same reason -- fills a
	 fresh `Text new: n' one character at a time, and at:put: on a Text
	 stores into its String only, so every run came back as the default 1
	 while copyFrom:to:, `,', next: and copyReplaceAll:with: kept them:
	 which copies kept a Text's bold and which dropped it had no pattern a
	 caller could know (Bugs10 KERNA-7).  Each of these builds the String
	 and the runs side by side."
	| chars emphases |
	chars := WriteStream on: (String new: string size).
	emphases := RunArray new.
	1 to: string size do: [:i | | c |
		c := string at: i.
		(aBlock value: c) ifTrue:
			[chars nextPut: c.
			emphases addLast: (runs at: i)]].
	^Text string: chars contents runs: emphases
]

{ #category : '*Strings-Protocol' }
Text >> reject: aBlock [
	"A Text of my characters for which aBlock answers false, with their
	 emphasis (Bugs10 KERNA-7; see select:)."
	^self select: [:c | (aBlock value: c) not]
]

{ #category : '*Strings-Protocol' }
Text >> copyWithout: anObject [
	"A Text of my characters other than anObject, with their emphasis
	 (Bugs10 KERNA-7; see select:)."
	^self select: [:c | c ~= anObject]
]

{ #category : '*Strings-Protocol' }
Text >> copyWith: aCharacter [
	"A Text of my characters, with their emphasis, and aCharacter after
	 them in plain text, as `,' gives a String it is handed (Bugs10
	 KERNA-7; see select:)."
	^self , (String with: aCharacter)
]

{ #category : '*Strings-Protocol' }
Text >> reverse [
	"A Text of my characters in the opposite order, each with its emphasis
	 -- my runs reversed (Bugs10 KERNA-7; see select:).  reversed is this."
	^Text
		string: string reverse
		runs: (RunArray runs: runs runs reverse values: runs values reverse)
]

{ #category : '*Strings-Protocol' }
Text >> collect: aBlock [
	"A Text of what aBlock answers for each of my characters, each in the
	 emphasis of the character it was made from (Bugs10 KERNA-7; see
	 select:).  The String's collect: refuses an answer that is not a
	 Character, as filling a Text one character at a time did."
	^Text string: (string collect: aBlock) runs: runs deepCopy
]

{ #category : '*Strings-Protocol' }
Text >> < aString [
	"Whether my characters collate before aString's, as a String's would.

	 String>>< and its three siblings accept a Text (Bugs08 KERNA-23), but
	 a Text had none of the four, so `'abc' < 'abd' asText' was true and
	 `'abc' asText < 'abd'' not understood: a sort block over values that
	 were sometimes Strings and sometimes Texts failed or not depending on
	 which side the Text landed (Bugs10 KERNA-12).  Each is my String's,
	 refusals included."
	^string < aString
]

{ #category : '*Strings-Protocol' }
Text >> <= aString [
	"As my String's <=.  See <."
	^string <= aString
]

{ #category : '*Strings-Protocol' }
Text >> > aString [
	"As my String's >.  See <."
	^string > aString
]

{ #category : '*Strings-Protocol' }
Text >> >= aString [
	"As my String's >=.  See <."
	^string >= aString
]
