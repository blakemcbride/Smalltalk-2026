"
The Transcript, written to by many workers at once.

A TextCollector appends everything it is shown to one WriteStream on one
String, and a WriteStream that runs out of room grows its String with
become:.  Eight workers showing a line each at once were eight threads
writing into one String while it was being replaced under them: the bytes
of one worker's line landed in another's, and ThreadSanitizer saw the
freed String's memory handed to a new object while a worker still wrote
into it.  doc/CONCURRENCY.md had promised only that Transcript output
`may interleave'; it did worse.

Every method that touches the entry stream now holds LibraryLocks'
Transcript lock for the length of one operation.  Whole sends are atomic
-- one show: is one line -- and lines from different workers still come in
whatever order they were sent, which is what interleaving now means.
print: prints outside the lock and appends inside it, because printOn: is
the receiver's own code and may show something itself; the lock is not
re-entrant.  show: is 1983's -- nextPutAll: then endEntry -- and takes the
lock twice, once for each.

The lock also keeps a TextCollector's views (Bugs10 SIDE-85).  Every
telling of them -- endEntry's #appendEntry, clear's #update, refresh's
#refresh -- is made under it, and TextCollectorView>>release takes it,
so the desktop closing a Transcript window waits for a writer that is
part-way through telling the window's view of an entry, and a writer that
comes after finds the view gone from the dependents.  A dependent's
update: therefore runs inside the lock, and one that showed something on
the same TextCollector would be refused as a re-entry; endEntry's always
was.

And a write that fails inside the lock -- a dependent's update: that
fails -- gives the lock back before its notifier stops it (Bugs10 SIDE-92;
LibraryLocks class>>releaseHeldBeforeWaiting).  The notifier held it for
as long as it was open, and every other write waited, the desktop's own
included.  `Transcript show: 3', which failed there too, fails before the
lock is taken: nextPutAll: reads a collection that is not a String into
one outside the lock (Bugs10 SIDE-98).

