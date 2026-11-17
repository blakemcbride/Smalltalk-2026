"
Reading JSON, strictly.

RFC 8259 and nothing else.  Not org.json's grammar, which is what Kiss
inherits and which forgives a great deal: there a name may be unquoted, a
string may be in single quotes, a comma may trail the last member, and a
bare word that is not true, false or null becomes a String.  Every one of
those accepts a document that the next program in the pipeline will reject,
and the complaint then arrives from somewhere that has never heard of this
one.  A parser is the right place to be unpleasant, and the sender of a
malformed document is the party who can fix it.

NUMBERS ARE EXACT.  1.5 reads as the Fraction 3/2, not as a Float, and an
exponent scales by an exact power of ten.  This is the decision lib/Database
made for DECIMAL columns and it is made here for the same reason and with
more force, because JSON is what money travels in now: 0.1 read through a
Float is already not one tenth, and the error surfaces as a penny three
statements downstream rather than as a failure here.  floatAt: is how a
caller asks for a Float, and asking is then a decision somebody made rather
than something the parser did to them.

A whole number answers an Integer whatever it was written as, since
Smalltalk's Fraction reduces: 1e2 is 100, and 3.0 is 3.  Everything
downstream that asks isKindOf: Integer depends on that.

TEXT IS UTF-8.  A String here is bytes, so an escape has to become bytes:
\u0041 answers the one byte that is A, and \u00e9 answers the TWO that are
e-acute in UTF-8.  The answer is therefore a String this system can hold,
compare and write to a file, and not one whose size is the number of
characters the sender thinks it sent.  A surrogate pair is read as the one
character it encodes; a lone surrogate is refused, because there is no
encoding of one.

And text that arrives as bytes is held to the same rule as text that
arrives as escapes: a string whose bytes are not UTF-8 -- a Latin-1 byte, an
overlong form, an encoded surrogate, anything past U+10FFFF -- is refused,
by the rule JSONWriter refuses to write it by (JSONWriter class>>
utf8LengthOf:then:).  It used to be taken as it came, so a value was
accepted on the way in that could not be written on the way out, and in a
server the way out is somebody else's reply (Bugs07 NET-4).

\n IS A LINE FEED, 10, and not the carriage return this system's Paragraph
breaks lines on.  Translating it would be indefensible in both directions:
the document said 10, and a document written back out after translation
would differ from the one that came in.  Text meant for a text pane needs
translating by whatever puts it there, which is where the FileModel and
TextFileStream in lib/Files-Fixes already do it.

DEPTH IS BOUNDED.  Forty thousand open brackets is a valid document and a
recursive descent parser meets it with forty thousand activations.  A
document arriving over a network is written by somebody else, so maxDepth
stops that at 512 with a message that says what happened.  A document that
legitimately nests deeper is not one this parser was written for; set
maxDepth: higher on purpose.

ONE PARSER IS ONE PARSE.  All of my state is a stream and a depth, so
JSONParser parse: makes one of me per call and two processes parsing two
documents share nothing.  Sharing one parser between two processes is a
program error and this class does not try to make it work -- there is
nothing it could mean.  The objects I BUILD are another matter: a
JSONObject and a JSONArray each carry a lock, so the document is safe to
hand to another process the moment it is answered.

THE EXPONENT IS BOUNDED for the same reason, at 400.  1e1000000000 is a
twelve-character document asking for a billion digits, and refusing it is
the only way not to answer.  It was 4096, and 1e4096 is a four-thousand-
digit integer that exact arithmetic took 100 ms to build: a hundred of them
in 700 bytes cost ten seconds, and /rest parses the document before there
is a session to check (Bugs5 NET-3).  400 is past the largest and smallest
double, so no number another system could have sent as a double is refused.

AND SO ARE THE DIGITS, at 256 of them in the whole part and 256 in the
fraction.  Bugs3 B53: a number written out as four thousand sevens took
thirteen and a half SECONDS to read, and a REST request carrying one spent
every one of them before the session in the same document had been looked
at -- so an unauthenticated client could hold a worker for as long as it
liked, one request at a time, and the body limit is 64 MB.  Two things were
wrong and both are fixed here.  The first is the cost: reading d digits as
`value := value * 10 + digit' is d multiplications of a number that grows,
and this image multiplies large integers a BYTE at a time in Smalltalk
(1983's Integer>>digitMultiply:neg:), so the cost is quadratic with a large
constant.  integerFrom: reads the digits into as few SmallInteger chunks as
this build's SmallInteger will hold and combines those, which is the same
answer for about a fifth of the work; nextNumber reads all three parts of a
number before it computes anything, since every JSON number is one integer
over one power of ten; and reduce:over: reduces that by dividing out the 2s
and 5s which are all its denominator can hold, where the obvious spelling
paid for a Euclid gcd on numbers thousands of digits long at each of three
steps.  Together, at the cap: 48 ms became 11 for a whole number, 162 became
27 for a fraction, and `777...7.777...7e-4096' -- five hundred characters --
came down from nine and a half seconds to three quarters of one, which is
what its exponent alone costs.  The second thing wrong was that
no amount of constant factor is a bound: 256 digits is the bound, it is
settable with maxDigits: the way maxDepth is, and it is far past every
number that is really a number -- a 64-bit integer is 19 digits, the widest
SQL DECIMAL is 38, and a double carries 17 significant ones.

