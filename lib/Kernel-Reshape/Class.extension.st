Extension { #name : 'Class' }

{ #category : '*Kernel-Reshape' }
Class >> copyForValidation [
	"Make a copy of the receiver (a class) but do not install the created
	 class as a new class in the system.  This is used for creating a new
	 version of the receiver in which the installation is deferred until
	 all changes are successfully completed.

	 1983's, and then the class-instance variables (Bugs08 KERNB-7).
	 When a class changes shape, validateFrom:in:instanceVariableNames:
	 methods: lays out every subclass again in a fresh class made here and
	 throws the old one away.  1983's body copied the eight fields every
	 Class has and stopped, so the fields a metaclass adds -- the
	 class-instance variables, where a subclass keeps its own singleton,
	 registry, cache or default -- were nil in the replacement: adding an
	 instance variable to a base class, in the Browser or by loading its
	 Tonel file again, emptied every subclass's with nothing said.  The
	 redefined class itself kept its own, because it is copied by Class>>
	 copy, which goes on past the eight to the metaclass's fields; this
	 does the same.  The replacement's metaclass is a copy of the
	 subclass's own, so the two have the same fields at the same offsets."

	| newClass |
	newClass := self class copy new
		superclass: superclass
		methodDict: methodDict copy
		format: format
		name: name
		organization: organization
		instVarNames: instanceVariables copy
		classPool: classPool
		sharedPools: sharedPools.
	Class instSize + 1 to: self class instSize do:
		[:index | newClass instVarAt: index put: (self instVarAt: index)].
	^newClass
]

{ #category : '*Kernel-Reshape' }
Class >> copy [
	"A copy of me that a redefinition can change and then install or
	 throw away: 1983's, with the class pool copied the way 1983 copied
	 it -- a new Dictionary holding the SAME Associations.

	 A definition that changes the shape works on a copy, and applies
	 the class-variable list to the copy's pool; a variable the new
	 definition leaves out goes through removeClassVarName:, which
	 refuses one that a method still names, by asking whether any method
	 holds the pool's Association.  In 1983 a Dictionary copy shared its
	 Associations, so that was the Association the methods hold.  Since
	 Bugs3 B42 a Dictionary copy makes fresh ones (rightly: a copied
	 dictionary written through at:put: wrote the original), and so the
	 copy's binding was an object no method had ever held: the question
	 answered no for every method, the variable was dropped, and the
	 recompile that followed bound the methods to a nil in Undeclared,
	 the value gone.  The same drop with the shape unchanged works on the
	 class itself and was refused, `Cv is still used in code of class
	 KbN' (Bugs08 KERNB-19).

	 The pool is the one place a class copy must share and not copy: a
	 binding is the variable, which the old methods still running and
	 the recompiled ones must both read and write.  So the copy's pool is
	 a new Dictionary -- adding or removing a variable on the copy leaves
	 mine alone -- filled with my own Associations by add:, which keeps
	 the Association it is given."

	| newClass pool |
	classPool isNil ifFalse: [
		pool := classPool species new: classPool size.
		classPool associationsDo: [:each | pool add: each]].
	newClass := self class copy new
		superclass: superclass
		methodDict: methodDict copy
		format: format
		name: name
		organization: organization copy
		instVarNames: instanceVariables copy
		classPool: pool
		sharedPools: sharedPools.
	Class instSize to: self class instSize do:
		[:offset | newClass instVarAt: offset put: (self instVarAt: offset)].
	^newClass
]

{ #category : '*Kernel-Reshape' }
Class >> addClassVarName: aString [
	"Add the argument, aString, as a class variable of the receiver --
	 taking the binding a method compiled before the declaration already
	 holds, when there is one in Undeclared.

	 1983's, with its last line the class-definition template's
	 (Class>>declare:).  1983 added a fresh Association and left the one
	 in Undeclared where it was, so a method compiled while the name was
	 undeclared -- a file-in, a compile:, a Tonel load -- went on reading
	 a variable the class's later methods never set: two halves of the
	 class on two variables.  The Browser comes here when a method naming
	 an undeclared variable is accepted with `declare as class variable'
	 (Encoder>>declareClassVar:) (Bugs08 KERNB-20).  Squeak's does the
	 same: `classPool declare: aSymbol from: Undeclared'.  declare:from:
	 takes the Undeclared side under the globals lock (Bugs6 KERNB-6)."

	aString first isLowercase
		ifTrue: [^self error: aString, ' class variable name should be capitalized; proceed to include anyway.'].
	self withAllSubclasses do:
		[:subclass |
		subclass
			poolHas: aString asSymbol
			ifTrue:
				[:ignored |
				^self error: aString , ' is already used as a variable name in ' , subclass name]].
	classPool := self classPool.  "might be nil"
	classPool declare: aString asSymbol from: Undeclared
]

{ #category : '*Kernel-Reshape' }
Class >> removeClassVarName: aString [
	"Remove the class variable whose name is the argument, aString, from
	 the names defined in the receiver, a class -- refused while a method
	 of mine or of a subclass, either side, still names it.

	 1983's, with one more set of classes asked.  A definition that
	 changes the shape applies its class-variable list to a copy of the
	 class (see copy), and a copy has no subclasses: 1983 asked
	 `self withAllSubclasses', which for the copy is the copy alone, so a
	 variable used only by a subclass's methods was dropped and those
	 methods recompiled against a nil in Undeclared, where the same drop
	 with the shape unchanged -- made on the class itself, subclasses and
	 all -- was refused (Bugs08 KERNB-19).  When the class installed
	 under my name is not me and holds this very Association, I am its
	 copy and the variable is its variable, so its subclasses are asked
	 too."

	| aSymbol anAssoc installed classes |
	aSymbol := aString asSymbol.
	(classPool notNil and: [classPool includesKey: aSymbol])
		ifFalse: [^self error: aString, ' is not a class variable'].
	anAssoc := classPool associationAt: aSymbol.
	classes := self withAllSubclasses asOrderedCollection.
	installed := Smalltalk at: name ifAbsent: [nil].
	(installed ~~ self
		and: [(installed isKindOf: Class)
		and: [(installed classPool associationAt: aSymbol ifAbsent: [nil]) == anAssoc]])
			ifTrue: [classes addAll: installed allSubclasses].
	classes do:
		[:subclass |
		(Array with: subclass with: subclass class) do:
			[:classOrMeta |
			(classOrMeta whichSelectorsReferTo: anAssoc) isEmpty
				ifFalse: [^self error: aString
							, ' is still used in code of class '
							, classOrMeta name]]].
	classPool removeKey: aSymbol
]

{ #category : '*Kernel-Reshape' }
Class >> obsolete [
	"Change the receiver to an obsolete class by changing its name to
	 have the prefix AnObsolete.

	 1983's without its first step, which set every field of every
	 instance to nil.  That was reference counting's housekeeping -- an
	 instance cut loose from a class being thrown away could otherwise
	 hold a cycle the counts never freed -- and a tracing collector needs
	 none of it.  What it did here was wipe live objects: a class taken
	 out by removeFromSystem left an object that held 5 answering nil,
	 and whatever still held one of them -- a cache, a running process,
	 a test result -- held an object whose state was gone; a TestCase of
	 a removed class reported itself as `AnObsoleteX>>(no test)', its
	 selector one of the fields wiped (Bugs08 KERNB-27).  A reshape
	 obsoletes the old class too, after its instances have moved, and an
	 instance another worker made while the reshape ran stays one of the
	 old class's: it was wiped the same way.  The instances keep their
	 fields now, as in Pharo; only their class is obsolete."
	('AnObsolete*' match: name) ifFalse:
		[name := 'AnObsolete' , name].
	classPool := Dictionary new.
	self class obsolete.
	super obsolete
]
