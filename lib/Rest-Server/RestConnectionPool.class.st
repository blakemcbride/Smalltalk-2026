"
Open database connections, one handed to each request and taken back after.

lib/Database opens one connection per process and has no pool, because that
is the right shape for a program; a server that opened a connection per
request would spend more time connecting than querying.  So this opens a few
at start and keeps them in a SharedQueue: acquire takes one, blocking when
every connection is out -- which bounds the number of requests inside the
database at once to the pool's size -- and release: puts it back.  A
connection is in exactly one request at a time, which is the contract
DbConnection asks for.

A connection that is no longer a connection to anything is closed and
replaced rather than put back, so one broken connection does not poison the
requests after it: release: asks the driver whether the server is still
there (DbConnection>>isAlive), since a connection the server dropped
mid-request answers isOpen true for as long as the object lives, and before
it was asked only that (Bugs6 FILES-8).

A connection goes back with no transaction open.  release: rolls back what
the request left uncommitted before it asks, so whatever path a connection
comes back by, the next request does not start inside another's transaction
(Bugs11 NET-3: see readyToLend:).

The pool never shrinks.  What goes back into the queue for a broken
connection is a PLACE: the pool itself, standing for a connection to be
opened by the next acquire that draws it, and put back again by that
acquire when the database is down.  The replacement was once opened by
release: at once, and when it could not be the failure was logged and the
pool was one connection smaller for the rest of the server's life, and at
zero every request waited for ever on an empty queue, long after the
database was back; the place first went back only for a replacement that
could not be opened.  Now it goes back always, in the same section that
takes the broken one off the lent ones, with nothing that can be refused
between (Bugs10 SIDE-33: see release:).  And acquire
waits for waitSeconds at most, thirty by default, then refuses the request
with a RestLogError -- a line in the log, not a request that never answers.

CLOSING IS FOR GOOD, AND A CONNECTION OUT AT THE TIME IS CLOSED WHEN IT COMES
BACK.  closeAll closes what is in the queue; a connection lent to a request
still running is closed by release: when that request hands it back, and an
acquire after the close -- or one waiting when it came -- is refused with a
RestLogError rather than given a connection.  Before, closeAll drained the
queue and nothing else, and RestServer>>stop dropped the pool the moment the
listener closed: a request in flight committed, then its ensure: sent
release: to nil, and the MessageNotUnderstood that escaped turned a
committed request into an HTTP 500 -- the reply that tells a client to try
again what it has already done -- while its connection stayed open for the
life of the image (Bugs07 NET-10).  The pool knows the connections it has
lent, so release: also closes one this pool never lent: a request that
outlived a stop hands its connection to the server's NEXT pool after a
restart, which must not take it in.
"
Class {
	#name : 'RestConnectionPool',
	#superclass : 'Object',
	#instVars : [ 'connectionString', 'queue', 'size', 'waitSeconds', 'lock', 'lent', 'closed' ],
	#category : 'Rest-Server'
}

