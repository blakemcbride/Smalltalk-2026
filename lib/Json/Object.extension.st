"
What every object answers when it is about to become JSON.

asJsonValue is the one place the conversion happens, and it is a message
rather than a switch inside JSONWriter for two reasons.  A class this
package has never heard of can join in by implementing it -- which is how a
Person becomes a document without this package knowing what a Person is --
and, more importantly, a Rectangle put into a JSONArray is refused at that
put, naming the Rectangle, instead of at the moment the whole document is
written, where the only thing that can be said is that something somewhere
in the tree was not writable.  In a web application those two moments are a
request apart.

The conversions are the obvious ones.  nil, true, false, a String, an
Integer, a Fraction and a Float are JSON values already and answer
themselves.  A Symbol answers its String and a Character answers a String
of one, because JSON has neither and both are text to everybody who reads
it; a Text answers its String for the same reason.  A Dictionary becomes a
JSONObject and every other Collection becomes a JSONArray, counting its
levels as it goes, so that one that contains itself is refused rather than
converted for ever (asJsonValueWithin:).  Everything else raises, which is
the point.

asJsonString is the reverse and is on Object so that anything at all can be
asked for its JSON: `#(1 2 3) asJsonString' is '[1,2,3]' without a
JSONArray having to be built by hand first.

String has BOTH, and they are not opposites, which is worth stating once
where somebody will read it.  `''hello'' asJsonString' is the six
characters that spell hello in quotes, because a String is a JSON value and
that is what it looks like written down.  `''[1,2]'' asJson' is a JSONArray,
because there a String is a DOCUMENT being read.  One goes out, one comes
in, and neither undoes the other.
"
Extension { #name : 'Object' }

{ #category : '*Json' }
Object >> asJsonValue [
	"Nothing general can be done, so nothing is: a class that wants to be
	 written as JSON says how by implementing this, and the report names
	 the class that did not."

	^JSONError signal: self class name article, ' ', self class name,
		' cannot be written as JSON'
]

{ #category : '*Json' }
Object >> asJsonString [
	"Me as compact JSON text."

	^JSONWriter write: self
]

{ #category : '*Json' }
Object >> asJsonStringIndent: anInteger [
	"Me as JSON text, one member to a line, that many spaces to a level."

	^JSONWriter write: self indent: anInteger
]

{ #category : '*Json' }
Object >> writeJsonOn: aStream [
	"Me as compact JSON text, written straight onto that stream.

	 For the document too large to want a String of first, which is the
	 case that made JSONWriter take a stream rather than build one."

	^JSONWriter write: self on: aStream
]

{ #category : '*Json' }
UndefinedObject >> asJsonValue [
	"nil is JSON's null.  There is no separate null object in this package
	 and there does not need to be: a Smalltalk Dictionary stores nil as a
	 value perfectly well, so `{""a"":null}' round trips as one name whose
	 value is nil, and includesKey: still answers true for it.  org.json
	 needs its NULL singleton because a Java HashMap cannot tell a null
	 value from an absent key without one."

	^self
]

