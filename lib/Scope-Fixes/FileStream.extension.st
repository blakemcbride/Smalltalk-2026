"
Two of the three ways to open a file by name found the file's local name by
naming directoryFromName:setFileName:'s block argument after a temporary:
recompiled in the closures dialect, the name stayed nil and the open failed
with `cannot append a UndefinedObject to a String' (Bugs10 COMP-1; see
RunArray.extension.st).  The third, oldFileNamed:, is restated in
lib/Files-Fixes for a reason of its own and was already written this way.
"
Extension { #name : 'FileStream' }

{ #category : '*Scope-Fixes' }
FileStream class >> fileNamed: fileDesignator [
	"Answer a FileStream on an old or new File designated by the string
	 fileDesignator.

	 1983's own, its block now writing fName (Bugs10 COMP-1)."

	| dir fName |
	dir := FileDirectory directoryFromName: fileDesignator setFileName: [:n | fName := n].
	^(dir findOrAddKey: fName) asFileStream
]

{ #category : '*Scope-Fixes' }
FileStream class >> newFileNamed: fileDesignator [
	"Answer a FileStream on a new File designated by the string
	 fileDesignator.  Error if the argument is not a new file name.

	 1983's own, its block now writing fName (Bugs10 COMP-1)."

	| dir fName |
	dir := FileDirectory directoryFromName: fileDesignator setFileName: [:n | fName := n].
	^(dir addKey: fName) asFileStream
]
