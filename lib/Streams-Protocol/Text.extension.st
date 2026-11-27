Extension { #name : 'Text' }

{ #category : '*Streams-Protocol' }
Text >> putOn: aStream [
	"My characters, as a String's: << is for text a person reads.

	 Object>>putOn: writes displayString, and a Text had none of its own,
	 so `aStream << aText' wrote `Text for ''abc''', the printed form, where
	 `aStream nextPutAll: aText' wrote abc (Bugs10 KERNA-6).  A Text is
	 what every text view, FillInTheBlank and editor selection hands a
	 program, and the same value came out two ways depending on which of
	 the two a logging or message-building line happened to use.  The
	 emphasis has nowhere to go on a stream of characters and is left
	 behind, as nextPutAll: leaves it."
	aStream nextPutAll: string
]
