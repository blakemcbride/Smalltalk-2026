"
A TCP connection, and the only class in this package that knows a primitive
exists.

Everything above this -- ServerSocket, SocketStream, the HTTP server, the REST
dispatcher -- is ordinary Smalltalk sending ordinary messages here.  That is the
arrangement Odbc has with primitive 129, for the same reasons: the package can
be read without knowing sockets, and there is exactly one file to look in when
the network does something the network should not.

ONE PRIMITIVE, NOT TWENTY.  Primitive 208 takes a command number and three
operands, the way 129 is the whole database and 130 the whole file system.  A
subsystem that grows should grow inside its own number.

WHAT THE PRIMITIVE ANSWERS, AND WHAT THAT MEANS.  Three answers, and the
difference between them is the whole of how this class works:

    The primitive FAILS -- the fallback code runs -- when the ARGUMENTS were
    wrong.  That is a bug in this file, and it raises saying so.

    The primitive answers NIL when the OPERATING SYSTEM said no: the port is
    in use, the peer reset the connection, the handle names a socket that is
    gone.  That is news, and lastError carries the system's own words.

    The primitive answers FALSE when the call could not complete YET.  Every
    socket here is non-blocking, so a receive with nothing arrived and an
    accept with nobody connecting both answer false, and false is the ordinary
    case rather than an error.

HOW WAITING WORKS, because it is the point of the design.  A worker never
blocks in the primitive.  When a call answers false the socket is ARMED -- the
VM's network thread is asked to say when the socket is next readable, or
writable -- and the process waits on a Semaphore that the thread signals.
Waiting on a Semaphore costs the process its turn and costs the worker
nothing: it runs somebody else.  So a hundred idle connections are a hundred
parked processes and no thread at all, which is what lets the pool be spent on
work.  The contract with the VM is one-shot -- an arm is answered by exactly
one signal -- and every wait here is the same loop:

    call -> false -> arm -> wait -> call again

which tolerates a spurious wake: the call answers false again, the arm is
already in place, and the wait resumes.  That tolerance is what makes a
timeout possible with no VM support, see waitReadableTimeout:.

ONE READER AND ONE WRITER at a time.  Two processes receiving from one socket
would both arm and both wait, and one signal would wake one of them; the other
waits for a byte the first took.  Sharing a socket between processes is a
program error, and this class does not try to make it work.

Closing a socket somebody is waiting on wakes them: close signals both
semaphores after the handle is gone, so the waiter's next call finds no socket
and raises rather than sleeping on for ever.

A handle survives a snapshot as a number and nothing else.  The VM tags every
handle with a generation and finds a resumed image's handles in no slot, so a
Socket read back from an image is closed, and says so -- to everybody,
including a process that was already waiting on it when the image was
saved: the run that resumes the image closes every Socket it kept, which
wakes those waiters into `the socket is closed'.  See
forgetHandlesFromBeforeResume.

TLS, on the client side.  startTls: turns a connected socket into the client
end of a TLS connection, through OpenSSL when the build found it and refused
by name when it did not; the bytes then go through the same receiveInto: and
send:, encrypted underneath.  The certificate is checked against the system's
store and its name against the host asked for, and neither check can be
turned off, on purpose.  What TLS adds to the waiting is one thing: a read
may have to WRITE first and a write may have to READ first -- the handshake,
a key update -- so the primitive has a fourth answer beside a count, nil and
false: -1 means wait readable and -2 means wait writable, whichever call was
made.  A plain socket never answers them, and false still means what it
always meant.  There is no server side: a server here sits behind a reverse
proxy that speaks TLS for it.
"
Class {
	#name : 'Socket',
	#superclass : 'Object',
	#instVars : [ 'handle', 'readSemaphore', 'writeSemaphore' ],
	#category : 'Network'
}

{ #category : 'primitives' }
Socket class >> primCommand: commandInteger with: a with: b with: c [
	"The one primitive.  See the class comment.

	 Failing here means the arguments were not what the command wanted,
	 which is a fault in this file rather than a fault in the network, so
	 it raises rather than answering nil."

	<primitive: 208>
	^NetError signal: 'the socket primitive was called wrongly: command ',
		commandInteger printString
]

{ #category : 'availability' }
Socket class >> isAvailable [
	"Whether this build has sockets at all.  The Blue Book memory has not:
	 its SmallIntegers cannot hold a handle, and it has no worker pool for
	 a server to run on."

	^self primCommand: 0 with: nil with: nil with: nil
]

{ #category : 'availability' }
Socket class >> isTlsAvailable [
	"Whether this build can speak TLS: OpenSSL was found when it was
	 built.  Without it startTls: raises, and HttpClient refuses an https
	 URL by name."

	^self primCommand: 21 with: nil with: nil with: nil
]

{ #category : 'services' }
Socket class >> environmentAt: aName [
	"The environment variable's value as a String, or nil when there is
	 none.  Smalltalk environmentAt: is the spelling to use; it is here
	 because it has the arguments' shape and the same customer -- an API
	 key read from where the shell put it."

	^self primCommand: 25 with: aName with: nil with: nil
]

{ #category : 'availability' }
Socket class >> lastError [
	"What the operating system said about the most recent failure, on THIS
	 process.  Per process and not per socket, because the call that fails
	 most often is the one that was going to produce the socket."

	^self primCommand: 1 with: nil with: nil with: nil
]

{ #category : 'availability' }
Socket class >> lastErrno [
	^self primCommand: 2 with: nil with: nil with: nil
]

{ #category : 'private' }
Socket class >> check: answer [
	"Answer what the primitive answered, or raise with the system's own words."

	answer isNil ifTrue: [
		^(NetError new) errno: self lastErrno; signal: self lastError].
	^answer
]

{ #category : 'private' }
Socket class >> checkPort: portInteger from: lowest [
	"Raise unless portInteger is a port: an Integer from lowest -- 0 for a
	 listener, which asks the system to pick, and 1 for a connection --
	 to 65535.

	 A PORT IS SIXTEEN BITS, and nothing between here and the kernel said
	 so.  The number went to getaddrinfo as decimal text and came out
	 truncated to its low sixteen bits: `ServerSocket listenOn: 65536 +
	 40123' listened on 40123, and `connectTo: ... port: 65536 + P'
	 connected to P -- past any allow-list a caller had checked the
	 number against (Bugs5 NET-12).  The VM refuses such a number too,
	 failing the primitive; this is here to say which number and why."
	((portInteger isKindOf: Integer) and: [portInteger between: lowest and: 65535])
		ifFalse: [^NetError new signal: 'not a port: ', portInteger printString,
			' (a port is ', lowest printString, ' to 65535)']
]

