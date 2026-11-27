"
Strings, Symbols, Characters and Streams.
"
Class {
	#name : 'St80TextTest',
	#superclass : 'TestCase',
	#category : 'Library-Tests'
}

{ #category : 'strings' }
St80TextTest >> testStringBasics [
	self assert: 'hello' size equals: 5.
	self assert: 'hello' asUppercase equals: 'HELLO'.
	self assert: 'HELLO' asLowercase equals: 'hello'.
	self assert: 'hello' reversed equals: 'olleh'.
	self assert: ('hello' copyFrom: 2 to: 4) equals: 'ell'.
	self assert: ('hello' indexOf: $l) equals: 3.
	self assert: ('hello' , ' ' , 'world') equals: 'hello world'.
	self assert: ('hello' at: 1) equals: $h.
	self assert: ('abcabc' copyReplaceAll: 'b' with: 'X') equals: 'aXcaXc'
]

{ #category : 'strings' }
St80TextTest >> testStringsCompareByValue [
	self assert: 'abc' = 'abc' copy.
	self deny: 'abc' == 'abc' copy.
	self assert: ('abc' < 'abd').
	self assert: 'abc' hash equals: 'abc' copy hash
]

{ #category : 'strings' }
St80TextTest >> testStringsAreMutable [
	| s |
	s := 'hello' copy.
	s at: 1 put: $H.
	self assert: s equals: 'Hello'.
	self should: [s at: 99 put: $x] raise: Error
]

{ #category : 'symbols' }
St80TextTest >> testSymbolsAreUnique [
	self assert: #hello == #hello.
	self assert: 'hello' asSymbol == #hello.
	self assert: #hello asString equals: 'hello'.
	self assert: #at:put: numArgs equals: 2.
	self assert: #+ numArgs equals: 1.
	self assert: #hello numArgs equals: 0
]

{ #category : 'characters' }
St80TextTest >> testCharacters [
	self assert: $a asciiValue equals: 97.
	self assert: (Character value: 97) equals: $a.
	self assert: (Character value: 97) == $a.
	self assert: $a asUppercase equals: $A.
	self assert: $a isVowel.
	self assert: $a isLetter.
	self deny: $1 isLetter.
	self assert: $5 digitValue equals: 5.
	self assert: ($a < $b).
	self assert: Character cr asciiValue equals: 13.
	self assert: Character tab asciiValue equals: 9.
	self assert: Character space asciiValue equals: 32
]

{ #category : 'streams' }
St80TextTest >> testReadStream [
	| s |
	s := ReadStream on: #(1 2 3 4).
	self assert: s next equals: 1.
	self assert: s peek equals: 2.
	self assert: s next equals: 2.
	self assert: (s next: 2) equals: #(3 4).
	self assert: s atEnd.
	self assert: s next equals: nil.
	s reset.
	self assert: s next equals: 1
]

{ #category : 'streams' }
St80TextTest >> testReadStreamOnString [
	| s |
	s := ReadStream on: 'hello world'.
	self assert: (s upTo: $ ) equals: 'hello'.
	self assert: s upToEnd equals: 'world'.
	self assert: s atEnd
]

{ #category : 'streams' }
St80TextTest >> testWriteStream [
	| s |
	s := WriteStream on: (String new: 0).
	s nextPut: $a.
	s nextPutAll: 'bc'.
	s print: 42.
	self assert: s contents equals: 'abc42'
]

{ #category : 'streams' }
St80TextTest >> testWriteStreamGrowsPastItsInitialSize [
	| s |
	s := WriteStream on: (String new: 0).
	1 to: 500 do: [:i | s nextPut: $x].
	self assert: s contents size equals: 500
]

{ #category : 'streams' }
St80TextTest >> testWriteStreamWithAppends [
	self assert: ((WriteStream with: 'ab') nextPutAll: 'cd'; contents)
		equals: 'abcd'.
	self assert: ((WriteStream on: 'ab' copy) nextPutAll: 'cd'; contents)
		equals: 'cd'
]

{ #category : 'streams' }
St80TextTest >> testReadWriteStream [
	| s |
	s := ReadWriteStream on: (String new: 0).
	s nextPutAll: 'hi'.
	s reset.
	self assert: s upToEnd equals: 'hi'
]

{ #category : 'printing' }
St80TextTest >> testPrintString [
	self assert: 3 printString equals: '3'.
	self assert: 3.5 printString equals: '3.5'.
	self assert: $a printString equals: '$a'.
	self assert: nil printString equals: 'nil'.
	self assert: true printString equals: 'true'.
	self assert: 'ab' printString equals: '''ab'''.
	self assert: 'ab' displayString equals: 'ab'.
	self assert: (3/4) printString equals: '(3/4)'.
	self assert: (1/3) asFloat printString equals: '0.3333333333333333'
]

{ #category : 'printing' }
St80TextTest >> testPrintStringRoundTripsForNumbers [
	"Whatever printString says, reading it back has to give the same number."
	#(0 1 -1 42 1000000) do: [:n |
		self assert: (Number readFrom: (ReadStream on: n printString))
			equals: n]
]

{ #category : 'streams' }
St80TextTest >> testStreamsOverAnOrderedCollection [
	"Every method of a ReadStream that builds a result -- upToEnd, next:,
	 upTo:, nextLine -- failed over an OrderedCollection, and a WriteStream
	 on one could not take a single nextPut:, because `OrderedCollection
	 new: n' is EMPTY and refuses at:put: past its end (Bugs3 B46)."
	| oc r w |
	oc := OrderedCollection withAll: #(1 2 3).
	self assert: oc readStream upToEnd asArray equals: #(1 2 3).
	self assert: oc readStream upToEnd class equals: OrderedCollection.
	r := ReadStream on: oc.
	self assert: (r next: 2) asArray equals: #(1 2).
	self assert: (r next: 5) asArray equals: #(3).
	self assert: r atEnd.
	self assert: (r next: 2) isEmpty.
	self assert: ((ReadStream on: oc) upTo: 2) asArray equals: #(1).
	self assert: (ReadStream on: (OrderedCollection with: $a with: Character lf with: $b))
		nextLine asArray equals: #($a).
	w := WriteStream on: OrderedCollection new.
	w nextPut: 1; nextPut: 2; nextPutAll: #(3 4).
	self assert: w contents asArray equals: #(1 2 3 4).
	self assert: w contents class equals: OrderedCollection.
	w := WriteStream with: (OrderedCollection with: 0).
	w nextPut: 1.
	self assert: w contents asArray equals: #(0 1).
	w := ReadWriteStream on: OrderedCollection new.
	w nextPut: 7; nextPut: 8; reset.
	self assert: w upToEnd asArray equals: #(7 8).
	self assert: (ReadStream on: (1 to: 5)) upToEnd equals: #(1 2 3 4 5).
	self assert: ((ReadStream on: 'hello world') next: 30) equals: 'hello world'.
	self assert: ((ReadStream on: 'hello world') next: 3) equals: 'hel'.
	self assert: (ReadStream on: #sym) upToEnd equals: 'sym'.
	self should: [(WriteStream on: SortedCollection new) nextPut: 1] raise: Error
]

{ #category : 'bugs10' }
St80TextTest >> testATextDisplaysAsItsCharacters [
	"A Text had no displayString or putOn: of its own, so << wrote its
	 printString -- `Text for ''abc''' -- and so did format:, join: and
	 displayString, where nextPutAll: wrote abc (Bugs10 KERNA-6).  It
	 displays as its characters, as a String and a Symbol do; printString
	 is unchanged."
	| t |
	t := 'abc' asText.
	self assert: ((WriteStream on: String new) << t; contents) equals: 'abc'.
	self assert: ((WriteStream on: String new) nextPutAll: t; contents) equals: 'abc'.
	self assert: t displayString equals: 'abc'.
	self assert: ('x{1}' format: {t}) equals: 'xabc'.
	self assert: (', ' join: {'a' asText. 'b'}) equals: 'a, b'.
	self assert: t printString equals: 'Text for ''abc'''
]

{ #category : 'bugs10' }
St80TextTest >> testATextHashesAsTheStringItEquals [
	"A Text is = to the String and the Symbol with its characters, and
	 hashed through SequenceableCollection>>hash, which samples past
	 thirty-two elements where String>>hash walks them all: from
	 thirty-three characters on the two hashes differed, and a Set or a
	 Dictionary holding the one did not find the other (Bugs10
	 KERNA-16)."
	| s d bad |
	s := 'The quick brown fox jumps over the lazy dog'.
	self assert: s asText hash equals: s hash.
	self assert: ((Set with: s) includes: s asText).
	self assert: ((Set with: s asText) includes: s).
	d := Dictionary new.
	d at: s put: 1.
	self assert: (d at: s asText ifAbsent: [nil]) equals: 1.
	d := Dictionary new.
	d at: s asSymbol put: 2.
	self assert: (d at: s asText ifAbsent: [nil]) equals: 2.
	bad := 0.
	1 to: 200 do: [:n | | t |
		t := String new: n withAll: $x.
		t at: n put: $y.
		t asText hash = t hash ifFalse: [bad := bad + 1]].
	self assert: bad equals: 0
]

{ #category : 'bugs10' }
St80TextTest >> testCopiesOfATextKeepItsEmphasis [
	"copyWith:, copyWithout:, reverse, reversed, collect:, select:,
	 reject: and a ReadStream's upTo: and through: filled a fresh Text one
	 character at a time, which drops the emphasis, while copyFrom:to:, `,'
	 and next: kept it (Bugs10 KERNA-7).  Each character keeps the emphasis
	 it had."
	| t |
	t := 'abcdef' asText emphasizeFrom: 1 to: 2 with: 2; yourself.
	self assert: (t copyFrom: 1 to: 3) runs asArray equals: #(2 2 1).
	self assert: (t readStream next: 3) runs asArray equals: #(2 2 1).
	self assert: (t readStream upTo: $d) runs asArray equals: #(2 2 1).
	self assert: (t readStream through: $c) runs asArray equals: #(2 2 1).
	self assert: (t copyWith: $g) runs asArray equals: #(2 2 1 1 1 1 1).
	self assert: (t copyWith: $g) asString equals: 'abcdefg'.
	self assert: (t copyWithout: $f) runs asArray equals: #(2 2 1 1 1).
	self assert: (t copyWithout: $a) runs asArray equals: #(2 1 1 1 1).
	self assert: t reverse runs asArray equals: #(1 1 1 1 2 2).
	self assert: t reverse asString equals: 'fedcba'.
	self assert: t reversed runs asArray equals: #(1 1 1 1 2 2).
	self assert: (t collect: [:c | c asUppercase]) runs asArray equals: #(2 2 1 1 1 1).
	self assert: (t collect: [:c | c asUppercase]) asString equals: 'ABCDEF'.
	self assert: (t select: [:c | c ~= $b]) runs asArray equals: #(2 1 1 1 1).
	self assert: (t reject: [:c | c = $a]) runs asArray equals: #(2 1 1 1 1).
	self assert: (t reject: [:c | true]) size equals: 0.
	self assert: '' asText reverse size equals: 0.
	self assert: (t runs asArray) equals: #(2 2 1 1 1 1)
]

{ #category : 'bugs10' }
St80TextTest >> testAReadStreamKnowsItsSize [
	"A ReadStream had no size, so Object>>size answered 0 whatever it
	 streamed over, and it inherited isEmpty as `position = 0', which a
	 full stream nobody had read answered true and an exhausted one false
	 (Bugs10 KERNA-9).  Its size is its readLimit, its emptiness that this
	 is 0, as its contents are; the write streams answer as they did."
	| s |
	self deny: (ReadStream on: 'abc') isEmpty.
	s := ReadStream on: 'abc'.
	s next; next; next.
	self deny: s isEmpty.
	self assert: s size equals: 3.
	self assert: (ReadStream on: '') isEmpty.
	self assert: (ReadStream on: 'abc') size equals: 3.
	self assert: (ReadStream on: #(1 2 3) asOrderedCollection) size equals: 3.
	self assert: (ReadWriteStream with: 'abc') size equals: 3.
	self assert: (WriteStream with: 'abc') size equals: 3.
	self assert: (WriteStream on: String new) isEmpty.
	self deny: ((WriteStream on: String new) nextPut: $a; isEmpty)
]

{ #category : 'bugs10' }
St80TextTest >> testNoSymbolIsMadeOutsideTheTable [
	"Symbol new: and new answered Symbols that were not in the symbol
	 table, and string: gave one any spelling: a second #size that was
	 neither == nor = to the first, not understood by perform: and not
	 found in an IdentityDictionary keyed by the real one (Bugs10
	 KERNA-10).  Both are refused; interning still makes new Symbols, and
	 each is the one the table holds."
	| name |
	self should: [Symbol new: 4] raise: Error.
	self should: [Symbol new] raise: Error.
	name := 'testNoSymbolIsMadeOutsideTheTable', 'Probe'.
	self assert: name asSymbol == name asSymbol.
	self assert: name asSymbol == (Symbol intern: name copy).
	self assert: name asSymbol size equals: name size.
	self assert: (Symbol internCharacter: $q) == #q.
	self assert: #abc copy == #abc.
	self assert: (#abc , 'd') equals: 'abcd'
]

{ #category : 'bugs10' }
St80TextTest >> testATextComparesAsItsString [
	"A String compared with a Text, and a Text had no <, <=, > or >=, so
	 a sort over Strings and Texts failed or not by which side the Text
	 landed (Bugs10 KERNA-12)."
	self assert: 'abc' < 'abd' asText.
	self assert: 'abc' asText < 'abd'.
	self assert: 'abc' asText <= 'abc'.
	self assert: 'abd' asText > 'abc' asText.
	self deny: 'abc' asText >= 'abd'.
	self should: ['abc' asText < 3] raise: Error.
	self assert: ({'b' asText. 'a'. 'c' asText} asSortedCollection asArray
			collect: [:x | x asString])
		equals: #('a' 'b' 'c')
]
