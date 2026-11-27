Extension { #name : 'Scanner' }

{ #category : '*Compiler-Fixes' }
Scanner class >> initialize [
	"The 1983 character-type table, with braces added.

	 `{' and `}' fell through to the default, #xBinary, so `{1. 2}' scanned
	 as the binary selector #'{' and the Parser had nothing to do with it.
	 They are punctuation in every dialect that has dynamic arrays and they
	 are not legal in a binary selector anywhere, so giving them types of
	 their own takes nothing away -- Scanner class>>isLiteralSymbol: stops
	 calling #'{' a literal symbol, which it never was.

	 The table is written out whole rather than patched afterwards because
	 it is a class variable read by every Scanner: one method that builds it
	 is something a reader can check, and a second method that edits it
	 later is a thing that has to be found first.

	 Scanner initialize."

	| newTable |
	newTable := Array new: 256 withAll: #xBinary. "default"
	newTable atAll: #(9 10 12 13 32 ) put: #xDelimiter. "tab lf ff cr space"
	newTable atAll: ($0 asciiValue to: $9 asciiValue) put: #xDigit.
	newTable atAll: ($A asciiValue to: $Z asciiValue) put: #xLetter.
	newTable atAll: ($a asciiValue to: $z asciiValue) put: #xLetter.
	newTable at: 30 put: #doIt.
	newTable at: $" asciiValue put: #xDoubleQuote.
	newTable at: $# asciiValue put: #xLitQuote.
	newTable at: $$ asciiValue put: #xDollar.
	newTable at: $' asciiValue put: #xSingleQuote.
	newTable at: $( asciiValue put: #leftParenthesis.
	newTable at: $) asciiValue put: #rightParenthesis.
	newTable at: $. asciiValue put: #period.
	newTable at: $: asciiValue put: #colon.
	newTable at: $; asciiValue put: #semicolon.
	newTable at: $[ asciiValue put: #leftBracket.
	newTable at: $] asciiValue put: #rightBracket.
	newTable at: ${ asciiValue put: #leftBrace.
	newTable at: $} asciiValue put: #rightBrace.
	newTable at: $^ asciiValue put: #upArrow.
	newTable at: $_ asciiValue put: #leftArrow.
	newTable at: $| asciiValue put: #verticalBar.
	EndChar := 30 asCharacter.
	TypeTable := newTable
]

{ #category : '*Compiler-Fixes' }
Scanner >> xLitQuote [
	"1983's, plus #[1 2 3].

	 A `#' followed by `[' is a byte array literal, which the C bootstrap
	 compiler has always read and this one did not: it scanned the `[' as a
	 left bracket and the Parser saw a block where a literal was meant.
	 Answered as a #literal token, exactly as #(1 2 3) is, so nothing
	 downstream has to know it exists.

	 And #'hello world' is a Symbol.  1983 scanned the quoted string after
	 the `#' and then left it a String, so a quoted Symbol -- the only way
	 to write one with a space or a colon in the middle -- parsed as a
	 String literal; nothing compiled from that parse, but the Browser's
	 format printed it back as one, and accepting the formatted method
	 changed what it answered (Bugs5 COMP-6)."

	| start |
	self step. "litQuote"
	self scanToken.
	tokenType = #leftParenthesis
		ifTrue: [
			start := mark.
			self scanToken; scanLitVec.
			tokenType == #doIt ifTrue: [
				mark := start.
				self offEnd: 'Unmatched parenthesis']]
		ifFalse: [
			tokenType = #leftBracket
				ifTrue: [
					start := mark.
					self scanToken; scanLitByteArray.
					tokenType == #doIt ifTrue: [
						mark := start.
						self offEnd: 'Unmatched bracket']]
				ifFalse: [
					tokenType == #string
						ifTrue: [token := token asSymbol]
						ifFalse: [
							(#(word keyword colon) includes: tokenType)
								ifTrue: [self scanLitWord]]]].
	tokenType := #literal
]

{ #category : '*Compiler-Fixes' }
Scanner >> scanLitVec [
	"The elements of #(...), the opening parenthesis already past: 1983's,
	 read the way the compiler that compiles this image reads them.

	 Two differences, both found by formatting every method in the image
	 with the Browser's format and recompiling what it printed (Bugs5
	 COMP-6).  This scanner is not what compiles methods -- primitive 228
	 is -- but it is what format, explain and the debugger's source map
	 parse with, and where it reads a literal differently the Browser
	 shows the method as meaning something it does not.

	 true, false and nil written bare inside a literal array are the
	 objects, as the closures dialect has them (Bugs2), not the Symbols
	 #true, #false and #nil that 1983 made of them.  A quoted #true is
	 still the Symbol; it arrives through xLitQuote, not as a word.  The
	 bluebook profile, which keeps 1983's Symbols, loads sources/ alone and
	 never sees this method.

	 A negative number is the number times -1, so that -0.0 stays minus
	 zero; see Parser>>primaryExpression."

	| s |
	s := WriteStream on: (Array new: 16).
	[tokenType = #rightParenthesis or: [tokenType = #doIt]]
		whileFalse: [
			tokenType = #leftParenthesis
				ifTrue: [self scanToken; scanLitVec]
				ifFalse: [
					tokenType = #word | (tokenType = #keyword)
						ifTrue: [
							self scanLitWord.
							token == #true ifTrue: [token := true].
							token == #false ifTrue: [token := false].
							token == #nil ifTrue: [token := nil]]
						ifFalse: [
							(token == #- and: [(typeTable at: hereChar asciiValue) = #xDigit])
								ifTrue: [
									self scanToken.
									token := token * -1]]].
			s nextPut: token.
			self scanToken].
	token := s contents
]

{ #category : '*Compiler-Fixes' }
Scanner >> scanLitByteArray [
	"The elements of #[...], the opening bracket already past.

	 Shaped like scanLitVec: it is entered with the first element scanned
	 and it leaves the closing bracket as the current token, so that
	 xLitQuote can turn the whole thing into one literal.

	 A byte array holds bytes and nothing else, so anything that is not an
	 integer 0 to 255 is refused here rather than stored and found later --
	 which is the same rule Collection>>asByteArray states and the reason
	 that method exists."

	| bytes |
	bytes := OrderedCollection new.
	[tokenType == #rightBracket or: [tokenType == #doIt]] whileFalse: [
		(tokenType == #number
			and: [token isInteger and: [token between: 0 and: 255]])
				ifFalse: [^self offEnd: 'a byte array holds integers 0 to 255'].
		bytes addLast: token.
		self scanToken].
	token := bytes asByteArray
]

{ #category : '*Compiler-Fixes' }
Scanner >> xBinary [
	"A binary selector: a run of binary characters.

	 1983 takes TWO at most, which is the Smalltalk-80 grammar, and the
	 image contains selectors that need more -- Boolean>>==> and
	 Collection class>><- are both in it, put there by the C bootstrap
	 compiler, and neither could be re-parsed by the image that holds them:
	 `==>' scanned as `==' then `>', and `<-' as `<' then `-' because 1983
	 refuses to take a minus as the second character at all.

	 That refusal is doing one real job, and it is kept in the only place it
	 matters: a minus that begins a NUMBER is not part of the selector, so
	 `-2@-2' reads as `-2 @ -2' rather than as `#@-' sent to a number.
	 Cursor class>>initialize is full of offsets written that way.  Testing
	 the character after the minus is what lets the rest of the run be taken
	 whole -- which is exactly the rule src/compiler/lexer.c states for the
	 closures dialect, and this is the same rule in the same words."

	tokenType := #binary.
	token := Symbol internCharacter: self step.
	[(typeTable at: hereChar asciiValue) == #xBinary
		and: [(hereChar = $- and: [aheadChar isDigit]) not]]
			whileTrue: [token := (token , (String with: self step)) asSymbol]
]

{ #category : '*Compiler-Fixes' }
Scanner >> xLetter [
	"A word or a keyword: a letter, then letters and digits, and a colon
	 after them if there is one.

	 1983's took a period followed by a letter or a binary character as
	 part of the word -- `Allow embedded period in selectors' -- so `a.b'
	 was the one identifier #'a.b' and `self foo.self bar' sent the unary
	 selector #'foo.self'.  No selector or variable of the library has a
	 period in it, and every other reader of this language takes the
	 period for what it is everywhere else: the C compiler, which compiles
	 every method and every doIt that has no context, Pharo, and the
	 closure dialect's grammar all read `a.b' as the two statements `a. b'.
	 Where 1983's Parser is still the compiler -- the Debugger's do-its in
	 a context, the Browser's format and explain -- the same text meant
	 something else, silently: a print-it of `{a.b}' in the Debugger
	 answered `(nil)', an Array of an undeclared global #'a.b' that the
	 compile had just added to Undeclared, where the method's own `{a.b}'
	 answered `(10 20)'; `x := a.b := 3' lost the statement `a' it ended;
	 and format rewrote `^{a.b}' as a one-element Array.  A refusal is the
	 accepted cost of two compilers; a different answer is not (Bugs10
	 COMP-8).  So a period always ends a word here, as in src/compiler/
	 lexer.c.

	 And a colon followed by `=' is not taken into the word, which is the
	 same file's other rule: `a:=5' is `a := 5', where 1983 read the
	 keyword `a:' before scanToken could see the `:=' and refused the
	 statement with `Nothing more expected'.  No argument begins with `=',
	 so no keyword is lost.  The rest is 1983's."

	| type |
	buffer reset.
	[type := typeTable at: hereChar asciiValue.
	type == #xLetter or: [type == #xDigit]]
		whileTrue:
			["open code step for speed"
			buffer nextPut: hereChar.
			hereChar := aheadChar.
			source atEnd
				ifTrue: [aheadChar := EndChar "doit"]
				ifFalse: [aheadChar := source next]].
	(type == #colon and: [aheadChar ~= $=])
		ifTrue:
			[buffer nextPut: self step.
			tokenType := #keyword]
		ifFalse:
			[tokenType := #word].
	token := buffer contents
]

{ #category : '*Compiler-Fixes' }
Scanner >> scanFieldNames: stringOrArray [
	"The names in stringOrArray -- a class definition's instance
	 variables, class variables or pools -- as an Array of Strings.  An
	 Array is answered as it is: it has been read already.

	 A name is read as the closure dialect's compiler reads one, which is
	 how the bootstrap read the same definition from its file: a letter or
	 an underscore, then letters, digits and underscores, a byte above
	 ASCII counting as a letter.  1983's read the string with this
	 scanner's type table, in which an underscore is the assignment
	 arrow, and kept only the #word tokens it met.  So `a_b' was two
	 variables, `a' and `b', and `3x y-z' was three, `x', `y' and `z'.  A
	 class whose file says #instVars : [ 'b_c' ] was built with one
	 variable and given two by the first definition the image made of it
	 -- TonelReader loading or reloading it, the Browser accepting the
	 definition the image itself printed -- and every method that named
	 b_c was recompiled against a global in Undeclared, one variable
	 shared by every instance (Bugs08 COMP-9).

	 Anything else is refused, with the word named, rather than read as
	 whatever names it holds.  Proceeding from the error leaves that word
	 out, as 1983 did."

	| names stream word |
	(stringOrArray isMemberOf: Array) ifTrue: [^stringOrArray].
	names := WriteStream on: (Array new: 10).
	stream := ReadStream on: stringOrArray asString.
	[stream skipSeparators. stream atEnd] whileFalse:
		[word := WriteStream on: (String new: 16).
		[stream atEnd or: [stream peek isSeparator]]
			whileFalse: [word nextPut: stream next].
		word := word contents.
		(self isFieldName: word)
			ifTrue: [names nextPut: word]
			ifFalse: [self error: '''' , word , ''' is not a variable name']].
	^names contents
]

{ #category : '*Compiler-Fixes' }
Scanner >> isFieldName: aString [
	"Whether aString is one name as scanFieldNames: reads it: a letter or
	 an underscore, then letters, digits and underscores, with any
	 character above ASCII a letter -- the closure dialect's identifier,
	 src/compiler/lexer.c's is_word_start and is_word_char."

	aString isEmpty ifTrue: [^false].
	1 to: aString size do: [:i | | c |
		c := aString at: i.
		(c isLetter or: [c = $_ or: [c asciiValue > 127
			or: [i > 1 and: [c isDigit]]]]) ifFalse: [^false]].
	^true
]
