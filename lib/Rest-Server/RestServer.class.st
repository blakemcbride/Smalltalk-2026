"
A Kiss-style JSON-RPC server: an HttpServer with the /rest dispatcher on it,
the services under a back-end directory, the front end under a document
root, a session cache, and a pool of database connections.

    RestServer new
        port: 8080;
        backendDirectory: 'backend';
        documentRoot: 'frontend';
        database: 'DSN=shop;UID=app;PWD=secret';
        start

or, for a server image,

    ./st2026 -bootstrap -profile profiles/st2026.profile -startup 'RestServer serve' -o server.im
    ./st2026 -serve server.im -workers 8 server.json

where server.json holds the same settings by name:

    { ""port"": 8080, ""backendDirectory"": ""backend"", ""documentRoot"": ""frontend"",
      ""database"": ""DSN=shop;UID=app;PWD=secret"", ""requireAuthentication"": true,
      ""userInactiveSeconds"": 3600, ""maxSessions"": 10000,
      ""connectionPoolSize"": 12,
      ""allowWithoutAuthentication"": [ ""services.Catalog:list"" ] }

WHAT IS SHARED, AND HOW.  Kiss's MainServlet keeps all of this in static
fields, some of them plain HashSets read by every request; here each is an
object with a lock, or immutable after start: the environment and the
allowed-without-login set take a Mutex on every access, the user cache and
the loader have their own, and the pool is a SharedQueue.  bootId is written
once at start and read for ever after.

Authentication is required when the configuration says so, and otherwise
when there is a database -- Kiss's rule.  The application's Login class does
the actual checking; see RestDispatcher.

STARTUP.  If <backendDirectory>/Init.class.st exists, it is the application's
startup -- Kiss's KissInit.groovy -- and start sends it two messages on the
way up:

    Init class >> init: aRestServer
        before anything is opened: the place to register a logout handler,
        read the environment, allow a method without authentication
    Init class >> init2: aDbConnectionOrNil
        once the pool is open and before the listener is, with a connection
        of its own in a transaction that is committed when the method
        returns and rolled back when it raises; nil when there is no
        database, as Kiss passes null

Either raising stops the start: the pool is closed again, nothing listens,
and the error reaches whoever sent start.  An application that could not
initialise must not be taking requests.  Without the file nothing happens,
and a class that defines only one of the two is sent only that one.
"
Class {
	#name : 'RestServer',
	#superclass : 'Object',
	#instVars : [ 'port', 'bindAddress', 'backendDirectory', 'documentRoot', 'connectionString', 'requireAuthentication', 'userInactiveSeconds', 'maxSessions', 'keepAliveSeconds', 'maxRequestBytes', 'maxJsonBytes', 'poolSize', 'environment', 'environmentLock', 'allowed', 'allowedLock', 'bootId', 'httpServer', 'loader', 'userCache', 'pool', 'name', 'requestSeconds', 'writeSeconds', 'maxConnections' ],
	#category : 'Rest-Server'
}

