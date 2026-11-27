"
An HTTP/1.1 request, read from a stream: the request line, the headers, and a
body of the declared length.

READING IS BOUNDED, because the stream is a stranger's.  A request line or
header line longer than 8,192 bytes is refused (414 or 431), more than a
hundred headers is refused (431), a body larger than the server's limit is
refused before it is read (413), and a body with no declared length --
`Transfer-Encoding: chunked' -- is refused (411) rather than parsed, because
a JSON-RPC client always knows how long its document is and a server that
accepted an unbounded body would be a server that could be filled up.  Each
refusal is an HttpError with its status; the connection turns it into the
response.

Header names are kept lower-cased, so headerAt: 'content-type' finds
`Content-Type:' and `CONTENT-TYPE:' alike.  The body is a String of bytes.

FRAMING IS STRICT, because the documented way to run this server is behind a
reverse proxy and two parsers that disagree about where one message ends and
the next begins is the whole of request smuggling.  Lines end with CR LF and
a bare line feed is 400, as is a bare carriage return or a NUL anywhere in a
line (Bugs08 NET-11); a field name with whitespace in it is 400 rather
than trimmed; a second Content-Length is 400 rather than the last one
winning; a Content-Length that is not all digits is 400 rather than as much
of it as asInteger understood; and Transfer-Encoding together with
Content-Length is 400 rather than one of them being preferred.  Each of
those was accepted here, and each was a request whose bytes a proxy in front
could have divided differently (Bugs3 B56).

THE HOST, AND THE REST OF RFC 7230'S MUSTS.  An HTTP/1.1 request with no
Host header is 400, and so is a request of any version with two: RFC 7230
section 5.4 requires both refusals, and with two Hosts a Dictionary kept
the last, which is the one HttpServer>>allowsOrigin: compares the Origin
against, while a proxy in front may have routed by the first -- two
parsers disagreeing about which host the request is for.  A Host whose
value is not a host -- `x y', `x/y', `localhost:8080, evil', a port
over 65535 -- is 400 as well, as RFC 9112 section 3.2 says (Bugs10
NET-3; isHost:).  A target in
absolute form, `POST http://host:8001/rest HTTP/1.1', is read as the path
and query after its authority, as section 5.3.2 says a server must, and
the authority is then the request's Host, as RFC 9112 says an origin
server must take it.  Any other header that comes twice is one value, the
lines joined by `, ' in order (section 3.2.2), so `Connection: close' on
one line and `keep-alive' on the next is a request that asked to close --
the last line no longer overwrites the first (Bugs07 NET-12).

A multipart/form-data body is taken apart on request, into HttpParts, by the
boundary the content type names; formParameters answers the fields among
them as a Dictionary and parts answers everything.  That is the shape a Kiss
front end sends an upload in.

The same parser reads from a SocketStream on a connection and from a
ReadStream on a String, which is how the tests read it without a socket.

EXPECT: 100-CONTINUE.  A client with a large body may send its headers
alone and wait to be told to go on: curl does for every body over a
megabyte, and so do libcurl's users, PHP's Guzzle among them.  RFC 7231
says the server MUST then either answer at once with a final status or
send the interim `100 Continue'.  This parser did neither -- it went
straight to reading a body the client was holding back, and curl waited a
second before sending it anyway, while a client with no such fallback
waited for its own timeout (Bugs07 NET-9).  Whoever reads from a
connection passes readFrom:maxBodyBytes:continue: a block that writes the
interim response, and it is run once the headers have been read and the
length accepted, just before the body is read, for an HTTP/1.1 request
with a body that asks for it.  A refusal the headers already decide -- a
413, a 411 -- is the immediate final status instead, as it always was.  An
expectation other than 100-continue is 417, which RFC 7231 allows; an
HTTP/1.0 request's Expect is ignored, which it requires.
"
Class {
	#name : 'HttpRequest',
	#superclass : 'Object',
	#instVars : [ 'method', 'target', 'path', 'queryString', 'version', 'headers', 'body', 'remoteAddress', 'parts', 'query', 'partsByName' ],
	#category : 'JSON-RPC-Server'
}

