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

And a running server's back end is the only one with its class names
(Bugs10 NET-6).  The loaders of the servers that are running are kept in
Serving, and NamesLock is held across the question whether a name is free
and the load that takes it, for every loader at once; see load:from:for:.
Serving is a class variable that every server's start and stop write at
run time and every load reads, which is why it is only touched under
NamesLock.
"
Class {
	#name : 'RestServiceLoader',
	#superclass : 'Object',
	#instVars : [ 'backendDirectory', 'lock' ],
	#classVars : [ 'NamesLock', 'Serving' ],
	#category : 'Rest-Server'
}

{ #category : 'class initialization' }
RestServiceLoader class >> initialize [
	"No loader is serving yet.  Made at bootstrap, not on first use: two
	 servers starting at once on two workers would each make a lock of
	 their own."
	NamesLock := Mutex new.
	Serving := IdentitySet new
]

{ #category : 'serving' }
RestServiceLoader >> serve [
	"My back end is a running server's from now until stopServing: a
	 class one of my files defines is not another back end's to load over
	 (load:from:for:).  RestServer>>start sends this before it loads Init."
	NamesLock critical: [Serving add: self]
]

{ #category : 'serving' }
RestServiceLoader >> stopServing [
	"My server has stopped, or did not start: another back end may now
	 read its own file over a class of mine, as one server after another
	 in one image always could."
	NamesLock critical: [Serving remove: self ifAbsent: [nil]]
]

{ #category : 'serving' }
RestServiceLoader >> isServedElsewhere: aPath [
	"With NamesLock held: whether aPath is a file of the back end of a
	 running server other than mine."
	^(Serving detect: [:each | each ~~ self and: [each isInBackEnd: aPath]] ifNone: [nil]) notNil
]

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
	 written in the same second, which its stamp would not tell apart.

	 WHAT THE NAME HOLDS IS ASKED ABOUT ONLY IF IT IS A CLASS (Bugs10
	 NET-11).  TonelSource pathOf: sends it name, and a global of the image
	 that is not a class -- services.Processor, services.Smalltalk,
	 services.Transcript, services.Disk, from any caller let past the
	 login -- was `Message not understood: name (sent to a
	 ProcessorScheduler)' inside this lock, in the reply and as an ERROR
	 line in the log for every such request.  Anything but a class goes
	 to load:from:for:, which says there is no file, or that the name is
	 a global of the image and not a back-end class."
	class := lock critical: [
		class := Smalltalk at: className ifAbsent: [nil].
		((class isKindOf: Behavior) and: [(TonelSource pathOf: class) = path])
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
	 that is still there, is refused with both paths.  A file of another
	 back end -- the Login of a server that has stopped -- is replaced,
	 and TonelSource forgets the file it replaced, so that the class is
	 written back only to the file that made it.

	 BUT NOT WHILE THAT SERVER IS RUNNING (Bugs10 NET-6).  Another back
	 end's class was replaced whether or not its server was still serving,
	 on the reasoning that each server's request would find the class was
	 the other file's and read its own in again.  That holds for one
	 request at a time, and requests do not come one at a time: a reload
	 replaces the methods of the one class object in place, so between
	 server A's dispatcher being handed Login and its sending login:
	 password:outjson:request:, a request to server B read B's file into
	 that object, and A's request ran B's method with A's session table.
	 With a Login that lets nobody in on A and one that lets everybody in
	 on B, eight workers for thirty seconds let 24 strangers into A and
	 refused 42 of B's own users, and A's services/Who answered B's text
	 20 times in 1,119.  Holding a lock from classFor: to the end of the
	 send would put every request of both servers in one line.  So a name
	 whose class is a file of a RUNNING server's back end -- one that has
	 sent serve and not stopServing -- is refused, naming both files: two
	 servers that run at once in one image do not share a class name, and
	 Login and Init are names every back end has, so two such back ends
	 run in images of their own.

	 The question and the load are one step under NamesLock, for every
	 loader at once.  My own lock covers only my loads: two servers' first
	 requests for Login, arriving together, each found the name free and
	 each loaded its file, the second over the first.  A refusal is
	 signalled once NamesLock is let go, so that whoever handles it does
	 not hold up every other server's loads while it does.

	 And a load that fails leaves nothing behind.  TonelReader takes a new
	 class out again when one of its methods will not compile, but not
	 when the definition itself is what fails -- logging it to a changes
	 file that cannot be written (Bugs08 FILES-11) -- and a class left in
	 Smalltalk with no methods and no file would then be refused, by the
	 rule above, as one of the image's.  When the name was free as the
	 load began, whatever holds it once the load is cut short is the
	 load's own leftover and is removed -- after TonelSource's own lock is
	 given back, which is why it is not done in the handler.

	 And another file's class is taken out before the file is read, so
	 that the file defines a class of its own rather than reshaping the
	 other one (Bugs10 TESTS-4).  Read over it, the definition was a
	 change of the other class's shape, and a shape the other back end's
	 methods still used was refused: the demo's Init keeps its server in
	 a class variable, as an application is told to, and once the demo had
	 run in an image the test back end's Init, which has none, could not
	 be read -- `Server is still used in code of class Init class' -- so
	 no second back end with an Init could start in that image at all,
	 and the suite passed only in its own order.  The other back end's
	 server has stopped (or the refusal above would have been given), so
	 nothing of its class is wanted; its methods that name the class are
	 bound to the new one, as they were when it was read over.  Taken out
	 as a leftover is, and the load is then a first one: a load cut short
	 takes out what it left."
	| declared class refusal |
	(self fileExistsAt: path) ifFalse: [
		^RestError new signal: 'No back-end code found for ', aClassPath].
	declared := [(TonelReader onFile: path) classNameDeclared]
		on: TonelError
		do: [:e | RestError new signal: 'No back-end code found for ', aClassPath, ': ', e messageText].
	declared = className asString
		ifFalse: [^RestError new signal: path, ' does not define ', className].
	class := NamesLock critical: [ | existing fresh loaded |
		existing := Smalltalk at: className ifAbsent: [nil].
		fresh := existing isNil.
		refusal := self refusalToLoad: className from: path over: existing.
		(refusal isNil and: [fresh not
			and: [(TonelSource classFileOf: existing) ~= path]]) ifTrue: [
				self removeLeftover: className.
				fresh := true].
		refusal isNil ifTrue: [
			loaded := [[TonelSource loadFile: path]
				on: TonelError
				do: [:e |
					refusal := 'No back-end code found for ', aClassPath, ': ', e messageText.
					nil]]
					ifCurtailed: [fresh ifTrue: [self removeLeftover: className]].
			(refusal notNil and: [fresh]) ifTrue: [self removeLeftover: className]].
		loaded].
	refusal notNil ifTrue: [^RestError new signal: refusal].
	(class isNil or: [class name asSymbol ~= className])
		ifTrue: [^RestError new signal: path, ' does not define ', className].
	^class
]

{ #category : 'loading' }
RestServiceLoader >> refusalToLoad: className from: path over: existing [
	"With NamesLock held: nil when the file at path may define className
	 over existing -- nil, or what holds the name now -- or the sentence
	 that says why not.  See load:from:for:."
	| other |
	existing isNil ifTrue: [^nil].
	((existing isKindOf: Behavior) not or: [(TonelSource classFileOf: existing) isNil])
		ifTrue: [^className,
			((existing isKindOf: Behavior) ifTrue: [' is a class'] ifFalse: [' is a global']),
			' of the image, not a back-end class: ', path,
			' cannot be loaded over it; give the service another name'].
	other := TonelSource classFileOf: existing.
	(other = path or: [(self fileExistsAt: other) not]) ifTrue: [^nil].
	(self isInBackEnd: other)
		ifTrue: [^path, ' defines ', className,
			', which ', other, ' of the same back end already defines; a back end''s',
			' class names share one namespace: give one of them another name'].
	(self isServedElsewhere: other)
		ifTrue: [^path, ' defines ', className,
			', which ', other, ' defines for another server running in this image;',
			' two servers running in one image share its one namespace: give one of',
			' the classes another name, or run the servers in images of their own'].
	^nil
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
	 load:from:for:; and another file's class, which a load is about to
	 replace (Bugs10 TESTS-4).  Only a class: a load defines nothing else, and a
	 global of another kind there is not the load's.  removeFromSystem
	 writes nothing to the changes file, so it works where the load's own
	 logging did not."
	| leftover |
	leftover := Smalltalk at: className ifAbsent: [^self].
	(leftover isKindOf: Behavior) ifFalse: [^self].
	TonelSource forget: leftover.
	leftover removeFromSystem
]