{ #category : 'instance creation' }
RestConnectionPool class >> on: aConnectionString size: anInteger [
	^self new setConnectionString: aConnectionString size: anInteger
]

{ #category : 'private' }
RestConnectionPool >> setConnectionString: aString size: anInteger [
	connectionString := aString.
	size := anInteger max: 1.
	waitSeconds := 30.
	queue := SharedQueue new.
	"Which connections are out, and whether the pool is closed: written
	 together, under lock, so that a connection is never put back into a
	 pool closeAll has already emptied."
	lock := Mutex new.
	lent := IdentitySet new.
	closed := false
]

{ #category : 'opening' }
RestConnectionPool >> open [
	"Open every connection now, so a server that cannot reach its database
	 says so at start rather than at the first request.

	 All or none (Bugs08 NET-22).  When the k-th open raises -- a server
	 database at its connection limit, a network that drops part way --
	 the k - 1 already open were left in the queue, and the error went to
	 a caller that had no pool to close: closeAll here closes them and
	 marks the pool closed before the error goes on.

	 And each connection is closed if it is cut short on its way into the
	 queue (Bugs10 SIDE-33).  closeAll closes what is IN the queue, and
	 the queue's nextPut: is a send the VM can refuse with an OutOfMemory
	 or a RecursionDepthExceeded after DbConnection open: has answered: the
	 connection was then open in the VM and held by nothing, one of its
	 sixty-four for good -- three in a sweep of ninety-one depths around a
	 call ceiling.  The open is made inside a protection set up before it,
	 which closes what it holds; the assignment is a store, not a send."
	[size timesRepeat: [ | made |
		made := nil.
		[made := DbConnection open: connectionString.
		 queue nextPut: made.
		 made := nil]
			ifCurtailed: [made == nil ifFalse: [self close: made]]]]
		ifCurtailed: [self closeAll]
]

{ #category : 'opening' }
RestConnectionPool >> closeAll [
	"Close the connections that are in, and mark the pool closed for good:
	 each one still lent is closed when it is released, and every acquire
	 from now on is refused -- see the class comment.  The mark that
	 refuses is put in the queue as well, so that an acquire already
	 waiting there for a connection is woken and refused now, not after
	 waitSeconds.  The closes themselves happen after the lock is given
	 back: a driver's close can take as long as the server takes to
	 answer it."
	| idle |
	idle := OrderedCollection new.
	lock critical: [ | c |
		closed ifFalse: [
			closed := true.
			[(c := queue nextOrNil) notNil] whileTrue: [idle add: c].
			queue nextPut: self closedMark]].
	idle do: [:each | (each == self or: [each == self closedMark]) ifFalse: [self close: each]]
]

{ #category : 'accessing' }
RestConnectionPool >> isClosed [
	^closed
]

{ #category : 'accessing' }
RestConnectionPool >> lentCount [
	"How many connections are out in requests now."
	^lock critical: [lent size]
]

{ #category : 'accessing' }
RestConnectionPool >> size [
	^size
]

{ #category : 'accessing' }
RestConnectionPool >> available [
	"How many connections are in, counting a place to be filled as one;
	 none once the pool is closed."
	^closed ifTrue: [0] ifFalse: [queue size]
]

{ #category : 'accessing' }
RestConnectionPool >> waitSeconds [
	"How long acquire waits for a connection before it refuses."
	^waitSeconds
]

{ #category : 'accessing' }
RestConnectionPool >> waitSeconds: aNumber [
	waitSeconds := aNumber
]

{ #category : 'using' }
RestConnectionPool >> acquire [
	"A connection, waiting for one if every one is out -- for waitSeconds,
	 after which the request is refused rather than left waiting for ever.
	 A place in the queue that holds no connection (see replace:) is
	 filled here, so a database that was unreachable when a connection
	 broke is tried again by the next request, not never.  A closed pool
	 refuses, and a connection taken as it closed is closed rather than
	 handed out: see the class comment.

	 What is drawn from the queue goes back on every way out but the one
	 that hands it out (Bugs10 SIDE-8).  Between the draw and the lend
	 were a send of closedMark, the reopen of a place, the closure and
	 send of lock critical: and lent add:, which grows the set, and an
	 OutOfMemory the VM told at any of them took the connection out of
	 the pool for good: in no queue, in no lent set, and not in the
	 caller's hands, so its ensure: (RestServer>>withConnectionDo:) had
	 nothing to give back.  (A RecursionDepthExceeded does not reach the
	 window: the wait in the queue goes deeper than anything after it,
	 and a sweep of depths around the ceiling lost nothing.)  Under a
	 sweep that fills the table and then acquires and gives back in a
	 loop, 8 of 40 trials lost one of the pool's two connections, and at
	 poolSize such losses every request waited waitSeconds and was
	 refused.  So the draw is made inside an ifCurtailed:, held says what
	 the pool is owed, and the unwind block gives it back (giveBack:)
	 unless the lend has cleared it.  A refusal gives back what it drew
	 before the error goes out -- a place or the closed mark, as before,
	 so that an asker waiting behind this one is woken now and not once
	 the error has been handled -- and does it inside an unwind block of
	 its own, which the VM does not tell OutOfMemory or refuse at the
	 depth ceiling (Bugs10 SIDE-1), clearing held there first: an error
	 that lands before that block exists leaves held for the
	 ifCurtailed:, and one inside giveBack: itself loses the place rather
	 than putting it in the queue twice, where two askers would be lent
	 the one connection.  An ifCurtailed: and not an ensure:, because the
	 lend is the path every request takes and an ensure:'s normal path
	 runs its block through runUnwindBlock: 20,000 acquires and releases
	 over SQLite took 7% longer through one.  After the lend, held is nil
	 and nothing but stores and a return stand between the connection and
	 the caller: refusal is asked with ==, not isNil, which would be a
	 send."
	| held reason refusal connection |
	[held := queue nextWithin: (waitSeconds * 1000) rounded ifNone: [nil].
	 held == nil
		ifTrue: [
			refusal := 'every database connection was busy for ',
				waitSeconds printString, ' seconds']
		ifFalse: [
			held == self closedMark
				ifTrue: [
					"Back for whoever waits next, who is refused the same
					 way: giveBack: puts it in the queue."
					refusal := self closedMessage]
				ifFalse: [
					held == self ifTrue: [
						"A place: a connection to be opened for it.  When it
						 cannot be, the place goes back, so the pool is not
						 smaller for a database that is still down."
						held := [DbConnection open: connectionString]
							on: Error
							do: [:e | reason := e messageText. e return: self].
						held == self ifTrue: [
							refusal := 'cannot open a database connection: ',
								(reason ifNil: [''])]].
					refusal == nil ifTrue: [
						(lock critical: [closed ifFalse: [lent add: held]. closed == false])
							ifTrue: [connection := held. held := nil]
							ifFalse: [refusal := self closedMessage]]]].
	 refusal == nil ifFalse: [held == nil ifFalse: [
		[] ensure: [ | owed | owed := held. held := nil. self giveBack: owed]]]]
		ifCurtailed: [held == nil ifFalse: [self giveBack: held]].
	refusal == nil ifFalse: [^RestLogError new signal: refusal].
	^connection
]

{ #category : 'private' }
RestConnectionPool >> giveBack: aConnectionOrMark [
	"What acquire drew from the queue and is not handing out, back where
	 it belongs: the closed mark into the queue for the next asker; a
	 place, or a connection, into it unless the pool is closed, and out
	 of lent if the lend was made; and a connection the closed pool does
	 not take, closed -- as release: and putBack: decide it.  Sent from
	 acquire's unwind block (Bugs10 SIDE-8)."
	| kept |
	aConnectionOrMark == self closedMark ifTrue: [^queue nextPut: aConnectionOrMark].
	kept := lock critical: [
		lent remove: aConnectionOrMark ifAbsent: [nil].
		closed ifFalse: [queue nextPut: aConnectionOrMark].
		closed == false].
	(kept or: [aConnectionOrMark == self]) ifFalse: [self close: aConnectionOrMark]
]

{ #category : 'using' }
RestConnectionPool >> release: aConnection [
	"Put a connection back for the next request -- unless it is no longer
	 a connection to anything, whether closed or dropped by the server,
	 in which case it is closed and a place goes back for it, which the
	 next acquire that draws it opens.  Into a closed pool nothing goes
	 back: the connection is closed.  Nor does one this pool did not lend
	 -- see the class comment.

	 Whole or not at all (Bugs10 SIDE-33): the driver is asked whether the
	 connection is alive, which changes nothing, and everything after is
	 takeBack:alive:, inside an ensure: block, where the VM puts off the
	 errors it would raise at a send until the block is done.  It took the
	 connection off the lent ones first and put it back, or closed it and
	 opened another for the queue, with sends between, and a refusal at
	 any of them -- an OutOfMemory or a RecursionDepthExceeded -- left the
	 connection lent to nobody and in no queue, the pool a connection
	 smaller for good, and a fresh connection open and held by nothing:
	 a sweep of ninety-one depths around a call ceiling left the pool short
	 sixteen times and six connections open.  RestServer>>
	 withConnectionDo: releases inside an ensure: of its own and was never
	 cut short; a service that acquires and releases for itself was.

	 And the question is asked inside that ensure: block too (Bugs11
	 NET-5).  It was asked before it, `isOpen and: [isAlive]', two sends
	 with a send to Odbc inside each, and an error the VM told at one of
	 them went out of release: before takeBack:alive: ran: the connection
	 stayed lent and nothing went back, the end SIDE-33 was fixed for --
	 a pool of one left lent 1 and available 0 at two depths of a sweep
	 around the call ceiling, and RestServer>>releaseConnection:, which
	 catches the error, closed the connection still in lent.  Now
	 readyToLend: asks it in the block, where the VM puts its refusals
	 off, and counts an error on the way as a dead connection.  What is
	 left outside is the send of ensure: itself, which is no more the
	 pool's to protect than the send of release: is.

	 And the connection's open transaction is rolled back before it goes
	 back, whatever the request did (Bugs11 NET-3; see readyToLend:)."
	[] ensure: [self takeBack: aConnection alive: (self readyToLend: aConnection)]
]

{ #category : 'private' }
RestConnectionPool >> readyToLend: aConnection [
	"Whether aConnection, coming back from a request, can be lent to the
	 next one: its open transaction rolled back, and still a connection to
	 the server.  Sent from release:'s ensure: block, and never raises.

	 The rollback first (Bugs11 NET-3).  The connections run with
	 autocommit off, and the rule is one transaction per request: the
	 dispatcher commits when a service returns and rolls back when it
	 raises -- unless the service has handed the connection back itself,
	 when it does nothing more.  RestRequest>>closeConnection handed it
	 back with neither, so the next request to draw it started inside the
	 earlier one's transaction: its commit kept the earlier writes and its
	 rollback threw them away -- an insert reported done was undone by
	 another user's refused request -- and a read left SQLite's SHARED
	 lock held, so the next write on the other connection waited out the
	 busy timeout and was refused `database is locked'.  closeConnection
	 rolls back now; this makes it so for every way a connection comes
	 back, a service that acquires and releases for itself included, so
	 no transaction crosses from one request into another.  After a
	 commit the rollback has nothing to undo, and on an idle SQLite
	 connection it costs a few microseconds.

	 abandonTransaction closes a connection whose rollback is refused and
	 answers true, which counts it dead, as a closed one is; and an error
	 anywhere here -- the driver's, or one the VM tells at a send (Bugs11
	 NET-5; see release:) -- counts it dead too: it is closed and a place
	 goes back for it, which costs one reopen, where a guess the other
	 way could lend a broken connection or one still in a transaction."
	^[aConnection abandonTransaction not
		and: [aConnection isOpen and: [aConnection isAlive]]]
		on: Error
		do: [:e | e return: false]
]

{ #category : 'using' }
RestConnectionPool >> discard: aConnection [
	"The request broke this one: close it, and put a place back for it
	 that the next acquire to draw it opens -- see release:."
	[] ensure: [self takeBack: aConnection alive: false]
]

{ #category : 'private' }
RestConnectionPool >> takeBack: aConnection alive: alive [
	"A lent connection off the lent ones and, in the same section, back in
	 the queue when it is alive or a place in its stead when it is not;
	 closed when it is not kept -- dead, not this pool's, or come back to
	 a closed pool.  Sent from an ensure: block, where nothing it sends is
	 refused (see release:).  The fresh connection that replace: opened at
	 once, between the two, is opened by acquire instead, for the place:
	 that open is protected where acquire draws the place (Bugs10 SIDE-8),
	 and it is then the one place a connection is opened for the pool after
	 start, where a database that is down is already answered with a
	 refusal and the place given back."
	| kept |
	kept := false.
	lock critical: [
		((lent remove: aConnection ifAbsent: [nil]) notNil and: [closed not])
			ifTrue: [
				queue nextPut: (alive ifTrue: [aConnection] ifFalse: [self]).
				kept := alive]].
	kept ifFalse: [self close: aConnection]
]

{ #category : 'private' }
RestConnectionPool >> close: aConnection [
	"A connection's last act, whatever the driver says to it."
	[aConnection close] on: Error do: [:e | nil]
]

{ #category : 'private' }
RestConnectionPool >> closedMark [
	"What closeAll leaves in the queue for every acquire to find."
	^#closed
]

{ #category : 'private' }
RestConnectionPool >> closedMessage [
	"What an acquire from a closed pool is refused with."
	^'the server has stopped: its database connections are closed'
]
