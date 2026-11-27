"
The browser's prompt answers what was typed through FillInTheBlank's action
block, whose argument was named after the temporary: recompiled in the
closures dialect -- by an instance variable added to Model, for one -- every
prompt answered nil (Bugs10 COMP-1; see RunArray.extension.st).
"
Extension { #name : 'Browser' }

{ #category : '*Scope-Fixes' }
Browser >> prompt: promptString initially: initialString [
	"1983's own, its action block now writing aString (Bugs10 COMP-1)."

	| aString |
	FillInTheBlank
		request: promptString , '
then accept or CR'
		displayAt: Sensor cursorPoint centered: false action: [:s | aString := s]
		initialAnswer: initialString.
	^ aString
]
