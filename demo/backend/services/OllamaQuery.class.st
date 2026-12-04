"
The Ollama screen's service: is the local Ollama up, what models has it,
and what does one of them say.  Kiss's OllamaQuery.groovy.

The screen keeps the conversation itself and sends the whole of it back
as the prompt each time, so this side is stateless, as every service here
is.  A model can take a long time; the wait parks this request's process
and no worker, and is bounded by `OllamaTimeoutSeconds' in server.json
when it is there -- Kiss reads the same name from its ini -- and by five
minutes otherwise.  `OllamaUrl' in server.json points at a server other
than http://localhost:11434.

None of the three uses the database, and each gives the request's
connection back to the pool before it asks Ollama anything.  The
dispatcher takes a connection for every service call and keeps it until
the method returns, which for a model's answer is seconds to minutes: with
eight questions outstanding the pool's eight connections were all held
waiting on the model, and every other request of every user -- Login, the
CRUD screen, addNumbers, which needs no database either -- waited thirty
seconds in the pool and was refused `every database connection was busy
for 30 seconds' (Bugs10 NET-12).

Kiss's servlet.setTimeout(0) has no counterpart: this server does not
time out a request that is being served, only a connection that is idle
between requests.
"
Class {
	#name : 'OllamaQuery',
	#superclass : 'RestService',
	#category : 'Web-Demo'
}

{ #category : 'private' }
OllamaQuery >> ollama [
	| ollama timeout serverUrl |
	ollama := Ollama new.
	serverUrl := request environmentAt: 'OllamaUrl'.
	serverUrl notNil ifTrue: [ollama url: serverUrl].
	timeout := request environmentAt: 'OllamaTimeoutSeconds'.
	(timeout isKindOf: Integer) ifTrue: [ollama timeoutSeconds: timeout].
	^ollama
]

{ #category : 'private' }
OllamaQuery >> releaseDatabase [
	"Give the pooled connection back before waiting on Ollama, which this
	 service never needs it for: see the class comment (Bugs10 NET-12).
	 Rolled back, as nothing was done in it.  db is nil afterwards
	 (Bugs11 SIDE-8)."
	request closeConnection: false
]

{ #category : 'services' }
OllamaQuery >> isOllamaUp [
	self releaseDatabase.
	outjson at: 'isOllamaUp' put: self ollama isUp
]

{ #category : 'services' }
OllamaQuery >> listModels [
	self releaseDatabase.
	outjson at: 'models' put: (JSONArray withAll: self ollama models)
]

{ #category : 'services' }
OllamaQuery >> ask [
	| answer |
	self releaseDatabase.
	answer := (self ollama model: (injson stringAt: 'model'); yourself) send: (injson stringAt: 'prompt').
	outjson at: 'textResponse' put: answer;
		at: 'htmlResponse' put: (Ollama toHtml: answer)
]
