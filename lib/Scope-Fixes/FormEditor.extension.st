"
The form editor's prompt and its two file commands, each handed a value out
of a block through an argument named after a temporary: recompiled in the
closures dialect, the prompt answered nil whatever was typed and the file
commands looked up a nil file name (Bugs10 COMP-1; see RunArray.extension.st).
"
Extension { #name : 'FormEditor' }

{ #category : '*Scope-Fixes' }
FormEditor >> fileInForm [
	"Ask the user for a file name and then recalls the Form in that file as the
	current source Form (form).  Does not change the tool.

	 1983's own, its block now writing localName (Bugs10 COMP-1)."

	| inName directory localName trying newForm |
	trying := true.
	[trying] whileTrue:
		[inName := self promptRequest: 'type a name for recalling a source Form . . . '.
		directory := FileDirectory directoryFromName: inName setFileName: [:n | localName := n].
		(((directory isLegalFileName: localName)
			and: [directory includesKey: localName])
				and: [(newForm  := Form readFrom: inName) ~~ nil])
				ifTrue: [trying := false]
				ifFalse: [trying := BinaryChoice message: 'File name illegal, or file not found, or file not valid form file.
Try again?']].
	newForm ~~ nil ifTrue: [form := newForm].
	tool := previousTool.
]

{ #category : '*Scope-Fixes' }
FormEditor >> fileOutForm [
	"Ask the user for a file name and then save the current source form (form)
	under that name.  Does not change the tool.

	 1983's own, its block now writing localName (Bugs10 COMP-1)."

	| outName answer directory localName trying |
	trying := true.
	[trying] whileTrue:
		[outName := self promptRequest: 'type a name for saving the source Form . . . '.
		directory := FileDirectory directoryFromName: outName setFileName: [:n | localName := n].
		(directory isLegalFileName: outName)
			ifTrue:
				[(directory includesKey: localName)
					ifTrue: [(BinaryChoice message: 'writing over old file--okay?')
								ifTrue: [form writeOn: outName]]
					ifFalse: [form writeOn: outName].
				trying := false]
			ifFalse:
				[trying := BinaryChoice message: 'Bad file name, try again?']].
	tool := previousTool.
]

{ #category : '*Scope-Fixes' }
FormEditor >> promptRequest: outputMessage [
	"Answers with a string typed by the user on the keyboard. keyboard input is
	terminated by a line feed character. Typing feedback happens in a window that
	is at least 100 bits wide and 50 bits high.

	 1983's own, its action block now writing answer (Bugs10 COMP-1)."

	| answer |
	FillInTheBlank
		request: outputMessage
		displayAt: view insetDisplayBox topCenter + (0@80)
		centered: true
		action: [:a | answer := a]
		initialAnswer: ''.
	^answer
]
