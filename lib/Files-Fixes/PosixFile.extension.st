"
What the descriptor can do, asked of the primitive that opened it.

A file whose size the kernel will not tell is read until it ends.

1983 finds a file's last page by dividing its size on disk by the page size,
and the size on disk is what stat answers.  For a file on a disk that is the
truth.  For the files a modern kernel makes up as they are read -- anything
under /proc, a device, a pipe -- stat answers ZERO, because there are no
blocks anywhere to count, and 1983 concluded the file had one page.  So
`(FileStream oldFileNamed: '/proc/cpuinfo') contentsOfEntireFile' was 512
bytes of a 55,000-byte file, and atEnd was true after them (Bugs3 B58).  Not
an error: a plausible, truncated answer.

Reading until it ends assumes it ends.  /dev/zero does not, so the reading has
a ceiling and a file that reaches it is refused rather than read for ever
(Bugs4 FILES-2); and the read that finds the end says so by answering nil,
which is what File>>read: has always promised and what PosixFile>>read: did
not do (Bugs4 FILES-A).
"
Extension { #name : 'PosixFile' }

{ #category : '*Files-Fixes' }
PosixFile >> asOldFileStream [
	"Answer a FileStream on my first page, opened without making me: an
	 error, `open:, No such file or directory', when I am not there.

	 oldFileNamed: is findKey: then asFileStream, and asFileStream opens
	 with command 4 of primitive 130, which CREATES, because by the time
	 1983 opens a file it has decided the file should exist.  findKey:
	 asks whether there is anything of the name with lstat, on purpose,
	 so that a symbolic link whose target is gone still counts as there
	 -- and an open that creates, through such a link, made the file the
	 link points at, wherever that was, and answered an empty stream on
	 it: `FileStream oldFileNamed:', which promises an error for a name
	 that is not an old file, made one (Bugs08 FILES-12).  And a file
	 another process removed between the look and the open -- a log
	 rotated away, a temporary file cleaned up -- was made again, empty,
	 rather than reported gone.

	 So an old file is opened as findKey: opens one it cannot list: by
	 the open that answers its size, which never creates, and falls back
	 to reading alone as command 4 does.  asFileStream then finds me open
	 (see open) and goes on as it always has."
	fd isNil ifTrue: [self doCommand: 3 name: nil page: nil error: 'open:'].
	^self asFileStream
]

{ #category : '*Files-Fixes' }
PosixFile >> close [
	"Close me; an error, `close:, Input/output error', when the system
	 says the close failed.  I am closed either way.

	 1983 asked for the close with no error string, so a failure was a
	 false nobody looked at -- and close is where NFS reports a write it
	 deferred, a quota met or a server gone, so a stream whose bytes never
	 reached the server closed as if they had (Bugs08 FILES-9, the close
	 item).  The VM lets the descriptor go whatever close answers, and
	 forgets it, so the error is the whole of the difference."
	fd isNil ifFalse: [^self doCommand: 5 name: nil page: nil error: 'close:']
]

