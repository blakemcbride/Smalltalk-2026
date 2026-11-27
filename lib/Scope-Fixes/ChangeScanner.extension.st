"
The change scanner knew whether a chunk had held a change by naming
scanClassExpression:do:'s block argument after a temporary: recompiled in
the closures dialect -- by an instance variable added to Scanner, for one --
the temporary stayed nil and every class expression was reported a second
time as an OtherChange, two changes in a chunk holding one (Bugs10 COMP-1;
see RunArray.extension.st).
"
Extension { #name : 'ChangeScanner' }

{ #category : '*Scope-Fixes' }
ChangeScanner >> scanExpression: aStream do: aBlock [
	"Scan a chunk of file consisting of an expression.  This might be a class
	definition, a class removal, a class comment change, a method removal,
	or a doIt.

	 1983's own, its block now writing item (Bugs10 COMP-1)."

	| class item |
	super scan: aStream.
	((class := self nextClass) notNil and: [tokenType == #keyword or: [tokenType == #word]])
		ifTrue:
			[self scanClassExpression: class do:
				[:each | item := each. tokenType == #doIt ifTrue: [aBlock value: each]]].
	item == nil ifTrue: [aBlock value: OtherChange new]
]
