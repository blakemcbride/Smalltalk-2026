"
The /rest handler: Kiss's protocol, request in and reply out.

THE WIRE, unchanged from Kiss so that its front end -- Server.js -- works as
it is.  A request is a POST to /rest carrying a JSON document with three names
of the framework's and the rest the service's:

    _class    the service, as `services.Adder'
    _method   the method
    _uuid     the session, from a Login

or a multipart form with the same names as fields and files as _file-0,
_file-1... -- how a browser sends an upload.  The reply is always HTTP 200 and
always JSON, and its own names are

    _Success        true or false
    _ErrorCode      0; 2 for `log in first'; -1 or the service's own otherwise
    _ErrorMessage   when _Success is false
    _BootId         a uuid made when the server started, so a front end can
                    tell that the server it is talking to has restarted

with the service's own names beside them.  A service that asked for a binary
reply gets application/octet-stream: the JSON, one byte 3, and the bytes.

THREE METHODS ARE THE FRAMEWORK'S, on the empty class: LoginRequired answers
whether this server wants a login; Login takes username and password and
answers uuid; Logout ends the session.  Login and the periodic check that a
session is still good are the application's, in backend/Login.class.st:

    Login class >> login: username password: password outjson: out request: r
        ''answer a RestUserData from request server userCache newUser:..., or nil''
    Login class >> checkLogin: aRestUserData request: r
        ''answer whether the user is still allowed in''

ONE TRANSACTION PER REQUEST.  A connection is taken from the pool before the
service runs and committed after it returns; anything the service raises
rolls it back.  A service may closeConnection: itself, and then nothing more
is done to it.  The login check, when it is due, is a transaction of its own
on a connection of its own (withConnection:do:), committed before the
service's connection is taken, so a service begins holding no lock.  On
SQLite, which locks the whole file, a read left over from the check would be
a lock the service's first write had to upgrade, and two requests upgrading
at once wait on each other until the driver's busy timeout (Bugs08 NET-15,
where the demo's own read-then-write services did exactly that).

ONE REQUEST AT A TIME PER SESSION.  Requests run on whichever workers are
idle, so two carrying one _uuid ran at once and raced whatever the
application kept in the session; forSession:do: holds that session's lock
for the whole request, the login check included.  Requests with no session,
and requests of different sessions, are as parallel as they ever were.

THE REPLY IS ALWAYS WRITABLE.  Some values fail only when the reply is
encoded -- a NaN, a structure containing itself -- and that failure happens
inside the trap that is meant to turn a failure into an error envelope, so
the envelope failed too and the client got HTTP 500 instead of JSON.  Both
success: and failure: encode inside a handler now and fall back to an
envelope holding nothing but the framework's four names.

WHAT IS LOGGED.  A RestUserError is the user's news and is not logged; a
RestLogError is a line; a RestServerError and every other Error is a line
naming the class, the method and the fault.  Nothing about a fault reaches
the client but the message.

Kiss's ProcessServlet has four faults this does not repeat: a request
without _class hung the client for ever (here it is an error reply); a
method registered as allowed without authentication could never match
(here the name is matched as it was registered); a call that failed the
login check when no login was required ran the service anyway (here it
runs, on purpose, without a user); and checkLogin was asked again only
after two IDLE minutes, so a busy session was never re-checked (here it
is two minutes after the last answer; see checkLogin:request:).
"
Class {
	#name : 'RestDispatcher',
	#superclass : 'Object',
	#instVars : [ 'server' ],
	#category : 'Rest-Server'
}