{ #category : '*Json' }
Boolean >> asJsonValue [
	^self
]

{ #category : '*Json' }
Number >> asJsonValue [
	"Every Number in this image is a JSON number except the ones that are
	 not finite, and those are caught by the writer -- there is nothing to
	 be done about them here, since answering something else would put a
	 value in the document that the caller did not write."

	^self
]

{ #category : '*Json' }
String >> asJsonValue [
	^self
]

{ #category : '*Json' }
String >> asJson [
	"The JSON value this text spells: an object, an array, a number, a
	 string, a boolean or nil.

	 Not the opposite of asJsonString; see the comment at the top of this
	 file."

	^JSONParser parse: self
]

{ #category : '*Json' }
Symbol >> asJsonValue [
	"A Symbol is a String here, so this is only about what comes back OUT.
	 Left as a Symbol it would be written correctly and then read back as a
	 String, so that a document round tripped through this system would stop
	 comparing equal to itself under ==.  Converting once, on the way in,
	 is cheaper than explaining that."

	^self asString
]

{ #category : '*Json' }
Character >> asJsonValue [
	"JSON has no character type, so a Character is a String of one -- which
	 is what org.json's put(String, char) does, and what anybody who wrote
	 one meant."

	^self asString
]

{ #category : '*Json' }
Object >> asJsonValueWithin: levels [
	"asJsonValue, for a value that many levels from the bottom of a
	 collection being converted.  Only a collection has levels to count;
	 see Collection>>asJsonValueWithin:."

	^self asJsonValue
]

{ #category : '*Json' }
Collection >> asJsonValue [
	"Any collection is an array.  A Set and a Bag included, in whatever
	 order they enumerate: JSON has no unordered array, so an order has to
	 be chosen and theirs is the only one available.

	 512 levels, the parser's and the writer's: see asJsonValueWithin:."

	^self asJsonValueWithin: 512
]

{ #category : '*Json' }
Collection >> asJsonValueWithin: levels [
	"Me as a JSONArray, each element converted with a level fewer, or a
	 JSONError when there are none left.

	 COUNTED, because the conversion recurses into the elements, and a
	 collection that contains itself -- an Array put in its own slot, an
	 OrderedCollection added to itself -- was converted for ever.  It
	 never reached the writer's 512-level guard, which counts what it
	 WRITES and runs after the conversion; it went on until the virtual
	 machine's own depth limit and raised RecursionDepthExceeded, which
	 the handler the manual shows, `on: JSONError do:', does not catch
	 (Bugs08 KERNA-7).  The count goes down the argument, so it costs one
	 subtraction a level and nothing is shared between processes."

	| array |
	levels <= 0 ifTrue: [
		^JSONError signal: 'this value nests more than 512 levels deep, ',
			'which usually means it contains itself'].
	array := JSONArray new.
	self do: [:each | array add: (each asJsonValueWithin: levels - 1)].
	^array
]

{ #category : '*Json' }
Dictionary >> asJsonValue [
	"A Dictionary is an object and not an array of its values, which is what
	 it would become from Collection>>asJsonValue above -- do: over a
	 Dictionary answers values, so a Dictionary of three names would have
	 become a three-element array with the names thrown away, in hash
	 order, silently."

	^self asJsonValueWithin: 512
]

{ #category : '*Json' }
Dictionary >> asJsonValueWithin: levels [
	"Me as a JSONObject, each value converted with a level fewer, or a
	 JSONError when there are none left: Collection>>asJsonValueWithin:'s
	 count, for a Dictionary that holds itself.  The object is given room
	 for my names first, as JSONObject class>>withAll: gives it (Bugs08
	 KERNA-11)."

	| object |
	levels <= 0 ifTrue: [
		^JSONError signal: 'this value nests more than 512 levels deep, ',
			'which usually means it contains itself'].
	object := JSONObject new.
	object roomFor: self size.
	self keysAndValuesDo: [:key :value |
		object at: key put: (value asJsonValueWithin: levels - 1)].
	^object
]

{ #category : '*Json' }
String >> asJsonValueWithin: levels [
	"A String is a value, not a collection of characters to count."

	^self asJsonValue
]

{ #category : '*Json' }
Text >> asJsonValue [
	"My String.  A Text is an ArrayedCollection and not a String, so it
	 took Collection>>asJsonValue and was written as an array of
	 one-character strings -- `'abc' asText asJsonString' answered
	 [""a"",""b"",""c""], and no error -- although it is text to anybody who
	 has one, and a text pane hands one over where a String was expected
	 (Bugs08 KERNA-7).  The emphasis has no JSON spelling and is dropped."

	^self asString
]

{ #category : '*Json' }
Text >> asJsonValueWithin: levels [
	"As String's: a value, not a collection to count."

	^self asJsonValue
]