There is no fix for this in the caller.  A REST request carries its session
token INSIDE the JSON document (`_uuid'), so the document has to be parsed
before there is anything to authenticate; the parser is the only place that
can refuse the work.

AND SO IS THE ARITHMETIC, PER DOCUMENT.  Every bound above is per number, and
a document holds as many numbers as its size allows: `1e400,' is six bytes
asking for a four-hundred-digit integer, which costs this image most of a
millisecond, and the 64 MB a request may carry held a worker for hours at
seven kilobytes a second (Bugs07 NET-1).  So the numbers of one document
share one allowance of large-integer arithmetic.  Each character of a number
adds workPerCharacter to it; each step of the arithmetic is charged against
it BEFORE it is done, at a cost worked out from the lengths it is about to
handle, in units of about a microsecond of this image's time; and the
document is refused when the allowance goes below zero.  It starts at
maxNumberWork, 10,000 by default.  An ordinary number costs less than its
characters bring in, so ordinary documents only add to it, and so does a
double printed in full at almost any exponent.  What draws it down is a
short number with a long exponent, `1e308' or `5e-324', of which a document
may hold a dozen or more beyond what its other numbers pay for.  The
arithmetic of any document is then at most workPerCharacter microseconds a
character, about what parsing an ordinary number costs anyway, plus
maxNumberWork for a request with hardly any characters at all -- and no
number is read differently: 1e400 is still exactly ten to the four
hundredth.  A caller who trusts its documents and expects a great many such
numbers raises maxNumberWork:; a caller reading several documents as one
passes what each parse leaves to the next, which is how RestDispatcher
reads the fields of a form.
"
Class {
	#name : 'JSONParser',
	#superclass : 'Object',
	#instVars : [ 'stream', 'depth', 'maxDepth', 'maxDigits', 'numberWork' ],
	#classVars : [ 'PowersOfTen', 'PowersOfTenBy64', 'DigitsPerChunk' ],
	#category : 'Json'
}

{ #category : 'class initialization' }
JSONParser class >> initialize [
	"Ten to the powers 0 to 64, and to 0, 64, 128 ... 704, from which
	 tenTo: makes any power a bounded number can need with one multiply.

	 Made once, here, and read by every parser on every worker without a
	 lock -- an Array filled before anything can see it and never written
	 again.  Recomputing `10 raisedTo: n' for every number was most of the
	 cost of a document of large exponents, which /rest parses before
	 there is a session to check (Bugs5 NET-3).  In a class initializer,
	 never lazily: see ConcurrencyFixture for why `Foo ifNil: [Foo := ...]'
	 is the one pattern this system will not have.

	 Seventy-seven and not seven hundred, which would cover every power a
	 bounded number can need directly: a table of seven hundred LargeIntegers made
	 test_parallel_net hang thirteen runs in fifteen, against about one in
	 ten without it.  That hang is older than this table -- it is in the
	 socket and collector path that test exercises, and an image with
	 more in it to collect simply meets it more often -- and it is not
	 fixed here; this keeps the table out of its way."
	| powers digits |
	powers := Array new: 65.
	powers at: 1 put: 1.
	2 to: powers size do: [:i | powers at: i put: (powers at: i - 1) * 10].
	PowersOfTen := powers.
	powers := Array new: 12.
	powers at: 1 put: 1.
	2 to: powers size do: [:i |
		powers at: i put: (powers at: i - 1) * (PowersOfTen at: 65)].
	PowersOfTenBy64 := powers.
	"How many decimal digits a SmallInteger of this build always holds
	 -- eighteen in a 62-bit one, nine in a 30-bit one -- for integerFrom:
	 and nextNumber, which read that many at a time with the arithmetic a
	 bytecode.  It is a property of the build, so it is computed rather
	 than written as 18, and computed here once rather than in every
	 call, which was eighteen trips round a loop for each number in a
	 document (Bugs08 NET-8)."
	digits := 1.
	[(PowersOfTen at: digits + 2) <= SmallInteger maxVal] whileTrue: [digits := digits + 1].
	DigitsPerChunk := digits
]

{ #category : 'private' }
JSONParser class >> tenTo: n [
	"Ten to the n, as 10^(64q) * 10^r from the two tables -- one multiply,
	 where a raisedTo: of several hundred was most of the cost -- or by
	 raisedTo: past them, which the exponent cap keeps anything from
	 reaching."
	| q |
	q := n // 64.
	q >= PowersOfTenBy64 size ifTrue: [^10 raisedTo: n].
	^(PowersOfTenBy64 at: q + 1) * (PowersOfTen at: n \\ 64 + 1)
]

{ #category : 'private' }
JSONParser class >> workPerCharacter [
	"How much large-integer arithmetic each character of a number pays
	 for, in the units spend: counts -- about a microsecond of this
	 image's time each.  See the class comment, Bugs07 NET-1.

	 Thirty-two because that is about what parsing an ordinary number
	 already costs a character -- `12345,' is twenty microseconds a
	 character, `1.5,' forty-five, `1e22,' fifty -- so a document built to
	 spend all of it parses no slower than a list of prices does; and
	 because at thirty-two a double printed in full, seventeen digits and
	 an exponent, pays for itself at any negative exponent, whatever its
	 last digit (Bugs08 KERNA-3; see reduce:over:), and at any positive
	 one up to about 260.

	 Those costs were measured before nextNumber read a short whole
	 number straight into a SmallInteger (Bugs08 NET-8); `12345,' costs
	 about a third of what it did now, and a fraction or an exponent a
	 little under half.  The allowance is left at
	 thirty-two: it is what a document of doubles has to be able to pay,
	 and that has not changed."
	^32
]

{ #category : 'parsing' }
JSONParser class >> parse: aStringOrStream [
	"The one JSON value that text is, whatever kind it is.

	 Text with anything after the value is an error -- see parse -- because
	 `{""a"":1} {""b"":2}' is two documents and answering the first of them
	 silently is how half a message gets processed."

	^(self on: aStringOrStream) parse
]

{ #category : 'parsing' }
JSONParser class >> parseObject: aStringOrStream [
	| value |
	value := self parse: aStringOrStream.
	(value isKindOf: JSONObject) ifFalse: [
		^JSONError signal: 'the document is not a JSON object but ',
			value class name article, ' ', value class name].
	^value
]

{ #category : 'parsing' }
JSONParser class >> parseArray: aStringOrStream [
	| value |
	value := self parse: aStringOrStream.
	(value isKindOf: JSONArray) ifFalse: [
		^JSONError signal: 'the document is not a JSON array but ',
			value class name article, ' ', value class name].
	^value
]

{ #category : 'instance creation' }
JSONParser class >> on: aStringOrStream [
	^self new setStream: aStringOrStream
]

{ #category : 'initialization' }
JSONParser >> initialize [
	depth := 0.
	maxDepth := 512.
	maxDigits := JSONParser defaultMaxDigits.
	numberWork := 10000
]

{ #category : 'accessing' }
JSONParser class >> defaultMaxDigits [
	"How many digits a number may have in its whole part, and again in its
	 fraction, unless a parser is told otherwise (maxDigits:).  Named here
	 because JSONWriter writes every number so that a parser with these
	 limits reads it back; see JSONWriter>>writeDigits:exponent:."
	^256
]

{ #category : 'accessing' }
JSONParser class >> maxExponent [
	"The largest exponent, either sign, a number may be written with; see
	 nextExponent."
	^400
]

{ #category : 'accessing' }
JSONParser >> maxDepth [
	^maxDepth
]

{ #category : 'accessing' }
JSONParser >> maxDepth: anInteger [
	maxDepth := anInteger
]

{ #category : 'accessing' }
JSONParser >> maxDigits [
	^maxDigits
]

{ #category : 'accessing' }
JSONParser >> maxDigits: anInteger [
	"How many digits one number may be written with, in its whole part and
	 again in its fraction.  See the class comment: this is a bound on the
	 work a document may ask for, not on the arithmetic, which is exact and
	 would carry on."
	maxDigits := anInteger
]

{ #category : 'accessing' }
JSONParser >> maxNumberWork [
	"The allowance of large-integer arithmetic not yet spent: what
	 maxNumberWork: set, before a parse, and what is left of it -- with
	 what the document's numbers paid in -- after one.  See
	 maxNumberWork:."
	^numberWork
]

{ #category : 'accessing' }
JSONParser >> maxNumberWork: anInteger [
	"How much large-integer arithmetic a document's numbers may do beyond
	 what their own characters pay for, in units of about a microsecond of
	 this image's time.  See the class comment, Bugs07 NET-1: like
	 maxDigits:, a bound on the work a document may ask for and not on the
	 arithmetic, which is exact and would carry on, and raised on purpose
	 for documents known to need it.  10,000 by default, which is a dozen
	 or more numbers like 1e400 beyond what the document's other numbers
	 pay for.

	 It is also how one allowance spans several parses.  maxNumberWork
	 answers what a parse left, and handing that to the next parser makes
	 the two documents one as far as this bound is concerned -- which is
	 what RestDispatcher does with the fields of a form, each of them a
	 document of its own and all of them one request."
	numberWork := anInteger
]

{ #category : 'parsing' }
JSONParser >> parse [
	"The whole of what I was given, as one JSON value."

	| value |
	value := self nextValue.
	self skipWhitespace.
	stream atEnd ifFalse: [
		self error: 'there is more text after the value'].
	^value
]

{ #category : 'parsing' }
JSONParser >> nextValue [
	"One value, leaving the stream where it ends.

	 Separate from parse so that a stream carrying several documents one
	 after another can be read a document at a time, which is what a log
	 file of them is."

	| character |
	self skipWhitespace.
	stream atEnd ifTrue: [
		self error: 'the text ended where a value was expected'].
	character := self characterAt: stream peek.
	character = ${ ifTrue: [^self nextObject].
	character = $[ ifTrue: [^self nextArray].
	character = $" ifTrue: [^self nextString].
	character = $t ifTrue: [^self nextWord: 'true' value: true].
	character = $f ifTrue: [^self nextWord: 'false' value: false].
	character = $n ifTrue: [^self nextWord: 'null' value: nil].
	(character = $- or: [character isDigit]) ifTrue: [^self nextNumber].
	stream next.
	^self error: 'a value cannot begin with ', character printString
]

{ #category : 'parsing' }
JSONParser >> nextObject [
	| object name |
	object := JSONObject new.
	self enter.
	stream next.
	self skipWhitespace.
	(stream peekFor: $}) ifTrue: [self leave. ^object].
	[self skipWhitespace.
	 (stream atEnd not and: [stream peek = $"])
		ifFalse: [self error: 'a name must be a quoted string'].
	 name := self nextString.
	 self skipWhitespace.
	 (stream peekFor: $:)
		ifFalse: [self error: 'a name must be followed by a colon'].
	 "Last one wins, which is what every other reader does with a repeated
	  name.  RFC 8259 says the behaviour is undefined and warns against
	  sending such a document at all; agreeing with the majority is worth
	  more here than being clever."
	 object at: name put: self nextValue.
	 self skipWhitespace.
	 stream peekFor: $,] whileTrue.
	(stream peekFor: $})
		ifFalse: [self error: 'expected a comma or a closing brace'].
	self leave.
	^object
]

{ #category : 'parsing' }
JSONParser >> nextArray [
	| array |
	array := JSONArray new.
	self enter.
	stream next.
	self skipWhitespace.
	(stream peekFor: $]) ifTrue: [self leave. ^array].
	[array add: self nextValue.
	 self skipWhitespace.
	 stream peekFor: $,] whileTrue.
	(stream peekFor: $])
		ifFalse: [self error: 'expected a comma or a closing bracket'].
	self leave.
	^array
]

{ #category : 'parsing' }
JSONParser >> nextString [
	| out character |
	stream next.
	out := WriteStream on: (String new: 16).
	[stream atEnd ifTrue: [self error: 'the text ended inside a string'].
	 character := stream next.
	 character = $"] whileFalse: [
		character = $\
			ifTrue: [self nextEscapeOn: out]
			ifFalse: [
				character asInteger < 32 ifTrue: [
					self error: 'a control character in a string must be ',
						'written as an escape'].
				character asInteger > 127
					ifTrue: [self nextUtf8From: character on: out]
					ifFalse: [out nextPut: character]]].
	^out contents
]

{ #category : 'private' }
JSONParser >> nextUtf8From: aLeadCharacter on: aStream [
	"The UTF-8 sequence aLeadCharacter begins, the rest of it read from the
	 document, onto aStream -- or a refusal when the bytes are not one.
	 The writer's rule, from the one place it is stated; see the class
	 comment, TEXT IS UTF-8 (Bugs07 NET-4)."

	| lead length |
	lead := aLeadCharacter asInteger.
	stream atEnd ifTrue: [^self notUtf8: lead].
	"Peeked, not read, so that a refusal names the position of the lead."
	length := JSONWriter utf8LengthOf: lead then: stream peek asInteger.
	length = 0 ifTrue: [^self notUtf8: lead].
	aStream nextPut: aLeadCharacter.
	length - 1 timesRepeat: [
		(stream atEnd not and: [stream peek asInteger between: 128 and: 191])
			ifFalse: [^self notUtf8: lead].
		aStream nextPut: stream next]
]

{ #category : 'private' }
JSONParser >> notUtf8: aLeadByte [
	"The refusal of a string's bytes, in the writer's words."

	^self error: 'the byte ', (aLeadByte printString: 16),
		' does not begin a UTF-8 sequence there, and UTF-8 is the only encoding JSON has'
]

{ #category : 'parsing' }
JSONParser >> nextNumber [
	"The strict grammar: an optional minus, then either 0 or a digit from 1
	 to 9 and the rest, then an optional fraction, then an optional
	 exponent.

	 The leading zero is refused on purpose.  01 is not JSON, and every
	 language that reads it anyway disagrees with the next one about
	 whether it is one or an octal -- which is a real class of bug in
	 configuration files and costs nothing to shut out here.

	 EVERY JSON NUMBER IS A DECIMAL, which is to say some integer over a
	 power of ten, and this method reads all three of its parts before it
	 does any arithmetic so that it can build that one number once.  The
	 spelling it replaces built the fraction, added it to the whole part and
	 then multiplied by the exponent, and each of those three steps reduced
	 a Fraction with a Euclid gcd on numbers that could be thousands of
	 digits long: `777...7.777...7e-4096', five hundred characters, took
	 nine and a half SECONDS.  One number, one reduction, and the reduction
	 itself needs no gcd -- see reduce:over:.  That is the other half of
	 Bugs3 B53, which the digit cap alone does not reach because the
	 exponent may still be 400."

	| negative wholeText whole digits exponent scale value count limit digit |
	negative := stream peekFor: $-.
	"THE COMMON NUMBER FIRST.  A whole number short enough for a
	 SmallInteger is read straight off the stream into one -- the digit's
	 value and a multiply-add, both bytecodes -- and answered when what
	 follows it is not a point, an exponent or another digit.  That is
	 most of the numbers in most documents, a count or an id or a price in
	 cents, and the path below makes each of them a String, a chunked
	 conversion of it, and two trips through the allowance: a document of
	 small integers was read at about twenty kilobytes a second, on a
	 worker, before /rest knows who sent it (Bugs08 NET-8).  Nothing here
	 needs the allowance's protection -- its arithmetic is at most eighteen
	 SmallInteger steps -- but the number still earns for its characters,
	 so a document's allowance is what it was.  The digits are bounded by
	 maxDigits as before, and anything longer, or with more after it,
	 goes on below from the digits already read."
	limit := maxDigits min: DigitsPerChunk.
	value := 0.
	count := 0.
	[count < limit and: [stream atEnd not
		and: [(digit := stream peek asciiValue - 48) >= 0 and: [digit <= 9]]]]
			whileTrue: [
				(count = 1 and: [value = 0]) ifTrue: [
					self error: 'a number may not have a leading zero'].
				value := value * 10 + digit.
				stream next.
				count := count + 1].
	count = 0 ifTrue: [self error: 'a number needs at least one digit'].
	(stream atEnd or: [(stream peek isDigit or: [
			stream peek = $. or: [stream peek = $e or: [stream peek = $E]]]) not])
		ifTrue: [
			self earn: count.
			^negative ifTrue: [value negated] ifFalse: [value]].
	wholeText := self nextDigitStringAfter: value printString.
	digits := ''.
	(stream peekFor: $.) ifTrue: [
		(stream atEnd not and: [stream peek isDigit])
			ifFalse: [self error: 'a decimal point needs a digit after it'].
		digits := self nextDigitString].
	exponent := 0.
	(stream atEnd not and: [stream peek = $e or: [stream peek = $E]])
		ifTrue: [
			stream next.
			exponent := self nextExponent].
	"Paid for before anything is computed (Bugs07 NET-1; see the class
	 comment and spend:).  First what this number's characters bring in:
	 its digits, and its exponent by the digits of its value and the e, so
	 that padding the exponent with zeros buys nothing.  Then what reading
	 the digits will cost."
	self earn: wholeText size + digits size
		+ (exponent = 0 ifTrue: [0] ifFalse: [exponent abs printString size + 1]).
	self spend: (self costToRead: wholeText size).
	whole := self integerFrom: wholeText.
	value := digits isEmpty
		ifTrue: [whole]
		ifFalse: [
			self spend: (self costToRead: digits size)
				+ (self costOfTenTo: digits size times: wholeText size).
			whole * (JSONParser tenTo: digits size) + (self integerFrom: digits)].
	"Zero before anything is computed: `0e4096' is zero, and asking for
	 a four-thousand-digit power of ten to multiply it by would be half a
	 second spent to answer that."
	value = 0 ifTrue: [^0].
	scale := digits size - exponent.
	value := scale <= 0
		ifTrue: [
			self spend: (self costOfTenTo: scale negated times: wholeText size + digits size).
			value * (JSONParser tenTo: scale negated)]
		ifFalse: [self reduce: value over: scale].
	^negative ifTrue: [value negated] ifFalse: [value]
]

{ #category : 'private' }
JSONParser >> earn: characters [
	"Add what that many characters of a number pay for to the allowance;
	 see the class comment."
	numberWork := numberWork + (characters * JSONParser workPerCharacter)
]

{ #category : 'private' }
JSONParser >> spend: units [
	"Take units of large-integer arithmetic out of the allowance BEFORE
	 doing it, and refuse the document when there is not enough: a
	 refusal that came after the work would cost what it refuses (Bugs07
	 NET-1)."
	numberWork := numberWork - units.
	numberWork < 0 ifTrue: [
		self error: 'the numbers in this document ask for more arithmetic ',
			'than this parser will do (see maxNumberWork:)']
]

{ #category : 'private' }
JSONParser >> costToRead: digitCount [
	"What integerFrom: costs on that many digits, in spend:'s units.
	 Quadratic, because each chunk it folds in multiplies everything read
	 so far: measured, 256 digits are about three milliseconds and 512
	 about ten."
	^digitCount * digitCount // 24 + (digitCount * 3)
]

{ #category : 'private' }
JSONParser >> costOfProduct: aDigitCount and: bDigitCount [
	"What multiplying an integer of aDigitCount decimal digits by one of
	 bDigitCount costs, in spend:'s units.  1983 multiplies large integers
	 a byte at a time in Smalltalk: measured, 256 digits by 256 are about
	 1.3 ms, and even a one-digit number times a 400-digit one is half a
	 millisecond, which is the linear part."
	^aDigitCount * bDigitCount // 64 + aDigitCount + bDigitCount
]

{ #category : 'private' }
JSONParser >> costOfTenTo: n times: digitCount [
	"What `x * (JSONParser tenTo: n)' costs for an x of digitCount
	 digits: making the power, which is a multiply of its own past the
	 first table, and the product."
	^n + (self costOfProduct: digitCount and: n + 1)
]

{ #category : 'private' }
JSONParser >> digitsIn: anInteger [
	"About how many decimal digits anInteger has, for spend: -- two and a
	 half to the byte, which is a little over.  None for a SmallInteger:
	 its arithmetic is a bytecode, and its loops in reduce:over: are a few
	 dozen of them at most."
	anInteger class == SmallInteger ifTrue: [^0].
	^anInteger digitLength * 5 // 2
]

{ #category : 'private' }
JSONParser >> reduce: anInteger over: k [
	"anInteger over ten to the k, as the exact number it is: an Integer
	 when the denominator divides away, and a reduced Fraction otherwise.

	 REDUCED WITHOUT A gcd, which is the point of the method.  Fraction's
	 own reduced sends gcd:, which is Euclid, and Euclid on two numbers of
	 several hundred digits in an image that multiplies and divides large
	 integers a byte at a time in Smalltalk is most of what reading a long
	 number cost: 130 of the 162 milliseconds a 256-digit fraction took,
	 and nine seconds of the nine and a half that `777....777e-4096' took.

	 It is avoidable because the denominator is known.  10^k has no prime
	 factor but 2 and 5, so the only thing it can share with the numerator
	 is 2s and 5s, and at most k of each; dividing those out by hand leaves
	 a numerator and a denominator with no common factor, which is what
	 reduced would have answered.  Fraction numerator:denominator: reduces
	 for itself now (Bugs4 NUMBERS-5), so the answer is built through
	 Fraction class>>coprimeNumerator:denominator:, which is the same
	 constructor with the gcd left out for a caller that has proved it
	 unnecessary -- otherwise this method's whole saving would be handed
	 straight back to Euclid.

	 Each division shrinks the number, and in the ordinary case -- an odd
	 numerator, or one not divisible by five -- each loop stops on its
	 first test."

	| n twos fives power shift denominator |
	n := anInteger.
	"Each division is paid for before it is done (Bugs07 NET-1; see
	 spend:): a numerator of 5^300 with an exponent of -400 divides by
	 five three hundred times, and it is six characters of exponent that
	 ask for it.  A test for five is a division too; a test for two is a
	 bit."
	twos := 0.
	[twos < k and: [n even]] whileTrue: [
		self spend: (self digitsIn: n) * 2.
		n := n // 2. twos := twos + 1].
	fives := 0.
	[fives < k and: [self spend: (self digitsIn: n) * 3. n \\ 5 = 0]] whileTrue: [
		self spend: (self digitsIn: n) * 3.
		n := n // 5. fives := fives + 1].
	"2^(k - twos) * 5^(k - fives), which is 10^(k - fives) -- 2 and 5 to
	 the same power -- with the 2s made up by a shift: (fives - twos) of
	 them more, or (twos - fives) fewer, and fewer is exact because twos
	 is at most k.  So one power of ten from the table and a shift, or no
	 shift at all in the usual case.

	 It was the power of ten for the smaller of the two and a multiply by
	 the other factor, 5 or 2 raised to the difference, and that multiply
	 is a second walk of the whole large integer a byte at a time -- as
	 dear as making the power of ten itself, where a shift is a fifth of
	 it.  It was charged at what it cost, and so a double printed in full
	 with an even last digit or a 5, `2.2250738585072014e-308', drew the
	 allowance down by 78 units where the documentation says a double
	 printed in full never draws it down, and one with an odd last digit
	 added 253 to it: about 130 of the smallest normal double were
	 refused, which half of all doubles below 1e-280 written with
	 seventeen digits are like (Bugs08 KERNA-3).  The power of ten is
	 charged as before, its digits, and the shift at half a unit for each
	 digit of what it walks -- measured, shifting a 324-digit power of ten
	 by a bit is about 70 microseconds where multiplying it by 5 is 300 or
	 more."
	power := k - fives.
	shift := fives - twos.
	self spend: (shift = 0
		ifTrue: [power]
		ifFalse: [power + (power + shift abs // 2) + 1]).
	denominator := JSONParser tenTo: power.
	shift = 0 ifFalse: [denominator := denominator bitShift: shift].
	denominator = 1 ifTrue: [^n].
	^Fraction coprimeNumerator: n denominator: denominator
]

{ #category : 'private' }
JSONParser >> integerFrom: aString [
	"The digits as an Integer, in as few chunks as this build's
	 SmallInteger will hold.

	 `value := value * 10 + digit' is one multiplication of a growing
	 LargeInteger per digit, and a LargeInteger multiplication in this image
	 is 1983's Integer>>digitMultiply:neg:, which walks both numbers a byte
	 at a time in Smalltalk.  Reading eighteen digits into a SmallInteger --
	 where the arithmetic is one bytecode -- and folding that in with one
	 multiplication does the same work in an eighteenth of the sends.
	 Measured on 256 digits, the cap: 48 ms became 9.

	 The chunk is sized from SmallInteger maxVal rather than written as 18,
	 because that number is a property of the build: this system's
	 SmallInteger is 62 bits and holds 18 digits, a 30-bit one holds 9, and
	 a chunk too large for the receiving build would silently become a
	 LargeInteger and undo the whole point.  It is DigitsPerChunk, worked
	 out once by the class initializer and only read after that, like the
	 table of powers beside it: eight workers parsing at once read it
	 without a lock because nothing ever writes it again.  It was worked
	 out here, eighteen trips round a loop for every number, and on a
	 document of short numbers that loop was a fifth of the parse (Bugs08
	 NET-8).  A short last chunk is scaled from the same table rather than
	 by raisedTo:."

	| perChunk scale value index end chunk |
	perChunk := DigitsPerChunk.
	scale := PowersOfTen at: perChunk + 1.
	value := 0.
	index := 1.
	[index <= aString size] whileTrue: [
		end := index + perChunk - 1 min: aString size.
		chunk := 0.
		index to: end do: [:k | chunk := chunk * 10 + (aString at: k) digitValue].
		value := end - index + 1 = perChunk
			ifTrue: [value * scale + chunk]
			ifFalse: [value * (PowersOfTen at: end - index + 2) + chunk].
		index := end + 1].
	^value
]

{ #category : 'private' }
JSONParser >> nextDigits [
	"The run of digits at the stream, as an Integer.  At least one digit is
	 the caller's to have checked."

	^self integerFrom: self nextDigitString
]

{ #category : 'private' }
JSONParser >> nextDigitString [
	"The run of digits at the stream, as the characters they are, refusing
	 more than maxDigits of them.

	 Collected as characters rather than accumulated into a number as they
	 are read, for two reasons.  The count has to be known before the
	 arithmetic is done, or the refusal costs exactly what it is refusing;
	 and integerFrom: can then read them in chunks, which the one-at-a-time
	 loop this replaced could not.  See the class comment, Bugs3 B53."

	^self nextDigitStringAfter: ''
]

{ #category : 'private' }
JSONParser >> nextDigitStringAfter: leadingDigits [
	"nextDigitString, for a run whose first digits nextNumber has read
	 already: leadingDigits are those, and count towards maxDigits."

	| out count |
	out := WriteStream on: (String new: 32).
	out nextPutAll: leadingDigits.
	count := leadingDigits size.
	[stream atEnd not and: [stream peek isDigit]] whileTrue: [
		count := count + 1.
		count > maxDigits ifTrue: [
			self error: 'a number of more than ', maxDigits printString,
				' digits is longer than this parser will read'].
		out nextPut: stream next].
	^out contents
]

{ #category : 'private' }
JSONParser >> nextExponent [
	"The signed integer after the e, bounded.

	 400 is not a limit of the arithmetic -- it is exact and would carry on
	 -- it is a limit on what a twelve-character document may ask this
	 process to compute.  1e1000000000 is such a document, and so, a
	 hundred at a time, was 1e4096 (Bugs5 NET-3); see the class comment."

	| negative value |
	negative := false.
	(stream peekFor: $-) ifTrue: [negative := true]
		ifFalse: [stream peekFor: $+].
	(stream atEnd not and: [stream peek isDigit])
		ifFalse: [self error: 'an exponent needs at least one digit'].
	value := self nextDigits.
	value > JSONParser maxExponent ifTrue: [
		self error: 'an exponent of ', value printString,
			' is larger than this parser will compute'].
	^negative ifTrue: [value negated] ifFalse: [value]
]

{ #category : 'private' }
JSONParser >> nextWord: aWord value: aValue [
	"true, false and null are spelled exactly and in lower case.  Reading
	 them character by character rather than by length means `tru]' fails
	 where it goes wrong rather than reading past the end of the array."

	aWord do: [:each |
		(stream peekFor: each) ifFalse: [
			self error: 'expected ', aWord]].
	^aValue
]

{ #category : 'private' }
JSONParser >> nextEscapeOn: aStream [
	| character |
	stream atEnd ifTrue: [self error: 'the text ended inside an escape'].
	character := stream next.
	character = $" ifTrue: [^aStream nextPut: $"].
	character = $\ ifTrue: [^aStream nextPut: $\].
	character = $/ ifTrue: [^aStream nextPut: $/].
	character = $b ifTrue: [^aStream nextPut: (Character value: 8)].
	character = $f ifTrue: [^aStream nextPut: (Character value: 12)].
	character = $n ifTrue: [^aStream nextPut: (Character value: 10)].
	character = $r ifTrue: [^aStream nextPut: (Character value: 13)].
	character = $t ifTrue: [^aStream nextPut: (Character value: 9)].
	character = $u ifTrue: [^self nextUnicodeOn: aStream].
	^self error: 'a backslash may not be followed by ', character printString
]

{ #category : 'private' }
JSONParser >> nextUnicodeOn: aStream [
	"One \u escape, and the second half of a surrogate pair if this was the
	 first half.

	 JSON inherited UTF-16's surrogates from JavaScript, so a character
	 outside the basic plane -- every emoji, and a great deal of Asian text
	 -- arrives as TWO escapes that mean one character.  Decoding them
	 separately produces two three-byte sequences that are not valid UTF-8
	 and that no other program will read back."

	| code low |
	code := self nextHex4.
	(code between: 16rD800 and: 16rDBFF) ifTrue: [
		((stream peekFor: $\) and: [stream peekFor: $u]) ifFalse: [
			self error: 'a high surrogate must be followed by a low one'].
		low := self nextHex4.
		(low between: 16rDC00 and: 16rDFFF) ifFalse: [
			self error: 'a high surrogate must be followed by a low one'].
		code := 16r10000 + ((code - 16rD800) * 1024) + (low - 16rDC00)].
	(code between: 16rDC00 and: 16rDFFF) ifTrue: [
		self error: 'a low surrogate with no high surrogate before it'].
	^self nextPutCodePoint: code on: aStream
]

{ #category : 'private' }
JSONParser >> nextHex4 [
	"Exactly four hexadecimal digits.  digitValue answers -1 for anything
	 that is not one, and for a lower-case letter too -- 1983's answers 10
	 to 35 for $A to $Z and nothing for $a to $z -- so each is raised to
	 upper case first."

	| value digit |
	value := 0.
	4 timesRepeat: [
		stream atEnd ifTrue: [
			self error: 'the text ended inside a \u escape'].
		digit := stream next asUppercase digitValue.
		(digit between: 0 and: 15) ifFalse: [
			self error: 'a \u escape needs four hexadecimal digits'].
		value := value * 16 + digit].
	^value
]

{ #category : 'private' }
JSONParser >> nextPutCodePoint: aCode on: aStream [
	"That code point as UTF-8, one byte at a time.

	 Written out rather than borrowed because this system has no UTF-8
	 anywhere else to borrow from: a String is bytes and everything that
	 has needed one so far has been ASCII."

	aCode < 128 ifTrue: [^aStream nextPut: (Character value: aCode)].
	aCode < 2048 ifTrue: [
		aStream nextPut: (Character value: 192 + (aCode bitShift: -6)).
		^aStream nextPut: (Character value: 128 + (aCode bitAnd: 63))].
	aCode < 65536 ifTrue: [
		aStream nextPut: (Character value: 224 + (aCode bitShift: -12)).
		aStream nextPut:
			(Character value: 128 + ((aCode bitShift: -6) bitAnd: 63)).
		^aStream nextPut: (Character value: 128 + (aCode bitAnd: 63))].
	aStream nextPut: (Character value: 240 + (aCode bitShift: -18)).
	aStream nextPut: (Character value: 128 + ((aCode bitShift: -12) bitAnd: 63)).
	aStream nextPut: (Character value: 128 + ((aCode bitShift: -6) bitAnd: 63)).
	^aStream nextPut: (Character value: 128 + (aCode bitAnd: 63))
]

{ #category : 'private' }
JSONParser >> skipWhitespace [
	"The four characters JSON calls whitespace and no others.  A vertical
	 tab or a form feed between two members is not JSON, however much it
	 looks like whitespace to a person."

	| character |
	[stream atEnd] whileFalse: [
		character := stream peek.
		(character = $  or: [character asInteger = 9
			or: [character asInteger = 10 or: [character asInteger = 13]]])
				ifFalse: [^self].
		stream next]
]

{ #category : 'private' }
JSONParser >> enter [
	"One level further in, or a refusal."

	depth := depth + 1.
	depth > maxDepth ifTrue: [
		self error: 'the document nests deeper than ', maxDepth printString,
			' levels']
]

{ #category : 'private' }
JSONParser >> leave [
	depth := depth - 1
]

{ #category : 'private' }
JSONParser >> setStream: aStringOrStream [
	"A String is wrapped; anything else must already be a stream, which is
	 what lets a file be parsed without being read into memory.

	 ANYTHING ELSE IS REFUSED HERE.  It used to be taken for a stream on
	 the strength of not being a String, so `JSONParser parse: nil' and
	 `parse: 42' and `parse: #[1 2 3]' each got as far as the first `atEnd'
	 and raised a MessageNotUnderstood -- a message about this parser's
	 insides, from a caller who passed the wrong thing, where every other
	 refusal in this package is a JSONError saying what was wrong (Bugs4).
	 The test is for the two messages a parse actually sends, so a stream
	 of any class this image has or acquires still passes."

	aStringOrStream isString
		ifTrue: [stream := ReadStream on: aStringOrStream]
		ifFalse: [
			((aStringOrStream respondsTo: #atEnd) and: [aStringOrStream respondsTo: #next])
				ifFalse: [^JSONError signal: 'JSON is read from a String or a Stream, not ',
					aStringOrStream class name article, ' ', aStringOrStream class name].
			stream := aStringOrStream]
]

{ #category : 'private' }
JSONParser >> characterAt: anObject [
	"anObject, when it is a Character, which is all a document is made of;
	 otherwise the refusal, naming what the stream held instead.

	 A stream over an Array of numbers, or over a ByteArray, passes
	 setStream:'s test -- it answers atEnd and next -- and its first
	 element went on to isDigit and was a MessageNotUnderstood, an error
	 about this parser's insides where everything else in the package is
	 a JSONError (Bugs08 KERNA-7).  nextValue asks this of the first
	 element of every value, so such a stream is refused at the start of
	 the document, and an element that is not a Character in the middle of
	 one at the start of the value it is in.  Not when the stream is
	 given: looking at a stream before parse is sent would wait on a
	 network stream earlier than the caller asked for."

	anObject isCharacter ifTrue: [^anObject].
	^self error: 'JSON is text, and this stream holds ',
		anObject class name article, ' ', anObject class name
]

{ #category : 'private' }
JSONParser >> error: aMessage [
	"Every refusal comes through here, so that every one of them carries
	 the position.  See JSONError."

	^JSONError signal: aMessage, ' at character ', stream position printString
]
