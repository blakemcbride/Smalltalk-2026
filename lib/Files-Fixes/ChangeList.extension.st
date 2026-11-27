"
The change list's `file out', written as every other file out is, and the
change list acting once on a chunk it shows as two entries.
"
Extension { #name : 'ChangeList' }

{ #category : '*Files-Fixes' }
ChangeList >> fileOutNamed: aFileName [
	"Write the changes I show, as fileOutOn: writes them, to the file of
	 that name in Disk, through FileDirectory>>replaceTextFile:using: --
	 so the file is the new one whole, or, when a change cannot be
	 written, an older file of the name exactly as it was and no stream
	 left open (Bugs07 X-20).  What ChangeListController>>fileOut does
	 with the name it asks for."

	^Disk replaceTextFile: aFileName using: [:aFile | self fileOutOn: aFile]
]

{ #category : '*Files-Fixes' }
ChangeList >> doThis: listIndex [
	"File in the change at listIndex -- unless the nearest entry before it
	 that is not removed is the same chunk, which ChangeListController>>
	 doFrom:, walking the list in order, has just filed in.

	 1983's filed in every entry, and a rename: chunk is two entries
	 (ChangeScanner>>scanClassExpression:do:): `do all' -- the change
	 list's whole purpose, replaying a changes file after a crash --
	 renamed ZorkA to ZorkB at `rename ZorkA', then ran the same rename
	 again at `rename to ZorkB', declared ZorkA in Undeclared, stopped on
	 `nil doesNotUnderstand: #rename:' with the selection on that entry,
	 and replayed nothing after it (Bugs10 GUI-11).  Either entry alone
	 still does the rename: the list removes one and keeps the other when
	 it is filtered by one of the names."
	| change i |
	change := list at: listIndex.
	i := listIndex - 1.
	[i >= 1 and: [removed includes: (list at: i)]] whileTrue: [i := i - 1].
	(i >= 1 and: [change sharesChunkWith: (list at: i)]) ifTrue: [^nil].
	^change fileIn
]

{ #category : '*Files-Fixes' }
ChangeList >> fileOutOn: aFile [
	"Write the changes I show, each chunk once.  1983's wrote every entry
	 that is not removed, so a rename -- two entries of one chunk -- went
	 out twice, the file read back with five entries for three, and each
	 later round trip doubled it again (Bugs10 GUI-11; see doThis:).  An
	 entry that is the same chunk as the one written before it is passed
	 over."
	| previous current |
	list do:
		[:next |
		((removed includes: next) or: [next sharesChunkWith: current]) ifFalse:
			[current == nil
				ifFalse: [current fileOutOn: aFile previous: previous next: next].
			previous := current.
			current := next]].
	current == nil ifFalse:
		[current fileOutOn: aFile previous: previous next: nil]
]
