"
Symbol as an announcement identifier.

Pharo lets a Symbol stand in for an Announcement class -- `announcer
when: #FOO send: #bar to: nil' -- and the matching test for that lives on
Symbol itself, in Collections-Strings, a package we will not import because
Symbol is ours.  So it belongs here.

It was found the way these things should be found: AnnouncerTest's one
remaining FAILURE was still failing after the class it appeared to need
had been added, and printing the selector the test's own handler caught --
rather than comparing it -- named this in one line.  The test expects
#bar not to be understood; it was catching #handlesAnnouncement: instead.
"
Extension { #name : 'Symbol' }

{ #category : '*Collections-Protocol' }
Symbol >> handlesAnnouncement: anAnnouncement [
	"Only the identical symbol.  #FOO subscribes to #FOO and to nothing
	 else."
	^anAnnouncement == self
]

{ #category : '*Collections-Protocol' }
Symbol >> prepareForDelivery [
	"Nothing to prepare.  An Announcement gets a chance to fill itself in
	 before subscribers see it; a Symbol standing in for one has nothing
	 to fill in, and Pharo's own comment on this method says only 'somehow
	 symbol can be announcement'."
]

{ #category : '*Collections-Protocol' }
Symbol >> = anObject [
	"Identical, or a String spelling the same characters.

	 1983 answers identity alone, which is right for two Symbols -- they are
	 interned, so identity IS equality and the test is one instruction.  It
	 is wrong for a Symbol against a String, and wrong asymmetrically: our
	 String>>= already answers true for a Symbol with the same characters,
	 so `'Friday' = #Friday' and `#Friday = 'Friday'' disagreed, and which
	 answer you got depended on which side of the comparison you happened to
	 write first.

	 Two Chronology tests turn on it, both through indexOf:, which compares
	 element-first: `Week indexOfDay: 'Friday'` searches a table of Symbols
	 with a String and answered 0.

	 A Text spelling the same characters is equal too, because a Text is
	 equal to me and to that String: `'abc' asText = #abc' was true and
	 `#abc = 'abc' asText' false, and with the hashes agreeing a Set
	 holding the one found the other in one direction only (Bugs07
	 KERNA-10).  Symbol>>hash below is the String's, so all three hash
	 alike and a Set or Dictionary finds any of them by the others."
	self == anObject ifTrue: [^true].
	anObject isSymbol ifTrue: [^false].
	(anObject isKindOf: Text) ifTrue: [^anObject string = self].
	^(anObject isKindOf: String) and: [anObject = self]
]

{ #category : '*Collections-Protocol' }
Symbol >> hash [
	"The same hash a String with my characters answers.

	 = and hash have to agree: a hashed collection puts an object in the
	 bucket its hash names and then compares with =, so two objects that are
	 equal and hash differently are two objects one of which cannot be
	 found.  Since Symbol>>= answers true for a String spelling the same
	 characters, this must answer what that String answers, and 1983's
	 primitive 75 -- half the object pointer -- does not.

	 The symptom was a Set that contained #foo answering false to
	 (includes: 'foo'), and a Dictionary at: #foo put: 1 that could not be
	 read with 'foo'.  Both are the collection working exactly as designed
	 on a contract the elements were breaking.

	 What this does NOT disturb, each checked rather than assumed:

	 The image's Symbol table is keyed by `aString stringhash', which is
	 this same text hash under another name -- Symbol>>stringhash is
	 `^super hash' -- so interning was never using primitive 75.

	 Method dictionaries are MethodDictionaries, and
	 MethodDictionary>>findKeyOrNil: probes from `key asOop', not from the
	 hash, mixed or not.  That is also what the VM's own lookup_method
	 uses, so the C and Smalltalk sides still agree about where a selector
	 lives.  (This said IdentityDictionary>>findKeyOrNil:, which probes
	 from the mixed identity hash since Bugs08 KERNA-8; MethodDictionary
	 keeps 1983's start.  Bugs10 SIDE-29.)

	 The C bootstrap finds globals by a linear scan over the association
	 array, comparing text, so it has no opinion about this at all."
	^super hash
]

{ #category : '*Collections-Protocol' }
Symbol >> value: anObject [
	"Me, sent to that object."
	^anObject perform: self
]

{ #category : '*Collections-Protocol' }
Symbol >> value: a value: b [
	^a perform: self with: b
]


{ #category : '*Collections-Protocol' }
Symbol >> valueWithArguments: anArray [
	^(anArray first) perform: self
		withArguments: (anArray copyFrom: 2 to: anArray size)
]

{ #category : '*Collections-Protocol' }
Symbol >> numArgs [
	"How many arguments a message with me for a selector takes.

	 1983 reads my first character to decide between a unary or binary
	 selector and a keyword one, and reads it without looking first, so
	 `#'' numArgs' raised SubscriptOutOfBounds on `self at: 1' (Bugs4
	 COLL-3).  The empty Symbol exists -- `'' asSymbol' makes one, and a
	 Tonel file or a JSON key can spell one by accident -- and anything
	 that asks a selector how many arguments it takes wants a number, not
	 a subscript error from three frames down.  Zero is the answer Pharo
	 gives and the only one that means anything: a selector with no
	 characters names no keywords, so it takes no keyword arguments.

	 The rest is 1983's, unchanged: a leading letter means a unary or
	 keyword selector and the arguments are the colons; a leading anything
	 else is a binary selector and takes one."
	| len n i |
	len := self size.
	len = 0 ifTrue: [^0].
	n := (self at: 1) isLetter ifTrue: [0] ifFalse: [1].
	i := 1.
	[(i := i + 1) <= len] whileTrue: [
		(self at: i) = $: ifTrue: [n := n + 1]].
	^n
]
