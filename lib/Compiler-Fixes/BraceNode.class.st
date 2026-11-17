"
A brace array, `{a. b. c}', read back from the method it was compiled into.

The compiled form is the elements and one bytecode, 138, that gathers them
into an Array: no literal and no send.  The Decompiler used to read it as the
cascade Parser>>braceExpression builds for the same source,

	(Array new: 3) at: 1 put: a; at: 2 put: b; at: 3 put: c; yourself

which is the same program and a bigger one: two literals the method did not
have, Array and yourself, and an at:put: with its index for every element.
Decompiled text is compiled again wherever the system has no source to show,
and there a method near a limit no longer fitted -- `^{1000. ... 1060} size'
came back as `more than 63 literals referenced', and a brace inside a long
loop as a loop too long to jump back over (Bugs08 COMP-15).

So I am that cascade, for anything that asks a node to generate code, and I
print as the braces the method was written with.  The compiler that reads
decompiled text back accepts braces in every dialect whose methods contain
bytecode 138.
"
Class {
	#name : 'BraceNode',
	#superclass : 'CascadeNode',
	#instVars : [
		'elements'
	],
	#category : 'Compiler-Fixes'
}

{ #category : 'initialize-release' }
BraceNode >> elements: nodes receiver: rcvr messages: msgs [
	"nodes are the elements in order; rcvr and msgs the cascade that builds
	 the same Array, for code generation."
	elements := nodes.
	self receiver: rcvr messages: msgs
]

{ #category : 'accessing' }
BraceNode >> elements [
	^elements
]

{ #category : 'printing' }
BraceNode >> printOn: aStream indent: level [
	"Each element is a whole expression -- a cascade or an assignment
	 included -- and the period between them is all that separates them,
	 so none needs parentheses."
	aStream nextPut: ${.
	1 to: elements size do: [:i |
		i > 1 ifTrue: [aStream nextPutAll: '. '].
		(elements at: i) printOn: aStream indent: level].
	aStream nextPut: $}
]

{ #category : 'printing' }
BraceNode >> printOn: aStream indent: level precedence: p [
	"Without parentheses wherever I am: the braces already make me one
	 operand, as a literal's quotes do.  CascadeNode's answer, always in
	 parentheses, is right for the cascade I stand for and not for me."
	self printOn: aStream indent: level
]
