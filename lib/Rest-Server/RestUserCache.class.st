"
The logged-in users, by uuid, and the process that forgets the idle ones.

Kiss keeps this in static fields of UserCache; here it is an object the server
owns, with one Mutex over the table -- reads too -- and a purge process the
server starts and stops.  A user idle for longer than inactiveSeconds is
removed on the next purge, and the application's logout handler, if it set
one, is told.

AND THERE IS A CEILING ON HOW MANY.  Kiss has none, and neither did this:
sessions were removed only by a logout or by the purge that runs once a
minute, so a client logging in over and over -- which on a server with no
authentication required is one request with no credentials at all -- grew the
table by one entry a call for as long as it liked, and the entries it made
were young enough that no purge would take them.  maxUsers stops that at ten
thousand.  Reaching it first sweeps the idle ones, which is the purge brought
forward rather than a new rule; only a table still full after that refuses,
and it refuses the new login rather than evicting somebody else's session,
because evicting is how a flood logs the real users out.
"
Class {
	#name : 'RestUserCache',
	#superclass : 'Object',
	#instVars : [ 'table', 'lock', 'inactiveSeconds', 'logoutHandler', 'purging', 'maxUsers', 'purgeGeneration', 'purgeDelay' ],
	#category : 'Rest-Server'
}

