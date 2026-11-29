"
An HTTP/1.1 server: a listener, a process per connection, handlers by path,
and files under a document root for every path no handler claims.

    | server |
    server := HttpServer new port: 8080; documentRoot: 'frontend'.
    server at: '/rest' put: [:request | HttpResponse json: request body].
    server start.

This is what Tomcat was to Kiss: the listener, the thread pool, the request
parser and the static files, with the JSON-RPC protocol living above it in
lib/Rest-Server and knowing nothing about sockets.

ONE PROCESS PER CONNECTION.  The accept loop runs in a process of its own,
and every connection it accepts is handed to a new process -- HttpConnection
is that process's body -- which whichever worker is idle picks up.  That is
the whole of the threading: with the pool running, N connections are served
on N cores, and a connection waiting for its client to send something costs
no worker at all, because the wait is on a Semaphore the VM's network thread
signals.  Under `-bootstrap -tests' the same code runs green, one interpreter
switching between the processes, and the tests pass the same way.

The socket reaches its process AS A METHOD ARGUMENT, in serve:, and not as a
temporary declared inside the loop.  whileTrue: is inlined, so a temporary in
its body is one variable for every iteration, and a process forked in one
iteration that captured it would find itself reading the socket the next
iteration accepted.  The gate on the socket layer found exactly that.

HANDLERS.  at:put: maps a path to a handler -- an object that answers
handle: aRequest with an HttpResponse, or a block taking the request.  The
match is exact.  What matches nothing goes to the static files if there is a
document root, and is 404 otherwise.  The handler table is read on every
request and written by whoever configures the server; a Mutex guards both,
the reads too.

STOPPING.  stop closes the listener, which wakes the accept loop with a
NetError; the loop sees a listener that is gone and ends; connections in
flight finish their request and close, and every connection waiting for its
next request is closed there and then.  A request that arrives on a kept
connection after the stop is not read: the connection ends, as it would at
the end of its keep-alive time.  Without that, a browser that kept its
connection busy -- a page polling more often than the fifteen-second
keep-alive -- went on being served by a server that answered isRunning
false, and after a restart by the old server, with its old configuration
and sessions (Bugs07 NET-13).  The server knows its open connections for
this, and a connection's change from idle to busy is made under the same
lock stop looks at them under: see requestBegun:.  A NetError from an accept whose
listener is still open is NOT the end -- it is one connection lost, logged,
and the loop goes round again after a back-off -- and nor is any other Error
raised in accepting a connection or handing it to its process, an
OutOfMemory among them (Bugs10 SIDE-15).  See acceptLoopOn:.  And start
makes the accept process whole before the server is running, its first
frame the loop's own on:do:, and gives back what it took if it is cut
short, so a start either answers with a server running and accepting or
raises with nothing running or open (Bugs10 SIDE-30).

A request is IN FLIGHT from its first byte until its connection either goes
back to waiting for the next one or closes, and the server counts them:
waitForRequestsAtMost: is how a server that has been asked to stop lets
those finish before its image quits (RestServer class>>serve).  An idle
kept-alive connection is not one -- it has nothing to lose -- so a browser
holding its connections open does not keep a stopping server up.  Nor does
a request still being read when the stop comes: no handler has run for it,
so it has nothing to finish either, and stop closes its connection as it
closes an idle one (Bugs08 NET-10).  What the stop waits for is the
requests it found read and being answered.

ORIGINS.  A page served from this host on another port -- Kiss's
development layout, the front end on 8000 and this server on 8001 -- is
another origin to the browser, which then sends Origin with every request,
sends a preflight OPTIONS before a POST with a JSON body, and shows the page
the reply only if the response says that origin is allowed.  The rule here
is fixed and not configured: an Origin whose host is the host of the
request's own Host header, port aside and case aside, is allowed -- echoed
back in Access-Control-Allow-Origin, never `*' -- and any other host is
not: its response carries no such header, so the browser withholds it from
the page, and its preflight is 403.  A request with no Origin is served as
it always was, with no such header.  Kiss's index.js builds the back-end
address from the page's own hostname, so the two name the same host by
construction; `localhost' and `127.0.0.1' are different names to this
rule, and a front end that mixes them is refused, as it should be.  The
scheme is not compared: a page on https: calling http: is stopped by the
browser as mixed content before it gets here.  HttpCodec class>>hostOf: is
the comparison, and HttpRequest>>isPreflight the question.
"
Class {
	#name : 'HttpServer',
	#superclass : 'Object',
	#instVars : [ 'port', 'bindAddress', 'listener', 'acceptProcess', 'handlers', 'handlersLock', 'staticHandler', 'maxRequestBytes', 'keepAliveMilliseconds', 'requestMilliseconds', 'writeMilliseconds', 'maxConnections', 'standingHeaders', 'connections', 'connectionsLock', 'running', 'name', 'inFlight', 'live' ],
	#category : 'JSON-RPC-Server'
}

