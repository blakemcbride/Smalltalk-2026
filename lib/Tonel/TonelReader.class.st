"
Pharo's Tonel package format, read into a running image.

The bootstrap reads Tonel in C (src/compiler/tonel.c) to build an image from a
profile, and until this class existed that was the only way a Tonel file got in:
the image's own fileIn reads 1983's chunk format and nothing else.  A server
that loads a service from `backend/services/Foo.class.st' on the first request
for it, and again when the file changes, needs the reader to be here, in the
image, at run time.  So this is the C reader's grammar written a second time,
and where the two could disagree this one defers: a body is read verbatim
between its brackets, the pattern and the body are joined by a carriage return,
and every line ending arrives as the carriage return the image breaks lines on.

THE GRAMMAR, as tonel.c states it:

    ''An optional class comment.''
    Class {  #name : 'Foo',  #superclass : 'Object',  #instVars : [ 'a' ],
             #classVars : [ 'B' ],  #classInstVars : [ 'c' ],  #pools : [ ],
             #type : #bytes,  #category : 'Stuff' }
    { #category : 'accessing' }
    Foo >> a [ ^a ]
    { #category : 'instance creation' }
    Foo class >> new [ ^super new initialize ]

`Extension { #name : 'Foo' }' adds methods to a class defined elsewhere, and
`Package { #name : 'X' }' defines nothing.  A comment may stand wherever
white space may -- between methods, between a `{ #category }' and its method,
inside a header, at the end -- and is skipped like white space; of the
comments before the header, the last is the class comment.  That is how
tonel.c reads them (SRC_skip_separators), and the library ships files that
rely on it.  A method body balances its opening
bracket, and four constructs may hold a bracket that is not one: a comment, a
string, a character literal such as $], and a literal array, which has bracket
rules of its own.  Each is skipped exactly as tonel.c skips it.

WHAT LOADING DOES.  A Class file defines the class through basicSubclass:...,
the class-side variables through the metaclass, the comment through comment:,
and each method through basicCompile:classified:notifying: -- the layer BELOW
the write-back hooks in ClassDescription and Class, so that reading a file
never writes one.  A class that already exists is redefined in place and keeps
its identity; and because the file is the whole truth about the class, a
method the class has and the file does not is removed, on either side.  That
is what makes editing the file and saving it a complete edit rather than an
additive one.

WHAT A MISTAKE IN THE FILE DOES: nothing.  Every method is compiled before
any is installed and before any is removed, so a file with a syntax error in
its last method changes no class, and the TonelError names the file, the
method and the character.  This is not what the comment on `load' used to
promise -- it said the file was parsed to the end first, which was true, and
then defined the class and compiled method by method into it, so a bad
seventh method left a class with six (Bugs3 B63).  A new class is defined,
its methods compiled against it, and the class taken out again if one of
them fails; a class being redefined into the same shape has the new methods
compiled against the class it is, installed only when all of them compiled;
and a class being redefined into a NEW shape -- an instance variable added
-- has them compiled first against a scratch class of that shape, defined
under a name with `ScratchForTonel' on the end and removed before anything
is said, because a method that names a new variable cannot be compiled
against the old class and the old class cannot be reshaped without changing
the image.  The last case is the one place the promise is weaker than
`nothing': the reshaping itself can be refused by 1983's own rules, and is,
before any method is touched.

WHAT A FILE OWNS.  A Class file is the whole truth about the class's OWN
methods -- the ones in categories that do not begin with a star.  A starred
category names another package, `*Concurrency', or a trait the loader
flattened in, `*trait:TGreeting', and those methods have files of their own,
so a reload of the class file leaves them alone; before it did not, and
reloading any class another package had extended stripped the extension.  An
Extension file is the whole truth about the class's methods under ITS
categories, the ones it used, and a method it no longer has is removed from
those.

A file that names a trait in its header is refused.  The bootstrap flattens
traits from the trait's source, which it keeps in C and frees when the image
is built; nothing in the image has it, so this reader could only define the
class without the trait's methods and say nothing, which is the outcome the
refusal replaces.

Line endings: the file holds line feeds, or carriage return and line feed;
the image holds carriage returns and nothing else will do (see
lib/Files-Fixes).  The text is translated once, up front, before anything is
parsed; a UTF-8 byte-order mark at the front is dropped at the same time,
since the type word was read from the first byte and a file some editor had
marked was `not a Tonel file' (Bugs3 B63).
"
Class {
	#name : 'TonelReader',
	#superclass : 'Object',
	#instVars : [ 'text', 'position', 'path', 'definedClass', 'fileType', 'fileComment', 'categoriesRead', 'methodsRead', 'currentSource', 'currentLine', 'abandon', 'linesCountedTo', 'linesCounted' ],
	#category : 'Tonel'
}

{ #category : 'loading' }
TonelReader class >> loadFile: pathString [
	"Read the Tonel file at pathString into the image.  Answer the class it
	 defines, or the class an Extension adds to, or nil for a Package file."
	^(self onFile: pathString) load
]

{ #category : 'loading' }
TonelReader class >> onFile: pathString [
	"A reader holding the text of the file at pathString, not yet loaded:
	 for TonelSource, which sends it load and then asks what kind of file
	 it was and what the file said about itself."
	| dir name file stream contents |
	dir := FileDirectory directoryFromName: pathString setFileName: [:n | name := n].
	file := dir findKey: name.
	stream := file asFileStream.
	[contents := stream contentsOfEntireFile] ensure: [stream close].
	^self new setText: contents path: pathString
]

{ #category : 'loading' }
TonelReader class >> loadString: aString named: pathString [
	"Read aString, which is the text of a Tonel file, into the image."
	^self new setText: aString path: pathString; load
]

{ #category : 'private' }
TonelReader >> setText: aString path: pathString [
	"Translate every line ending to the carriage return before anything
	 else looks at the text, as the C reader does per method; and drop a
	 UTF-8 byte-order mark, the three bytes EF BB BF some editors put in
	 front of the first character, which read as a type word of no
	 letters and made the file `not a Tonel file'.  The C reader skips
	 the same three bytes (src/compiler/tonel.c)."
	| out i c lf cr |
	lf := Character value: 10.
	cr := Character cr.
	out := WriteStream on: (String new: aString size).
	i := 1.
	(aString size >= 3
		and: [(aString at: 1) value = 239
		and: [(aString at: 2) value = 187
		and: [(aString at: 3) value = 191]]]) ifTrue: [i := 4].
	[i <= aString size] whileTrue: [
		c := aString at: i.
		(c = cr and: [i < aString size and: [(aString at: i + 1) = lf]])
			ifTrue: [out nextPut: cr. i := i + 2]
			ifFalse: [
				out nextPut: (c = lf ifTrue: [cr] ifFalse: [c]).
				i := i + 1]].
	text := out contents.
	position := 1.
	linesCountedTo := nil.
	path := pathString.
	categoriesRead := Set new
]

{ #category : 'accessing' }
TonelReader >> definedClass [
	^definedClass
]

{ #category : 'accessing' }
TonelReader >> fileType [
	"'Class', 'Extension' or 'Package', once the header has been read."
	^fileType
]

{ #category : 'accessing' }
TonelReader >> fileComment [
	"The comment at the top of the file, or nil.  For a Class file that is
	 the class comment; for an Extension file it belongs to the file and
	 nothing in the image keeps it, so TonelSource does, for the writer."
	^fileComment
]

{ #category : 'accessing' }
TonelReader >> categoriesRead [
	"The categories the file's methods of the class it names were under.

	 Of that class's only (Bugs08 COMP-18).  A file may hold methods of
	 other classes, and the categories they were under were counted here
	 too -- so an Object extension holding `Number >> x' in `*Zork' made
	 a reload remove every Object method in `*Zork' the file did not
	 have, which another package's file did, and TonelSource took the
	 file to own that category of Object's.  What the other classes'
	 methods were under is in methodsRead."
	^categoriesRead
]

{ #category : 'accessing' }
TonelReader >> methodsRead [
	"Every method the file held, in the file's order, each as
	 readMethodClassified: answers it: class name, class side, category,
	 source, line.  Empty until load has read them.  For TonelSource,
	 which has to know every class a file holds methods of and which
	 methods they are, not only the class the file names (Bugs08
	 COMP-18)."
	^methodsRead isNil ifTrue: [#()] ifFalse: [methodsRead]
]

{ #category : 'accessing' }
TonelReader >> packageName [
	"For a Package file, the name it declares; nil for any other kind.
	 Reads the header and no further: how TonelSource learns the name
	 of the package an extension file sits in."
	^self reading: [ | type header |
		self readComment.
		self skipSeparators.
		type := self readWord.
		type = 'Package'
			ifTrue: [
				header := self readSton.
				header at: 'name' ifAbsent: [nil]]
			ifFalse: [nil]]
]

{ #category : 'accessing' }
TonelReader >> classNameDeclared [
	"For a Class file, the name it defines, as a String; nil for any
	 other kind.  Reads the header and no further, and changes nothing in
	 the image: how RestServiceLoader learns which class a back-end file
	 would define before it lets the file define it, since loading a
	 Class file over a class of the image rebuilds that class (Bugs08
	 NET-26)."
	^self reading: [ | type header name |
		self readComment.
		self skipSeparators.
		type := self readWord.
		type = 'Class'
			ifTrue: [
				header := self readSton.
				name := header at: 'name' ifAbsent: [nil].
				name isNil ifFalse: [name asString]]
			ifFalse: [nil]]
]

{ #category : 'private - scanning' }
TonelReader >> atEnd [
	^position > text size
]

{ #category : 'private - scanning' }
TonelReader >> peek [
	^position > text size ifTrue: [nil] ifFalse: [text at: position]
]

{ #category : 'private - scanning' }
TonelReader >> next [
	| c |
	c := self peek.
	c notNil ifTrue: [position := position + 1].
	^c
]

{ #category : 'private - scanning' }
TonelReader >> lineNumber [
	"The line the position is on: one more than the carriage returns from
	 the first character to the one at the position.

	 Counted on from where the last question left off, and from the top
	 only when the position has gone back.  readMethodClassified: asks for
	 every method, to name its line in a compile error, and each answer
	 was counted from the top of the text -- written for fail:, the one
	 question on the way out -- so a read cost the methods times the
	 characters: 800 one-line methods took 22 s to parse and 1.3 s to
	 compile, and a REST server held its loader's lock, and every request
	 for any service, for the whole of it (Bugs08 COMP-23)."
	| upTo cr |
	upTo := position min: text size.
	(linesCountedTo isNil or: [linesCountedTo > upTo])
		ifTrue: [linesCountedTo := 0. linesCounted := 1].
	cr := Character cr.
	linesCountedTo + 1 to: upTo do: [:i |
		(text at: i) = cr ifTrue: [linesCounted := linesCounted + 1]].
	linesCountedTo := upTo.
	^linesCounted
]

{ #category : 'private - scanning' }
TonelReader >> fail: aString [
	"Refuse the file, naming it and the line the reading stopped on."
	^self refuse: path, ':', self lineNumber printString, ': ', aString
]

{ #category : 'private - scanning' }
TonelReader >> refuse: aString [
	"Signal a TonelError whose text is aString, and do not come back to
	 the read.

	 Every caller was written `^self fail: ...', taking the signal for the
	 end of the read, and a handler does end it, by unwinding.  But the
	 signal can return: an Error nobody handles is printed, its ensure:
	 blocks are run, and the signal answers nil -- what an -eval, a
	 -startup and a script under -serve do (Error>>
	 unhandledErrorDefaultAction).  The read then went on from the
	 refusal with nil.  readMethods, refused at a character
	 readMethodClassified: could not read, took the nil for a method and
	 read the same character again, for ever: 141,688 copies of one error
	 in forty seconds from an 11-line file (Bugs08 COMP-19).  So when the
	 signal comes back the read is abandoned: the entry point that began
	 it answers nil at once, through the block reading: left in abandon,
	 taken before the signal because the unhandled error's clean-up runs
	 reading:'s ensure: block before the signal returns.  The position is
	 put past the end as well, so that a scanning method driven from
	 outside any entry point ends rather than looping."
	| exit |
	exit := abandon.
	TonelError new signal: aString.
	position := text size + 1.
	exit isNil ifFalse: [exit value].
	^nil
]

{ #category : 'private - scanning' }
TonelReader >> reading: aBlock [
	"Answer what aBlock, a read of the text, answers -- or nil, if a
	 refusal's signal comes back to refuse: before the read is done (see
	 refuse:).  Each entry point that reads -- load, readBackHolding:,
	 classNameDeclared, packageName -- reads inside this.
	 The way out is set inside the block the ensure: protects, not before
	 it (Bugs10 SIDE-5): set first, an OutOfMemory or RecursionDepthExceeded
	 the VM raised at the closure or at the send of ensure: left abandon
	 holding a `^' into a method that had already returned, for the next
	 refusal outside a read to take."
	| outer |
	outer := abandon.
	^[abandon := [^nil]. aBlock value] ensure: [abandon := outer]
]

{ #category : 'private - scanning' }
TonelReader >> skipWhiteSpace [
	[self atEnd not and: [self peek isSeparator]] whileTrue: [position := position + 1]
]

{ #category : 'private - scanning' }
TonelReader >> skipSeparators [
	"Past white space and comments: a comment stands wherever white space
	 may, as tonel.c's SRC_skip_separators reads it.  This skipped white
	 space only, so a comment between two methods -- which the bootstrap
	 skipped, and two library files hold (Kernel-Protocol's Date and
	 Fraction extensions) -- reached readMethodClassified: as a class name
	 and the file was refused here and loaded there (Bugs08 COMP-19).
	 A comment that does not end is refused, as it is inside a method."
	[self skipWhiteSpace.
	 self peek = $"] whileTrue: [self readQuoted: $"]
]

{ #category : 'private - scanning' }
TonelReader >> readQuoted: quote [
	"The text between two quote characters, with a doubled quote inside
	 answering one.  The opening quote is the current character."
	| out c |
	self next.
	out := WriteStream on: (String new: 64).
	[(c := self next) isNil ifTrue: [^self fail: 'a ', (String with: quote), ' is not closed'].
	 c = quote and: [self peek ~= quote]] whileFalse: [
		(c = quote and: [self peek = quote]) ifTrue: [self next].
		out nextPut: c].
	^out contents
]

{ #category : 'private - scanning' }
TonelReader >> readComment [
	"The comment before the header, or nil when there is none.  Of
	 several, the last, as tonel.c takes it (SRC_take_comment): it read
	 the first, and the second was `not a Tonel file' (Bugs08 COMP-19)."
	| comment |
	[self skipWhiteSpace.
	 self peek = $"] whileTrue: [comment := self readQuoted: $"].
	^comment
]

{ #category : 'private - scanning' }
TonelReader >> readWord [
	| out |
	out := WriteStream on: (String new: 32).
	[self atEnd not and: [self peek isLetter or: [self peek isDigit or: [self peek = $_]]]]
		whileTrue: [out nextPut: self next].
	^out contents
]

{ #category : 'private - ston' }
TonelReader >> readStonSymbol [
	"A bare STON symbol or word -- a key after #, a symbol value, true --
	 read as the bootstrap reads one (src/compiler/source.c, ston_scalar):
	 letters, digits and _ : - . + * @ /.  A colon is part of it, as it is
	 of #at:put:, so `{ #category:'tight' }' has the key category: and no
	 separator, and is refused here as the bootstrap refuses it (Bugs10
	 COMP-10).  This reader stopped the key at the colon and loaded the
	 file, so a file hand-written that way worked through TonelSource and
	 a back end's loader and then stopped the next bootstrap that took it
	 in; and a symbol value with colons in it was read short."
	| out |
	out := WriteStream on: (String new: 32).
	[self atEnd not and: [self peek isLetter or: [self peek isDigit
		or: ['_:-.+*@/' includes: self peek]]]]
			whileTrue: [out nextPut: self next].
	^out contents
]

{ #category : 'private - ston' }
TonelReader >> readSton [
	"A STON object: `{ #key : value, ... }' as a Dictionary from key
	 Strings to values.  Only what a Tonel header holds: symbols,
	 strings, lists of them, numbers and the three constants."
	| dict key |
	dict := Dictionary new.
	self skipSeparators.
	self peek = ${ ifFalse: [^self fail: 'expected {'].
	self next.
	[self skipSeparators.
	 self peek = $}] whileFalse: [
		self peek = $# ifFalse: [^self fail: 'expected #key'].
		self next.
		key := self readStonSymbol.
		self skipSeparators.
		self peek = $: ifFalse: [^self fail: 'expected : after #', key].
		self next.
		dict at: key put: self readStonValue.
		self skipSeparators.
		self peek = $, ifTrue: [self next]].
	self next.
	^dict
]

{ #category : 'private - ston' }
TonelReader >> readStonValue [
	| c |
	self skipSeparators.
	c := self peek.
	c isNil ifTrue: [^self fail: 'a value is missing'].
	c = $' ifTrue: [^self readQuoted: $'].
	c = $# ifTrue: [
		self next.
		self peek = $' ifTrue: [^self readQuoted: $'].
		^self readStonSymbol].
	c = $[ ifTrue: [^self readStonList].
	c = ${ ifTrue: [^self readSton].
	c isDigit ifTrue: [^self readWord asNumber].
	c isLetter ifTrue: [ | word |
		word := self readStonSymbol.
		word = 'true' ifTrue: [^true].
		word = 'false' ifTrue: [^false].
		word = 'nil' ifTrue: [^nil].
		^word].
	^self fail: 'unexpected ', (String with: c), ' in a value'
]

{ #category : 'private - ston' }
TonelReader >> readStonList [
	| items |
	items := OrderedCollection new.
	self next.
	[self skipSeparators.
	 self peek = $]] whileFalse: [
		items add: self readStonValue.
		self skipSeparators.
		self peek = $, ifTrue: [self next]].
	self next.
	^items asArray
]

{ #category : 'private - methods' }
TonelReader >> skipQuotedInBody: quote [
	"Inside a body: past a string or comment, doubled quotes included."
	self next.
	[self atEnd ifTrue: [^self fail: 'a method body is not closed'].
	 self peek = quote and: [position + 1 > text size or: [(text at: position + 1) ~= quote]]]
		whileFalse: [
			(self peek = quote) ifTrue: [self next].
			self next].
	self next
]

{ #category : 'private - methods' }
TonelReader >> skipLiteralArray [
	"Past `#( ... )', which has bracket rules of its own: strings,
	 comments and characters inside it, and nested parentheses."
	| parens |
	parens := 0.
	self next.				"the #"
	[self atEnd ifTrue: [^self fail: 'a literal array is not closed'].
	 self peek = $$ ifTrue: [self next. self next]
	 ifFalse: [
		(self peek = $" or: [self peek = $']) ifTrue: [self skipQuotedInBody: self peek]
		ifFalse: [
			self peek = $( ifTrue: [parens := parens + 1].
			self peek = $) ifTrue: [
				parens := parens - 1.
				self next.
				parens = 0 ifTrue: [^self]]
			ifFalse: [self next]]].
	 true] whileTrue
]

{ #category : 'private - methods' }
TonelReader >> readBody [
	"The text between the opening bracket, which is the current character,
	 and the bracket that balances it; neither bracket is answered."
	| depth start c |
	depth := 0.
	start := position + 1.
	[self atEnd ifTrue: [^self fail: 'a method body is not closed'].
	 c := self peek.
	 c = $$ ifTrue: [self next. self next]
	 ifFalse: [
		(c = $" or: [c = $']) ifTrue: [self skipQuotedInBody: c]
		ifFalse: [
			(c = $# and: [position < text size and: [(text at: position + 1) = $(]])
				ifTrue: [self skipLiteralArray]
				ifFalse: [
					c = $[ ifTrue: [depth := depth + 1].
					c = $] ifTrue: [
						depth := depth - 1.
						depth = 0 ifTrue: [
							self next.
							^text copyFrom: start to: position - 2]].
					self next]]].
	 true] whileTrue
]

{ #category : 'private - methods' }
TonelReader >> readMethodClassified: category [
	"`Foo >> pattern [ body ]' or `Foo class >> pattern [ body ]', as an
	 Array: class name, class side, category, source, line -- to be
	 compiled once the whole file has been read and the class defined."
	| className classSide pattern body source line |
	self skipSeparators.
	className := self readWord.
	className isEmpty ifTrue: [^self fail: 'expected a class name before >>'].
	self skipSeparators.
	classSide := false.
	(text size >= (position + 4) and: [(text copyFrom: position to: position + 4) = 'class'
		and: [position + 5 > text size or: [(text at: position + 5) isLetter not]]])
			ifTrue: [classSide := true. position := position + 5. self skipSeparators].
	(text size >= (position + 1) and: [(text copyFrom: position to: position + 1) = '>>'])
		ifFalse: [^self fail: 'expected >> after ', className].
	position := position + 2.
	self skipSeparators.
	pattern := WriteStream on: (String new: 64).
	[self atEnd not and: [self peek ~= $[]] whileTrue: [pattern nextPut: self next].
	self atEnd ifTrue: [^self fail: 'expected [ to open the body of ', pattern contents].
	pattern := pattern contents trimmed.
	line := self lineNumber.
	body := self readBody.
	source := pattern, (String with: Character cr), body.
	^Array with: className with: classSide with: category with: source with: line
]

{ #category : 'private - methods' }
TonelReader >> selectorOf: source [
	"The selector a method source's pattern names, or nil if it names
	 none: read from the pattern's words, as TonelWriter reads them to
	 write the `Class >> pattern [' line (Scanner>>patternTokensIn:), so
	 that what the writer wrote and what this finds in it are one reading.

	 It was read by splitting the first line at white space, which takes
	 `with:x and:y' -- no space after either colon, and legal -- for the
	 binary selector #with:x.  removeMethodsNotIn:from: asks this which
	 selectors the file still has, so a reload of a file holding that
	 method removed with:and: from the class as no longer in it, and said
	 nothing (Bugs5 COMP-3).  Then it was read by the image's own Parser,
	 for which an underscore is the assignment arrow: a Pharo-ported
	 `simulate_vmMilliseconds: x' named #simulate, and a reload of the
	 file that holds it -- once the writer could write it -- would have
	 installed the method and then removed it as not in the file (Bugs6
	 COMP-14)."
	| tokens selector |
	tokens := [Scanner new patternTokensIn: source] on: Error do: [:e | e return: nil].
	(tokens isNil or: [tokens isEmpty or: [tokens first isEmpty]]) ifTrue: [^nil].
	tokens first last = $: ifFalse: [^tokens first asSymbol].
	selector := WriteStream on: (String new: 32).
	1 to: tokens size by: 2 do: [:i | selector nextPutAll: (tokens at: i)].
	^selector contents asSymbol
]

{ #category : 'private - methods' }
TonelReader >> targetOf: aMethodArray substituting: aClassOrNil for: aSymbol [
	"The class or metaclass a method read by readMethodClassified: is
	 for, with aClassOrNil standing in for the class named aSymbol -- the
	 scratch class of a reshaping, or nil when there is none."
	| target |
	target := ((aMethodArray at: 1) asSymbol = aSymbol and: [aClassOrNil notNil])
		ifTrue: [aClassOrNil]
		ifFalse: [Smalltalk at: (aMethodArray at: 1) asSymbol
			ifAbsent: [^self fail: (aMethodArray at: 1), ' is not a class in this image']].
	^(aMethodArray at: 2) ifTrue: [target class] ifFalse: [target]
]

{ #category : 'private - methods' }
TonelReader >> compile: aMethodArray for: aBehavior [
	"Compile one method read by readMethodClassified: for aBehavior WITHOUT
	 installing it, with this reader as the compiler's requestor so that
	 an error is a TonelError and not a window.  Answer an Array of what
	 install: needs: the behavior, the selector, the CompiledMethod, the
	 source and the category."
	| selector method |
	currentSource := aMethodArray at: 4.
	currentLine := aMethodArray at: 5.
	aBehavior
		compileOnly: currentSource
		notifying: self
		trailer: #(0 0 0)
		ifFail: [^self fail: 'could not compile ', (self selectorOf: currentSource) printString]
		into: [:sel :m | selector := sel. method := m].
	^Array with: aBehavior with: selector with: method with: currentSource with: (aMethodArray at: 3)
]

{ #category : 'private - methods' }
TonelReader >> compileAll: methods substituting: aClassOrNil for: aSymbol [
	"Every method in the file compiled and none installed, in the file's
	 order; the first that does not compile raises, and the image is as
	 it was."
	^methods collect: [:each |
		self compile: each for: (self targetOf: each substituting: aClassOrNil for: aSymbol)]
]

{ #category : 'private - methods' }
TonelReader >> installAll: compiledMethods [
	"Install what compileAll:substituting:for: answered, through the layer
	 below the write-back hook: every source logged first, and only then
	 every method installed.  Logging a source is the step that can still
	 fail once everything has compiled -- the changes file past the four
	 megabytes a method's trailer can point into -- and a failure halfway
	 through installing used to leave part of the file's methods in the
	 class and the rest not (Bugs5 FILES-3).  Sources logged before the
	 one refused stay in the changes file with nothing pointing at them,
	 which costs space and changes no class.

	 Both loops under one hold of the source-file lock (Bugs11 FILES-1).
	 Each putSource: took the lock and let it go, and the installs came
	 after them all, holding nothing, so a condenseChanges on another
	 worker could run between any two: it moves only the methods it finds
	 in a method dictionary, and this file's were logged and not yet
	 installed, so they were installed pointing into the changes file the
	 condense had just replaced.  A service loaded on its first request
	 beside a condense got a class whose sources read as other methods'
	 text (826 methods in a load beside 30 condenses), and every later
	 condense stopped at one of them.  Held across both loops, the lock
	 keeps a condense out until every method is where it looks; the
	 compiles, the long part, are done before this is sent."
	LibraryLocks holdingSources: [
		compiledMethods do: [:each |
			(each at: 3)
				putSource: (each at: 4) asString
				class: (each at: 1)
				category: (each at: 5)
				inFile: 2].
		compiledMethods do: [:each |
			(each at: 1)
				basicInstall: (each at: 3)
				selector: (each at: 2)
				classified: (each at: 5)]]
]

{ #category : 'compiler requestor' }
TonelReader >> insertAndSelect: aString at: anInteger [
	"What Compiler>>notify:at: sends its requestor for a syntax error.

	 The requestor the compiler expects is a text editor, which would show
	 the message in the code and let the user fix it.  There is no user
	 here: a Tonel file is being read for a server, and a syntax error
	 with nobody to tell would open a notifier window and suspend the
	 process -- which is what happened, and is why this reader is the
	 requestor rather than nil.  The error becomes a TonelError that names
	 the file, the method and the character."

	| pattern |
	pattern := currentSource copyFrom: 1 to: ((currentSource indexOf: Character cr) - 1 max: 0).
	^self refuse: path, ':', currentLine printString, ': in ', pattern, ': ',
		aString, ' at character ', anInteger printString
]

{ #category : 'compiler requestor' }
TonelReader >> editor [
	"What Parser>>editor asks its requestor for: the thing it will send
	 selectFrom:to: to, and offer menus through.  This reader is its own
	 editor, so that an undeclared variable reaches selectFrom:to: below
	 and raises.

	 It was not always answered.  Without it the Parser's `requestor
	 editor' was a doesNotUnderstand:, and what an unhandled one answers
	 differs between the bootstrap process (nil, so the Parser went on as
	 if there were no editor) and an image read back from disk (not nil,
	 so the Parser took the answer for an editor).  That is how a service
	 sending a selector defined later in its own file loaded in every test
	 and failed on the server; lib/Tonel/Parser.extension.st has the rest."
	^self
]

{ #category : 'compiler requestor' }
TonelReader >> internsNewSelectors [
	"Yes: a selector no method has yet is interned as written, not put to
	 a menu (Parser>>makeNewSymbol:startingAt:).  A file being loaded
	 sends selectors defined later in the file, or in files not loaded
	 yet, as the ordinary case; there is no user to ask, and a typo is a
	 doesNotUnderstand: at run time, as it would be anywhere."
	^true
]

{ #category : 'compiler requestor' }
TonelReader >> selectFrom: start to: end [
	"What the Parser sends its editor for an undeclared variable, just
	 before the Encoder offers a menu of ways to declare it.  A menu is a
	 question for a user, and a service file with a name in it that the
	 image does not know is a mistake in the file; raising here, before
	 the menu, is how the file's author is told.  (A selector nobody has
	 defined does not come this way: internsNewSelectors.)"

	| name |
	name := (start between: 1 and: currentSource size) & (end between: start and: currentSource size)
		ifTrue: [currentSource copyFrom: start to: end]
		ifFalse: ['a variable'].
	^self refuse: path, ':', currentLine printString, ': ', name, ' is undeclared'
]

{ #category : 'compiler requestor' }
TonelReader >> text [
	"The source the compiler is working on, as an editor would answer it."
	^currentSource
]

{ #category : 'private - definitions' }
TonelReader >> define: header comment: commentOrNil as: aSymbol [
	"Make, or remake, the class the header describes, under the name
	 aSymbol -- the header's own, or the scratch name a reshaping compiles
	 against first.  Answer the class.

	 Through the definition messages below the write-back hook, and never
	 through subclass:..., because a load holds TonelSource's lock and the
	 hook wants it.  The two shapes the 1983 messages have no word for --
	 weak and ephemeron -- are the variable and the plain shape with the
	 bit set afterwards; lib/Kernel-Protocol's Class>>weakSubclass:... is
	 the same thing for the Browser.  A header with no #type of its own
	 under a weak or an ephemeron class asks for that class's bit (see
	 typeIn:under:)."
	| superName superclass ivars cvars civars pools type category class |
	superName := header at: 'superclass' ifAbsent: ['nil'].
	superclass := superName = 'nil' ifTrue: [nil] ifFalse: [
		Smalltalk at: superName asSymbol ifAbsent: [^self fail: superName, ' is not a class in this image']].
	ivars := self namesFrom: (header at: 'instVars' ifAbsent: [header at: 'slots' ifAbsent: [#()]]).
	cvars := self namesFrom: (header at: 'classVars' ifAbsent: [#()]).
	civars := self namesFrom: (header at: 'classInstVars' ifAbsent: [#()]).
	pools := self namesFrom: (header at: 'pools' ifAbsent: [#()]).
	category := header at: 'category' ifAbsent: [header at: 'package' ifAbsent: ['Unclassified']].
	superclass isNil ifTrue: [^self fail: 'a class with no superclass cannot be made at run time'].
	type := self typeIn: header under: superclass.
	class := type = 'bytes'
		ifTrue: [superclass variableByteSubclass: aSymbol instanceVariableNames: ivars
					classVariableNames: cvars poolDictionaries: pools category: category]
		ifFalse: [type = 'variable'
			ifTrue: [superclass variableSubclass: aSymbol instanceVariableNames: ivars
					classVariableNames: cvars poolDictionaries: pools category: category]
			ifFalse: [type = 'words'
				ifTrue: [superclass variableWordSubclass: aSymbol instanceVariableNames: ivars
					classVariableNames: cvars poolDictionaries: pools category: category]
				ifFalse: [type = 'weak'
					ifTrue: [superclass weakSubclass: aSymbol instanceVariableNames: ivars
						classVariableNames: cvars poolDictionaries: pools category: category]
					ifFalse: [
						(type = 'normal' or: [type = 'ephemeron'])
							ifFalse: [^self fail: 'a #type of ', type printString, ' cannot be made at run time'].
						class := superclass basicSubclass: aSymbol instanceVariableNames: ivars
							classVariableNames: cvars poolDictionaries: pools category: category.
						type = 'ephemeron' ifTrue: [class beEphemeron].
						class]]]].
	"The definition messages carry a weak or ephemeron bit the class
	 already has (Behavior>>format:variable:words:pointers:); a header
	 that no longer asks for one is obeyed.  One with no #type under a
	 weak class asks for weak, so a file loaded twice makes one shape."
	(type = 'weak' or: [type = 'ephemeron']) ifFalse: [class beStrong].
	class class instanceVariableNames: civars.
	commentOrNil notNil ifTrue: [class comment: commentOrNil].
	^class
]

{ #category : 'private - definitions' }
TonelReader >> header: header describesShapeOf: aClass [
	"Whether the header asks for exactly the shape aClass has: the same
	 superclass, instance, class and class-instance variables, pools and
	 #type.  When it does, the file's methods can be compiled against the
	 class as it is and installed with nothing redefined first."
	| superName type wanted |
	superName := header at: 'superclass' ifAbsent: ['nil'].
	(aClass superclass notNil and: [aClass superclass name = superName]) ifFalse: [^false].
	(self namesFrom: (header at: 'instVars' ifAbsent: [header at: 'slots' ifAbsent: [#()]]))
		= (self namesFrom: aClass instVarNames) ifFalse: [^false].
	(self sortedNamesFrom: (header at: 'classVars' ifAbsent: [#()]))
		= (self sortedNamesFrom: aClass classVarNames) ifFalse: [^false].
	(self namesFrom: (header at: 'classInstVars' ifAbsent: [#()]))
		= (self namesFrom: aClass class instVarNames) ifFalse: [^false].
	(self sortedNamesFrom: (header at: 'pools' ifAbsent: [#()]))
		= (self sortedNamesFrom: (aClass sharedPools collect: [:pool | Smalltalk keyAtValue: pool]))
			ifFalse: [^false].
	type := self typeIn: header under: aClass superclass.
	wanted := type = 'normal' ifTrue: [nil] ifFalse: [type].
	^(TonelWriter typeOf: aClass) = wanted
]

{ #category : 'private - definitions' }
TonelReader >> typeIn: header under: superclass [
	"The #type the header asks for: its own, or, when it names none, a
	 weak or an ephemeron superclass's -- 'normal' otherwise.

	 A class under WeakArray is weak and one under an ephemeron class an
	 ephemeron unless its definition says otherwise, as its indexed shape
	 is inherited, and as in Pharo, whose class builder takes the
	 superclass's layout when a definition names none (Bugs08 KERNB-17).
	 Read as 'normal', a header with no #type under WeakArray made a
	 strong class -- define:comment:as: sent it beStrong -- so the
	 subclass held on to everything it was made to let go.  The
	 bootstrap's loader reads such a header the same way (src/boot/
	 bootstrap.c, resolve_ivars), and TonelWriter writes #type weak for
	 any weak class, inherited or not.  A header that says 'normal' is
	 read as one that says nothing, as the bootstrap reads it, so that
	 the two readers agree.  And one that says 'variable' under
	 WeakArray asks for a strong variable class, and gets one."
	| type |
	type := header at: 'type' ifAbsent: ['normal'].
	(type = 'normal' and: [superclass notNil]) ifFalse: [^type].
	(superclass isVariable and: [superclass isWeak]) ifTrue: [^'weak'].
	(superclass isVariable not and: [superclass isEphemeron]) ifTrue: [^'ephemeron'].
	^type
]

{ #category : 'private - definitions' }
TonelReader >> sortedNamesFrom: aCollection [
	"The names in a collection of Strings or Symbols, sorted, as one
	 String, for comparing two sets of them."
	^self namesFrom: (aCollection collect: [:each | each asString]) asSortedCollection asArray
]

{ #category : 'private - definitions' }
TonelReader >> namesFrom: anArray [
	"A list of names as the space-separated String the 1983 definition
	 messages take."
	| out |
	out := WriteStream on: (String new: 64).
	anArray do: [:each | out nextPutAll: each asString] separatedBy: [out nextPut: $ ].
	^out contents
]

{ #category : 'private - definitions' }
TonelReader >> removeMethodsNotIn: methods from: aClass [
	"The file is the whole truth about the class's own methods: what it no
	 longer says, the class no longer has.  A method in a starred category
	 is another package's extension or a trait's, with a file of its own,
	 and is left alone.  Done BEFORE the class is redefined, because a
	 redefinition that drops a class variable refuses while a method still
	 names it -- and that method is exactly the one the file dropped too.
	 Through the layer below the write-back hook."
	| keep classKeep |
	keep := Set new.
	classKeep := Set new.
	methods do: [:m |
		((m at: 1) = aClass name) ifTrue: [ | selector |
			selector := self selectorOf: (m at: 4).
			selector notNil ifTrue: [((m at: 2) ifTrue: [classKeep] ifFalse: [keep]) add: selector]]].
	"The loader's `new ^super new initialize' is no file's, so no file
	 holds it, and taking it away as a method the file dropped made a
	 reload of an UNCHANGED file a class that no longer initializes:
	 after reading lib/Concurrency/Mutex.class.st back in, `Mutex new
	 critical: [3]' sent wait to nil, and every subclass that relies on
	 an ancestor's synthesized new (Bugs08 COMP-8) went with it (Bugs09
	 COMP-1).  It stays; settleInitializingNewOf: decides, once the
	 class is defined, whether it is still wanted."
	(TonelWriter new isSynthesized: #new of: aClass class) ifTrue: [classKeep add: #new].
	self removeFrom: aClass allBut: keep in: [:category | TonelWriter isOwnCategory: category].
	self removeFrom: aClass class allBut: classKeep in: [:category | TonelWriter isOwnCategory: category]
]

{ #category : 'private - definitions' }
TonelReader >> removeExtensionMethodsNotIn: methods from: aClass [
	"An Extension file is the whole truth about the class's methods under
	 the starred categories it used: a method in one of those that the
	 file no longer has is removed.  Only the starred ones -- a plain
	 category in an extension file is a mistake in the file, and taking
	 the class's own methods away for it would be worse."
	| keep classKeep mine |
	keep := Set new.
	classKeep := Set new.
	methods do: [:m |
		((m at: 1) = aClass name) ifTrue: [ | selector |
			selector := self selectorOf: (m at: 4).
			selector notNil ifTrue: [((m at: 2) ifTrue: [classKeep] ifFalse: [keep]) add: selector]]].
	mine := [:category | (TonelWriter isOwnCategory: category) not and: [categoriesRead includes: category]].
	self removeFrom: aClass allBut: keep in: mine.
	self removeFrom: aClass class allBut: classKeep in: mine
]

{ #category : 'private - definitions' }
TonelReader >> removeFrom: aBehavior allBut: selectors in: categoryBlock [
	"Remove every method of aBehavior whose category categoryBlock accepts
	 and whose selector is not in selectors."
	| organization |
	organization := aBehavior organization.
	organization categories do: [:category |
		(categoryBlock value: category asString) ifTrue: [
			((organization listAtCategoryNamed: category) reject: [:s | selectors includes: s])
				do: [:s | aBehavior basicRemoveSelector: s]]]
]

{ #category : 'reading back' }
TonelReader class >> refusalReading: aString named: pathString holding: pairs [
	"The reason aString -- the text of a Tonel file TonelWriter has just
	 made from the image, about to be written to pathString -- would not
	 read back as exactly the methods it was written from, or nil when it
	 would.  pairs are what the writer wrote, an Array of behavior and
	 selector for each method.  Nothing is installed or removed: the text
	 is read, every method in it is compiled against its class and the
	 selectors compiled are compared with the ones written, and the image
	 is as it was.

	 For TonelSource>>writeBack:, which refuses to write a file this
	 answers a reason for.  The writer once wrote `Wb >> simulate [' for
	 simulate_vmMilliseconds: and the file never loaded again, with the
	 original text gone from the disk (Bugs6 COMP-14); a writer fault of
	 the same family wrote the start of the body into the pattern (Bugs5
	 COMP-3) and a bracket inside a pattern comment (FILES-12).  Each of
	 them is a text that does not read back, and reading it back before
	 it goes to the disk is the one check that catches the family."
	^[(self new setText: aString path: pathString) readBackHolding: pairs. nil]
		on: TonelError do: [:e | e return: e messageText]
]

{ #category : 'reading back' }
TonelReader >> readBackHolding: pairs [
	"The read of load, up to the point of acting, and then the comparison
	 refusalReading:named:holding: describes.  A Class file's header must
	 describe the shape the class has -- the writer took it from the
	 class, so anything else is a writer fault -- or a reload would
	 reshape the class rather than refresh it."
	^self reading: [ | type header methods name class compiled found |
		self readComment.
		self skipSeparators.
		type := self readWord.
		type isEmpty ifTrue: [^self fail: 'not a Tonel file'].
		header := self readSton.
		(type = 'Class' or: [type = 'Extension']) ifFalse: [^self fail: 'unknown Tonel type ', type].
		name := header at: 'name' ifAbsent: [^self fail: 'a Tonel ', type, ' has no #name'].
		class := Smalltalk at: name asSymbol ifAbsent: [^self fail: name, ' is not a class in this image'].
		(type = 'Class' and: [(self header: header describesShapeOf: class) not])
			ifTrue: [^self fail: 'the header does not describe the shape ', name, ' has'].
		methods := self readMethods.
		compiled := self compileAll: methods substituting: nil for: name asSymbol.
		found := compiled collect: [:each | Array with: (each at: 1) with: (each at: 2)].
		pairs do: [:pair |
			(found includes: pair) ifFalse: [
				^self fail: (pair at: 1) name, '>>', (pair at: 2), ' does not read back as it was written']].
		found size = pairs size ifFalse: [
			^self fail: 'read back ', found size printString, ' methods where ', pairs size printString, ' were written']]
]

{ #category : 'loading' }
TonelReader >> load [
	"Read the whole file, then act on it.  Answer the class defined or
	 extended, or nil for a Package.  The class comment says what is
	 promised: every method compiles before any is installed or removed;
	 and a refusal nobody handles ends the load there, answering nil.

	 Whether the class's new sends initialize is asked before the file
	 acts as well as after, because the answer is inherited: when the load
	 changes it, every subclass whose new comes down from this class is
	 decided again (settleSubclassesOf:initializedBefore:, Bugs10 COMP-5)."
	^self reading: [ | comment type header methods name prior before |
		comment := self readComment.
		self skipSeparators.
		type := self readWord.
		type isEmpty ifTrue: [^self fail: 'not a Tonel file'].
		header := self readSton.
		fileType := type.
		fileComment := comment.
		type = 'Package' ifTrue: [^nil].
		(type = 'Class' or: [type = 'Extension']) ifFalse: [^self fail: 'unknown Tonel type ', type].
		name := header at: 'name' ifAbsent: [^self fail: 'a Tonel ', type, ' has no #name'].
		methods := self readMethods.
		methodsRead := methods asArray.
		methods do: [:each | (each at: 1) asSymbol = name asSymbol ifTrue: [categoriesRead add: (each at: 3)]].
		prior := Smalltalk at: name asSymbol ifAbsent: [nil].
		before := (prior isKindOf: Behavior)
			ifTrue: [self newInitializes: prior]
			ifFalse: [nil].
		type = 'Class'
			ifTrue: [self loadClass: header comment: comment methods: methods]
			ifFalse: [self loadExtension: name asSymbol methods: methods].
		self settleSubclassesOf: definedClass initializedBefore: before.
		definedClass]
]

{ #category : 'loading' }
TonelReader >> readMethods [
	"Every method after the header, each with the category of the
	 `{ #category : ... }' before it, as readMethodClassified: answers
	 them."
	| methods |
	methods := OrderedCollection new.
	[self skipSeparators.
	 self atEnd] whileFalse: [ | category |
		category := ''.
		self peek = ${ ifTrue: [
			category := (self readSton at: 'category' ifAbsent: ['']) asString.
			self skipSeparators].
		self atEnd ifFalse: [methods add: (self readMethodClassified: category)]].
	^methods
]

{ #category : 'loading' }
TonelReader >> loadClass: header comment: comment methods: methods [
	"A Class file: new, or a redefinition into the same shape, or into a
	 new one.  Each is arranged so that a method that will not compile
	 changes nothing."
	| name old traits |
	name := (header at: 'name') asSymbol.
	traits := header at: 'traits' ifAbsent: [nil].
	(traits notNil and: [traits asString isEmpty not])
		ifTrue: [^self fail: name, ' names a trait, and only the bootstrap can flatten one: load it through a profile'].
	old := Smalltalk at: name ifAbsent: [nil].
	old isNil ifTrue: [^self defineNew: header comment: comment methods: methods as: name].
	(old isKindOf: Behavior)
		ifFalse: [^self fail: name, ' is a global that is not a class'].
	(self header: header describesShapeOf: old)
		ifTrue: [self redefine: old inPlaceFrom: header comment: comment methods: methods]
		ifFalse: [self redefine: old reshapedFrom: header comment: comment methods: methods].
	self settleInitializingNewOf: definedClass
]

{ #category : 'loading' }
TonelReader >> settleInitializingNewOf: aClass [
	"Give aClass the class-side `new ^super new initialize' the bootstrap
	 gives a package class -- src/boot/bootstrap.c,
	 synthesize_initializing_new, by the same rule -- or take a synthesized
	 one away that is no longer wanted.

	 The bootstrap writes that method into every class of a package that
	 has no class-side new of its own and inherits none that sends
	 initialize, because 1983's new is basicNew alone and Pharo code,
	 which this library is written in, expects new to initialize.  This
	 reader made none, so the one file gave two different classes: read
	 by the bootstrap, `Fresh new count' answered 1; read here, as a
	 server reads every back-end class and TonelSource reads any file
	 again, nil -- initialize never ran (Bugs09 COMP-1).

	 A new of the class's own that the file wrote is left alone.  A
	 synthesized one is taken away again when the new the class inherits
	 has come to send initialize itself, as wrapping that new runs
	 initialize once more per level (Bugs08 COMP-8).  The method goes in
	 through the same layer as the file's own methods, below the
	 write-back hook, and TonelWriter and TonelSource leave it out of the
	 file by its comment, as they do the bootstrap's."
	| own |
	own := (aClass class includesSelector: #new)
		ifTrue: [aClass class compiledMethodAt: #new]
		ifFalse: [nil].
	(own notNil and: [(TonelWriter new isSynthesized: #new of: aClass class) not])
		ifTrue: [^self].
	(self inheritedNewInitializes: aClass)
		ifTrue: [
			own notNil ifTrue: [aClass class basicRemoveSelector: #new].
			^self].
	own notNil ifTrue: [^self].
	(aClass canUnderstand: #initialize) ifFalse: [^self].
	self installAll: (Array with: (self
		compile: (Array
			with: aClass name asString
			with: true
			with: 'instance creation'
			with: self class synthesizedNewSource
			with: 0)
		for: aClass class))
]

{ #category : 'loading' }
TonelReader >> inheritedNewInitializes: aClass [
	"Whether the class-side new aClass inherits already sends initialize:
	 the nearest superclass with a class-side new of its own decides --
	 its new names #initialize (a synthesized one, `^self basicNew
	 initialize', 1983's `^super new initialize' in View), or names #new
	 and so goes on to the new above it.  A new that names neither, such
	 as 1983's HashedCollection class>>new, `^self new: 10', answers no.
	 The question src/boot/bootstrap.c's inherited_new_initializes asks,
	 the same way: new is a special selector, so only `super new' puts it
	 among a method's literals."
	^aClass superclass notNil and: [self newInitializes: aClass superclass]
]

{ #category : 'loading' }
TonelReader >> newInitializes: aClass [
	"Whether `aClass new' sends initialize: inheritedNewInitializes:'s
	 walk, begun at aClass itself rather than above it, so that its own
	 new, when it has one, is the first asked."
	| class method |
	class := aClass.
	[class notNil] whileTrue: [
		(class class includesSelector: #new) ifTrue: [
			method := class class compiledMethodAt: #new.
			(method refersToLiteral: #initialize) ifTrue: [^true].
			(method refersToLiteral: #new) ifFalse: [^false]].
		class := class superclass].
	^false
]

{ #category : 'loading' }
TonelReader >> settleSubclassesOf: aClass initializedBefore: aBooleanOrNil [
	"Decide again, by settleInitializingNewOf:'s rule, every subclass of
	 aClass whose class-side new comes down from it, when the file just
	 read has changed whether aClass's new sends initialize.
	 aBooleanOrNil is the answer before the file acted, nil for a class
	 the image did not have.

	 The rule is per class but its answer is inherited, and deciding it
	 for the class read alone left the subclasses -- whose files did not
	 change and were not read -- with the decision made against the
	 superclass the file used to describe (Bugs10 COMP-5).  A base
	 class's file that dropped its plain `new ^self basicNew' gave the
	 base the synthesized new, and the subclass kept its own synthesized
	 one over it: initialize twice per instance, the doubling Bugs08
	 COMP-8 removed.  A base class's file that gained a plain new left
	 the subclass, which had none of its own because it inherited the
	 synthesized one, with a new that never sends initialize: every
	 variable its initialize sets stayed nil.  Reading the same files
	 fresh, or bootstrapping them, initializes once; a service hierarchy
	 re-read file by file as it changes (TonelSource, RestServiceLoader)
	 is where the two came apart.

	 Breadth first, parents before children, as the bootstrap goes
	 shallowest first, because a parent's decision is its children's
	 inheritance.  A subclass with a new of its own that ends the walk --
	 one that sends initialize, the synthesized one included, or one
	 that does not go on to `super new' -- keeps its subclasses' answers
	 as they were, and the walk does not go below it.

	 Nothing is done when the answer did not change, so a reload of an
	 unchanged file touches no other class, and a class the image did
	 not get from a file (a chunk class, one made in the Browser) is
	 given a synthesized new only when its new used to send initialize
	 and has just stopped: it keeps the behaviour it had."
	| queue |
	(aBooleanOrNil isNil or: [aClass isNil]) ifTrue: [^self].
	(self newInitializes: aClass) = aBooleanOrNil ifTrue: [^self].
	queue := OrderedCollection new.
	queue addAll: aClass subclasses.
	[queue isEmpty] whileFalse: [ | each own |
		each := queue removeFirst.
		self settleInitializingNewOf: each.
		own := (each class includesSelector: #new)
			ifTrue: [each class compiledMethodAt: #new]
			ifFalse: [nil].
		(own isNil or: [(own refersToLiteral: #new) and: [(own refersToLiteral: #initialize) not]])
			ifTrue: [queue addAll: each subclasses]]
]

{ #category : 'loading' }
TonelReader class >> synthesizedNewSource [
	"The source of the class-side new the loader gives a class that
	 defines initialize and no new, word for word and line end for line
	 end what src/boot/bootstrap.c's synthesize_initializing_new compiles:
	 its comment is the marker TonelWriter>>isSynthesized:of: looks for,
	 and the three must change together."
	^'new' , (String with: Character cr with: Character tab),
		'"Synthesized by the loader: this class defines initialize and no new."',
		(String with: Character cr with: Character tab), '^super new initialize'
]

{ #category : 'loading' }
TonelReader >> defineNew: header comment: comment methods: methods as: name [
	"A class the image has not got: defined, its methods compiled against
	 it, and taken out again -- removeFromSystem, which is what the
	 Browser's `remove class' does -- if one of them fails, or if their
	 sources cannot be logged, so that a bad file leaves no class behind.
	 Defined inside the block whose ifCurtailed: takes it out, not before
	 it (Bugs10 SIDE-5): defined first, an OutOfMemory or
	 RecursionDepthExceeded the VM raised at the closures or at the send
	 of ifCurtailed: left the empty class in Smalltalk.  Taken out only if
	 this defined it -- held in a temporary, as definedClass may still
	 name the class an earlier read defined."
	| new |
	[new := self define: header comment: comment as: name.
	 definedClass := new.
	 self installAll: (self compileAll: methods substituting: nil for: name).
	 self settleInitializingNewOf: new]
		ifCurtailed: [new notNil ifTrue: [new removeFromSystem. definedClass := nil]]
]

{ #category : 'loading' }
TonelReader >> redefine: old inPlaceFrom: header comment: comment methods: methods [
	"The class exists in the shape the header asks for: its new methods
	 are compiled against it as it is, installed together once every one
	 has compiled, and then the methods the file no longer has go.  The
	 definition message is still sent, for the comment and the category;
	 with the shape unchanged it makes no new class object."
	| compiled |
	compiled := self compileAll: methods substituting: nil for: old name.
	self installAll: compiled.
	self removeMethodsNotIn: methods from: old.
	definedClass := self define: header comment: comment as: old name
]

{ #category : 'loading' }
TonelReader >> redefine: old reshapedFrom: header comment: comment methods: methods [
	"The header asks for a different shape.  The methods are compiled
	 first against a scratch class of that shape, so that a method naming
	 a variable the file adds compiles and one with a mistake in it is
	 refused before the image changes; the scratch class is removed either
	 way.  Then the old order, which the class-variable rule on
	 removeMethodsNotIn:from: needs: remove, redefine, compile in.

	 Between the two, the class itself is asked whether the definition
	 would be refused for a reason the scratch class cannot show -- a
	 subclass that could not be laid out again, a superclass below it,
	 a class the interpreter holds in its registers -- and a refusal
	 stops here, before a method is removed (Bugs08 KERNB-23; see
	 ClassDescription>>redefinitionIsRefusedUnder:instanceVariableNames:).

	 The scratch class is defined inside the block whose ensure: removes
	 it, not before it (Bugs10 SIDE-5): defined first, an OutOfMemory or
	 RecursionDepthExceeded the VM raised at the closures or at the send
	 of ensure: left it in Smalltalk, and the test above then refused
	 every later redefinition of the class as `in the way' until somebody
	 removed it by hand."
	| scratchName scratch newSuper names |
	scratchName := (old name, 'ScratchForTonel') asSymbol.
	(Smalltalk includesKey: scratchName)
		ifTrue: [^self fail: scratchName, ' is in the way of redefining ', old name, '; remove it'].
	[scratch := self define: header comment: nil as: scratchName.
	 self compileAll: methods substituting: scratch for: old name.
	 newSuper := scratch superclass.
	 names := scratch allInstVarNames]
		ensure: [scratch notNil ifTrue: [scratch removeFromSystem]].
	(old redefinitionIsRefusedUnder: newSuper instanceVariableNames: names)
		ifTrue: [^self fail: old name, ' cannot be redefined as this file defines it'].
	self removeMethodsNotIn: methods from: old.
	definedClass := self define: header comment: comment as: old name.
	methods do: [:each |
		self installAll: (Array with: (self compile: each
			for: (self targetOf: each substituting: nil for: old name)))]
]

{ #category : 'loading' }
TonelReader >> loadExtension: name methods: methods [
	"An Extension file: the class must exist, the methods are compiled
	 against it and installed together, and what the file no longer has
	 under its own categories is removed."
	| compiled |
	definedClass := Smalltalk at: name
		ifAbsent: [^self fail: name asString, ' is not a class in this image'].
	compiled := self compileAll: methods substituting: nil for: name.
	self installAll: compiled.
	self removeExtensionMethodsNotIn: methods from: definedClass
]
