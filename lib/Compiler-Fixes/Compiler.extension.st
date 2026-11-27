Extension { #name : 'Compiler' }

{ #category : '*Compiler-Fixes' }
Compiler >> notify: aString at: position [
	"Report a syntax error at that character position.

	 With a requestor -- a Browser's code pane, a Workspace -- the complaint
	 goes into the text where it happened and the person fixes it.  That
	 arm is 1983's and is unchanged.

	 Without one, 1983 opened a StandardSystemView and then did
	 `Processor activeProcess suspend', which is fatal headless: there is no
	 window to dismiss, so the process never resumes.  `Compiler evaluate:
	 ''#[1 2 3]''' printed `every process is blocked; nothing can run' and
	 the image exited, and `on: Error do:' around it changed nothing because
	 nothing was signalled.  That is one typo taking down a server that
	 reloads a service file, and one bad doIt taking down every other
	 worker's work with it.

	 It signals now.  See SyntaxErrorNotification for the whole argument;
	 the short version is that an unhandled Error still opens the same
	 notifier when there is a screen for it, and a handled one behaves like
	 every other error in the system.  Either way Parser>>notify:at: then
	 runs `self abort', which is the failBlock, so the compile answers what
	 the caller's ifFail: said it should."

	Cursor normal show.
	requestor == nil
		ifFalse: [^requestor insertAndSelect: aString at: (position max: 1)].
	^SyntaxErrorNotification new
		errorPosition: position;
		errorCode: (self sourceWithNotification: aString at: position);
		signal: aString
]

{ #category : '*Compiler-Fixes' }
Compiler >> sourceWithNotification: aString at: position [
	"The source being compiled with the complaint spliced in at position.

	 What the 1983 view displayed, kept because a handler that logs a failed
	 compile wants to see where.  The bounds are checked here and were not
	 there: a complaint at the very end of the text -- which `offEnd:' is
	 for -- indexes one past the last character, and copyReplaceFrom:to:with:
	 raises rather than appending."
	| source |
	source := sourceStream == nil ifTrue: [''] ifFalse: [sourceStream contents].
	(position between: 1 and: source size + 1) ifFalse: [^source].
	^source copyReplaceFrom: position to: position - 1 with: aString
]

{ #category : '*Compiler-Fixes' }
Compiler class >> primCompile: source class: aBehavior instVarNames: names classAssociation: anAssociation noPattern: aBoolean [
	"Compile source with the C compiler -- the one that built this image.

	 Answers an Array of eight: the CompiledMethod or nil, its selector,
	 the error message, the line, the character position, the name of the
	 undeclared variable if that is what went wrong, a String saying what
	 each frame of the method holds, slot by slot, which is what a
	 debugger names a context's temporaries by (MethodContext>>tempNames
	 in lib/Kernel-Methods reads it), and a String of numbers saying where
	 in the source each send and each ^ came from, which is how a
	 debugger selects the message a frame is at (Debugger>>
	 computeSourceMap, also in lib/Kernel-Methods).  It does not fail for
	 a compile error, because a compile error is an ordinary outcome; it
	 fails only if the source is not a String.

	 THE SYMBOL LOCK MUST BE HELD.  compileSource:for:noPattern: below is
	 the way in."

	<primitive: 228>
	^self primitiveFailed
]

{ #category : '*Compiler-Fixes' }
Compiler class >> primCompile: source class: aBehavior instVarNames: names classAssociation: anAssociation noPattern: aBoolean blueBook: blueBook [
	"primCompile:class:instVarNames:classAssociation:noPattern:, compiling
	 in the Blue Book dialect when blueBook is true -- blocks as Chapter
	 27's blockCopy: and BlockContext, which is how every profile compiles
	 sources/ -- and in the closures dialect when it is false.  Nothing
	 installs what this makes: it is how a debugger has the map of a 1983
	 method from the compiler that laid out its bytes (CompiledMethod>>
	 recompiledFrom:in:, Bugs08 GUI-9).

	 THE SYMBOL LOCK MUST BE HELD, as for the five-argument form."

	<primitive: 228>
	^self primitiveFailed
]

{ #category : '*Compiler-Fixes' }
Compiler class >> compileBlueBookSource: code for: aBehavior [
	"The C compiler's answer for a method's source compiled in the Blue Book
	 dialect, the Array of eight primCompile: describes, with the Symbol lock
	 held.  An undeclared name is refused rather than declared: this is a
	 question about a method that exists, and declaring would change the
	 image to answer it.  The globals lock is held across the compile, as
	 compileSource:for:noPattern:declaringUndeclared: holds it (Bugs10
	 KERNB-12), so a name moving from Undeclared to Smalltalk is found in
	 one of them."

	| source |
	source := self sourceTextOf: code.
	^LibraryLocks holdingSymbols: [ | names binding |
		names := aBehavior isNil
			ifTrue: [Array new: 0]
			ifFalse: [aBehavior allInstVarNames asArray].
		binding := aBehavior isNil
			ifTrue: [nil]
			ifFalse: [self associationFor: aBehavior].
		LibraryLocks holdingGlobals: [
			self
				primCompile: source
				class: aBehavior
				instVarNames: names
				classAssociation: binding
				noPattern: false
				blueBook: true]]
]

{ #category : '*Compiler-Fixes' }
Compiler class >> compileSource: code for: aBehavior noPattern: aBoolean [
	"With nobody to ask about an undeclared name, so one is declared."
	^self
		compileSource: code
		for: aBehavior
		noPattern: aBoolean
		declaringUndeclared: true
]

{ #category : '*Compiler-Fixes' }
Compiler class >> compileSource: code for: aBehavior noPattern: aBoolean declaringUndeclared: mayDeclare [
	"The C compiler, with everything it needs from the image and the Symbol
	 lock held.

	 The instance variable names come from allInstVarNames rather than
	 being gathered in C, so what is in scope has ONE definition -- the
	 image's -- and the two sides cannot come to differ about it.

	 UNDECLARED NAMES are the one place this has to do more than call, and
	 the caller decides which way.  1983's Encoder puts the question to the
	 requestor's EDITOR when there is one -- which is how TonelReader
	 refuses a name a file never declares, by name -- and with no editor it
	 puts the name in Undeclared bound to nil and carries on, which is what
	 makes a forward reference compile.  The C compiler reports it and
	 stops either way, so mayDeclare says which of the two this caller
	 wants: false hands the refusal back for reportFailure:of:to: to give
	 the requestor, true declares the name and compiles again.

	 The retry loop is bounded by the number of distinct names, and a name
	 already declared ends it -- otherwise a variable that cannot be
	 declared for some other reason would spin.

	 THE GLOBALS LOCK IS HELD ACROSS THE COMPILE, inside the Symbol lock
	 -- Symbols then Globals, the order the system keeps (Bugs10
	 KERNB-12).  The C compiler looks a global up in Smalltalk and then
	 in Undeclared, and every writer that moves a name from one to the
	 other -- a class definition's declare:from:, at:put: adopting a
	 forward reference, removeKey: -- adds it to one and then takes it
	 out of the other, under this lock.  Read without it, a look at
	 Smalltalk just before the add and at Undeclared just after the
	 removal found the name in neither, though it was in one of them
	 throughout: the retry after a declaration failed on the very name
	 it had declared, as another worker's class definition moved that
	 binding into Smalltalk, and the loop took it for a name that cannot
	 be declared -- 6 of 400 compiles on eight workers raised `undeclared
	 variable' and installed nothing, and a requestor's compile refused a
	 name that was there.  The arguments are made first, inside the
	 Symbol lock alone: associationFor: reads Smalltalk, which a reader
	 may do in a process holding the globals lock but not the other way
	 about.  Nothing inside runs Smalltalk code but the primitive, and a
	 compile is the length of time a Smalltalk at: on another worker
	 waits."

	| source answer name sym declared fresh |
	source := self sourceTextOf: code.
	declared := Set new.
	[true] whileTrue: [
		answer := LibraryLocks holdingSymbols: [ | names binding |
			names := aBehavior isNil
				ifTrue: [Array new: 0]
				ifFalse: [aBehavior allInstVarNames asArray].
			binding := aBehavior isNil
				ifTrue: [nil]
				ifFalse: [self associationFor: aBehavior].
			LibraryLocks holdingGlobals: [
				self
					primCompile: source
					class: aBehavior
					instVarNames: names
					classAssociation: binding
					noPattern: aBoolean]].
		(answer at: 1) notNil ifTrue: [^answer].
		name := answer at: 6.
		(mayDeclare not or: [name isNil or: [declared includes: name]])
			ifTrue: [^answer].
		declared add: name.
		"Under the lock Smalltalk's writers hold.  Undeclared is a plain
		 Dictionary written from every worker that compiles, and two
		 stores at once -- both finding the same empty slot, or one
		 growing the table under the other -- lost one of them: eight
		 workers compiling a hundred unknown names each kept 600-700 of
		 the 800 (Bugs6 KERNB-6).  The method compiled against a lost
		 binding holds an Association in no dictionary, which no later
		 declaration can ever adopt.  The same lock as Smalltalk's because
		 lockedAt:put: reads Undeclared under it already; the other
		 writers are Encoder>>declareUndeclared: and declare:from:.

		 The Symbol is made BEFORE the lock is taken.  Interning takes
		 the Symbol lock, and the compile above takes the globals lock
		 inside the Symbol lock (associationFor: reads Smalltalk), so
		 interning inside this one is the two locks in the other order:
		 eight workers compiling stood still on the first try.

		 And the name is stored only if neither dictionary has it by now,
		 asked under the same lock (Bugs10 KERNB-11).  The compile looked
		 and the store came after, with the Transcript line and the
		 interning between them and no question asked, so another worker's `Smalltalk at: #X
		 put:' -- or a class definition, the same move -- often found
		 nothing in Undeclared to adopt and made a fresh binding in
		 Smalltalk, and this put a second `X -> nil' into Undeclared
		 beside it: 280 rounds of 300 on eight workers.  The retry bound
		 to Smalltalk's, so nothing looked wrong until the next removeKey:
		 handed the real binding to Undeclared's add:, which kept the
		 stale one and dropped it, and every method compiled in the race
		 answered nil through any later declaration of the name.  When
		 one of them has it, the retry finds it there; the Transcript line
		 is for a name this declared."
		sym := name asSymbol.
		fresh := LibraryLocks holdingGlobals: [
			((Smalltalk includesKey: sym) or: [Undeclared includesKey: sym])
				ifTrue: [false]
				ifFalse: [Undeclared at: sym put: nil. true]].
		fresh ifTrue: [Transcript show: ' (' , name , ' is Undeclared) ']]
]

{ #category : '*Compiler-Fixes' }
Compiler class >> associationFor: aBehavior [
	"An Association whose value is that class, for a super send.

	 Encoder>>associationFor: word for word: a super send reads its lookup
	 class from the method's last literal, and a metaclass has no name in
	 Smalltalk, so it gets a keyless Association.  All the interpreter reads
	 is the value."

	| name |
	name := Smalltalk keyAtValue: aBehavior ifAbsent: [nil].
	name isNil ifTrue: [^Association new value: aBehavior].
	^Smalltalk associationAt: name
]

{ #category : '*Compiler-Fixes' }
Compiler class >> put: bytes intoTrailerOf: aMethod [
	"The three bytes at the end of a CompiledMethod that say where its
	 source is.

	 MethodNode>>generate: wrote these, and the C compiler leaves room for
	 them and zeroes them, so this is the same three stores at the same
	 three places."

	bytes isNil ifTrue: [^aMethod].
	1 to: 3 do: [:i | aMethod at: aMethod size - 3 + i put: (bytes at: i)].
	^aMethod
]

{ #category : '*Compiler-Fixes' }
Compiler class >> reportFailure: answer of: code to: requestor [
	"Tell whoever asked that the compile failed, where Compiler>>notify:at:
	 would have.

	 The same two arms, because the requestor protocol has to stay what it
	 was: an editor is sent insertAndSelect:at: and puts the complaint into
	 the text at that position -- TonelReader implements it too -- and with
	 nobody to tell, a SyntaxErrorNotification is signalled.  What is new is
	 that the position is a real one: the C compiler answers the character
	 the token started at, so the selection lands on the offending token
	 rather than at the start of the method.

	 The two arms count from different places, and that is why the offset is
	 added to one of them and not the other.  The C compiler counts from the
	 start of the text it was given, which is the SELECTION; an editor's
	 insertAndSelect:at: counts from the start of the pane.  A notification
	 carries the selection as its errorCode, so its position belongs to
	 that."

	| message position source |
	message := answer at: 3.
	position := (answer at: 5) max: 1.
	Cursor normal show.
	requestor isNil ifFalse: [
		^requestor
			insertAndSelect: message
			at: position + (self sourceOffsetOf: code)].
	source := self sourceTextOf: code.
	^SyntaxErrorNotification new
		errorPosition: position;
		errorCode: ((position between: 1 and: source size + 1)
			ifTrue: [source copyReplaceFrom: position to: position - 1 with: message]
			ifFalse: [source]);
		signal: message
]

{ #category : '*Compiler-Fixes' }
Compiler class >> sourceTextOf: textOrStream [
	"The text, whatever it arrived as.

	 compile: and evaluate: take a String, a Text, or a stream on either,
	 because 1983's from:class:context:notifying: took all three.

	 A READ STREAM IS READ FROM WHERE IT STANDS, and `contents' is not that.
	 PositionableStream>>contents answers `collection copyFrom: 1 to:
	 readLimit' -- from the beginning, whatever the position -- and
	 ParagraphEditor>>selectionAsStream hands over a ReadStream on the WHOLE
	 pane bounded to the selection: `on: text from: startBlock stringIndex
	 to: stopBlock stringIndex - 1', which sets position and readLimit and
	 copies nothing.  So `contents' answered the pane from its first
	 character down to the end of the selection, and a do it in a Workspace
	 compiled and ran everything above the selection as well.  On a pane
	 whose earlier lines still parse that is silent -- selecting the third
	 line of a workspace ran the first two again -- and on a pane holding
	 anything else, such as the answer `print it' leaves behind, the do it
	 failed with a complaint about a line the user had not selected.

	 1983 did not have this: its Parser read the stream, so it began where
	 the stream stood.  The C compiler takes a String, and this is the
	 method that makes one.

	 Non-destructive, because a failed compile asks for the same text again
	 to report where it went wrong."

	| all from |
	textOrStream isString ifTrue: [^textOrStream].
	(textOrStream isKindOf: ReadStream) ifTrue: [
		all := textOrStream contents asString.
		from := textOrStream position + 1.
		from > all size ifTrue: [^''].
		^all copyFrom: (from max: 1) to: all size].
	(textOrStream respondsTo: #contents)
		ifTrue: [^textOrStream contents asString].
	^textOrStream asString
]

{ #category : '*Compiler-Fixes' }
Compiler class >> sourceOffsetOf: textOrStream [
	"How many characters stand before what sourceTextOf: answers.

	 Which is what turns a position the C compiler counted inside the
	 selection into a position in the pane the requestor is holding.  Zero
	 for anything that is not a read stream, since then the text IS the
	 whole of what was given."

	(textOrStream isKindOf: ReadStream) ifTrue: [^textOrStream position max: 0].
	^0
]

{ #category : '*Compiler-Fixes' }
Compiler >> evaluate: textOrStream in: aContext to: receiver notifying: aRequestor ifFail: failBlock [
	"Compile the text as a doIt and run it on receiver.

	 The C compiler, for the same reason Behavior>>compile:notifying:
	 trailer:ifFail: uses it: a doIt evaluated in a workspace should mean
	 what the same text means in a method, and it did not -- blocks were
	 Chapter 27's, so `((1 to: 3) collect: [:i | [i]]) collect: [:b | b
	 value]' answered (3 3 3) here and (1 2 3) in a compiled method.

	 A doIt is a method BODY: temporaries, several statements, and the last
	 one's value as the answer.  That is what noPattern: says, and it is
	 what compile_statements already meant by `inside a block'.

	 THE DEBUGGER'S CASE IS NOT ROUTED and cannot be.  Evaluating in a
	 CONTEXT means the text can name that context's temporaries, which
	 1983's Encoder arranges by binding homeContext and mapping each name to
	 a tempAt: send.  The C compiler has no notion of a context, so when
	 aContext is not nil this falls back to the compiler that does.  The
	 fallback is the 1983 one in every respect, blocks included, which is
	 the honest cost of the exception and is written down rather than
	 discovered.

	 The fallback is basicEvaluate:in:to:notifying:ifFail: below, and not
	 `super': this method REPLACES the one of the same name in the same
	 method dictionary -- lib/Concurrency's, which is 1983's -- so super
	 here is Object, which has no such method, and every `do it' in a
	 Debugger's code pane was a doesNotUnderstand on the Compiler itself
	 (Bugs3 B62).  An override in lib/ that wants the body it replaced has
	 to keep that body under another selector; there is no other way to
	 reach it.

	 Running the method with primitive 188 rather than installing it under
	 #DoIt is lib/Concurrency's fix and is kept: one slot in one method
	 dictionary shared by every evaluation in the image is a race in three
	 steps."

	| answer method |
	aContext == nil ifFalse: [
		^self
			basicEvaluate: textOrStream
			in: aContext
			to: receiver
			notifying: aRequestor
			ifFail: failBlock].
	Cursor execute show.
	class := receiver class.
	answer := Compiler
		compileSource: (Compiler sourceTextOf: textOrStream)
		for: class
		noPattern: true
		declaringUndeclared: aRequestor isNil.
	method := answer at: 1.
	method isNil ifTrue: [
		Compiler reportFailure: answer of: textOrStream to: aRequestor.
		^failBlock value].
	Cursor normal show.
	^receiver withArgs: #() executeMethod: method
]

{ #category : '*Compiler-Fixes' }
Compiler >> basicEvaluate: textOrStream in: aContext to: receiver notifying: aRequestor ifFail: failBlock [
	"1983's evaluate:in:to:notifying:ifFail: as lib/Concurrency rewrote
	 it, kept here verbatim under its own selector because the method
	 above overwrote it and still needs it for the one case the C
	 compiler cannot take, a doIt in a context (Bugs3 B62).  The image's
	 own Parser, Encoder and code generator, which know how to bind a
	 context's temporaries: `class' is the context's receiver's class,
	 the text is translated with noPattern: true into a method of one
	 argument, and the method is run on receiver with the context as that
	 argument -- primitive 188, withArgs:executeMethod:, rather than
	 installed as #DoItIn: and removed, since one slot in one method
	 dictionary shared by every worker's evaluations is the race
	 lib/Concurrency's comment describes.  Not 1983's DoItIn: text for
	 that reason alone; every other line is 1983's."
	| methodNode method value |
	Cursor execute show.
	class := (aContext == nil ifTrue: [receiver] ifFalse: [aContext receiver]) class.
	self from: textOrStream class: class context: aContext notifying: aRequestor.
	methodNode := self translate: sourceStream noPattern: true ifFail: [^failBlock value].
	method := methodNode generate: #(0 0 0).
	value := aContext == nil
		ifTrue: [receiver withArgs: #() executeMethod: method]
		ifFalse: [receiver withArgs: (Array with: aContext) executeMethod: method].
	Cursor normal show.
	^value
]