{ #category : 'instance creation' }
Socket class >> connectTo: hostString port: portInteger [
	"Open a connection to host:port, waiting until it is made, and answer
	 the Socket.  Raises NetError if the host cannot be reached or refuses.

	 The connect begins at once and completes in the background; the
	 socket is writable when it has, so the wait is a wait for writable
	 and the answer is then asked for.

	 Every address the name resolves to is tried, in the resolver's order,
	 and the error raised is the last address's.  A name can resolve to
	 several addresses and a server may listen on one of them: `localhost'
	 is ::1 and then 127.0.0.1 on many machines, and an Ollama listens on
	 127.0.0.1 alone -- which was a `connection refused' from a server that
	 was up, until this looped.  The VM connects to one address at a time
	 (command 11's third argument says which) because a non-blocking
	 connect learns of a refusal only from connectResult, later; so the
	 loop is here, and command 20 says how many addresses there are."

	^self connectTo: hostString port: portInteger timeout: nil
]

{ #category : 'instance creation' }
Socket class >> connectTo: hostString port: portInteger timeout: millisecondsOrNil [
	"connectTo:port:, giving up with a TimedOut when the connection has not
	 been made in milliseconds; nil is as long as the system takes.

	 A DEADLINE, because the operating system's own is minutes.  A TCP
	 connect to an address that is routed nowhere -- a firewall that drops
	 rather than refuses, a host that is off -- gets no answer at all, and
	 the kernel retransmits the SYN for something over two minutes before it
	 gives up.  Bugs4 NET-8: an HttpClient's readTimeout: never applied to
	 that, because nothing had been read; the process was parked in the
	 wait below with no bound on it.  Nothing in the mechanism had to
	 change, only the wait: the connect was already non-blocking and already
	 finished by a wait for writable, and waitWritableTimeout: is the same
	 wait with a watchdog on it.

	 The deadline covers the WHOLE call and not each address, since the
	 caller asked for a connection and not for n attempts: a name resolving
	 to four dead addresses must not cost four times what was asked for.
	 Whatever time is left goes to the next address, and running out is a
	 TimedOut naming the host, which is what a caller can act on -- a
	 NetError would say the network refused, and it did not; it said
	 nothing."

	| count last deadline |
	self checkPort: portInteger from: 1.
	count := self check: (self primCommand: 20 with: hostString with: portInteger with: nil).
	deadline := millisecondsOrNil isNil
		ifTrue: [nil]
		ifFalse: [Time millisecondClockValue + millisecondsOrNil].
	0 to: count - 1 do: [:i | | socket made answer |
		socket := self new.
		answer := nil.
		"A CONNECT CUT SHORT CLOSES ITS SOCKET (Bugs08 NET-2).  The socket
		 being connected belongs to this activation and to nobody else
		 until it is answered, so a process terminated here -- a
		 supervisor giving up on a host that does not answer the SYN, a
		 user interrupting a doIt, valueWithin: around a fetch -- left it
		 open for the life of the image: no finalizer closes a Socket, and
		 twenty HttpClient gets stopped in their connect were twenty
		 descriptors and twenty of the VM's slots that no collection gave
		 back.  The NetError handler closed it for a refusal and the
		 deadline closed it for a timeout; an unwind went past both.
		 ifCurtailed: covers every way out that is not the ordinary one,
		 and the ordinary one answers the socket from OUTSIDE the protected
		 block, because a ^ through ifCurtailed: is itself a way out and
		 would close the socket it was answering.

		 And the handle the connect makes is closed if the hand-over is
		 cut short (Bugs10 SIDE-14).  It is a number in `answer' until
		 setHandle: has stored it, and check: and setHandle: are sends the
		 VM raises OutOfMemory and RecursionDepthExceeded at: raised there,
		 the socket had no handle to close and the VM's socket stayed
		 open, known to nothing -- at one depth of 91 around a ceiling of
		 2000 -- and at the next depth setHandle:, which stored the handle
		 before it made the Semaphores, left one with a handle and no
		 Semaphores, whose close raised MessageNotUnderstood at nil in this
		 unwind block.  `answer' is stored as the primitive returns, with
		 no send between, and closeHandedOver: closes the number when the
		 socket never held it (answer is reset at every address, as
		 to:do:'s block temporaries are one variable for every turn)."
		made := [[answer := self primCommand: 11 with: hostString with: portInteger with: i.
			 socket setHandle: (self check: answer).
			 [socket connectResult] whileFalse: [
				deadline isNil
					ifTrue: [socket waitWritable]
					ifFalse: [ | left |
						left := deadline - Time millisecondClockValue.
						left <= 0 ifTrue: [
							socket close.
							^(TimedOut new) signal: 'no connection to ', hostString, ':',
								portInteger printString, ' in ', millisecondsOrNil printString, ' ms'].
						socket waitWritableTimeout: left]].
			 true] ifCurtailed: [socket closeHandedOver: answer]]
				on: NetError
				do: [:e | socket close. last := e. false].
		made ifTrue: [^socket]].
	last isNil ifTrue: [
		^(NetError new) signal: 'no address for ', hostString].
	^(NetError new) errno: last errno; signal: last messageText
]

{ #category : 'instance creation' }
Socket class >> onHandle: anInteger [
	"A socket the VM already made.  accept and listenOn: no longer come
	 this way: a handle is nobody's while it is being passed here, and
	 they hand theirs over inside an ifCurtailed: that closes it if the
	 hand-over is cut short (Bugs10 SIDE-14, closeHandedOver:)."
	^self new setHandle: anInteger
]

{ #category : 'services' }
Socket class >> randomBytes: anInteger [
	"A String of anInteger bytes from the system's entropy source, for
	 session identifiers and the like.  Not for printing."

	| bytes |
	bytes := String new: anInteger.
	self check: (self primCommand: 16 with: bytes with: nil with: nil).
	^bytes
]

{ #category : 'services' }
Socket class >> arguments [
	"The words after `st2026 -serve <image> [-workers n]', as an Array of
	 Strings; empty in every other run mode.  Smalltalk arguments is the
	 spelling to use."

	^self primCommand: 17 with: nil with: nil with: nil
]

{ #category : 'services' }
Socket class >> stopRequested [
	"Whether the operating system has asked this server to stop -- SIGINT,
	 SIGTERM, a console control.  A listener loop that checks this can close
	 itself and let the requests in flight finish.

	 Asking is also how the image says it will: from the first time this is
	 sent, a signal to `-serve' is a request the image reads here, and the
	 workers go on running so that it can act on it (Bugs07 NET-5).  An
	 image that never asks is stopped by the signal at once, as there is
	 nothing in it that would look.  Once asked, the image has
	 stopGraceMilliseconds to quit -- `Smalltalk quitPrimitive' -- before the
	 VM stops it anyway, and a second signal stops it at once."

	^self primCommand: 18 with: nil with: nil with: nil
]

{ #category : 'services' }
Socket class >> stopGraceMilliseconds [
	"How long the image has, from the first stop request, to quit on its
	 own before the VM stops it: thirty seconds, or ST_STOP_GRACE_SECONDS
	 from the environment.  What a server gives its requests in flight is
	 this less a margin, so that the requests it cuts off are cut off by
	 it, logged, and not by the VM unannounced (Bugs07 NET-5)."

	^self primCommand: 27 with: nil with: nil with: nil
]

{ #category : 'services' }
Socket class >> descriptorLimit [
	"How many descriptors this process may have open -- the soft
	 RLIMIT_NOFILE, which the VM raises toward the hard limit when the
	 network starts -- or nil where there is no such number: Windows, an
	 unlimited one, a build with no sockets.  What HttpServer sizes its
	 default maxConnections by (Bugs07 NET-3)."

	self isAvailable ifFalse: [^nil].
	^self primCommand: 29 with: nil with: nil with: nil
]

{ #category : 'services' }
Socket class >> openCount [
	"How many sockets the VM holds open, listeners included."
	^self primCommand: 19 with: nil with: nil with: nil
]

{ #category : 'private' }
Socket >> setHandle: anInteger [
	"Take ownership of a handle the VM made, and give it the two Semaphores
	 the network thread will signal.  The VM counts them from here until
	 close, so a Socket the image drops still has its semaphores while a
	 wake for them is on its way.

	 The Semaphores are made before the handle is taken, and the three
	 stores follow with no send between (Bugs10 SIDE-14).  The handle was
	 stored first and each Semaphore made after it, and the VM raises
	 OutOfMemory and RecursionDepthExceeded at either `Semaphore new': a
	 Socket holding a handle and no Semaphores, which connectTo:'s
	 ifCurtailed: then closed, and close's `readSemaphore signal' raised
	 MessageNotUnderstood at nil inside the unwind -- at one depth of 91
	 around a ceiling of 2000.  Made first, a Socket that has a handle has
	 both, and an error here leaves it with neither and the handle with
	 whoever passed it, whose unwind block closes it (closeHandedOver:).
	 Stored together, they also say whether I ever held a handle, which
	 that block asks."
	| r w |
	r := Semaphore new.
	w := Semaphore new.
	handle := anInteger.
	readSemaphore := r.
	writeSemaphore := w.
	self class check:
		(self class primCommand: 9 with: handle with: readSemaphore with: writeSemaphore)
]

{ #category : 'private' }
Socket >> closeHandedOver: anAnswer [
	"Close me -- the unwind block of a connect, an accept or a listen
	 whose hand-over of anAnswer, the handle the VM made, to me was cut
	 short.  If I never held it, close it by its number: it is open in the
	 VM and nothing else knows it (Bugs10 SIDE-14).

	 The answer is a number in a temporary between the primitive and
	 setHandle:'s store, and the sends between -- check:, setHandle: and
	 the Semaphores it makes -- are activations and allocations, where
	 the VM raises OutOfMemory and RecursionDepthExceeded; raised there,
	 the socket stayed open in the VM and known to nothing in the image, a
	 descriptor and one of the VM's socket slots for good (connectTo: at
	 the bottom of a recursion leaked one at one depth of 91 around a
	 ceiling of 2000, and an accept at two, with no unwind block at all).
	 Each caller stores the primitive's answer as the primitive returns,
	 with no send between, inside the region its ifCurtailed: protects,
	 so this always has it.  `Never held' is no handle and no Semaphores,
	 which setHandle: stores after the handle and close leaves: a socket
	 that held the handle and has been closed since, as the deadline's
	 close and the NetError handler's close one, is closed again here,
	 which does nothing, and its number, which the VM may have given to
	 another socket since, is not; and one stopped between setHandle:'s
	 stores holds the handle and is closed by it."
	(handle isNil and: [readSemaphore isNil and: [anAnswer isInteger]])
		ifTrue: [self class primCommand: 7 with: anAnswer with: nil with: nil]
		ifFalse: [self close]
]

{ #category : 'accessing' }
Socket >> handle [
	^handle
]

{ #category : 'testing' }
Socket >> isOpen [
	^handle notNil
]

{ #category : 'private' }
Socket >> checkOpen [
	handle isNil ifTrue: [^NetError new signal: 'the socket is closed']
]

{ #category : 'private' }
Socket >> connectResult [
	"true once the connect has completed, false while it is still in
	 progress, and a NetError if it failed."

	self checkOpen.
	^self class check: (self class primCommand: 12 with: handle with: nil with: nil)
]

{ #category : 'waiting' }
Socket >> arm: maskInteger [
	"Ask to be signalled once, when next readable (1), writable (2), or
	 either (3).  One-shot: see the class comment."

	self checkOpen.
	self class check: (self class primCommand: 10 with: handle with: maskInteger with: nil)
]

{ #category : 'waiting' }
Socket >> disarm: maskInteger [
	"Take back an interest asked for by arm: and not spent.

	 An arm is one-shot and is normally spent by the delivery that wakes
	 the waiter.  Two kinds of waiter leave without one: a TIMED wait the
	 watchdog ended, and ANY wait cut short -- the waiter terminated, or
	 sent an exception that unwinds it (valueWithin: around a read, a
	 supervisor stopping a connection handler).  The interest either of
	 them asked for would otherwise stay in the poll set with no process
	 behind it for as long as the socket is open.

	 That mattered more than a stale entry in a poll set.  The scheduler
	 asks the network whether anything is armed before it will say that
	 nothing can ever run again -- a listener with no client yet is a wait
	 and not a deadlock -- so one interest left over answers yes for ever,
	 and an image that really had stopped waited in silence rather than
	 saying so.  With one worker there is no other backstop at all.

	 Sent whether or not the wait timed out, because the waiter cannot
	 tell: the delivery and the watchdog can land in either order; and on
	 the way out of a wait that is unwound, because the delivery may have
	 come just before the unwind did.  The primitive clears only what is
	 still set, so the spent case is a no-op.  Taking back an interest
	 can take back only this socket's, in one direction, and a socket
	 has one reader and one writer at a time (see the class comment), so
	 nobody else's wait is disturbed."

	self isOpen ifFalse: [^self].
	self class primCommand: 26 with: handle with: maskInteger with: nil
]

{ #category : 'waiting' }
Socket >> waitReadable [
	"Arm for reading and wait for the signal.  The caller calls again
	 afterwards, and treats a false answer as a reason to come back here.

	 A wait that does not come back -- the process terminated here, or
	 sent an exception whose handler returns past this -- takes its
	 interest back on the way out (Bugs07 SCHED-7).  Left armed, the
	 socket told the scheduler that somebody was parked on it for as long
	 as it stayed open, and an image whose every process had stopped
	 never said so: a terminated `accept' on a listener nobody closes
	 held the deadlock verdict off for ever.  The arm is inside the
	 protected block, so a process stopped anywhere between the two is
	 covered too, and a delivery that has already spent the arm makes the
	 disarm a no-op.  ifCurtailed: and not ensure:, because the ordinary
	 way out is the delivery, which has spent the arm already."

	[self arm: 1.
	 readSemaphore wait] ifCurtailed: [self disarm: 1].
	self checkOpen
]

{ #category : 'waiting' }
Socket >> waitWritable [
	"As waitReadable, for the other direction."

	[self arm: 2.
	 writeSemaphore wait] ifCurtailed: [self disarm: 2].
	self checkOpen
]

{ #category : 'waiting' }
Socket >> waitReadableTimeout: milliseconds [
	"Arm for reading and wait up to milliseconds for the signal.  Answer
	 true if it came and false if the time ran out first.

	 A watchdog process signals the same semaphore when the time is up,
	 and does nothing if the data arrived first -- almost.  It can read
	 `done' an instant before the waiter sets it and signal anyway, which
	 leaves one excess signal on the semaphore.  That is harmless by the
	 contract every wait here keeps: the next wait returns at once, the
	 call answers false again, and the wait resumes.  The interest stays
	 armed after a timeout for the same reason: a signal nobody is waiting
	 for is an excess signal, not a lost one."

	^self wait: 1 on: readSemaphore timeout: milliseconds
]

{ #category : 'waiting' }
Socket >> waitWritableTimeout: milliseconds [
	"As waitReadableTimeout:, for the other direction: what a timed read
	 does when TLS answers that the read must first write."

	^self wait: 2 on: writeSemaphore timeout: milliseconds
]

{ #category : 'private' }
Socket >> wait: maskInteger on: aSemaphore timeout: milliseconds [
	"Wait for readiness or for the timeout, whichever comes first, and
	 answer whether readiness came first.

	 THE WATCHDOG IS RETIRED, and that is not tidiness.  It used to be
	 forked and forgotten: when readiness came first -- which is the
	 ordinary case, every successful timed read -- the watchdog went on
	 waiting on its Delay for the whole timeout it was given, and the Delay
	 went on sitting in SuspendedDelays with the VM's timer armed for it.
	 One HTTP client suite left 37 of them behind, one REST server suite
	 411, and lib/LLM asks for a five-minute read timeout, so its suite
	 left 53 Delays each pointing five minutes into the future.

	 What that costs is not memory, it is the deadlock verdict.
	 SCHED_suspend_active will not say `every process is blocked' while a
	 timer is armed, because a delay outstanding is a wait and not a
	 deadlock -- so an image that really had stopped sat in silence until
	 the last abandoned watchdog expired.  A hang caught with gdb had the
	 timer armed 205,584 ms ahead with every ready list empty: one of
	 lib/LLM's 300,000 ms watchdogs, ninety-four seconds old, holding the
	 diagnostic shut for another three and a half minutes.  The suite
	 runner's own timeout is five minutes, so the run reported nothing at
	 all and the real fault -- whatever had stopped the image -- was never
	 named (Bugs4 CHRON-6, which is `1983 provides Delay>>disable and
	 nothing sends it'; this is the caller that most needed to).

	 Retired by SIGNALLING the watchdog's own semaphore rather than by
	 `disable', and the difference is a race this code would lose.  The
	 forked process may not have reached `watchdog wait' yet -- readiness
	 on a loopback socket arrives in microseconds -- and disable acts on
	 delayInProgress, a flag that wait has not set yet, so it would find
	 nothing to do and the watchdog would then settle in for its full
	 term.  A Semaphore COUNTS.  Signalled early the signal is banked, the
	 watchdog's wait returns the instant it arrives, and Delay>>wait's own
	 ensure: takes the Delay back out of the queue -- which is the path
	 BlockClosure>>valueWithinMilliseconds:onTimeout: already takes and
	 what Delay>>delaySemaphore exists for.

	 Sent after `done := true', so the woken watchdog finds it set and
	 signals nothing; sent unconditionally, because the waiter cannot tell
	 which of the two woke it, and a Delay that has already fired is left
	 with one signal on a semaphore nobody waits on again."
	| deadline done watchdog |
	deadline := Time millisecondClockValue + milliseconds.
	done := false.
	watchdog := Delay forMilliseconds: milliseconds.
	"The retiring and the disarm are in an ensure:, not after the wait
	 (Bugs07 SCHED-7).  terminate and signalException: take the waiter
	 off aSemaphore and unwind it, and a cleanup that only the ordinary
	 path reached never ran for them: the watchdog sat on its Delay for
	 the rest of the term -- the timer armed, which the scheduler reads
	 as a wait somebody will end -- and the socket stayed armed, read
	 the same way, for as long as it was open.  A process terminated in
	 a five-minute read held `every process is blocked' off for five
	 minutes, and for ever if nobody closed the socket.  Everything that
	 needs cleaning up is made inside the protected block, after the
	 Delay it retires exists, so the cleanup is right wherever the
	 process is stopped: a signal banked on a watchdog that never waited
	 is a signal nobody reads, and a disarm of an arm never made is a
	 no-op."
	[self arm: maskInteger.
	 [watchdog wait.
	  done ifFalse: [aSemaphore signal]] fork.
	 aSemaphore wait]
		ensure: [
			done := true.
			watchdog delaySemaphore signal.
			"The interest goes back whichever of the two woke us -- see
			 disarm:.  Left armed, a wait that timed out kept the network
			 saying that somebody was waiting on this socket, which is the
			 answer the scheduler reads before deciding the image is
			 deadlocked."
			self disarm: maskInteger].
	self checkOpen.
	^Time millisecondClockValue < deadline
]

{ #category : 'private' }
Socket >> waitOn: answer default: maskInteger [
	"Whether the primitive's answer was `not yet' -- and if it was, the
	 wait is taken here first.  false is `not yet, the obvious way', which
	 is maskInteger's direction; -1 and -2 are TLS saying the other way,
	 readable and writable.  Anything else is a result for the caller."

	answer == false ifTrue: [
		maskInteger = 1 ifTrue: [self waitReadable] ifFalse: [self waitWritable].
		^true].
	answer == -1 ifTrue: [self waitReadable. ^true].
	answer == -2 ifTrue: [self waitWritable. ^true].
	^false
]

{ #category : 'reading' }
Socket >> receiveInto: aString [
	"Fill aString from the connection, waiting until at least one byte has
	 arrived, and answer how many were read: 1 to aString size, or 0 at end
	 of stream.  Raises NetError if the connection failed."

	| answer |
	[self checkOpen.
	 answer := self class primCommand: 5 with: handle with: aString with: aString size.
	 self waitOn: answer default: 1] whileTrue.
	^self class check: answer
]

{ #category : 'reading' }
Socket >> receiveInto: aString timeout: milliseconds [
	"As receiveInto:, but give up after milliseconds and answer nil.

	 The receive is what decides: a timed wait may end early for reasons
	 of its own -- a watchdog and a wake arriving together -- so its answer
	 is advice about whether to try again, and the deadline is kept here,
	 where a receive that still answers `not yet' after it has passed is
	 the timeout."

	| deadline answer |
	deadline := Time millisecondClockValue + milliseconds.
	[self checkOpen.
	 answer := self class primCommand: 5 with: handle with: aString with: aString size.
	 answer == false or: [answer == -1 or: [answer == -2]]] whileTrue: [ | left |
		left := deadline - Time millisecondClockValue.
		left <= 0 ifTrue: [^nil].
		answer == -2
			ifTrue: [self waitWritableTimeout: left]
			ifFalse: [self waitReadableTimeout: left]].
	^self class check: answer
]

{ #category : 'reading' }
Socket >> receiveUpTo: anInteger [
	"Answer a String of what has arrived, at most anInteger bytes, waiting
	 for at least one; an empty String at end of stream."

	| buffer count |
	buffer := String new: anInteger.
	count := self receiveInto: buffer.
	^count = anInteger ifTrue: [buffer] ifFalse: [buffer copyFrom: 1 to: count]
]

{ #category : 'writing' }
Socket >> send: aString [
	"Send the whole of aString, waiting whenever the kernel's buffer is
	 full.  Answers the receiver.  A send of a partial buffer is the
	 ordinary case on a busy connection, hence the loop from wherever the
	 last one stopped."

	| start answer |
	start := 1.
	[start <= aString size] whileTrue: [
		self checkOpen.
		answer := self class primCommand: 6 with: handle with: aString with: start.
		(self waitOn: answer default: 2)
			ifFalse: [start := start + (self class check: answer)]]
]

{ #category : 'writing' }
Socket >> send: aString timeout: milliseconds [
	"As send:, but raise TimedOut if the peer takes nothing for
	 milliseconds -- the clock starts again whenever any of aString goes.

	 send: waits for as long as the kernel's buffer stays full, and a peer
	 that asks for a large reply and never reads keeps it full for ever:
	 the process that answered it, and the body it was sending, were held
	 for the life of the server (Bugs5 NET-1).  A peer that reads slowly
	 but does read is not cut off; one that stops is."
	^self send: aString timeout: milliseconds deadline: nil
]

{ #category : 'writing' }
Socket >> send: aString timeout: millisecondsOrNil deadline: aClockValueOrNil [
	"As send:timeout:, and also raise TimedOut if the send still has to
	 wait once the millisecond clock has passed aClockValueOrNil, however
	 steadily the peer has been taking bytes.  Either may be nil, for no
	 such bound.

	 TWO BOUNDS, for the reason SocketStream keeps two on its reads.  The
	 per-progress one stops a peer that takes nothing; it does not stop a
	 peer that takes a byte every few seconds, which an HTTP client's
	 totalTimeout -- `handshake to last byte' -- is there to stop, and a
	 request body is part of the exchange that bound promises (Bugs08
	 NET-4).  The deadline is looked at only when the kernel's buffer is
	 full and the send must wait: what the buffer takes at once costs no
	 waiting, so a short reply written just after a deadline -- an error
	 a server answers at the end of a slow request -- still goes."
	| start answer progress |
	start := 1.
	progress := millisecondsOrNil isNil
		ifTrue: [nil]
		ifFalse: [Time millisecondClockValue + millisecondsOrNil].
	[start <= aString size] whileTrue: [
		self checkOpen.
		answer := self class primCommand: 6 with: handle with: aString with: start.
		(answer == false or: [answer == -1 or: [answer == -2]])
			ifTrue: [ | now left |
				now := Time millisecondClockValue.
				left := progress isNil ifTrue: [nil] ifFalse: [progress - now].
				(left notNil and: [left <= 0]) ifTrue: [
					^(TimedOut new) tag: self;
						signal: 'the peer took nothing for ', millisecondsOrNil printString, ' ms'].
				aClockValueOrNil isNil ifFalse: [
					aClockValueOrNil - now <= 0 ifTrue: [
						^(TimedOut new) tag: self;
							signal: 'the peer had not taken everything sent before its deadline'].
					left := left isNil
						ifTrue: [aClockValueOrNil - now]
						ifFalse: [left min: aClockValueOrNil - now]].
				left isNil
					ifTrue: [self waitOn: answer default: 2]
					ifFalse: [
						answer == -1
							ifTrue: [self waitReadableTimeout: left]
							ifFalse: [self waitWritableTimeout: left]]]
			ifFalse: [
				start := start + (self class check: answer).
				millisecondsOrNil isNil ifFalse: [
					progress := Time millisecondClockValue + millisecondsOrNil]]]
]

{ #category : 'tls' }
Socket >> startTls: hostName [
	"Make this connected socket the client end of a TLS connection to
	 hostName, and complete the handshake, waiting as every wait here
	 waits.  The certificate must be one the system's store vouches for
	 and must be for hostName, or this raises with OpenSSL's reason; so
	 does a peer that does not speak TLS, and a build that has none.
	 After it, receiveInto: and send: carry the bytes encrypted."

	| answer |
	self checkOpen.
	self class check: (self class primCommand: 22 with: handle with: hostName with: nil).
	[self checkOpen.
	 answer := self class primCommand: 23 with: handle with: nil with: nil.
	 self waitOn: answer default: 1] whileTrue.
	self class check: answer
]

{ #category : 'tls' }
Socket >> startTls: hostName timeout: milliseconds [
	"As startTls:, giving up with a TimedOut when the handshake has not
	 finished in milliseconds -- a peer that accepts the connection and
	 then says nothing would otherwise hold the process for ever, which
	 an HTTP client's read timeout is meant to prevent and could not."

	| deadline answer |
	self checkOpen.
	self class check: (self class primCommand: 22 with: handle with: hostName with: nil).
	deadline := Time millisecondClockValue + milliseconds.
	[self checkOpen.
	 answer := self class primCommand: 23 with: handle with: nil with: nil.
	 answer == -1 or: [answer == -2]] whileTrue: [ | left |
		left := deadline - Time millisecondClockValue.
		left <= 0 ifTrue: [
			^(TimedOut new) tag: self; signal: 'the TLS handshake did not finish in ', milliseconds printString, ' ms'].
		answer == -2
			ifTrue: [self waitWritableTimeout: left]
			ifFalse: [self waitReadableTimeout: left]].
	self class check: answer
]

{ #category : 'tls' }
Socket >> isSecure [
	"Whether startTls: has been sent to this socket."
	handle isNil ifTrue: [^false].
	^self class primCommand: 24 with: handle with: nil with: nil
]

{ #category : 'tls' }
Socket >> receivedCloseNotice [
	"Whether the peer of this TLS socket has sent the TLS close notice:
	 true once it has, false while it has not -- and for good, when it
	 ended the connection with a bare TCP close -- and nil for a socket
	 with no TLS, or one that is closed.

	 A read answers end of stream either way, because most servers close
	 without the notice and a reply framed by its length or its chunks
	 does not need it.  A reply framed by the close does: a TCP close
	 needs no key, so anybody between could end it early, and only the
	 notice says the peer ended it (Bugs09 NET-4; see HttpBodyStream)."
	handle isNil ifTrue: [^nil].
	^self class primCommand: 30 with: handle with: nil with: nil
]

{ #category : 'writing' }
Socket >> shutdownWrite [
	"Say that nothing more will be sent.  The peer reads end of stream; what
	 it sends back can still be read."

	self checkOpen.
	self class check: (self class primCommand: 8 with: handle with: nil with: nil)
]

{ #category : 'closing' }
Socket >> close [
	"Close, and wake anybody waiting on this socket so that they find it
	 closed rather than sleeping for ever.  Closing twice is fine.

	 A Semaphore not yet made has nobody waiting on it (Bugs10 SIDE-14):
	 setHandle: makes both before it stores the handle, but a process
	 stopped between its stores holds a handle and only some of them, and
	 its unwind block closes it here."

	| old |
	handle isNil ifTrue: [^self].
	old := handle.
	handle := nil.
	self class primCommand: 7 with: old with: nil with: nil.
	readSemaphore == nil ifFalse: [readSemaphore signal].
	writeSemaphore == nil ifFalse: [writeSemaphore signal]
]

{ #category : 'snapshots' }
Socket class >> forgetHandlesFromBeforeResume [
	"Close, image-side, every Socket whose handle names nothing in this
	 run of the VM, and wake whoever waits on it.  What
	 SystemDictionary>>snapshotAs:thenQuit: sends in the run that resumed
	 an image (Bugs08 NET-14).

	 A NEW call on such a Socket already found it closed -- the VM answers
	 `no such socket' for a handle from a previous life -- but a process
	 PARKED on one when the image was saved never makes that call.  It
	 resumes on a Semaphore that only the old process's network thread
	 knew to signal, and waits for ever: the accept loop of every
	 HttpServer that was running, every kept-alive connection, a client
	 reading a reply.  And isOpen, which is `handle notNil', answered true
	 for each of them, so a server saved running said isRunning, start
	 answered at once without listening, and connections were refused
	 until somebody thought to send stop first.  The image-side close
	 below is close without the VM's half -- there is nothing of the
	 socket left in this process to close -- and its two signals are what
	 send each waiter back round its loop to find the handle gone.

	 ONLY THE STALE ONES.  This runs in the process that took the snapshot,
	 after the primitive returns, and other processes of the resumed image
	 may have run before it: one may already have a Socket of this run, and
	 closing that one would be a fault of this method's making.  So each
	 handle is put to the VM first, and only one the VM does not know is
	 forgotten.  localPort is the question because it has no side effect
	 and answers nil exactly when the handle names no socket here: a socket
	 the VM holds always has a local address, connected, connecting or
	 listening."
	| all |
	self isAvailable ifFalse: [^self].
	all := OrderedCollection new.
	all addAll: self allInstances.
	self allSubclassesDo: [:each | all addAll: each allInstances].
	all do: [:each | each forgetHandleFromBeforeResume]
]

{ #category : 'snapshots' }
Socket >> forgetHandleFromBeforeResume [
	"If the handle names no socket of this run of the VM, take it as closed
	 and wake whoever waits on it.  See the class-side method."
	| old |
	old := handle.
	old isNil ifTrue: [^self].
	(self class primCommand: 13 with: old with: nil with: nil) isNil ifFalse: [^self].
	"Closed by its own process meanwhile: that close has woken it."
	handle == old ifFalse: [^self].
	handle := nil.
	readSemaphore isNil ifFalse: [readSemaphore signal].
	writeSemaphore isNil ifFalse: [writeSemaphore signal]
]

{ #category : 'testing' }
Socket >> isOverDescriptorLimit [
	"Whether this connection was accepted only by giving up the descriptor
	 the VM keeps spare: the process had no other one free.  All there is
	 to do with it is to say so and close it, which gives the spare back
	 for the next one (Bugs07 NET-3).  A listener that left it open would
	 hold the last descriptor there is, and the next client would wait in
	 the backlog for ever again."

	^self class primCommand: 28 with: handle with: nil with: nil
]

{ #category : 'accessing' }
Socket >> peerAddress [
	"The peer's address as text -- `127.0.0.1', or an IPv6 address."
	self checkOpen.
	^self class check: (self class primCommand: 14 with: handle with: nil with: nil)
]

{ #category : 'accessing' }
Socket >> localPort [
	self checkOpen.
	^self class check: (self class primCommand: 13 with: handle with: nil with: nil)
]

{ #category : 'options' }
Socket >> noDelay: aBoolean [
	"Nagle off (true) or on.  A server writing a response in one piece
	 wants it off."
	self checkOpen.
	self class check: (self class primCommand: 15 with: handle with: 0 with: aBoolean)
]

{ #category : 'options' }
Socket >> keepAlive: aBoolean [
	self checkOpen.
	self class check: (self class primCommand: 15 with: handle with: 1 with: aBoolean)
]

{ #category : 'printing' }
Socket >> printOn: aStream [
	aStream nextPutAll: self class name.
	handle isNil
		ifTrue: [aStream nextPutAll: ' (closed)']
		ifFalse: [aStream nextPutAll: ' #'; print: handle]
]
