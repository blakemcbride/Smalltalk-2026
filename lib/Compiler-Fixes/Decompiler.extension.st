"
The Decompiler, taught the code this system's compiler actually writes.

1983's Decompiler reads the bytecodes 1983's compiler wrote, and recovers
control structures from the PLACES that compiler put its jumps.  Every
method in this image is compiled by the C compiler behind primitive 228,
which writes the same instructions in different places, and adds the
closure instructions 1983 never had.  So 1,646 of the image's 6,371
methods failed to decompile -- `this collection is empty' from Object>>
isKindOf:, `unusedBytecode' from every method holding a closure -- while
the manual said the decompiler worked, and Behavior>>sourceCodeForMethod:at:
falls back to it for any method with no source (Bugs5 COMP-7).

WHAT IS DIFFERENT.  The C compiler compiles every inlined message for its
VALUE, and the layouts are fixed (src/compiler/compiler.c, compile_inline_
conditional, compile_inline_and_or, compile_inline_while):

    cond  jumpIf L1  arm1  jump L2  L1: arm2  L2:          ifTrue:ifFalse:
    cond  jumpIf L1  arm1  jump L2  L1: nil   L2:          ifTrue: alone
    cond  jumpIf L1  arm1  jump L2  L1: false L2:          and:  (true: or:)
    L0: test  jumpIf L2  body pop  jump L0  L2: [nil]      whileTrue:

and an arm that returns is still followed by its jump, and a statement
whose value is not wanted is still followed by its pop, though neither can
run.  1983's compiler left those out, and 1983's Decompiler depended on
their absence: Object>>isKindOf: is `ifTrue: [^true] ifFalse: [^...]',
whose dead `pop' after the conditional found nothing to pop.

So the structures are recovered from the C layout, which is simpler than
1983's because it is uniform: every conditional's first arm ends in the
jump over the second, and that jump runs backwards exactly when the
conditional is a loop's exit.  A conditional is always pushed as a value,
as the compiler treated it, and whatever follows -- a pop, a store, a
send -- consumes it as it did when it ran.  Anything after a return in the
same run of code is skipped, because it is the dead glue above and nothing
can jump into it.  The loop's trailing nil is the one thing the compiler
sometimes takes back (discard_statement_value); when it is there the loop
is the value it was compiled as, and when it is not the loop was a
statement.  A nil that belongs to the NEXT statement is read as the loop's
own -- the loop answers nil, so the method decompiled means the same.

CLOSURES.  Bytecode 143 is a closure whose copied values were pushed just
before it and whose body follows; 140-142 reach a temporary held in a
vector shared with blocks; 138 makes such a vector, or, with its top bit
set, a brace array from the values on the stack.  A closure's body is
decompiled in a frame of its own -- arguments, then the copied values
(which ARE the outer variables, so they print with the outer names), then
its vector, then its local temporaries -- and the temporaries it uses are
declared in the block.  The nils that start each local are read as values
pushed and left behind, and removed when the body ends.

Variables are named t1, t2, ... in the order a frame first needs them, as
1983 named a method's temporaries; source is what carries real names.

