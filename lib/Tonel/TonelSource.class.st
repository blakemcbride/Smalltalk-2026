"
Which classes came from which Tonel files, so that a file can be reloaded when
it changes and a class can be written back when it does.

This is the registry behind two things a server wants and the Browser never
had: a class loaded from a file on first use, kept current with the file; and
the file kept current with the class, so that accepting a method in the Browser
edits the file the class came from.  Both directions run through here.

    TonelSource loadFile: 'backend/services/Adder.class.st'
    TonelSource reloadIfChanged: Adder
    TonelSource noteChangeIn: Adder          ''sent by the Browser's hooks''

WHAT ''CHANGED'' MEANS.  A file is reloaded when its modification time or its
size differs from what was recorded at the last load.  The time is a second on
every file system this runs on, so a save within the same second as the last
load, that also left the size the same, is not seen -- the size is checked
precisely because it catches most of those.  It is the same test Kiss makes
with lastModified, and the same blind spot.

THE KEY IS THE NAME.  Redefining a class with a different shape -- an
instance variable added in the Browser -- makes a NEW class object in this
image and leaves the old one obsolete, so a table keyed by the class itself
would forget a class the moment its definition changed, which is exactly the
moment it has to be written back.  The name survives a redefinition; the
class is looked up through Smalltalk when it is wanted.

ONE CLASS, SEVERAL FILES.  A class has at most one Class file and any number
of Extension files, one per package that adds methods to it, and each file is
its own entry here: what kind it was, and for an extension the `*Package'
prefix of the categories it owns and the comment at the top of it.  A change
in the class writes every file the class has, each with what belongs to it --
the Class file the class's own methods, an Extension file the methods under
its prefix.  The registry did not always know the difference: it recorded a
name and a path whatever the file's type, and wrote the whole class to it, so
one Browser accept on SmallInteger, loaded from Concurrency's two-method
extension file, replaced that file with a Class definition and forty-four
methods, which the next bootstrap read as a second SmallInteger (Bugs3 B59).

The prefix is the package's name with a star in front, read from the
package.st beside the file when there is one, since that is where the name
is stated; a file with no package.st beside it is taken to own the shortest
starred category it used.  A file with neither owns nothing and is never
written.

AN EXTENSION FILE ALSO OWNS EVERY STARRED CATEGORY IT WAS READ WITH, whatever
its prefix says.  The prefix was all it owned, and nothing checked that the
file's methods were under it: lib/System/SystemDictionary.extension.st is in
package System-Runtime and holds eleven methods in `*System' and five in
`*System-Snapshot', so one accept on SystemDictionary rewrote the file with
the one method under `*System-Runtime' and the accepted method nowhere; a
file with no package.st holding `*Acme' and `*Zed-Extra' lost the second; and
Pharo's lower-case `*mystuff' in package MyStuff lost everything, because the
comparison was case-sensitive (Bugs07 COMP-1).  The reader already took the
file to own the categories it used -- what a reload removes is decided by
them -- so the writer now writes what the reader reads: the categories read,
and the prefix and the tags under it, compared without regard to case as
Pharo compares them.  And the methods the file held at the last load or
write are remembered, and a write-back that would leave out one the class
still has is refused with the file's name and the methods, before anything
reaches the disk: a method moved in the Browser into a category no file
owns would otherwise be written nowhere and gone at the next load.

A CLASS FILE IS HELD TO THE SAME RULE.  It owns the class's own categories,
the ones without a star, and its write-back writes those and no others; so a
method the file held, moved in the Browser into a starred category that no
extension file of the class owns, was written to no file at all, and the
accept answered as if all were well (Bugs07 X-19, the half of COMP-1 that
covered extension files only).  The methods a Class file held at its last
load or write are remembered as an extension file's are, and the same
refusal names them.