{ #category : 'initialization' }
HttpServer >> initialize [
	port := 8080.
	bindAddress := nil.
	handlers := Dictionary new.
	handlersLock := Mutex new.
	connectionsLock := Mutex new.
	connections := 0.
	inFlight := 0.
	live := IdentitySet new.
	maxRequestBytes := 64 * 1024 * 1024.
	keepAliveMilliseconds := 15000.
	"Bugs5 NET-1: see requestSeconds:, writeSeconds: and maxConnections:."
	requestMilliseconds := 120000.
	writeMilliseconds := 30000.
	maxConnections := self class defaultMaxConnections.
	running := false.
	name := 'http'.
	"The headers Kiss's SecurityHeadersFilter added to every response."
	standingHeaders := OrderedCollection new.
	standingHeaders add: 'X-Content-Type-Options' -> 'nosniff'.
	standingHeaders add: 'X-Frame-Options' -> 'SAMEORIGIN'.
	standingHeaders add: 'Referrer-Policy' -> 'strict-origin-when-cross-origin'
]

{ #category : 'configuration' }
HttpServer >> port: anInteger [
	"The port to listen on; 0 for one the system picks, which port then
	 answers once the server has started."
	port := anInteger
]

{ #category : 'configuration' }
HttpServer >> bindAddress: aStringOrNil [
	"One interface -- '127.0.0.1' for loopback only -- or nil for all."
	bindAddress := aStringOrNil
]

{ #category : 'configuration' }
HttpServer >> documentRoot: aDirectoryPathOrNil [
	"Serve files from here for every path no handler claims."
	staticHandler := aDirectoryPathOrNil isNil ifTrue: [nil] ifFalse: [HttpStaticFileHandler on: aDirectoryPathOrNil]
]

{ #category : 'configuration' }
HttpServer >> maxRequestBytes: anInteger [
	maxRequestBytes := anInteger
]

{ #category : 'configuration' }
HttpServer >> keepAliveSeconds: aNumber [
	"How long a connection may sit idle between requests."
	keepAliveMilliseconds := (aNumber * 1000) rounded
]

{ #category : 'configuration' }
HttpServer >> requestSeconds: aNumber [
	"How long one whole request -- its head and its body -- may take to
	 arrive, once its first byte has.

	 keepAliveSeconds: bounds one wait for data, and a client that sends a
	 byte every few seconds never waits that long: `X-A: ' dripped one
	 character at a time was still being read after thirty seconds, and
	 4,300 such clients filled the socket table so that nothing else could
	 connect (Bugs5 NET-1).  Two minutes by default, which is a 64 MB body
	 at half a megabyte a second."
	requestMilliseconds := (aNumber * 1000) rounded
]

{ #category : 'configuration' }
HttpServer >> requestMilliseconds [
	^requestMilliseconds
]

{ #category : 'configuration' }
HttpServer >> writeSeconds: aNumber [
	"How long a response may wait for the client to take any of it.  A
	 client that asks for a large file and never reads held its connection,
	 its process and the file's bytes for ever (Bugs5 NET-1); one that reads
	 slowly is not cut off, since the clock starts again whenever it takes
	 something."
	writeMilliseconds := (aNumber * 1000) rounded
]

{ #category : 'configuration' }
HttpServer >> writeMilliseconds [
	^writeMilliseconds
]

{ #category : 'configuration' }
HttpServer >> maxConnections: anInteger [
	"How many connections may be open at once; one more is answered 503
	 and closed.  Without a cap, slow clients filled the VM's table of
	 4,096 sockets and the server stopped accepting at all (Bugs5 NET-1).
	 See HttpServer class>>defaultMaxConnections for the default."
	maxConnections := anInteger
]

{ #category : 'configuration' }
HttpServer class >> defaultMaxConnections [
	"1,024, or fewer when the process's descriptor limit would not leave
	 room beside them for everything else the image opens -- database
	 connections, outgoing HTTP, service files, the image's own.

	 1,024 was the whole of it, counted against the VM's table of 4,096
	 sockets, and the limit that binds first is usually the descriptor
	 limit: 1,024 under systemd and in an Ubuntu login shell, 256 on macOS.
	 About a thousand idle connections then used every descriptor while
	 there were still fewer than 1,024 of them, so the 503 never came, a
	 fresh client waited in the backlog with no answer, and each request in
	 flight that needed a descriptor failed with `Too many open files'
	 (Bugs07 NET-3).  The VM now raises the limit where the hard limit
	 allows, which on most hosts leaves this at 1,024; where it cannot, a
	 quarter of the limit, at most 256, is kept for the rest, and a 256
	 limit gives 192 connections.  maxConnections: overrides it, and a
	 connection accepted past the descriptors there are is still answered
	 503 -- see serve:."
	| limit |
	limit := Socket descriptorLimit.
	limit isNil ifTrue: [^1024].
	^1024 min: (limit - (limit // 4 min: 256) max: 16)
]

{ #category : 'configuration' }
HttpServer >> maxConnections [
	^maxConnections
]

{ #category : 'configuration' }
HttpServer >> name: aString [
	"For the log lines."
	name := aString
]

{ #category : 'configuration' }
HttpServer >> standingHeaderAt: aName put: aValue [
	"A header sent with every response unless the handler set its own."
	standingHeaders := standingHeaders reject: [:pair | pair key asLowercase = aName asLowercase].
	standingHeaders add: aName -> aValue
]

{ #category : 'configuration' }
HttpServer >> at: aPath put: aHandler [
	"Serve aPath with aHandler: an object answering handle:, or a block
	 taking the request."
	handlersLock critical: [handlers at: aPath put: aHandler]
]

{ #category : 'configuration' }
HttpServer >> removeHandlerAt: aPath [
	handlersLock critical: [handlers removeKey: aPath ifAbsent: [nil]]
]

{ #category : 'accessing' }
HttpServer >> port [
	"The port actually listened on; the one configured while nothing
	 listens.  A listener closed under a running server -- an image saved
	 with it running, and resumed (Bugs08 NET-14) -- is nothing listening,
	 and asking it for its port raised `the socket is closed'."
	| l |
	l := listener.
	^(l isNil or: [l isOpen not]) ifTrue: [port] ifFalse: [l localPort]
]

{ #category : 'accessing' }
HttpServer >> maxRequestBytes [
	^maxRequestBytes
]

{ #category : 'accessing' }
HttpServer >> keepAliveMilliseconds [
	^keepAliveMilliseconds
]

{ #category : 'accessing' }
HttpServer >> connectionCount [
	"How many connections are open now."
	^connectionsLock critical: [connections]
]

{ #category : 'accessing' }
HttpServer >> requestsInFlight [
	"How many requests are being read, handled or answered now -- the
	 connections that are not idle.  See the class comment, STOPPING."
	^connectionsLock critical: [inFlight]
]

{ #category : 'accessing' }
HttpServer >> isRunning [
	"Whether this server is listening: started and not stopped, and its
	 listener still open.  The second half is for an image saved with the
	 server running (Bugs08 NET-14): the resumed run closes every Socket
	 it kept, the listener with them, and running is still true until the
	 accept loop wakes to find it so -- a moment in which this said yes
	 and start answered at once, listening on nothing.  The listener is
	 read once: stop sets it to nil from another process, and a second
	 read could find nil after the first found a listener."
	| l |
	l := listener.
	^running and: [l notNil and: [l isOpen]]
]

{ #category : 'accessing' }
HttpServer >> standingHeadersDo: aBlock [
	standingHeaders do: [:pair | aBlock value: pair key value: pair value]
]

{ #category : 'starting and stopping' }
HttpServer >> start [
	"Listen, and accept in a process of this server's own.

	 A server whose listener is gone without a stop -- one saved running
	 and resumed, whose listener the resumed run closed (Bugs08 NET-14) --
	 is not running, and starts again here; the accept loop it had ends
	 on its own, as its listener is not this one.  See acceptLoopOn:.

	 THE ACCEPT PROCESS IS MADE HERE, WHOLE, BEFORE THE SERVER IS RUNNING
	 (Bugs10 SIDE-30).  It was forked on `[self acceptOn: socket]', and
	 acceptOn: made its Delay and its blocks and entered the on:do: that
	 covers the loop in the new process, after start had returned: an
	 OutOfMemory or RecursionDepthExceeded the VM raised at any of those
	 sends -- the process's first allocations, beside a table another
	 process had filled -- was the process's own and nobody's to handle,
	 and ended it (Bugs10 SIDE-16), and the server was left running with
	 its listener open and nothing accepting: isRunning said yes, the
	 kernel's backlog took every connection, and none was ever read.  Now
	 acceptProcessOn: makes the loop's pieces in this process and builds
	 the new one with the on:do: as its first frame, so that its first
	 bytecode runs with the loop's handler in place; an error in making
	 any of it is raised here, before running is set, and the listener
	 just made is closed on the way out (ServerSocket class>>listenOn:
	 closes its own handle if it is cut short; Bugs10 SIDE-14), so a start
	 that fails tells its caller and leaves nothing open or half running.

	 And the rest of start is inside the same protection, the lines in
	 the log and the descriptors' limit after the server is running among
	 it: an error the VM raised there was raised out of start with the
	 server running, so that a caller told start had failed found it
	 listening -- under an OutOfMemory sweep of eighty starts, 48 of the
	 49 that raised left it so.  A start cut short anywhere gives back
	 what it took, the server not running and its listener closed, which
	 also ends an accept process already resumed: its accept is told the
	 listener is gone, and the listener is not the server's."
	| limit socket process |
	self isRunning ifTrue: [^self].
	[socket := ServerSocket listenOn: port address: bindAddress backlog: 128.
	 process := self acceptProcessOn: socket.
	 listener := socket.
	 running := true.
	 acceptProcess := process.
	 process resume.
	 self log: 'listening on port ', self port printString.
	 "A maxConnections: the descriptors cannot hold is said once, here,
	  rather than discovered as `Too many open files' in somebody's request
	  (Bugs07 NET-3)."
	 limit := Socket descriptorLimit.
	 (limit notNil and: [maxConnections >= limit]) ifTrue: [
		self log: 'maxConnections ', maxConnections printString,
			' is more than the ', limit printString,
			' descriptors this process may open; past them a connection is answered 503']]
		ifCurtailed: [
			socket == nil ifFalse: [
				listener == socket ifTrue: [running := false. listener := nil].
				socket close]]
]

{ #category : 'starting and stopping' }
HttpServer >> stop [
	"Stop accepting.  Connections answering a request finish it and close;
	 connections waiting for their next request, or still reading one, are
	 closed now.

	 Closing the listener used to be all of it, and a kept-alive
	 connection went on reading and answering requests for as long as its
	 client kept it busy (Bugs07 NET-13).  A connection answers its
	 request with Connection: close once running is false (HttpConnection
	 >>serveOne); one that is idle is closed here, which wakes its
	 process from its wait for the next request.  Which connections are
	 idle is decided under connectionsLock, the lock a connection becomes
	 busy under (requestBegun:), so none is closed in the middle of a
	 request it has begun reading; one whose next request comes after
	 running is false is refused there instead.  Nothing here waits: the
	 requests in flight are waitForRequestsAtMost:'s.

	 A connection still READING its request is closed with the idle ones
	 (Bugs08 NET-10): it has not been handed to a handler, so there is
	 nothing of its to finish, and a client that sent half a request and
	 stopped held the stop for its whole read timeout.  A connection's
	 change from reading to handling is made under connectionsLock too
	 (requestRead:), so each is either handling before this looks, and
	 finishes, or closed here and not handled."
	| idle |
	running ifFalse: [^self].
	running := false.
	listener close.
	listener := nil.
	idle := connectionsLock critical: [(live reject: [:each | each isHandling]) asArray].
	idle do: [:each | each closeSocket].
	self log: 'stopped'
]

{ #category : 'starting and stopping' }
HttpServer >> waitForRequestsAtMost: milliseconds [
	"Wait until no request is in flight, or until milliseconds have passed,
	 and answer how many still are: 0 when every one finished.

	 For after stop (Bugs07 NET-5): the listener is closed, so nothing new
	 arrives, and a request answered from here on ends its connection --
	 see HttpConnection>>serveOne -- and a request that begins after the
	 stop is not read (requestBegun:), so the count only falls (Bugs07
	 NET-13).  Polled rather than signalled:
	 it runs once, at the end of a server's life, for a few seconds."
	| deadline |
	deadline := Time millisecondClockValue + (milliseconds max: 0).
	[self requestsInFlight > 0 and: [Time millisecondClockValue < deadline]]
		whileTrue: [(Delay forMilliseconds: 20) wait].
	^self requestsInFlight
]

{ #category : 'private' }
HttpServer >> acceptLoopOn: aListener [
	"The loop that accepts on aListener until it is closed, which accept
	 reports as NetError, or until it is not this server's listener any
	 more, and the handler around it: `{loop. handler}', for
	 acceptProcessOn: and acceptOn: to run as `loop on: Error do:
	 handler'.

	 ONE FAILED ACCEPT IS NOT THE END OF THE LOOP, and it used to be.  The
	 whole loop sat inside `on: NetError do: [:e | running := false]', so
	 the FIRST accept that answered an error ended the server's ability to
	 accept anything ever again -- silently, with the listen socket still
	 open, so a client's connect was accepted by the kernel's backlog and
	 then hung for ever rather than being refused, and the process went on
	 looking alive.  Bugs4 NET-1 held 1,024 idle connections, which is
	 exactly the VM's socket table (NET_MAX_SOCKETS), and every request
	 after that timed out -- including every request made after all 1,024
	 had been closed again.  A transient EMFILE from the operating system
	 did the same thing for the same reason, and the descriptor leak in
	 TonelSource>>stampFrom: (NET-2) reached it on ordinary traffic with no
	 attacker at all.

	 So a per-accept failure is one connection lost and a line in the log,
	 and the loop ends only when the listener is really gone -- which is
	 how stop stops it: close wakes this process, and acceptFailed: sees
	 the closed listener and lets the loop end.

	 NOR IS ANY OTHER ERROR IN A PASS (Bugs10 SIDE-15).  Only NetError was
	 caught, and only around the accept, so any other Error raised in a
	 pass ended the loop the same way, the listener open and running true
	 -- isRunning said yes, the kernel's backlog took every connection, and
	 nothing ever read one.  The VM raises OutOfMemory and RecursionDepth-
	 Exceeded at any send, and a pass makes a Socket and its Semaphores in
	 accept, and in serve: an HttpConnection, a process and the blocks they
	 run: an OutOfMemory told there, beside requests that had filled the
	 table, was a server that never answered again.  A pass is now
	 protected as a whole, and an Error raised in it is what a failed accept
	 is: one connection lost -- serve: has closed its socket and given its
	 place back on the way out (Bugs10 SIDE-8), and an accepted connection
	 its Socket did not get was closed by accept (Bugs10 SIDE-14) -- a
	 line in the log and the back-off, at the top of the next pass, inside
	 its protection, so that an error in the logging or the wait is one
	 more of the same; the wait comes before the line, so that a line
	 that cannot be written -- every time, as a name that is not a String
	 makes it -- is a pass a second and not a worker spinning.  The loop's
	 own send is covered too: an error raised at the protection of a pass
	 -- the activation of on:do:, the one send this frame makes for a
	 pass, its blocks being made once, before the loop -- is caught by the
	 handler around the whole loop, which pauses ten milliseconds, so that
	 a failure that recurs is not a worker spinning, and runs the loop
	 again, the failure to be logged first.  And what this method makes
	 before that handler is in place, a Delay and the blocks, is made by
	 the process that asks for the loop and not by the loop's own (Bugs10
	 SIDE-30): this answers the loop and its handler, `{loop. handler}',
	 and acceptProcessOn: makes a process whose first frame is `loop on:
	 Error do: handler', or acceptOn: runs that where it is sent.  It was
	 all made in the accept process, the process's first allocations as
	 the server started, where an error was the process's own, unhandled,
	 and ended it with the server running and nothing accepting.
	 The loop still ends only as it always did: a listener gone, or a
	 server stopped or started again.  What is lost is what HttpConnection
	 loses to such an error, which is also a line in the log (`connection:
	 ...'): the connection, never the server.

	 THE BACK-OFF is what makes retrying safe.  An accept that fails
	 because there is no room for another socket fails again at once, so a
	 bare retry would be a worker spinning at 100% writing a log line per
	 pass -- a denial of service answering a denial of service.  It doubles
	 from 10 ms to a second and is forgotten the moment an accept
	 succeeds, so a server whose table has filled starts serving again
	 within a second of a connection closing and costs nothing while it
	 waits.  A pass that fails backs off the same way and is forgotten
	 when a connection has been served, so that a table full of other
	 requests' objects has time to empty and an error that every
	 connection meets is a line a second, not a line a connection.

	 AND AN ACCEPTED SOCKET IS CLOSED IF ITS PASS IS CUT SHORT BEFORE
	 serve: HAS IT (Bugs10 SIDE-27).  accept answered the Socket into the
	 pass, and between that and the ifCurtailed: inside serve: that closes
	 it are sends -- `socket isNil', the activation of serve:, the two
	 blocks serve: makes and its ifCurtailed: -- at which the VM raises
	 OutOfMemory: raised there, the pass's protection took the error and
	 the next pass the variable, and the connection stayed open in the VM,
	 known to nothing, its client waiting for an answer that never came --
	 one to four sockets of twenty trials of SIDE-15's sweep, and all five
	 of five connections accepted by a server whose serve: was told
	 OutOfMemory as it was entered.  The pass
	 now accepts inside an ifCurtailed: that closes what it holds, and
	 hands it on with nothing between that can be refused: `==' is not a
	 send.  Once serve: has entered its own protection it closes the
	 socket itself on the way out, and a second close is nothing; once it
	 has handed the socket to the connection's process it returns with
	 nothing more that can fail, and the variable is cleared before
	 anything else is done.

	 The socket still reaches its process as serve:'s ARGUMENT and not as
	 this loop's temporary -- see the class comment; whileTrue: is inlined,
	 so `socket' below is one variable for every iteration and would be the
	 next connection by the time a forked process read it.

	 THE LISTENER IS THIS LOOP'S OWN, an argument, and not the instance
	 variable read again at each pass (Bugs08 NET-14).  A server saved
	 running comes back with its listener closed under the old loop, and
	 start makes a new one before that loop has woken; read from the
	 variable, the woken loop found the NEW listener open, logged its own
	 listener's end as one failed accept, and went on accepting on the
	 new one beside the new loop -- two readers on one socket, which
	 Socket's class comment rules out.  Bound to its own, it sees its
	 listener gone and ends, and the server's running is left to whoever
	 owns the listener now."
	| backoff socket failure pass caught pause |
	backoff := 0.
	failure := nil.
	pause := Delay forMilliseconds: 10.
	pass := [
		failure isNil ifFalse: [ | lost |
			lost := failure.
			failure := nil.
			backoff := backoff = 0 ifTrue: [10] ifFalse: [(backoff * 2) min: 1000].
			(running and: [listener == aListener]) ifTrue: [
				(Delay forMilliseconds: backoff) wait].
			self passFailed: lost on: aListener].
		(running and: [listener == aListener]) ifTrue: [
			socket := nil.
			[socket := [aListener accept]
				on: NetError
				do: [:e | self acceptFailed: e on: aListener. nil].
			 socket == nil
				ifTrue: [
					(running and: [listener == aListener]) ifTrue: [
						backoff := backoff = 0 ifTrue: [10] ifFalse: [(backoff * 2) min: 1000].
						(Delay forMilliseconds: backoff) wait]]
				ifFalse: [
					self serve: socket.
					socket := nil.
					backoff := 0]]
				ifCurtailed: [socket == nil ifFalse: [socket close]]].
		nil].
	caught := [:e | e].
	^Array
		with: [[running and: [listener == aListener]] whileTrue: [
			failure := pass on: Error do: caught]]
		with: [:e | failure := e. pause wait. e retry]
]

{ #category : 'private' }
HttpServer >> acceptOn: aListener [
	"Accept on aListener in the active process until it is closed or is
	 not this server's listener any more.  The loop is acceptLoopOn:'s,
	 where the comment says what it does; a server's own accept process
	 runs the same loop from a frame acceptProcessOn: builds for it."
	| loop |
	loop := self acceptLoopOn: aListener.
	^(loop at: 1) on: Error do: (loop at: 2)
]

{ #category : 'private' }
HttpServer >> acceptProcessOn: aListener [
	"The process that accepts on aListener, made and not resumed: its
	 first frame an activation of on:do: whose receiver is the loop
	 acceptLoopOn: makes and whose handler is the loop's own, built here
	 by BlockClosure>>newProcessInside:withArguments:, so that nothing the
	 process does is outside that handler, and everything it needs is
	 made here, where an error is the caller's (Bugs10 SIDE-30; see
	 start)."
	| loop |
	loop := self acceptLoopOn: aListener.
	^(loop at: 1)
		newProcessInside: #on:do:
		withArguments: (Array with: Error with: (loop at: 2))
]

{ #category : 'private' }
HttpServer >> passFailed: anError on: aListener [
	"A pass of the loop accepting on aListener that an Error other than a
	 failed accept's ended: one connection lost, worth a line in the log
	 while the server is still this listener's (Bugs10 SIDE-15).  See
	 acceptOn:."
	(running and: [listener == aListener]) ifFalse: [^self].
	self log: 'accept loop: ', anError class name, ': ',
		(anError messageText ifNil: ['no reason given'])
]

{ #category : 'private' }
HttpServer >> acceptFailed: anError [
	"One accept that did not answer a socket.  A listener that is gone ends
	 the loop -- that is stop, and the NetError is how close tells this
	 process about it.  Anything else is the network refusing one
	 connection: the peer reset it before it was accepted, or there is no
	 room for another socket right now, neither of which says anything
	 about the next one."
	^self acceptFailed: anError on: listener
]

{ #category : 'private' }
HttpServer >> acceptFailed: anError on: aListener [
	"As acceptFailed:, for the loop accepting on aListener.  A listener
	 that is gone ends the server only while it is still the server's:
	 one that start has replaced ends its own loop and nothing else (Bugs08
	 NET-14)."
	(aListener isNil or: [aListener isOpen not]) ifTrue: [
		listener == aListener ifTrue: [running := false].
		^self].
	(running not or: [listener ~~ aListener]) ifTrue: [^self].
	self log: 'accept failed: ', (anError messageText ifNil: ['no reason given'])
]

{ #category : 'private' }
HttpServer >> serve: aSocket [
	"One connection, in a process of its own.  The socket is this method's
	 argument and therefore this activation's -- see the class comment.

	 Over maxConnections, or over the process's descriptors, it is
	 answered 503 and closed here, before a process is forked for it: the
	 reply is a few dozen bytes into a socket nothing has been written to,
	 so it does not wait, and the write timeout is there in case it would.

	 The place counted is given back on every way out (Bugs10 SIDE-8).
	 It was counted first and the connection's process forked last, with
	 nothing between to give it back: an OutOfMemory or RecursionDepth-
	 Exceeded the VM raised in making the HttpConnection, at the
	 critical: that makes it known, or at the fork left the place taken
	 and the socket open for good -- under a ceiling of 2000, serve: at
	 the bottom of a recursion left the count raised at depths 1973 to
	 1975 -- and the connection's own process had the same window before
	 its ensure: (see HttpConnection>>serveRequests).  So the count is
	 raised inside the block whose ifCurtailed: gives it back, and the
	 process is made with its ensure: already there, by newProcessEnsuring:,
	 here; from the moment it is resumed, closeOut is its business and
	 not this method's.  Until then the unwind block gives back what was
	 taken -- through closeOut once there is a connection, which also
	 takes it out of live -- and closes the socket.  admitted is true
	 only once the count is raised: the stores between the raise and the
	 assignment are a block's return and critical:'s, which raise nothing."
	| admitted connection stopped handedOver |
	admitted := handedOver := false.
	["A connection the VM could accept only in its spare descriptor's
	  room is answered the same way: the process has no descriptor left
	  for the work, and the close gives the spare back (Bugs07 NET-3)."
	 admitted := aSocket isOverDescriptorLimit not and: [
		connectionsLock critical: [
			connections < maxConnections
				ifTrue: [connections := connections + 1. true]
				ifFalse: [false]]].
	 admitted
		ifFalse: [
			[[aSocket
				send: 'HTTP/1.1 503 Service Unavailable', self crlf,
					'Content-Length: 0', self crlf,
					'Connection: close', self crlf, self crlf
				timeout: 1000] ensure: [aSocket close]]
				on: Error do: [:e | nil]]
		ifTrue: [
			"Known to the server before its process starts, so that stop
			 can close it while it waits for its first request (Bugs07
			 NET-13).  One accepted as stop ran, too late for stop to see,
			 is closed here, so that it does not wait out a keep-alive for
			 a request it will not read; its process still runs, to give
			 its place back."
			connection := HttpConnection on: aSocket server: self.
			stopped := connectionsLock critical: [live add: connection. running not].
			stopped ifTrue: [connection closeSocket].
			([connection serveRequests] newProcessEnsuring: [connection closeOut]) resume.
			handedOver := true]]
		ifCurtailed: [
			handedOver ifFalse: [
				admitted ifTrue: [
					connection isNil
						ifTrue: [connectionsLock critical: [connections := connections - 1]]
						ifFalse: [connection closeOut]].
				[aSocket close] on: Error do: [:e | nil]]]
]

{ #category : 'private' }
HttpServer >> crlf [
	^String with: (Character value: 13) with: (Character value: 10)
]

{ #category : 'private' }
HttpServer >> connectionClosed: aConnection [
	connectionsLock critical: [
		connections := connections - 1.
		live remove: aConnection ifAbsent: [nil]]
]

{ #category : 'private' }
HttpServer >> requestBegun: aConnection [
	"A connection has the first byte of a request: mark it busy and count
	 it in flight, and answer true -- or answer false, marking nothing,
	 when the server has stopped, and the connection ends without reading
	 the request.  Under connectionsLock, which is what stop decides which
	 connections are idle under, so a connection is either busy before
	 stop looks, and finishes its request, or refused here after it
	 (Bugs07 NET-13)."
	^connectionsLock critical: [
		running
			ifTrue: [inFlight := inFlight + 1. aConnection markBusy. true]
			ifFalse: [false]]
]

{ #category : 'private' }
HttpServer >> requestRead: aConnection [
	"A connection has read its request: mark it handling, and answer true
	 -- or answer false when the server has stopped, and the request is
	 not to be handled.  Under connectionsLock, which is what stop decides
	 which connections to close under, so a request is either being
	 handled before stop looks, and is waited for, or is not handled at
	 all (Bugs08 NET-10)."
	^connectionsLock critical: [
		running
			ifTrue: [aConnection markHandling. true]
			ifFalse: [false]]
]

{ #category : 'private' }
HttpServer >> requestEnded [
	"A connection has answered its request and is idle again, or is closed."
	connectionsLock critical: [inFlight := inFlight - 1]
]

{ #category : 'handling' }
HttpServer >> handle: aRequest [
	"The response for aRequest: a browser's preflight answered here, else
	 the handler at its path, else the static files, else 404 -- and, for
	 a request from a page on this host at another port, the header that
	 lets the browser show the page the reply.  The class comment, ORIGINS."
	^[ | response |
	  aRequest isPreflight
		ifTrue: [self preflightFor: aRequest]
		ifFalse: [
			response := [self dispatch: aRequest]
				on: HttpError
				do: [:e | HttpResponse error: e status reason: e messageText].
			self allow: response for: aRequest]]
		on: Error
		do: [:e |
			"dispatch: already turns a handler's Error into a 500; this
			 catches the two places OUTSIDE it that put request data into a
			 response header -- allow: and preflightFor:, which echo the
			 Origin back.  A header value is refused rather than filtered
			 (Bugs3 B54, HttpResponse>>headerAt:put:), and a refusal here
			 would otherwise leave handle: by an Error the connection does
			 not catch, which is a closed socket and no reply at all."
			e class == HttpError ifTrue: [e pass].
			self log: aRequest printString, ': ', e class name, ': ', e messageText.
			HttpResponse error: 500 reason: 'internal server error']
]

{ #category : 'origins' }
HttpServer >> allowsOrigin: aRequest [
	"Whether the request's Origin is this host on any port: the same host
	 as the Host header's, port aside, case aside."
	| origin host |
	origin := aRequest origin.
	origin isNil ifTrue: [^false].
	host := aRequest hostName.
	(host isNil or: [host isEmpty]) ifTrue: [^false].
	^(HttpCodec hostOf: origin) = host
]

{ #category : 'origins' }
HttpServer >> allow: aResponse for: aRequest [
	"The response, carrying the origin's permission when it has one."
	(self allowsOrigin: aRequest) ifTrue: [
		aResponse headerAt: 'Access-Control-Allow-Origin' put: aRequest origin.
		self varyByOrigin: aResponse].
	^aResponse
]

{ #category : 'origins' }
HttpServer >> varyByOrigin: aResponse [
	"Say in the response's Vary that it depends on the Origin, keeping
	 whatever the handler said it depends on as well.

	 ADDED TO, NOT REPLACED (Bugs08 NET-23).  Vary is a list of the request
	 fields that chose the response (RFC 9110 section 12.5.5), and this
	 put `Origin' in place of the handler's own: a response that varied on
	 Accept-Encoding no longer said so whenever the request came from a
	 page on this host at another port, and a cache that saw `Vary:
	 Origin' alone could hand the stored variant to any request with that
	 Origin, whatever its encoding.  A list that names Origin already, in
	 any case, or is `*' -- varies on everything -- is left as it is."
	| vary |
	vary := aResponse headerAt: 'Vary'.
	(vary isNil or: [vary trimmed isEmpty]) ifTrue: [
		aResponse headerAt: 'Vary' put: 'Origin'.
		^aResponse].
	((vary substrings: ',') anySatisfy: [:each | | name |
		name := each trimmed asLowercase.
		name = '*' or: [name = 'origin']]) ifTrue: [^aResponse].
	aResponse headerAt: 'Vary' put: vary, ', Origin'.
	^aResponse
]

{ #category : 'origins' }
HttpServer >> preflightFor: aRequest [
	"The answer to a browser asking whether it may send a request from
	 another origin: yes, for this host on any port, with what it may
	 send; 403 for any other host.  No handler sees a preflight."
	| response requested |
	(self allowsOrigin: aRequest)
		ifFalse: [^HttpResponse error: 403 reason: 'origin not allowed: ', aRequest origin].
	requested := aRequest headerAt: 'access-control-request-headers'.
	response := HttpResponse status: 204.
	response headerAt: 'Access-Control-Allow-Origin' put: aRequest origin.
	self varyByOrigin: response.
	response
		headerAt: 'Access-Control-Allow-Methods' put: 'POST, GET, OPTIONS';
		headerAt: 'Access-Control-Allow-Headers' put: (requested isNil ifTrue: ['Content-Type'] ifFalse: [requested]);
		headerAt: 'Access-Control-Max-Age' put: '86400'.
	^response
]

{ #category : 'handling' }
HttpServer >> dispatch: aRequest [
	"The response from the handler at the request's path, else the static
	 files, else 404.  A handler's own Error is a 500 here; an HttpError
	 it raised keeps its status."
	| handler |
	handler := handlersLock critical: [handlers at: aRequest path ifAbsent: [nil]].
	handler isNil ifTrue: [
		staticHandler isNil ifTrue: [^HttpResponse notFound: 'not found: ', aRequest path].
		handler := staticHandler].
	"WHAT THE HANDLER ANSWERS IS AN HttpResponse, or that is the handler's
	 fault, a 500 like any other (Bugs10 NET-8).  The value was passed on
	 as it came, and a handler written `[:request | 'hello']' -- the
	 natural first mistake, HttpResponse text: being one word away -- or
	 one whose last statement answered nil raised nothing of its own;
	 the first message HttpConnection sent the value as a response was
	 not understood outside this net, and the client got a closed
	 connection and no reply, with the log blaming `connection:'.  So
	 the value is asked about here, inside the protected block, where the
	 refusal is the 500 HttpConnection's class comment promises and the
	 log line names the request."
	^[ | response |
	  response := (handler respondsTo: #handle:)
		ifTrue: [handler handle: aRequest]
		ifFalse: [handler value: aRequest].
	  (response isKindOf: HttpResponse) ifFalse: [
		self error: 'the handler at ', aRequest path, ' answered ',
			response printString, ' and not an HttpResponse'].
	  response]
		on: Error
		do: [:e |
			e class == HttpError ifTrue: [e pass].
			self log: aRequest printString, ': ', e class name, ': ', e messageText.
			HttpResponse error: 500 reason: 'internal server error']
]

{ #category : 'logging' }
HttpServer >> log: aString [
	"To standard error: a server run has no Transcript window.  Escaped,
	 because the line quotes the request and its error, which are the
	 client's: see HttpCodec class>>printableForLog: (Bugs5 NET-13)."
	self reportOnStandardError: (HttpCodec printableForLog: name, ': ', aString)
]
