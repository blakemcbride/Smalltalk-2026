"
The server, over the loopback interface: a client written on the raw socket
sends HTTP by hand and reads what comes back, so what is tested is the wire
and not a client library's idea of it.

Each test starts its own server on a port the system picks and stops it in an
ensure:.  The static files come from the directory the tests run in, through
a page this test writes and removes, under a name drawn for each test so
that two runs from one tree do not share it (Bugs5 DOCS-6).
"
Class {
	#name : 'HttpServerTest',
	#superclass : 'TestCase',
	#instVars : [ 'server', 'page' ],
	#category : 'JSON-RPC-Server-Tests'
}

{ #category : 'running' }
HttpServerTest >> setUp [
	"Not one fixed name: two runs from one tree at once served and removed
	 each other's page (Bugs5 DOCS-6)."
	page := self unusedName: 'http-server-test-page-' suffix: '.html' in: Disk.
	server := HttpServer new port: 0; bindAddress: '127.0.0.1'; name: 'test'; yourself
]

{ #category : 'running' }
HttpServerTest >> tearDown [
	server notNil ifTrue: [server stop].
	(Disk includesKey: page) ifTrue: [Disk removeKey: page]
]

{ #category : 'private' }
HttpServerTest >> crlf [
	^String with: (Character value: 13) with: (Character value: 10)
]

{ #category : 'private' }
HttpServerTest >> connect [
	^Socket connectTo: '127.0.0.1' port: server port
]

{ #category : 'private' }
HttpServerTest >> send: aString on: aSocket [
	"A request with its line ends, and the reply as text, whole."
	| in |
	aSocket send: aString.
	in := SocketStream on: aSocket.
	in readTimeout: 5000.
	^self readResponseFrom: in
]

{ #category : 'private' }
HttpServerTest >> readResponseFrom: in [
	"One response: the head up to the blank line, then Content-Length
	 bytes of body.  Answers an Array of the status line, the headers as
	 a Dictionary, and the body."
	| status headers line length body |
	status := in nextLine.
	headers := Dictionary new.
	[(line := in nextLine) isEmpty] whileFalse: [ | colon |
		colon := line indexOf: $:.
		headers at: (line copyFrom: 1 to: colon - 1) asLowercase
			put: (line copyFrom: colon + 1 to: line size) trimmed].
	"A 204 carries no Content-Length and no body (Bugs07 NET-12)."
	length := (headers at: 'content-length' ifAbsent: ['0']) asInteger.
	body := in next: length.
	^Array with: status with: headers with: body
]

{ #category : 'private' }
HttpServerTest >> get: aPath [
	| socket reply |
	socket := self connect.
	^[reply := self send: 'GET ', aPath, ' HTTP/1.1', self crlf, 'Host: test', self crlf, 'Connection: close', self crlf, self crlf on: socket.
	  reply] ensure: [socket close]
]

{ #category : 'private' }
HttpServerTest >> post: aPath body: aBody [
	| socket |
	socket := self connect.
	^[self send: 'POST ', aPath, ' HTTP/1.1', self crlf, 'Host: test', self crlf,
		'Content-Type: application/json', self crlf,
		'Content-Length: ', aBody size printString, self crlf, 'Connection: close', self crlf, self crlf, aBody
		on: socket] ensure: [socket close]
]

{ #category : 'private' }
HttpServerTest >> request: aString [
	"A request written whole, on a connection of its own."
	| socket |
	socket := self connect.
	^[self send: aString on: socket] ensure: [socket close]
]

{ #category : 'private' }
HttpServerTest >> lines: anArray [
	"Request text from its lines, ended by the blank line."
	| out |
	out := WriteStream on: (String new: 200).
	anArray do: [:each | out nextPutAll: each; nextPutAll: self crlf].
	out nextPutAll: self crlf.
	^out contents
]

{ #category : 'tests - origins' }
HttpServerTest >> testAPreflightFromThisHostIsAnswered [
	"What a browser sends before a POST from a page on another port of this
	 host: answered 204 with the permissions, and no handler runs."
	| ran reply |
	ran := false.
	server at: '/rest' put: [:request | ran := true. HttpResponse json: '{}'].
	server start.
	reply := self request: (self lines: (Array
		with: 'OPTIONS /rest HTTP/1.1'
		with: 'Host: 127.0.0.1:', server port printString
		with: 'Origin: http://127.0.0.1:8000'
		with: 'Access-Control-Request-Method: POST'
		with: 'Access-Control-Request-Headers: content-type'
		with: 'Connection: close')).
	self assert: (reply at: 1) equals: 'HTTP/1.1 204 No Content'.
	self deny: ((reply at: 2) includesKey: 'content-length').
	self assert: ((reply at: 2) at: 'access-control-allow-origin') equals: 'http://127.0.0.1:8000'.
	self assert: (((reply at: 2) at: 'access-control-allow-methods') includesSubstring: 'POST').
	self assert: ((reply at: 2) at: 'access-control-allow-headers') equals: 'content-type'.
	self assert: ((reply at: 2) at: 'access-control-max-age') equals: '86400'.
	self assert: ((reply at: 2) at: 'vary') equals: 'Origin'.
	self assert: (reply at: 3) equals: ''.
	self deny: ran
]

{ #category : 'tests - origins' }
HttpServerTest >> testAnOriginOnThisHostIsEchoed [
	"The request is served and the reply names the origin, as sent, so the
	 browser shows it to the page; the hosts are compared without case."
	| reply |
	server at: '/rest' put: [:request | HttpResponse json: '{}'].
	server start.
	reply := self request: (self lines: (Array
		with: 'POST /rest HTTP/1.1'
		with: 'Host: 127.0.0.1:', server port printString
		with: 'Origin: http://127.0.0.1:8000'
		with: 'Content-Type: application/json'
		with: 'Content-Length: 2'
		with: 'Connection: close')), '{}'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: ((reply at: 2) at: 'access-control-allow-origin') equals: 'http://127.0.0.1:8000'.
	self assert: ((reply at: 2) at: 'vary') equals: 'Origin'.
	reply := self request: (self lines: (Array
		with: 'POST /rest HTTP/1.1'
		with: 'Host: LOCALHOST:5'
		with: 'Origin: http://LocalHost:9'
		with: 'Content-Length: 2'
		with: 'Connection: close')), '{}'.
	self assert: ((reply at: 2) at: 'access-control-allow-origin') equals: 'http://LocalHost:9'
]

{ #category : 'tests - origins' }
HttpServerTest >> testAnotherHostGetsNoPermission [
	"Served -- the server does not refuse the request -- but with no
	 Access-Control-Allow-Origin, which is what makes the browser withhold
	 the reply from the page; and its preflight is refused outright."
	| reply |
	server at: '/rest' put: [:request | HttpResponse json: '{}'].
	server start.
	reply := self request: (self lines: (Array
		with: 'POST /rest HTTP/1.1'
		with: 'Host: 127.0.0.1:', server port printString
		with: 'Origin: http://elsewhere.example:8000'
		with: 'Content-Length: 2'
		with: 'Connection: close')), '{}'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: ((reply at: 2) at: 'access-control-allow-origin' ifAbsent: [nil]) isNil.
	reply := self request: (self lines: (Array
		with: 'OPTIONS /rest HTTP/1.1'
		with: 'Host: 127.0.0.1:', server port printString
		with: 'Origin: http://elsewhere.example:8000'
		with: 'Access-Control-Request-Method: POST'
		with: 'Connection: close')).
	self assert: (reply at: 1) equals: 'HTTP/1.1 403 Forbidden'.
	self assert: ((reply at: 2) at: 'access-control-allow-origin' ifAbsent: [nil]) isNil.
	"localhost and 127.0.0.1 are different names to this rule."
	reply := self request: (self lines: (Array
		with: 'POST /rest HTTP/1.1'
		with: 'Host: 127.0.0.1:', server port printString
		with: 'Origin: http://localhost:8000'
		with: 'Content-Length: 2'
		with: 'Connection: close')), '{}'.
	self assert: ((reply at: 2) at: 'access-control-allow-origin' ifAbsent: [nil]) isNil
]

{ #category : 'tests - origins' }
HttpServerTest >> testNoOriginNoPermissionHeader [
	"A request with no Origin -- same origin, curl, these tests -- is
	 served as it always was."
	| reply |
	server at: '/rest' put: [:request | HttpResponse json: '{}'].
	server start.
	reply := self post: '/rest' body: '{}'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: ((reply at: 2) at: 'access-control-allow-origin' ifAbsent: [nil]) isNil.
	self assert: ((reply at: 2) at: 'vary' ifAbsent: [nil]) isNil
]

{ #category : 'tests - origins' }
HttpServerTest >> testAnOptionsWithoutAnOriginIsNotAPreflight [
	"It reaches the handler like any other method."
	| reply |
	server at: '/rest' put: [:request | HttpResponse text: request method].
	server start.
	reply := self request: (self lines: (Array
		with: 'OPTIONS /rest HTTP/1.1'
		with: 'Host: test'
		with: 'Connection: close')).
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: (reply at: 3) equals: 'OPTIONS'
]

{ #category : 'tests' }
HttpServerTest >> testAHandlerAnswers [
	| reply |
	server at: '/echo' put: [:request | HttpResponse json: request body].
	server start.
	reply := self post: '/echo' body: '{"hello": "world"}'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: ((reply at: 2) at: 'content-type') equals: 'application/json'.
	self assert: ((reply at: 2) at: 'x-content-type-options') equals: 'nosniff'.
	self assert: (reply at: 3) equals: '{"hello": "world"}'
]

{ #category : 'tests' }
HttpServerTest >> testAnObjectHandler [
	server at: '/static-answer' put: (HttpStaticFileHandler on: '.').
	server start.
	self assert: ((self get: '/static-answer') at: 1) equals: 'HTTP/1.1 404 Not Found'
]

{ #category : 'tests' }
HttpServerTest >> testNotFound [
	server start.
	self assert: ((self get: '/nothing') at: 1) equals: 'HTTP/1.1 404 Not Found'
]

{ #category : 'tests' }
HttpServerTest >> testAStaticFile [
	| stream reply |
	stream := Disk textFile: page.
	[stream nextPutAll: '<html><body>hello</body></html>'; shorten] ensure: [stream close].
	server documentRoot: '.'.
	server start.
	reply := self get: '/', page.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: ((reply at: 2) at: 'content-type') equals: 'text/html'.
	self assert: (reply at: 3) equals: '<html><body>hello</body></html>'.
	self assert: ((self get: '/no-such-file.html') at: 1) equals: 'HTTP/1.1 404 Not Found'.
	self assert: ((self get: '/../', page) at: 1) equals: 'HTTP/1.1 403 Forbidden'
]

{ #category : 'tests' }
HttpServerTest >> testAHandlerThatFailsIsA500 [
	server at: '/boom' put: [:request | 1 / 0].
	server start.
	self assert: ((self get: '/boom') at: 1) equals: 'HTTP/1.1 500 Internal Server Error'
]

{ #category : 'tests' }
HttpServerTest >> testAnHttpErrorFromAHandlerKeepsItsStatus [
	server at: '/secret' put: [:request | HttpError status: 403 reason: 'no'].
	server start.
	self assert: ((self get: '/secret') at: 1) equals: 'HTTP/1.1 403 Forbidden'
]

{ #category : 'tests' }
HttpServerTest >> testABadRequestIsAnswered [
	| socket reply |
	server start.
	socket := self connect.
	[reply := self send: 'GARBAGE', self crlf, self crlf on: socket] ensure: [socket close].
	self assert: (reply at: 1) equals: 'HTTP/1.1 400 Bad Request'
]

{ #category : 'tests' }
HttpServerTest >> testKeepAliveCarriesTwoRequests [
	| socket in first second |
	server at: '/n' put: [:request | HttpResponse text: (request parameterAt: 'v')].
	server start.
	socket := self connect.
	[socket send: 'GET /n?v=one HTTP/1.1', self crlf, 'Host: t', self crlf, self crlf.
	 in := SocketStream on: socket.
	 in readTimeout: 5000.
	 first := self readResponseFrom: in.
	 socket send: 'GET /n?v=two HTTP/1.1', self crlf, 'Host: t', self crlf, 'Connection: close', self crlf, self crlf.
	 second := self readResponseFrom: in]
		ensure: [socket close].
	self assert: (first at: 3) equals: 'one'.
	self assert: ((first at: 2) at: 'connection') equals: 'keep-alive'.
	self assert: (second at: 3) equals: 'two'.
	self assert: ((second at: 2) at: 'connection') equals: 'close'
]

{ #category : 'tests' }
HttpServerTest >> testAnIdleConnectionIsClosedAfterTheKeepAliveTime [
	| socket in |
	server keepAliveSeconds: 0.2.
	server start.
	socket := self connect.
	in := SocketStream on: socket.
	in readTimeout: 5000.
	"Nothing sent: the server gives up on us and closes; we read end of stream."
	[self assert: in next isNil] ensure: [socket close]
]

{ #category : 'tests - limits' }
HttpServerTest >> testADrippedRequestIsCutOffAtItsDeadline [
	"A byte every 300 ms is never a silent wait of a second, so only a
	 deadline on the whole request ends it (Bugs5 NET-1)."
	| socket in |
	server keepAliveSeconds: 1; requestSeconds: 1.
	server start.
	socket := self connect.
	[socket send: 'GET / HTTP/1.1', self crlf, 'X-A: '.
	 10 timesRepeat: [
		(Delay forMilliseconds: 300) wait.
		[socket send: 'a'] on: Error do: [:e | nil]].
	 in := SocketStream on: socket.
	 in readTimeout: 3000.
	 self assert: ([in next] on: Error do: [:e | nil]) isNil]
		ensure: [socket close].
	(Delay forMilliseconds: 200) wait.
	self assert: server connectionCount equals: 0
]

{ #category : 'tests - limits' }
HttpServerTest >> testAClientThatStopsReadingIsDropped [
	"Thirty megabytes asked for and never read: more than any socket
	 buffer holds, so the reply's write waits, and the write timeout ends
	 it rather than the life of the server (Bugs5 NET-1)."
	| socket big |
	big := String new: 30 * 1024 * 1024 withAll: $x.
	server at: '/big' put: [:request | HttpResponse text: big].
	server writeSeconds: 1.
	server start.
	socket := self connect.
	[socket send: 'GET /big HTTP/1.1', self crlf, 'Host: test', self crlf, self crlf.
	 (Delay forMilliseconds: 3500) wait.
	 self assert: server connectionCount equals: 0]
		ensure: [socket close]
]

{ #category : 'tests - limits' }
HttpServerTest >> testAConnectionOverTheCapIsAnswered503 [
	"Over maxConnections, a connection is answered at once and closed,
	 so slow clients cannot fill the socket table (Bugs5 NET-1)."
	| first second reply |
	server maxConnections: 2; keepAliveSeconds: 5.
	server start.
	first := self connect.
	second := self connect.
	[(Delay forMilliseconds: 200) wait.
	 reply := self request: 'GET / HTTP/1.1', self crlf, 'Host: test', self crlf, self crlf.
	 self assert: ((reply at: 1) includesSubstring: '503')]
		ensure: [first close. second close]
]

{ #category : 'tests' }
HttpServerTest >> testTenConnectionsAtOnce [
	"Ten clients, each on its own process, each getting its own answer."
	| promises |
	server at: '/who' put: [:request | HttpResponse text: (request parameterAt: 'i')].
	server start.
	promises := (1 to: 10) collect: [:i |
		Processor forkParallel: [(self get: '/who?i=', i printString) at: 3]].
	promises doWithIndex: [:p :i | self assert: p value equals: i printString].
	"Every connection closed and was counted out."
	(Delay forMilliseconds: 100) wait.
	self assert: server connectionCount equals: 0
]

{ #category : 'tests' }
HttpServerTest >> testABodyOverTheLimitIsRefusedNotRead [
	| reply |
	server maxRequestBytes: 100.
	server at: '/take' put: [:request | HttpResponse text: 'took'].
	server start.
	reply := self post: '/take' body: (String new: 500 withAll: $z).
	self assert: (reply at: 1) equals: 'HTTP/1.1 413 Payload Too Large'
]

{ #category : 'tests' }
HttpServerTest >> testStartAndStop [
	server start.
	self assert: server isRunning.
	self assert: server port > 0.
	server stop.
	self deny: server isRunning.
	self should: [self connect] raise: NetError
]

{ #category : 'private' }
HttpServerTest >> headOf: aPath [
	"A HEAD, read as a head alone: the status line and the headers, and no
	 body however long Content-Length says the body would be."
	| socket in status headers line |
	socket := self connect.
	^[socket send: 'HEAD ', aPath, ' HTTP/1.1', self crlf, 'Host: test', self crlf, 'Connection: close', self crlf, self crlf.
	  in := SocketStream on: socket.
	  in readTimeout: 5000.
	  status := in nextLine.
	  headers := Dictionary new.
	  [(line := in nextLine) isEmpty] whileFalse: [ | colon |
		colon := line indexOf: $:.
		headers at: (line copyFrom: 1 to: colon - 1) asLowercase
			put: (line copyFrom: colon + 1 to: line size) trimmed].
	  Array with: status with: headers with: in contents]
		ensure: [socket close]
]

{ #category : 'tests - head' }
HttpServerTest >> testAHeadAnswersTheLengthAGetWould [
	"Bugs3 B57, lower.  The static handler answered an empty body for a
	 HEAD and the writer then said `Content-Length: 0', so the one client
	 that asks a HEAD to find out how big a file is was told it was empty.
	 The response is now built as the GET's and sent without its body."
	| stream get head |
	stream := Disk textFile: page.
	[stream nextPutAll: '<html><body>hello</body></html>'; shorten] ensure: [stream close].
	server documentRoot: '.'.
	server at: '/text' put: [:request | HttpResponse text: 'twelve bytes'].
	server start.
	get := self get: '/', page.
	head := self headOf: '/', page.
	self assert: (head at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: ((head at: 2) at: 'content-length') equals: ((get at: 2) at: 'content-length').
	self assert: ((head at: 2) at: 'content-length') asInteger equals: (get at: 3) size.
	self assert: ((head at: 2) at: 'content-type') equals: 'text/html'.
	self assert: (head at: 3) equals: ''.
	"and a handler's own response answers the same way"
	head := self headOf: '/text'.
	self assert: ((head at: 2) at: 'content-length') equals: '12'.
	self assert: (head at: 3) equals: ''
]

{ #category : 'tests - header injection' }
HttpServerTest >> testAHandlerThatInjectsAHeaderIsA500 [
	"Bugs3 B54, over the wire: a redirect handler that copies a query
	 parameter into Location, and a client that puts a CR LF in the
	 parameter.  The reply must be one response with no header the client
	 wrote, and the fault must be the handler's -- a 500 -- rather than a
	 200 carrying somebody else's Set-Cookie."
	| reply |
	server at: '/redir' put: [:request |
		(HttpResponse status: 302) headerAt: 'Location' put: (request parameterAt: 'to'); yourself].
	server start.
	reply := self get: '/redir?to=http://x/%0D%0ASet-Cookie:%20s=1'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 500 Internal Server Error'.
	self assert: ((reply at: 2) includesKey: 'set-cookie') not.
	"the ordinary redirect still works"
	reply := self get: '/redir?to=http://x/y'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 302 Found'.
	self assert: ((reply at: 2) at: 'location') equals: 'http://x/y'
]

{ #category : 'tests - framing' }
HttpServerTest >> testASmuggledBodyIsRefused [
	"Bugs3 B56.  `Content-Length : 25' -- one space before the colon -- was
	 a header nothing found, so its bytes stayed on the connection and were
	 read as the next request: the client sent one message and the server
	 answered two.  Now it is one 400, and the connection closes."
	| reply |
	server at: '/echo' put: [:request | HttpResponse text: request body].
	server start.
	reply := self request: 'POST /echo HTTP/1.1', self crlf, 'Host: t', self crlf,
		'Content-Length : 25', self crlf, self crlf, 'GET /echo HTTP/1.1', self crlf, self crlf.
	self assert: (reply at: 1) equals: 'HTTP/1.1 400 Bad Request'.
	reply := self request: 'POST /echo HTTP/1.1', self crlf, 'Host: t', self crlf,
		'Content-Length: 5', self crlf, 'Content-Length: 5', self crlf, self crlf, 'hello'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 400 Bad Request'.
	reply := self request: 'POST /echo HTTP/1.1', (String with: (Character value: 10)),
		'Host: t', (String with: (Character value: 10)), (String with: (Character value: 10)).
	self assert: (reply at: 1) equals: 'HTTP/1.1 400 Bad Request'.
	"and the well-formed one is served"
	reply := self post: '/echo' body: 'hello'.
	self assert: (reply at: 3) equals: 'hello'
]

{ #category : 'tests - static files' }
HttpServerTest >> testAFileOutsideTheDocumentRootIsRefused [
	"Bugs3 B57, lower.  `..' is refused by reading the path's segments, and
	 a symbolic link inside the root that points out of it is not visible in
	 the path at all -- `/link' pointing at /etc/passwd was served whole.
	 The file's resolved name is compared with the root's, which is the
	 only test that sees a link; a file system that cannot resolve a name
	 answers nil and the file is refused, so a missing capability is not a
	 way out either.

	 The link itself cannot be made from here -- this image has no
	 primitive that makes one -- so what is checked is the comparison every
	 request goes through, on names that need no link to be outside.

	 The files inside are the test's own, written in the directory it runs
	 from and taken away after (Bugs10 SIDE-28).  It named README.md and
	 lib/Json, which are files of the tree, and so it passed only when run
	 from the tree's top: run from anywhere else, under -serve as a server
	 is, those names reached nothing, the handler refused them as it must,
	 and the test failed on the server being right.  The sibling whose name
	 merely starts as the root's does is a second file of its own, the
	 root's name with `.txt' after it: a root of the one file must not
	 admit the other."
	| handler here stream root sibling |
	stream := Disk textFile: page.
	[stream nextPutAll: 'inside'; shorten] ensure: [stream close].
	root := self unusedName: 'http-server-test-root-' suffix: '' in: Disk.
	sibling := root, '.txt'.
	[stream := Disk textFile: root.
	 [stream nextPutAll: 'a root'; shorten] ensure: [stream close].
	 stream := Disk textFile: sibling.
	 [stream nextPutAll: 'beside it'; shorten] ensure: [stream close].
	 handler := HttpStaticFileHandler on: '.'.
	 here := Disk realPathNamed: '.'.
	 self assert: here notNil.
	 self assert: (Disk realPathNamed: 'no-such-file-anywhere.txt') isNil.
	 self deny: (handler isWithinDocumentRoot: '/etc/passwd').
	 self deny: (handler isWithinDocumentRoot: '/no-such-file-anywhere.txt').
	 self deny: (handler isWithinDocumentRoot: here, '/../..').
	 self assert: (handler isWithinDocumentRoot: page).
	 self assert: (handler isWithinDocumentRoot: here, '/', page).
	 self assert: (handler isWithinDocumentRoot: '.').
	 "a root does not admit a name that merely starts the same way"
	 self deny: ((HttpStaticFileHandler on: root) isWithinDocumentRoot: sibling).
	 self assert: ((HttpStaticFileHandler on: root) isWithinDocumentRoot: root)]
		ensure: [
			(Disk includesKey: root) ifTrue: [Disk removeKey: root].
			(Disk includesKey: sibling) ifTrue: [Disk removeKey: sibling]]
]

{ #category : 'tests - static files' }
HttpServerTest >> testARootOfTheFileSystemServesWhatIsUnderIt [
	"Bugs10 SIDE-35.  A document root of `/' -- or `C:\' -- is the one
	 root whose resolved name ends in its separator, and the containment
	 test asked for a separator after it as after any other: the character
	 after `/' in `/tmp/x' is `t', so every file was refused, the handler
	 as well as a request, 403 for a file the server was given.  The test's
	 page, named from the root of the file system the directory it runs
	 from is on, must be admitted and served; a name that resolves to
	 nothing is still refused, and `..' still forbidden."
	| here fsRoot handler url stream reply |
	stream := Disk textFile: page.
	[stream nextPutAll: 'from the top'; shorten] ensure: [stream close].
	here := Disk realPathNamed: '.'.
	self assert: here notNil.
	fsRoot := here first = $/ ifTrue: ['/'] ifFalse: [here copyFrom: 1 to: 3].
	handler := HttpStaticFileHandler on: fsRoot.
	self assert: (handler isWithinDocumentRoot: here, '/', page).
	self assert: (handler isWithinDocumentRoot: fsRoot).
	self deny: (handler isWithinDocumentRoot: fsRoot, 'no-such-file-anywhere.txt').
	url := '/', ((here copyFrom: fsRoot size + 1 to: here size) copyReplaceAll: '\' with: '/').
	url last = $/ ifFalse: [url := url, '/'].
	server documentRoot: fsRoot.
	server start.
	reply := self get: url, page.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	self assert: (reply at: 3) equals: 'from the top'.
	self assert: ((self get: '/../', page) at: 1) equals: 'HTTP/1.1 403 Forbidden'
]

{ #category : 'tests' }
HttpServerTest >> testAFailedAcceptDoesNotEndTheAcceptLoop [
	"Bugs4 NET-1.  The whole accept loop sat inside `on: NetError do: [:e |
	 running := false]', so the FIRST accept that answered an error ended
	 the server's ability to accept anything, for ever, with nothing
	 logged: the listen socket stayed open, so a client's connect was taken
	 by the kernel's backlog and then hung rather than being refused, and
	 the process went on looking alive.  Holding 1,024 idle connections --
	 exactly the VM's socket table -- did it, and so did one transient
	 EMFILE, which the descriptor leak in NET-2 reached on ordinary
	 traffic.

	 A failed accept whose listener is still open is one connection lost.
	 A failed accept whose listener is gone is stop, and only that ends the
	 loop."
	self startServerWithHandler.
	server acceptFailed: ((NetError new) errno: 24; messageText: 'accept: Too many open files'; yourself).
	self assert: server isRunning.
	self assert: ((self get: '/hello') at: 3) equals: 'hello'.
	"Ten more of them, as a table that is full would give."
	1 to: 10 do: [:i |
		server acceptFailed: ((NetError new) messageText: 'no free socket slot'; yourself)].
	self assert: server isRunning.
	self assert: ((self get: '/hello') at: 3) equals: 'hello'.
	"A listener that is really gone ends it, message or no message."
	server stop.
	server acceptFailed: NetError new.
	self deny: server isRunning
]

{ #category : 'private' }
HttpServerTest >> startServerWithHandler [
	server at: '/hello' put: [:request | HttpResponse text: 'hello'].
	server start.
	^server port
]

{ #category : 'tests' }
HttpServerTest >> testAFileThatCannotBeReadIsNotA500 [
	"Bugs4.  The class comment has always said that what the file system
	 refuses to open is 404 -- `forbidden' would tell a stranger that the
	 name exists -- and the code did not do it: the read raised, nothing
	 here caught it, and dispatch: turned it into HTTP 500, which is the
	 server saying something is wrong with the SERVER when nothing is.

	 /proc/self is the portable-enough place to find a name a directory
	 lists and a read cannot have: on a machine without one the ordinary
	 404 is still checked, which is the same decision on the other path."
	| handler |
	handler := HttpStaticFileHandler on: '/proc/self'.
	(Disk isDirectoryNamed: '/proc/self') ifTrue: [
		self assert: (handler handle: (self requestFor: '/mem')) status equals: 404].
	self assert: (handler handle: (self requestFor: '/no-such-entry-at-all')) status
		equals: 404.
	"and a method nothing here serves is still 405, not 404"
	self assert: (handler handle: (HttpRequest fromString:
		'PUT /mem HTTP/1.1', self crlf, 'Host: x', self crlf, self crlf)) status
		equals: 405
]

{ #category : 'private' }
HttpServerTest >> requestFor: aPath [
	^HttpRequest fromString: 'GET ', aPath, ' HTTP/1.1', self crlf, 'Host: x', self crlf, self crlf
]
