"
The Debugger's context inspector, given a field for each temporary a
method shares with its blocks.

In the closures dialect a temporary that a block writes -- and every
temporary the compiler puts beside it -- lives in an Array, the temp
vector, and the frame holds the Array in one slot.  MethodContext>>tempNames
names that slot after what it holds, `[log sum]' (Bugs07 X-27), and 1983's
ContextInspector listed it as a field like any other: it showed the Array
as the value, and accept stored whatever was evaluated straight into the
slot with tempAt:put:.  So changing `sum' -- select the field, type 100,
accept -- replaced the vector itself with 100, and the next push or store
of a shared temporary found a SmallInteger where the vector belongs: the
activation was abandoned with CorruptMethod and the computation's answer
lost (Bugs08 GUI-10).  Neither name could be seen or changed on its own,
in the block's frame or the method's.

Now each name in a vector's slot is a field of its own, read from and
written into the vector -- (object tempAt: slot) at: k -- as Pharo's
debugger does, and the vector's slot is not a field at all, so it cannot
be replaced.  A vector the frame has not made yet (its slot still nil)
shows its names as nil and refuses an accept.  A name met twice in the
frame is told apart as `k(2)', as tempNames tells its slots apart.
"
Extension { #name : 'ContextInspector' }

{ #category : '*Kernel-Methods-Fixes' }
ContextInspector >> fieldLocations [
	"One Association for each field, in order: its label -> where it is,
	 {slot} for a slot of the frame, {slot. k} for the kth name of the
	 vector in a slot.  See the comment above."
	| names labels |
	object isNil ifTrue: [^#()].
	names := object tempNames.
	labels := OrderedCollection new.
	names doWithIndex: [:name :slot |
		((name isEmpty not and: [name first = $[]) and: [name last = $]])
			ifTrue: [
				(name copyFrom: 2 to: name size - 1) substrings doWithIndex: [:each :k |
					labels add: each -> (Array with: slot with: k)]]
			ifFalse: [labels add: name -> (Array with: slot)]].
	^labels inject: OrderedCollection new into: [:all :each | | label n |
		label := each key.
		n := 1.
		[all anySatisfy: [:a | a key = label]] whileTrue: [
			n := n + 1.
			label := each key , '(' , n printString , ')'].
		all add: label -> each value; yourself]
]

{ #category : '*Kernel-Methods-Fixes' }
ContextInspector >> locationOf: aLabel [
	"Where the field aLabel is ({slot} or {slot. k}), or nil."
	| found |
	found := self fieldLocations detect: [:a | a key = aLabel] ifNone: [nil].
	^found isNil ifTrue: [nil] ifFalse: [found value]
]

{ #category : '*Kernel-Methods-Fixes' }
ContextInspector >> fieldList [
	"A field for each temporary of the frame, the ones shared through a
	 vector among them under their own names.  See the comment above."
	object == nil ifTrue: [^nil].
	^tempNames := (self fieldLocations collect: [:a | a key]) asArray
]

{ #category : '*Kernel-Methods-Fixes' }
ContextInspector >> fieldIndex [
	"The slot of the frame the selected field is in -- for a name shared
	 through a vector, the vector's slot -- or 0."
	| location |
	location := self locationOf: field.
	^location isNil ifTrue: [0] ifFalse: [location first]
]

{ #category : '*Kernel-Methods-Fixes' }
ContextInspector >> fieldValue [
	"The selected field's value, read from the vector for a name shared
	 through one."
	| location vector |
	field = 'self' ifTrue: [^object receiver].
	location := self locationOf: field.
	location isNil ifTrue: [^nil].
	location size = 1 ifTrue: [^object tempAt: location first].
	vector := object tempAt: location first.
	^(vector isArray and: [(location at: 2) <= vector size])
		ifTrue: [vector at: (location at: 2)]
		ifFalse: [nil]
]

{ #category : '*Kernel-Methods-Fixes' }
ContextInspector >> acceptText: aText from: aController [
	"Store the value of aText in the selected field: into the vector for a
	 name shared through one, never over the vector itself.  Refused for
	 no field, `self', or a vector the frame has not made yet."
	| location vector val |
	(field == nil) | (field = 'self') ifTrue: [^false].
	location := self locationOf: field.
	location isNil ifTrue: [^false].
	location size = 1 ifFalse: [
		vector := object tempAt: location first.
		(vector isArray and: [(location at: 2) <= vector size])
			ifFalse: [^false]].
	val := self evaluateText: aText string from: aController ifFail: [^false].
	location size = 1
		ifTrue: [object tempAt: location first put: val]
		ifFalse: [vector at: (location at: 2) put: val].
	self changed: #text.
	^true
]