{ #category : 'instance creation' }
RestDispatcher class >> on: aRestServer [
	^self new setServer: aRestServer
]

{ #category : 'private' }
RestDispatcher >> setServer: aRestServer [
	server := aRestServer
]

{ #category : 'handling' }
RestDispatcher >> handle: anHttpRequest [
	"The HttpResponse for one request.  Every failure is a JSON reply."
	| injson outjson |
	anHttpRequest method = 'POST'
		ifFalse: [
			"With the Allow RFC 9110 section 15.5.6 requires of a 405
			 (Bugs08 NET-12)."
			^(HttpResponse error: 405 reason: 'POST to /rest')
				headerAt: 'Allow' put: 'POST';
				yourself].
	(self jsonBytesIn: anHttpRequest) > self maxJsonBytes
		ifTrue: [^HttpResponse error: 413
			reason: 'the JSON document is larger than ', self maxJsonBytes printString, ' bytes'].
	outjson := JSONObject new.
	injson := [self injsonFrom: anHttpRequest]
		on: JSONError
		do: [:e | ^self failure: 'Invalid JSON format' code: -1 in: outjson].
	^self dispatch: injson into: outjson from: anHttpRequest
]

{ #category : 'private - envelope' }
RestDispatcher >> maxJsonBytes [
	"The server's maxJsonBytes; the default when there is no server, as for
	 a dispatcher made with new and handed a request directly."
	^server isNil
		ifTrue: [RestServer defaultMaxJsonBytes]
		ifFalse: [server maxJsonBytes]
]

{ #category : 'private - envelope' }
RestDispatcher >> jsonBytesIn: anHttpRequest [
	"How much of anHttpRequest injsonFrom: is going to read as JSON: the
	 whole body, or every field of a multipart form -- the parts that are
	 not files.  handle: refuses the request with 413 when this is over the
	 server's maxJsonBytes.

	 A SMALLER LIMIT THAN THE BODY'S, AND BEFORE THE PARSE (Bugs08 NET-8).
	 The document is parsed before anyone is authenticated -- the session
	 token is inside it -- and the only bound on it was maxRequestBytes,
	 64 MB, which is sized for uploads.  An ordinary document is cheap to
	 hold and dear to parse: an array of small integers is read at about
	 80 KB a second even with JSONParser's fast path for them, so 64 MB of
	 `7,' was thirteen minutes of a worker, from anyone, and a handful of
	 such requests held every worker.  maxJsonBytes, 8 MB unless the
	 configuration says otherwise, makes the worst of one request about a
	 hundred seconds and refuses the rest before a character is parsed.
	 Files are not counted: they are copied, never parsed, and are what
	 the larger limit is for.  A form's text fields are all counted, the
	 ones decodeFormValue:named:work: leaves as Strings with the rest,
	 since no form a front end sends has megabytes of them."
	| bytes |
	anHttpRequest isMultipart ifFalse: [^anHttpRequest body size].
	bytes := 0.
	anHttpRequest parts do: [:part |
		part isFile ifFalse: [bytes := bytes + part body size]].
	^bytes
]

{ #category : 'private - envelope' }
RestDispatcher >> injsonFrom: anHttpRequest [
	"The request document: the JSON body, or the fields of a multipart form
	 decoded the way Kiss's Server.js encodes them -- strings prefixed with
	 S, and the rest as true, false, null or a number.

	 Either way the whole body is read before dispatch: looks at _uuid,
	 because the token is inside the document, so the cost of reading it
	 is paid for anyone.  The JSON road is bounded by the parser's caps
	 (Bugs3 B53); the multipart road is bounded in HttpRequest>>parseParts,
	 where the boundary is capped at RFC 2046's seventy characters and the
	 search for it is linear, since it once cost the body times the
	 boundary and a 300 KB form held a worker for minutes (Bugs6 NET-1)."
	| injson work |
	anHttpRequest isMultipart ifFalse: [
		^anHttpRequest body isEmpty
			ifTrue: [JSONObject new]
			ifFalse: [JSONObject fromString: anHttpRequest body]].
	injson := JSONObject new.
	"ONE ALLOWANCE OF NUMBER ARITHMETIC FOR THE WHOLE FORM, carried from
	 field to field (Bugs07 NET-1).  JSONParser bounds the large-integer
	 arithmetic a document's numbers may ask for -- see its class comment
	 -- and every field here is a document of its own to it: a form of a
	 thousand fields, each `[1e400,1e400,...]', would get a thousand
	 allowances, which is the attack the allowance is there to stop, sent
	 with another Content-Type."
	work := Array with: JSONParser new maxNumberWork.
	anHttpRequest formParameters keysAndValuesDo: [:name :value |
		self checkUtf8: name.
		self checkUtf8: value.
		injson at: name put: (self decodeFormValue: value named: name work: work)].
	^injson
]

{ #category : 'private - envelope' }
RestDispatcher >> checkUtf8: aString [
	"A form field's name or value, refused unless it is UTF-8 -- the rule
	 JSONParser holds a JSON body to, for the field that arrives by the
	 other road (Bugs07 NET-4).  A service stores what it was sent and
	 answers it later, often to somebody else, and the writer refuses
	 bytes that are not UTF-8: taken here, one such field made every later
	 reply that held it `The reply could not be written as JSON.'  The
	 refusal is a JSONError, which handle: answers as the JSON body's is."

	| at |
	at := JSONWriter firstNonUtf8In: aString.
	at = 0 ifTrue: [^self].
	JSONError signal: 'the byte ', ((aString at: at) asInteger printString: 16),
		' at position ', at printString,
		' of a form field is not UTF-8, which is the only encoding JSON has'
]

{ #category : 'private - envelope' }
RestDispatcher >> decodeFormValue: aString named: aName [
	"One field read on its own, with an allowance of its own; see
	 decodeFormValue:named:work:."
	^self decodeFormValue: aString named: aName work: (Array with: JSONParser new maxNumberWork)
]

{ #category : 'private - envelope' }
RestDispatcher >> decodeFormValue: aString named: aName work: anArray [
	"A field of a form as the value it encodes.  anArray holds what the
	 form has left of JSONParser's allowance of number arithmetic, and is
	 given back what this field leaves of it; see injsonFrom:."
	(aName isEmpty not and: [aName first = $_]) ifTrue: [^aString].
	aString isEmpty ifTrue: [^aString].
	aString first = $S ifTrue: [^aString copyFrom: 2 to: aString size].
	aString = 'true' ifTrue: [^true].
	aString = 'false' ifTrue: [^false].
	aString = 'null' ifTrue: [^nil].
	(aString first = ${ or: [aString first = $[])
		ifTrue: [^self parse: (JSONParser on: aString) or: aString work: anArray].
	^self numberFrom: aString work: anArray
]

{ #category : 'private - envelope' }
RestDispatcher >> parse: aParser or: aString work: anArray [
	"What aParser reads, or aString when it refuses, with the allowance in
	 anArray handed in and what is left of it taken back -- refused or not,
	 since what a refused parse spent was spent."
	aParser maxNumberWork: (anArray at: 1).
	^[[aParser parse] on: JSONError do: [:e | e return: aString]]
		ensure: [anArray at: 1 put: aParser maxNumberWork]
]

{ #category : 'private - envelope' }
RestDispatcher >> numberFrom: aString work: anArray [
	"aString read as a number, when reading it is work this server is
	 willing to do; aString itself when it is not.

	 BOUNDED, AND BEFORE ANY AUTHENTICATION HAPPENS.  Bugs3 B53 capped the
	 JSON parser's numbers because a REST request carries its session token
	 inside the document and so has to be parsed before there is anything to
	 authenticate.  The multipart-form path arrives at the same place by a
	 different road -- handle: -> injsonFrom: -> decodeFormValue:, all of it
	 in front of dispatch: and its login check -- and it had no cap at all:
	 Bugs4 NUMBERS-2 sent one field of four thousand nines and spent twelve
	 SECONDS of a worker on it, unauthenticated, in a body bounded only by
	 maxRequestBytes at 64 MB.  1983 multiplies large integers a byte at a
	 time in Smalltalk, so the cost is quadratic in the digits.

	 The caps are the parser's, deliberately the same two numbers: 256
	 digits, which is past every number that is really a number -- a 64-bit
	 integer is 19 digits and the widest SQL DECIMAL is 38 -- and an
	 exponent of 400, because `1e1000000000' is eleven characters asking
	 for a billion digits and refusing it is the only way not to answer.
	 The exponent's own text is read only once the digit cap has passed, so
	 reading it is bounded too.

	 A value over either cap is left as the String it arrived as, which is
	 what every other unrecognised form value already becomes.

	 A NUMBER IS WHAT JSON CALLS ONE, AND NOTHING ELSE IS.  The last line
	 here was `[aString asNumber] on: Error do: [:e | aString]', and the
	 fallback never ran: 1983's asNumber does not raise, it answers nil for
	 text with no number in it and whatever numeric prefix it found for
	 text with one (Bugs5 NET-5).  So a username `ada' sent without the S
	 prefix became nil and the login failed, `12abc' became 12, `0x10'
	 became 0, `1/2' became 1, and `16r1F' -- Smalltalk's own radix
	 syntax, which no form ever meant -- became 31.  The value is read by
	 JSONParser, the reader the other road into this server uses for the
	 same envelope, so a field means the same thing whichever way it was
	 sent: the strict grammar (no leading zero, no radix, no fraction
	 bar), exact decimals, and the parser's own exponent cap.  Anything
	 the grammar refuses is the String it arrived as.  A JSON number
	 begins with a minus or a digit and ends with a digit, which is
	 checked first so that `true', `S...' and padded text never reach the
	 parser and so that the parser's tolerance of surrounding whitespace
	 is not this method's."
	| digits |
	aString isEmpty ifTrue: [^aString].
	((aString first = $- or: [aString first isDigit]) and: [aString last isDigit])
		ifFalse: [^aString].
	digits := 0.
	aString do: [:c | c isDigit ifTrue: [digits := digits + 1]].
	digits > self class maxFormNumberDigits ifTrue: [^aString].
	^self
		parse: ((JSONParser on: aString) maxDigits: self class maxFormNumberDigits; yourself)
		or: aString
		work: anArray
]

{ #category : 'private - envelope' }
RestDispatcher class >> maxFormNumberDigits [
	"How many digits a form field may be written with before this server
	 stops reading it as a number.  JSONParser's maxDigits; see numberFrom:work:."
	^256
]

{ #category : 'private - envelope' }
RestDispatcher class >> maxFormNumberExponent [
	"How large a form field's exponent may be.  JSONParser's, which came
	 down from 4096 to 400 with Bugs5 NET-3; see numberFrom:.  Since Bugs5
	 NET-5 the form value is read by JSONParser itself, so this is the
	 parser's cap named here rather than a second one enforced here."
	^400
]

{ #category : 'private' }
RestDispatcher >> dispatch: injson into: outjson from: anHttpRequest [
	| className methodName request user |
	className := injson at: '_class'.
	methodName := injson at: '_method'.
	(className isNil or: [(className isKindOf: String) not])
		ifTrue: [^self failure: 'Missing _class' code: -1 in: outjson].
	(methodName isNil or: [(methodName isKindOf: String) not])
		ifTrue: [^self failure: 'Missing _method' code: -1 in: outjson].
	request := RestRequest server: server httpRequest: anHttpRequest injson: injson outjson: outjson.
	className isEmpty ifTrue: [^self core: methodName request: request].
	"Authentication.  The session is found to know whose lock to wait
	 for, and found again once the lock is held (Bugs11 NET-4; see
	 stillCurrent:)."
	user := server userCache findUser: (injson at: '_uuid').
	^self forSession: user do: [ | current |
		current := self stillCurrent: user.
		(server requiresAuthentication and: [(server allowsWithoutAuthentication: className method: methodName) not])
			ifTrue: [
				[self checkLogin: current request: request]
					on: Error
					do: [:e | ^self failedCheck: e for: className method: methodName in: outjson]].
		current notNil ifTrue: [current touch].
		request userData: current.
		self serve: className method: methodName request: request]
]

{ #category : 'private' }
RestDispatcher >> stillCurrent: userOrNil [
	"userOrNil if the session table still holds it under its uuid, and nil
	 if it has gone: sent with the session's lock held, by a request that
	 looked its session up before it waited for that lock.

	 A request finds its session, waits for the session's lock behind the
	 requests ahead of it, and runs (forSession:do:).  It went on with the
	 RestUserData it had found before the wait, and checked only that
	 that was not nil, so a request that queued behind a Logout of its
	 own session ran once the Logout had removed the session, served as
	 the user who had just logged out, with a userData the table no
	 longer had -- anything it put there was lost with it -- and a second
	 Logout behind the first was told `success' for a session already
	 gone (Bugs11 NET-4).  The lock is there so that each request sees
	 the session as the one before it left it; looked up again under the
	 lock, a session removed meanwhile -- by a Logout, by checkLogin:
	 finding the login no longer good, or by the idle purge -- is no
	 session, and the request is refused as one that came after it is,
	 with the logged-out error.  An identity test, not the uuid's: a uuid
	 is never given to a second session, but the object is what the
	 request would use."
	userOrNil isNil ifTrue: [^nil].
	^(server userCache findUser: userOrNil uuid) == userOrNil
		ifTrue: [userOrNil]
		ifFalse: [nil]
]

{ #category : 'private' }
RestDispatcher >> forSession: userOrNil do: aBlock [
	"aBlock, and while it runs no other request bearing this session's uuid
	 runs anywhere in the pool.

	 ONE REQUEST AT A TIME PER SESSION.  Two requests carrying one _uuid ran
	 in parallel on two workers and raced whatever the application kept in
	 the RestUserData -- read, change, write back is the shape every session
	 store has, and RestUserData's own Mutex makes each access atomic
	 without making the sequence so.  Bugs4 found no lock here at all.  The
	 session id is an unguessable CSPRNG uuid, so this is a race between one
	 user's own tabs rather than a way in, but a browser opening four
	 screens at once is exactly what produces it.

	 A request with no session -- nothing to serialize on -- runs as it
	 always did.  A session that has one is held for the whole request,
	 database work included; the lock is taken BEFORE any pooled connection
	 and nothing takes them the other way round, so there is one order and
	 no cycle."
	^userOrNil isNil
		ifTrue: [aBlock value]
		ifFalse: [userOrNil critical: aBlock]
]

{ #category : 'private - core' }
RestDispatcher >> core: methodName request: request [
	"The framework's own three methods."
	| outjson injson |
	outjson := request outjson.
	injson := request injson.
	methodName = 'LoginRequired' ifTrue: [
		outjson at: 'LoginRequired' put: server requiresAuthentication.
		^self success: request].
	methodName = 'Login' ifTrue: [
		^[ | user |
			user := self login: (injson at: 'username') password: (injson at: 'password') request: request.
			outjson at: 'uuid' put: user uuid.
			self success: request]
			on: Error
			do: [:e | self failed: e core: methodName in: outjson]].
	methodName = 'Logout' ifTrue: [
		^[ | user |
			user := server userCache findUser: (injson at: '_uuid').
			"Behind the same session lock as any other request: a logout
			 racing the request it is meant to follow would otherwise take
			 the session out from under it.  See forSession:do:."
			self forSession: user do: [ | current |
				"And found again once the lock is held, so that a second
				 Logout queued behind the first is told the session has
				 gone (Bugs11 NET-4; see stillCurrent:)."
				current := self stillCurrent: user.
				self checkLogin: current request: request.
				server userCache removeUser: current uuid.
				outjson at: 'success' put: true.
				self success: request]]
			on: Error
			do: [:e | self failed: e core: methodName in: outjson]].
	^self failure: 'Incorrect internal method call.' code: -1 in: outjson
]

{ #category : 'private - serving' }
RestDispatcher >> failed: anError core: methodName in: outjson [
	"The envelope for a Login or a Logout that raised anError.

	 ANY ERROR, NOT ONLY A RestError (Bugs08 NET-9).  These two handled
	 RestError alone, so anything else the application's Login class
	 raised left the envelope altogether: the demo's Login, binding a
	 `username' that was a JSON array, raised a DbError, and the reply
	 was an HTTP 500 `internal server error' -- which Kiss's front end,
	 reading every reply as JSON, shows as nothing -- where doc/REST-
	 SERVER.md promises `always HTTP 200; errors are in the document'.  A
	 service's own Error has always been turned into the envelope by
	 serve:method:request:; this is the same net for the framework's own
	 methods.  A RestError is answered as it was.  Anything else is
	 logged, as serve:method:request: logs it, and a failed login says
	 `Invalid login.' as every other failed login does: the client is
	 not told what the Login class tripped on."
	(anError isKindOf: RestError) ifTrue: [
		^self failure: anError messageText code: anError errorCode in: outjson].
	self log: anError in: '' method: methodName.
	^self failure: (methodName = 'Login' ifTrue: ['Invalid login.'] ifFalse: [anError messageText])
		code: -1
		in: outjson
]

{ #category : 'private - login' }
RestDispatcher >> failedCheck: anError for: className method: methodName in: outjson [
	"The envelope for a service call whose login check raised anError.

	 ANY ERROR, NOT ONLY A RestError (Bugs09 NET-1).  Bugs08 NET-9 gave
	 Login and Logout this net, and the third place the application's
	 login code runs -- the re-check every two minutes, which rides on
	 whichever service call comes due -- still handled RestError alone.
	 So a Login class>>checkLogin:request: that raised anything else
	 left the envelope: the demo's, a query against SQLite with a
	 five-second timeout, met a write transaction holding the file, and
	 the call that carried the re-check was answered HTTP 500 `internal
	 server error', which Kiss's front end, reading every reply as JSON,
	 shows as nothing -- where doc/REST-SERVER.md promises `always HTTP
	 200; errors are in the document'.

	 A RestError -- the check's own `Invalid login.', or a session that
	 has timed out -- is answered as it was.  Anything else is the
	 application failing to answer, not answering no: it is logged, as
	 serve:method:request: logs a service's Error, and the call fails in
	 the envelope with code -1.  The session is kept.  Its last yes is
	 not renewed, so the next call asks again and nothing is served
	 until the application answers; a passing fault such as a locked
	 file costs the user one call rather than a login, and a user the
	 application would refuse gets nothing meanwhile."
	(anError isKindOf: RestError) ifTrue: [
		^self failure: anError messageText code: anError errorCode in: outjson].
	self log: anError in: className method: methodName.
	^self failure: 'The login could not be checked; please try again.' code: -1 in: outjson
]

{ #category : 'private - login' }
RestDispatcher >> login: username password: password request: request [
	"A RestUserData, through the application's Login class when a login is
	 required and straight into the cache when it is not."
	| user |
	server requiresAuthentication ifFalse: [
		^server userCache newUser: username password: password userId: nil].
	user := self withConnection: request do: [
		(server loginClass) login: username password: password outjson: request outjson request: request].
	user isNil ifTrue: [RestLogError new signal: 'Invalid login.'].
	^user
]

{ #category : 'private - login' }
RestDispatcher >> checkLogin: user request: request [
	"Raise unless the user is logged in and, if two minutes have passed
	 since the application last said so, it still agrees.

	 TWO MINUTES SINCE THE LAST CHECK, NOT SINCE THE LAST REQUEST (Bugs08
	 NET-17).  This asked when secondsSinceAccess passed 120 -- Kiss's
	 test, lastAccessDate plus 120 seconds -- and every request that
	 passed reset that clock, so a session used at least every two
	 minutes was never asked about again: a user disabled, deleted or
	 given a new password in the Users screen kept the session already
	 issued for as long as the front end kept polling, where every
	 document here promises a logout within two minutes.  The session
	 keeps a second time now, the application's last yes, and asks again
	 once that is 120 seconds old however busy the session has been; an
	 idle session is asked too, as it was, since its last yes is older
	 still.  touch and secondsSinceAccess stay the idle measure the
	 purge reads."
	user isNil ifTrue: [
		RestLoginRequiredError new signal: 'You have been logged out due to inactivity. Please log in again.'].
	(server requiresAuthentication and: [user secondsSinceLoginCheck >= 120]) ifTrue: [ | good |
		good := self withConnection: request do: [
			(server loginClass) checkLogin: user request: request].
		good == true ifFalse: [
			server userCache removeUser: user uuid.
			RestLoginRequiredError new signal: 'Invalid login.'].
		user noteLoginChecked].
	user touch
]

{ #category : 'private - login' }
RestDispatcher >> withConnection: request do: aBlock [
	"aBlock with a pooled connection in request db, committed after it
	 answers and rolled back if it raises; the connection goes back to the
	 pool either way.
	 Leased inside the block the ensure: protects, as in RestServer>>
	 withConnectionDo: (Bugs10 SIDE-5): leased first, an error the VM
	 raised at the closures or at the send of ensure: kept the connection
	 out of the pool for good."
	| db result committed |
	server hasDatabase ifFalse: [^aBlock value].
	committed := false.
	^[db := server acquireConnection.
	  request db: db.
	  result := aBlock value.
	  db commit.
	  committed := true.
	  result]
		ensure: [db notNil ifTrue: [
			committed ifFalse: [[db rollback] on: Error do: [:e | nil]].
			request db: nil.
			server releaseConnection: db]]
]

{ #category : 'private - serving' }
RestDispatcher >> serve: className method: methodName request: request [
	"Load the class, make the service, send the method inside a
	 transaction.  The connection goes back to the pool on every path but
	 the one where the service already sent it back itself."
	| outjson db |
	outjson := request outjson.
	^[[ | class selector service |
	   class := server loader classFor: className.
	   selector := self selectorFor: methodName on: class.
	   service := class new.
	   db := server hasDatabase ifTrue: [server acquireConnection] ifFalse: [nil].
	   request db: db.
	   service setInjson: request injson outjson: outjson db: db request: request.
	   [service perform: selector.
	    (db notNil and: [request connectionReleased not]) ifTrue: [db commit]]
		ifCurtailed: [
			(db notNil and: [request connectionReleased not])
				ifTrue: [[db rollback] on: Error do: [:e | nil]]].
	   self success: request]
		on: Error
		do: [:e |
			self log: e in: className method: methodName.
			self failure: e messageText
				code: ((e isKindOf: RestError) ifTrue: [e errorCode] ifFalse: [-1])
				in: outjson]]
		ensure: [
			(db notNil and: [request connectionReleased not])
				ifTrue: [server releaseConnection: db]]
]

{ #category : 'private - serving' }
RestDispatcher >> selectorFor: methodName on: aClass [
	"The unary selector methodName names, defined in a subclass of
	 RestService: a request cannot reach Object's methods, or this
	 package's conveniences, or anything with arguments."
	| selector implementor |
	(methodName isEmpty or: [methodName includes: $:])
		ifTrue: [RestError new signal: 'No such method: ', methodName].
	"LOOKED UP, NOT INTERNED.  asSymbol here made a Symbol out of whatever
	 the request said before anything had asked whether such a method
	 existed, and a Symbol is never collected -- Bugs3 B55 counted eight
	 thousand bogus names becoming eight thousand permanent Symbols that two
	 full collections did not touch, on a server whose only gate is a login
	 the caller may not have.  A method that exists has its selector in a
	 MethodDictionary already, so looking the name up finds every real one
	 and creates none of the rest."
	selector := Symbol lookup: methodName.
	selector isNil ifTrue: [
		RestError new signal: 'No such method: ', aClass name, '>>', methodName].
	implementor := aClass whichClassIncludesSelector: selector.
	(implementor notNil
	 and: [implementor ~~ RestService
	 and: [(implementor inheritsFrom: RestService)]])
		ifFalse: [RestError new signal: 'No such method: ', aClass name, '>>', methodName].
	^selector
]

{ #category : 'private - serving' }
RestDispatcher >> log: anError in: className method: methodName [
	| level where |
	level := (anError isKindOf: RestError) ifTrue: [anError logLevel] ifFalse: [#error].
	level == #none ifTrue: [^self].
	where := (self forLog: className), '.', (self forLog: methodName).
	level == #warn
		ifTrue: [RestLog warn: where, ': ', (self forLog: anError messageText)]
		ifFalse: [RestLog error: where, ': ', anError class name, ': ', (self forLog: anError messageText)]
]

{ #category : 'private - serving' }
RestDispatcher >> forLog: aStringOrNil [
	"Text fit to be written to the operator's log.

	 _class and _method are whatever a client put in the request document,
	 and this line is the one place they reach the log verbatim.  Bugs4
	 NET-6: a CR or an LF forges a whole log line -- a stranger writes
	 `rest: ERROR Login.check: authorised' into the record of a server they
	 have not logged in to -- and an ANSI escape does what the escape says
	 to the terminal of whoever is tailing it, ESC[2J being `clear the
	 screen'.  Neither is a fault in what the server does with the name;
	 the JSON reply escapes it correctly and the class is never interned
	 (B55).  It is a fault in what the LOG does with it.

	 Every byte outside printable ASCII becomes \xHH, which keeps the line
	 one line, keeps it readable, and keeps what the client actually sent
	 visible rather than dropped -- the point of logging the name at all is
	 to see what was asked for.  It is bounded at 200 characters for the
	 same reason a header is: the field is the client's and the log is not.

	 The escaping itself is HttpCodec class>>printableForLog:, which RestLog
	 now applies to every line (Bugs5 NET-13); it is applied here as well
	 so that this answers what the log will show, and escaping twice is
	 harmless, since an escape is printable ASCII."
	| text cut |
	aStringOrNil isNil ifTrue: [^'<nil>'].
	text := aStringOrNil isString
		ifTrue: [aStringOrNil]
		ifFalse: [aStringOrNil printString].
	cut := text size > 200.
	cut ifTrue: [text := text copyFrom: 1 to: 200].
	text := HttpCodec printableForLog: text.
	^cut ifTrue: [text, '...'] ifFalse: [text]
]

{ #category : 'private - replies' }
RestDispatcher >> success: request [
	"The success reply -- unless the service's own values cannot be written,
	 in which case it is a failure reply, because a document nothing can
	 read is not an answer.  See lastResortEnvelope:code:after:: encoding is
	 the last thing that happens to a reply and the first place some values
	 fail, so it is the one place that has to have a second answer ready."
	| outjson text |
	outjson := request outjson.
	outjson at: '_Success' put: true.
	outjson at: '_ErrorCode' put: 0.
	outjson at: '_BootId' put: server bootId.
	text := [outjson asJsonString]
		on: Error
		do: [:e | ^HttpResponse json:
			(self lastResortEnvelope: 'The reply could not be written as JSON.'
				code: -1 after: e)].
	request isBinaryReturn ifTrue: [
		^HttpResponse bytes: text, (String with: (Character value: 3)), request binaryData
			contentType: 'application/octet-stream'].
	^HttpResponse json: text
]

{ #category : 'private - replies' }
RestDispatcher >> failure: aMessage code: anInteger in: outjson [
	"The error reply.  What the service had already put in outjson is kept,
	 because a service that reports its own failure often says something
	 useful beside the message -- but only if the whole of it can still be
	 written."
	| text |
	outjson at: '_Success' put: false.
	outjson at: '_ErrorCode' put: anInteger.
	outjson at: '_ErrorMessage' put: (aMessage ifNil: ['unspecified']).
	anInteger = 2 ifTrue: [outjson at: '_BootId' put: server bootId].
	text := [outjson asJsonString]
		on: Error
		do: [:e | self lastResortEnvelope: aMessage code: anInteger after: e].
	^HttpResponse json: text
]

{ #category : 'private - replies' }
RestDispatcher >> lastResortEnvelope: aMessage code: anInteger after: anError [
	"The error envelope with NOTHING of the service's own in it.

	 A DOUBLE FAULT, and this is the only thing to do about it.  Some values
	 fail only at serialization: a Float that is a NaN or an infinity, which
	 JSON has no spelling for; a structure that contains itself, which the
	 writer's depth limit stops; a String holding bytes that are not UTF-8.
	 serve: encodes outjson inside success:, so the failure happens INSIDE
	 the per-request `on: Error do:' and reaches failure: -- which put its
	 four names into the same still-broken outjson and encoded it again.
	 The second failure had no handler left, so Bugs4 NET-7 got HTTP 500
	 from HttpServer's outer trap rather than the `_Success: false' envelope
	 every other failure produces, and the front end, which reads _Success
	 and not the status, saw nothing it understood.

	 So the fallback drops the service's values -- they are what could not
	 be written -- and keeps the framework's four, which are a boolean, a
	 SmallInteger, a uuid and a message this method makes printable itself.
	 That envelope cannot fail to encode, which is the whole point of
	 having one."
	| out |
	RestLog error: 'the reply could not be written: ', anError class name,
		': ', (self forLog: anError messageText).
	out := JSONObject new.
	out at: '_Success' put: false.
	out at: '_ErrorCode' put: anInteger.
	out at: '_ErrorMessage' put: (self forLog: (aMessage ifNil: ['unspecified'])).
	anInteger = 2 ifTrue: [out at: '_BootId' put: server bootId].
	^out asJsonString
]
