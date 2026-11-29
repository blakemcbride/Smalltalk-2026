"
CharacterBlockScanner>>crossedX, restated so that the place just past a
space hanging over the right margin is that place, not the space.

A line breaks at a space, and CompositionScanner lets the space that ends
a line hang past the right margin, so the last character of a full line
can be a space whose right edge is beyond it.  characterBlockForIndex:
scans the line its index is on with the right margin as the point it is
looking for, and the index one past the end of the text is on the last
line; when that line ends with such a space, the scan stops on the space
-- it crosses the margin -- before it reaches the index, and 1983's
crossedX answered the space, because it is the line's last character.
Only justified text, which pads its spaces, was given the place after it,
on the next line.

So in a workspace, typing at the end of the text, a space that hung at
the margin was put in, and replaceSelectionWith: then asked for the
caret one past it and was given the caret before it: whatever was typed
next went in front of the space, and the space ended up at the end of
the text.  `nextPutAll:(Smalltalk at:#S42)' became `nextPutAll:(Smalltalkat:#S42)'
with a space after `close', a do-it that no longer compiled, every time
the line filled at that space (Bugs10 SIDE-45).  Typed fast, the space
and the next character came in one pass of readKeyboard's loop and went
in together, so it showed most when typing was slow or scripted.

Scanning for an index past the space at the end of its line now answers
that index on the next line, at its left margin, as justified text did,
off the end of the text -- nil and no width, as endOfRun answers an index
past the end -- since that is the only index the scan can be looking for
there: an index the text holds lies on a line that reaches it.  It is
where the next character typed goes.  Justified text gets the index and
the place it got before; a tab hanging there was already answered the
index past it, by endOfRun; scanning for a point, and an index at or
before the space, are as they were.
"
Extension { #name : 'CharacterBlockScanner' }

{ #category : '*Graphics-Fixes' }
CharacterBlockScanner >> crossedX [
	"Text display has wrapping.  The scanner just found a character past the x location of the cursor.  We know that the cursor is pointing at a character or before one.
	 1983's, with an index past the space hanging at the end of the last line answered on the next line (see the comment above, Bugs10 SIDE-45)."

	| leadingTab currentX |
	((characterPoint x <= (destX + ((lastCharacterExtent x) // 2)))
		or: [line last = lastIndex])
		ifTrue:	[lastCharacter := (text at: lastIndex).
				((lastCharacter = Space and: [characterIndex notNil])
					and: [line last = lastIndex and: [characterIndex > lastIndex]])
					ifTrue:	["off the end of the text, past what hangs at the margin"
							characterPoint := nextLeftMargin @ (destY + textStyle lineGrid).
							lastIndex := lastIndex + 1.
							lastCharacter := nil.
							lastCharacterExtent x: 0.
							^true].
				((lastCharacter = Space and: [textStyle alignment = Justified])
					and: [destX + lastCharacterExtent x > rightMargin])
					ifTrue:	[characterPoint := nextLeftMargin @ (destY + textStyle lineGrid).
							characterIndex notNil
								ifTrue:	[lastIndex := (characterIndex min: (line last + 1))]
								ifFalse:	[lastIndex := (lastIndex + 1) min: (line last + 1)]]
					ifFalse:	[((lastCharacter = Tab) and: [line last = lastIndex])
								ifTrue:	[(characterPoint x <= (destX + ((lastCharacterExtent x) // 2)))
											ifFalse:
												[destX := (destX + lastCharacterExtent x).
												characterPoint := destX @ destY.
												^ self endOfRun]].
								characterPoint := destX @ destY].
				^true].
	"Pointing past middle of a character, return the next character."
	lastIndex := lastIndex + 1.
	lastCharacter := text at: lastIndex.
	currentX := destX + lastCharacterExtent x.
	lastCharacterExtent x: (font widthOf: lastCharacter).
	characterPoint := currentX @ destY.

	"Yukky if next character is space or tab."
	(lastCharacter = Space and: [textStyle alignment = Justified])
		ifTrue:	[lastCharacterExtent x:
					(lastCharacterExtent x + (line justifiedPadFor: (spaceCount + 1))).
				^true].
	lastCharacter = Tab
		ifTrue:
			["See tabForDisplay for illumination on the following awfulness."
			leadingTab := true.
			(line first to: lastIndex - 1) do:
			[:index |
			(text at: index) = Space
				ifTrue: [leadingTab := false]].
			(textStyle alignment ~= Justified or: [leadingTab])
				ifTrue:	[lastCharacterExtent x: (textStyle nextTabXFrom: currentX
							leftMargin: leftMargin rightMargin: rightMargin) -
								currentX]
				ifFalse:	[lastCharacterExtent x:  (((currentX + (textStyle tabWidth -
								(line justifiedTabDeltaFor: spaceCount))) -
									currentX) max: 0)]].
	^ true
]