A dependent's update: that waits for the person -- a confirm:, a
request:, a menu -- holds the lock until the person answers, and every
other write to the Transcript, and the closing of its window, waits that
long (Bugs10 SIDE-98).  It is a wait and not a hang: the question is asked
in the writer's own process, which reads the mouse and the keyboard
itself, and nothing it needs in order to be answered takes this lock; a
desktop probe whose forked writer's dependent asked confirm: held another
writer until the question was answered, and let it through then.  The
lock is not given back across the question, as it is given back for a
notifier, because the process comes back and goes on telling, and a
telling cannot be split.  Every view takes the entry from the one entry
stream (nextEntry), and endEntry empties that stream once all are told:
another writer's telling in the gap would tell the views already told the
part of this entry they had, a second time, and this telling's emptying at
its end would throw away whatever another writer had put in the stream
since and not yet told.  A dependent that has to ask the person something
asks it from a process of its own.
"
Extension { #name : 'TextCollector' }

{ #category : '*Concurrency' }
TextCollector >> nextPut: aCharacter [
	"Append aCharacter to the text."
	^LibraryLocks holdingTranscript: [entryStream nextPut: aCharacter]
]

{ #category : '*Concurrency' }
TextCollector >> nextPutAll: aCollection [
	"Append all the characters in aCollection to the text, and answer
	 aCollection.

	 A String is appended as it is.  Any other collection is read into a
	 String first, outside the lock, and that String appended under it
	 (Bugs10 SIDE-98).  Appending a collection sends it do:, which is the
	 collection's own code, and it ran inside the lock: a collection whose
	 do: asked the person something, with confirm: or request:, held
	 every other write to the Transcript, and the closing of the
	 Transcript's window, for as long as the question was open -- a
	 forked writer's did, on a desktop, until the question was answered
	 -- and one whose do: failed, `Transcript show: 3' among them,
	 stopped in its notifier inside the lock (SIDE-92).  The characters
	 appended are the same; a do: that fails or waits does it holding
	 nothing."
	| characters stream |
	characters := aCollection.
	aCollection isString ifFalse: [
		stream := WriteStream on: (String new: 64).
		aCollection do: [:each | stream nextPut: each].
		characters := stream contents].
	LibraryLocks holdingTranscript: [entryStream nextPutAll: characters].
	^aCollection
]

{ #category : '*Concurrency' }
TextCollector >> next: anInteger put: aCharacter [
	"Append aCharacter anInteger times."
	^LibraryLocks holdingTranscript: [entryStream next: anInteger put: aCharacter]
]

{ #category : '*Concurrency' }
TextCollector >> cr [
	^LibraryLocks holdingTranscript: [entryStream cr]
]

{ #category : '*Concurrency' }
TextCollector >> crtab [
	^LibraryLocks holdingTranscript: [entryStream crtab]
]

{ #category : '*Concurrency' }
TextCollector >> crtab: anInteger [
	^LibraryLocks holdingTranscript: [entryStream crtab: anInteger]
]

{ #category : '*Concurrency' }
TextCollector >> space [
	^LibraryLocks holdingTranscript: [entryStream space]
]

{ #category : '*Concurrency' }
TextCollector >> tab [
	^LibraryLocks holdingTranscript: [entryStream tab]
]

{ #category : '*Concurrency' }
TextCollector >> print: anObject [
	"Append a description of anObject -- printed first, appended under the
	 lock, since printOn: is anObject's own code."
	^self nextPutAll: anObject printString
]

{ #category : '*Concurrency' }
TextCollector >> endEntry [
	"If the entry stream is not empty, hand its text to my dependents and
	 start a fresh one -- under the lock, so that the text handed on is
	 one worker's whole entry and the fresh stream is seen by everyone.

	 With no dependents the text goes to STANDARD ERROR instead of being
	 dropped.  A headless image has no Transcript window, so `self changed:
	 #appendEntry' reached nobody and every entry was built, locked, and
	 thrown away.  `st2026 -serve' asked to evaluate a show: followed by a
	 literal answered the literal and put nothing on stdout, nothing on
	 stderr, and said nothing about it.

	 printNl and displayNl are the supported spelling and say so in
	 lib/Kernel-Protocol, but `Transcript show:' is what forty years of
	 Smalltalk writes and what doc/CONCURRENCY.md documents the locking of.
	 Failing without a word is the one behaviour it should not have.

	 Standard error, not standard output, because that is where printNl and
	 displayNl already go: two spellings of `say something' landing in two
	 different streams is worse than either choice.

	 Line ends are translated on the way out: Smalltalk separates lines with
	 a carriage return and a terminal wants a newline.  A separator at
	 either END of an entry is dropped and an entry that is nothing but
	 separators is not written at all, because the primitive supplies the
	 final newline itself and `Transcript show: ''a''; cr; show: ''b''; cr'
	 is FOUR entries -- `a', then a carriage return with `b' behind it,
	 then a lone carriage return.  Printed literally that is two lines and
	 two blank ones.  Trimmed, it is the two lines that were written."
	| entry |
	LibraryLocks holdingTranscript: [
		entryStream isEmpty ifFalse: [
			self dependents isEmpty
				ifTrue: [entry := entryStream contents]
				ifFalse: [self changed: #appendEntry].
			entryStream := WriteStream on: (String new: 200)].
		entry isNil ifFalse: [
			entry := entry collect: [:each |
				each = Character cr ifTrue: [Character nl] ifFalse: [each]].
			[entry notEmpty and: [entry last = Character nl]]
				whileTrue: [entry := entry copyFrom: 1 to: entry size - 1].
			[entry notEmpty and: [entry first = Character nl]]
				whileTrue: [entry := entry copyFrom: 2 to: entry size].
			entry isEmpty ifFalse: [self reportOnStandardError: entry]]]
]

{ #category : '*Concurrency' }
TextCollector >> clear [
	"Re-initialize the text to contain no characters, and tell my views.

	 The telling is under the lock, as endEntry's is (Bugs10 SIDE-85): a
	 TextCollectorView is released under it, so a view a writer tells
	 is not torn down by the desktop closing its window halfway through
	 the telling.  It was sent after the lock was given back, and a view
	 released meanwhile went on to its controller, which release had
	 thrown away; see TextCollectorView>>release."
	LibraryLocks holdingTranscript: [
		contents := Text new.
		entryStream := WriteStream on: (String new: 200).
		self changed: #update]
]

{ #category : '*Concurrency' }
TextCollector >> refresh [
	"Bring my views to the front of the screen.

	 1983's, telling them under the lock, as clear and endEntry do (Bugs10
	 SIDE-85; see clear).  FileStream>>fileIn and Class>>fileOut send it,
	 from whatever process files in or out."
	LibraryLocks holdingTranscript: [self changed: #refresh]
]
