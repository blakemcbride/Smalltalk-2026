"
From a request's _class to a class in the image, loading the file the first
time and reloading it when it changes.

`services.Adder' names backend/services/Adder.class.st, and so does
`services/Adder': the dots are directory separators, a slash is the same
separator already, the last word is the class the file must define, and
the file is Tonel.  Both spellings because Kiss takes both -- its Java
replaces each dot with a slash and builds a file name, so a slash passes
through -- and because Kiss's own front end sends the slash: every screen
in the demo says `services/Crud', `services/Users', `services/MyService'.
This loader took the dots alone until a browser was pointed at the demo
(2026-08-26) and every screen but the login answered `not a class name':
the tests, the curl in the manual and the smoke runs had all spelled the
name with dots, and nothing had sent what the front end sends.  The demo's
tests spell it with the slash now, for that reason.  On the first request for it the file is read into the
image through TonelSource, which remembers where it came from; on every
request after, the file's time and size are compared with what was loaded,
and a changed file is read again before the request is served.  That is
Kiss's microservice property -- edit the file on a running server and the
next call runs the new code -- with the whole class as the unit rather than a
Java class file.

The name is checked before it is a path.  A request is a stranger's, and
`../../etc/passwd' is a stranger's idea of a class name; only letters, digits
and underscores between the separators reach the file system, and a
separator with nothing between it and the next -- `services//Adder',
`.Adder', `services.Adder/' -- is refused rather than skipped, so no
spelling of a name is a path with an empty or a `..' step in it.

The name is also looked up before it is interned.  A Symbol is never
collected, and `_class' is a stranger's text; see classFor: and Bugs3 B55.

The lock is held across a load, so two requests that arrive for a class
nobody has loaded yet load it once.
"
Class {
	#name : 'RestServiceLoader',
	#superclass : 'Object',
	#instVars : [ 'backendDirectory', 'lock' ],
	#category : 'Rest-Server'
}