INLINED BLOCKS' TEMPORARIES.  An inlined block that declares a temporary
a closure inside it captures makes a vector of its own where it begins,
on every entry (Bugs6 COMP-5), so that each iteration's closures see
their own variable.  The vector's names are declared in THAT block --
`[i < 3] whileTrue: [| t4 | t4 _ i. ...]' -- and not with the method's
or the closure's temporaries: declared further out, the text compiled to
the code before COMP-5, one variable for every iteration, and a loop of
closures that answered (0 1 2) came back answering (2 2 2) (Bugs07
COMP-4).  Each inlined block read -- a conditional's arm, a loop's test
and body -- opens a scope; a vector stored into the frame while it is
open is that block's, is declared in its BlockNode when it closes, and
its frame slot is emptied then, so nothing further out declares it too.

Two instance variables are not 1983's meaning any longer.  lastJumpPc
served only the jump analysis this file replaces, and counts temporary
names here; exit, the same analysis's jump target, holds the scopes of
the inlined blocks being read.  Decompiler is a 1983 class whose
definition this library does not redefine, and state needs somewhere to
live that is the instance's own: a class variable would be shared by two
workers decompiling at once.
"
Extension { #name : 'Decompiler' }

{ #category : '*Compiler-Fixes' }
Decompiler >> decompile: aSelector in: aClass method: aMethod using: aConstructor [
	"Answer a parse tree, a MethodNode, for aMethod.  1983's, with the
	 method's prologue -- the vector a closure-dialect method makes for the
	 temporaries its blocks share -- read before the body, and the method's
	 temporaries those that the decompiled body names."
	| block vectorSlot vars |
	constructor := aConstructor.
	method := aMethod.
	self initSymbols: aClass.
	lastJumpPc := tempVars size.
	tempVars := tempVars , (Array new: 256 - tempVars size).
	"The method's own scope: no inlined block is open yet."
	exit := OrderedCollection with: OrderedCollection new.
	vectorSlot := nil.
	method isQuick
		ifTrue: [block := self quickMethod]
		ifFalse: [
			stack := OrderedCollection new: method frameSize.
			statements := OrderedCollection new: 20.
			super method: method pc: method initialPC.
			vectorSlot := self methodPrologue.
			block := self blockTo: method endPC + 1.
			stack isEmpty ifFalse: [self error: 'stack not empty']].
	vars := OrderedCollection new.
	"Every vector left in the frame declares the variables it holds: the
	 prologue's.  An inlined block's was declared in that block, and its
	 slot emptied, when the block's scope closed."
	1 to: 256 do: [:i | | each |
		each := tempVars at: i.
		(each isKindOf: Array)
			ifTrue: [self vector: each do: [:node |
						(vars includes: node) ifFalse: [vars addLast: node]]]
			ifFalse: [(each isKindOf: ParseNode) ifTrue: [vars addLast: each]]].
	^constructor
		codeMethod: aSelector
		block: block
		tempVars: vars asArray
		primitive: method primitive
		class: aClass
]

{ #category : '*Compiler-Fixes' }
Decompiler >> methodPrologue [
	"Read the vector a closure-dialect method makes before its first
	 statement, if it makes one: `138 size' and a store into the slot that
	 holds it, then the arguments that live in it moved across.  Answer the
	 slot, or nil."
	| vector slot |
	(self vectorCreationAt: pc) ifFalse: [^nil].
	vector := Array new: (method at: pc + 1).
	pc := pc + 2.
	(method at: pc) // 8 = 13
		ifTrue: [slot := (method at: pc) - 104. pc := pc + 1]
		ifFalse: [
			((method at: pc) = 130 and: [(method at: pc + 1) // 64 = 1])
				ifFalse: [^self error: 'unrecognised method prologue'].
			slot := (method at: pc + 1) \\ 64.
			pc := pc + 2].
	tempVars at: slot + 1 put: vector.
	self moveArguments: method numArgs into: vector at: slot.
	^slot
]

{ #category : '*Compiler-Fixes' }
Decompiler >> vectorCreationAt: index [
	"Is there a vector made at index -- 138 with a size, not the brace
	 form, which has the top bit of its operand set?"
	^(method at: index) = 138 and: [(method at: index + 1) < 128]
]

{ #category : '*Compiler-Fixes' }
Decompiler >> moveArguments: argumentCount into: vector at: slot [
	"Skip the prologue's `push argument; popIntoRemote' pairs, which move
	 each argument a block shares and assigns into the vector, and make the
	 vector's entry the argument itself.  The compiler numbers a vector in
	 declaration order and arguments are declared first, so the k-th move
	 stores the k-th entry, from arguments in increasing order."
	| entry last argument length |
	entry := 0.
	last := -1.
	[length := 0.
	 (method at: pc) // 16 = 1
		ifTrue: [argument := (method at: pc) - 16. length := 1]
		ifFalse: [((method at: pc) = 128 and: [(method at: pc + 1) // 64 = 1])
			ifTrue: [argument := (method at: pc + 1) \\ 64. length := 2]].
	 length > 0
		and: [argument < argumentCount
		and: [argument > last
		and: [(method at: pc + length) = 142
		and: [(method at: pc + length + 1) = entry
		and: [(method at: pc + length + 2) = slot]]]]]]
			whileTrue: [
				vector at: entry + 1 put: (tempVars at: argument + 1).
				entry := entry + 1.
				last := argument.
				pc := pc + length + 3]
]

{ #category : '*Compiler-Fixes' }
Decompiler >> vector: vector do: aBlock [
	"The variables a vector holds that the code reached."
	vector do: [:each | each isNil ifFalse: [aBlock value: each]]
]

{ #category : '*Compiler-Fixes' }
Decompiler >> freshTemp [
	"A temporary with a name no other in this method has."
	lastJumpPc := lastJumpPc + 1.
	^constructor codeTemp: lastJumpPc - 1
]

{ #category : '*Compiler-Fixes' }
Decompiler >> tempAt: offset [
	"The variable in frame slot offset, made the first time it is asked
	 for: a closure's locals are not known until its body uses them."
	| node |
	node := tempVars at: offset + 1.
	node isNil ifTrue: [tempVars at: offset + 1 put: (node := self freshTemp)].
	^node
]

{ #category : '*Compiler-Fixes' }
Decompiler >> pushTemporaryVariable: offset [
	"1983's, through tempAt:, which makes a closure's local the first time
	 the body names it."
	stack addLast: (self tempAt: offset)
]

{ #category : '*Compiler-Fixes' }
Decompiler >> remote: index in: vectorSlot [
	"The variable at index in the vector in frame slot vectorSlot."
	| vector node |
	vector := tempVars at: vectorSlot + 1.
	(vector isKindOf: Array)
		ifFalse: [^self error: 'a remote temporary with no vector'].
	node := vector at: index + 1.
	node isNil ifTrue: [vector at: index + 1 put: (node := self freshTemp)].
	^node
]

{ #category : '*Compiler-Fixes' }
Decompiler >> interpretNextInstructionFor: client [
	"1983's dispatch, and the closure dialect's five instructions, which
	 1983's answered `unusedBytecode'.  InstructionStream decodes them
	 too now, for the debugger's simulation and the instruction printer
	 (lib/Kernel-Methods/InstructionStream.extension.st), but into the
	 messages those clients send; the Decompiler wants the operands in its
	 own shape -- a remote temporary as the node it names, a closure as
	 its body's extent -- so it reads them here before 1983's dispatch
	 sees them."
	| byte operand |
	byte := method at: pc.
	byte = 138 ifTrue: [
		operand := method at: pc + 1.
		pc := pc + 2.
		^self pushNewArray: operand].
	(byte between: 140 and: 142) ifTrue: [
		operand := self remote: (method at: pc + 1) in: (method at: pc + 2).
		pc := pc + 3.
		stack addLast: operand.
		byte = 140 ifTrue: [^self].
		^self doStore: (byte = 141 ifTrue: [stack] ifFalse: [statements])].
	byte = 143 ifTrue: [
		operand := method at: pc + 1.
		pc := pc + 4.
		^self
			closureCopying: operand // 16
			arguments: operand \\ 16
			size: (method at: pc - 2) * 256 + (method at: pc - 1)].
	^super interpretNextInstructionFor: client
]

{ #category : '*Compiler-Fixes' }
Decompiler >> pushNewArray: operand [
	"A brace array: the elements are on the stack.  It decompiles as a
	 BraceNode, which is the cascade Parser>>braceExpression builds for the
	 same source, `(Array new: n) at: 1 put: a; ...; yourself', and prints
	 as the braces: printed as the cascade, a method near the 63-literal
	 limit or a jump's range decompiled to text that did not compile
	 (Bugs08 COMP-15).

	 Or a vector -- the operand's top bit clear -- made where an inlined
	 block that declares temporaries its closures share begins: the
	 compiler makes one afresh on every entry (Bugs6 COMP-5), and that is
	 not a prologue, which is read before this could see it.  The vector
	 goes on the stack as what it is, and the store that follows puts it
	 in its frame slot, as popIntoTemporaryVariable: knows to.  Three
	 methods of the image -- joinUsing:, reduceRight:, partNamed: -- were
	 refused here as `a temporary vector outside a prologue' (Bugs5
	 COMP-7's one remaining count)."
	| count elements receiver messages |
	operand < 128 ifTrue: [^stack addLast: (Array new: operand)].
	count := operand - 128.
	elements := Array new: count.
	count to: 1 by: -1 do: [:i | elements at: i put: stack removeLast].
	receiver := constructor
		codeMessage: (constructor codeAnyLitInd: (Smalltalk associationAt: #Array))
		selector: (constructor codeAnySelector: #new:)
		arguments: (Array with: (constructor codeAnyLiteral: count)).
	messages := OrderedCollection new.
	1 to: count do: [:i |
		messages addLast: (constructor
			codeCascadedMessage: (constructor codeAnySelector: #at:put:)
			arguments: (Array
				with: (constructor codeAnyLiteral: i)
				with: (elements at: i)))].
	messages addLast: (constructor
		codeCascadedMessage: (constructor codeAnySelector: #yourself)
		arguments: #()).
	stack addLast: (BraceNode new
		elements: elements
		receiver: receiver
		messages: messages asArray)
]

{ #category : '*Compiler-Fixes' }
Decompiler >> popIntoTemporaryVariable: offset [
	"1983's -- unless what is popped is a vector just made (see
	 pushNewArray:), which belongs in the frame slot and is no statement,
	 and to the inlined block being read, whose scope records it with
	 where it was made and where it is kept."
	| vector |
	(stack notEmpty and: [stack last isKindOf: Array]) ifTrue: [
		vector := stack removeLast.
		exit last addLast: (Array with: lastPc with: offset with: vector).
		^tempVars at: offset + 1 put: vector].
	self pushTemporaryVariable: offset; doStore: statements
]

{ #category : '*Compiler-Fixes' }
Decompiler >> openInlinedScope [
	"Begin reading an inlined block: the vectors stored from here until
	 the matching close are its own."
	^exit addLast: OrderedCollection new
]

{ #category : '*Compiler-Fixes' }
Decompiler >> close: scope declaringIn: aBlockNode [
	"Finish reading the inlined block that opened scope, now aBlockNode:
	 declare in it the variables of the vectors it made, and empty their
	 frame slots, so that neither an enclosing block, nor the closure or
	 method the frame belongs to, declares them again.  The slot is the
	 block's alone: code after the block does not read it, and a later
	 block that reuses it makes it again.  Answer aBlockNode."
	| nodes |
	exit removeLast == scope
		ifFalse: [^self error: 'inlined blocks closed out of order'].
	nodes := OrderedCollection new.
	scope do: [:entry |
		self vector: (entry at: 3) do: [:node |
			(nodes includes: node) ifFalse: [nodes addLast: node]].
		(tempVars at: (entry at: 2) + 1) == (entry at: 3)
			ifTrue: [tempVars at: (entry at: 2) + 1 put: nil]].
	aBlockNode declareTemporaries: nodes.
	^aBlockNode
]

{ #category : '*Compiler-Fixes' }
Decompiler >> inlinedBlockTo: end [
	"blockTo:, for an inlined block: a conditional's arm.  See
	 openInlinedScope."
	| scope |
	scope := self openInlinedScope.
	^self close: scope declaringIn: (self blockTo: end)
]

{ #category : '*Compiler-Fixes' }
Decompiler >> closureCopying: copiedCount arguments: argumentCount size: size [
	"A closure: copiedCount values were pushed before it, and its body is
	 the next size bytes, decompiled in a frame of its own.  See the class
	 comment for the frame's layout.  Push the BlockNode."
	| copied outerFrame frame arguments base bodyEnd stackPos blockPos returned
	  value block locals vectorSlot |
	copied := Array new: copiedCount.
	copiedCount to: 1 by: -1 do: [:i | copied at: i put: stack removeLast].
	bodyEnd := pc + size.
	outerFrame := tempVars.
	frame := Array new: 256.
	tempVars := frame.
	arguments := (1 to: argumentCount) collect: [:i | self freshTemp].
	1 to: argumentCount do: [:i | frame at: i put: (arguments at: i)].
	1 to: copiedCount do: [:i | frame at: argumentCount + i put: (copied at: i)].
	base := argumentCount + copiedCount.
	vectorSlot := nil.
	(self vectorCreationAt: pc) ifTrue: [
		vectorSlot := base.
		frame at: base + 1 put: (Array new: (method at: pc + 1)).
		base := base + 1.
		pc := pc + 2.
		self moveArguments: argumentCount into: (frame at: vectorSlot + 1) at: vectorSlot].
	stackPos := stack size.
	blockPos := statements size.
	returned := self scanTo: bodyEnd.
	value := (returned not and: [stack size > stackPos])
		ifTrue: [stack removeLast]
		ifFalse: [nil].
	"Whatever else is left is the nils that started the locals."
	[stack size > stackPos] whileTrue: [stack removeLast].
	value isNil ifFalse: [statements addLast: value].
	block := constructor codeBlock: (self popTo: blockPos) returns: returned.
	lastReturnPc := -1.
	locals := OrderedCollection new.
	base + 1 to: frame size do: [:i | | each |
		each := frame at: i.
		(each isKindOf: ParseNode) ifTrue: [locals addLast: each].
		"A vector no inlined block claimed: none is left now -- each is
		 declared in its own block (close:declaringIn:) -- but one would
		 still have to be declared somewhere."
		(each isKindOf: Array) ifTrue: [
			self vector: each do: [:node |
				((arguments includes: node) or: [locals includes: node])
					ifFalse: [locals addLast: node]]]].
	vectorSlot isNil ifFalse: [
		self vector: (frame at: vectorSlot + 1) do: [:each |
			((arguments includes: each) or: [locals includes: each])
				ifFalse: [locals addLast: each]]].
	block declareTemporaries: locals.
	tempVars := outerFrame.
	pc := bodyEnd.
	stack addLast: (constructor codeArguments: arguments block: block)
]

{ #category : '*Compiler-Fixes' }
Decompiler >> scanTo: end [
	"Decompile from pc up to end, leaving what it makes on the stack and in
	 statements.  Answer whether the run ended in a return; anything after
	 one is the compiler's dead glue -- a jump over an else, a pop of a
	 value that never arrives -- and is passed over."
	| here |
	[pc < end] whileTrue: [
		here := lastPc := pc.
		limit := end.
		self interpretNextInstructionFor: self.
		lastReturnPc = here ifTrue: [
			pc := end.
			lastPc := here.
			^true]].
	^false
]

{ #category : '*Compiler-Fixes' }
Decompiler >> statementsTo: end [
	"Decompile from pc up to end and answer the statements.  If a value is
	 left over it is the run's value and becomes the last statement, and
	 hasValue says so.  Leave pc = end."
	| blockPos stackPos returned |
	blockPos := statements size.
	stackPos := stack size.
	returned := self scanTo: end.
	(hasValue := returned not and: [stack size > stackPos])
		ifTrue: [statements addLast: stack removeLast].
	returned ifFalse: [lastReturnPc := -1].
	^self popTo: blockPos
]

{ #category : '*Compiler-Fixes' }
Decompiler >> methodReturnTop [
	"1983's, without the jump bookkeeping that scanTo: replaces."
	lastReturnPc := lastPc.
	statements addLast: stack removeLast
]

{ #category : '*Compiler-Fixes' }
Decompiler >> jump: dist [
	"Every unconditional jump the compiler writes is read as part of the
	 structure it belongs to -- the end of a conditional's first arm, a
	 loop's way back, the jump over a Blue Book block -- so one met on its
	 own is code this reading does not understand, and is said so rather
	 than decompiled into something that means something else."
	self error: 'a jump outside any structure'
]

{ #category : '*Compiler-Fixes' }
Decompiler >> jump: dist if: condition [
	"A conditional jump: an inlined ifTrue:ifFalse: (or one of its
	 shorter forms, which print from the same node), or the exit test of a
	 loop.  The jump at the end of the first arm says which; see the class
	 comment for the layouts."
	| condPc elseStart end skip byte skipDist cond trueBlock falseBlock thenBlock
	  elseBlock testPc test body node scope testBlock bodyBlock |
	condPc := lastPc.
	elseStart := pc + dist.
	end := limit.
	skip := elseStart - 2.
	byte := method at: skip.
	(byte between: 160 and: 167)
		ifFalse: [^self error: 'a conditional with no jump at the end of its arm'].
	skipDist := byte - 164 * 256 + (method at: skip + 1).
	cond := stack removeLast.
	skipDist < 0 ifTrue: [
		"A loop: the test runs from the jump's target up to here.  It has
		 been read once already, as the end of the run it closes; that
		 reading's statements are taken back below, and a vector it made
		 goes with them, or the enclosing block would declare it too."
		testPc := elseStart + skipDist.
		exit last removeAll: (exit last select: [:entry |
			(entry at: 1) >= testPc and: [(entry at: 1) < condPc]]).
		pc := testPc.
		scope := self openInlinedScope.
		test := self statementsTo: condPc.
		test size - 1 timesRepeat: [statements removeLast].
		testBlock := self close: scope declaringIn: (constructor codeBlock: test returns: false).
		pc := condPc + 2.
		scope := self openInlinedScope.
		body := self statementsTo: skip.
		bodyBlock := self
			close: scope
			declaringIn: (constructor codeBlock: body returns: false).
		node := constructor
			codeMessage: testBlock
			selector: (constructor
				codeSelector: (body isEmpty
					ifTrue: [condition ifTrue: [#whileFalse] ifFalse: [#whileTrue]]
					ifFalse: [condition ifTrue: [#whileFalse:] ifFalse: [#whileTrue:]])
				code: #macro)
			arguments: (body isEmpty
				ifTrue: [#()]
				ifFalse: [Array with: bodyBlock]).
		pc := elseStart.
		(pc < end and: [(method at: pc) = 115])
			ifTrue: [pc := pc + 1. stack addLast: node]
			ifFalse: [statements addLast: node].
		^self].
	thenBlock := self inlinedBlockTo: skip.
	pc := elseStart.
	elseBlock := self inlinedBlockTo: elseStart + skipDist.
	"The arm taken when the condition is true comes first."
	condition
		ifTrue: [trueBlock := elseBlock. falseBlock := thenBlock]
		ifFalse: [trueBlock := thenBlock. falseBlock := elseBlock].
	"`x or: [false]' and `x and: [true]' both come out as ifTrue: [true]
	 ifFalse: [false], and MessageNode>>printIfOn:indent: prints that as
	 and:.  The jump tells them apart: or: is compiled as a jump on true
	 over its argument, and: as a jump on false.  The node is an or: for
	 the one the printer would get wrong (Bugs08 COMP-32)."
	stack addLast: (constructor
		codeMessage: cond
		selector: (constructor
			codeSelector: ((condition
					and: [(trueBlock isJust: (constTable at: 2))
					and: [falseBlock isJust: (constTable at: 3)]])
				ifTrue: [#or:]
				ifFalse: [#ifTrue:ifFalse:])
			code: #macro)
		arguments: (Array with: trueBlock with: falseBlock)).
	pc := elseStart + skipDist
]

{ #category : '*Compiler-Fixes' }
Decompiler >> send: selector super: superFlag numArgs: numArgs [
	"1983's, with a cascade to super read as one (Bugs10 COMP-6).

	 The C compiler compiles `super yourself; printString' as it compiles
	 any cascade -- push self, dup, send-super yourself, pop, send-super
	 printString -- and this method reads a cascade by the receiver each
	 send takes off the stack: the CascadeFlag the dup pushed makes it a
	 cascaded message, and the last one gathers them under the receiver
	 the dup copied.  1983 put the super node in the receiver's place
	 first, whenever the send was a super send, so a super send's receiver
	 was never the flag: each message was built as an ordinary `super
	 foo', the flag and the depth the dup saved stayed on the stack, and
	 the method failed with `stack not empty' -- or, inside a larger
	 expression, the next message took the depth for an operand and
	 printing the tree failed on a SmallInteger.  1983's compiler could
	 not compile the construct, so its Decompiler never met one.

	 So the receiver is asked about the flag first, and super takes the
	 place of an ordinary send's receiver, as before, and of the cascade's
	 receiver -- the self the dup copied -- when the cascade is closed:
	 every message of a cascade to super is a super send."

	| args rcvr selNode msgNode messages receiver |
	args := Array new: numArgs.
	(numArgs to: 1 by: -1) do:
		[:i | args at: i put: stack removeLast].
	rcvr := stack removeLast.
	(superFlag and: [rcvr ~~ CascadeFlag]) ifTrue: [rcvr := constructor codeSuper].
	(selector == #blockCopy: and: [self checkForBlock: rcvr])
		ifFalse:
			[selNode := constructor codeAnySelector: selector.
			rcvr == CascadeFlag
				ifTrue:
					[msgNode := constructor
						codeCascadedMessage: selNode
						arguments: args.
					stack last == CascadeFlag
						ifFalse:
							["Last message of a cascade"
							statements addLast: msgNode.
							messages := self popTo: stack removeLast.  "Depth saved by first dup"
							receiver := stack removeLast.
							superFlag ifTrue: [receiver := constructor codeSuper].
							msgNode := constructor
								codeCascade: receiver
								messages: messages]]
				ifFalse:
					[msgNode := constructor
						codeMessage: rcvr
						selector: selNode
						arguments: args].
			stack addLast: msgNode]
]