A FILE MAY HOLD METHODS OF OTHER CLASSES.  Both readers accept
`Number >> mxB [ ... ]' in a file whose header names Object, and install it
on Number, and the library is written that way: lib/Json/Object.extension.st
defines asJsonValue on nine other classes.  The registry knew such a file
only as its named class's, so an accept on Number never reached it -- the
next load put the old method back -- and an accept on Object rewrote it with
Object's methods alone, every other class's deleted from the disk without a
word (Bugs08 COMP-18).  A file is registered now under every class it holds
methods of, one entry shared between them, and the entry remembers for each
of the other classes the categories it read them under and the methods it
held.  The write-back writes the named class's methods as before and then
each other class's: the ones the file held that the class still has, while
they stay in a category the file read them under or, for an extension file,
one under its prefix.  The refusal to lose a method covers them as it covers
the named class's, and a method one of those classes gains is not taken
into the file -- it belongs to that class's own files, as it would if this
file did not exist.  And a reload takes from each of those classes the
methods the file held and holds no more, as the reader does for the class
the file names (Bugs08 COMP-29).  forget: of any of the classes stops
writing the whole file, which cannot be written in part.

WHAT IS SHARED.  One Dictionary from class name to entries, for the image, read
by every request and written by the loads; so every access takes the Mutex,
the reads too, for the reason doc/CONCURRENCY.md gives about Set>>grow.  A
load holds the lock for its whole duration: two requests arriving for a class
nobody has loaded yet then load it once, and the second finds it present.
The reader compiles through the layer below the Browser's hooks, so nothing a
load does comes back here wanting the lock it already holds -- which matters,
because Mutex is not re-entrant and would report exactly that.

A write-back records the file's new time and size, so that the next reload
check does not read back what was just written.

AND A WRITE-BACK COMPARES THEM FIRST.  The stamp was recorded at every load
and every write and never consulted before writing, so a method added to the
file in an editor after the load was silently replaced by the next Browser
accept, which wrote the class as the image had it and nothing the file had
gained (Bugs5 FILES-4).  Now a file whose time or size differs from the
stamp is not written: the change is refused, with a TonelError naming the
file, BEFORE the image changes -- the Browser's hooks ask checkChangeTo:
source: first -- so that the image and the file stay a pair that agree.
What to do next is the person's choice, and the message says both: load
the file again, which takes its edits, and then make the change; or forget
it, which leaves the file alone and stops writing it.

A STAMP TAKEN IN THE SECOND IT NAMES IS NOT TRUSTED (Bugs10 NET-1).  The time
is in whole seconds, so a save later in the same second that leaves the size
alone -- a digit, a constant, a name of the same length -- has the same stamp,
and both checks passed over it for good: a server went on answering the first
of two such saves for as long as the file was left alone.  So when the stamp
is read before its second is over, the text read with it is kept beside it,
and a check that finds the same stamp compares the text on disk with it.  The
first check made once that second has passed and finds the same text lets
the text go: any later save is stamped with a later second.  This is what git
does with its index for the same reason.

A SOURCE WITH A LINE FEED IN IT IS REFUSED THE SAME WAY.  The file's lines
end in line feeds and the image's in carriage returns, and both readers turn
every line ending in the file into a carriage return -- they have to, or a
multi-line method would come back as one line.  So a line feed the image
held inside a string literal -- the HTTP line end, a carriage return and a
line feed -- was written as a line ending and read back as a carriage
return, and the reloaded method answered something else (Bugs5 FILES-5).
There is no escape for it inside a Smalltalk literal; `Character value: 10'
built into the String when the method runs says the same thing in a form
that survives, and the refusal says so.
"
Class {
	#name : 'TonelSource',
	#superclass : 'Object',
	#instVars : [ 'name', 'path', 'modificationTime', 'size', 'type', 'prefix', 'comment',
	              'categories', 'held', 'foreign', 'keptText' ],
	#classVars : [ 'Lock', 'Registry' ],
	#category : 'Tonel'
}

