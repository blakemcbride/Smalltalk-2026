"
One part of a multipart/form-data body: a form field, or an uploaded file.

A field has a name and a body and no file name; an upload has all three and a
content type.  The body is a String of bytes either way -- a String in this
image is bytes -- and a file's bytes are not looked at.

An upload's file name is the client's to choose, and a client is not a
browser.  RFC 7578 4.2, by way of RFC 2183 2.3, says a recipient must not
trust directory information in it, so fileName answers only the last
component of what was sent, or nil when that is no plain file name; the
text as it came is rawFileName, for a log or a reply, never for a path.
"
Class {
	#name : 'HttpPart',
	#superclass : 'Object',
	#instVars : [ 'name', 'fileName', 'contentType', 'body' ],
	#category : 'JSON-RPC-Server'
}

{ #category : 'instance creation' }
HttpPart class >> name: aString fileName: fileNameOrNil contentType: typeOrNil body: bytes [
	^self new setName: aString fileName: fileNameOrNil contentType: typeOrNil body: bytes
]

{ #category : 'private' }
HttpPart >> setName: aString fileName: fileNameOrNil contentType: typeOrNil body: bytes [
	name := aString.
	fileName := fileNameOrNil.
	contentType := typeOrNil.
	body := bytes
]

{ #category : 'accessing' }
HttpPart >> name [
	^name
]

{ #category : 'accessing' }
HttpPart >> fileName [
	"The name of the uploaded file, safe to put after a directory: the
	 client's text after its last / or \, or nil when that is empty,
	 begins with a dot (., .. and hidden files alike), or holds a NUL or
	 any other control character.  Nil for a field too; isFile tells the
	 two apart.

	 Bugs08 NET-25.  This answered the parameter as it came, and the demo
	 showed concatenating it onto a directory as the way to keep an
	 upload, so filename=../backend/services/Probe.class.st replaced
	 a service's source -- which the server reloads and runs on the next
	 request.  A browser sends a bare name; a hand-made request sends
	 anything, and RFC 7578 says the recipient must not trust a directory
	 in it.  Both separators count, whatever the host: a Windows client's
	 C:\Users\me\a.txt is a.txt here, and a \ that reached a Windows
	 server would be a separator there.  A name that leaves nothing usable
	 is refused rather than repaired: nil fails loudly in a path, where a
	 made-up name would collide silently."
	| i lastName |
	fileName isNil ifTrue: [^nil].
	i := fileName size.
	[i > 0 and: [(fileName at: i) ~= $/ and: [(fileName at: i) ~= $\]]] whileTrue: [i := i - 1].
	lastName := fileName copyFrom: i + 1 to: fileName size.
	(lastName isEmpty or: [lastName first = $.]) ifTrue: [^nil].
	(lastName anySatisfy: [:c | c value < 32 or: [c value = 127]]) ifTrue: [^nil].
	^lastName
]

{ #category : 'accessing' }
HttpPart >> rawFileName [
	"The filename parameter exactly as the client sent it, or nil for a
	 field: directories, .. and control characters included.  For showing
	 or logging (HttpCodec class>>printableForLog: escapes it), never for
	 building a path -- fileName is that."
	^fileName
]

{ #category : 'accessing' }
HttpPart >> contentType [
	^contentType
]

{ #category : 'accessing' }
HttpPart >> body [
	^body
]

{ #category : 'testing' }
HttpPart >> isFile [
	^fileName notNil
]

{ #category : 'printing' }
HttpPart >> printOn: aStream [
	aStream nextPutAll: 'HttpPart '; nextPutAll: name printString.
	fileName notNil ifTrue: [aStream nextPutAll: ' file '; nextPutAll: fileName printString].
	aStream nextPutAll: ' ('; print: body size; nextPutAll: ' bytes)'
]
