"
One logged-in user: who they are, the uuid the front end sends with every
request, when they were last heard from, when the application last agreed
they may stay, and whatever the application wants to keep beside them.

Shared between every request that user makes, which on this system means
between workers; the last-access time is one word and a torn read is
impossible, but the application's own data is a Dictionary and takes a Mutex
for every access.

AND ONE REQUEST AT A TIME PER SESSION.  critical: is a SECOND lock, held by
the dispatcher for the whole of a request that carries this session's uuid,
so that two requests bearing one _uuid run one after the other instead of at
once on two workers.  Bugs4 found that they did not: `session at: #cart' read,
changed and written back by two requests in parallel is the ordinary
read-modify-write race, and every application that keeps anything in a
session writes that shape.  The data lock alone cannot fix it -- it makes each
access atomic and the SEQUENCE of accesses is what has to be.

The two locks are separate and neither is reentrant, which is why they must
be: a service running inside critical: reaches at: and at:put:, and one
Mutex would deadlock the first time it did.  The order is always this lock
first, then the data lock, and nothing takes them the other way round.
"
Class {
	#name : 'RestUserData',
	#superclass : 'Object',
	#instVars : [ 'username', 'password', 'userId', 'uuid', 'lastAccess', 'lastChecked', 'data', 'lock', 'requestLock' ],
	#category : 'Rest-Server'
}

{ #category : 'instance creation' }
RestUserData class >> username: aName password: aPassword userId: anId [
	^self new setUsername: aName password: aPassword userId: anId
]

{ #category : 'private' }
RestUserData >> setUsername: aName password: aPassword userId: anId [
	username := aName.
	password := aPassword.
	userId := anId.
	uuid := RestUuid new.
	lastAccess := self clockSeconds.
	lastChecked := lastAccess.
	data := Dictionary new.
	lock := Mutex new.
	requestLock := Mutex new
]

{ #category : 'data' }
RestUserData >> critical: aBlock [
	"aBlock with this session held: one request at a time for this uuid.
	 See the class comment for why this is not the data lock."
	^requestLock critical: aBlock
]

{ #category : 'accessing' }
RestUserData >> username [
	^username
]

{ #category : 'accessing' }
RestUserData >> password [
	^password
]

{ #category : 'accessing' }
RestUserData >> userId [
	^userId
]

{ #category : 'accessing' }
RestUserData >> uuid [
	^uuid
]

{ #category : 'accessing' }
RestUserData >> lastAccess [
	"Seconds on clockSeconds' scale: comparable with another lastAccess
	 and with clockSeconds, and not a time of day.  See clockSeconds."
	^lastAccess
]

{ #category : 'private' }
RestUserData >> clockSeconds [
	"Whole seconds on the monotonic clock, which is what an idle time is
	 measured against.

	 NOT THE WALL CLOCK.  This was Time totalSeconds, which is LOCAL time,
	 and local time jumps twice a year wherever daylight saving is kept
	 (Bugs5 NET-6).  At spring forward every session looked an hour idler
	 than it was, so RestUserCache's purge dropped every one of them at
	 once -- the demo's userInactiveSeconds is 900 -- and everybody was
	 logged out.  At fall back the idle times went NEGATIVE for an hour,
	 so idle sessions were not purged and RestDispatcher's two-minute
	 re-check, which is what logs out a user who has been disabled, did not
	 run.  UTC would cure daylight saving and still move when an operator
	 or NTP steps the clock; the millisecond clock does not move for
	 anything, and a difference between two readings of it is the only
	 thing this class ever asks."
	^Time millisecondClockValue // 1000
]

{ #category : 'accessing' }
RestUserData >> touch [
	lastAccess := self clockSeconds
]

{ #category : 'accessing' }
RestUserData >> secondsSinceAccess [
	^self clockSeconds - lastAccess
]

{ #category : 'accessing' }
RestUserData >> noteLoginChecked [
	"The application's Login class>>checkLogin:request: has just agreed
	 that this user may stay.  A login is such an agreement, so this
	 starts out as the time the session was made.

	 A SECOND TIMESTAMP, NOT lastAccess (Bugs08 NET-17).  The two-minute
	 re-check was gated on secondsSinceAccess, the time since the last
	 REQUEST, which every request resets: a session used at least every
	 two minutes was never re-checked at all, so a user disabled,
	 deleted or given a new password stayed logged in for as long as
	 the tab kept polling.  lastAccess measures idleness, for the purge;
	 this measures how long the application's last word has stood.
	 One word, written under the session's request lock, as the
	 dispatcher holds it for the whole of a request."
	lastChecked := self clockSeconds
]

{ #category : 'accessing' }
RestUserData >> secondsSinceLoginCheck [
	"Seconds since the login, or since the application last agreed in
	 checkLogin:request: that this user may stay, whichever is later;
	 see noteLoginChecked.

	 NEVER CHECKED IS CHECKED NOW (Bugs08 NET-28).  lastChecked came with
	 NET-17, and a session made before the class gained it -- a running
	 server given a newer Rest-Server by a Browser edit or a Tonel reload
	 keeps the users already logged in -- has it nil: the subtraction
	 raised, and that user's next request failed in RestDispatcher where
	 it should have been checked.  Nil is the application never having
	 said this user may stay, so the answer is longer than any interval:
	 the login is checked at the next request, which sets the stamp."
	| checked |
	checked := lastChecked.
	checked isNil ifTrue: [^SmallInteger maxVal].
	^self clockSeconds - checked
]

{ #category : 'data' }
RestUserData >> at: aKey [
	"What the application kept under aKey, or nil."
	^lock critical: [data at: aKey ifAbsent: [nil]]
]

{ #category : 'data' }
RestUserData >> at: aKey put: aValue [
	^lock critical: [data at: aKey put: aValue]
]

{ #category : 'data' }
RestUserData >> removeKey: aKey [
	"Forget what the application kept under aKey.  Answer it, as at:
	 would have, or nil.  Not the answer of removeKey:ifAbsent:, which is
	 the Association removed under this library's 1983 Dictionary and the
	 value under Pharo's, so `d removeKey: 'k'' answered 'k'->5 where
	 `d at: 'k'' answered 5 (Bugs10 KERNA-2)."
	^lock critical: [ | value |
		value := data at: aKey ifAbsent: [nil].
		data removeKey: aKey ifAbsent: [nil].
		value]
]

{ #category : 'printing' }
RestUserData >> printOn: aStream [
	aStream nextPutAll: 'RestUserData '; nextPutAll: username printString
]
