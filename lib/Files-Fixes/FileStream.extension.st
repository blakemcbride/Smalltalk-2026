"
What line ending this host writes, and a file opened to write it; and the
end of a file, met the way a ReadStream meets the end of its collection.

A FileStream and a ReadStream disagreed about everything past the end
(Bugs3 B51): next: past it raised where the other answered short, skip:
backwards raised where the other clamped, and position: past it was taken
by one and refused by the other.  Each of the three is answered below in
the ReadStream's way, with one deliberate difference kept for a stream
that can write: positioning a writer past its end is how a file grows.

And a stream that was only read leaves its file as it found it.  1983's
writing gave a stream with no mode the default readWriteShorten the first
time anybody asked, and close asks; so once Shorten was made a real bit (see
File class>>initialize), opening an old file, reading part of it and closing
it cut the file off at the read position (Bugs5 FILES-1).  writing and close
are answered below so that only a write sets the mode, which nextPut: and
nextPutAll: already do for themselves.

And the end of a file is where the file ends, not where this stream last
saw it end (Bugs6 FILES-4).  1983's setToEnd positioned at the File's own
cached last page, and the cache was filled when the stream was opened; so
two streams appending to one file -- eight request handlers logging, each
through a stream of its own -- each put its page back over the other's
lines, and close cut the file at its own position.  setToEnd below asks the
file system for the end and re-reads the last page, and the VM's page write
puts new bytes at the end the kernel has (src/interp/prim.c, fd_believed),
so appends from any number of streams land one after another.

