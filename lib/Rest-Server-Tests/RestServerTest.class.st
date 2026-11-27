"
The whole stack, over the loopback interface, against the back end in
tests/rest-backend: the envelope, the three framework methods, sessions,
service loading and reloading, uploads, binary replies, and the error codes.

The client is a POST written on the raw socket and the reply is read back as
JSON, so what is tested is the wire Kiss's Server.js speaks.  No database:
the half that needs one is in lib/Rest-Server-Live-Tests.
"
Class {
	#name : 'RestServerTest',
	#superclass : 'TestCase',
	#instVars : [ 'server', 'scratch' ],
	#category : 'Rest-Server-Tests'
}

{ #category : 'running' }
RestServerTest >> setUp [
	server := RestServer new
		port: 0;
		bindAddress: '127.0.0.1';
		backendDirectory: 'tests/rest-backend';
		name: 'test';
		yourself
]

{ #category : 'running' }
RestServerTest >> tearDown [
	| services |
	server notNil ifTrue: [server stop].
	scratch isNil ifTrue: [^self].
	(Smalltalk includesKey: scratch asSymbol) ifTrue: [
		TonelSource forget: (Smalltalk at: scratch asSymbol).
		(Smalltalk at: scratch asSymbol) removeFromSystem].
	#('tests/rest-backend/services' 'tests/rest-init-backend/services') do: [:each |
		services := Disk directoryNamed: each.
		(services includesKey: scratch, '.class.st')
			ifTrue: [services removeKey: scratch, '.class.st']]
]

{ #category : 'private' }
RestServerTest >> crlf [
	^String with: (Character value: 13) with: (Character value: 10)
]

{ #category : 'private' }
RestServerTest >> readResponseFrom: in [
	| status headers line length body |
	status := in nextLine.
	headers := Dictionary new.
	[(line := in nextLine) isEmpty] whileFalse: [ | colon |
		colon := line indexOf: $:.
		headers at: (line copyFrom: 1 to: colon - 1) asLowercase
			put: (line copyFrom: colon + 1 to: line size) trimmed].
	length := (headers at: 'content-length') asInteger.
	body := in next: length.
	^Array with: status with: headers with: body
]

{ #category : 'private' }
RestServerTest >> postRaw: aBody contentType: aType [
	"POST to /rest; answer the status line, headers and body."
	| socket in |
	socket := Socket connectTo: '127.0.0.1' port: server port.
	^[socket send: 'POST /rest HTTP/1.1', self crlf, 'Host: test', self crlf,
		'Content-Type: ', aType, self crlf,
		'Content-Length: ', aBody size printString, self crlf, 'Connection: close', self crlf, self crlf, aBody.
	  in := SocketStream on: socket.
	  in readTimeout: 10000.
	  self readResponseFrom: in] ensure: [socket close]
]

{ #category : 'private' }
RestServerTest >> post: aJsonObject [
	"POST the document; answer the reply as a JSONObject."
	| reply |
	reply := self postRaw: aJsonObject asJsonString contentType: 'application/json'.
	self assert: (reply at: 1) equals: 'HTTP/1.1 200 OK'.
	^JSONObject fromString: (reply at: 3)
]

{ #category : 'private' }
RestServerTest >> call: aClass method: aMethod with: aBlock [
	"A request for aClass and aMethod, with aBlock filling the rest."
	| injson |
	injson := JSONObject new.
	injson at: '_class' put: aClass; at: '_method' put: aMethod.
	aBlock value: injson.
	^self post: injson
]

{ #category : 'private' }
RestServerTest >> call: aClass method: aMethod [
	^self call: aClass method: aMethod with: [:j | ]
]

{ #category : 'private' }
RestServerTest >> login [
	"Log ada in; answer the uuid."
	| reply |
	reply := self call: '' method: 'Login' with: [:j | j at: 'username' put: 'ada'; at: 'password' put: 'secret'].
	self assert: (reply booleanAt: '_Success').
	^reply stringAt: 'uuid'
]

{ #category : 'tests' }
RestServerTest >> testAServiceCall [
	| reply |
	server start.
	reply := self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: 3; at: 'num2' put: 4].
	self assert: (reply integerAt: 'num3') equals: 7.
	self assert: (reply booleanAt: '_Success').
	self assert: (reply integerAt: '_ErrorCode') equals: 0.
	self assert: (reply stringAt: '_BootId') size equals: 36.
	self assert: (reply stringAt: '_BootId') equals: server bootId.
	self deny: (reply includesKey: '_ErrorMessage')
]

{ #category : 'tests' }
RestServerTest >> testTheFrontEndsSpellingIsTheSameClass [
	"Kiss's front end sends `services/Adder' where every test here had
	 sent `services.Adder', and until a browser was pointed at the demo
	 nothing had sent the slash to this server: it was `not a class name'
	 and every screen but the login failed.  The two are one class, once
	 loaded; a slash-spelt name that has no file says so as the dotted one
	 does; and a separator with nothing after it is still refused."
	| reply |
	server start.
	reply := self call: 'services/Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: 3; at: 'num2' put: 4].
	self assert: (reply booleanAt: '_Success').
	self assert: (reply integerAt: 'num3') equals: 7.
	reply := self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: 5; at: 'num2' put: 6].
	self assert: (reply integerAt: 'num3') equals: 11.
	self assert: (server loader classFor: 'services/Adder') == (server loader classFor: 'services.Adder').
	reply := self call: 'services/Nowhere' method: 'x'.
	self deny: (reply booleanAt: '_Success').
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No back-end code found').
	#('services//Adder' '/services.Adder' 'services.Adder/' 'services/../Adder' '.') do: [:each |
		reply := self call: each method: 'addNumbers'.
		self deny: (reply booleanAt: '_Success').
		self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'not a class name')]
]

{ #category : 'tests' }
RestServerTest >> testLoginRequiredIsFalseWithNoDatabase [
	| reply |
	server start.
	reply := self call: '' method: 'LoginRequired'.
	self deny: (reply booleanAt: 'LoginRequired').
	self assert: (reply booleanAt: '_Success')
]

{ #category : 'tests' }
RestServerTest >> testRefusals [
	| reply |
	server start.
	reply := self call: 'services.Nowhere' method: 'x'.
	self deny: (reply booleanAt: '_Success').
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No back-end code found').
	reply := self call: 'services.Adder' method: 'noSuchMethod'.
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No such method').
	"Object's methods, the conveniences, and methods with arguments are out of reach."
	reply := self call: 'services.Adder' method: 'printString'.
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No such method').
	reply := self call: 'services.Adder' method: 'requireLogin'.
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No such method').
	reply := self call: 'services.Adder' method: 'helper:'.
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No such method').
	reply := self call: '../../../etc/passwd' method: 'x'.
	self deny: (reply booleanAt: '_Success').
	reply := self call: '' method: 'NotACoreMethod'.
	self assert: (reply stringAt: '_ErrorMessage') equals: 'Incorrect internal method call.'
]

{ #category : 'tests' }
RestServerTest >> testAMissingClassIsAnErrorNotAHang [
	| reply |
	server start.
	reply := self post: (JSONObject new at: '_method' put: 'x'; yourself).
	self deny: (reply booleanAt: '_Success').
	self assert: (reply stringAt: '_ErrorMessage') equals: 'Missing _class'.
	self assert: (reply integerAt: '_ErrorCode') equals: -1
]

{ #category : 'tests' }
RestServerTest >> testInvalidJson [
	| reply |
	server start.
	reply := JSONObject fromString: ((self postRaw: '{not json' contentType: 'application/json') at: 3).
	self deny: (reply booleanAt: '_Success').
	self assert: (reply stringAt: '_ErrorMessage') equals: 'Invalid JSON format'
]

{ #category : 'tests' }
RestServerTest >> testErrorCodes [
	| reply |
	server start.
	reply := self call: 'services.Failing' method: 'userError'.
	self deny: (reply booleanAt: '_Success').
	self assert: (reply integerAt: '_ErrorCode') equals: 7.
	self assert: (reply stringAt: '_ErrorMessage') equals: 'no such product'.
	reply := self call: 'services.Failing' method: 'logged'.
	self assert: (reply integerAt: '_ErrorCode') equals: -1.
	self assert: (reply stringAt: '_ErrorMessage') equals: 'noted'.
	reply := self call: 'services.Failing' method: 'crash'.
	self assert: (reply integerAt: '_ErrorCode') equals: -1.
	self deny: (reply booleanAt: '_Success')
]

{ #category : 'tests' }
RestServerTest >> testSessions [
	| uuid reply |
	server requireAuthentication: true.
	server start.
	self assert: ((self call: '' method: 'LoginRequired') booleanAt: 'LoginRequired').
	"No login: refused with code 2."
	reply := self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: 1; at: 'num2' put: 2].
	self deny: (reply booleanAt: '_Success').
	self assert: (reply integerAt: '_ErrorCode') equals: 2.
	self assert: (reply stringAt: '_BootId') equals: server bootId.
	"A wrong password."
	reply := self call: '' method: 'Login' with: [:j | j at: 'username' put: 'ada'; at: 'password' put: 'wrong'].
	self deny: (reply booleanAt: '_Success').
	self assert: (reply stringAt: '_ErrorMessage') equals: 'Invalid login.'.
	"The right one."
	uuid := self login.
	self assert: uuid size equals: 36.
	reply := self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: '_uuid' put: uuid; at: 'num1' put: 1; at: 'num2' put: 2].
	self assert: (reply integerAt: 'num3') equals: 3.
	reply := self call: 'services.Secret' method: 'secret' with: [:j | j at: '_uuid' put: uuid].
	self assert: (reply stringAt: 'user') equals: 'ada'.
	self assert: (reply integerAt: 'userId') equals: 1.
	"State kept beside the user between requests."
	self call: 'services.Secret' method: 'remember' with: [:j | j at: '_uuid' put: uuid; at: 'note' put: 'lemons'].
	reply := self call: 'services.Secret' method: 'recall' with: [:j | j at: '_uuid' put: uuid].
	self assert: (reply stringAt: 'note') equals: 'lemons'.
	"Logout, and the session is gone."
	reply := self call: '' method: 'Logout' with: [:j | j at: '_uuid' put: uuid].
	self assert: (reply booleanAt: 'success').
	reply := self call: 'services.Secret' method: 'secret' with: [:j | j at: '_uuid' put: uuid].
	self assert: (reply integerAt: '_ErrorCode') equals: 2
]

{ #category : 'tests' }
RestServerTest >> testAllowedWithoutAuthentication [
	| reply |
	server requireAuthentication: true.
	server allowWithoutAuthentication: 'services.Adder' method: 'addNumbers'.
	server start.
	reply := self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: 5; at: 'num2' put: 6].
	self assert: (reply integerAt: 'num3') equals: 11.
	reply := self call: 'services.Adder' method: 'whoAmI' with: [:j | j at: 'num1' put: 5; at: 'num2' put: 6].
	self assert: (reply integerAt: '_ErrorCode') equals: 2
]

{ #category : 'tests' }
RestServerTest >> testRequireLoginInsideAService [
	"With no login required by the server, a service may still insist."
	| reply |
	server start.
	reply := self call: 'services.Secret' method: 'secret'.
	self assert: (reply integerAt: '_ErrorCode') equals: 2.
	self assert: (reply stringAt: '_ErrorMessage') equals: 'login required'
]

{ #category : 'tests' }
RestServerTest >> testAnUpload [
	| b body reply names |
	server start.
	b := '----KissBoundary'.
	body := '--', b, self crlf, 'Content-Disposition: form-data; name="_class"', self crlf, self crlf, 'services.Uploader', self crlf,
		'--', b, self crlf, 'Content-Disposition: form-data; name="_method"', self crlf, self crlf, 'upload', self crlf,
		'--', b, self crlf, 'Content-Disposition: form-data; name="note"', self crlf, self crlf, 'Sa note', self crlf,
		'--', b, self crlf, 'Content-Disposition: form-data; name="flag"', self crlf, self crlf, 'true', self crlf,
		'--', b, self crlf, 'Content-Disposition: form-data; name="n"', self crlf, self crlf, '42', self crlf,
		'--', b, self crlf, 'Content-Disposition: form-data; name="_file-0"; filename="one.txt"', self crlf, 'Content-Type: text/plain', self crlf, self crlf, 'first', self crlf,
		'--', b, self crlf, 'Content-Disposition: form-data; name="_file-1"; filename="two.txt"', self crlf, 'Content-Type: text/plain', self crlf, self crlf, 'second one', self crlf,
		'--', b, '--', self crlf.
	reply := JSONObject fromString: ((self postRaw: body contentType: 'multipart/form-data; boundary=', b) at: 3).
	self assert: (reply booleanAt: '_Success').
	self assert: (reply integerAt: 'count') equals: 2.
	names := reply arrayAt: 'names'.
	self assert: (names at: 1) equals: 'one.txt'.
	self assert: (names at: 2) equals: 'two.txt'.
	self assert: ((reply arrayAt: 'sizes') at: 2) equals: 10.
	self assert: (reply stringAt: 'note') equals: 'a note'.
	self assert: (reply booleanAt: 'flag').
	self assert: (reply integerAt: 'n') equals: 42
]

{ #category : 'tests' }
RestServerTest >> testABinaryReply [
	| injson reply body cut json |
	server start.
	injson := JSONObject new at: '_class' put: 'services.Binary'; at: '_method' put: 'download'; yourself.
	reply := self postRaw: injson asJsonString contentType: 'application/json'.
	self assert: ((reply at: 2) at: 'content-type') equals: 'application/octet-stream'.
	body := reply at: 3.
	cut := body indexOf: (Character value: 3).
	self assert: cut > 0.
	json := JSONObject fromString: (body copyFrom: 1 to: cut - 1).
	self assert: (json stringAt: 'name') equals: 'x.bin'.
	self assert: (json booleanAt: '_Success').
	self assert: (body copyFrom: cut + 1 to: body size) equals: 'BINARY', (String with: (Character value: 0) with: (Character value: 255)), 'BYTES'
]

{ #category : 'tests' }
RestServerTest >> testEditingAServiceReloadsIt [
	| reply |
	self writeScratchAnswering: 1.
	server start.
	reply := self call: 'services.', scratch method: 'answer'.
	self assert: (reply integerAt: 'answer') equals: 1.
	self writeScratchAnswering: 22.
	reply := self call: 'services.', scratch method: 'answer'.
	self assert: (reply integerAt: 'answer') equals: 22
]

{ #category : 'tests' }
RestServerTest >> testRemovingAServiceWithdrawsIt [
	"Bugs09 NET-6: a loaded service whose file was deleted went on
	 answering until the image restarted.  Gone, it is answered as a
	 service never written is; put back, it is read again."
	| reply services |
	self writeScratchAnswering: 1.
	server start.
	reply := self call: 'services.', scratch method: 'answer'.
	self assert: (reply integerAt: 'answer') equals: 1.
	services := Disk directoryNamed: 'tests/rest-backend/services'.
	services removeKey: scratch, '.class.st'.
	reply := self call: 'services.', scratch method: 'answer'.
	self deny: (reply booleanAt: '_Success').
	self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No back-end code found').
	self writeScratchAnswering: 3.
	reply := self call: 'services.', scratch method: 'answer'.
	self assert: (reply integerAt: 'answer') equals: 3
]

{ #category : 'tests' }
RestServerTest >> testARunningServersClassIsNoOtherBackEndsToReplace [
	"Bugs10 NET-6: another back end's file was read over a class of a
	 server that was still running, and the two servers ran each other's
	 code -- another back end's Login deciding this server's logins.
	 While the server runs, the other back end's file is refused and the
	 server's class is left as it is; once it has stopped, the file
	 replaces it, as one server after another always could.  The other
	 back end is a loader alone, so that no second Init is read."
	| other path refusal |
	self writeScratchAnswering: 1.
	self writeScratchAnswering: 2 in: 'tests/rest-init-backend/services'.
	other := RestServiceLoader on: 'tests/rest-init-backend'.
	path := other pathFor: 'services.', scratch.
	server start.
	self assert: ((self call: 'services.', scratch method: 'answer') integerAt: 'answer') equals: 1.
	refusal := [other classFor: 'services.', scratch. 'loaded'] on: RestError do: [:e | e messageText].
	self assert: (refusal includesSubstring: 'another server running in this image').
	self assert: ((self call: 'services.', scratch method: 'answer') integerAt: 'answer') equals: 1.
	server stop.
	self assert: (TonelSource classFileOf: (other classFor: 'services.', scratch)) equals: path
]

{ #category : 'private' }
RestServerTest >> writeScratchAnswering: anInteger [
	"A service in the suite's own back end, under a class name drawn for this
	 test.  It was Scratch.class.st for every run, and two runs from one tree
	 at once rewrote and removed each other's service in the middle of the
	 test (Bugs5 DOCS-6).  The back end itself is shared and read-only to
	 the tests -- this image has no primitive that makes a directory to copy
	 it into -- so the name is what separates them; a service's file must
	 be named as its class, so the class is named the same way."
	self writeScratchAnswering: anInteger in: 'tests/rest-backend/services'
]

{ #category : 'private' }
RestServerTest >> writeScratchAnswering: anInteger in: aServicesPath [
	"The scratch service, as writeScratchAnswering:, in the services
	 directory of whichever back end aServicesPath names; the name is
	 drawn against the suite's own back end either way.  tearDown removes
	 it from both back ends."
	| stream cr services |
	cr := String with: Character cr.
	scratch isNil ifTrue: [
		services := Disk directoryNamed: 'tests/rest-backend/services'.
		scratch := self unusedName: 'Scratch' suffix: '.class.st' in: services.
		scratch := scratch copyFrom: 1 to: scratch size - '.class.st' size].
	services := Disk directoryNamed: aServicesPath.
	stream := services textFile: scratch, '.class.st'.
	[stream nextPutAll: 'Class { #name : ''', scratch, ''', #superclass : ''RestService'', #category : ''services'' }', cr,
		scratch, ' >> answer [', cr, '	outjson at: ''answer'' put: ', anInteger printString, cr, ']', cr; shorten]
		ensure: [stream close]
]

{ #category : 'tests' }
RestServerTest >> testSixteenCallsAtOnce [
	| promises |
	server start.
	promises := (1 to: 16) collect: [:i |
		Processor forkParallel: [
			(self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: i; at: 'num2' put: i * 100]) integerAt: 'num3']].
	promises doWithIndex: [:p :i | self assert: p value equals: i + (i * 100)]
]

{ #category : 'tests' }
RestServerTest >> testOnlyPostReachesRest [
	| socket in reply |
	server start.
	socket := Socket connectTo: '127.0.0.1' port: server port.
	[socket send: 'GET /rest HTTP/1.1', self crlf, 'Host: t', self crlf, 'Connection: close', self crlf, self crlf.
	 in := SocketStream on: socket.
	 in readTimeout: 5000.
	 reply := self readResponseFrom: in] ensure: [socket close].
	self assert: (reply at: 1) equals: 'HTTP/1.1 405 Method Not Allowed'
]

{ #category : 'tests' }
RestServerTest >> testInitRunsBeforeListening [
	"A back end with an Init class is told init: before the listener opens
	 and init2: -- with nil, there being no database -- before the first
	 request; a back end without one, which tests/rest-backend is, is told
	 nothing."
	| s |
	Smalltalk at: #RestInitSeen put: nil.
	server start.
	self assert: (Smalltalk at: #RestInitSeen) isNil.
	s := RestServer new
		port: 0; bindAddress: '127.0.0.1'; backendDirectory: 'tests/rest-init-backend'; name: 'init';
		yourself.
	[s start.
	 self assert: (Smalltalk at: #RestInitSeen) first == s.
	 self deny: (Smalltalk at: #RestInitSeen) last.
	 self assert: (Smalltalk at: #RestInit2Seen) isNil.
	 self assert: s isRunning]
		ensure: [s stop]
]

{ #category : 'tests' }
RestServerTest >> testInitFailureStopsTheStart [
	"An application that could not initialise is not listening."
	| s |
	s := RestServer new
		port: 0; bindAddress: '127.0.0.1'; backendDirectory: 'tests/rest-init-backend'; name: 'init';
		yourself.
	s environmentAt: 'initMode' put: 'fail'.
	"The error is Init's own, and not any error: with the demo's Init read
	 first, the start failed on loading this one, and the test passed on
	 that (Bugs10 TESTS-4)."
	self assert: ([s start. nil] on: Error do: [:e | e return: e messageText])
		equals: 'init: refused, as asked'.
	self deny: s isRunning.
	self assert: s httpServer isNil
]

{ #category : 'tests' }
RestServerTest >> testAnotherBackEndsInitIsReplaced [
	"Init is the name every back end's startup has.  The demo's keeps its
	 server in a class variable, and once the demo had run, this suite's
	 back end, whose Init has none, could not be read over it -- `Server
	 is still used in code of class Init class' -- and did not start; the
	 other back end's class is taken out and this one read fresh (Bugs10
	 TESTS-4)."
	| demo s |
	demo := RestServer new
		port: 0; bindAddress: '127.0.0.1'; backendDirectory: 'demo/backend';
		documentRoot: 'demo/frontend'; name: 'demo';
		yourself.
	[demo start] ensure: [demo stop].
	s := RestServer new
		port: 0; bindAddress: '127.0.0.1'; backendDirectory: 'tests/rest-init-backend'; name: 'init';
		yourself.
	[s start.
	 self assert: s isRunning.
	 self assert: (Smalltalk at: #RestInitSeen) first == s]
		ensure: [s stop]
]

{ #category : 'tests' }
RestServerTest >> testConfiguration [
	| config s |
	config := JSONObject fromString: '{"port": 0, "bindAddress": "127.0.0.1", "backendDirectory": "tests/rest-backend",
		"requireAuthentication": true, "userInactiveSeconds": 99, "keepAliveSeconds": 2,
		"allowWithoutAuthentication": ["services.Adder:addNumbers"], "custom": "value"}'.
	s := RestServer fromConfig: config.
	self assert: s requiresAuthentication.
	self assert: (s allowsWithoutAuthentication: 'services.Adder' method: 'addNumbers').
	self deny: (s allowsWithoutAuthentication: 'services.Adder' method: 'whoAmI').
	self assert: (s environmentAt: 'custom') equals: 'value'.
	self assert: s userCache inactiveSeconds equals: 99.
	self assert: s backendDirectory equals: 'tests/rest-backend'
]

{ #category : 'tests' }
RestServerTest >> testTheUserCache [
	| cache user gone |
	cache := RestUserCache new inactiveSeconds: 0; yourself.
	user := cache newUser: 'x' password: 'y' userId: 3.
	self assert: (cache findUser: user uuid) == user.
	self assert: (cache findUser: 'nope') isNil.
	self assert: (cache findUser: nil) isNil.
	gone := OrderedCollection new.
	cache logoutHandler: [:u | gone add: u].
	(Delay forMilliseconds: 1100) wait.
	self assert: cache purgeOld equals: 1.
	self assert: cache size equals: 0.
	self assert: gone size equals: 1.
	self assert: (RestUuid new) size equals: 36.
	self deny: RestUuid new equals: RestUuid new
]

{ #category : 'tests' }
RestServerTest >> testAnExplicitLogoutHandsTheHandlerTheUser [
	"An explicit logout, removeUser:, answers the RestUserData and hands
	 it to the logout handler, as the idle purge does; it handed both the
	 Association 1983's removeKey:ifAbsent: answers, and a handler that
	 asked the user its name raised (Bugs10 KERNA-2).  RestUserData>>
	 removeKey: answers the value at: answered, not the Association."
	| cache user names data |
	cache := RestUserCache new.
	user := cache newUser: 'x' password: 'y' userId: 3.
	names := OrderedCollection new.
	cache logoutHandler: [:u | names add: u username].
	self assert: (cache removeUser: user uuid) == user.
	self assert: names asArray equals: #('x').
	self assert: (cache removeUser: user uuid) isNil.
	self assert: (cache removeUser: 'nope') isNil.
	self assert: names size equals: 1.
	self assert: cache size equals: 0.
	data := RestUserData username: 'x' password: 'y' userId: 3.
	data at: 'k' put: 5.
	self assert: (data removeKey: 'k') equals: 5.
	self assert: (data at: 'k') isNil.
	self assert: (data removeKey: 'k') isNil
]

{ #category : 'tests - interning' }
RestServerTest >> testBogusNamesInternNoSymbols [
	"Bugs3 B55.  A Symbol is never collected, and `_class' and `_method'
	 were interned before anything asked whether such a class or such a
	 method existed -- so a client naming a hundred classes that do not
	 exist left a hundred Symbols in the image for good, on a server whose
	 only gate is a login it may not need.  A hundred bogus calls must move
	 the count by nothing at all.

	 The real names still work, which is the other half of the check: a
	 class that is loaded has its name interned already, so looking it up
	 finds every service and creates none of the rest."
	| before after reply |
	server start.
	reply := self call: 'services.Adder' method: 'addNumbers' with: [:j | j at: 'num1' put: 1; at: 'num2' put: 2].
	self assert: (reply booleanAt: '_Success').
	"One of each refusal first, so that whatever a first request through
	 an untried path interns is interned before the count is taken."
	self deny: ((self call: 'services.NoSuchServiceWarm' method: 'warm') booleanAt: '_Success').
	self deny: ((self call: 'services.Adder' method: 'noSuchMethodWarm') booleanAt: '_Success').
	Smalltalk garbageCollect.
	before := Symbol allInstances size.
	1 to: 100 do: [:i |
		reply := self call: 'services.NoSuchService', i printString method: 'noSuchMethod', i printString.
		self deny: (reply booleanAt: '_Success')].
	1 to: 100 do: [:i |
		reply := self call: 'services.Adder' method: 'noSuchMethod', i printString.
		self deny: (reply booleanAt: '_Success').
		self assert: ((reply stringAt: '_ErrorMessage') includesSubstring: 'No such method')].
	after := Symbol allInstances size.
	self assert: after equals: before.
	"and Symbol class>>lookup: is the mechanism, on its own"
	self assert: (Symbol lookup: 'addNumbers') == #addNumbers.
	self assert: (Symbol lookup: 'zzNoSuchSymbolHasEverBeenMadeZz') isNil.
	self assert: Symbol allInstances size equals: before
]

{ #category : 'tests' }
RestServerTest >> testALongNumberInAFormIsNotRead [
	"Bugs4 NUMBERS-2, and the other half of Bugs3 B53.  Every non-string
	 multipart form field went through asNumber, which reads arbitrarily
	 long digit strings quadratically -- four thousand nines cost twelve
	 SECONDS of a worker -- and injsonFrom: runs BEFORE dispatch: reaches
	 the login check, so an unauthenticated client could pin a worker for
	 as long as it liked in a body bounded only by maxRequestBytes at
	 64 MB.  The caps are the JSON parser's own two numbers, 256 digits
	 and an exponent of 400; a field over either stays the String it
	 arrived as, which is what every unrecognised form value already
	 becomes."
	| dispatcher started |
	dispatcher := RestDispatcher on: server.
	self assert: (dispatcher decodeFormValue: '42' named: 'n') equals: 42.
	self assert: (dispatcher decodeFormValue: '-1.5' named: 'n') equals: -1.5.
	self assert: (dispatcher decodeFormValue: '1e3' named: 'n') equals: 1000.0.
	self assert: RestDispatcher maxFormNumberDigits equals: JSONParser new maxDigits.
	"400 since Bugs5 NET-2/NET-3: past the Float range either way."
	self assert: RestDispatcher maxFormNumberExponent equals: 400.
	"At the cap and one past it.  The number AT the cap is read, and
	 reading it is the most work this server will do for one field."
	self assert: (dispatcher decodeFormValue:
		(String new: RestDispatcher maxFormNumberDigits withAll: $9) named: 'n') isNumber.
	self assert: (dispatcher decodeFormValue:
		(String new: RestDispatcher maxFormNumberDigits + 1 withAll: $9) named: 'n')
		equals: (String new: RestDispatcher maxFormNumberDigits + 1 withAll: $9).
	self assert: (dispatcher decodeFormValue: '1e1000000000' named: 'n')
		equals: '1e1000000000'.
	self assert: (dispatcher decodeFormValue: '1e-999999' named: 'n') equals: '1e-999999'.
	"and the cost of refusing is not the cost of doing it"
	started := Time millisecondClockValue.
	dispatcher decodeFormValue: (String new: 4000 withAll: $9) named: 'n'.
	self assert: Time millisecondClockValue - started < 2000
]

{ #category : 'tests' }
RestServerTest >> testAFormValueThatIsNotANumberStaysAString [
	"Bugs5 NET-5.  numberFrom: ended in `[aString asNumber] on: Error do:
	 [:e | aString]', and 1983's asNumber never raises: it answers nil for
	 text with no number in it and the numeric prefix of text with one.  A
	 username `ada' sent without the S prefix became nil and the login
	 failed.  A form value is a number when it is a JSON number, read the
	 way the JSON road into the same envelope reads it, and is otherwise
	 the String it arrived as."
	| dispatcher |
	dispatcher := RestDispatcher on: server.
	#('ada' '12abc' '0x10' '1/2' '16r1F' '2r101' '007' ' 1' '1 ' '-' '1.' '.5' '+1')
		do: [:each | self assert: (dispatcher decodeFormValue: each named: 'n') equals: each].
	self assert: (dispatcher decodeFormValue: '1e5' named: 'n') equals: 100000.
	self assert: (dispatcher decodeFormValue: '0' named: 'n') equals: 0.
	self assert: (dispatcher decodeFormValue: '-0.25e2' named: 'n') equals: -25.
	self assert: (dispatcher decodeFormValue: '0.1' named: 'n') equals: (JSONParser parse: '0.1')
]

{ #category : 'tests' }
RestServerTest >> testIdleTimeIsNotOnTheWallClock [
	"Bugs5 NET-6.  A session's idle time was Time totalSeconds, which is
	 local time: at spring forward every session was an hour idler than it
	 was and the purge logged everybody out, and at fall back idle times
	 went negative for an hour.  It is measured on the monotonic clock
	 now, which no daylight-saving rule, operator or NTP step moves.  (The
	 jump itself needs a TZ rule set before the process starts, which is
	 more than a test case can arrange; the clock is what it can check.)"
	| user now |
	user := RestUserData username: 'x' password: 'y' userId: 1.
	now := Time millisecondClockValue // 1000.
	self assert: (user lastAccess - now) abs <= 1.
	self assert: (user secondsSinceAccess between: 0 and: 1).
	user touch.
	self assert: (user lastAccess - (Time millisecondClockValue // 1000)) abs <= 1
]

{ #category : 'tests' }
RestServerTest >> testTheLogTakesNoControlCharactersFromTheClient [
	"Bugs4 NET-6.  _class and _method are whatever a stranger put in the
	 request, and the log line interpolated them raw: a CR forges a whole
	 line into the operator's record, and an ANSI escape does what it says
	 to the terminal of whoever is tailing it.  Everything outside
	 printable ASCII becomes an escape, which keeps the line one line and
	 keeps what was actually sent readable."
	| dispatcher esc |
	dispatcher := RestDispatcher on: server.
	esc := String with: (Character value: 27).
	self assert: (dispatcher forLog: 'services.Adder') equals: 'services.Adder'.
	self assert: (dispatcher forLog: 'a', (String with: (Character value: 13) with: (Character value: 10)), 'b')
		equals: 'a\x0d\x0ab'.
	self assert: (dispatcher forLog: esc, '[2J') equals: '\x1b[2J'.
	self assert: (dispatcher forLog: (String with: (Character value: 233)))
		equals: '\xe9'.
	self assert: (dispatcher forLog: nil) equals: '<nil>'.
	"and it is bounded, because the field is the client's and the log is not"
	self assert: (dispatcher forLog: (String new: 400 withAll: $a)) size equals: 203
]

{ #category : 'tests' }
RestServerTest >> testAReplyThatCannotBeWrittenIsStillAnEnvelope [
	"Bugs4 NET-7.  Some values fail only when the reply is encoded -- a
	 Float that is a NaN or an infinity, which JSON has no spelling for --
	 and that failure happened INSIDE the trap meant to turn a failure into
	 an error envelope, so failure: re-encoded the same broken document and
	 raised again.  The second failure had no handler left and the client
	 got HTTP 500 with no JSON at all, where the front end reads _Success
	 and not the status.  The fallback carries the framework's four names
	 and nothing of the service's, since the service's values are what
	 could not be written."
	| reply raw |
	server start.
	raw := self postRaw: (JSONObject new at: '_class' put: 'services.Failing';
		at: '_method' put: 'unwritable'; yourself) asJsonString
		contentType: 'application/json'.
	self assert: (raw at: 1) equals: 'HTTP/1.1 200 OK'.
	reply := JSONObject fromString: (raw at: 3).
	self deny: (reply booleanAt: '_Success').
	self assert: (reply integerAt: '_ErrorCode') equals: -1.
	self assert: (reply stringAt: '_ErrorMessage') notNil.
	self deny: (reply includesKey: 'value').
	"A structure that contains itself fails in the same place, which is
	 checked without a server because a document 512 levels deep is the
	 most expensive thing in this suite to write."
	self should: [ | inner |
		inner := JSONObject new.
		inner at: 'self' put: inner.
		inner asJsonString] raise: JSONError.
	"and the server is still serving afterwards"
	self assert: ((self call: 'services.Adder' method: 'addNumbers'
		with: [:j | j at: 'num1' put: 1; at: 'num2' put: 2]) integerAt: 'num3') equals: 3
]

{ #category : 'tests' }
RestServerTest >> testOneRequestAtATimePerSession [
	"Bugs4.  Two requests carrying one _uuid ran in parallel on two
	 workers and raced whatever the application kept in the session:
	 read, change, write back is the shape every session store has, and
	 RestUserData's own Mutex makes each ACCESS atomic without making the
	 sequence so.  services.Secret's bump reads the counter, yields, and
	 writes it back, which loses every increment but one without the
	 session lock and none with it.  Four at once and not forty: the race
	 is lost on the first pair, and every request here is spent out of the
	 bytecode budget the whole -tests run shares."
	| uuid promises |
	server requireAuthentication: true.
	server start.
	uuid := self login.
	promises := (1 to: 4) collect: [:i |
		Processor forkParallel: [
			(self call: 'services.Secret' method: 'bump' with: [:j | j at: '_uuid' put: uuid])
				booleanAt: '_Success']].
	promises do: [:p | self assert: p value].
	self assert: ((self call: 'services.Secret' method: 'count' with: [:j | j at: '_uuid' put: uuid])
		integerAt: 'count') equals: 4
]

{ #category : 'tests' }
RestServerTest >> testTheSessionTableHasACeiling [
	"Bugs4.  Sessions left the table only by a logout or by the purge that
	 runs once a minute, so a client logging in over and over grew it by
	 one entry a call for as long as it liked -- and on a server with no
	 authentication required that is a request carrying no credentials at
	 all.  The ceiling first sweeps the idle ones, which is the purge
	 brought forward; only a table still full after that refuses, and it
	 refuses the NEW login rather than evicting somebody else's session,
	 because evicting is how a flood logs the real users out."
	| cache |
	cache := RestUserCache new.
	self assert: cache maxUsers equals: 10000.
	cache maxUsers: 3.
	1 to: 3 do: [:i | self assert: (cache newUser: 'u', i printString password: 'p' userId: i) notNil].
	self assert: cache size equals: 3.
	self should: [cache newUser: 'over' password: 'p' userId: 4] raise: RestError.
	self assert: cache size equals: 3.
	"An idle session is swept to make room rather than refusing."
	cache inactiveSeconds: -1.
	self assert: (cache newUser: 'fresh' password: 'p' userId: 5) notNil.
	self assert: cache size equals: 1.
	"and the server passes its own setting through"
	self assert: (RestServer new maxSessions: 7; yourself) userCache maxUsers equals: 7
]

{ #category : 'tests' }
RestServerTest >> testCheckingAServicesTimestampCostsNoDescriptor [
	"Bugs4 NET-2.  classFor: asks reloadIfChanged: on every request, which
	 asks TonelSource stampFrom:, which asks the file its modification
	 time and its size.  Primitive 130 opens a descriptor on demand for
	 both and caches it in the File; nothing finalizes a File, so the
	 server leaked one descriptor per REQUEST and died of EMFILE after
	 about a thousand of them on a host with the usual `ulimit -n 1024' --
	 and the accept loop died with it (NET-1).  The descriptor is the
	 File's own fd field, which is what this reads: it held a number after
	 the question was asked and holds nil now.  Tested here rather than in
	 lib/Tonel-Tests because the server is what asks, once per request,
	 for ever."
	| fd file |
	fd := PosixFile allInstVarNames indexOf: 'fd'.
	self assert: fd > 0.
	file := TonelSource fileFor: 'tests/rest-backend/services/Adder.class.st'.
	self assert: (TonelSource stampFrom: file) notNil.
	self assert: (file instVarAt: fd) isNil.
	"and the answer is still the file's time and its size"
	file := TonelSource fileFor: 'tests/rest-backend/services/Adder.class.st'.
	self assert: ((TonelSource stampFrom: file) at: 1) isNumber.
	self assert: ((TonelSource stampFrom: file) at: 2) isNumber.
	self assert: (TonelSource fileFor: 'tests/rest-backend/services/NoSuch.class.st') isNil.
	"and a request through the server -- which asks this question on the
	 way to every service -- leaves the server serving.  One and not a
	 thousand: what a thousand would prove is that this machine's
	 descriptor limit is higher than a thousand, and the assertion above
	 proves the thing itself."
	server start.
	self assert: ((self call: 'services.Adder' method: 'addNumbers'
		with: [:j | j at: 'num1' put: 3; at: 'num2' put: 4]) integerAt: 'num3')
		equals: 7
]

{ #category : 'tests' }
RestServerTest >> testAUuidThatIsNotAStringIsNoSession [
	"Bugs5 NET-14.  _uuid is the client's, and a number or a true in it
	 reached isEmpty: an HTTP 500 from a dispatcher that promises always
	 200 and always JSON.  It names no session, as a missing one does."
	| reply |
	server requireAuthentication: true.
	server start.
	#(5 true 2.5) do: [:bogus |
		reply := self call: 'services.Adder' method: 'addNumbers'
			with: [:j | j at: '_uuid' put: bogus; at: 'num1' put: 1; at: 'num2' put: 2].
		self deny: (reply booleanAt: '_Success').
		self assert: (reply integerAt: '_ErrorCode') equals: 2.
		reply := self call: '' method: 'Logout' with: [:j | j at: '_uuid' put: bogus].
		self deny: (reply booleanAt: '_Success')].
	self assert: (server userCache findUser: 5) isNil.
	self assert: (server userCache findUser: '') isNil.
	self assert: (server userCache findUser: nil) isNil
]

{ #category : 'tests' }
RestServerTest >> testEveryLogLineIsOneLine [
	"Bugs5 NET-13.  Bugs4 NET-6 escaped the two fields the dispatcher
	 logs; every other line, the demo's upload line with the client's file
	 name in it among them, went to the log raw.  The escaping is where
	 every line is written now: HttpCodec class>>printableForLog:, which
	 RestLog and HttpServer>>log: both apply.  (What reaches standard
	 error is checked from outside, in test_serve_faults.)"
	| esc |
	esc := String with: (Character value: 27).
	self assert: (HttpCodec printableForLog: 'a.txt', (String with: (Character value: 13)), '2026 info: x', esc, '[2J')
		equals: 'a.txt\x0d2026 info: x\x1b[2J'.
	self assert: (HttpCodec printableForLog: 'plain text, ok') equals: 'plain text, ok'.
	self assert: (HttpCodec printableForLog: (String with: (Character value: 127) with: (Character value: 9)))
		equals: '\x7f\x09'
]

{ #category : 'tests' }
RestServerTest >> testManyUploadsAreCountedInLinearTime [
	"Bugs5 NET-15.  uploadFileCount asks partNamed: for _file-0, _file-1
	 ... and partNamed: walked the parts each time: 1,000 uploads took 6.5
	 seconds and 4,000 took 81.  By a dictionary built once, 2,000 are
	 counted in a few milliseconds.

	 Ten seconds, which is far short of the quadratic walk -- 2,000 files
	 would be half a minute of it on a plain build, and the sanitizers
	 interpret some fifty times slower -- and is the bound a thread
	 sanitizer build needs: it measures the count at just under five
	 seconds, where the four the bound used to be fell exactly one test
	 short of green in every profile that carries this suite."
	| crlf out body http request ms |
	crlf := self crlf.
	out := WriteStream on: (String new: 200000).
	0 to: 1999 do: [:i |
		out nextPutAll: '--B'; nextPutAll: crlf;
			nextPutAll: 'Content-Disposition: form-data; name="_file-'; print: i;
			nextPutAll: '"; filename="f'; print: i; nextPutAll: '.txt"'; nextPutAll: crlf; nextPutAll: crlf;
			nextPutAll: 'x'; nextPutAll: crlf].
	out nextPutAll: '--B--'; nextPutAll: crlf.
	body := out contents.
	http := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: t', crlf,
		'Content-Type: multipart/form-data; boundary=B', crlf,
		'Content-Length: ', body size printString, crlf, crlf, body.
	self assert: http parts size equals: 2000.
	request := RestRequest server: server httpRequest: http injson: JSONObject new outjson: JSONObject new.
	ms := Time millisecondsToRun: [self assert: request uploadFileCount equals: 2000].
	self assert: ms < 10000.
	self assert: (request uploadFileName: 1999) equals: 'f1999.txt'.
	"the first part of a name is the one answered, as it was"
	self assert: (http partNamed: '_file-0') fileName equals: 'f0.txt'.
	self assert: (http partNamed: '_file-2000') isNil
]
