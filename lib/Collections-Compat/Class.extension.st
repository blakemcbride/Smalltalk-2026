"
What a 1983 class's variable names have to be told once Dictionary is Pharo's.

1983's Dictionary answers its keys as a Set, and the 1983 methods that ask a
class for its variable names build on that: they add to what keys answered.
Pharo's answers an Array, which refuses add: and addAll: as a collection of
fixed size, so under this profile every class with a class variable, or a
superclass with one, failed to say what its variable names were (Bugs08
BB-8).  The names are made a Set where they are first taken from a pool,
here and in Behavior.extension.st, which is what the 1983 comments promise.
"
Extension { #name : 'Class' }

{ #category : '*Collections-Compat' }
Class >> classVarNames [
	"A Set of the names of my class variables, as 1983's says it answers.

	 1983's is `self classPool keys', and its allClassVarNames adds every
	 subclass's names to what the root class's answered -- `This is the
	 keys so it is a new Set'.  A Pharo Dictionary's keys are an Array,
	 and `Float allClassVarNames' refused the addAll: (Bugs08 BB-8).  A new
	 Set each time, so a caller that adds to it changes nothing of mine."
	^self classPool keys asSet
]
