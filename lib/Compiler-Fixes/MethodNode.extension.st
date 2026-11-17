"
The Browser's format keeps a method's pragmas.

1983's MethodNode>>printOn: prints a primitive and knows nothing else in angle
brackets, because 1983 had nothing else.  Parser>>method:context: reads
`<test>', `<shared: #serialize>' and the rest and keeps them, in the method's
literal frame (see Parser>>rememberPragmas:), and printOn: never asked for
them -- so formatting a method dropped every pragma it had, and accepting the
result made a test that was not one and a REST service method that was no
longer serialized (Bugs5 COMP-6).
"
Extension { #name : 'MethodNode' }

{ #category : '*Compiler-Fixes' }
MethodNode >> printOn: aStream [
	"1983's, plus the pragmas after the primitive, each on a line of its
	 own and with its arguments printed as literals."

	| args |
	precedence = 1
		ifTrue: [aStream nextPutAll: self selector]
		ifFalse: [
			args := ReadStream on: arguments.
			self selector keywords do: [:s |
				aStream nextPutAll: s.
				aStream space; nextPutAll: args next key.
				aStream space]].
	comment == nil ifFalse: [
		aStream crtab: 1.
		self printCommentOn: aStream indent: 1.
		aStream cr].
	temporaries size > 0 ifTrue: [
		aStream crtab: 1.
		aStream nextPutAll: '| '.
		temporaries do: [:s | aStream nextPutAll: s key. aStream space].
		aStream nextPut: $|].
	(primitive > 0 and: [(encoder pragmaSpecs anySatisfy: [:spec |
			(spec at: 1) == #primitive:error:]) not]) ifTrue: [
		aStream crtab: 1.
		self printPrimitiveOn: aStream].
	encoder pragmaSpecs do: [:spec |
		aStream crtab: 1.
		self printPragma: spec on: aStream].
	aStream crtab: 1.
	^block printStatementsOn: aStream indent: 1
]

{ #category : '*Compiler-Fixes' }
MethodNode >> printPrimitiveOn: aStream [
	"`<primitive: n>', or for a named primitive the form it was written
	 in, `<primitive: ''f'' module: ''m''>'.

	 A named primitive is primitive 117 with its descriptor -- module,
	 function and two words of the VM's scratch -- as the method's first
	 literal, and the C compiler keeps no pragma for it.  So a decompiled
	 method, whose text is what sourceCodeAt: answers when the method has
	 no source pointer, said `<primitive: 117>', which compiles to
	 primitive 117 with no descriptor: a primitive that names nothing
	 (Bugs08 COMP-21)."
	| descriptor |
	descriptor := primitive = 117 ifTrue: [encoder namedPrimitiveDescriptor].
	descriptor isNil ifTrue: [
		^aStream nextPutAll: '<primitive: '; print: primitive; nextPutAll: '>'].
	aStream
		nextPutAll: '<primitive: '; print: (descriptor at: 2);
		nextPutAll: ' module: '; print: (descriptor at: 1);
		nextPutAll: '>'
]

{ #category : '*Compiler-Fixes' }
MethodNode >> printPragma: spec on: aStream [
	"One pragma as Parser>>pragma read it: an Array of the keyword Symbol
	 and its arguments.  `<test>' is a one-element Array.

	 Two things so that the text compiles to the same pragma again
	 (Bugs08 COMP-21).  The name of primitive:error:'s temporary is a
	 name, and printed as one: it was printed as the Symbol the Parser
	 read it as, `error: #ec', which compiles to an ordinary pragma and
	 no primitive.  And an argument whose text ends in a binary
	 character, `#+', is followed by a space: `#+>' is one Symbol to the
	 lexer, so `<foo: #+>' did not compile."
	| keywords text |
	aStream nextPut: $<.
	spec size = 1
		ifTrue: [aStream nextPutAll: (spec at: 1)]
		ifFalse: [
			keywords := (spec at: 1) keywords.
			1 to: keywords size do: [:i | | arg |
				i > 1 ifTrue: [aStream space].
				aStream nextPutAll: (keywords at: i); space.
				arg := WriteStream on: (String new: 16).
				((spec at: 1) == #primitive:error: and: [i = 2])
					ifTrue: [arg nextPutAll: (spec at: i + 1)]
					ifFalse: [LiteralNode print: (spec at: i + 1) on: arg].
				text := arg contents.
				aStream nextPutAll: text].
			(text notEmpty and: ['+-*/~<>=&|@%,?!\' includes: text last])
				ifTrue: [aStream space]].
	aStream nextPut: $>
]
