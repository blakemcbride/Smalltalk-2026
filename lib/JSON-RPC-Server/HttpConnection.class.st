"
One connection, from accept to close: the body of the process the server
forks for it.

Reads a request, asks the server for a response, writes it, and goes round
again while the client keeps the connection open -- waiting for the next
request no longer than the server's keep-alive time.  Every way a request can
fail ends in a response or a clean close, never in an error escaping the
process: an HttpError is the response it names; any other Error inside a
handler is a 500, with the fault written to standard error where somebody
can read it and nothing about it in the body where a stranger could; a peer
that vanishes mid-request, or a socket that fails, is a close.

This process is what `one request on one core' means.  It runs on whichever
worker was idle when it was forked, and while it waits for bytes it costs
that worker nothing.
"
Class {
	#name : 'HttpConnection',
	#superclass : 'Object',
	#instVars : [ 'socket', 'stream', 'server', 'served', 'busy', 'handling' ],
	#category : 'JSON-RPC-Server'
}

{ #category : 'instance creation' }
HttpConnection class >> on: aSocket server: aServer [
	^self new setSocket: aSocket server: aServer
]

{ #category : 'private' }
HttpConnection >> setSocket: aSocket server: aServer [
	socket := aSocket.
	server := aServer.
	stream := SocketStream on: aSocket.
	served := 0.
	busy := false.
	handling := false
]

{ #category : 'accessing' }
HttpConnection >> served [
	"How many requests this connection has answered."
	^served
]

{ #category : 'running' }
HttpConnection >> serveRequests [
	"Serve requests until the client stops sending them or something
	 fails.  What this connection's process runs, inside an ensure: of
	 closeOut that HttpServer>>serve: makes before the process exists.

	 The close-out is an ensure:, so that a connection whose process is
	 ended some other way still gives back its place in the server's two
	 counts: one left behind in the requests in flight would hold a
	 stopping server for its whole grace (Bugs07 NET-5).  And it is made
	 by the server, not here (Bugs10 SIDE-8): this was `run', `[...]
	 ensure: [...]' in the body of `[connection run] fork', and the
	 process made its block's activation, run's, the two closures of
	 run's ensure: and the ensure: frame itself before it was inside it.
	 An OutOfMemory told at any of them -- the first five allocations a
	 connection's process makes -- was raised with no ensure: in sight,
	 reported, and the process ended with its place in the server's count
	 of connections never given back and its socket never closed.
	 maxConnections such ends and every connection after them was
	 answered 503.  See BlockClosure>>newProcessEnsuring:, and serve:,
	 which had a window of its own."
	[[[self serveOne] whileTrue: []]
		on: TimedOut
		do: [:e | nil]]			"the keep-alive wait ran out: the ordinary end of a connection"
		on: Error
		do: [:e |
			"A peer that went away is the other ordinary end; anything else
			 is worth a line."
			e class == NetError
				ifFalse: [server log: 'connection: ', e class name, ': ', e messageText]]
]