{ #category : '*Files-Fixes' }
PosixFile >> open [
	"Open me, unless I am open already, and find my last page.

	 1983's method opened me again whatever I was, and a second open was
	 a second descriptor, the first left open for the life of the process.
	 asOldFileStream opens me without creating me before it asks for a
	 stream (Bugs08 FILES-12), and the stream it asks for opens me; an
	 open File is the one to use."
	fd isNil ifTrue: [self doCommand: 4 name: fileName page: nil error: 'open:'].
	readWrite := Read.
	self findLastPageNumber
]

{ #category : '*Files-Fixes' }
PosixFile >> isReadOnly [
	"Whether I was opened for reading only because I could not be opened
	 for writing (Bugs3 B58).

	 1983 opens every old file for reading and writing, and the VM falls
	 back to reading alone when the file may only be read -- /etc/hostname
	 is worth opening -- but it used to fall back silently, and a stream on
	 me then flushed at close and was told `Bad file descriptor' for a
	 write it never made.  Command 7 of primitive 130 answers what the
	 fallback recorded; a File not yet opened, or one this build's
	 primitive does not know the question for, answers false, which is the
	 1983 assumption and the safe one."
	^(self doPrimCommand: 7 name: nil page: nil) == true
]

{ #category : '*Files-Fixes' }
PosixFile >> size [
	"Answer my size in pages, as File>>size does -- and leave me closed if
	 I was closed when asked (Bugs07 FILES-15).

	 1983 does not open a File before it asks about it.  Disk findKey:
	 answers one that has never been opened, and asking its size opens it
	 in the VM -- primitive 130 opens a File by its name on first use, so
	 that the question can be answered at all -- and nothing closed it
	 again.  Nothing ever would: a File is not finalized.  So the natural
	 `(Disk findKey: name) size' kept one descriptor per call until the
	 process ran out, 197 calls under `ulimit -n 200', after which every
	 file anybody in the image opened failed with `Too many open files'.
	 A File that was open before the question stays open; one opened only
	 to answer it is closed again, error or not, and the next question
	 that needs it opens it again.

	 An open File answers without a block.  A FileStream asks its File's
	 size once a page, ten thousand times for five megabytes, and a block
	 made each time is a cycle with its home context that only a
	 collection frees: a hundred such reads held 200 MB until one ran."
	fd notNil ifTrue: [^super size].
	^self closingIfOpenedBy: [super size]
]

{ #category : '*Files-Fixes' }
PosixFile >> characterSize [
	"Answer my size in characters, leaving me closed if I was closed when
	 asked, for the reason size does (Bugs07 FILES-15)."
	fd notNil ifTrue: [^super characterSize].
	^self closingIfOpenedBy: [super characterSize]
]

{ #category : '*Files-Fixes' }
PosixFile >> closingIfOpenedBy: aBlock [
	"Answer aBlock's value, and close me afterwards if I was not open before
	 it ran (Bugs07 FILES-15; see size)."
	fd notNil ifTrue: [^aBlock value].
	^aBlock ensure: [fd notNil ifTrue: [self close]]
]

{ #category : '*Files-Fixes' }
PosixFile >> findLastPageNumber [
	"Set and answer the number of my last page.

	 From the size on disk when there is one, as 1983 does, because that is
	 one stat and no reading.  When stat says zero the file is either empty
	 or one of the kinds whose length stat cannot know, and the two cannot
	 be told apart without reading: pages are read from the first until one
	 comes back short or missing, and that one -- or the one before it, if
	 it was missing -- is the last.  An empty file costs one read of nothing
	 this way, which is the price of being right about /proc.

	 The primitive answers false for a page past the end, and read: turns
	 that into nil; a page that exists but is short is the end too, and a
	 full one means there may be more.  Page one always exists, even in an
	 empty file, which is why the loop can start there without a special
	 case -- prim.c says so in its own words.  What the walk actually tests
	 is fullness, so it is right whatever a stale lastPageNumber makes
	 read: answer for the page past the data: an empty page and a nil both
	 stop it, and both leave `number' one past the last page with data.

	 AND THE LOOP HAS A CEILING, because some of the files stat cannot
	 measure have no end at all (Bugs4 FILES-2).  /dev/zero and /dev/full
	 answer a full page at every offset for ever, so `read a page, is it
	 full, read the next' never came back: `FileStream oldFileNamed:
	 ''/dev/zero''' pinned a worker at a hundred percent of a core and
	 never returned, and a server that opens a path a client chose could
	 be made to lose every worker it has by naming that path once each.
	 The ceiling is unsizedPageLimit, and reaching it is not a truncated
	 answer but an error: a file with no last page cannot be described by
	 a lastPageNumber, and saying so is the only honest report.  A FIFO
	 never gets that far -- pread on a pipe is ESPIPE, the primitive
	 answers false, and read: answers nil on page one."
	| bytes page number limit |
	bytes := self sizeOnDisk.
	(bytes isInteger and: [bytes > 0])
		ifTrue: [^lastPageNumber := (bytes + self pageSize - 1) // self pageSize].
	page := self initPageNumber: 1.
	limit := self unsizedPageLimit.
	number := 0.
	[number := number + 1.
	 number > limit ifTrue: [^self errorNoLastPage].
	 page pageNumber: number.
	 page size: 0.
	 (self read: page) notNil and: [page isFull]] whileTrue.
	(page size = 0 and: [number > 1]) ifTrue: [number := number - 1].
	^lastPageNumber := number
]

{ #category : '*Files-Fixes' }
PosixFile >> unsizedPageLimit [
	"How many pages I will read looking for the end of a file whose size
	 stat would not tell (Bugs4 FILES-2).

	 Thirty-two megabytes.  The number has to clear every file a kernel
	 makes up as it is read, because those are the files this walk exists
	 for, and the largest of them is not small: /proc/kallsyms is twenty-one
	 megabytes on this machine and stat calls it empty.  It has to be a
	 number all the same, because the alternative is the endless devices --
	 /dev/zero, /dev/full, /dev/urandom -- which answer a full page at every
	 offset until the process is killed.  Between those two the choice is
	 arithmetic: the largest plausible synthesized file, rounded up.

	 Reaching it costs about two seconds of one worker.  That is the price
	 of the guard and it is paid only by a file that has no end, which is
	 the case the guard is for."
	^65536
]

{ #category : '*Files-Fixes' }
PosixFile >> errorNoLastPage [
	"Refuse a file that goes on for ever (Bugs4 FILES-2).

	 Separate from findLastPageNumber so that the sentence is written once
	 and reads as a sentence.  File>>error: would append the last errno,
	 and there is no errno here: nothing failed.  The file is simply not
	 the kind of thing a File can describe."
	^Error new signal: fileName , ' has no last page: it answered ',
		self unsizedPageLimit printString,
		' full pages and never ended, and the kernel will not say how',
		' long it is.  An endless device -- /dev/zero, /dev/full,',
		' /dev/urandom -- cannot be read as a file of pages.'
]

{ #category : '*Files-Fixes' }
PosixFile >> read: aPage [
	"Read aPage if it is there; answer it empty if it is a page I claim but
	 have never written; answer nil past my end; raise if the read could not
	 be attempted at all (Bugs4 FILES-A, REFLECTION-6).

	 Four outcomes, and 1983's version could tell two of them apart.
	 Command 0 of primitive 130 answers true when it filled the page, false
	 when there are no bytes at that offset -- `Past the last page is a real
	 end and still answers false', in prim.c's own words -- and fails
	 outright, leaving the empty method body to answer the receiver, when
	 there is no descriptor to read from because the file could not be
	 opened.

	 1983 wrote `(self doCommand: 0 ... error: ''read:'') ifFalse: [^nil]',
	 which gets everything but the first wrong.  Passing an error string
	 makes doCommand: RAISE on false, so the ordinary end of a file arrived
	 as an error -- and with errno untouched by a read that did not fail,
	 the error read `s6.txt read:, Success'.  The other outcome, the
	 primitive failing, left a PosixFile in front of ifFalse:, so `-o' to a
	 directory nobody may write reported `NonBooleanReceiver: a PosixFile is
	 not a Boolean' three times before the exit code that was right all
	 along.

	 AND THE THIRD OUTCOME IS THE ONE THAT MATTERS, because a page can be
	 mine and still have no bytes.  write: glues an empty page onto a full
	 last one -- `last page can't be full, so glue on another page' -- by
	 raising lastPageNumber and writing nothing, so a file whose data ends
	 exactly on a 512-byte boundary claims one more page than the disk
	 holds.  That page is where the next write goes, and everything that
	 looks for the end of a file asks for it: FileStream>>setToEnd reads
	 `self file size', File>>characterSize reads `self size'.  Answering nil
	 there turns the end of a file into `setToEnd'; answering the empty page
	 says what is true, which is that the file has that page and it has
	 nothing in it yet.  This is the whole of FILES-A: a write after
	 setToEnd on a 1024-byte file was lost, and the changes file -- appended
	 to by setToEnd after every single compile -- lands on a 512-byte
	 boundary once every 512 bytes.  In a run compiling 10 KB methods it
	 stopped the system dead at 2,253,312 bytes, which is 4401 pages and not
	 one byte more.

	 Past lastPageNumber there is no claim to honour and nil is the answer;
	 that is what findLastPageNumber's walk reads to find the end, and what
	 readOrAdd: reads before it extends the file."
	| answer |
	answer := self doPrimCommand: 0 name: nil page: aPage.
	answer == true ifTrue: [^aPage].
	answer == false ifTrue:
		[(lastPageNumber notNil and: [aPage pageNumber <= lastPageNumber])
			ifTrue: [aPage size: 0. ^aPage].
		 ^nil].
	error := self errorString: self lastError.
	^self error: 'read:'
]

{ #category : '*Files-Fixes' }
PosixFile >> write: aPage [
	"Write aPage; answer it, or a fresh empty page after it when it filled
	 my last page.  And a page with data past my last one makes it my last
	 one (Bugs07 FILES-4).

	 1983's method, with one line added.  File>>write: states the contract
	 -- `If aFilePage pageNumber = (lastPageNumber+1), then update file
	 length' -- and 1983's PosixFile kept only half of it: lastPageNumber
	 rose when a FULL last page was written, to glue the next one on, and
	 never for a page written past the end.  File>>readOrAdd: hands a
	 writer just such a page: asked for page N+1 of an N-page file, it
	 answers the page empty and leaves lastPageNumber at N, trusting this
	 method to move it.  A stream positioned a page or more past the end
	 -- setToEnd then position:, or skip: -- wrote there, and the File
	 still said N pages.  While the stream stayed on that page FilePage>>
	 lastPage (a >=) hid it; once it moved back, size answered N pages'
	 worth, atEnd was true at the end of page N and contentsOfEntireFile
	 was a truncated copy of a file this same stream had just written.  A
	 513-byte file written at 2000 measured 1536 to its writer and 2003 to
	 anyone else.

	 Only a page with data moves the end.  A page reached by positioning
	 and written while still empty -- a flush, or a page turned away from
	 before anything was put on it -- puts nothing on the disk (primitive
	 130 writes its size, which is none; Bugs07 FILES-2), and the page in
	 front of it may not be on the disk either: the glue below adds a page
	 in memory only.  Claiming it would make characterSize count a page of
	 nothing and every page between.  The test is `greater than', not the
	 contract's `equal to the next': a page further past is not something
	 readOrAdd: makes, but if one is written the file reaches it all the
	 same, and lastPageNumber must not claim less than the disk holds.

	 The work is write:command:, which writeTurning: shares."
	^self write: aPage command: 1
]

{ #category : '*Files-Fixes' }
PosixFile >> writeTurning: aPage [
	"Write aPage, which a stream is leaving for the page after it, as
	 write: does -- except that what it adds at the end of the file is
	 kept back by the VM and goes out with the next write, in the same
	 append (Bugs07 FILES-8).

	 The difference is for a line that crosses a page boundary.  Written
	 page by page, its head reached the file when the page filled and its
	 tail at close, as two appends, and another stream's line could land
	 between them: a log written by many processes, each through a stream
	 of its own as the streams chapter of the manual shows, had one line
	 in twenty-five to fifty cut in two by somebody else's.  Command 8 of
	 primitive 130 is command 1 with the new bytes kept (prim.c, fd_held);
	 the flush or close that ends the line sends them in front of its own,
	 and so does anything else asked of the file in between.  Only
	 FileStream>>read: sends this, and only for the next page."
	^self write: aPage command: 8
]

{ #category : '*Files-Fixes' }
PosixFile >> write: aPage command: anInteger [
	"write: and writeTurning:, which differ only in the command they send
	 primitive 130 (Bugs07 FILES-8).  See write: for the rest."
	| returnPage |
	self doCommand: anInteger name: nil page: aPage error: 'write:'.
	(aPage size > 0 and: [aPage pageNumber > lastPageNumber])
		ifTrue: [lastPageNumber := aPage pageNumber].
	returnPage := aPage.
	(aPage lastPage and: [aPage isFull])
		ifTrue: ["last page can't be full, so glue on another page"
			returnPage := self initPageNumber: 0.
			returnPage reinitialize.
			returnPage pageNumber: (lastPageNumber := aPage pageNumber + 1)].
	readWrite := Read + Write.
	^returnPage
]
