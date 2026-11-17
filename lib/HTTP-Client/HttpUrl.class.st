"
The parts of an http URL a client needs: the scheme, the host, the port,
and the rest -- path and query as one string, which is what goes on the
request line.

    (HttpUrl fromString: 'http://localhost:11434/api/tags') host    'localhost'
    ... port    11434
    ... path    '/api/tags'
    ... hostHeader    'localhost:11434'

No more than that: no user and password, no fragment (it is dropped, since
it is never sent), no percent-decoding
-- the path is sent as it was given, which is what a caller who wrote it
wants.  A URL with no `://', or no host, is refused with a NetError, and so
is one holding a space or a control character, and one whose scheme -- at
the front, before the `://' -- is not http or https: see setFromString:.
An empty port, `http://host:/', is the scheme's own.
isSecure says whether the scheme is https, which the client answers with
TLS when the build has it and refuses by name when it does not.
"
Class {
	#name : 'HttpUrl',
	#superclass : 'Object',
	#instVars : [ 'scheme', 'host', 'port', 'path' ],
	#category : 'HTTP-Client'
}

{ #category : 'instance creation' }
HttpUrl class >> fromString: aString [
	^self new setFromString: aString
]

{ #category : 'private' }
HttpUrl >> setFromString: aString [
	"A URL holds no control character and no space, and this is where that
	 is settled rather than at each of the three places a part of it goes on
	 the wire.  The request line is `METHOD target HTTP/1.1' and the Host
	 header is the authority: a CR or an LF anywhere in the text writes
	 headers of the caller's stranger's choosing, and a space in the target
	 writes a second request line (Bugs4 NET-3).  A URL that really wants
	 one of those characters spells it percent-escaped, which is what the
	 escapes are for; nothing here decodes, so an escape stays an escape all
	 the way to the wire."
	| i rest slash hostPort colon close portText |
	(aString anySatisfy: [:c | c asInteger <= 32 or: [c asInteger = 127]])
		ifTrue: [^NetError new signal:
			'a URL with a space or a control character in it: ', aString printString].
	"THE SCHEME IS AT THE FRONT AND IS HTTP OR HTTPS (Bugs08 NET-21).  It
	 was whatever came before the first `://' anywhere in the text, and
	 nothing looked at it: `httpss://', `ftp://' and `x://' were all
	 fetched, as plain HTTP to port 80 since only exactly `https' meant
	 TLS -- so a typo that lost the caller's TLS sent the request,
	 Authorization header and all, in clear text -- and a URL that had
	 lost its scheme, `host:8080/api?next=http://other/p', took the
	 scheme `host:8080/api?next=http' and went to `other'.  A scheme is
	 RFC 3986's ALPHA *( ALPHA / DIGIT / + / - / . ) at the very start,
	 and only http and https are fetched; anything else is a NetError
	 before a connection is made."
	i := (aString notEmpty and: [self isSchemeStart: aString first]) ifTrue: [2] ifFalse: [0].
	i > 0 ifTrue: [
		[i <= aString size and: [self isSchemeCharacter: (aString at: i)]] whileTrue: [i := i + 1].
		(i + 2 <= aString size and: [(aString copyFrom: i to: i + 2) = '://']) ifFalse: [i := 0]].
	i = 0 ifTrue: [^NetError new signal: 'not a URL: ', aString printString].
	scheme := (aString copyFrom: 1 to: i - 1) asLowercase.
	(scheme = 'http' or: [scheme = 'https']) ifFalse: [
		^NetError new signal: 'not an http or https URL: ', aString printString].
	rest := aString copyFrom: i + 3 to: aString size.
	"THE AUTHORITY ENDS AT THE FIRST `/', `?' OR `#', as RFC 3986 says,
	 and not at the first slash alone: `http://127.0.0.1?x=1' had the host
	 `127.0.0.1?x=1', which the resolver could not find.  The query of a
	 URL with no path goes after a path of `/'.  THE FRAGMENT IS DROPPED:
	 it names a place in the document for whoever displays it, RFC 7230
	 says it is never sent, and it went out on the request line, where a
	 server may refuse it or route by it (Bugs5 NET-11)."
	slash := rest findFirst: [:c | c = $/ or: [c = $? or: [c = $#]]].
	hostPort := slash = 0 ifTrue: [rest] ifFalse: [rest copyFrom: 1 to: slash - 1].
	path := slash = 0 ifTrue: ['/'] ifFalse: [rest copyFrom: slash to: rest size].
	(path indexOf: $#) > 0 ifTrue: [path := path copyFrom: 1 to: (path indexOf: $#) - 1].
	(path isEmpty or: [path first ~= $/]) ifTrue: [path := '/', path].
	portText := nil.
	(hostPort notEmpty and: [hostPort first = $[])
		ifTrue: [
			"an IPv6 literal: the host is the brackets and what is in them"
			close := hostPort indexOf: $].
			close = 0 ifTrue: [^NetError new signal: 'not a URL: ', aString printString].
			host := hostPort copyFrom: 1 to: close.
			close < hostPort size ifTrue: [
				(hostPort at: close + 1) = $: ifFalse: [^NetError new signal: 'not a URL: ', aString printString].
				portText := hostPort copyFrom: close + 2 to: hostPort size]]
		ifFalse: [
			colon := hostPort indexOf: $:.
			colon = 0
				ifTrue: [host := hostPort]
				ifFalse: [
					host := hostPort copyFrom: 1 to: colon - 1.
					portText := hostPort copyFrom: colon + 1 to: hostPort size]].
	host isEmpty ifTrue: [^NetError new signal: 'a URL with no host: ', aString printString].
	"An empty port is the scheme's own, as RFC 3986 section 3.2.3 says:
	 `http://host:/' is port 80, where it was `not a port' (Bugs08
	 NET-21)."
	(portText notNil and: [portText isEmpty]) ifTrue: [portText := nil].
	portText isNil
		ifTrue: [port := scheme = 'https' ifTrue: [443] ifFalse: [80]]
		ifFalse: [
			port := self portFrom: portText.
			port isNil ifTrue: [^NetError new signal: 'not a port: ', aString printString]]
]

