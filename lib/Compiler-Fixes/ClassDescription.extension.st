Extension { #name : 'ClassDescription' }

{ #category : '*Compiler-Fixes' }
ClassDescription >> compile: code notifying: requestor trailer: bytes ifFail: failBlock [
	"1983's, which is Behavior's plus the change log, with the parse tree
	 and its generate: replaced by the C compiler.  See the Behavior
	 extension in this package for the whole argument.

	 The Cursor and the change-log entries are 1983's and are kept: a
	 Browser accept still shows the working cursor and still records
	 whether the selector was new."

	| answer method selector |
	Cursor execute showWhile: [
		answer := Compiler
			compileSource: code
			for: self
			noPattern: false
			declaringUndeclared: requestor isNil.
		method := answer at: 1.
		method isNil ifTrue: [
			Compiler reportFailure: answer of: code to: requestor.
			^failBlock value].
		selector := answer at: 2.
		(methodDict includesKey: selector)
			ifTrue: [Smalltalk changes changeSelector: selector class: self]
			ifFalse: [Smalltalk changes addSelector: selector class: self].
		Compiler put: bytes intoTrailerOf: method.
		self addSelector: selector withMethod: method].
	^selector
]

{ #category : '*Compiler-Fixes' }
ClassDescription >> compile: code notifying: requestor [
	"compile:notifying:, filed under the organization's default heading,
	 1983's `As yet unclassified' -- or, for a method I have already, left
	 in the category it is in.

	 Behavior's version installs the method and nothing else, which is all a
	 bare Behavior can do.  A class has an organization and a source file,
	 and a method that is in neither is a method the Browser cannot show and
	 fileOut cannot write -- so for a class this goes through
	 compile:classified:notifying:, which does both.

	 Under ClassOrganizer's own default heading, not Squeak's and Pharo's
	 lower-case `as yet unclassified', which this filed under: that is not
	 the default here, so ClassOrganizer>>classify:under:'s rule that the
	 default heading leaves an existing method where it is never fired.
	 Every compile: of a method that already existed moved it out of its
	 category, a class could carry both spellings as two categories, and
	 the Tonel write-back filed the method under the new one (Bugs08
	 KERNB-13).  1983's compile: left the category alone; Pharo keeps the
	 previous protocol when the new one is the unclassified one; so does
	 this, by 1983's rule."
	^self compile: code
		  classified: ClassOrganizer defaultProtocol
		  notifying: requestor
]