{ #category : 'running' }
HttpConnection >> closeOut [
	"This connection's last act, however its process ends: close the
	 stream and give back its places in the server's counts.  The unwind
	 block of the ensure: its process is born inside (see serveRequests)."
	[stream close] on: Error do: [:e | nil].
	self beIdle.
	server connectionClosed: self
]

{ #category : 'private' }
HttpConnection >> beBusy [
	"The first byte of a request is here: it is in flight until this
	 connection is idle again or closed.  Answer false when the server
	 has stopped, and the request is not to be read (Bugs07 NET-13; see
	 HttpServer>>requestBegun:)."
	busy ifTrue: [^true].
	^server requestBegun: self
]

{ #category : 'private' }
HttpConnection >> markBusy [
	"Sent by the server, under the lock its stop looks at connections
	 under: see HttpServer>>requestBegun:.  Busy reading the request; not
	 handling it yet."
	busy := true.
	handling := false
]

{ #category : 'private' }
HttpConnection >> markHandling [
	"Sent by the server, under the same lock: the request is read, and is
	 the server's to answer.  See HttpServer>>requestRead:."
	handling := true
]

{ #category : 'accessing' }
HttpConnection >> isBusy [
	"Whether a request is being read, handled or answered on this
	 connection -- false while it waits for the next one."
	^busy
]

{ #category : 'accessing' }
HttpConnection >> isHandling [
	"Whether this connection's request has been read and is being handled
	 or answered -- false while it waits for one, and while it reads one.
	 The requests a stopping server lets finish (Bugs08 NET-10)."
	^handling
]

{ #category : 'private' }
HttpConnection >> closeSocket [
	"Close the connection from outside its process: what a stopping
	 server does to a connection waiting for its next request.  The
	 process parked in that wait is woken and finds the socket closed,
	 which ends it as a client going away would (Bugs07 NET-13)."
	[socket close] on: Error do: [:e | nil]
]

{ #category : 'private' }
HttpConnection >> beIdle [
	handling := false.
	busy ifTrue: [busy := false. server requestEnded]
]

{ #category : 'running' }
HttpConnection >> serveOne [
	"Read one request and answer it.  Answer whether the connection is to
	 carry another."
	| request response keepAlive refusal |
	"Waiting for the next request is bounded by the keep-alive time, one
	 read at a time.  Reading it, once it has begun, is bounded as a WHOLE,
	 or a client sending a byte every few seconds is never done (Bugs5
	 NET-1); and writing the reply is bounded by how long the client may
	 go without taking any of it."
	stream readTimeout: server keepAliveMilliseconds.
	stream deadlineIn: nil.
	stream writeTimeout: server writeMilliseconds.
	stream atEnd ifTrue: [^false].
	"A request that begins after the server has stopped is not read: the
	 connection ends here (Bugs07 NET-13)."
	self beBusy ifFalse: [^false].
	stream deadlineIn: server requestMilliseconds.
	request := [HttpRequest readFrom: stream maxBodyBytes: server maxRequestBytes
			continue: [self writeContinue]]
		on: HttpError
		do: [:e | refusal := e. nil].
	"REFUSED BEFORE THE BODY WAS READ -- a length over the limit, a
	 Transfer-Encoding, a bad header, an expectation -- so the body the
	 client announced may still be on its way, and is closed on with a
	 lingering close, not a plain one (Bugs09 NET-5)."
	refusal isNil ifFalse: [
		self write: (HttpResponse error: refusal status reason: refusal messageText) keepAlive: false.
		self lingerBeforeClosing.
		^false].
	request isNil ifTrue: [^false].
	"READ, AND ONLY NOW THE SERVER'S TO ANSWER (Bugs08 NET-10).  A
	 request was in flight from its first byte, and a stopping server
	 waited for every one -- for a client that sent `POST /rest HTTP/1.1'
	 and a few bytes more and nothing after, the whole of the read
	 timeout, and for one that sent a byte every few seconds the whole
	 grace: one stalled client made every restart a half-minute outage.
	 A request not read yet has nothing to finish -- no handler has run
	 and nothing is open -- so stop closes a connection still reading,
	 as it closes an idle one, and one whose read ends after the stop
	 has looked is not handled: the decision is made under the lock stop
	 decides under (HttpServer>>requestRead:)."
	(server requestRead: self) ifFalse: [^false].
	stream deadlineIn: nil.
	request remoteAddress: ([socket peerAddress] on: NetError do: [:e | nil]).
	response := [server handle: request]
		on: HttpError
		do: [:e | HttpResponse error: e status reason: e messageText].
	"A server that has stopped answers this request and no more: the reply
	 says Connection: close and the connection ends after it, so a stopping
	 server's requests in flight fall to none instead of being renewed by a
	 kept-alive client for as long as it keeps sending (Bugs07 NET-5).
	 Asked AFTER the handler, not before it: a stop that came while the
	 handler ran used to find the answer already decided, and the reply
	 said keep-alive and left the connection open after it (Bugs07
	 NET-13)."
	keepAlive := request isKeepAlive and: [server isRunning].
	"A HEAD is a GET without the bytes, and the response for one is built
	 exactly as the GET's is and then sent without its body -- so the
	 Content-Length it carries is the length the GET would have.  This is
	 the one place that knows the method and the response at once, which is
	 why it is done here rather than in each handler; the static handler
	 used to answer an empty body for a HEAD and the reply then said
	 `Content-Length: 0', which is a lie to the one client that asks a HEAD
	 to find out how big something is (Bugs3 B57, lower)."
	request method = 'HEAD' ifTrue: [response omitBody].
	served := served + 1.
	self write: response keepAlive: keepAlive.
	"Answered and kept alive: idle, until the next request's first byte.
	 Answered and ending: in flight until run has closed the socket --
	 and if the client has sent more already, a request pipelined behind
	 this one, it is closed on as a refused body is (Bugs09 NET-5)."
	keepAlive ifTrue: [self beIdle].
	(keepAlive not and: [stream available > 0]) ifTrue: [self lingerBeforeClosing].
	^keepAlive
]

{ #category : 'private' }
HttpConnection >> lingerBeforeClosing [
	"The reply is written and the connection is to close with bytes from
	 the client still unread, or still coming: close it in stages.  Say
	 that nothing more will be sent, then read and throw away what the
	 client sends until it closes its side, goes quiet for two seconds,
	 or thirty seconds have passed; run then closes the socket.

	 A close with unread bytes in the receive queue makes TCP answer with
	 a reset, and so do bytes that arrive after it, and a reset can
	 destroy the reply before the client has read it.  The early refusals
	 all came before the body -- a Content-Length over maxRequestBytes is
	 refused precisely so the body is not read -- and the client is still
	 sending it when the socket closes: Python's urllib and http.client
	 posting three megabytes to a server with a one-megabyte limit
	 reported `Connection reset by peer', three times in three, and never
	 saw the 413 (Bugs09 NET-5).  RFC 9112 section 9.6 names the fault
	 and prescribes this remedy: a half-close, then reading until the
	 client's own close or until the server is reasonably sure the reply
	 was received.  The bounds are Apache's lingering close: two seconds
	 of silence, thirty in all.  A client that sends without end, or one
	 that never closes, costs a connection for that long and no more,
	 and the bytes are counted against nothing because they are not
	 kept.  The 503 HttpServer>>serve: sends at accept still closes at
	 once: it is sent because there is no room for another connection,
	 and lingering would hold the room it has not got.

	 The request is over, so the connection is idle while it lingers: a
	 stopping server does not wait for it, and closes it, which ends the
	 reads here as a client's close would."
	| buffer deadline left count |
	self beIdle.
	[stream flush.
	 socket shutdownWrite.
	 buffer := String new: 65536.
	 deadline := Time millisecondClockValue + 30000.
	 [left := deadline - Time millisecondClockValue.
	  left > 0 and: [
		count := socket receiveInto: buffer timeout: (left min: 2000).
		count notNil and: [count > 0]]] whileTrue]
		on: Error
		do: [:e | nil]
]

{ #category : 'private' }
HttpConnection >> writeContinue [
	"The interim response that tells a client which sent Expect:
	 100-continue to send its body now: a status line and the blank line,
	 no headers, flushed at once.  A client that has stopped waiting and
	 sent the body anyway reads it and goes on (Bugs07 NET-9; see
	 HttpRequest's class comment, EXPECT)."
	stream nextPutAll: 'HTTP/1.1 100 Continue';
		nextPutAll: (String with: (Character value: 13) with: (Character value: 10)
			with: (Character value: 13) with: (Character value: 10)).
	stream flush
]

{ #category : 'private' }
HttpConnection >> write: aResponse keepAlive: aBoolean [
	server standingHeadersDo: [:name :value |
		(aResponse headerAt: name) isNil ifTrue: [aResponse headerAt: name put: value]].
	aResponse writeOn: stream keepAlive: aBoolean.
	stream flush
]
