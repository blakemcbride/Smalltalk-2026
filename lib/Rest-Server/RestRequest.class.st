"
Everything about one request that a service may want: the documents, the
connection, the user, the uploads, and the two ways out.

This is Kiss's ProcessServlet as the service sees it.  One per request, made
by the dispatcher, handed to the service as its `request' variable, and
forgotten when the response is written.
"
Class {
	#name : 'RestRequest',
	#superclass : 'Object',
	#instVars : [ 'server', 'httpRequest', 'injson', 'outjson', 'db', 'userData', 'binaryData', 'connectionReleased', 'service' ],
	#category : 'Rest-Server'
}

{ #category : 'instance creation' }
RestRequest class >> server: aServer httpRequest: anHttpRequest injson: in outjson: out [
	^self new setServer: aServer httpRequest: anHttpRequest injson: in outjson: out
]

{ #category : 'private' }
RestRequest >> setServer: aServer httpRequest: anHttpRequest injson: in outjson: out [
	server := aServer.
	httpRequest := anHttpRequest.
	injson := in.
	outjson := out.
	connectionReleased := false
]

{ #category : 'private' }
RestRequest >> db: aConnection [
	db := aConnection
]

{ #category : 'private' }
RestRequest >> service: aRestService [
	"The service this request's connection was lent to, as its db:
	 RestService>>setInjson:outjson:db:request: says so.  closeConnection:
	 takes the connection back from it as well as from me (Bugs11 SIDE-8)."
	service := aRestService
]

{ #category : 'private' }
RestRequest >> userData: aRestUserData [
	userData := aRestUserData
]

{ #category : 'accessing' }
RestRequest >> server [
	^server
]

{ #category : 'accessing' }
RestRequest >> httpRequest [
	^httpRequest
]

{ #category : 'accessing' }
RestRequest >> injson [
	^injson
]

{ #category : 'accessing' }
RestRequest >> outjson [
	^outjson
]

{ #category : 'accessing' }
RestRequest >> db [
	"The request's database connection, or nil when there is no database
	 or the service released it."
	^db
]

{ #category : 'accessing' }
RestRequest >> userData [
	"The logged-in user, or nil."
	^userData
]

{ #category : 'accessing' }
RestRequest >> environment [
	"The server's environment: what its configuration file said."
	^server environment
]

{ #category : 'accessing' }
RestRequest >> environmentAt: aKey [
	"One setting from the configuration file, or nil: what a service reads
	 its own settings with -- Kiss's MainServlet.getEnvironment(name)."
	^server environmentAt: aKey
]

{ #category : 'accessing' }
RestRequest >> remoteAddress [
	^httpRequest remoteAddress
]

{ #category : 'testing' }
RestRequest >> isLoggedIn [
	^userData notNil
]

{ #category : 'login' }
RestRequest >> requireLogin [
	userData isNil ifTrue: [RestLoginRequiredError new signal: 'login required'].
	^userData
]

{ #category : 'uploads' }
RestRequest >> uploadFileCount [
	"How many files came with the request: parts named _file-0, _file-1..."
	| n |
	n := 0.
	[(httpRequest partNamed: '_file-', n printString) notNil] whileTrue: [n := n + 1].
	^n
]

{ #category : 'uploads' }
RestRequest >> uploadPart: anIndex [
	"The part for upload anIndex, counting from 0; raises if there is none."
	| part |
	part := httpRequest partNamed: '_file-', anIndex printString.
	part isNil ifTrue: [RestUserError new signal: 'no upload number ', anIndex printString].
	^part
]

{ #category : 'uploads' }
RestRequest >> uploadFileName: anIndex [
	"The file's name with no directory in it, or nil when the client sent
	 none that can be used: HttpPart>>fileName, which says why (Bugs08
	 NET-25).  Safe to put after a directory of the service's choosing;
	 the client's text as it came is (self uploadPart: anIndex)
	 rawFileName, which is not."
	^(self uploadPart: anIndex) fileName
]

{ #category : 'uploads' }
RestRequest >> uploadContentType: anIndex [
	^(self uploadPart: anIndex) contentType
]

{ #category : 'uploads' }
RestRequest >> uploadBytes: anIndex [
	"The file's bytes, as a String."
	^(self uploadPart: anIndex) body
]

{ #category : 'uploads' }
RestRequest >> saveUploadFile: anIndex to: aPath [
	"Write upload anIndex to aPath, bytes as they came.  aPath is used as
	 given: build it from uploadFileName:, never from rawFileName."
	| dir name stream |
	dir := FileDirectory directoryFromName: aPath setFileName: [:n | name := n].
	stream := dir file: name.
	[stream nextPutAll: (self uploadBytes: anIndex); shorten] ensure: [stream close]
]

{ #category : 'binary' }
RestRequest >> returnBinary: aString [
	"Send these bytes after the JSON reply, as application/octet-stream:
	 what a file download is."
	binaryData := aString
]

{ #category : 'binary' }
RestRequest >> binaryData [
	^binaryData
]

{ #category : 'binary' }
RestRequest >> isBinaryReturn [
	^binaryData notNil
]

{ #category : 'database' }
RestRequest >> closeConnection: success [
	"Finish with the database before the method returns: commit (true) or
	 roll back (false), and hand the connection back to the pool.  The
	 dispatcher then commits nothing.

	 And the service's own db is cleared with mine (Bugs11 SIDE-8).  The
	 dispatcher sets both before the service's method runs, and this
	 cleared only mine: a service that went on after handing its
	 connection back still had it in db, which it reads as a variable, and
	 the pool may already have lent it to another request -- so a later
	 `db execute:' in the same method wrote inside somebody else's
	 transaction, which that request then committed or rolled back as its
	 own, and two processes used one connection at once, which
	 lib/Database does not allow.  The docs asked the service to set db to
	 nil itself, as the demo's OllamaQuery>>releaseDatabase did; one that
	 forgot was the fault.  Now a use of db after this is a
	 MessageNotUnderstood sent to nil, inside the service's own request,
	 and the connection is out of its reach."
	| connection |
	db isNil ifTrue: [^self].
	success ifTrue: [db commit] ifFalse: [db rollback].
	connection := db.
	server releaseConnection: connection.
	db := nil.
	service isNil ifFalse: [service connectionHandedBack: connection].
	connectionReleased := true
]

{ #category : 'database' }
RestRequest >> closeConnection [
	"Hand the connection back without keeping its work: closeConnection:
	 false, which rolls back.

	 It handed the connection back without committing or rolling back, and
	 the pooled connections run with autocommit off, so the connection went
	 into the pool in the middle of a transaction, and the next request to
	 draw it -- anybody's -- started inside it: that request's commit kept
	 this one's writes and its rollback threw them away, and a read made
	 here kept SQLite's lock, so a write on another connection was refused
	 `database is locked' (Bugs11 NET-3).  The pool now rolls back whatever
	 comes back (RestConnectionPool>>readyToLend:), and this says so
	 itself, the way that undoes nothing a request did not mean to lose:
	 work it meant to keep it commits first, or sends closeConnection:
	 true.  The service's own db is nil afterwards, as mine is, since the
	 pool may already have lent the connection to another request (Bugs11
	 SIDE-8; see closeConnection:)."
	^self closeConnection: false
]

{ #category : 'database' }
RestRequest >> connectionReleased [
	^connectionReleased
]
