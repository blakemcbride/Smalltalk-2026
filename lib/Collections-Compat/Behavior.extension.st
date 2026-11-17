"
See Class.extension.st in this package: 1983's variable-name methods add to
what a pool's keys answer, and a Pharo Dictionary's keys are an Array.
"
Extension { #name : 'Behavior' }

{ #category : '*Collections-Compat' }
Behavior >> allVarNamesSelect: selectBlock [
	"A Set of every class, pool and global variable name visible to my
	 methods that satisfies selectBlock: 1983's, with each pool's keys
	 made a Set before anything is added to them.

	 1983's began `set := self classPool keys select: selectBlock' and
	 then added the shared pools', the superclass's and at the root the
	 globals' names to it; select: on a Pharo Dictionary's keys answers an
	 Array, and the first addAll: was refused as `This message is not
	 appropriate for this object' -- for every class, since the root adds
	 Smalltalk's names (Bugs08 BB-8).  The answer is a Set again, as it is
	 under every profile that keeps 1983's Dictionary."
	| set |
	set := (self classPool keys select: selectBlock) asSet.
	self sharedPools do: [:pool | set addAll: (pool keys select: selectBlock)].
	superclass == nil
		ifTrue: [set addAll: (Smalltalk keys select: selectBlock)]
		ifFalse: [set addAll: (superclass allVarNamesSelect: selectBlock)].
	^set
]