{ #category : 'instance creation' }
HttpRequest class >> readFrom: aStream maxBodyBytes: limit [
	"Read one request.  Answer nil if the stream ended before a request
	 line -- the peer went away between requests, which is not an error."
	^self new readFrom: aStream maxBodyBytes: limit continue: nil
]

{ #category : 'instance creation' }
HttpRequest class >> readFrom: aStream maxBodyBytes: limit continue: aBlockOrNil [
	"Read one request, evaluating aBlockOrNil -- which writes `100
	 Continue' on the connection -- when the client is holding its body
	 back until it is told to send it.  See the class comment, EXPECT."
	^self new readFrom: aStream maxBodyBytes: limit continue: aBlockOrNil
]

{ #category : 'instance creation' }
HttpRequest class >> fromString: aString [
	"A request parsed from text, for tests; the body limit is generous."
	^self readFrom: (ReadStream on: aString) maxBodyBytes: 16 * 1024 * 1024
]

{ #category : 'instance creation' }
HttpRequest class >> fromString: aString maxBodyBytes: limit [
	^self readFrom: (ReadStream on: aString) maxBodyBytes: limit
]

{ #category : 'private - reading' }
HttpRequest >> nextLineFrom: aStream limit: anInteger status: statusForTooLong [
	"A line ended by CR LF, of at most anInteger bytes, without its ending;
	 nil at end of stream before any byte.

	 A BARE LINE FEED IS REFUSED, with 400.  RFC 7230 says a recipient MAY
	 accept one and this one does not, because Bugs3 B56 is about the case
	 where accepting it costs something: the documented way to run this
	 server is behind a reverse proxy, and a proxy in front that recognises
	 only CR LF sees a different set of message boundaries in the same bytes
	 than a server that also recognises LF.  Two parsers that disagree about
	 where a request ends is the whole of request smuggling.  A client that
	 cannot manage a carriage return is not a client this server has, and a
	 refusal that names the fault costs it one round trip.

	 The end of the stream is NOT that fault: a connection that stops
	 mid-line answers what it had, and the caller turns a truncated request
	 into `the headers were cut off' or `not a request line'.

	 A BARE CARRIAGE RETURN IS REFUSED TOO, and a NUL, wherever they are in
	 the line (Bugs08 NET-11).  The line ended at LF only, and a CR
	 anywhere but before it stayed in the line: `X: a' CR `Content-Length:
	 37' was one header here, whose value held the CR, and two to a front
	 end that ends a line at CR -- which forwarded one request with a
	 37-byte body, while this server read no body and served those 37
	 bytes as a second request.  That is the smuggling the bare line feed
	 is refused for, from the other side.  RFC 9112 section 2.2 says a
	 bare CR makes the element invalid or is replaced by a space, and RFC
	 9110 section 5.5 says the same of a NUL in a field value; replacing
	 would agree with some front ends and not others, so this refuses.
	 The request line is held to it as well: a CR there reached a
	 handler's 404 page, echoed."
	| out c n line lf cr |
	lf := Character value: 10.
	cr := Character value: 13.
	out := WriteStream on: (String new: 80).
	n := 0.
	[c := aStream next.
	 c isNil ifTrue: [^n = 0 ifTrue: [nil] ifFalse: [out contents]].
	 c = lf] whileFalse: [
		n := n + 1.
		n > anInteger ifTrue: [HttpError status: statusForTooLong reason: 'a line is too long'].
		out nextPut: c].
	line := out contents.
	(line size > 0 and: [line last = cr]) ifFalse: [
		HttpError status: 400 reason: 'a line ends with a bare line feed'].
	line := line copyFrom: 1 to: line size - 1.
	(line includes: cr) ifTrue: [
		HttpError status: 400 reason: 'a line holds a bare carriage return'].
	(line includes: (Character value: 0)) ifTrue: [
		HttpError status: 400 reason: 'a line holds a NUL'].
	^line
]

{ #category : 'private - reading' }
HttpRequest >> readFrom: aStream maxBodyBytes: limit continue: aBlockOrNil [
	| line words count authority |
	headers := Dictionary new.
	line := self nextLineFrom: aStream limit: 8192 status: 414.
	line isNil ifTrue: [^nil].
	"Tolerate one empty line before the request, which some clients send
	 after a body."
	line isEmpty ifTrue: [
		line := self nextLineFrom: aStream limit: 8192 status: 414.
		line isNil ifTrue: [^nil]].
	"THE REQUEST LINE AS RFC 9112 SECTION 3 WRITES IT (Bugs08 NET-12):
	 three parts, ONE space between each; a method that is a token, kept
	 as sent, because the method is case-sensitive (RFC 9110 section 9.1)
	 and `get' upper-cased to GET was a request a proxy in front had passed
	 through as some unknown method; and a version that is `HTTP/' digit
	 `.' digit.  `HTTP/1.1x' was served, and so was a line with two spaces
	 where the grammar has one.  A minor version this server does not know
	 -- `HTTP/1.9' -- is read as HTTP/1.1, as RFC 9110 section 2.5 says a
	 recipient should; another major version is 505."
	words := line substrings: ' '.
	(words size = 3 and: [(line occurrencesOf: $ ) = 2])
		ifFalse: [HttpError status: 400 reason: 'not a request line: ', line].
	method := words first.
	(self isToken: method) ifFalse: [HttpError status: 400 reason: 'not a method: ', method].
	target := words at: 2.
	version := words at: 3.
	(version size = 8 and: [(version beginsWith: 'HTTP/')
	 and: [(version at: 6) isDigit and: [(version at: 7) = $. and: [(version at: 8) isDigit]]]])
		ifFalse: [HttpError status: 400 reason: 'not an HTTP version: ', version].
	(version at: 6) = $1 ifFalse: [HttpError status: 505 reason: 'not HTTP/1: ', version].
	authority := self setTarget: target.
	count := 0.
	[line := self nextLineFrom: aStream limit: 8192 status: 431.
	 line isNil ifTrue: [HttpError status: 400 reason: 'the headers were cut off'].
	 line isEmpty] whileFalse: [ | colon name value |
		count := count + 1.
		count > 100 ifTrue: [HttpError status: 431 reason: 'too many headers'].
		colon := line indexOf: $:.
		colon < 2 ifTrue: [HttpError status: 400 reason: 'not a header: ', line].
		name := (line copyFrom: 1 to: colon - 1) asLowercase.
		"Bugs3 B56: `Content-Length : 25' -- one space before the colon --
		 was read as a header named `content-length ', which headerAt:
		 never finds, so the length was ignored and the body's bytes were
		 read as the next request on the connection.  That is a smuggled
		 request, and it worked.  RFC 7230 says there is no whitespace
		 between a field name and its colon and that a message with any
		 must be rejected; every character at or below a space, and the
		 DEL above them, is refused here rather than trimmed away, because
		 trimming would make this parser agree with a proxy that trims and
		 disagree with one that rejects."
		(name anySatisfy: [:c | c asInteger <= 32 or: [c asInteger = 127]])
			ifTrue: [HttpError status: 400 reason: 'a header name holds whitespace: ', name printString].
		"Two Content-Lengths are two answers to the question of where the
		 body ends.  A Dictionary kept the last of them, which is one of
		 the two answers a proxy in front might not have kept."
		(name = 'content-length' and: [headers includesKey: name])
			ifTrue: [HttpError status: 400 reason: 'two Content-Length headers'].
		"Two Hosts are two answers to which host the request is for: see
		 the class comment, THE HOST (Bugs07 NET-12)."
		(name = 'host' and: [headers includesKey: name])
			ifTrue: [HttpError status: 400 reason: 'two Host headers'].
		value := (line copyFrom: colon + 1 to: line size) trimmed.
		self addHeader: name value: value].
	self readBodyFrom: aStream maxBodyBytes: limit continue: aBlockOrNil.
	"An absolute-form target names the host itself, and RFC 9112 says an
	 origin server uses that and not the Host header.  Only now, after the
	 body: a request that lacked a Host is refused for it whatever its
	 target says, as RFC 7230 section 5.4 requires."
	authority notNil ifTrue: [headers at: 'host' put: authority]
]

{ #category : 'private - reading' }
HttpRequest >> addHeader: aName value: aString [
	"A header line, by its lower-cased name.  A name seen before has this
	 value joined to what it had, after a comma -- RFC 7230 section 3.2.2's
	 combination, which a list-valued field such as Connection means and
	 which leaves a field that is not one plainly malformed rather than
	 silently the last of its lines (Bugs07 NET-12).  Cookie, the field
	 that may not be repeated in HTTP/1.1 but is by HTTP/2 gateways, is
	 joined with the `; ' its own syntax separates pairs with."
	| previous |
	previous := headers at: aName ifAbsent: [nil].
	headers at: aName put: (previous isNil
		ifTrue: [aString]
		ifFalse: [previous, (aName = 'cookie' ifTrue: ['; '] ifFalse: [', ']), aString])
]

{ #category : 'private - reading' }
HttpRequest >> readBodyFrom: aStream maxBodyBytes: limit continue: aBlockOrNil [
	"The body, of the length the headers declare.

	 THE LENGTH IS ALL DIGITS OR IT IS NOT A LENGTH.  asInteger reads as far
	 as it understands and answers what it had, so `Content-Length: 5, 5' --
	 the shape a proxy produces when it folds two of them into one header --
	 answered 5 and left the second body on the connection (Bugs3 B56).
	 Every character is checked instead, and an empty value is refused too.

	 TRANSFER-ENCODING WITH CONTENT-LENGTH is 400 and not 411.  Either
	 header alone has one meaning; the two together have two, and RFC 7230
	 says the message must be rejected rather than resolved in favour of
	 one of them, precisely because the parser in front may resolve it in
	 favour of the other.  Transfer-Encoding on its own stays 411 -- see the
	 class comment: a chunked body is not read here at all."
	| length text |
	(self headerAt: 'transfer-encoding') notNil ifTrue: [
		(self headerAt: 'content-length') notNil
			ifTrue: [HttpError status: 400 reason: 'both Transfer-Encoding and Content-Length'].
		HttpError status: 411 reason: 'a body must declare its length'].
	text := self headerAt: 'content-length'.
	text isNil ifTrue: [
		self refuseWithoutAHost.
		"An expectation is answered whether or not a body follows (Bugs08
		 NET-12): `Expect: foo' on a GET was served, though doc/REST-
		 SERVER.md has always said any other expectation is 417.  With no
		 body there is nothing to continue, so 100-continue asks for
		 nothing here."
		self expectsContinue.
		body := ''.
		^self].
	(text isEmpty or: [text anySatisfy: [:c | c isDigit not]])
		ifTrue: [HttpError status: 400 reason: 'not a length: ', text].
	"A length with more digits than the limit has is over it, and is
	 refused before it is converted (Bugs07 NET-2).  The header line may
	 be 8,192 bytes, and converting 8,150 nines held a worker for 38
	 seconds -- before the 413 it was going to get, before the body, the
	 handler or the session -- while requestSeconds, which bounds the
	 reads, had already stopped counting.  Leading zeros do not count:
	 RFC 7230's length is 1*DIGIT and `007' is seven."
	(self significantDigitsIn: text) > limit printString size
		ifTrue: [HttpError status: 413 reason: 'the body is larger than ', limit printString, ' bytes'].
	length := text asInteger.
	(length isNil or: [length < 0]) ifTrue: [HttpError status: 400 reason: 'not a length: ', text].
	length > limit ifTrue: [HttpError status: 413 reason: 'the body is larger than ', limit printString, ' bytes'].
	self refuseWithoutAHost.
	"The headers are read and the length is accepted: a client waiting to
	 be told to send its body is told now (see the class comment, EXPECT)."
	(self expectsContinue and: [length > 0 and: [aBlockOrNil notNil]])
		ifTrue: [aBlockOrNil value].
	body := aStream next: length.
	body size < length ifTrue: [HttpError status: 400 reason: 'the body was cut off']
]

{ #category : 'private - reading' }
HttpRequest >> refuseWithoutAHost [
	"An HTTP/1.1 request -- any version after 1.0 -- must say which host
	 it is for, and RFC 7230 section 5.4 says the server MUST answer 400
	 when it does not (Bugs07 NET-12).  Asked once the body's framing is
	 settled, so that each framing refusal keeps the status that names
	 it, and before a client holding its body back is told to send it.
	 An empty Host is a Host: the RFC allows one for a target with no
	 authority.

	 AND A HOST IS A HOST (Bugs10 NET-3).  Only its presence and its
	 count were asked, so `Host: x y', `Host: x/y' and `Host:
	 localhost:8080, evil' were served, and every handler's headerAt:
	 'host' answered that text -- the last of them exactly what a front
	 end that joins repeated lines forwards for the two-Host request
	 refused above, so the refusal was one comma away from not being
	 one.  RFC 9112 section 3.2 makes the invalid value a 400 as it does
	 the missing one and the second; see isHost:.  Asked of every
	 version, since an HTTP/1.0 request's Host reaches the handlers too."
	| host |
	host := headers at: 'host' ifAbsent: [nil].
	host isNil ifTrue: [
		version ~= 'HTTP/1.0'
			ifTrue: [HttpError status: 400 reason: 'an HTTP/1.1 request must have a Host header'].
		^self].
	(self isHost: host)
		ifFalse: [HttpError status: 400 reason: 'not a host: ', host printString]
]

{ #category : 'private - reading' }
HttpRequest >> isHost: aString [
	"Whether aString is a Host header's value, or an absolute-form
	 target's authority: RFC 9112 section 3.2's uri-host [ `:' port ], or
	 nothing at all, which the RFC allows for a target with no authority.

	 The host is an IP literal in brackets -- hexadecimal digits, colons
	 and dots, so `[::1]' and `[::ffff:1.2.3.4]' -- or a name of letters,
	 digits, `-', `.', `_' and `~', RFC 3986's unreserved characters, which
	 a dotted IPv4 address is one of.  The port is one to five digits and
	 at most 65535, or there is no colon.  That is narrower than RFC
	 3986's reg-name, which admits percent escapes and the sub-delims
	 ! $ & ' ( ) * + , ; = as well, and deliberately: a comma is the separator a
	 front end joins two Host lines with, the others are no part of any
	 host name DNS or a hosts file can hold, and a request naming one is
	 for no host this server is.  Whitespace, a slash, an `@' and every
	 control character are refused with them (Bugs10 NET-3)."
	| host rest close colon port |
	aString isEmpty ifTrue: [^true].
	aString first = $[
		ifTrue: [
			close := aString indexOf: $].
			close < 3 ifTrue: [^false].
			host := aString copyFrom: 2 to: close - 1.
			(host allSatisfy: [:c | c isDigit
				or: [('abcdefABCDEF:.' includes: c)]]) ifFalse: [^false].
			rest := aString copyFrom: close + 1 to: aString size]
		ifFalse: [
			colon := aString indexOf: $:.
			host := colon = 0 ifTrue: [aString] ifFalse: [aString copyFrom: 1 to: colon - 1].
			(host notEmpty and: [host allSatisfy: [:c | | v |
				v := c asInteger.
				(v between: 48 and: 57) or: [(v between: 65 and: 90)
					or: [(v between: 97 and: 122) or: ['-._~' includes: c]]]]])
				ifFalse: [^false].
			rest := colon = 0 ifTrue: [''] ifFalse: [aString copyFrom: colon to: aString size]].
	rest isEmpty ifTrue: [^true].
	rest first = $: ifFalse: [^false].
	port := rest copyFrom: 2 to: rest size.
	^(port size between: 1 and: 5)
		and: [(port allSatisfy: [:c | c asInteger between: 48 and: 57])
		and: [port asInteger between: 1 and: 65535]]
]

{ #category : 'private - reading' }
HttpRequest >> expectsContinue [
	"Whether the client has said it will send its body only once it is
	 told to -- Expect: 100-continue, in HTTP/1.1.  Any other expectation
	 is 417; an HTTP/1.0 request's Expect is ignored, as RFC 7231 says it
	 must be.  See the class comment, EXPECT."
	| expect |
	expect := self headerAt: 'expect'.
	(expect isNil or: [version = 'HTTP/1.0']) ifTrue: [^false].
	expect asLowercase = '100-continue' ifFalse: [
		HttpError status: 417 reason: 'an expectation this server cannot meet: ', expect].
	^true
]

{ #category : 'private' }
HttpRequest >> isToken: aString [
	"Whether aString is an RFC 9110 token: one or more of the letters, the
	 digits and !#$%&'*+-.^_`|~ -- what a method and a field name are made
	 of."
	^aString notEmpty and: [aString allSatisfy: [:c | | v |
		v := c asInteger.
		(v between: 48 and: 57) or: [(v between: 65 and: 90) or: [(v between: 97 and: 122)
			or: ['!#$%&''*+-.^_`|~' includes: c]]]]]
]

{ #category : 'private' }
HttpRequest >> significantDigitsIn: aString [
	"How many digits aString has after its leading zeros; aString is all
	 digits.  See readBodyFrom:maxBodyBytes:continue:."
	| first |
	first := aString findFirst: [:c | c ~= $0].
	first = 0 ifTrue: [^0].
	^aString size - first + 1
]

{ #category : 'private' }
HttpRequest >> setTarget: aString [
	"The path and the query of the target; answer the authority of an
	 absolute-form target, or nil.

	 THE ABSOLUTE FORM, `http://host:8001/rest?x=1', is what a client
	 sends a proxy and what RFC 7230 section 5.3.2 says a server MUST
	 accept as well.  It used to be taken whole as the path, which no
	 handler matched: 404, or 405 from the static files (Bugs07 NET-12).
	 The scheme is http or https in any case; the authority runs to the
	 first `/', `?' or `#'; an empty one, or one holding userinfo, which
	 an http URI may not carry, is 400.  Nothing after the authority is
	 the path `/'.  Every other target is the origin form, as before."
	| q rest lower start end authority |
	target := aString.
	rest := aString.
	authority := nil.
	"ONE OF THE FOUR FORMS, or 400 (Bugs08 NET-12).  A target that was
	 none of them was percent-decoded into one -- `%2Fecho' reached the
	 /echo handler, which a path rule in front, matching `%2Fecho', had
	 not seen as that path -- and `echo' or `ftp://other/echo' reached
	 the static files as 403.  RFC 9112 section 3.2: the origin form
	 begins with `/'; the absolute form names its scheme; the asterisk is
	 OPTIONS's alone; the authority form is CONNECT's, which this server
	 does not do.  Whitespace and the other control characters are no
	 part of any of them."
	(aString anySatisfy: [:c | c asInteger <= 32 or: [c asInteger = 127]])
		ifTrue: [HttpError status: 400 reason: 'not a request target: ', aString printString].
	(aString = '*' and: [method = 'OPTIONS']) ifTrue: [
		path := '*'.
		queryString := ''.
		^nil].
	lower := aString asLowercase.
	start := (lower beginsWith: 'http://')
		ifTrue: [8]
		ifFalse: [(lower beginsWith: 'https://') ifTrue: [9] ifFalse: [0]].
	start > 0 ifTrue: [
		end := start.
		[end <= aString size and: [('/?#' includes: (aString at: end)) not]]
			whileTrue: [end := end + 1].
		authority := aString copyFrom: start to: end - 1.
		"The authority becomes the request's Host, so it is held to what a
		 Host is: `http://x:99999999/' was served, with that as every
		 handler's host (Bugs10 NET-3).  An empty one, or one holding the
		 userinfo an http URI may not carry, was refused already."
		(authority isEmpty or: [(self isHost: authority) not])
			ifTrue: [HttpError status: 400 reason: 'not a request target: ', aString].
		rest := aString copyFrom: end to: aString size.
		(rest isEmpty or: [rest first ~= $/]) ifTrue: [rest := '/', rest]].
	(rest isEmpty or: [rest first ~= $/])
		ifTrue: [HttpError status: 400 reason: 'not a request target: ', aString].
	q := rest indexOf: $?.
	q = 0
		ifTrue: [path := HttpCodec percentDecodePath: rest. queryString := '']
		ifFalse: [path := HttpCodec percentDecodePath: (rest copyFrom: 1 to: q - 1).
				  queryString := rest copyFrom: q + 1 to: rest size].
	^authority
]

{ #category : 'accessing' }
HttpRequest >> method [
	"GET, POST, ... as sent: the method is case-sensitive, and `get' is
	 not GET."
	^method
]

{ #category : 'accessing' }
HttpRequest >> target [
	"The request target as sent, still encoded: the path and the query,
	 or for the absolute form the whole URI they were taken from."
	^target
]

{ #category : 'accessing' }
HttpRequest >> path [
	"The path, decoded, without the query."
	^path
]

{ #category : 'accessing' }
HttpRequest >> queryString [
	^queryString
]

{ #category : 'accessing' }
HttpRequest >> version [
	^version
]

{ #category : 'accessing' }
HttpRequest >> headers [
	"Every header, by lower-cased name."
	^headers
]

{ #category : 'accessing' }
HttpRequest >> headerAt: aString [
	"The header of that name, whatever its case, or nil."
	^headers at: aString asLowercase ifAbsent: [nil]
]

{ #category : 'accessing' }
HttpRequest >> body [
	^body
]

{ #category : 'accessing' }
HttpRequest >> contentType [
	"The media type without its parameters -- `multipart/form-data' from
	 `multipart/form-data; boundary=...'."
	| full semi |
	full := self headerAt: 'content-type'.
	full isNil ifTrue: [^nil].
	semi := full indexOf: $;.
	^(semi = 0 ifTrue: [full] ifFalse: [full copyFrom: 1 to: semi - 1]) trimmed asLowercase
]

{ #category : 'accessing' }
HttpRequest >> contentTypeParameterAt: aName [
	"A parameter of the content type -- `boundary', `charset' -- or nil.
	 The first of that name; see parametersIn: for how they are read."
	| full key |
	full := self headerAt: 'content-type'.
	full isNil ifTrue: [^nil].
	key := aName asLowercase.
	(self parametersIn: full) do: [:each | each key = key ifTrue: [^each value]].
	^nil
]

{ #category : 'accessing' }
HttpRequest >> remoteAddress [
	^remoteAddress
]

{ #category : 'accessing' }
HttpRequest >> remoteAddress: aString [
	remoteAddress := aString
]

{ #category : 'accessing' }
HttpRequest >> query [
	"The query string as a Dictionary, decoded."
	^query ifNil: [query := HttpCodec parseQuery: queryString]
]

{ #category : 'accessing' }
HttpRequest >> parameterAt: aName [
	"A query parameter, or nil."
	^self query at: aName ifAbsent: [nil]
]

{ #category : 'testing' }
HttpRequest >> isKeepAlive [
	"Whether the client expects the connection to stay open: HTTP/1.1
	 unless it says close, HTTP/1.0 only if it says keep-alive -- and in
	 either, close wins over keep-alive, as RFC 7230 section 6.3 orders
	 them.  The header is a list of options, read by its comma-separated
	 items: repeated lines are one list (addHeader:value:), and an HTTP/1.0
	 `keep-alive, close' is a close (Bugs07 NET-12)."
	| connection options |
	connection := self headerAt: 'connection'.
	options := connection isNil
		ifTrue: [#()]
		ifFalse: [(connection asLowercase substrings: ',') collect: [:each | each trimmed]].
	(options includes: 'close') ifTrue: [^false].
	version = 'HTTP/1.0' ifTrue: [^options includes: 'keep-alive'].
	^true
]

{ #category : 'origins' }
HttpRequest >> origin [
	"The Origin header, which a browser sends with a request from a page
	 on another origin; nil otherwise."
	^self headerAt: 'origin'
]

{ #category : 'origins' }
HttpRequest >> hostName [
	"The host of the Host header, without its port, lowercased; nil when
	 there is no Host."
	^HttpCodec hostOf: (self headerAt: 'host')
]

{ #category : 'origins' }
HttpRequest >> isPreflight [
	"Whether this is the OPTIONS a browser sends before a cross-origin
	 request to ask what it may send: an Origin, and the method it means
	 to use."
	^method = 'OPTIONS'
		and: [self origin notNil
		and: [(self headerAt: 'access-control-request-method') notNil]]
]

{ #category : 'testing' }
HttpRequest >> isMultipart [
	^self contentType = 'multipart/form-data'
]

{ #category : 'testing' }
HttpRequest >> isJson [
	^self contentType = 'application/json'
]

{ #category : 'multipart' }
HttpRequest >> parts [
	"The parts of a multipart body, in order; empty for any other body."
	^parts ifNil: [parts := self parseParts]
]

{ #category : 'multipart' }
HttpRequest >> formParameters [
	"The fields of a multipart body -- the parts that are not files -- as a
	 Dictionary from name to value."
	| dict |
	dict := Dictionary new.
	self parts do: [:part | part isFile ifFalse: [dict at: part name put: part body]].
	^dict
]

{ #category : 'multipart' }
HttpRequest >> partNamed: aString [
	"The first part of that name, or nil.

	 BY A DICTIONARY, built once, and not by a walk along the parts each
	 time.  The walk was linear, and RestRequest>>uploadFileCount asks for
	 _file-0, _file-1 ... until one is missing, so n uploads cost n
	 squared over two comparisons: 1,000 files took 6.5 seconds of a
	 worker and 4,000 -- a 299 KB request, well inside every limit --
	 took 81 (Bugs5 NET-15).  The first part of a name wins, as detect:
	 made it win.  One request is one worker's, so the lazy fill needs no
	 lock, as parts' does not."
	partsByName isNil ifTrue: [ | index |
		index := Dictionary new.
		self parts do: [:p |
			(p name notNil and: [(index includesKey: p name) not])
				ifTrue: [index at: p name put: p]].
		partsByName := index].
	^partsByName at: aString ifAbsent: [nil]
]

{ #category : 'private - multipart' }
HttpRequest >> parseParts [
	"multipart/form-data, RFC 7578: `--boundary' CRLF headers CRLF CRLF
	 body CRLF ... `--boundary--'.  The body of a part ends at the CRLF
	 before the next boundary line.

	 THE BOUNDARY IS 1 TO 70 CHARACTERS, which is what RFC 2046 section
	 5.1.1 allows, and a longer one is 400 before a byte of the body has
	 been looked at.  Both the boundary and the body are the stranger's --
	 the boundary bounded only by the 8,192-byte header line, the body only
	 by maxRequestBytes, 64 MB unless the server says otherwise -- and this
	 runs BEFORE ANYTHING IS AUTHENTICATED.  It has to: the session token
	 is a field of the very form it is taking apart, the reason
	 RestDispatcher>>numberFrom:work: gives for its own cap.  So the cost of
	 this scan is the cost of a request from anyone, and it was the body
	 times the boundary: indexOfSubstring:startingAt: compared the whole
	 pattern at every position, and a 300 KB body with a 2,000-character
	 boundary, both well inside the limits, held a worker past the
	 sixty-second mark with no reply, while maxConnections of them would
	 hold every worker (Bugs6 NET-1).  The search is in C now and stops at
	 the first mismatch; the cap on the boundary bounds what one mismatch
	 can cost on top of that, so the parse is linear in the body with a
	 small constant.  An empty boundary is refused with the long ones --
	 `--' alone would match inside any body and means nothing.

	 AND AT MOST 10,000 PARTS, for the same reason: with the search fixed
	 a megabyte of one-byte fields -- 19,000 parts -- still cost five and
	 a half seconds, nearly all of it in the headers each part is given,
	 and a 64 MB body of them would be six minutes of a worker, which is
	 the finding again by another road.  No form has ten thousand fields;
	 Bugs5 NET-15's four thousand files were an audit's, and they pass.
	 The scan stops where the cap is passed, so the work is bounded there
	 too.

	 A DELIMITER BEGINS A LINE (Bugs08 NET-16).  RFC 2046 section 5.1.1
	 makes it CRLF `--boundary', and forbids the boundary in a part's
	 bytes only on a line by itself or at the start of one; the search
	 here found `--boundary' anywhere, so a file holding it in the middle
	 of a line was cut there and the rest read as a part with no headers
	 -- 400.  See indexOfDelimiter:in:from:."
	| boundary delimiter out position |
	self isMultipart ifFalse: [^#()].
	boundary := self contentTypeParameterAt: 'boundary'.
	boundary isNil ifTrue: [HttpError status: 400 reason: 'a multipart body names no boundary'].
	(boundary isEmpty or: [boundary size > 70]) ifTrue: [
		HttpError status: 400
			reason: 'a multipart boundary is 1 to 70 characters, not ', boundary size printString].
	delimiter := '--', boundary.
	out := OrderedCollection new.
	position := self indexOfDelimiter: delimiter in: body from: 1.
	position = 0 ifTrue: [^out].
	position := position + delimiter size.
	[ | next headerEnd partHeaders partBody |
	 "After a delimiter: `--' ends the body, otherwise CRLF then headers."
	 (position + 1 <= body size and: [(body copyFrom: position to: position + 1) = '--']) ifTrue: [^out].
	 position := self skipLineEndIn: body from: position.
	 headerEnd := self indexOfBlankLineIn: body from: position.
	 headerEnd = 0 ifTrue: [HttpError status: 400 reason: 'a part has no headers'].
	 partHeaders := self parsePartHeaders: (body copyFrom: position to: headerEnd - 1).
	 position := headerEnd.
	 position := self skipLineEndIn: body from: position.
	 position := self skipLineEndIn: body from: position.
	 next := self indexOfDelimiter: delimiter in: body from: position.
	 next = 0 ifTrue: [HttpError status: 400 reason: 'a part is not closed'].
	 partBody := body copyFrom: position to: (self trimLineEndBefore: next in: body) - 1.
	 out size >= 10000 ifTrue: [HttpError status: 400 reason: 'a multipart body has more than 10000 parts'].
	 out add: (HttpPart
		name: (partHeaders at: 'name' ifAbsent: [''])
		fileName: (partHeaders at: 'filename' ifAbsent: [nil])
		contentType: (partHeaders at: 'content-type' ifAbsent: [nil])
		body: partBody).
	 position := next + delimiter size.
	 true] whileTrue
]

{ #category : 'private - multipart' }
HttpRequest >> skipLineEndIn: aString from: i [
	"Past one CRLF or LF at i, if there is one."
	| j |
	j := i.
	(j <= aString size and: [(aString at: j) = (Character value: 13)]) ifTrue: [j := j + 1].
	(j <= aString size and: [(aString at: j) = (Character value: 10)]) ifTrue: [j := j + 1].
	^j
]

{ #category : 'private - multipart' }
HttpRequest >> trimLineEndBefore: i in: aString [
	"The index of the CRLF (or LF) just before i, or i."
	| j |
	j := i.
	(j > 1 and: [(aString at: j - 1) = (Character value: 10)]) ifTrue: [j := j - 1].
	(j > 1 and: [(aString at: j - 1) = (Character value: 13)]) ifTrue: [j := j - 1].
	^j
]

{ #category : 'private - multipart' }
HttpRequest >> indexOfBlankLineIn: aString from: i [
	"The index of the line end that begins a blank line at or after i: the
	 LF of the first CRLF CRLF (or LF LF), or 0."
	| j lf cr |
	lf := Character value: 10.
	cr := Character value: 13.
	j := i.
	[j <= aString size] whileTrue: [
		(aString at: j) = lf ifTrue: [ | k |
			k := j + 1.
			(k <= aString size and: [(aString at: k) = cr]) ifTrue: [k := k + 1].
			(k <= aString size and: [(aString at: k) = lf]) ifTrue: [
				^(j > 1 and: [(aString at: j - 1) = cr]) ifTrue: [j - 1] ifFalse: [j]]].
		j := j + 1].
	^0
]

{ #category : 'private - multipart' }
HttpRequest >> indexOfDelimiter: aDelimiter in: aString from: i [
	"The index of the first aDelimiter -- `--boundary' -- at or after i that
	 begins a line: just after an LF (a CRLF's, or a bare one, which this
	 parser takes as a line end throughout), or at the very start of the
	 body, where the first one may stand with no line before it.  0 when
	 there is none.  The search from i - 1 finds one that begins at i
	 itself, after the line end the part's headers ended with.

	 Only at a line start, because that is where RFC 2046 section 5.1.1
	 puts it and the only place it promises the boundary never appears
	 in a part's own bytes: `abc--boundaryxyz' inside a file is the
	 file's (Bugs08 NET-16).  The LF and the delimiter are searched for
	 together, by the same search in C, so the cost is what it was."
	| k |
	(i = 1 and: [aString size >= aDelimiter size
		and: [(aString copyFrom: 1 to: aDelimiter size) = aDelimiter]]) ifTrue: [^1].
	k := aString
		indexOfSubstring: (String with: (Character value: 10)), aDelimiter
		startingAt: (i - 1 max: 1).
	^k = 0 ifTrue: [0] ifFalse: [k + 1]
]

{ #category : 'private - multipart' }
HttpRequest >> parametersIn: aString [
	"The name=value parameters of a header value, in order, as Associations
	 from the name in lower case to the value: `form-data; name=""f"";
	 filename=""a;b.txt""' gives name -> 'f' and filename -> 'a;b.txt'.
	 A piece with no `=' -- the disposition, the media type -- is not one.

	 A QUOTED VALUE RUNS TO ITS CLOSING QUOTE, semicolons and all (Bugs08
	 NET-16).  Content-Disposition's filename and name, and a content
	 type's parameters, are quoted strings (RFC 7578 section 4.2, RFC 9110
	 section 5.6.4), and the form encoding every browser uses escapes
	 only the quote, CR and LF in them, as %22, %0D and %0A: a `;' is sent
	 as it is.  This split the value at every `;' first, so `a;b.txt'
	 arrived as `""a' -- the lone opening quote left on, since only a
	 matched pair was stripped -- and `report; final.pdf' as `""report',
	 its extension gone.  An unclosed quote runs to the end of the value.

	 Of the quoted-pair escapes, only a backslash before a quote is one
	 here, and it stands for the quote: older clients send a quote that
	 way.  A backslash before anything else is itself, because browsers
	 send it unescaped, and a Windows client's `C:\Users\me\a.txt' must
	 still reach HttpPart>>fileName with its separators."
	| out i n |
	out := OrderedCollection new.
	n := aString size.
	i := 1.
	[i <= n] whileTrue: [ | start name value |
		start := i.
		[i <= n and: [(aString at: i) ~= $; and: [(aString at: i) ~= $=]]]
			whileTrue: [i := i + 1].
		(i <= n and: [(aString at: i) = $=]) ifTrue: [
			name := (aString copyFrom: start to: i - 1) trimmed asLowercase.
			i := i + 1.
			[i <= n and: [(aString at: i) isSeparator]] whileTrue: [i := i + 1].
			(i <= n and: [(aString at: i) = $"])
				ifTrue: [ | v |
					v := WriteStream on: (String new: 32).
					i := i + 1.
					[i <= n and: [(aString at: i) ~= $"]] whileTrue: [
						((aString at: i) = $\ and: [i < n and: [(aString at: i + 1) = $"]])
							ifTrue: [i := i + 1].
						v nextPut: (aString at: i).
						i := i + 1].
					value := v contents.
					"Past the closing quote and anything after it before the next `;'."
					[i <= n and: [(aString at: i) ~= $;]] whileTrue: [i := i + 1]]
				ifFalse: [
					start := i.
					[i <= n and: [(aString at: i) ~= $;]] whileTrue: [i := i + 1].
					value := (aString copyFrom: start to: i - 1) trimmed].
			name isEmpty ifFalse: [out add: name -> value]].
		"Past the `;'."
		i := i + 1].
	^out
]

{ #category : 'private - multipart' }
HttpRequest >> parsePartHeaders: aString [
	"The headers of one part, as a Dictionary: the content-disposition's
	 name and filename parameters flattened in beside content-type.  The
	 parameters are read by parametersIn:, quoted strings whole."
	| dict lf |
	dict := Dictionary new.
	lf := Character value: 10.
	(aString substrings: (String with: lf)) do: [:rawLine | | line colon name value |
		line := rawLine trimmed.
		colon := line indexOf: $:.
		colon > 1 ifTrue: [
			name := (line copyFrom: 1 to: colon - 1) trimmed asLowercase.
			value := (line copyFrom: colon + 1 to: line size) trimmed.
			name = 'content-disposition'
				ifTrue: [
					(self parametersIn: value) do: [:each |
						dict at: each key put: each value]]
				ifFalse: [dict at: name put: value]]].
	^dict
]

{ #category : 'printing' }
HttpRequest >> printOn: aStream [
	aStream nextPutAll: 'HttpRequest '; nextPutAll: (method ifNil: ['?']); space; nextPutAll: (target ifNil: ['?'])
]
