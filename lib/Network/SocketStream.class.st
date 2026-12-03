"
A Stream over a Socket: read by the character or the line, write and flush.

This is what a protocol parser reads from.  A Socket answers whatever has
arrived, which is a fragment of a line as often as a line; this buffers what
came so that nextLine and upTo: read what they say and leave the rest for the
next call.  Writes are buffered too and go out on flush, or when the buffer
fills, so a response built from many small nextPutAll:s crosses in one send.

BYTES ARE BYTES.  A String in this image is a sequence of bytes and so is
what a socket carries; nothing here translates a line ending, because the
protocol on the other side said what its line ending is and it was not the
Alto's.  nextLine strips the CR before an LF because that is what HTTP and
every text protocol since 1969 sends, and answers a String without either.

A read past the end of stream answers nil from next and an empty String from
nextLine, which is how the caller finds out the peer has gone; nothing raises
for that, since a peer closing is the ordinary end of every conversation.

readTimeout: bounds every wait for data.  A server keeping a connection open
between requests is waiting on a client that may never speak again, and a
process that waits for ever holds the socket and its buffers for ever.  When
the time runs out the read raises TimedOut, and the connection is the caller's
to close.

deadlineIn: bounds the whole of what is left to read and to write, which is a
different question: a peer sending one byte every five seconds is never idle,
so it meets a thirty-second read timeout for ever.  Both are optional and
both raise TimedOut, and every read here goes through fill, which is where
the two are compared.  writeTimeout: bounds how long a write may go without
the peer taking any of it, and every write goes through sendRaw:, which
honours the deadline too.

A write that times out, or fails, part way is not sent again: what was
buffered leaves the buffer before it is sent, and the stream refuses every
later write, so the peer sees the conversation cut short and never a part
of it twice.  A close after such a write closes without sending anything.
"
Class {
	#name : 'SocketStream',
	#superclass : 'Stream',
	#instVars : [ 'socket', 'inBuffer', 'inPosition', 'inLimit', 'outBuffer', 'outPosition', 'atEnd', 'readTimeout', 'deadline', 'writeTimeout', 'writeCutShort' ],
	#category : 'Network'
}