{ #category : 'class initialization' }
TonelSource class >> initialize [
	"Eagerly, never lazily: two workers would each make one."
	Lock := Mutex new.
	Registry := Dictionary new
]

{ #category : 'private' }
TonelSource class >> fileFor: pathString [
	"The File at pathString, or nil if there is none -- or if the directory
	 in front of the name is not one, which the 1983 directory protocol
	 cannot be asked about without walking it."
	| dir name cut |
	cut := 0.
	1 to: pathString size do: [:i | (pathString at: i) = $/ ifTrue: [cut := i]].
	(cut > 1 and: [(Disk isDirectoryNamed: (pathString copyFrom: 1 to: cut - 1)) not])
		ifTrue: [^nil].
	dir := FileDirectory directoryFromName: pathString setFileName: [:n | name := n].
	(dir includesKey: name) ifFalse: [^nil].
	^dir findKey: name
]

{ #category : 'private' }
TonelSource class >> stampFrom: aFile [
	"The file's time and size, as an Array, or nil when it cannot be asked.

	 THE FILE IS CLOSED AFTERWARDS, and that is not housekeeping.  A File
	 from fileFor: has never been opened -- 1983's directory answers a
	 partly initialised File and opens nothing -- and primitive 130 opens
	 one ON DEMAND for the two commands asked here, caching the descriptor
	 in the File's own fd field.  Nothing finalizes a File, so dropping it
	 dropped an open descriptor with it, one per call.

	 The REST server asks this question once per request, through
	 RestServiceLoader>>classFor: -> reloadIfChanged:, so the descriptors
	 climbed by one per request and never came back down: Bugs4 NET-2
	 counted 408 open where 6 had been after 400 calls, which on a host
	 with the usual `ulimit -n 1024' is a server that stops after about a
	 thousand requests -- and stops for good, because the accept loop dies
	 with the first EMFILE (NET-1).  Two questions about a name should cost
	 no descriptor at all once they are answered."
	| time size |
	^[time := aFile modificationTime.
	  size := aFile sizeOnDisk.
	  (time isKindOf: Integer)
		ifTrue: [Array with: time with: size]
		ifFalse: [nil]]
		ensure: [aFile close]
]

{ #category : 'private' }
TonelSource class >> textOf: pathString [
	"The file's text as it is on disk, line endings and all, or nil when
	 there is no such file.  What a load reads, and what a check compares
	 when the stamp cannot tell (Bugs10 NET-1)."
	| file stream |
	file := self fileFor: pathString.
	file isNil ifTrue: [^nil].
	stream := file asFileStream.
	^[stream contentsOfEntireFile] ensure: [stream close]
]

{ #category : 'private' }
TonelSource class >> packageNameBeside: pathString [
	"The name the package.st in pathString's directory declares, or nil
	 when there is no such file or it is not a Package file."
	| cut packagePath |
	cut := 0.
	1 to: pathString size do: [:i | (pathString at: i) = $/ ifTrue: [cut := i]].
	packagePath := (pathString copyFrom: 1 to: cut), 'package.st'.
	(self fileFor: packagePath) isNil ifTrue: [^nil].
	^[(TonelReader onFile: packagePath) packageName] on: TonelError do: [:e | e return: nil]
]

{ #category : 'private' }
TonelSource class >> prefixFor: pathString categories: aCollection [
	"The `*Package' prefix of the categories an Extension file at
	 pathString owns: the package.st beside it names the package, and
	 failing that the shortest starred category the file used is taken
	 for the prefix.  nil when neither says anything."
	| packageName shortest |
	packageName := self packageNameBeside: pathString.
	packageName notNil ifTrue: [^'*', packageName].
	shortest := nil.
	aCollection do: [:each |
		((TonelWriter isOwnCategory: each) not
			and: [shortest isNil or: [each size < shortest size]])
				ifTrue: [shortest := each]].
	^shortest
]

{ #category : 'private' }
TonelSource class >> entriesFor: aSymbol [
	"With the lock held: the entries registered under a class name, or nil."
	^Registry at: aSymbol ifAbsent: [nil]
]

{ #category : 'loading' }
TonelSource class >> loadFile: pathString [
	"Read the Tonel file into the image and remember where it came from.
	 Answer the class; raise TonelError if there is no such file."

	^Lock critical: [self lockedLoad: pathString]
]

{ #category : 'private' }
TonelSource class >> lockedLoad: pathString [
	"With the lock held: load, and record the file as it was at the load
	 -- under the class it defined or extended, one entry per path.

	 The clock is read before the stamp and the text after it, and the
	 text read is the text loaded (Bugs10 NET-1): a save after the stamp
	 is either stamped with a later second than a stamp taken in an
	 earlier one, or is in the text kept to compare with, so no order of
	 the two leaves a save unseen."
	| file stamp reader class entries entry now contents |
	file := self fileFor: pathString.
	file isNil ifTrue: [^TonelError new signal: 'no such file: ', pathString].
	now := Time utcSeconds.
	stamp := self stampFrom: file.
	contents := self textOf: pathString.
	contents isNil ifTrue: [^TonelError new signal: 'no such file: ', pathString].
	reader := TonelReader new setText: contents path: pathString.
	class := reader load.
	class isNil ifTrue: [^nil].
	reader fileType = 'Class' ifTrue: [self forgetClassFilesOf: class name asSymbol besides: pathString].
	entries := Registry at: class name asSymbol
		ifAbsent: [Registry at: class name asSymbol put: OrderedCollection new].
	entry := entries detect: [:each | each path = pathString] ifNone: [nil].
	entry isNil ifTrue: [
		entry := self new setName: class name asSymbol path: pathString.
		entries add: entry].
	entry removeOthersNotIn: reader.
	reader fileType = 'Extension'
		ifTrue: [
			entry
				noteType: reader fileType
				prefix: (self prefixFor: pathString categories: reader categoriesRead)
				categories: (reader categoriesRead reject: [:each | TonelWriter isOwnCategory: each])
				comment: reader fileComment]
		ifFalse: [entry noteType: reader fileType prefix: nil categories: nil comment: nil].
	entry noteHeldIn: class.
	self note: entry othersIn: reader besides: class name asSymbol.
	entry recordStamp: stamp at: now text: contents.
	^class
]

{ #category : 'private' }
TonelSource class >> forgetClassFilesOf: aSymbol besides: pathString [
	"With the lock held, just after the Class file at pathString has
	 defined the class named aSymbol: any OTHER Class file registered for
	 that class no longer describes it -- the class is the one this file
	 made -- and is forgotten, under every class it was registered for.

	 A class has one Class file.  A second file defining the same name
	 -- another back end's Login read by a later server in the image,
	 which the loader lets replace the first (Bugs08 NET-26) -- was added
	 as a second entry beside the first, and pathOf: answered the first.
	 So the replaced file stayed the class's file: a request for it found
	 its own path and ran the class the second file had made, a request
	 for the second file found the first's path and read its file again,
	 every request, logging every method to the changes file each time,
	 and one Browser accept wrote the class -- the second file's comment
	 and methods -- over BOTH files, the first one's own methods gone
	 from the disk (Bugs09 NET-3).  The forgotten file is left as it is;
	 reading it again makes it the class's file once more."
	| entries |
	entries := self entriesFor: aSymbol.
	entries isNil ifTrue: [^self].
	(entries select: [:each |
		each isExtension not and: [each name = aSymbol and: [each path ~= pathString]]])
			do: [:stale |
				(stale otherClassNames copyWith: stale name) do: [:className |
					self unregister: stale from: className]]
]

{ #category : 'private' }
TonelSource class >> note: entry othersIn: reader besides: aSymbol [
	"With the lock held, just after reader has loaded entry's file: each
	 class other than aSymbol, the one the file names, that the file
	 holds methods of -- with the categories they were under and the
	 methods -- remembered in the entry, and the entry registered under
	 each of those classes as well as its own, so that a change to any of
	 them writes the file.  A class the file held methods of at the last
	 load and holds none of now loses the entry (Bugs08 COMP-18)."
	| records |
	records := OrderedCollection new.
	reader methodsRead do: [:each | | className record selector |
		className := (each at: 1) asSymbol.
		className = aSymbol ifFalse: [
			record := records
				detect: [:r | (r at: 1) = className]
				ifNone: [records add: (Array with: className with: Set new with: Set new)].
			(record at: 2) add: (each at: 3).
			selector := reader selectorOf: (each at: 4).
			selector notNil ifTrue: [
				(record at: 3) add: (entry keyFor: selector meta: (each at: 2))]]].
	entry otherClassNames do: [:className |
		(records anySatisfy: [:r | (r at: 1) = className])
			ifFalse: [self unregister: entry from: className]].
	entry noteOthers: records.
	records do: [:record | | entries |
		entries := Registry at: (record at: 1)
			ifAbsent: [Registry at: (record at: 1) put: OrderedCollection new].
		entries removeAll: (entries select: [:each | each ~~ entry and: [each path = entry path]]).
		(entries includes: entry) ifFalse: [entries add: entry]]
]

{ #category : 'private' }
TonelSource class >> unregister: entry from: aSymbol [
	"With the lock held: entry no longer listed under the class named
	 aSymbol, and the class no longer listed at all when that was its
	 last entry."
	| entries |
	entries := Registry at: aSymbol ifAbsent: [^self].
	entries removeAll: (entries select: [:each | each == entry]).
	entries isEmpty ifTrue: [Registry removeKey: aSymbol]
]

{ #category : 'loading' }
TonelSource class >> reloadIfChanged: aClass [
	"If aClass came from a file, or has an extension file, and any of them
	 has changed since, load those again.  Answer whether one was.

	 A FILE THAT IS GONE HAS CHANGED.  It is not loaded -- there is
	 nothing to load -- but its stamp becomes one no file has, so that
	 the file put back at its path is read, whatever it holds.  Skipped
	 with its old stamp kept, a new file of the old one's size written in
	 the same second passed for the old one, and RestServiceLoader, which
	 withdraws a service whose file is gone (Bugs09 NET-6), answered with
	 the deleted file's class once the new file was there.  A write-back
	 while the file is gone puts it back, as before; one after the new
	 file has come and before it is read is refused, as for any file
	 changed on disk.

	 A stamp equal to the one recorded is not the end of the question
	 when that one was taken in the second it names: then the text is
	 compared (isChangedOnDisk:at:, Bugs10 NET-1)."

	^Lock critical: [ | entries reloaded |
		reloaded := false.
		entries := self entriesFor: aClass name asSymbol.
		entries notNil ifTrue: [
			entries copy do: [:entry | | file stamp now |
				file := self fileFor: entry path.
				file isNil
					ifTrue: [entry recordStamp: #(0 -1)]
					ifFalse: [
						now := Time utcSeconds.
						stamp := self stampFrom: file.
						(stamp notNil and: [entry isChangedOnDisk: stamp at: now])
							ifTrue: [self lockedLoad: entry path. reloaded := true]]]].
		reloaded]
]

{ #category : 'writing back' }
TonelSource class >> noteChangeIn: aBehavior [
	"aBehavior -- a class or its metaclass -- has a method or definition
	 changed.  If it came from a file, or has extension files, write each
	 of them with what belongs to it.

	 A file that cannot be written faithfully -- see checkChangeTo:source:
	 -- is not written, and the TonelError that says why is signalled once
	 the lock is released, so that whoever handles it, or the notifier
	 that shows it, does not hold every other load and write-back up."

	| class refusal |
	class := aBehavior isMeta ifTrue: [aBehavior soleInstance] ifFalse: [aBehavior].
	refusal := Lock critical: [ | entries answer |
		entries := self entriesFor: class name asSymbol.
		entries notNil ifTrue: [
			entries do: [:entry | | owner why |
				"The class the file names, which is not aBehavior's when
				 the file only holds some of aBehavior's methods (Bugs08
				 COMP-18): the whole file is written from there."
				owner := Smalltalk at: entry name ifAbsent: [nil].
				why := (owner isKindOf: Behavior)
					ifTrue: [entry writeBack: owner]
					ifFalse: [nil].
				answer isNil ifTrue: [answer := why]]].
		answer].
	refusal notNil ifTrue: [^TonelError new signal: refusal]
]

{ #category : 'writing back' }
TonelSource class >> checkChangeTo: aBehaviorOrNil source: aStringOrNil [
	"Raise a TonelError, and change nothing, if a change to aBehaviorOrNil
	 -- a class or its metaclass -- with source aStringOrNil could not be
	 written back to the files it came from as the image will hold it:
	 one of them has changed on disk since it was loaded or last written
	 (Bugs5 FILES-4), or the source holds a line feed, which no Tonel
	 file can carry through a reload (Bugs5 FILES-5), or one of them
	 cannot be written -- it may only be read, or its directory is gone
	 (Bugs6 COMP-13).  The Browser's hooks send this BEFORE they compile,
	 remove or redefine anything; a class that came from no file passes."

	| class refusal |
	(aBehaviorOrNil isKindOf: Behavior) ifFalse: [^self].
	class := aBehaviorOrNil isMeta
		ifTrue: [aBehaviorOrNil soleInstance]
		ifFalse: [aBehaviorOrNil].
	refusal := Lock critical: [ | entries answer |
		entries := self entriesFor: class name asSymbol.
		entries notNil ifTrue: [
			(aStringOrNil notNil
				and: [aStringOrNil asString includes: (Character value: 10)])
					ifTrue: [answer := TonelWriter lineFeedRefusal: 'the source given for ', class name].
			entries do: [:entry |
				answer isNil ifTrue: [answer := entry changedOnDiskRefusal].
				answer isNil ifTrue: [answer := entry unwritableRefusal]]].
		answer].
	refusal notNil ifTrue: [^TonelError new signal: refusal]
]

{ #category : 'accessing' }
TonelSource class >> pathOf: aClass [
	"Where aClass came from, or nil: its Class file, or failing that the
	 first of its other files -- a Class file of another class that holds
	 some of aClass's methods is not aClass's Class file."
	^Lock critical: [ | entries |
		entries := self entriesFor: aClass name asSymbol.
		entries isNil ifTrue: [nil] ifFalse: [
			(entries
				detect: [:each | each isExtension not and: [each name = aClass name asSymbol]]
				ifNone: [entries first]) path]]
]

{ #category : 'accessing' }
TonelSource class >> classFileOf: aClass [
	"aClass's own Class file, or nil when it has none -- when it came from
	 no file, or only has Extension files, or is only held in another
	 class's file.  Unlike pathOf:, which falls back to those: a class
	 with a Class file here was defined BY a file, and RestServiceLoader
	 takes only such a class to be one a back end may load a file over
	 (Bugs08 NET-26)."
	^Lock critical: [ | entries entry |
		entries := self entriesFor: aClass name asSymbol.
		entry := entries isNil ifTrue: [nil] ifFalse: [
			entries
				detect: [:each | each isExtension not and: [each name = aClass name asSymbol]]
				ifNone: [nil]].
		entry isNil ifTrue: [nil] ifFalse: [entry path]]
]

{ #category : 'accessing' }
TonelSource class >> pathsOf: aClass [
	"Every file aClass is tracked from, Class file and extensions alike."
	^Lock critical: [ | entries |
		entries := self entriesFor: aClass name asSymbol.
		entries isNil ifTrue: [#()] ifFalse: [(entries collect: [:each | each path]) asArray]]
]

{ #category : 'accessing' }
TonelSource class >> isTracked: aClass [
	^(self pathOf: aClass) notNil
]

{ #category : 'accessing' }
TonelSource class >> forget: aClass [
	"Stop tracking aClass, every file of it; the files are left as they
	 are.  A file that also holds methods of other classes stops being
	 tracked for them too, since it cannot be written in part (Bugs08
	 COMP-18)."
	Lock critical: [ | entries |
		"Asked for first: removeKey:ifAbsent: answers the Association here."
		entries := Registry at: aClass name asSymbol ifAbsent: [nil].
		Registry removeKey: aClass name asSymbol ifAbsent: [nil].
		entries notNil ifTrue: [
			entries do: [:entry |
				(entry otherClassNames copyWith: entry name) do: [:className |
					self unregister: entry from: className]]]]
]

{ #category : 'accessing' }
TonelSource class >> trackedClasses [
	"The classes, as they are now: a name is looked up when asked for."
	^Lock critical: [
		(Registry keys asSortedCollection collect: [:name | Smalltalk at: name ifAbsent: [nil]])
			reject: [:c | c isNil]]
]

{ #category : 'private' }
TonelSource >> setName: aSymbol path: pathString [
	name := aSymbol.
	path := pathString
]

{ #category : 'private' }
TonelSource >> noteType: aString prefix: prefixOrNil categories: aCollectionOrNil comment: commentOrNil [
	"What the file was: 'Class' or 'Extension', and for an extension the
	 prefix of the categories it owns, the starred categories it was read
	 with, which it owns too, and the comment at the top of it."
	type := aString.
	prefix := prefixOrNil.
	categories := aCollectionOrNil isNil ifTrue: [nil] ifFalse: [aCollectionOrNil asSet].
	comment := commentOrNil
]

{ #category : 'private' }
TonelSource >> owns: category [
	"Whether a method in category belongs in my file.  A Class file owns
	 the class's own categories, those that do not begin with a star, as
	 TonelWriter>>writeClass: writes them.  An Extension file owns the
	 starred categories it was read with, and my prefix and the tags under
	 it (Bugs07 COMP-1; see the class comment)."
	self isExtension ifFalse: [^TonelWriter isOwnCategory: category].
	^(categories notNil and: [categories includes: category])
		or: [prefix notNil and: [TonelWriter category: category isUnder: prefix]]
]

{ #category : 'private' }
TonelSource >> noteHeldIn: aClass [
	"Remember the methods my file holds, as the class has them just after
	 the file was read: every method in a category I own, but the
	 bootstrap's synthesized new, which no file holds.  A Class file as
	 well as an Extension file (Bugs07 X-19).  See lostRefusalWriting:."
	| writer |
	writer := TonelWriter new.
	held := Set new.
	(Array with: aClass class with: aClass) do: [:side |
		side organization categories do: [:category |
			(self owns: category asString) ifTrue: [
				(side organization listAtCategoryNamed: category) do: [:selector |
					(writer isSynthesized: selector of: side)
						ifFalse: [held add: (self keyFor: selector meta: side isMeta)]]]]]
]

{ #category : 'private' }
TonelSource >> removeOthersNotIn: reader [
	"With the lock held, just after reader has read my file again: each
	 method of a class other than mine that the file held at its last
	 load or write and holds no longer is removed from that class, while
	 it is still in a category the file wrote it under and no other file
	 of the class writes it.  The reader removes what the file dropped of
	 the class it names, and knows nothing of the others: delete `Number
	 >> asJsonValue' from lib/Json/Object.extension.st and reload it, and
	 Number kept the method, so the image and the file disagreed and the
	 next write-back put it back in the file (Bugs08 COMP-29).  Only the
	 methods the file held are candidates, so a method another package
	 gave the class in the same category stays.  Through the layer below
	 the write-back hook, as the reader removes."
	| now |
	foreign isNil ifTrue: [^self].
	now := Set new.
	reader methodsRead do: [:each | | selector |
		selector := reader selectorOf: (each at: 4).
		selector notNil ifTrue: [
			now add: (each at: 1) asString, ' ', (self keyFor: selector meta: (each at: 2))]].
	foreign do: [:record | | className other siblings |
		className := record at: 1.
		other := Smalltalk at: className ifAbsent: [nil].
		siblings := (TonelSource entriesFor: className) ifNil: [#()].
		(other isKindOf: Behavior) ifTrue: [
			(record at: 3) do: [:key | | meta side selector category |
				meta := key size > 6 and: [(key copyFrom: 1 to: 6) = 'class '].
				side := meta ifTrue: [other class] ifFalse: [other].
				selector := (meta ifTrue: [key copyFrom: 7 to: key size] ifFalse: [key]) asSymbol.
				((now includes: className asString, ' ', key) not
					and: [side includesSelector: selector]) ifTrue: [
						category := (side organization categoryOfElement: selector) asString.
						((self writes: key in: category of: className)
							and: [(siblings anySatisfy: [:each |
								each ~~ self and: [each writes: key in: category of: className]]) not])
									ifTrue: [side basicRemoveSelector: selector]]]]]
]

{ #category : 'private' }
TonelSource >> noteOthers: records [
	"What my file holds of classes other than the one it names: for each,
	 an Array of its name, the categories its methods were read under and
	 the keys (keyFor:meta:) of those methods.  See the class comment, A
	 FILE MAY HOLD METHODS OF OTHER CLASSES."
	foreign := records isEmpty ifTrue: [nil] ifFalse: [records asArray]
]

{ #category : 'private' }
TonelSource >> otherClassNames [
	"The names of the classes other than mine that my file holds methods
	 of, as at its last load or write."
	^foreign isNil ifTrue: [#()] ifFalse: [foreign collect: [:record | record at: 1]]
]

{ #category : 'private' }
TonelSource >> writes: key in: category of: className [
	"Whether my file's write-back writes the method key names -- its
	 selector, with `class ' in front for the class side -- of the class
	 named className, while it is in category.  For the class my file
	 names, every method in a category I own (owns:); for another class
	 it holds methods of, only the methods it held, while they stay in a
	 category it read them under or, for an extension file, one under
	 its prefix (Bugs08 COMP-18)."
	| record |
	className = name ifTrue: [^self owns: category].
	foreign isNil ifTrue: [^false].
	record := foreign detect: [:each | (each at: 1) = className] ifNone: [^false].
	^((record at: 3) includes: key)
		and: [((record at: 2) includes: category)
			or: [self isExtension and: [prefix notNil and: [TonelWriter category: category isUnder: prefix]]]]
]

{ #category : 'private' }
TonelSource >> keyFor: selector meta: aBoolean [
	"How held names a method: its selector, with `class ' in front of a
	 class-side one.  A String and not the method or the class, because a
	 redefinition makes a new class object and the name outlives it."
	^aBoolean ifTrue: ['class ', selector] ifFalse: [selector asString]
]

{ #category : 'writing back' }
TonelSource >> lostRefusalWriting: pairs of: aClass [
	"nil, or the reason my file must not be written with only pairs -- the
	 behavior and selector of each method the writer wrote -- in it: a
	 method the file held at its last load or write that the class still
	 has, and that the writer left out because its category is not one
	 the file owns, nor one that another file of the class owns (Bugs07
	 COMP-1 for an Extension file, X-19 for a Class file).  A method the
	 class no longer has was removed, and leaving it out is the point; one
	 moved into the class's own categories, or another package's, is
	 written by that file.

	 Checked before the file is written, after the change it reports: the
	 Browser's hooks ask before they compile, but what they ask with is a
	 source and not a category, so the new category is first seen here.
	 The file is left as it was, which keeps every method it held.  Sent
	 with the lock held, by noteChangeIn: through writeBack:."
	| lost |
	held isNil ifTrue: [^nil].
	lost := self lost: held of: aClass named: name writing: pairs.
	foreign notNil ifTrue: [
		foreign do: [:record | | other |
			other := Smalltalk at: (record at: 1) ifAbsent: [nil].
			(other isKindOf: Behavior) ifTrue: [
				lost addAll: (self lost: (record at: 3) of: other named: (record at: 1) writing: pairs)]]].
	lost isEmpty ifTrue: [^nil].
	^path, ' holds ', (lost inject: '' into: [:all :method |
			all isEmpty ifTrue: [method] ifFalse: [all, ', ', method]]),
		(lost size = 1
			ifTrue: [', which is now in a category the file does not hold, so writing ']
			ifFalse: [', which are now in categories the file does not hold, so writing ']),
		name, ' to it would leave ', (lost size = 1 ifTrue: ['it'] ifFalse: ['them']),
		' out, and nothing was written.',
		'  Put ', (lost size = 1 ifTrue: ['it'] ifFalse: ['them']),
		(self isExtension
			ifTrue: [' back in one of the file''s categories -- ',
				((categories isNil ifTrue: [#()] ifFalse: [categories asSortedCollection asArray])
					copyWith: prefix) printString, ' --']
			ifFalse: [' back in one of the class''s own categories, whose names have no star,']),
		' or send TonelSource forget: ', name, ' to stop writing the class to it.'
]

{ #category : 'private' }
TonelSource >> lost: keys of: aClass named: className writing: pairs [
	"The methods keys names that my file held of aClass, named className,
	 which aClass still has and pairs -- what the writer wrote -- leave
	 out, and which no other file of the class writes: each as
	 Class>>selector, sorted.  For lostRefusalWriting:of:, for the class
	 my file names and for each other class it holds methods of (Bugs08
	 COMP-18)."
	| writtenKeys siblings |
	writtenKeys := self keysOf: className in: pairs.
	siblings := (TonelSource entriesFor: className) ifNil: [#()].
	^((keys reject: [:key | | meta side selector category |
		meta := key size > 6 and: [(key copyFrom: 1 to: 6) = 'class '].
		side := meta ifTrue: [aClass class] ifFalse: [aClass].
		selector := (meta ifTrue: [key copyFrom: 7 to: key size] ifFalse: [key]) asSymbol.
		(writtenKeys includes: key)
			or: [(side includesSelector: selector) not
			or: [category := (side organization categoryOfElement: selector) asString.
				siblings anySatisfy: [:each |
					each ~~ self and: [each writes: key in: category of: className]]]]])
		collect: [:key | (key size > 6 and: [(key copyFrom: 1 to: 6) = 'class '])
			ifTrue: [className, ' class>>', (key copyFrom: 7 to: key size)]
			ifFalse: [className, '>>', key]]) asSortedCollection asOrderedCollection
]

{ #category : 'private' }
TonelSource >> classNameOf: aBehavior [
	"The name of the class aBehavior is or is the metaclass of, as a
	 Symbol."
	^(aBehavior isMeta ifTrue: [aBehavior soleInstance] ifFalse: [aBehavior]) name asSymbol
]

{ #category : 'private' }
TonelSource >> writeOthersWith: writer [
	"After the methods of the class my file names, those of every other
	 class it holds methods of that it still writes (writes:in:of:), each
	 class's under its own name (Bugs08 COMP-18)."
	foreign isNil ifTrue: [^self].
	foreign do: [:record | | other |
		other := Smalltalk at: (record at: 1) ifAbsent: [nil].
		(other isKindOf: Behavior) ifTrue: [
			writer writeMethodsOf: other where: [:side :selector :category |
				self writes: (self keyFor: selector meta: side isMeta) in: category of: (record at: 1)]]]
]

{ #category : 'private' }
TonelSource >> recordStamp: anArrayOrNil [
	"A stamp with nothing kept beside it: one that settles the question
	 alone, or one no file has."
	modificationTime := anArrayOrNil isNil ifTrue: [nil] ifFalse: [anArrayOrNil at: 1].
	size := anArrayOrNil isNil ifTrue: [nil] ifFalse: [anArrayOrNil at: 2].
	keptText := nil
]

{ #category : 'private' }
TonelSource >> recordStamp: anArrayOrNil at: seconds text: aStringOrNil [
	"Record the stamp read at seconds, Time utcSeconds read just before
	 it, and keep aStringOrNil, the file's text read just after it, when
	 the stamp cannot settle the question alone: when it was read before
	 the second it names had passed, and a save later in that second at
	 the same size would have the same stamp (Bugs10 NET-1)."
	self recordStamp: anArrayOrNil.
	(modificationTime notNil and: [seconds <= modificationTime])
		ifTrue: [keptText := aStringOrNil]
]

{ #category : 'private' }
TonelSource >> isChangedOnDisk: aStamp at: seconds [
	"Whether my file, whose stamp read now is aStamp -- seconds is Time
	 utcSeconds read just before it -- is not what was last loaded from
	 it or written to it.

	 A different stamp says so.  The same stamp says the opposite only
	 when the one recorded was read after its second had passed;
	 otherwise the text on disk is compared with the text kept beside it
	 (Bugs10 NET-1).  Stamps are in
	 whole seconds, and a load in the second of a save, followed in that
	 second by another save of the same size, had the same stamp as that
	 second save: the server answered the first save's text for as long
	 as the file was left alone, and a write-back wrote over the second.
	 Once a check made after that second finds the same text, the text
	 is let go: any later save is stamped with a later second."
	| onDisk |
	aStamp = self stamp ifFalse: [^true].
	keptText isNil ifTrue: [^false].
	onDisk := TonelSource textOf: path.
	onDisk = keptText ifFalse: [^true].
	seconds > modificationTime ifTrue: [keptText := nil].
	^false
]

{ #category : 'writing back' }
TonelSource >> writeBack: aClass [
	"Write my file from aClass: the class's own methods to a Class file,
	 the methods under my prefix to an Extension file -- and nothing at
	 all for an extension file whose prefix could not be found, since a
	 file that owns no category has nothing that can be written to it
	 without writing something else's.  Then record the file as written,
	 so that the write is not read back as a change.

	 Answer nil, or -- having written nothing -- the reason the file was
	 not written: it has changed on disk since it was loaded or last
	 written, and writing would throw that change away (Bugs5 FILES-4);
	 or it cannot be written at all (Bugs6 COMP-13); or TonelWriter
	 refused the text (Bugs5 FILES-5); or the file would lose a method it
	 held (Bugs07 COMP-1, X-19); or the text would not read back as
	 the methods it was written from (Bugs6 COMP-14).  The text is built,
	 and read back, before the file is opened, so a refusal leaves the
	 file as it was.

	 THE READ-BACK IS WHAT STANDS BETWEEN A WRITER FAULT AND THE DISK.  A
	 file this system has written and cannot read is the worst thing a
	 write-back can do: the class is gone at the next load, the server
	 cannot reload its service, and the text the file held is gone with
	 it -- the stamp check above cannot help, because the write is the
	 system's own.  One accept of any method of a class with a selector
	 holding an underscore did exactly that (Bugs6 COMP-14), and two
	 earlier writer faults (Bugs5 COMP-3, FILES-12) would have been caught
	 the same way.  It costs compiling the class's methods once more,
	 without installing them, which an accept can afford.

	 The file is recorded as written by its stamp and, when that stamp is
	 of the second still running, by its text read back (Bugs10 NET-1):
	 a save of the same size by somebody else later in that second is
	 then seen by the next check, where the stamp alone passed it."
	| file why text writer now |
	(self isExtension and: [prefix isNil]) ifTrue: [^nil].
	why := self changedOnDiskRefusal.
	why notNil ifTrue: [^why].
	why := self unwritableRefusal.
	why notNil ifTrue: [^why].
	writer := TonelWriter new.
	text := [self isExtension
			ifTrue: [
				writer
					writeExtensionOf: aClass
					selecting: [:category | self owns: category]
					comment: comment]
			ifFalse: [writer writeClass: aClass].
		self writeOthersWith: writer.
		writer contents]
		on: TonelError do: [:e | why := e messageText. e return: nil].
	why notNil ifTrue: [^why].
	why := self lostRefusalWriting: writer written of: aClass.
	why notNil ifTrue: [^why].
	why := TonelReader refusalReading: text named: path holding: writer written.
	why notNil ifTrue: [^'the file would not read back as written, so it was not written: ', why].
	TonelWriter writeText: text toFile: path.
	held := self keysOf: name in: writer written.
	foreign notNil ifTrue: [
		foreign do: [:record | record at: 3 put: (self keysOf: (record at: 1) in: writer written)]].
	file := TonelSource fileFor: path.
	file notNil ifTrue: [
		now := Time utcSeconds.
		self recordStamp: (TonelSource stampFrom: file) at: now text: (TonelSource textOf: path)].
	^nil
]

{ #category : 'private' }
TonelSource >> keysOf: className in: pairs [
	"The keys (keyFor:meta:) of the methods of the class named className
	 among pairs, each a behavior and a selector."
	^((pairs select: [:pair | (self classNameOf: (pair at: 1)) = className])
		collect: [:pair | self keyFor: (pair at: 2) meta: (pair at: 1) isMeta]) asSet
]

{ #category : 'writing back' }
TonelSource >> changedOnDiskRefusal [
	"nil if my file is as it was when it was last loaded or written, or
	 is not there at all -- a file somebody deleted has nothing on disk
	 to lose, and writing puts it back.  Otherwise the reason a write
	 would be refused (Bugs5 FILES-4).  A stamp of the second still
	 running when it was taken is not trusted alone; see
	 isChangedOnDisk:at: (Bugs10 NET-1)."
	| file stamp now |
	(self isExtension and: [prefix isNil]) ifTrue: [^nil].
	modificationTime isNil ifTrue: [^nil].
	file := TonelSource fileFor: path.
	file isNil ifTrue: [^nil].
	now := Time utcSeconds.
	stamp := TonelSource stampFrom: file.
	(stamp isNil or: [(self isChangedOnDisk: stamp at: now) not]) ifTrue: [^nil].
	^path, ' has changed on disk since it was loaded, and writing ', name,
		' to it would throw that change away, so nothing was changed.',
		'  Load it again first -- TonelSource loadFile: ', path printString,
		' -- or send TonelSource forget: ', name,
		' to stop writing the class to it.'
]

{ #category : 'writing back' }
TonelSource >> unwritableRefusal [
	"nil if my file could be written now, or the reason it could not: the
	 directory in front of its name is gone, or the file is there and may
	 only be read.  A file that is not there is written back whole, as
	 changedOnDiskRefusal says; a directory that is not there cannot be.

	 Asked BEFORE an accept installs anything, as the stamp is (Bugs5
	 FILES-4).  An accept on a class whose file could not be written
	 installed the method and then raised from the write, so the Browser
	 showed a method the file did not have -- and the next load of the
	 file, a server's restart or its reload once the file was touched,
	 took the method out again as one the file did not hold (Bugs6
	 COMP-13).  The file is opened to ask, the way a stream would open
	 it, and closed again: the question costs no descriptor."
	| cut dir file readOnly |
	(self isExtension and: [prefix isNil]) ifTrue: [^nil].
	cut := 0.
	1 to: path size do: [:i | (path at: i) = $/ ifTrue: [cut := i]].
	cut > 1 ifTrue: [
		dir := path copyFrom: 1 to: cut - 1.
		(Disk isDirectoryNamed: dir) ifFalse: [
			^'the directory ', dir, ' is not there, so ', name,
				' cannot be written to ', path, ' and nothing was changed.',
				'  Put the directory back, or send TonelSource forget: ', name,
				' to stop writing the class to it.']].
	file := TonelSource fileFor: path.
	file isNil ifTrue: [^nil].
	readOnly := [[file open. file isReadOnly] on: Error do: [:e | e return: true]]
		ensure: [file close].
	readOnly ifFalse: [^nil].
	^path, ' may only be read, so ', name,
		' cannot be written to it and nothing was changed.',
		'  Make the file writable, or send TonelSource forget: ', name,
		' to stop writing the class to it.'
]

{ #category : 'accessing' }
TonelSource >> stamp [
	^Array with: modificationTime with: size
]

{ #category : 'accessing' }
TonelSource >> path [
	^path
]

{ #category : 'accessing' }
TonelSource >> name [
	^name
]

{ #category : 'accessing' }
TonelSource >> isExtension [
	^type = 'Extension'
]

{ #category : 'accessing' }
TonelSource >> prefix [
	"The `*Package' prefix of the categories an extension file owns; nil
	 for a Class file."
	^prefix
]
