"
Three methods that found their class by naming selectorAtMethod:setClass:'s
block argument after a temporary: in the closures dialect a recompile left the
temporary nil, so every context's mclass answered nil, its printString failed,
and its sourceCode could not be found (Bugs10 COMP-1; see
RunArray.extension.st).
"
Extension { #name : 'ContextPart' }

{ #category : '*Scope-Fixes' }
ContextPart >> sourceCode [
	"Answer the source form of the receiver's method.

	 1983's own, its block now writing mclass (Bugs10 COMP-1)."

	| mclass selector method |
	method := self method.
	selector := self receiver class selectorAtMethod: method setClass: [:c | mclass := c].
	^ mclass sourceCodeForMethod: method at: selector
]

{ #category : '*Scope-Fixes' }
ContextPart >> mclass [
	"Answer the class in which the receiver's method was found.

	 1983's own, its block now writing mclass (Bugs10 COMP-1)."

	| mclass |
	self receiver class selectorAtMethod: self method setClass: [:c | mclass := c].
	^mclass
]

{ #category : '*Scope-Fixes' }
ContextPart >> printOn: aStream [
	"1983's own, its block now writing mclass (Bugs10 COMP-1)."

	| mclass selector class |
	selector :=
		(class := self receiver class)
			selectorAtMethod: self method
			setClass: [:c | mclass := c].
	selector == #?
		ifTrue:
			[aStream nextPut: $?; print: self method who.
			^self].
	aStream nextPutAll: class name.
	mclass == class
		ifFalse:
			[aStream nextPut: $(.
			aStream nextPutAll: mclass name.
			aStream nextPut: $)].
	aStream nextPutAll: '>>'.
	aStream nextPutAll: selector
]
