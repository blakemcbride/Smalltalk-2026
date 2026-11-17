"
One registration in a FinalizationRegistry: the object as the key, the
finalizer as the value.

An ephemeron, so the key is held only for as long as something else holds
it, and the value -- the finalizer, which very often refers back to the
key -- is held strongly for exactly that long and no longer.  A weak slot
would not do: a finalizer that refers to its object would keep it alive
through the registry, and nothing would ever be finalized.

When the key dies the collector queues the entry and the Finalizer process
sends it #mourn, while the queue still holds the key, so the entry can say
which registration it is.  The identity hash of the key is kept as well,
because the registry files entries by it and the key is not there to ask
once the entry has been dropped.
"
Class {
	#name : 'FinalizationRegistryEntry',
	#superclass : 'Association',
	#type : 'ephemeron',
	#instVars : [ 'container', 'keyHash' ],
	#category : 'Kernel-Finalization'
}

{ #category : 'private' }
FinalizationRegistryEntry >> key: anObject value: aFinalizer container: aRegistry [
	key := anObject.
	value := aFinalizer.
	container := aRegistry.
	keyHash := anObject identityHash
]

{ #category : 'accessing' }
FinalizationRegistryEntry >> keyHash [
	^keyHash
]

{ #category : 'finalization' }
FinalizationRegistryEntry >> mourn [
	"My key has died.  The registry drops me and tells my finalizer."
	container finalizeEphemeron: self
]
