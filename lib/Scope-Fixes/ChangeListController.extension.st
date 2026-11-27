"
The change list's file prompt kept the file name typed in a temporary named
like FillInTheBlank's block argument: recompiled in the closures dialect, the
name was nil and `fileName isEmpty' was sent to it (Bugs10 COMP-1; see
RunArray.extension.st).
"
Extension { #name : 'ChangeListController' }

{ #category : '*Scope-Fixes' }
ChangeListController >> getFile: aSymbol withPrompt: promptString do: actionBlock [
	"find out the file name

	 1983's own, its action block now writing fileName (Bugs10 COMP-1)."

	| fixedBlock fileName directory end |
	fixedBlock := actionBlock fixTemps.
	FillInTheBlank
		request: promptString
		displayAt: Sensor cursorPoint
		centered: true
		action: [:n | fileName := n]
		initialAnswer: ''.
	fileName isEmpty
		ifFalse:
			[directory := Disk.
			(directory isLegalFileName: fileName)
				ifTrue: [Cursor wait showWhile:
							[actionBlock value: (directory perform: aSymbol with: fileName)]]
				ifFalse: [Transcript cr; show: 'You specified an illegal file name.']]
]
