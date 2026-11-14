"
The File Upload screen's service.  The screen sends a multipart form --
the files as _file-0, _file-1..., anything else as fields -- through
Server.fileUploadSend, and the request answers uploadFileCount,
uploadFileName:, uploadBytes: and saveUploadFile:to:.

Kiss's FileUpload.groovy opens the first file's stream and closes it
again; this one answers how many files came, and the first one's name and
size, and writes a line to the log, so that something visible happens.
Keeping the file is one more line: request saveUploadFile: 0 to: aPath.
Build aPath from uploadFileName:, which is the client's name with any
directory taken off -- or nil, when nothing usable is left -- and never
from the text the client sent: that may be ../backend/services/Users.class.st.
"
Class {
	#name : 'FileUpload',
	#superclass : 'RestService',
	#category : 'Web-Demo'
}

{ #category : 'services' }
FileUpload >> upload [
	| n name |
	n := request uploadFileCount.
	outjson at: 'count' put: n.
	n > 0 ifTrue: [
		name := request uploadFileName: 0.
		outjson at: 'name' put: name;
			at: 'size' put: (request uploadBytes: 0) size.
		"name notNil ifTrue: [request saveUploadFile: 0 to: 'uploads/', name]"].
	RestLog info: 'demo: upload of ', n printString, ' file',
		(n = 1 ifTrue: [''] ifFalse: ['s']),
		(n > 0
			ifTrue: [' -- the first ', (name ifNil: ['with no usable name']), ', ',
				(request uploadBytes: 0) size printString, ' bytes']
			ifFalse: [''])
]