{ #category : 'initialization' }
RestUserCache >> initialize [
	table := Dictionary new.
	lock := Mutex new.
	inactiveSeconds := 3600.
	maxUsers := 10000.
	purging := false
]

{ #category : 'configuration' }
RestUserCache >> inactiveSeconds: anInteger [
	inactiveSeconds := anInteger
]

{ #category : 'configuration' }
RestUserCache >> inactiveSeconds [
	^inactiveSeconds
]

{ #category : 'configuration' }
RestUserCache >> maxUsers: anInteger [
	"How many sessions may be held at once.  See the class comment."
	maxUsers := anInteger
]

{ #category : 'configuration' }
RestUserCache >> maxUsers [
	^maxUsers
]

{ #category : 'configuration' }
RestUserCache >> logoutHandler: aBlockOrNil [
	"Evaluated with the RestUserData of every user this forgets."
	logoutHandler := aBlockOrNil
]

{ #category : 'users' }
RestUserCache >> newUser: aName password: aPassword userId: anId [
	"Log a user in: answer their RestUserData, with a fresh uuid.

	 Raises a RestLogError when the table is full -- see the class comment.
	 The idle sweep is tried first and outside the lock's second look, so
	 the common case is one critical section and no sweep at all."
	| user |
	user := RestUserData username: aName password: aPassword userId: anId.
	(lock critical: [table size >= maxUsers]) ifTrue: [
		self purgeOld.
		(lock critical: [table size >= maxUsers]) ifTrue: [
			RestLog error: 'the session table is full at ', maxUsers printString,
				': refusing a login'.
			^RestLogError new signal: 'Too many sessions are open; try again later.']].
	lock critical: [table at: user uuid put: user].
	^user
]

{ #category : 'users' }
RestUserCache >> findUser: aUuid [
	"The user with that uuid, or nil -- for a nil or empty uuid too, and
	 for one that is not a String at all.  _uuid is whatever the client put
	 in its document, and a number or a true there reached isEmpty: a
	 MessageNotUnderstood, an HTTP 500 and a log line, from a dispatcher
	 whose promise is always 200 and always JSON (Bugs5 NET-14).  A uuid
	 that is not a String names no session, which is what nil says."
	(aUuid isString and: [aUuid notEmpty]) ifFalse: [^nil].
	^lock critical: [table at: aUuid ifAbsent: [nil]]
]

{ #category : 'users' }
RestUserCache >> removeUser: aUuid [
	"Log the user out.  Answer the RestUserData, or nil if there was none.

	 The user is taken with at:ifAbsent: and the key removed after, rather
	 than taken from what removeKey:ifAbsent: answers: under this library
	 that is 1983's answer, the Association removed, and under Pharo the
	 value, so the one line handed an explicit Logout's handler `uuid ->
	 aRestUserData' where the idle purge hands it the RestUserData -- a
	 handler written as logoutHandler: says, `[:user | user username]',
	 raised MessageNotUnderstood on every Logout, and the client was told
	 its Logout failed although the session had gone (Bugs10 KERNA-2)."
	| user |
	user := lock critical: [ | found |
		found := table at: aUuid ifAbsent: [nil].
		found notNil ifTrue: [table removeKey: aUuid ifAbsent: [nil]].
		found].
	(user notNil and: [logoutHandler notNil]) ifTrue: [logoutHandler value: user].
	^user
]

{ #category : 'users' }
RestUserCache >> size [
	^lock critical: [table size]
]

{ #category : 'purging' }
RestUserCache >> purgeOld [
	"Forget every user idle for longer than inactiveSeconds.  The handler
	 runs outside the lock: it is the application's code."
	| gone |
	gone := lock critical: [ | old |
		old := table values select: [:u | u secondsSinceAccess > inactiveSeconds].
		old do: [:u | table removeKey: u uuid ifAbsent: [nil]].
		old].
	logoutHandler notNil ifTrue: [gone do: [:u | logoutHandler value: u]].
	^gone size
]

{ #category : 'purging' }
RestUserCache >> startPurging [
	"A process that purges once a minute until stopPurging.

	 ONE PURGER, HOWEVER QUICKLY THE SERVER IS RESTARTED (Bugs08 NET-24).
	 stopPurging only cleared a flag, which the purger read when its
	 minute was up; a start inside that minute set the flag again before
	 it looked, so the old purger carried on and the new one ran beside
	 it -- one more live process, its Delay always armed, for every quick
	 stop and start of an in-image server, for the life of the image.
	 Each purger now has a generation of its own and runs only while it
	 is the current one, and stopPurging both moves the generation on and
	 wakes the purger from its Delay, so it is gone at once rather than a
	 minute later.  The generation and the Delay are read and written
	 under the table's lock, so a stop that lands between the purger
	 making its Delay and waiting on it still reaches it: see
	 waitToPurge:."
	| generation |
	generation := lock critical: [
		purging == true
			ifTrue: [nil]
			ifFalse: [
				purging := true.
				purgeGeneration := (purgeGeneration ifNil: [0]) + 1]].
	generation isNil ifTrue: [^self].
	[[self waitToPurge: generation] whileTrue: [
		[self purgeOld] on: Error do: [:e | RestLog error: 'purge: ', e messageText]]] fork
]

{ #category : 'purging' }
RestUserCache >> stopPurging [
	"End the purger, now: see startPurging."
	| delay |
	delay := lock critical: [ | d |
		purging := false.
		purgeGeneration := (purgeGeneration ifNil: [0]) + 1.
		d := purgeDelay.
		purgeDelay := nil.
		d].
	"Signalled rather than disabled, for the reason Socket>>wait:on:timeout:
	 gives: a signal before the purger reaches its wait is banked, and the
	 wait returns at once."
	delay isNil ifFalse: [delay delaySemaphore signal]
]

{ #category : 'purging' }
RestUserCache >> waitToPurge: aGeneration [
	"Wait one purge interval, and answer whether the purger of aGeneration
	 is still the one to purge.  The Delay is made known to stopPurging
	 before the wait, under the lock, and only while the generation is
	 current; one that stopPurging has already passed is not waited on."
	| delay current |
	delay := Delay forMilliseconds: self purgeMilliseconds.
	current := lock critical: [
		purgeGeneration = aGeneration
			ifTrue: [purgeDelay := delay. true]
			ifFalse: [false]].
	current ifFalse: [^false].
	delay wait.
	^lock critical: [purgeGeneration = aGeneration]
]

{ #category : 'purging' }
RestUserCache >> purgeMilliseconds [
	"How long between purges: a minute, as Kiss's UserCache."
	^60000
]
