"
A conversation with a model: what was asked and what was answered, sent
whole with every question so that the model remembers -- the service does
not.

    talk := llm conversation.
    talk ask: 'My name is Ada.'.
    talk ask: 'What is my name?'.
    talk ask: 'Say it again, slowly' do: [:piece | Transcript show: piece].
    talk messages                                   what has been said, in the service's shape
    talk clear

    talk tools: (Array with: aTool with: anotherTool).
    talk ask: 'What time is it in Tokyo?'          the tool runs; the answer is the model's

The messages are kept in the service's own shape -- Anthropic's content
blocks, OpenAI's tool_calls -- because a tool exchange has to be echoed
back exactly as the service wrote it, and because the shape is the
model's business and not this class's.  A conversation belongs to one
model; to talk to another, start another.

Tools are the conversation's, not the model's: the same model answers a
plain question in one conversation and runs tools in another.  With tools
the answer is whole, not streamed; the LLM class comment says why.

An ask that fails -- the service refusing, a timeout, a tool raising --
leaves messages as it was before the ask, so the conversation can go on
and the same question can be asked again.
"
Class {
	#name : 'LLMConversation',
	#superclass : 'Object',
	#instVars : [ 'llm', 'messages', 'tools' ],
	#category : 'LLM'
}

{ #category : 'instance creation' }
LLMConversation class >> on: anLLM [
	^self new setLLM: anLLM
]

{ #category : 'private' }
LLMConversation >> setLLM: anLLM [
	llm := anLLM.
	messages := OrderedCollection new
]

{ #category : 'accessing' }
LLMConversation >> llm [
	^llm
]

{ #category : 'accessing' }
LLMConversation >> messages [
	"What has been said, in the service's shape, oldest first."
	^messages
]

{ #category : 'accessing' }
LLMConversation >> tools [
	^tools
]

{ #category : 'configuration' }
LLMConversation >> tools: aCollection [
	"The LLMTools the model may call in this conversation; nil for none."
	tools := aCollection
]

{ #category : 'configuration' }
LLMConversation >> addTool: anLLMTool [
	tools := (tools ifNil: [#()]) asOrderedCollection add: anLLMTool; yourself
]

{ #category : 'configuration' }
LLMConversation >> clear [
	"Forget everything said."
	messages := OrderedCollection new
]

{ #category : 'asking' }
LLMConversation >> ask: aPrompt [
	"The model's answer, remembering both."
	^self ask: aPrompt image: nil do: nil
]

{ #category : 'asking' }
LLMConversation >> ask: aPrompt do: aBlock [
	"The answer as it comes, each piece to aBlock."
	^self ask: aPrompt image: nil do: aBlock
]

{ #category : 'asking' }
LLMConversation >> ask: aPrompt image: aPathOrNil [
	^self ask: aPrompt image: aPathOrNil do: nil
]

{ #category : 'asking' }
LLMConversation >> ask: aPrompt image: aPathOrNil do: aBlockOrNil [
	"The answer, as the others; and an ask that fails leaves the
	 conversation as it was before it.

	 A FAILED ASK IS TAKEN BACK WHOLE (Bugs08 NET-19).  The question went
	 into messages before it was sent, and the tool loop adds the model's
	 turn that asks for tools before it runs them, so a failure left
	 either behind.  A tool that raised -- which LLMTool's comment makes
	 the caller's error, raised out of the ask -- left a tool_use (or
	 tool_calls) with no result after it, which both services refuse in
	 every later request of the conversation, 400 about the request rather
	 than about the tool, until clear threw the whole history away.  Any
	 other failure -- a 529 the service calls transient, a timeout, a
	 malformed reply -- left the question unanswered, and asking it again,
	 the natural retry, sent it twice in a row.  Taken back to its size
	 before the ask, the conversation holds only complete exchanges, and
	 the same ask can simply be made again.  ifCurtailed: covers every way
	 out but the answer: an error handled outside, a terminate, an
	 unwind."
	| before |
	before := messages size.
	^[messages add: (llm userMessage: aPrompt image: aPathOrNil).
	  llm answerFor: messages tools: tools do: aBlockOrNil]
		ifCurtailed: [[messages size > before] whileTrue: [messages removeLast]]
]