{ #category : 'private' }
HttpUrl >> isSchemeStart: aCharacter [
	"An ASCII letter: what a scheme begins with (RFC 3986 section 3.1)."
	^aCharacter asInteger < 128 and: [aCharacter isLetter]
]

{ #category : 'private' }
HttpUrl >> isSchemeCharacter: aCharacter [
	"An ASCII letter or digit, `+', `-' or `.': what the rest of a scheme
	 is made of (RFC 3986 section 3.1)."
	^aCharacter asInteger < 128
		and: [aCharacter isLetter or: [aCharacter isDigit or: ['+-.' includes: aCharacter]]]
]

{ #category : 'private' }
HttpUrl >> portFrom: aString [
	"The port text as an Integer, or nil for text that is not all digits:
	 asNumber answers 0 for `notaport', which is a port nobody meant.

	 NIL, TOO, FOR A NUMBER NO PORT CAN BE.  A port is sixteen bits, and
	 `:98304' went to the resolver as it was and reached port 32768 --
	 past any allow-list a caller had checked this number against (Bugs5
	 NET-12).  Socket refuses the same numbers by name; this refuses them
	 where the URL is read, so the URL is never a valid-looking one."
	| n |
	(aString isEmpty or: [(aString allSatisfy: [:c | c isDigit]) not]) ifTrue: [^nil].
	n := aString asNumber.
	(n between: 1 and: 65535) ifFalse: [^nil].
	^n
]

{ #category : 'accessing' }
HttpUrl >> scheme [
	^scheme
]

{ #category : 'accessing' }
HttpUrl >> host [
	^host
]

{ #category : 'accessing' }
HttpUrl >> connectHost [
	"The host as the resolver wants it: an IPv6 literal without its
	 brackets.  host keeps them, because the Host header and the printed
	 URL need them -- `::1:8080' is not a host and a port -- and the
	 resolver does not: `[::1]' is `Name or service not known'.  They were
	 stripped only on the way to TLS, so an http URL to an IPv6 literal
	 could not be fetched at all (Bugs5 NET-11)."
	^(host size > 2 and: [host first = $[ and: [host last = $]]])
		ifTrue: [host copyFrom: 2 to: host size - 1]
		ifFalse: [host]
]

{ #category : 'accessing' }
HttpUrl >> port [
	^port
]

{ #category : 'accessing' }
HttpUrl >> path [
	"The request target: the path and the query, as given; '/' when none."
	^path
]

{ #category : 'accessing' }
HttpUrl >> hostHeader [
	"What the Host header carries: the port only when it is not the
	 scheme's own."
	^(port = (scheme = 'https' ifTrue: [443] ifFalse: [80]))
		ifTrue: [host]
		ifFalse: [host, ':', port printString]
]

{ #category : 'testing' }
HttpUrl >> isSecure [
	^scheme = 'https'
]

{ #category : 'printing' }
HttpUrl >> printOn: aStream [
	aStream nextPutAll: scheme; nextPutAll: '://'; nextPutAll: self hostHeader; nextPutAll: path
]
