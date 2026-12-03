"
A change read from the image's own changes or sources file is the text
that was accepted, line feeds and all.
"
Extension { #name : 'Change' }

{ #category : '*Files-Fixes' }
Change >> text [
	"Answer my chunk of the file I was read from.

	 1983's reads it with nextChunk, and nextChunk here turns every line
	 feed, and every carriage return and line feed, into a carriage
	 return: right for a file another system wrote, wrong for the image's
	 own changes and sources files, which hold every method exactly as it
	 was compiled (Bugs5 FILES-5; see RemoteString>>verbatimString).  So a
	 method recovered through the change list after a crash -- what
	 recoverFile: is for -- or filed in from it was compiled from a
	 different text: a literal holding a carriage return and line feed, or
	 a line feed, came back holding carriage returns, and the method
	 answered different bytes from the one accepted (Bugs08 FILES-16).
	 The list showed that text too.

	 So the image's own files are read verbatim, as getSource reads them,
	 and any other file is translated as before.  Which file it is, is
	 asked of the file system: the change list opens the changes file
	 through a stream of its own, under whatever name it was given.

	 And the changes file's `.unsaved' is the image's own too (Bugs11
	 COMP-6).  A -serve start cuts the changes file back to the length the
	 image was saved with and moves what it cut, byte for byte, to
	 `<changes>.unsaved' beside it (cut_back_the_changes_file in
	 src/main.c, Bugs08 COMP-24): everything a served run, or a -run that
	 quit without saving, compiled since the save, and the only record of
	 it left.  It is not one of SourceFiles, so its chunks took the
	 translating path, and a method recovered from it through the change
	 list was compiled from another text than the one accepted, its line
	 feeds made carriage returns: `^'a<CR><LF>b' size' answered 4 when
	 accepted and 3 once recovered.  See readsSourceFile:."
	file position: position.
	^(self readsSourceFile: file)
		ifTrue: [file nextChunkVerbatim]
		ifFalse: [file nextChunk]
]

{ #category : '*Files-Fixes' }
Change >> readsSourceFile: aStream [
	"Whether aStream is on one of the image's own source files -- the
	 sources or the changes file, or the `.unsaved' a -serve start moves
	 the changes file's unsaved tail to beside it -- which hold text as
	 the image wrote it.  See text (Bugs08 FILES-16, Bugs11 COMP-6)."
	| mine |
	(SourceFiles == nil or: [(aStream isKindOf: FileStream) not]) ifTrue: [^false].
	mine := Disk realPathNamed: aStream name.
	mine isNil ifTrue: [^false].
	SourceFiles do: [:each |
		((each isKindOf: FileStream)
		 and: [(Disk realPathNamed: each name) = mine
			or: [(Disk realPathNamed: each name , '.unsaved') = mine]])
				ifTrue: [^true]].
	^false
]

{ #category : '*Files-Fixes' }
Change >> chunkPosition [
	"Where my chunk begins in the file I am read from."
	^position
]

{ #category : '*Files-Fixes' }
Change >> sharesChunkWith: aChangeOrNil [
	"Whether aChangeOrNil is read from the very chunk I am: the same file,
	 the same position.  ChangeScanner makes two entries of one chunk for
	 a rename -- `rename ZorkA' and `rename to ZorkB', so that the list
	 can be filtered and checked by either name -- and the two are one
	 change, which the list must act on once (Bugs10 GUI-11; see
	 ChangeList>>doThis: and fileOutOn:).  A change made from text has a
	 stream of its own, and shares its chunk with nothing; nor does one
	 with no file at all."
	^aChangeOrNil notNil
		and: [file notNil
		and: [aChangeOrNil file == file
		and: [aChangeOrNil chunkPosition = position]]]
]
