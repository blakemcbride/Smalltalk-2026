"
A profile's report found each method's class by naming
selectorAtMethod:setClass:'s block argument after a temporary: recompiled in
the closures dialect, the class was nil and printing the report raised
(Bugs10 COMP-1; see RunArray.extension.st).
"
Extension { #name : 'MessageTally' }

{ #category : '*Scope-Fixes' }
MessageTally >> printOn: aStream total: total [
	"1983's own, its block now writing aClass (Bugs10 COMP-1)."

	| aSelector aClass |
	aStream print: (tally asFloat / total * 100.0 roundTo: 0.1); space.
	receivers == nil
		ifTrue: [aStream nextPutAll: 'primitives']
		ifFalse:
			[aSelector := class selectorAtMethod: method setClass: [:c | aClass := c].
			aStream nextPutAll: aClass name; space; nextPutAll: aSelector].
	aStream cr
]
