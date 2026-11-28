"
A listening socket: it makes Sockets and never carries bytes itself.

accept waits the way every wait in this package waits -- armed, on a
Semaphore the VM's network thread signals -- so a server with no clients yet
costs no worker at all.  The scheduler knows about the armed listener, which
is why an image whose only process is waiting in accept is a server with no
clients rather than a deadlock.
"
Class {
	#name : 'ServerSocket',
	#superclass : 'Socket',
	#category : 'Network'
}

{ #category : 'instance creation' }
ServerSocket class >> listenOn: portInteger [
	"Listen on every interface.  Port 0 asks for one the system picks, which
	 localPort then answers -- what a test wants."
	^self listenOn: portInteger address: nil backlog: 128
]

{ #category : 'instance creation' }
ServerSocket class >> listenOn: portInteger address: hostStringOrNil backlog: backlogInteger [
	"Listen on one interface -- `127.0.0.1' for loopback only, nil for all.
	 The listener the VM makes is closed if its hand-over to the socket is
	 cut short, as accept's connection is (Bugs10 SIDE-14)."
	| socket answer |
	self checkPort: portInteger from: 0.
	socket := self new.
	^[answer := self primCommand: 3 with: hostStringOrNil with: portInteger with: backlogInteger.
	  socket setHandle: (self check: answer)]
		ifCurtailed: [socket closeHandedOver: answer]
]

{ #category : 'accepting' }
ServerSocket >> accept [
	"Wait for a connection and answer it as a Socket.

	 The connection is closed if its hand-over to the Socket is cut short
	 (Bugs10 SIDE-14).  It was `^Socket onHandle: (self class check:
	 answer)' after the loop, two activations, an allocation and
	 setHandle:'s after the accept had taken the connection from the
	 kernel, and an OutOfMemory or RecursionDepthExceeded raised at any of
	 them left it open in the VM and known to nobody: a descriptor, and a
	 slot in the VM's table of sockets, for every such error in an accept
	 loop -- at two depths of 91 around a ceiling of 2000.  The wait is
	 inside the ifCurtailed: so that the handle is stored there as the
	 accept answers it, and the Socket is made before the wait, where an
	 error loses nothing; a wait cut short has false or nothing to close.
	 See Socket>>closeHandedOver:."
	| socket answer |
	socket := Socket new.
	^[[self checkOpen.
	   answer := self class primCommand: 4 with: handle with: nil with: nil.
	   answer == false] whileTrue: [self waitReadable].
	  socket setHandle: (self class check: answer)]
		ifCurtailed: [socket closeHandedOver: answer]
]

{ #category : 'accepting' }
ServerSocket >> acceptTimeout: milliseconds [
	"Wait up to milliseconds for a connection; answer it, or nil.  The
	 accept decides, and the deadline is kept here -- see receiveInto:timeout:.
	 Handed over as accept hands it over (Bugs10 SIDE-14); the ^nil of a
	 deadline passed goes through the unwind block with nothing to close."
	| socket deadline answer |
	deadline := Time millisecondClockValue + milliseconds.
	socket := Socket new.
	^[[self checkOpen.
	   answer := self class primCommand: 4 with: handle with: nil with: nil.
	   answer == false] whileTrue: [ | left |
		left := deadline - Time millisecondClockValue.
		left <= 0 ifTrue: [^nil].
		self waitReadableTimeout: left].
	  socket setHandle: (self class check: answer)]
		ifCurtailed: [socket closeHandedOver: answer]
]

{ #category : 'reading' }
ServerSocket >> receiveInto: aString [
	^NetError new signal: 'a listening socket carries no bytes'
]

{ #category : 'writing' }
ServerSocket >> send: aString [
	^NetError new signal: 'a listening socket carries no bytes'
]