{ #category : 'serving' }
RestServer class >> serve [
	"What a server image's startup runs: build a server from the file named
	 by the first command-line argument -- server.json by default -- start
	 it, and stay up until the operating system asks the image to stop."
	| path server left |
	path := Smalltalk arguments isEmpty ifTrue: ['server.json'] ifFalse: [Smalltalk arguments first].
	"A start that fails -- no configuration, a database that cannot be
	 reached, the application's Init raising -- is logged and ends the
	 startup process, which -serve reports as `the image stopped on its
	 own' with exit code 1.  Handled here on purpose: an Error nobody
	 handles in a headless image is printed and resumed, and a server
	 that could not initialise would go on to listen."
	server := [self fromConfigFile: path]
		on: Error
		do: [:e | RestLog error: 'cannot read ', path, ': ', e messageText. ^self].
	[server start]
		on: Error
		do: [:e | RestLog error: 'cannot start: ', e messageText. ^self].
	"Asking is what makes a signal a request rather than a stop of the pool
	 (Socket class>>stopRequested), and the requests in flight are then
	 given the grace the VM gives this image, less a second to quit in.
	 Until Bugs07 NET-5 the signal stopped every worker at its next
	 bytecode and nothing below this loop ever ran: each request in flight
	 had its connection closed with no reply."
	[Socket stopRequested] whileFalse: [(Delay forMilliseconds: 250) wait].
	RestLog info: 'stopping as asked'.
	left := server stopWaitingAtMost: Socket stopGraceMilliseconds - 1000.
	left > 0 ifTrue: [
		RestLog warn: left printString, ' request(s) still in flight at the end of the grace; quitting without them'].
	Smalltalk quitPrimitive
]

{ #category : 'serving' }
RestServer class >> fromConfigFile: aPath [
	"A server configured from a JSON file."
	| dir name stream text |
	dir := FileDirectory directoryFromName: aPath setFileName: [:n | name := n].
	(dir includesKey: name) ifFalse: [RestError new signal: 'no configuration file: ', aPath].
	stream := (dir findKey: name) asFileStream.
	text := [stream contentsOfEntireFile] ensure: [stream close].
	^self fromConfig: (JSONObject fromString: text)
]

{ #category : 'serving' }
RestServer class >> fromConfig: aJsonObject [
	"A server configured from a JSONObject; see the class comment for the
	 names.  Every name goes into the environment as well, so a service can
	 read its own settings from the same file."
	| server |
	server := self new.
	(aJsonObject at: 'port') notNil ifTrue: [server port: (aJsonObject integerAt: 'port')].
	(aJsonObject at: 'bindAddress') notNil ifTrue: [server bindAddress: (aJsonObject stringAt: 'bindAddress')].
	(aJsonObject at: 'backendDirectory') notNil ifTrue: [server backendDirectory: (aJsonObject stringAt: 'backendDirectory')].
	(aJsonObject at: 'documentRoot') notNil ifTrue: [server documentRoot: (aJsonObject stringAt: 'documentRoot')].
	(aJsonObject at: 'database') notNil ifTrue: [server database: (aJsonObject stringAt: 'database')].
	(aJsonObject at: 'requireAuthentication') notNil ifTrue: [server requireAuthentication: (aJsonObject booleanAt: 'requireAuthentication')].
	(aJsonObject at: 'userInactiveSeconds') notNil ifTrue: [server userInactiveSeconds: (aJsonObject integerAt: 'userInactiveSeconds')].
	(aJsonObject at: 'maxSessions') notNil ifTrue: [server maxSessions: (aJsonObject integerAt: 'maxSessions')].
	(aJsonObject at: 'keepAliveSeconds') notNil ifTrue: [server keepAliveSeconds: (aJsonObject numberAt: 'keepAliveSeconds')].
	(aJsonObject at: 'maxRequestBytes') notNil ifTrue: [server maxRequestBytes: (aJsonObject integerAt: 'maxRequestBytes')].
	(aJsonObject at: 'maxJsonBytes') notNil ifTrue: [server maxJsonBytes: (aJsonObject integerAt: 'maxJsonBytes')].
	"The HttpServer's three limits (Bugs5 NET-1), settable from the file
	 since Bugs6 DOCS-13; left out, the HttpServer's defaults stand."
	(aJsonObject at: 'requestSeconds') notNil ifTrue: [server requestSeconds: (aJsonObject numberAt: 'requestSeconds')].
	(aJsonObject at: 'writeSeconds') notNil ifTrue: [server writeSeconds: (aJsonObject numberAt: 'writeSeconds')].
	(aJsonObject at: 'maxConnections') notNil ifTrue: [server maxConnections: (aJsonObject integerAt: 'maxConnections')].
	(aJsonObject at: 'connectionPoolSize') notNil ifTrue: [server connectionPoolSize: (aJsonObject integerAt: 'connectionPoolSize')].
	(aJsonObject at: 'allowWithoutAuthentication') notNil ifTrue: [
		(aJsonObject arrayAt: 'allowWithoutAuthentication') do: [:entry | | colon |
			colon := entry indexOf: $:.
			colon > 1 ifTrue: [
				server allowWithoutAuthentication: (entry copyFrom: 1 to: colon - 1)
					method: (entry copyFrom: colon + 1 to: entry size)]]].
	aJsonObject keysAndValuesDo: [:k :v | server environmentAt: k put: v].
	^server
]

{ #category : 'initialization' }
RestServer >> initialize [
	port := 8080.
	backendDirectory := 'backend'.
	requireAuthentication := nil.
	userInactiveSeconds := 3600.
	maxSessions := 10000.
	keepAliveSeconds := 15.
	maxRequestBytes := 64 * 1024 * 1024.
	poolSize := 8.
	environment := Dictionary new.
	environmentLock := Mutex new.
	allowed := Set new.
	allowedLock := Mutex new.
	bootId := RestUuid new.
	name := 'rest'
]

{ #category : 'configuration' }
RestServer >> port: anInteger [
	port := anInteger
]

{ #category : 'configuration' }
RestServer >> bindAddress: aStringOrNil [
	bindAddress := aStringOrNil
]

{ #category : 'configuration' }
RestServer >> backendDirectory: aPath [
	"Where the services are: _class `services.Adder' is
	 <backendDirectory>/services/Adder.class.st."
	backendDirectory := aPath
]

{ #category : 'configuration' }
RestServer >> documentRoot: aPathOrNil [
	"Where the front end's files are, served for every path but /rest."
	documentRoot := aPathOrNil
]

{ #category : 'configuration' }
RestServer >> database: aConnectionStringOrNil [
	"An ODBC connection string; every request gets a connection from a
	 pool opened on it, in a transaction of its own."
	connectionString := aConnectionStringOrNil
]

{ #category : 'configuration' }
RestServer >> requireAuthentication: aBoolean [
	requireAuthentication := aBoolean
]

{ #category : 'configuration' }
RestServer >> userInactiveSeconds: anInteger [
	userInactiveSeconds := anInteger
]

{ #category : 'configuration' }
RestServer >> maxSessions: anInteger [
	"How many logged-in sessions may be held at once.  Ten thousand unless
	 told otherwise; see RestUserCache, which refuses a login past it rather
	 than growing without a bound a stranger controls."
	maxSessions := anInteger
]

{ #category : 'configuration' }
RestServer >> requestSeconds: aNumber [
	"How long a request may take to arrive whole; the HttpServer's 120 by default."
	requestSeconds := aNumber
]

{ #category : 'accessing' }
RestServer >> writeSeconds: aNumber [
	"How long a client may take nothing of its reply; the HttpServer's 30 by default."
	writeSeconds := aNumber
]

{ #category : 'accessing' }
RestServer >> maxConnections: anInteger [
	"Connections open at once before the answer is 503; the HttpServer's 1,024 by default."
	maxConnections := anInteger
]

{ #category : 'accessing' }
RestServer >> keepAliveSeconds: aNumber [
	keepAliveSeconds := aNumber
]

{ #category : 'configuration' }
RestServer >> maxRequestBytes: anInteger [
	maxRequestBytes := anInteger
]

{ #category : 'configuration' }
RestServer >> maxJsonBytes: anInteger [
	"The most JSON one request to /rest may carry; see maxJsonBytes."
	maxJsonBytes := anInteger
]

{ #category : 'configuration' }
RestServer >> maxJsonBytes [
	"The most JSON one request to /rest may carry -- its body, or the text
	 fields of a multipart form -- before RestDispatcher refuses it with
	 413, unparsed.  8 MB unless set: the document is parsed before the
	 login is checked, and RestDispatcher>>jsonBytesIn: says what that
	 costs (Bugs08 NET-8).  A server made before the variable existed has
	 it nil, and gets the default as well."
	^maxJsonBytes ifNil: [self class defaultMaxJsonBytes]
]

{ #category : 'configuration' }
RestServer class >> defaultMaxJsonBytes [
	"8 MB: about a hundred seconds of a worker for a document of small
	 numbers, the worst JSON parse one request from anyone may cost; see
	 RestDispatcher>>jsonBytesIn:."
	^8 * 1024 * 1024
]

{ #category : 'configuration' }
RestServer >> connectionPoolSize: anInteger [
	poolSize := anInteger
]

{ #category : 'configuration' }
RestServer >> name: aString [
	name := aString
]

{ #category : 'configuration' }
RestServer >> allowWithoutAuthentication: aClassPath method: aMethodName [
	"Let this method be called with no login even when logins are required
	 -- a public catalogue, a sign-up form.  `services.Catalog' and
	 `services/Catalog' are one class here as they are to the loader, so
	 an exemption written either way applies to a request sent either
	 way; a class path the loader would refuse is never exempt."
	| key |
	key := self exemptionKeyFor: aClassPath method: aMethodName.
	key isNil ifTrue: [^self].
	allowedLock critical: [allowed add: key]
]

{ #category : 'private' }
RestServer >> exemptionKeyFor: aClassPath method: aMethodName [
	"What the exemption set is keyed by: the class path's words joined by
	 dots, a colon, the method -- or nil for a path that names no class.

	 BY THE WORDS AND NOT BY THE TEXT (Bugs08 NET-18).  The loader takes
	 a dot and a slash as one separator, and so the class comment and
	 doc/REST-SERVER.md write every exemption with dots, while the Kiss
	 front end sends every _class with slashes.  Compared as text, an
	 exemption configured as documented was never matched by a browser's
	 request: the public method meant to need no login answered `You have
	 been logged out' to a visitor who had never logged in."
	| segments out |
	(aMethodName isKindOf: String) ifFalse: [^nil].
	segments := RestServiceLoader segmentsOf: aClassPath.
	segments isNil ifTrue: [^nil].
	out := WriteStream on: (String new: 64).
	segments do: [:each | out nextPutAll: each] separatedBy: [out nextPut: $.].
	out nextPut: $:; nextPutAll: aMethodName.
	^out contents
]

{ #category : 'configuration' }
RestServer >> logoutHandler: aBlock [
	"Evaluated with the RestUserData of every user logged out or purged."
	self userCache logoutHandler: aBlock
]

{ #category : 'accessing' }
RestServer >> allowsWithoutAuthentication: aClassPath method: aMethodName [
	"Whether that method may be called with no login; either separator,
	 as allowWithoutAuthentication:method: says."
	| key |
	key := self exemptionKeyFor: aClassPath method: aMethodName.
	key isNil ifTrue: [^false].
	^allowedLock critical: [allowed includes: key]
]

{ #category : 'accessing' }
RestServer >> requiresAuthentication [
	"What the configuration said; with nothing said, whether there is a
	 database -- Kiss's rule."
	^requireAuthentication ifNil: [connectionString notNil]
]

{ #category : 'accessing' }
RestServer >> hasDatabase [
	^connectionString notNil
]

{ #category : 'accessing' }
RestServer >> bootId [
	^bootId
]

{ #category : 'accessing' }
RestServer >> port [
	^httpServer isNil ifTrue: [port] ifFalse: [httpServer port]
]

{ #category : 'accessing' }
RestServer >> backendDirectory [
	^backendDirectory
]

{ #category : 'accessing' }
RestServer >> userCache [
	^userCache ifNil: [userCache := RestUserCache new
		inactiveSeconds: userInactiveSeconds;
		maxUsers: maxSessions;
		yourself]
]

{ #category : 'accessing' }
RestServer >> loader [
	^loader ifNil: [loader := RestServiceLoader on: backendDirectory]
]

{ #category : 'accessing' }
RestServer >> httpServer [
	^httpServer
]

{ #category : 'accessing' }
RestServer >> isRunning [
	^httpServer notNil and: [httpServer isRunning]
]

{ #category : 'environment' }
RestServer >> environment [
	"A copy of the settings, as a Dictionary."
	^environmentLock critical: [environment copy]
]

{ #category : 'environment' }
RestServer >> environmentAt: aKey [
	^environmentLock critical: [environment at: aKey ifAbsent: [nil]]
]

{ #category : 'environment' }
RestServer >> environmentAt: aKey put: aValue [
	^environmentLock critical: [environment at: aKey put: aValue]
]

{ #category : 'login' }
RestServer >> loginClass [
	"The application's Login class, from <backendDirectory>/Login.class.st."
	^self loader classFor: 'Login'
]

{ #category : 'startup' }
RestServer >> initClass [
	"The application's Init class, from <backendDirectory>/Init.class.st,
	 or nil when there is no such file.  See the class comment, STARTUP."
	^self loader classFor: 'Init' ifAbsent: [nil]
]

{ #category : 'database' }
RestServer >> acquireConnection [
	"A connection from the pool, or a RestLogError: the server has not
	 started, or has stopped and closed its pool."
	pool isNil ifTrue: [^RestLogError new signal: 'the server is not running'].
	^pool acquire
]

{ #category : 'database' }
RestServer >> releaseConnection: aConnection [
	"Hand a connection back -- to a pool that takes it in, or closes it
	 when it is closed or did not lend it (RestConnectionPool's class
	 comment).  This never raises.  Every sender is an ensure: or the last
	 thing a request does with its database, after its transaction is
	 decided, and an error escaping from here once turned a request that
	 had committed into an HTTP 500 (Bugs07 NET-10); what goes wrong is a
	 line in the log and a closed connection instead."
	[pool isNil
		ifTrue: [aConnection close]
		ifFalse: [pool release: aConnection]]
		on: Error
		do: [:e |
			RestLog error: 'a database connection could not be handed back: ',
				e class name, ': ', (e messageText ifNil: ['']).
			[aConnection close] on: Error do: [:e2 | nil]]
]

{ #category : 'database' }
RestServer >> withConnectionDo: aBlock [
	"aBlock with a pooled connection, committed after it answers and rolled
	 back if it raises, and back in the pool either way; with nil when there
	 is no database.  What init2: runs inside.
	 Leased inside the block the ensure: protects, not before it (Bugs10
	 SIDE-5): leased first, an OutOfMemory or RecursionDepthExceeded the
	 VM raised at the closures or at the send of ensure: kept the
	 connection out of the pool for good, and once poolSize of them had
	 gone so, every request was refused after waiting waitSeconds for
	 one.  The unwind block gives back only a connection it was given."
	| db result committed |
	connectionString isNil ifTrue: [^aBlock value: nil].
	committed := false.
	^[db := self acquireConnection.
	  result := aBlock value: db.
	  db commit.
	  committed := true.
	  result]
		ensure: [db notNil ifTrue: [
			committed ifFalse: [[db rollback] on: Error do: [:e | nil]].
			self releaseConnection: db]]
]

{ #category : 'database' }
RestServer >> closePool [
	"Close the pool, and keep it: a request still in flight hands its
	 connection back to it and the closed pool closes it, and a request
	 after it is refused by it.  Setting pool to nil here is what made
	 both a MessageNotUnderstood (Bugs07 NET-10).  start makes a new one."
	pool notNil ifTrue: [pool closeAll]
]

{ #category : 'starting and stopping' }
RestServer >> start [
	"Open the database pool, then listen.  A database that cannot be
	 reached stops the start rather than the first request; so does the
	 application's Init class raising from init: or init2: (see the class
	 comment, STARTUP), and then the pool is closed again, because a start
	 that did not finish must leave nothing open.

	 NOTHING OPEN MEANS NOTHING, the listen included (Bugs08 NET-22).  Only
	 init2: was inside the cleanup, and the listen comes after it: a port
	 already in use -- an earlier server, another program, the ordinary
	 workspace retry -- raised to the caller with the whole pool open and
	 kept, stop answered at once because nothing was running, and the
	 next start made a new pool over the old one, whose connections were
	 then out of reach until the image exited.  So everything from the
	 pool's opening to the listen is one protected block, and leaving it
	 any way but the end closes the pool and forgets the HttpServer that
	 did not start.

	 And from before Init is read until stop, my back end's class names
	 are mine: while I run, another server's back end in this image cannot
	 read a file of its own over a class of mine, Login and Init included
	 (Bugs10 NET-6; see RestServiceLoader>>load:from:for:).  A start that
	 does not finish gives them up again -- claimed inside the block whose
	 ifCurtailed: gives them up, not before it (Bugs10 SIDE-5): claimed
	 first, an OutOfMemory or RecursionDepthExceeded the VM raised at the
	 closures or at the send of ifCurtailed: left them claimed by a server
	 that was not running, whose stop answers at once, and no other back
	 end could read a class of that name again.  stopServing gives up
	 nothing that was not claimed."
	| initClass |
	self isRunning ifTrue: [^self].
	self userCache; loader.
	[loader serve.
	 initClass := self initClass.
	(initClass notNil and: [initClass respondsTo: #init:])
		ifTrue: [initClass init: self].
	[connectionString notNil ifTrue: [
		pool := RestConnectionPool on: connectionString size: poolSize.
		pool open].
	 (initClass notNil and: [initClass respondsTo: #init2:])
		ifTrue: [self withConnectionDo: [:db | initClass init2: db]].
	 httpServer := HttpServer new
		port: port;
		bindAddress: bindAddress;
		documentRoot: documentRoot;
		keepAliveSeconds: keepAliveSeconds;
		maxRequestBytes: maxRequestBytes;
		name: name;
		yourself.
	 requestSeconds notNil ifTrue: [httpServer requestSeconds: requestSeconds].
	 writeSeconds notNil ifTrue: [httpServer writeSeconds: writeSeconds].
	 maxConnections notNil ifTrue: [httpServer maxConnections: maxConnections].
	 httpServer at: '/rest' put: (RestDispatcher on: self).
	 httpServer start]
		ifCurtailed: [
			self closePool.
			httpServer := nil]]
		ifCurtailed: [loader stopServing].
	userCache startPurging.
	RestLog info: name, ': serving ', backendDirectory, ' on port ', self port printString,
		(documentRoot isNil ifTrue: [''] ifFalse: [', files from ', documentRoot]),
		(connectionString isNil ifTrue: [', no database'] ifFalse: [', ', poolSize printString, ' database connections'])
]

{ #category : 'starting and stopping' }
RestServer >> stop [
	"Stop listening, let the requests in flight finish for up to ten
	 seconds, and close the pool; see stopWaitingAtMost:.

	 Before Bugs07 NET-10 this waited for nothing and closed the pool
	 under the requests it had just promised to let finish.  A service
	 that stops its own server waits here for itself, the whole ten
	 seconds: fork the stop, or send stopWaitingAtMost: 0."
	self stopWaitingAtMost: self class stopWaitMilliseconds
]

{ #category : 'starting and stopping' }
RestServer class >> stopWaitMilliseconds [
	"How long stop waits for the requests in flight.  Ten seconds: past
	 any ordinary request, short of what a person at a workspace waits
	 for a doit to come back."
	^10000
]

{ #category : 'starting and stopping' }
RestServer >> stopWaitingAtMost: milliseconds [
	"Stop listening, give the requests in flight up to milliseconds to
	 finish and be answered, and then stop the rest: the session purge,
	 and the database pool those requests were still using.  Answer how
	 many requests were still in flight when the wait ended -- 0 when every
	 one was answered.  What serve does when asked to stop (Bugs07 NET-5).

	 A request still running when the wait ends -- or every request in
	 flight, for a wait of 0 -- is not broken by the pool's closing: the
	 connection it holds is closed when it hands it back, after its
	 transaction is decided, and its reply is the one it made; one that
	 asks for a connection after the close is refused with `the server
	 has stopped', and its service does not run (Bugs07 NET-10).

	 My back end's class names are given up last, once the wait is over,
	 so that another server's back end does not read its file over a
	 class a request of mine is still running in (Bugs10 NET-6).

	 And what start claimed is given up whether or not I am listening
	 (Bugs11 NET-2).  This answered 0 at its first line when isRunning was
	 false, and a server saved running is not running in the image that
	 resumes it -- its listener is closed there, so that start listens
	 again (Bugs08 NET-14) -- while its claim on its back end's class
	 names, its session purge and its pool came through the save: stop
	 let none of them go, and every other back end in that image was
	 refused its own Login and Init with a sentence naming this server as
	 running, for the life of the image, unless this one was started
	 again only to be stopped.  Only the listener and the wait need a
	 server that is listening; the purge, the pool and the claim are each
	 let go of when there is something to let go of and left alone when
	 there is not, so a stop of a server never started, or stopped twice,
	 is still nothing."
	| left |
	left := 0.
	self isRunning ifTrue: [
		httpServer stop.
		left := httpServer waitForRequestsAtMost: milliseconds].
	userCache isNil ifFalse: [userCache stopPurging].
	self closePool.
	loader isNil ifFalse: [loader stopServing].
	^left
]
