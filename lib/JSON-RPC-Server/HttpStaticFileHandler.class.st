"
Files under a document root, served as they are -- what Tomcat's default
servlet did for a Kiss front end: index.html, the kiss/*.js the page loads,
its images.

Only GET and HEAD.  The path is the request's, decoded, with two refusals
before anything is opened: a segment of `..' -- there is no legitimate reason
for a client to ask for a file above the root, and one that asks is looking
for /etc/passwd -- and a path that is not a path at all.  A directory answers
its index.html.  Anything else that is not a file is 404, including what the
file system refuses to open, because `forbidden' would tell a stranger that
the name exists.

AND A THIRD REFUSAL, WHICH THE TEXT OF THE PATH CANNOT GIVE: the file the
name finally reaches must really be under the root.  Reading the segments
catches `..'; it cannot catch a SYMBOLIC LINK inside the root that points
out of it, because there is nothing in the request to see -- Bugs3 B57 found
`/link' pointing at /etc/passwd served in full, past a filter that was
working exactly as written.  So the file's resolved name and the root's
resolved name are asked of the file system and compared, and a file outside
is 403.  A file system that cannot resolve a name answers nil and the file
is refused: a missing capability must not be a way out of the root.

A HEAD is answered with the same response a GET would get, body and all;
HttpConnection sends it without the body and keeps the Content-Length, so a
HEAD says how long the file is.  It used to answer an empty body here, which
made every HEAD report `Content-Length: 0'.

The content type comes from the extension.  The bytes are read whole and sent
whole; a front end's largest file is a few hundred kilobytes of JavaScript.
"
Class {
	#name : 'HttpStaticFileHandler',
	#superclass : 'Object',
	#instVars : [ 'documentRoot' ],
	#category : 'JSON-RPC-Server'
}

{ #category : 'instance creation' }
HttpStaticFileHandler class >> on: aDirectoryPath [
	^self new setDocumentRoot: aDirectoryPath
]

{ #category : 'private' }
HttpStaticFileHandler >> setDocumentRoot: aString [
	"Without a trailing slash, so that root, '/', name joins cleanly."
	documentRoot := (aString size > 1 and: [aString last = $/])
		ifTrue: [aString copyFrom: 1 to: aString size - 1]
		ifFalse: [aString]
]

{ #category : 'accessing' }
HttpStaticFileHandler >> documentRoot [
	^documentRoot
]

{ #category : 'handling' }
HttpStaticFileHandler >> handle: aRequest [
	| relative full |
	(aRequest method = 'GET' or: [aRequest method = 'HEAD'])
		ifFalse: [
			"RFC 9110 section 15.5.6: a 405 says which methods are allowed
			 (Bugs08 NET-12)."
			^(HttpResponse error: 405 reason: 'only GET and HEAD here')
				headerAt: 'Allow' put: 'GET, HEAD';
				yourself].
	relative := self safeRelativePathFor: aRequest path.
	relative isNil ifTrue: [^HttpResponse error: 403 reason: 'forbidden'].
	full := relative isEmpty ifTrue: [documentRoot] ifFalse: [documentRoot, '/', relative].
	"A DIRECTORY IS ASKED FOR WITH ITS SLASH, and a file without one
	 (Bugs08 NET-13).  `/sub' was answered 200 with sub/index.html, and a
	 browser resolves that page's relative links against `/', not `/sub/':
	 its scripts, styles and images were 404s, or the root's files of the
	 same names.  Apache, nginx and Tomcat's default servlet -- what this
	 handler stands in for -- answer 301 to the path with its slash, and
	 so does this, the query kept.  The other way round, `/hello.txt/' was
	 a second name for /hello.txt, since the empty segments were dropped,
	 which a cache or an access rule keyed on the path takes for a
	 different resource; a file named with a slash after it is 404.
	 Whether the path has its slash is asked of its last segment, not of
	 its last character: see asksWithItsSlash: (Bugs10 NET-2)."
	(self isDirectory: full)
		ifTrue: [
			(self asksWithItsSlash: aRequest path) ifFalse: [^self redirectToDirectory: aRequest].
			full := full, '/index.html']
		ifFalse: [
			(self asksWithItsSlash: aRequest path)
				ifTrue: [^HttpResponse notFound: 'not found: ', aRequest path]].
	(self isFile: full) ifFalse: [^HttpResponse notFound: 'not found: ', aRequest path].
	(self isWithinDocumentRoot: full) ifFalse: [^HttpResponse error: 403 reason: 'forbidden'].
	"The body is read for a HEAD too, and thrown away by the connection.
	 That is a file read nobody uses, and it is the price of a HEAD that
	 answers the length a GET would have: the alternative is a second way of
	 measuring a file, which is a second thing to be wrong.

	 A FILE THAT WILL NOT OPEN IS 404, which is what the class comment has
	 said since it was written and what the code did not do: the read
	 raised, nothing here caught it, and HttpServer>>dispatch: turned it
	 into HTTP 500 with a line in the log (Bugs4).  A 500 is the server
	 saying something is wrong with the SERVER, and nothing is: the file
	 exists and this process may not read it, which is a fact about the
	 file system.  404 rather than 403 on purpose, and the class comment
	 gives the reason -- `forbidden' tells a stranger that the name exists,
	 and the whole point of the refusal is that they learn nothing.  The
	 line in the log stays, because a file under the document root that
	 cannot be read is usually a deployment that got its permissions wrong
	 and the operator is the one who can fix it."
	^[HttpResponse
		bytes: (self contentsOf: full)
		contentType: (HttpCodec mimeTypeForName: full)]
		on: Error
		do: [:e |
			e class == HttpError ifTrue: [e pass].
			self reportOnStandardError: 'static: ', full, ' could not be read: ',
				e class name, ': ', (e messageText ifNil: ['no reason given']).
			HttpResponse notFound: 'not found: ', aRequest path]
]

{ #category : 'private' }
HttpStaticFileHandler >> asksWithItsSlash: aPath [
	"Whether the decoded path names what it reaches with a slash after
	 it: its last segment is empty, as in `/sub/', or a single dot, as in
	 `/sub/.'.

	 The rule in handle: -- a directory is asked for with its slash, a
	 file without one -- was asked of the path's last CHARACTER, after
	 safeRelativePathFor: had already thrown the empty and the dot
	 segments away to find the file.  `/hello.txt/.' does not end with a
	 slash, its dot was dropped, and the file was served 200: the second
	 name for /hello.txt that Bugs08 NET-13 closed for `/hello.txt/' was
	 open one character further on, and `/sub/index.html/.' the same
	 (Bugs10 NET-2).  RFC 3986 section 5.2.4 reduces a final `/.' to `/',
	 so `/hello.txt/.' IS `/hello.txt/', and asked of the last segment the
	 two get the one answer, 404; `/sub/.' is `/sub/' and is the
	 directory's index, not a redirect to `/sub/./'.  A `%2E' is decoded
	 to a dot before this is asked, as RFC 3986 says an unreserved
	 character's escape is the character.  A last segment of `..' never
	 gets here: it is 403."
	| last |
	last := aPath copyFrom: (aPath findLast: [:c | c = $/]) + 1 to: aPath size.
	^last isEmpty or: [last = '.']
]

{ #category : 'private' }
HttpStaticFileHandler >> redirectToDirectory: aRequest [
	"301 to the directory aRequest names, with the slash it was asked for
	 without -- see handle:.  The Location is the target as it was sent,
	 still encoded, so it names what the client asked for and nothing this
	 server decoded: the path of an absolute-form target, then the slash,
	 then the query.  Its leading slashes are made one: `//sub' is a
	 directory here, the empty segment dropped, and `//sub/' as a
	 Location is the HOST sub to a browser -- a redirect off this site
	 to whatever a link names."
	| raw q location |
	raw := aRequest target.
	(raw beginsWith: '/') ifFalse: [ | i |
		i := (raw indexOf: $:) + 3.
		[i <= raw size and: [('/?' includes: (raw at: i)) not]] whileTrue: [i := i + 1].
		raw := raw copyFrom: i to: raw size.
		(raw isEmpty or: [raw first ~= $/]) ifTrue: [raw := '/', raw]].
	[raw size > 1 and: [(raw at: 2) = $/]] whileTrue: [raw := raw copyFrom: 2 to: raw size].
	q := raw indexOf: $?.
	location := q = 0
		ifTrue: [raw, '/']
		ifFalse: [(raw copyFrom: 1 to: q - 1), '/', (raw copyFrom: q to: raw size)].
	^(HttpResponse status: 301 body: 'moved to ', location contentType: 'text/plain')
		headerAt: 'Location' put: location;
		yourself
]

{ #category : 'private' }
HttpStaticFileHandler >> isWithinDocumentRoot: aPath [
	"Whether the file that name reaches is really under the root.

	 Both names are resolved -- every dot segment and every symbolic link --
	 and the file's must be the root's, or the root's followed by a
	 separator.  The prefix alone is not enough: a root of /srv/www would
	 otherwise admit /srv/www-old, which is a different directory whose
	 name happens to start the same way.  Both separators are accepted
	 because this method has no platform test in it, for the reason
	 safeRelativePathFor: gives.

	 Resolved on every request rather than once at construction, and that
	 is deliberate: eight workers share one handler, an instance variable
	 filled in lazily is shared mutable state, and a link can be made after
	 the server starts -- a cached answer would then be the answer to a
	 question about a directory that has since changed.  It is one call to
	 the file system beside the several a served file already costs.

	 A ROOT THAT ENDS IN A SEPARATOR is the root of a file system -- `/',
	 or `C:\' -- the one directory whose resolved name keeps its separator,
	 and there the prefix is the whole test (Bugs10 SIDE-35).  Asked for
	 the separator after it, as for any other root, a root of `/' found
	 `/etc/hostname''s `e' where the separator should be and refused every
	 file there is: a server given the whole file system served nothing.
	 What it admits is every name that resolves, which is what a root of
	 `/' means; a name that resolves to nothing is still refused, above."
	| root real |
	root := Disk realPathNamed: documentRoot.
	real := Disk realPathNamed: aPath.
	(root isNil or: [real isNil or: [root isEmpty]]) ifTrue: [^false].
	real = root ifTrue: [^true].
	real size > root size ifFalse: [^false].
	(real copyFrom: 1 to: root size) = root ifFalse: [^false].
	('/\' includes: root last) ifTrue: [^true].
	^('/\' includes: (real at: root size + 1))
]

{ #category : 'private' }
HttpStaticFileHandler >> safeRelativePathFor: aPath [
	"The path relative to the root, or nil if it must not be served.

	 The escape this refuses is `..', and the way it refuses it is by
	 splitting the DECODED path on its separators and looking at each
	 segment -- decoded first, so `%2F' is a real slash by the time the
	 split happens and cannot smuggle a segment past.

	 A BACKSLASH is a separator too, on Windows, and this method has no
	 platform test in it -- nor should it, since a path arrives from the
	 network and the machine that serves it is not the machine that wrote
	 it.  Splitting on `/' alone left `..\..\..\windows\win.ini' as ONE
	 segment, which is not `..', so it passed the filter and reached fopen
	 intact.  Windows.md says the platform is supported.

	 A segment holding a backslash is therefore refused outright rather than
	 split on it.  Refusing is the choice with no wrong answer in it:
	 splitting would turn a POSIX file legitimately named `a\b' into the
	 path a/b and serve a DIFFERENT file, where refusing only declines to
	 serve a name nobody should be asking for over HTTP.  A NUL is refused
	 the same way and for the same reason -- it truncates the name inside
	 the C library."
	| segments out |
	(aPath isEmpty or: [aPath first ~= $/]) ifTrue: [^nil].
	segments := (aPath substrings: '/') reject: [:s | s isEmpty or: [s = '.']].
	(segments anySatisfy: [:s |
		s = '..'
			or: [(s includes: $\)
			or: [s includes: (Character value: 0)]]]) ifTrue: [^nil].
	out := WriteStream on: (String new: aPath size).
	segments do: [:s | out nextPutAll: s] separatedBy: [out nextPut: $/].
	^out contents
]

{ #category : 'private' }
HttpStaticFileHandler >> isDirectory: aPath [
	^Disk isDirectoryNamed: aPath
]

{ #category : 'private' }
HttpStaticFileHandler >> isFile: aPath [
	| dir name |
	(self isDirectory: aPath) ifTrue: [^false].
	dir := FileDirectory directoryFromName: aPath setFileName: [:n | name := n].
	^[dir includesKey: name] on: Error do: [:e | false]
]

{ #category : 'private' }
HttpStaticFileHandler >> contentsOf: aPath [
	| dir name stream |
	dir := FileDirectory directoryFromName: aPath setFileName: [:n | name := n].
	stream := (dir findKey: name) asFileStream.
	^[stream contentsOfEntireFile] ensure: [stream close]
]
