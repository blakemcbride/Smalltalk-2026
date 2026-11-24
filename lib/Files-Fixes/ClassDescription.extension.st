"
File out a protocol or a single method in the host's line ending.

Both of these are the 1983 methods with `Disk file:' replaced by
`Disk textFile:'.  See TextFileStream for why.  And both write through
FileDirectory>>replaceTextFile:using:, so that one stopped partway leaves an
earlier file of the same name as it was (Bugs07 COMP-2).

And the heading of each protocol a file-out writes is the category as a
string literal, so a category with an apostrophe in it reads back
(Bugs08 COMP-10).

And moving a class's changes for condenseChanges shows nothing on the
Transcript, which under -serve is the server's log (Bugs08 FILES-21).
"
Extension { #name : 'ClassDescription' }

{ #category : '*Files-Fixes' }
ClassDescription >> fileOutCategory: aString [
	"Create a file whose name is the name of the receiver with -.st- as the
	 extension, and file a description of the receiver's category aString
	 onto it."

	| fileName |
	fileName := Disk checkName: self name , '-' , aString , '.st' fixErrors: true.
	Disk replaceTextFile: fileName using:
		[:fileStream |
		 fileStream timeStamp.
		 self fileOutCategory: aString on: fileStream moveSource: false toFile: 0]
]

{ #category : '*Files-Fixes' }
ClassDescription >> fileOutMessage: aString fileName: fileName [
	"Create a local file named fileName and file a description of the
	 receiver's message aString onto it."

	Disk replaceTextFile: fileName using:
		[:fileStream |
		 fileStream timeStamp.
		 self fileOutMessage: aString on: fileStream moveSource: false toFile: 0]
]

{ #category : '*Files-Fixes' }
ClassDescription >> logOrganizationChange [
	"Record that the receiver is being reorganized on the changes file --
	 1983's, holding the source-file lock (Bugs5 FILES-2)."
	| file |
	SourceFiles == nil ifTrue: [^self].
	LibraryLocks holdingSources: [
		file := SourceFiles at: 2.
		file setToEnd; readWriteShorten.
		file cr; nextChunkPut:
			self name, ' organization changeFromString: ',
				self organization printString storeString.
		file cr; readOnly]
]

{ #category : '*Files-Fixes' }
ClassDescription >> printCategoryChunk: aString on: aFileStream [
	"print category definition on aFileStream -- 1983's, with the category
	 written as a string literal, which is how the class's own category
	 (definition) and MethodDefinitionChange>>fileOutHeaderOn: already write
	 theirs.  1983's pasted it between two apostrophes, so a category that
	 holds one -- Tonel and compile:classified: take any string -- went out
	 as `Fo methodsFor: 'don't use'', an unterminated string: the class's
	 file-out could not be filed in (fileIn stopped at that chunk, after
	 the class definition, so the class came back with none of its
	 methods), and every accept in the category wrote the same header into
	 the changes file (Bugs08 COMP-10)."

	aFileStream cr; cr; nextPut: $!.
	aFileStream nextChunkPut:
		self name , ' methodsFor: ' , aString asString storeString
]

{ #category : '*Files-Fixes' }
ClassDescription >> moveChangesTo: newFile [
	"Move the source of every method of mine whose source is in the
	 changes file, and my comment if it is there, to newFile -- the part
	 of condenseChanges each class does.

	 1983's method, written out here rather than through
	 fileOutChangedMessages:on:moveSource:toFile:, which shows a line,
	 `CzB>x', on the Transcript for every category it writes.  That is a
	 file out's progress, for somebody watching a desktop; in a condense it
	 was a line for every category of every class with a method in the
	 changes file, and under -serve the Transcript is standard output,
	 which is the server's log (Bugs08 FILES-21).  A condense writes to
	 the file it is asked to and says nothing.

	 A method whose source cannot be read stops the condense with its name
	 (Bugs09 FILES-3): it was `Attempt to set the position of a
	 PositionableStream out of bounds', which named nothing, and an image
	 that has just been told at start-up that some methods show no source
	 is the one somebody tries to condense.  So the source is read here
	 first, and the chunk written and the method renumbered as 1983's
	 printMethodChunk:on:moveSource:toFile: does, rather than through it:
	 a read that fails is told from a write that fails -- a full disk --
	 which is reported as it is."
	| changes org sels |
	self organization moveChangedCommentToFile: newFile numbered: 2.
	changes := methodDict keys select: [:sel | (methodDict at: sel) fileIndex > 1].
	changes isEmpty ifTrue: [^self].
	(org := self organization) categories do: [:cat |
		sels := (org listAtCategoryNamed: cat) select: [:sel | changes includes: sel].
		sels isEmpty ifFalse: [
			self printCategoryChunk: cat on: newFile.
			sels do: [:sel | | source position |
				source := [(self sourceMethodAt: sel) asString]
					on: Error
					do: [:e |
						e messageText: 'cannot condense the changes file: the source of ',
							self name, '>>', sel, ' cannot be read (', e messageText, ')'.
						e pass].
				newFile cr; cr.
				position := newFile position.
				newFile nextChunkPut: source.
				(self compiledMethodAt: sel) setSourcePosition: position inFile: 2].
			newFile nextChunkPut: ' ']]
]
