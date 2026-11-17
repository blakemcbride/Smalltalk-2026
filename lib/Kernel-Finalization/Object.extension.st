Extension { #name : 'Object' }

{ #category : '*Kernel-Finalization' }
Object >> finalizationRegistry [
	"The registry every object shares: `self finalizationRegistry add:
	 anObject finalizer: aFinalizer' sends aFinalizer #finalize once
	 anObject has been collected.  Pharo's spelling, and what a weak
	 Announcements subscription sends (Bugs08 BB-1)."
	^FinalizationRegistry default
]

{ #category : '*Kernel-Finalization' }
Object >> finalize [
	"What a FinalizationRegistry sends a finalizer once the object it was
	 registered for has been collected.  Nothing, unless a class says
	 otherwise."
]
