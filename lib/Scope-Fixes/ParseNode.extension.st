"
Printing a comment read each word's last character back through
nextWordFrom:setCharacter:'s block argument, named after a temporary:
recompiled in the closures dialect, the character was nil and a comment's
line breaks were lost from formatted code (Bugs10 COMP-1; see
RunArray.extension.st).
"
Extension { #name : 'ParseNode' }

{ #category : '*Scope-Fixes' }
ParseNode >> printSingleComment: aString on: aStream indent: indent [
	"Print the comment string, assuming it has been indented indent tabs.
	Break the string at word breaks, given the widths in the default font, at
	 450 points.

	 1983's own, its block now writing lastChar (Bugs10 COMP-1)."

	| readStream word position lineBreak lastChar font wordWidth tabWidth spaceWidth |
	readStream := ReadStream on: aString.
	font := TextStyle default defaultFont.
	tabWidth := TextConstants at: #DefaultTab.
	spaceWidth := font widthOf: Character space.
	position := indent * tabWidth.
	lineBreak := 450.
	[readStream atEnd]
		whileFalse:
			[word := self nextWordFrom: readStream setCharacter: [:c | lastChar := c].
			wordWidth := 0.
			word do: [:char | wordWidth := wordWidth + (font widthOf: char)].
			position := position + wordWidth.
			position > lineBreak
				ifTrue:
					[aStream crtab: indent.
					position := indent * tabWidth + wordWidth + spaceWidth.
					lastChar = Character cr
						ifTrue: [[readStream peekFor: Character tab] whileTrue].
					aStream nextPutAll: word; space]
				ifFalse:
					[aStream nextPutAll: word.
					readStream atEnd
						ifFalse:
							[position := position + spaceWidth.
							aStream space].
					lastChar = Character cr
						ifTrue:
							[aStream crtab: indent.
							position := indent * tabWidth.
							[readStream peekFor: Character tab] whileTrue]]]
]