And contents answers the whole file, not the page in the buffer (Bugs08
FILES-24).
"
Extension { #name : 'FileStream' }

{ #category : '*Files-Fixes' }
FileStream class >> oldFileNamed: fileDesignator [
	"Answer a FileStream on an old File designated by the string
	 fileDesignator.  Error if the argument is not an old file name.

	 1983's own method, opening the File it finds without making it
	 (Bugs08 FILES-12; see PosixFile>>asOldFileStream): a symbolic link
	 whose target is gone, or a file removed after it was found, is an
	 error here and not a new empty file."
	| dir fName |
	dir := FileDirectory directoryFromName: fileDesignator setFileName: [:n | fName := n].
	^(dir findKey: fName) asOldFileStream
]

{ #category : '*Files-Fixes' }
FileStream class >> nativeLineEnd [
	"The line ending native to the machine this is running on: a line feed
	 everywhere except Windows, which takes a carriage return and a line
	 feed.

	 A primitive because the image has no other way to find out, and asked
	 at RUN time rather than baked in at bootstrap, so that an image built
	 on one host and opened on another answers for the host it is on."

	<primitive: 254>
	^String with: (Character value: 10)
]

{ #category : '*Files-Fixes' }
FileStream >> contents [
	"Answer everything in my file, from its first byte to its last, and
	 leave my position where it was.

	 1983's FileStream inherits contents from ReadWriteStream, which
	 answers the collection it streams over -- here the page in the
	 buffer, 512 bytes -- so `(FileStream oldFileNamed: ''big.txt'')
	 contents size' answered 512 for a file of several kilobytes (Bugs08
	 FILES-24).  1983 has contentsOfEntireFile for the whole file, and
	 that one also closes the stream; contents is what Pharo and ANSI code
	 asks a file stream for, and expects the stream to go on.  So it reads
	 as contentsOfEntireFile does -- from the first page, as many bytes as
	 size says, which counts what I have written and not yet flushed --
	 and puts the position back."
	| saved answer |
	saved := self position.
	self reset.
	answer := self next: self size.
	self position: saved.
	^answer
]

{ #category : '*Files-Fixes' }
FileStream >> pageContents [
	"Answer what the page in my buffer holds, up to its end -- what
	 contents answered before it answered the whole file (Bugs08
	 FILES-24), and what FilePage>>fromFileStream: copies back into the
	 page when I write it."
	^super contents
]

{ #category : '*Files-Fixes' }
FileStream >> next: anInteger [
	"The next anInteger characters, or as many as are left.

	 1983's own loop, with its end handled as a ReadStream handles it.
	 The original allocated the answer at full size and, on reaching the
	 end of the file, filled the rest with `self next' -- which is nil
	 past the end -- so asking a three-byte file for ten characters failed
	 inside at:put: with `Strings only store Characters', where
	 `(ReadStream on: 'abc') next: 10' answers 'abc' (Bugs3 B51).  A short
	 answer is one every caller can check; the error was one none could.

	 The rest is kept as written because it is the fast path: whole runs
	 are moved with replaceFrom:to:with:startingAt:, and the page is
	 turned by atEnd, which reads the next one when this one is used up."
	| newCollection howManyRead increment |
	newCollection := collection species new: anInteger.
	howManyRead := 0.
	[howManyRead < anInteger] whileTrue: [
		self atEnd ifTrue: [^newCollection copyFrom: 1 to: howManyRead].
		increment := (readLimit - position) min: (anInteger - howManyRead).
		newCollection
			replaceFrom: howManyRead + 1
			to: (howManyRead := howManyRead + increment)
			with: collection
			startingAt: position + 1.
		position := position + increment].
	^newCollection
]

{ #category : '*Files-Fixes' }
FileStream >> skip: anInteger [
	"Move anInteger characters along, clamped at the beginning -- and at
	 the end too when I am read-only.

	 1983's went through positionPage:character:, which for a target
	 before the beginning asked for page zero and raised `cannot skip -5'
	 where a ReadStream clamps to 0 (lib/Streams-Protocol); a parser that
	 steps back over what it has looked at should not have to know which
	 kind of stream it was handed (Bugs3 B51).  Forward past the end is
	 clamped only when I cannot write: for a writer, a position past the
	 end is how a file is extended, and 1983 means it -- see
	 File>>readOrAdd:."
	| target |
	anInteger = 0 ifTrue: [^self].
	target := (self position + anInteger) max: 0.
	self isReadOnly ifTrue: [target := target min: self size].
	^self position: target
]

{ #category : '*Files-Fixes' }
FileStream >> position: anInteger [
	"Set my position, refusing one before the beginning, and one past the
	 end when I am read-only.

	 1983 accepted both and failed later, in the page arithmetic, with
	 `cannot read page 0' or `cannot read page 1' -- the page's number,
	 which the caller never mentioned.  A ReadStream refuses with
	 positionError, and this is the same refusal (Bugs3 B51).  A writer
	 is different: positioning it past its end is how a file is extended,
	 and the default mode IS a writer -- FileStream>>writing makes a
	 stream that was never told a mode readWriteShorten -- which is why
	 `(FileStream oldFileNamed: f) position: 99' is still accepted where
	 `readOnly; position: 99' is refused."
	anInteger < 0 ifTrue: [^self positionError].
	(self isReadOnly and: [anInteger > self size]) ifTrue: [^self positionError].
	^self position: anInteger size: 1
]

{ #category : '*Files-Fixes' }
FileStream >> isReadOnly [
	"Whether I have been told readOnly and not since told otherwise.

	 Asked of rwmode directly rather than as `self writing not', because
	 writing answers true for a stream whose mode was never set -- it may
	 still be written -- and that is not the question here."
	^rwmode notNil and: [(rwmode bitAnd: Write) = 0]
]

{ #category : '*Files-Fixes' }
FileStream >> writing [
	"Whether I may be written.  A stream that was never told a mode may.

	 Without setting the mode.  1983's version made readWriteShorten the
	 mode of any stream that asked, and close asks; once Shorten was a
	 real bit, `(FileStream oldFileNamed: f) next: 5; close' left f five
	 bytes long (Bugs5 FILES-1).  nextPut: and nextPutAll: set the default
	 mode themselves before they write, so a stream that has written has a
	 mode and one that has not does not."
	rwmode == nil ifTrue: [^true].
	^(rwmode bitAnd: Write) = Write
]

{ #category : '*Files-Fixes' }
FileStream >> close [
	"Set my file's status to closed -- flushing, or shortening it to my
	 position if my mode says so, only if I was written.

	 A stream with no mode was never written (see writing), so there is
	 nothing to flush and nothing to cut off.  Otherwise this is 1983's
	 close: a write through the default mode still shortens the file to
	 where the writing stopped, which is what saving a shorter text over
	 a longer file needs."
	closed ifFalse: [
		(rwmode notNil and: [self writing]) ifTrue: [
			(rwmode bitAnd: Shorten) = Shorten
				ifTrue: [self shorten]
				ifFalse: [self flush]].
		closed := true.
		readLimit := writeLimit := 0.
		"A close the system refuses raises (Bugs08 FILES-9; see PosixFile>>
		 close), and I am closed all the same, so I am forgotten whether
		 it raises or not."
		[self file close] ensure: [FileDirectory removeExternalReference: self]]
]

{ #category : '*Files-Fixes' }
FileStream >> setToEnd [
	"Set my position to the end of my file -- the end the file has NOW, on
	 the disk, which is not necessarily the end I last saw (Bugs6 FILES-4).

	 1983 wrote `self read: (self file size max: page pageNumber)', and
	 File>>size answers lastPageNumber, a number found when the file was
	 opened and advanced only by this stream's own writes.  Nothing in that
	 asks the disk, and read: does not re-read a page the stream is already
	 on.  So a stream opened while a file had one page went on believing it
	 had one page however much anybody else appended, and the eight workers
	 of the audit, each opening its own stream, calling setToEnd, writing a
	 line and closing, left eighty lines of four hundred: each stream's
	 setToEnd was the end of the page as that stream had read it, and each
	 write put the whole page back.  A stream kept open was worse: its
	 cached page was put back over everything appended since it was read.

	 So this asks for the end three ways.  Whatever I have written and not
	 yet flushed is written first, as an append (the VM puts new bytes at
	 the kernel's end), because the re-read that follows would drop it; a
	 stream that has not written has nothing to flush, and flushing a
	 read-only one would be refused.  findLastPageNumber is one stat, and
	 the last page is then read again even when it is the page I hold,
	 since its bytes on the disk may be more than mine by now; readPageNumber:
	 reads into my own page object and asFileStream: positions me on it as
	 read: would.  The position is then the end of that page, which is the
	 end of the file as it was the moment the stat was made.  Between that
	 moment and my next write someone else may append again, and that is
	 the VM's problem, not this method's: the write goes at the end the
	 kernel has then."
	| last |
	self reopen.
	(rwmode notNil and: [self writing]) ifTrue: [self flush].
	self file findLastPageNumber.
	last := self file lastPageNumber max: 1.
	(page readPageNumber: last) isNil ifTrue: [^self error: 'setToEnd'].
	page asFileStream: self.
	position := readLimit
]

{ #category : '*Files-Fixes' }
FileStream >> read: pageNumber [
	"Go to page pageNumber of my file, writing the page I am on first if I
	 may write; answer me, or nil if there is no such page.

	 1983's own method, with one change: the page I am leaving for the
	 NEXT one is written with writeTurning rather than write (Bugs07
	 FILES-8).  That is the page turn nextPutAll: and nextPut: make when a
	 page fills, and its new bytes at the end of the file are kept back to
	 go out with the next write -- the flush or close that ends what I am
	 writing -- as ONE append.  Written with write, a line that crossed a
	 page boundary reached the file as two appends, the head here and the
	 tail at close, and another stream's line could land between them: the
	 manual's own log-file example, eight workers each appending sixty
	 lines through streams of their own, came out with nineteen of its four
	 hundred and eighty lines cut in two.  Every other page I leave --
	 going back, or further on -- is written as before; what comes next
	 there is a read or a page put back in place, and the bytes would be
	 sent at once anyway.

	 And a stream that has not written writes nothing here (Bugs09
	 FILES-2).  The writing arm was taken whenever `self writing', which
	 answers true for a stream that was never given a mode -- what
	 oldFileNamed: and fileNamed: answer -- so positioning one past the
	 end filled the page it left to 512 bytes and wrote it, and
	 readOrAddPageNumber: wrote every page between: `(FileStream
	 oldFileNamed: f) position: 700; close' left a 300-byte file 512
	 bytes long, `position: 3000' 2,560, and going back from past the end
	 wrote the page left there too, so `position: 700; position: 100'
	 left it 700.  The stream never wrote, so close neither flushed nor
	 shortened, and the file kept whatever the page turns had made it.
	 That broke Bugs5 FILES-1's rule -- a stream that was only read
	 leaves its file as it found it -- by the one route the rule had not
	 closed.  POSIX agrees: an lseek past the end with no write leaves the
	 file alone.

	 So a stream with no mode reads the page it goes to, and past the end
	 of the file, where there is no page to read, it stands on an empty
	 one that is only in memory: its position is where it was asked to
	 be, atEnd is true, size is still the file's (see size), and nothing
	 is on the disk.  If it then writes, setMode: takes it back to the
	 last page of the file and positions it again as a writer, through
	 the writing arm here, so the gap is made by the write it belongs to
	 and the file comes out byte for byte as it did before."
	| p |
	pageNumber < 1 ifTrue: [^nil].
	closed ifTrue: [
		"reopen the file, (re)read the page"
		page reopen.
		(p := page readPageNumber: pageNumber) isNil
			ifTrue: [^nil]
			ifFalse: [^self on: p]].
	(pageNumber = page pageNumber
	 and: [page size > 0 or: [position > page dataBeginning]]) ifTrue: [
		self fixEnd.
		position := page dataBeginning.
		^self].
	"current page has wrong page number or is empty (possibly from error)"
	(rwmode notNil and: [self writing])
		ifTrue: [
			((pageNumber > page pageNumber and: [page isFull == false])
				ifTrue: [
					"fill up last page when positioning past it"
					position := page dataMaxEnd.
					true]
				ifFalse: ["otherwise, fixEnd"
					position > page dataEnd])
				ifTrue: [page dataEnd: (readLimit := position)].
			"write current page"
			page fromFileStream: self.
			p := pageNumber = (page pageNumber + 1)
				ifTrue: [page writeTurning]
				ifFalse: [page write].
			p pageNumber = pageNumber ifFalse: [
				"read it or create it"
				p := page readOrAddPageNumber: pageNumber]]
		ifFalse: [
			p := page readPageNumber: pageNumber.
			(p isNil and: [rwmode isNil]) ifTrue: [
				"past the end, never written: an empty page in memory"
				p := page.
				p pageNumber: pageNumber.
				p size: 0]].
	p isNil ifTrue: [^nil].
	(page := p) asFileStream: self
]

{ #category : '*Files-Fixes' }
FileStream >> fixEnd [
	"Move the end of my page out to my position, if I have written.

	 1983's asked `self writing', which is true for a stream that was never
	 given a mode, so a stream that had only been positioned past its data
	 took the position for the end of the data: size answered it, a read
	 from the beginning answered zeros up to it, and a page turn after it
	 wrote them to the disk (Bugs09 FILES-2; see read:).  A stream that
	 has not written has no data past what it read."
	((rwmode notNil and: [self writing]) and: [position > page dataEnd])
		ifTrue: [page dataEnd: (readLimit := position)]
]

{ #category : '*Files-Fixes' }
FileStream >> size [
	"The size of my file in characters.

	 1983's, but for a stream that has not written and stands past the end
	 of its file, on the empty page read: gives it there (Bugs09 FILES-2).
	 That page is my last as lastPage counts, so 1983's answer was its
	 page number times the page size -- 512 for a 300-byte file positioned
	 at 700 -- and the size of the file is the file's.  A writer on a page
	 past the end is answered as before: its page is where its data is."
	self reopen.
	self fixEnd.
	(page lastPage
	 and: [rwmode notNil or: [page pageNumber <= self file lastPageNumber]])
		ifTrue: [^page pageNumber - 1 * page dataSize + page size].
	^self file characterSize
]

{ #category : '*Files-Fixes' }
FileStream >> setMode: m [
	"Take the mode m, flushing first when I leave a writing mode for one
	 that cannot write -- 1983's -- and, if this is my first writing mode
	 and I stand past the end of my file, position me again as a writer.

	 A stream that has not written goes past the end of its file without
	 writing anything (Bugs09 FILES-2; see read:), onto a page that is
	 only in memory.  A write there could not be put on the disk: the
	 page after the last is the only one PosixFile>>write: may add, and
	 the bytes between the end of the file and my position were never
	 made.  So before the mode is set I go back to the file's last page,
	 reading it as a stream with no mode does, and after it I go back to
	 where I was, now as a writer: read: fills the last page and writes
	 the pages between, exactly as 1983's positioning did, at the moment
	 a write is about to need them."
	| last target |
	last := self file lastPageNumber.
	(rwmode isNil
	 and: [(m bitAnd: Write) = Write
	 and: [last notNil
	 and: [page pageNumber > last]]]) ifTrue: [
		target := self position.
		self read: (last max: 1)].
	rwmode = m ifFalse: [
		(rwmode == nil or: [(rwmode bitAnd: Write) = 0 or: [(m bitAnd: Write) = Write]])
			ifTrue: [rwmode := m]
			ifFalse: [
				self flush.
				rwmode := m]].
	target isNil ifFalse: [self position: target]
]

{ #category : '*Files-Fixes' }
FileStream >> abandon [
	"Close my file WITHOUT writing what I was given and have not written,
	 and forget me -- for a file that is about to be removed because what
	 was being written into it failed.

	 close flushes first, and a flush that fails -- a full disk, which is
	 how such a file usually comes to be abandoned -- raises before I am
	 closed, so I stayed open and in the external references, and the
	 close at exit failed and said so again (Bugs09 FILES-3: the
	 `.condensing' file of a condense that ran out of room).  A close the
	 system refuses is ignored here: the file is going."
	closed ifFalse: [
		closed := true.
		readLimit := writeLimit := 0.
		[[self file close] on: Error do: [:e | e return: nil]]
			ensure: [FileDirectory removeExternalReference: self]]
]

{ #category : '*Files-Fixes' }
FileStream >> forgetFromBeforeResume [
	"Closed image-side without writing anything: I was open when the image
	 this run resumed was written, and my buffer holds a page of my file as
	 it was then (Bugs10 FILES-15; see FileDirectory
	 class>>forgetReferencesFromBeforeResume:).  My next read or write
	 reopens me, reading the page from the file as it is now."
	closed ifFalse: [
		closed := true.
		readLimit := writeLimit := 0]
]

{ #category : '*Files-Fixes' }
FileStream >> release [
	"Let go of my file without closing it -- what quit, and a snapshot that
	 quits, send to every open stream -- having first written out whatever
	 I was given and had not yet written.  A snapshot that goes on leaves
	 every stream alone (Bugs10 FILES-15; see
	 SystemDictionary>>snapshotAs:thenQuit:).

	 1983's release wrote nothing: it was the forgiving close, for a stream
	 whose file might be gone.  Sent by releaseExternalReferences it threw
	 away the page a stream had been written to and not flushed, and not
	 only in the image being saved: in the process that took the snapshot
	 and went on, the stream was now closed, its later close did nothing,
	 and its next write reopened by re-reading the page from the disk --
	 so `f nextPutAll: 'hello world'. Smalltalk snapshotAs: 'x'. f close'
	 left an empty file (Bugs6 FILES-3).  The flush is close's own, under
	 close's own condition: a stream with no mode was never written and
	 has nothing to write, and one that may not be written is not asked
	 to.  What is NOT done is close's shorten, which cuts the file at the
	 position; release is not close, and a stream overwriting the front
	 of a longer file is not finished with it."
	closed ifFalse: [
		(rwmode notNil and: [self writing]) ifTrue: [self flush].
		closed := true.
		readLimit := writeLimit := 0.
		self file release]
]

{ #category : '*Files-Fixes' }
FileStream >> next: anInteger into: aCollection [
	"Copy the next anInteger bytes from the receiver into aCollection --
	 or as many as are left, answering the collection either way.  1983
	 filled the rest with `self next', which is nil past the end, so a
	 short file died inside at:put: with `Strings only store Characters'
	 (Bugs6 FILES-10); next: was given the same end by Bugs3 B51."
	| howManyRead increment |
	howManyRead := 0.
	[howManyRead < anInteger] whileTrue: [
		self atEnd ifTrue: [^aCollection].
		increment := (readLimit - position) min: (anInteger - howManyRead).
		aCollection
			replaceFrom: howManyRead + 1
			to: (howManyRead := howManyRead + increment)
			with: collection
			startingAt: position + 1.
		position := position + increment].
	^aCollection
]

{ #category : '*Files-Fixes' }
FileStream >> nextPutAll: aCollection [
	"1983's, with nothing at all done for an empty collection.

	 A write through the default mode shortens the file at close to
	 where the writing stopped (Bugs5 FILES-1 kept that), and the mode
	 is set here, by the first write.  An empty nextPutAll: wrote no
	 byte and still set the mode, so `oldFileNamed:' then `next: 5' then
	 `nextPutAll: \'\'' then `close' cut a 33-byte file to 5 -- a program
	 joining possibly-empty strings destroyed the tail of a file it had
	 not written to (Bugs6 FIXES-4).  Nothing written, nothing set."
	| dmax howManyWritten increment collectionSize |
	((aCollection isKindOf: ByteArray) or: [aCollection isKindOf: String])
		ifFalse: [^super nextPutAll: aCollection].
	aCollection size = 0 ifTrue: [^aCollection].
	rwmode == nil
		ifTrue: [self readWriteShorten "default mode"].
	(rwmode bitAnd: Write) = 0
		ifTrue: [^self error: 'no writing allowed!'].
	closed ifTrue: [self reopen].
	howManyWritten := 0.
	collectionSize := aCollection size.
	dmax := page dataMaxEnd.
	[increment := (dmax - position) min: (collectionSize - howManyWritten).
	 collection replaceFrom: position + 1 to: (position := position + increment)
		with: aCollection startingAt: howManyWritten + 1.
	 howManyWritten := howManyWritten + increment.
	 howManyWritten < collectionSize] whileTrue: [
		self nextPage isNil ifTrue: [^self error: 'cannot write!!!'].
		position = readLimit ifTrue: [writeLimit := dmax]].
	position > writeLimit ifTrue: [writeLimit := dmax].
	^aCollection
]
