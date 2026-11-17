"
One reply: the status, the headers by lowercase name, and the body.

    reply status        200
    reply isSuccess     true for 200 to 299
    reply headerAt: 'content-type'
    reply body          a String of bytes, the whole of it
    reply json          the body as a JSONObject
    reply bodyStream    the body as it comes, by the line

The status and the headers are read when the reply is; the body is not,
until somebody asks.  `body' reads the whole of it and keeps it, which is
what HttpClient's get: and post: ask for before they close the connection.
`bodyStream' is an HttpBodyStream over the connection, for a caller who
would rather read as the bytes arrive -- a model's answer a token at a
time -- and is what HttpClient's do: forms leave for the block.  The two do
not mix: a body read whole has no stream left, and a stream read from has
no whole body.

The three ways a body ends, and a status that has none, are the stream's
business (HttpBodyStream), and so is the limit on how much of one this
client will read.  A reply that is not HTTP -- no status line -- is a
NetError here: the other end did not speak it.
"
Class {
	#name : 'HttpClientResponse',
	#superclass : 'Object',
	#instVars : [ 'version', 'status', 'reason', 'headers', 'body', 'bodyStream' ],
	#category : 'HTTP-Client'
}

{ #category : 'instance creation' }
HttpClientResponse class >> readFrom: aStream [
	^self readFrom: aStream maxBodyBytes: HttpBodyStream defaultMaxBodyBytes
]

{ #category : 'instance creation' }
HttpClientResponse class >> readFrom: aStream maxBodyBytes: anInteger [
	^self new readFrom: aStream maxBodyBytes: anInteger
]

{ #category : 'instance creation' }
HttpClientResponse class >> readFrom: aStream maxBodyBytes: anInteger method: aMethod [
	"The reply to a request of that method: see HttpBodyStream, which is
	 where a HEAD's reply is known to have no body (Bugs5 NET-8)."
	^self new readFrom: aStream maxBodyBytes: anInteger method: aMethod
]

{ #category : 'reading' }
HttpClientResponse >> readFrom: aStream [
	^self readFrom: aStream maxBodyBytes: HttpBodyStream defaultMaxBodyBytes
]

{ #category : 'reading' }
HttpClientResponse >> readFrom: aStream maxBodyBytes: anInteger [
	^self readFrom: aStream maxBodyBytes: anInteger method: nil
]

{ #category : 'reading' }
HttpClientResponse >> readFrom: aStream maxBodyBytes: anInteger method: aMethodOrNil [
	"The reply, past any interim ones.

	 A 1xx IS NOT AN ANSWER, it is a note that the answer is coming, and
	 this read used to take the first status line it saw as final.  `103
	 Early Hints' is sent unsolicited by real content delivery networks
	 ahead of the 200, and `100 Continue' by any server that saw an Expect
	 header, so Bugs4 NET-5 got status 103 and an empty body from an
	 ordinary fetch and never read the reply at all.  RFC 7230 says a
	 client must be able to parse and discard any number of them, so the
	 loop is here; the bound is on how many, because a peer that sends
	 nothing but interim responses is a peer holding this process open."
	| interim |
	interim := 0.
	[self readOneFrom: aStream maxBodyBytes: anInteger method: aMethodOrNil.
	 status < 100 or: [status > 199]] whileFalse: [
		(interim := interim + 1) > 8 ifTrue: [
			^NetError new signal: 'the reply is nothing but interim responses']].
	^self
]

{ #category : 'private' }
HttpClientResponse >> readOneFrom: aStream maxBodyBytes: anInteger method: aMethodOrNil [
	"One status line, its headers, and the stream its body would be read
	 from.  An interim reply has no body, which HttpBodyStream already
	 knows from the status, and neither has the reply to a HEAD, which it
	 knows from the method.  The status line is bounded as the headers are
	 (Bugs5 NET-4).

	 THE STATUS IS THREE DIGITS, which is all RFC 7230 lets it be, and
	 nothing else is a status.  asNumber read whatever it could make a
	 number of and stopped at the rest: `-100' was status -100 and `1/2'
	 was status 1 -- each of them a reply this client went on to frame by
	 rules meant for a real status (Bugs5 NET-10).  A server that writes
	 one of those is not speaking HTTP, and that is a NetError."
	| line space rest code |
	line := HttpBodyStream nextLineFrom: aStream limit: HttpBodyStream maxLineBytes.
	(line startsWith: 'HTTP/') ifFalse: [^NetError new signal: 'not an HTTP reply: ', line printString].
	space := line indexOf: Character space.
	space = 0 ifTrue: [^NetError new signal: 'not an HTTP reply: ', line printString].
	version := line copyFrom: 1 to: space - 1.
	rest := (line copyFrom: space + 1 to: line size) trimmed.
	space := rest indexOf: Character space.
	code := space = 0 ifTrue: [rest] ifFalse: [rest copyFrom: 1 to: space - 1].
	(code size = 3 and: [code allSatisfy: [:c | c isDigit]])
		ifFalse: [^NetError new signal: 'not an HTTP status: ', line printString].
	status := code asNumber.
	reason := space = 0 ifTrue: [''] ifFalse: [(rest copyFrom: space + 1 to: rest size) trimmed].
	self readHeadersFrom: aStream.
	bodyStream := HttpBodyStream on: aStream status: status headers: headers
		maxBodyBytes: anInteger method: aMethodOrNil
]

{ #category : 'private' }
HttpClientResponse >> readHeadersFrom: aStream [
	"The headers, by lowercase name.

	 A SECOND HEADER OF THE SAME NAME IS REFUSED where it changes where the
	 body ends -- Content-Length and Transfer-Encoding -- rather than
	 quietly kept last-wins as every header was.  RFC 7230 requires exactly
	 that, and the reason is request smuggling: two Content-Lengths mean
	 this client and whatever is between it and the origin can disagree
	 about where one reply stops and the next begins, and the disagreement
	 is the attack.  Bugs4 NET-9.  A repeated Content-Length of the SAME
	 value is allowed, because that is one framing written twice and there
	 is nothing to disagree about; anything else is a peer this client
	 cannot safely read.  Other repeated headers are still last-wins: they
	 say nothing about framing.

	 BOUNDED, line by line, in total and in number (Bugs5 NET-4): see
	 HttpBodyStream class>>nextLineFrom:limit:.

	 A LINE THAT BEGINS WITH A SPACE OR A TAB CONTINUES THE HEADER ABOVE
	 IT (Bugs08 NET-6).  That is the obsolete line folding RFC 9112
	 section 5.2 tells a user agent to undo -- the fold is a space in the
	 value -- and it was read as a header of its own once its leading
	 whitespace was trimmed away: `X-A: a', then ` Content-Length: 3' on
	 the next line, framed the body at three bytes where the server had
	 sent no length at all.  That is the disagreement between two readers
	 of one reply that the rest of this method refuses.  A continuation
	 with nothing above it is refused; one under a line that was not a
	 header is passed over with it.  And a name with whitespace in it --
	 `Content-Length : 3' -- is refused rather than trimmed, as
	 HttpRequest refuses it: a reader that trims and one that does not see
	 different headers."
	| colon name value old last first |
	headers := Dictionary new.
	last := nil.
	first := true.
	HttpBodyStream headerLinesFrom: aStream do: [:line |
		(line first = Character space or: [line first = Character tab])
			ifTrue: [
				first ifTrue: [^NetError new signal:
					'the reply''s headers begin with a continuation line: ', line printString].
				last isNil ifFalse: [
					headers at: last put: ((headers at: last), ' ', line trimmed) trimmed]]
			ifFalse: [
				last := nil.
				colon := line indexOf: $:.
				colon > 1 ifTrue: [
					name := (line copyFrom: 1 to: colon - 1) asLowercase.
					(name anySatisfy: [:c | c asInteger <= 32 or: [c asInteger = 127]])
						ifTrue: [^NetError new signal: 'the reply has a header name holding whitespace: ',
							name printString].
					value := (line copyFrom: colon + 1 to: line size) trimmed.
					old := headers at: name ifAbsent: [nil].
					(old notNil
					 and: [(name = 'content-length' or: [name = 'transfer-encoding'])
					 and: [old ~= value]])
						ifTrue: [^NetError new signal: 'the reply frames its body two ways: ',
							name, ' is both ', old printString, ' and ', value printString].
					headers at: name put: value.
					last := name]].
		first := false]
]

{ #category : 'accessing' }
HttpClientResponse >> version [
	^version
]

{ #category : 'accessing' }
HttpClientResponse >> status [
	^status
]

{ #category : 'accessing' }
HttpClientResponse >> reason [
	^reason
]

{ #category : 'accessing' }
HttpClientResponse >> headers [
	^headers
]

{ #category : 'accessing' }
HttpClientResponse >> headerAt: aName [
	"The header of that name, in any case, or nil."
	^headers at: aName asLowercase ifAbsent: [nil]
]

{ #category : 'accessing' }
HttpClientResponse >> body [
	"The whole body, read now if it has not been."
	body isNil ifTrue: [
		body := bodyStream upToEnd.
		bodyStream := nil].
	^body
]

{ #category : 'accessing' }
HttpClientResponse >> bodyStream [
	"The body as it arrives, or nil once it has been read whole."
	^bodyStream
]

{ #category : 'accessing' }
HttpClientResponse >> json [
	"The body as a JSONObject; raises JSONError when it is not one.

	 Through `self body', not the variable: the body is read lazily, and
	 in the do: forms it is still on the wire when the block runs, so the
	 variable is nil until something reads it.  Reading the variable here
	 handed nil to the parser and raised for every reply a block parsed
	 without first asking for `body' -- the plain get: and post: only
	 escaped it because they read the body before answering (Bugs07
	 NET-14)."
	^JSONObject fromString: self body
]

{ #category : 'testing' }
HttpClientResponse >> isSuccess [
	^status >= 200 and: [status <= 299]
]

{ #category : 'printing' }
HttpClientResponse >> printOn: aStream [
	aStream nextPutAll: 'HttpClientResponse '; print: status; space; nextPutAll: reason
]