{ #category : 'instance creation' }
SocketStream class >> on: aSocket [
	^self basicNew setSocket: aSocket
]

{ #category : 'private' }
SocketStream >> setSocket: aSocket [
	socket := aSocket.
	inBuffer := String new: 65536.
	inPosition := 1.
	inLimit := 0.
	outBuffer := String new: 65536.
	outPosition := 0.
	atEnd := false.
	readTimeout := nil.
	deadline := nil.
	writeTimeout := nil.
	writeCutShort := false
]

{ #category : 'accessing' }
SocketStream >> socket [
	^socket
]

{ #category : 'accessing' }
SocketStream >> readTimeout: millisecondsOrNil [
	"How long a read may wait for data before raising TimedOut; nil for as
	 long as it takes."
	readTimeout := millisecondsOrNil
]

{ #category : 'accessing' }
SocketStream >> writeTimeout: millisecondsOrNil [
	"How long a write may go without the peer taking anything before it
	 raises TimedOut; nil for as long as it takes.  See Socket>>send:timeout:."
	writeTimeout := millisecondsOrNil
]

{ #category : 'private' }
SocketStream >> sendRaw: aString [
	"Every write goes out here, bounded by writeTimeout: and by the
	 deadline deadlineIn: set.  The deadline bounded only the reads, so an
	 HTTP client's totalTimeout -- `handshake to last byte' -- never
	 applied to the request it was sending: a peer that accepted and then
	 stopped taking a large body held the caller for ever, whatever the
	 two timeouts said (Bugs08 NET-4).  See Socket>>send:timeout:deadline:
	 for why the deadline is looked at only while a send waits.

	 And a send cut short -- timed out, refused by the peer, its process
	 unwound -- leaves the stream unable to send again (Bugs11 NET-1).
	 How much of aString went before the send stopped is not known here,
	 and whatever is sent after it would follow a part of a message: the
	 next reply of a pipelined connection, or the same one again, which
	 is what close's flush did, read by the peer as the rest of the body
	 its Content-Length promised.  Refused, the caller hears of it, and
	 the peer gets a conversation that stops, which it can tell from a
	 whole one."
	writeCutShort == true ifTrue: [
		^NetError new signal: 'an earlier write on this connection was cut short, so nothing more can be sent on it'].
	[(writeTimeout isNil and: [deadline isNil])
		ifTrue: [socket send: aString]
		ifFalse: [socket send: aString timeout: writeTimeout deadline: deadline]]
			ifCurtailed: [writeCutShort := true]
]

{ #category : 'accessing' }
SocketStream >> deadlineIn: millisecondsOrNil [
	"How long everything still to be read from this stream, or written to
	 it, may take, counted from now; nil for no such limit.

	 SEPARATE FROM readTimeout:, and both are needed.  readTimeout: bounds
	 one read, which bounds a peer that says NOTHING -- and a peer that
	 says one byte every five seconds is never silent, meets a
	 thirty-second read timeout for ever, and is served until it has sent
	 whatever the caller's size limit is.  Bugs4 found that a slow drip
	 defeated the HTTP client's timeout completely.  One read's patience
	 and the whole conversation's are different questions and this stream
	 is asked both."
	deadline := millisecondsOrNil isNil
		ifTrue: [nil]
		ifFalse: [Time millisecondClockValue + millisecondsOrNil]
]

{ #category : 'private' }
SocketStream >> fill [
	"Read more from the socket into the buffer.  Answer whether anything
	 came: false means end of stream, and atEnd is set.

	 The wait is the shorter of what is left of one read's patience and
	 what is left of the whole stream's -- see deadlineIn: -- so a deadline
	 that has passed raises here rather than at the next read that happens
	 to be slow."

	| count wait left |
	atEnd ifTrue: [^false].
	wait := readTimeout.
	deadline isNil ifFalse: [
		left := deadline - Time millisecondClockValue.
		left <= 0 ifTrue: [
			^(TimedOut new) tag: socket;
				signal: 'the reply was not finished before its deadline'].
		wait := wait isNil ifTrue: [left] ifFalse: [wait min: left]].
	count := wait isNil
		ifTrue: [socket receiveInto: inBuffer]
		ifFalse: [socket receiveInto: inBuffer timeout: wait].
	count isNil ifTrue: [
		^(TimedOut new) tag: socket; signal: 'no data arrived in ', wait printString, ' ms'].
	count = 0 ifTrue: [atEnd := true. ^false].
	inPosition := 1.
	inLimit := count.
	^true
]

{ #category : 'private' }
SocketStream >> available [
	"Bytes buffered and not yet read."
	^inLimit - inPosition + 1
]

{ #category : 'testing' }
SocketStream >> atEnd [
	"Whether nothing more will ever come.  Asking may have to read."
	self available > 0 ifTrue: [^false].
	^self fill not
]

{ #category : 'reading' }
SocketStream >> next [
	"The next Character, or nil at end of stream."
	| c |
	self available = 0 ifTrue: [self fill ifFalse: [^nil]].
	c := inBuffer at: inPosition.
	inPosition := inPosition + 1.
	^c
]

{ #category : 'reading' }
SocketStream >> peek [
	self available = 0 ifTrue: [self fill ifFalse: [^nil]].
	^inBuffer at: inPosition
]

{ #category : 'reading' }
SocketStream >> next: anInteger [
	"Exactly anInteger characters as a String, or fewer only at end of
	 stream."

	| out got n |
	out := String new: anInteger.
	got := 0.
	[got < anInteger] whileTrue: [
		self available = 0 ifTrue: [
			self fill ifFalse: [^out copyFrom: 1 to: got]].
		n := (anInteger - got) min: self available.
		out replaceFrom: got + 1 to: got + n with: inBuffer startingAt: inPosition.
		inPosition := inPosition + n.
		got := got + n].
	^out
]

{ #category : 'reading' }
SocketStream >> upTo: aCharacter [
	"Everything up to aCharacter, which is consumed and not answered; at end
	 of stream, everything that was left."

	| out c |
	out := WriteStream on: (String new: 128).
	[(c := self next) isNil or: [c == aCharacter]] whileFalse: [out nextPut: c].
	^out contents
]

{ #category : 'reading' }
SocketStream >> nextLine [
	"A line without its ending: up to LF, with a CR before the LF dropped.
	 An empty String at end of stream."

	| line |
	line := self upTo: (Character value: 10).
	(line size > 0 and: [line last = (Character value: 13)])
		ifTrue: [^line copyFrom: 1 to: line size - 1].
	^line
]

{ #category : 'writing' }
SocketStream >> nextPut: aCharacter [
	outPosition = outBuffer size ifTrue: [self flush].
	outPosition := outPosition + 1.
	outBuffer at: outPosition put: aCharacter.
	^aCharacter
]

{ #category : 'writing' }
SocketStream >> nextPutAll: aString [
	"Buffer aString; a String larger than the buffer goes straight out."

	| n |
	aString size > outBuffer size ifTrue: [
		self flush.
		self sendRaw: aString.
		^aString].
	aString size > (outBuffer size - outPosition) ifTrue: [self flush].
	n := aString size.
	outBuffer replaceFrom: outPosition + 1 to: outPosition + n with: aString startingAt: 1.
	outPosition := outPosition + n.
	^aString
]

{ #category : 'writing' }
SocketStream >> space [
	self nextPut: Character space
]

{ #category : 'writing' }
SocketStream >> tab [
	self nextPut: Character tab
]

{ #category : 'writing' }
SocketStream >> cr [
	"A carriage return, and nothing else: no protocol here wants a line
	 feed added behind it, and one that wants CRLF says so."
	self nextPut: Character cr
]

{ #category : 'writing' }
SocketStream >> flush [
	"Send what is buffered.

	 Taken out of the buffer before it is sent, not after (Bugs11 NET-1).
	 A send that timed out part way -- the peer stopped taking bytes for
	 writeTimeout -- raised before `outPosition := 0', so the buffer still
	 held the whole of what had been partly sent, and the close that ends
	 such a connection flushed it again from its first byte, waiting a
	 second writeTimeout to do it.  A client that came back during that
	 wait received the first part of a reply and then the whole reply
	 again: under the Content-Length of the first head, a body of the
	 right length whose second half began `HTTP/1.1 200 OK' (response 47
	 of a pipelined run, at byte 30,816 of 60,000), with no error on
	 either side.  Each byte is now offered to the socket once, and a
	 flush that fails leaves nothing behind it to send."
	| pending |
	outPosition = 0 ifTrue: [^self].
	pending := outBuffer copyFrom: 1 to: outPosition.
	outPosition := 0.
	self sendRaw: pending
]

{ #category : 'closing' }
SocketStream >> close [
	"Flush what is waiting and close the socket.  A socket that has failed
	 cannot take the flush; it is closed regardless.  After a write that
	 was cut short nothing is flushed (Bugs11 NET-1): what is buffered
	 would follow a part of a message, and the flush would only wait
	 writeTimeout again on a peer that stopped taking bytes."
	[writeCutShort == true
		ifTrue: [outPosition := 0]
		ifFalse: [self flush]] ensure: [socket close]
]

{ #category : 'accessing' }
SocketStream >> contents [
	"Everything up to end of stream.  What a client reading a whole reply
	 wants; a server does not send this.

	 Through fill like every other read here, and not straight to the
	 socket: reading straight from it went past readTimeout: and past the
	 deadline both, so the one method that reads without a bound was the
	 one that reads without a bound on the SIZE either."
	| out |
	out := WriteStream on: (String new: 1024).
	[self available = 0 and: [self fill not]] whileFalse: [
		out nextPutAll: (inBuffer copyFrom: inPosition to: inLimit).
		inPosition := inLimit + 1].
	^out contents
]
