"
The explain command found the interned Symbol for a selection through
Symbol class>>hasInterned:ifTrue:'s block argument, named after a temporary:
recompiled in the closures dialect, the Symbol was nil and every explanation
of a class, a global or a selector was asked about nil (Bugs10 COMP-1; see
RunArray.extension.st).  One the audit's scan listed and its reading left
out: the block answers the Symbol as well as setting it, which looks like
the block's only use and is not.
"
Extension { #name : 'Explainer' }

{ #category : '*Scope-Fixes' }
Explainer >> explain: selection for: model [
	"Try to shed some light on what kind of entity the current selection is.
	The selection must be a single token or construct.  Insert the answer
	after the selection.  Call private routines whose names begin with
	'explain'.  They return a String if they recognise the selection, else nil.

	 1983's own, its hasInterned:ifTrue: block now writing symbol (Bugs10
	 COMP-1)."

	| string tiVars cgVars selectors delimitors numbers symbol reply |
	Cursor execute
		showWhile:
			[selection isEmpty
				ifTrue: [reply := '']
				ifFalse:
					[string := self explainScan: selection.
					"Remove space, tab, cr"
					"Temps and Instance vars need only test strings that are all letters"
					(string detect: [:char | (char isLetter or: [char isDigit]) not]
						ifNone: [])
						~~ nil
						ifFalse:
							[tiVars := self explainTemp: string.
							tiVars == nil ifTrue: [tiVars := self explainInst: string]].
					(tiVars == nil)
						ifTrue: [tiVars := model explainSpecial: string].
					tiVars == nil
						ifTrue: [tiVars := '']
						ifFalse: [tiVars := tiVars , NewLine].
					"Context, Class, Pool, and Global vars, and Selectors need
					only test symbols"
					(Symbol hasInterned: string ifTrue: [:s | symbol := s])
						ifTrue:
							[cgVars := self explainCtxt: symbol.
							cgVars == nil
								ifTrue:
									[cgVars := self explainClass: symbol.
									cgVars == nil ifTrue: [cgVars := self explainGlobal: symbol]].
							"See if it is a Selector (sent here or not)"
							selectors := self explainMySel: symbol.
							selectors == nil
								ifTrue:
									[selectors := self explainPartSel: string.
									selectors == nil ifTrue: [selectors := self explainAnySel: symbol]]]
						ifFalse: [selectors := self explainPartSel: string].
					cgVars == nil
						ifTrue: [cgVars := '']
						ifFalse: [cgVars := cgVars , NewLine].
					selectors == nil
						ifTrue: [selectors := '']
						ifFalse: [selectors := selectors , NewLine].
					string size = 1
						ifTrue: ["single special characters"
							delimitors := self explainChar: string]
						ifFalse: ["matched delimitors"
							delimitors := self explainDelimitor: string].
					numbers := self explainNumber: string.
					numbers == nil ifTrue: [numbers := ''].
					delimitors == nil ifTrue: [delimitors := ''].
					reply := tiVars , cgVars , selectors , delimitors , numbers]].
	reply size = 0 ifTrue:
		[^ '"Sorry, I can''t explain that.  Please select a single token, construct, or special character."'].
	^ reply
]
