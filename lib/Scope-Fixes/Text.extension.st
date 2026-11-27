"
FillInTheBlank's action block named after the temporary that holds the
answer: recompiled in the closures dialect, the answer was never stored and
fromUser answered a Text of nil (Bugs10 COMP-1; see RunArray.extension.st).
"
Extension { #name : 'Text' }

{ #category : '*Scope-Fixes' }
Text class >> fromUser [
	"Answer an instance of me obtained by requesting the user to type some
	characters into a View.

	 1983's own, its action block now writing result (Bugs10 COMP-1)."

	| result |
	FillInTheBlank
		request: 'Type text followed by carriage return'
		displayAt: (50@ Display boundingBox height//2)
		centered: false
		action: [:r | result := r]
		initialAnswer: ''.
	^self fromString: result
]
