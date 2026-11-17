Extension { #name : 'MessageNode' }

{ #category : '*Compiler-Fixes' }
MessageNode >> store: expr from: encoder [
	"An assignment to a name a Debugger's code pane binds to a message:
	 `ctxt tempAt: n' becomes `ctxt tempAt: n put: expr', as in 1983, and
	 `vector at: k' becomes `vector at: k put: expr' -- the binding
	 Encoder>>init:context:notifying: gives a temporary a method shares
	 with its blocks, which lives in an Array in one of the frame's slots
	 (Bugs07 X-27)."
	| storeSelector |
	storeSelector := selector key == #tempAt:
		ifTrue: [#tempAt:put:]
		ifFalse: [selector key == #at: ifTrue: [#at:put:] ifFalse: [nil]].
	storeSelector isNil ifTrue: [^self error: 'cant transform this message'].
	^MessageNode new
		receiver: receiver
		selector: storeSelector
		arguments: (arguments copyWith: expr)
		precedence: precedence
		from: encoder
]

{ #category : '*Compiler-Fixes' }
MessageNode >> receiver: rcvr selector: selNode arguments: args precedence: p [
	"decompile -- 1983's, with one difference: the node is a macro only
	 when the Decompiler rebuilt it from jumps, which it marks by giving
	 the selector node the code #macro (Decompiler>>jump:if:).  1983's
	 took the macro index from the selector's NAME, so a method that
	 really SENDS ifTrue:, ifFalse:, ifTrue:ifFalse:, and: or or: -- the
	 compiler inlines them only when every argument is a literal block, and
	 `^a and: b' or `found ifTrue: aBlock ifFalse: otherBlock' is an
	 ordinary send of the method True and False define -- came back as a
	 macro, and printIfOn:indent: and isReturningIf, which assume the
	 arguments are the BlockNodes an inlined conditional has, sent isJust:
	 and returns to a VariableNode.  The method had no decompiled text at
	 all, and decompiled text is what sourceCodeForMethod:at: answers for a
	 method with no source (Bugs08 COMP-1).  And a send of ifFalse: whose
	 argument is a block with arguments printed as ifTrue:, which the
	 macro printer chooses by the arms' shapes, not by the selector.  A
	 real send prints as the keyword message it is."

	self receiver: rcvr arguments: args precedence: p.
	special := selNode code == #macro
		ifTrue: [MacroSelectors indexOf: selNode key]
		ifFalse: [0].
	selector := selNode
]

{ #category : '*Compiler-Fixes' }
MessageNode >> printIfOn: aStream indent: level [
	"1983's, with one case before its own: an or: whose argument is the
	 literal false.  An inlined conditional is a node of two arms, true
	 first, and 1983 picks the shortest form that prints those arms; for
	 [true] and [false] that is and: [true], which is `x or: [false]'
	 read the wrong way round.  The Decompiler builds such a node with
	 the selector or: when the jump says it was one (Bugs08 COMP-32)."
	(special = (MacroSelectors indexOf: #or:)
		and: [(arguments first isJust: NodeTrue)
		and: [arguments last isJust: NodeFalse]]) ifTrue:
		[^self printKeywords: #or: arguments: (Array with: arguments last)
					on: aStream indent: level].
	(arguments last isJust: NodeNil) ifTrue:
		[^self printKeywords: #ifTrue: arguments: (Array with: arguments first)
					on: aStream indent: level].
	(arguments last isJust: NodeFalse) ifTrue:
		[^self printKeywords: #and: arguments: (Array with: arguments first)
					on: aStream indent: level].
	(arguments first isJust: NodeNil) ifTrue:
		[^self printKeywords: #ifFalse: arguments: (Array with: arguments last)
					on: aStream indent: level].
	(arguments first isJust: NodeTrue) ifTrue:
		[^self printKeywords: #or: arguments: (Array with: arguments last)
					on: aStream indent: level].
	self printKeywords: #ifTrue:ifFalse: arguments: arguments
					on: aStream indent: level
]
