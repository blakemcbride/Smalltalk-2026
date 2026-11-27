"
Two file-list commands found a file's local name by naming
directoryFromName:setFileName:'s block argument after a temporary: recompiled
in the closures dialect, the name was nil, so deleting a file looked up nil
and a pattern matched nothing (Bugs10 COMP-1; see RunArray.extension.st).
"
Extension { #name : 'FileList' }

{ #category : '*Scope-Fixes' }
FileList >> deleteFile [
	"Remove the selected file from its directory.

	 1983's own, its block now writing localName (Bugs10 COMP-1)."

	| dir localName |
	dir := FileDirectory directoryFromName: fileName setFileName: [:n | localName := n].
	(dir includesKey: localName)
		ifTrue: [(self confirm: 'really remove the selected file?') ifFalse: [^self].
	dir removeKey: localName].
	list remove: fileName.
	self changed: #fileName.
]

{ #category : '*Scope-Fixes' }
FileList >> filesMatching: pattern [
	"Answer a list of file names matching the pattern string.  Do this by asking the appropriate directory.

	 1983's own, its block now writing nameBody (Bugs10 COMP-1)."

	| dir nameBody matches |
	dir := FileDirectory directoryFromName: pattern setFileName: [:n | nameBody := n].
	matches := dir filesMatching: nameBody.
	^matches
]
