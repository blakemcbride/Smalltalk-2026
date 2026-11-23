"
A namespace of constants that several classes share.

Pharo's Chronology classes declare `#pools : [ 'ChronologyConstants' ]' and
then name SecondsInDay, MonthNames and the rest as if they were their own
class variables.  ChronologyConstants is a SharedPool: a class with class
variables and no instances, existing only to hold them.

1983 had pool dictionaries -- TextConstants is one -- but no class to
subclass for the purpose, so this is ours rather than an import.  The
bootstrap binds a pooled class's names to the pool class's own class-variable
Associations, and records the pool class in the sharedPools of every class
that names it, beside any Dictionary pools.

So a SharedPool subclass stands in sharedPools where 1983 code expects a
Dictionary, and answers on its class side the three questions that code puts
to a pool -- associationAt:ifAbsent: (Class>>poolHas:ifTrue:, which the
Encoder reaches for every name a Browser accept or a context doIt compiles),
keys (Behavior>>allVarNamesSelect:) and includesKey: (the Explainer) -- from
its class variables.  Before, the bootstrap left pool classes out of
sharedPools because those questions had no answer here; so only the methods
the bootstrap itself compiled could reach the pool's names, a Browser accept
of `Duration class>>days:' from its own source compiled SecondsInDay as
undeclared nil, and TonelWriter wrote Duration back without its #pools
(Bugs09 COMP-4).  The image compiler in C reads a class in sharedPools the
same way, from its class pool (src/compiler/image_compile.c,
association_in_pool).

Pharo's version also answers reflective questions -- bindingOf:, poolUsers,
isUsed -- that only its tooling asks.  Those are absent until something
needs them, rather than transcribed on the chance that it might.
"
Class {
	#name : 'SharedPool',
	#superclass : 'Object',
	#category : 'Kernel'
}

{ #category : 'testing' }
SharedPool class >> isPool [
	^true
]

{ #category : 'pool protocol' }
SharedPool class >> associationAt: aSymbol ifAbsent: aBlock [
	"The binding of one of my variables, as a pool Dictionary answers it:
	 the very Association methods compiled against me hold."
	^self classPool associationAt: aSymbol ifAbsent: aBlock
]

{ #category : 'pool protocol' }
SharedPool class >> keys [
	"The names of my variables, as a pool Dictionary answers them."
	^self classPool keys
]

{ #category : 'pool protocol' }
SharedPool class >> includesKey: aSymbol [
	^self classPool includesKey: aSymbol
]