{ #category : 'instance creation' }
RestServiceLoader class >> on: aDirectoryPath [
	^self new setBackendDirectory: aDirectoryPath
]

{ #category : 'private' }
RestServiceLoader >> setBackendDirectory: aString [
	backendDirectory := (aString size > 1 and: [aString last = $/])
		ifTrue: [aString copyFrom: 1 to: aString size - 1]
		ifFalse: [aString].
	lock := Mutex new
]

{ #category : 'accessing' }
RestServiceLoader >> backendDirectory [
	^backendDirectory
]

{ #category : 'naming' }
RestServiceLoader >> segmentsOf: aClassPath [
	"See the class-side method: the rule is the same for every loader."
	^self class segmentsOf: aClassPath
]

{ #category : 'naming' }
RestServiceLoader class >> segmentsOf: aClassPath [
	"The words between the dots or slashes, or nil if any of them is not a
	 name.  Class-side as well because the server's exemptions are keyed
	 by the same words (RestServer>>exemptionKeyFor:method:, Bugs08
	 NET-18), whether or not a loader has been made yet.  A dot and a slash are the same separator, as they are to Kiss,
	 whose front end sends `services/Adder' for what the tests here spell
	 `services.Adder' (the class comment says how that was found).
	 substrings: folds a run of separators into one break, which would let
	 `services//Adder' or `/services.Adder' through as a name; the count
	 of separators is held to one fewer than the words so that it does not."
	| segments separators |
	(aClassPath isNil or: [aClassPath isEmpty]) ifTrue: [^nil].
	segments := aClassPath substrings: './'.
	segments isEmpty ifTrue: [^nil].
	separators := (aClassPath select: [:c | c = $. or: [c = $/]]) size.
	separators = (segments size - 1) ifFalse: [^nil].
	(segments allSatisfy: [:s |
		s isEmpty not and: [s allSatisfy: [:c | c isLetter or: [c isDigit or: [c = $_]]]]])
			ifFalse: [^nil].
	^segments
]

{ #category : 'naming' }
RestServiceLoader >> pathFor: aClassPath [
	"backend/services/Adder.class.st for `services.Adder' or `services/Adder', or nil."
	| segments out |
	segments := self segmentsOf: aClassPath.
	segments isNil ifTrue: [^nil].
	out := WriteStream on: (String new: 64).
	out nextPutAll: backendDirectory.
	segments do: [:s | out nextPut: $/; nextPutAll: s].
	out nextPutAll: '.class.st'.
	^out contents
]

{ #category : 'loading' }
RestServiceLoader >> classFor: aClassPath ifAbsent: aBlock [
	"The class, as classFor:, or the value of aBlock when there is no file
	 for it.  Only absence goes to the block: a file that exists and will
	 not load still raises, because that is a fault and not an absence.
	 This is how the server asks for the optional Init class."

	| path |
	path := self pathFor: aClassPath.
	path isNil ifTrue: [^aBlock value].
	(self fileExistsAt: path) ifFalse: [^aBlock value].
	^self classFor: aClassPath
]

{ #category : 'private' }
RestServiceLoader >> fileExistsAt: aPath [
	"Whether there is a file of that name.  Any error from the file system
	 -- a directory that is not there, a name it will not take -- is `no',
	 because the question being asked is whether this loader has something
	 to load."

	| dir name |
	dir := FileDirectory directoryFromName: aPath setFileName: [:n | name := n].
	^[dir includesKey: name] on: Error do: [:e | false]
]

{ #category : 'loading' }
RestServiceLoader >> classFor: aClassPath [
	"The class _class names, loaded or reloaded as needed.  Raises
	 RestError when there is no such file, or the file defines some other
	 class."
	| segments className path class |
	segments := self segmentsOf: aClassPath.
	segments isNil ifTrue: [^RestError new signal: 'not a class name: ', aClassPath printString].
	path := self pathFor: aClassPath.
	"THE NAME IS LOOKED UP BEFORE IT IS INTERNED, and interned only once
	 the file system has agreed that there is a file for it.  `segments
	 last asSymbol' made a Symbol out of whatever a stranger put in _class,
	 and a Symbol is never collected: Bugs3 B55 watched eight thousand
	 requests naming eight thousand classes that do not exist add eight
	 thousand permanent Symbols, which two full collections did not touch.
	 A class that IS loaded has its name interned already -- that is what
	 being in Smalltalk means -- so the ordinary path finds the Symbol here
	 and the file system is asked only about names nothing answers to,
	 which is the path an attacker is on."
	className := Symbol lookup: segments last.
	className isNil ifTrue: [
		(self fileExistsAt: path) ifFalse: [
			^RestError new signal: 'No back-end code found for ', aClassPath].
		className := segments last asSymbol].
	"A CLASS LOADED FROM A FILE THAT IS GONE IS GONE (Bugs09 NET-6).  The
	 path above asks the file system only about a name not interned yet,
	 and reloadIfChanged: passes over a file it cannot find, so a service
	 whose file was deleted -- or renamed -- went on answering every
	 caller as it was when last read, until the image restarted, and
	 nothing said so: taking a service out of a running server, the way
	 to withdraw one found to be wrong or unsafe, did nothing.  The file
	 on disk is the class, so no file is the answer a service never
	 written gets.  The class is left where it is, and a request already
	 running in it finishes in it; reloadIfChanged:, asked first, marks
	 the file it could not find as gone, so that whatever is put back at
	 the path is read again -- even a new file of the old one's size
	 written in the same second, which its stamp would not tell apart."
	class := lock critical: [
		class := Smalltalk at: className ifAbsent: [nil].
		(class notNil and: [(TonelSource pathOf: class) = path])
			ifTrue: [
				TonelSource reloadIfChanged: class.
				(self fileExistsAt: path)
					ifTrue: [Smalltalk at: className]
					ifFalse: [nil]]
			ifFalse: [self load: className from: path for: aClassPath]].
	class isNil ifTrue: [^RestError new signal: 'No back-end code found for ', aClassPath].
	^class
]

{ #category : 'loading' }
RestServiceLoader >> load: className from: path for: aClassPath [
	"With the lock held: a back-end file read for the first time, or read
	 in place of another file's class of the same name.

	 THE IMAGE'S CLASSES ARE NOT A BACK END'S TO REDEFINE (Bugs08 NET-26).
	 The back end lives in the image's one namespace, and a class that is
	 there and did not come from this path was taken for one not loaded
	 yet: services/Bag.class.st, a RestService subclass named Bag, was read
	 over the image's Bag -- rebuilt with RestService as its superclass and
	 its methods replaced, without a word -- and every asBag in every
	 request answered `Message not understood: add:' until the server was
	 restarted; services/Message did the same to Message, so the VM's next
	 doesNotUnderstand: recursed and each later error was a 500 or `the
	 call stack went too deep'.  Message, Form, Text, Process, Date and
	 Bag are exactly the names a business back end uses, and nothing said
	 that several hundred of them were taken.

	 So the file is asked which class it defines before it is allowed to
	 define it.  A file that is not a Class file, or defines a class not
	 of its own name -- services/Foo naming Bag in its header was the same
	 fault by another door -- is refused untouched.  And a name already in
	 use is refused unless what holds it is a class some Tonel Class file
	 defined (TonelSource classFileOf:): another back end's Login, read by
	 an earlier server in this image from its own directory, is a file's
	 class and is the file's to replace, as it always was; the image's
	 Bag, or a class that only has extension files, is not.

	 BUT ONE BACK END DEFINES A NAME ONCE.  services/Users and
	 admin/Users, which Kiss's package-per-directory makes natural, are
	 two files for one class in one namespace, and taking the second as a
	 replacement for the first made a request for either run whichever
	 was read last, reread a file on every request, and let one Browser
	 accept write one file's class over the other file (Bugs09 NET-3).
	 So a name whose class another file of THIS back end defined, a file
	 that is still there, is refused with both paths; a file of another
	 back end -- another server's Login in the same image -- is replaced
	 as before, and TonelSource forgets the file it replaced, so that the
	 class is written back only to the file that made it.

	 And a load that fails leaves nothing behind.  TonelReader takes a new
	 class out again when one of its methods will not compile, but not
	 when the definition itself is what fails -- logging it to a changes
	 file that cannot be written (Bugs08 FILES-11) -- and a class left in
	 Smalltalk with no methods and no file would then be refused, by the
	 rule above, as one of the image's.  When the name was free as the
	 load began, whatever holds it once the load is cut short is the
	 load's own leftover and is removed."
	| declared existing fresh class |
	(self fileExistsAt: path) ifFalse: [
		^RestError new signal: 'No back-end code found for ', aClassPath].
	declared := [(TonelReader onFile: path) classNameDeclared]
		on: TonelError
		do: [:e | RestError new signal: 'No back-end code found for ', aClassPath, ': ', e messageText].
	declared = className asString
		ifFalse: [^RestError new signal: path, ' does not define ', className].
	existing := Smalltalk at: className ifAbsent: [nil].
	fresh := existing isNil.
	(fresh not and: [(existing isKindOf: Behavior) not or: [(TonelSource classFileOf: existing) isNil]])
		ifTrue: [^RestError new signal: className,
			((existing isKindOf: Behavior) ifTrue: [' is a class'] ifFalse: [' is a global']),
			' of the image, not a back-end class: ', path,
			' cannot be loaded over it; give the service another name'].
	fresh ifFalse: [ | other |
		other := TonelSource classFileOf: existing.
		(other ~= path and: [(self isInBackEnd: other) and: [self fileExistsAt: other]])
			ifTrue: [^RestError new signal: path, ' defines ', className,
				', which ', other, ' of the same back end already defines; a back end''s',
				' class names share one namespace: give one of them another name']].
	class := [[TonelSource loadFile: path]
		on: TonelError
		do: [:e | RestError new signal: 'No back-end code found for ', aClassPath, ': ', e messageText]]
			ifCurtailed: [fresh ifTrue: [self removeLeftover: className]].
	(class isNil or: [class name asSymbol ~= className])
		ifTrue: [^RestError new signal: path, ' does not define ', className].
	^class
]

{ #category : 'private' }
RestServiceLoader >> isInBackEnd: aPath [
	"Whether aPath names a file under my back-end directory, spelled as
	 pathFor: spells one -- which is how TonelSource recorded it."
	| prefix |
	prefix := backendDirectory, '/'.
	^aPath size > prefix size and: [(aPath copyFrom: 1 to: prefix size) = prefix]
]

{ #category : 'private' }
RestServiceLoader >> removeLeftover: className [
	"What a cut-short first load left under className, taken out of the
	 image, and out of TonelSource's registry if it got that far -- see
	 load:from:for:.  Only a class: a load defines nothing else, and a
	 global of another kind there is not the load's.  removeFromSystem
	 writes nothing to the changes file, so it works where the load's own
	 logging did not."
	| leftover |
	leftover := Smalltalk at: className ifAbsent: [^self].
	(leftover isKindOf: Behavior) ifFalse: [^self].
	TonelSource forget: leftover.
	leftover removeFromSystem
]
