"
The class-definition funnel, with the one ceiling the bytecode set imposes.

Every subclass:instanceVariableNames:... form, the variable and byte and word
kinds included, and the metaclass's instanceVariableNames:, reaches
subclassOf:oldClass:instanceVariableNames:variable:words:pointers:ifBad: to
lay the instance variables out.  The extended push and store bytecodes carry
a six-bit index, so a class may have sixty-four instance variables, its
superclasses' counted, and no method can reach a sixty-fifth: the C compiler
refuses the reference (Bugs3 B23) and 1983's Encoder emitted a push of
temporary 0 for it.  A class that declares more used to be created anyway,
its far fields unreachable from any method and each accessor refused one at a
time with a message about the variable rather than the class.  The class is
what is wrong, so the class is what is refused, here, where every definition
passes.

And so are its subclasses, before anything is moved.  A definition that
changes a class's instance variables lays every subclass out again under it,
and a subclass can be refused there -- a name it declares is now inherited,
or it would pass sixty-four.  1983 found that out one subclass at a time,
after the class's own instances had been moved to the new class; the
refusal then left them on a class that was never installed (Bugs08
KERNB-10).  The whole tree is checked here first, so a refused definition
changes no instance.
"
Extension { #name : 'ClassDescription' }

{ #category : '*Kernel-Protocol' }
ClassDescription >> subclassOf: newSuper oldClass: oldClass instanceVariableNames: newInstVarString variable: v words: w pointers: p ifBad: badBlock [
	"Basic initialization message for creating classes using the information
	 provided as arguments.  Answer whether old instances will be
	 invalidated.

	 1983's method with one check added, at the point where the full list
	 of names is first known -- the same point as the reserved-name check,
	 and refused the same way, with an error and the bad block: more than
	 sixty-four instance variables in all.  And once the class's own names
	 pass, the same two checks on every subclass the change will lay out
	 again, which 1983 made only after the instances had moved (Bugs08
	 KERNB-10).  See the class comment above.

	 And a new superclass that is the class itself, or one of its own
	 subclasses at any depth, is refused before anything is touched
	 (Bugs08 COMP-6).  Such a definition makes the hierarchy a cycle,
	 and 1983 has no answer for one: validateFrom:in:... lays out again
	 every class in oldClass subclasses, which now holds the class (or
	 its descendant) under the copy, whose subclasses hold it again, so
	 `Qi subclass: #Qi ...' -- one word edited in the Browser's class
	 template -- never returned.  Pharo's class builder refuses it with
	 a message naming the cycle; this does too.

	 Everything else is Xerox's, in Xerox's order -- the superclass
	 change, the reserved-name check, the format -- because the Browser
	 and TonelReader both depend on which of those happens when.

	 Except that the reserved names are written as Symbols, #true #false
	 #nil and not bare (Bugs11 COMP-3).  Xerox's literal was `#(self
	 super thisContext true false nil)', which in the Blue Book dialect
	 1983's library is compiled in holds six Symbols; restated here, in
	 the closures dialect, the last three are the constants, so a field
	 name -- always a String -- matched only self, super and
	 thisContext, and `instanceVariableNames: ''true''' made a class
	 whose variable no method can name: every method compiles `true' as
	 the constant.  Written with the #, the literal means the six names
	 in either dialect.  layoutOfSubclassesOf:isRefusedUnder: below makes
	 the same check of each subclass with the same literal.

	 But the two superclasses' subclass lists are edited only once every
	 check has passed (Bugs08 KERNB-24).  Xerox edited them first, and
	 the receiver is the copy a definition builds, so a definition the
	 sixty-four-field or reserved-name check then refused had already
	 put that copy into the new superclass's subclasses: `B subclass: #A
	 instanceVariableNames: ''x''' for an A under Object, x in B, raised
	 `x is reserved' and left B with a subclass named A that was not A,
	 which allSubclasses, the Browser's hierarchy and the next reshape of
	 B -- laying out every subclass again -- then took for one.  The
	 checks read the new superclass's names, so the superclass field is
	 set first, on the copy alone, which a refusal throws away."

	| old new usedNames invalid moved oldSuper oldSuperMeta newInstVarArray |
	old := self allInstVarNames.
	usedNames := #(#self #super #thisContext #true #false #nil ) asSet.
	newInstVarArray := Scanner new scanFieldNames: newInstVarString.
	oldSuper := superclass.
	moved := superclass ~~ newSuper.
	(invalid := moved)
		ifTrue:
			["superclass changed"
			(newSuper notNil and: [newSuper == oldClass or: [newSuper inheritsFrom: oldClass]])
				ifTrue:
					[self error: (newSuper == oldClass
						ifTrue: [oldClass name , ' cannot be its own superclass']
						ifFalse: [newSuper name , ' inherits from ' , oldClass name
							, ', so it cannot be ' , oldClass name , '''s superclass']).
					^badBlock value].
			(self reshapeIsRefusedFor: oldClass) ifTrue: [^badBlock value].
			superclass := newSuper].
	instanceVariables := nil.  "To give us all super names"
	new := self allInstVarNames , newInstVarArray.
	new size > 64
		ifTrue:
			[self error: self name , ' would have ' , new size printString
				, ' instance variables, its superclasses'' included; the bytecode set addresses 64'.
			^badBlock value].
	new do:
		[:fieldName |
		(usedNames includes: fieldName)
			ifTrue:
				[self error: fieldName , ' is reserved (maybe in a superclass)'.
				^badBlock value].
		usedNames add: fieldName].
	"A byte or word object has no named fields: its body is all indexed,
	 and the object memory lays it out so whatever the format's count
	 says.  1983's variableByteSubclass: and variableWordSubclass: refuse
	 a receiver with named fields, and looked no further, so the names a
	 definition DECLARES were taken: `String subclass: #Tagged
	 instanceVariableNames: ''tag''' -- subclass: of a byte class is a byte
	 subclass -- made a class of instSize 1 whose instances had nowhere to
	 keep tag, and every accessor compiled against it was abandoned at its
	 first run as a CorruptMethod, far from the definition that was wrong
	 (Bugs10 KERNB-10).  Refused here, where every definition, an
	 addInstVarName: and the Tonel loader pass, as Pharo's and Squeak's
	 class builders refuse it."
	(p not and: [new notEmpty])
		ifTrue:
			[self error: self name , ' holds ' , (w ifTrue: ['words'] ifFalse: ['bytes'])
				, ', which have no room for named instance variables (' , new first , ')'.
			^badBlock value].
	(new ~= old and: [self layoutOfSubclassesOf: oldClass isRefusedUnder: new])
		ifTrue: [^badBlock value].
	invalid
		ifTrue:
			["the superclass change, now that nothing refuses it.  A class
			 with no superclass has Class above its metaclass, as Object
			 has (Bugs08 KERNB-25); nil ignores the subclass lists"
			oldSuperMeta := oldSuper isNil ifTrue: [Class] ifFalse: [oldSuper class].
			oldSuper removeSubclass: self.
			superclass addSubclass: self.
			self class superclass == oldSuperMeta
				ifTrue: ["Only false when self is a metaclass"
						self class superclass:
							(newSuper isNil ifTrue: [Class] ifFalse: [newSuper class])]].
	instanceVariables := newInstVarArray size = 0
		ifTrue: [nil]
		ifFalse: [newInstVarArray].
	invalid := invalid | (new ~= old).
	"field names changed"
	old := format.
	self
		format: new size
		variable: v
		words: w
		pointers: p.
	"And a new superclass's weakness or ephemeron property, which no
	 definition message has a word for (Bugs08 KERNB-17).  format:...
	 carries the bits a class already has; a class that has just been
	 put under WeakArray -- every new class is, by `WeakArray subclass:'
	 -- had none to carry, so a subclass of a weak class was strong and
	 one of an ephemeron class an ordinary object.  Pharo's and Squeak's
	 class builders take the superclass's layout; this takes its bit,
	 for the shape that bit is about.  A redefinition under the same
	 superclass keeps whatever bits the class has."
	(moved and: [newSuper notNil and: [p]])
		ifTrue:
			[(v and: [newSuper isWeak]) ifTrue: [self beWeak].
			(v not and: [newSuper isEphemeron]) ifTrue: [self beEphemeron]].
	invalid := invalid | (format ~= old).
	"format changed"
	(invalid and: [self reshapeIsRefusedFor: oldClass]) ifTrue: [^badBlock value].
	^invalid
]

{ #category : '*Kernel-Protocol' }
ClassDescription >> redefinitionIsRefusedUnder: newSuper instanceVariableNames: names [
	"Whether a definition that reshapes me -- under newSuper, with names
	 for my instance variables, my superclasses' included -- would be
	 refused by one of the checks subclassOf:oldClass:... makes against
	 the class being redefined rather than the definition: a superclass
	 that is me or below me, a subclass that could not be laid out
	 again, or a class the interpreter holds instances of in its
	 registers.  Raised as there, with the same words, and answered true
	 so the caller can stop if the error is proceeded.

	 For TonelReader, which checks a reshaping file's definition on a
	 scratch class of the new shape before it touches mine, and then
	 removes the methods the file dropped BEFORE redefining me (the
	 class-variable rule on its removeMethodsNotIn:from: needs that
	 order).  The scratch class answers for the definition's own names
	 -- reserved, sixty-four -- but has no subclasses and is nobody's
	 superclass, so a definition refused for one of these reasons was
	 refused after the methods had gone: the class was left in its old
	 shape without them and without the file's new ones (Bugs08
	 KERNB-23).  Asked first, a refused reload changes nothing."
	(newSuper notNil and: [newSuper == self or: [newSuper inheritsFrom: self]])
		ifTrue:
			[self error: (newSuper == self
				ifTrue: [self name , ' cannot be its own superclass']
				ifFalse: [newSuper name , ' inherits from ' , self name
					, ', so it cannot be ' , self name , '''s superclass']).
			^true].
	(self reshapeIsRefusedFor: self) ifTrue: [^true].
	^self layoutOfSubclassesOf: self isRefusedUnder: names
]

{ #category : '*Kernel-Protocol' }
ClassDescription >> layoutOfSubclassesOf: oldClass isRefusedUnder: names [
	"Whether a subclass of oldClass, at any depth, could not be laid out
	 again under a superclass whose instance variables, its own
	 superclasses' included, are names -- a name it declares would now be
	 inherited, or it would pass sixty-four in all.  Raised as the
	 receiver's own layout is refused, with the same words and the
	 subclass named, and answered true so the caller can take the bad
	 block if the error is proceeded.

	 ASKED BEFORE ANYTHING MOVES (Bugs08 KERNB-10).  1983's
	 validateFrom:in:instanceVariableNames:methods: migrates the class's
	 instances to the new class and only then walks the subclasses,
	 laying each out again; the checks that can refuse a subclass ran
	 there, one subclass at a time.  So `KbA addInstVarName: ''c''' with a
	 KbC below that already declares c raised `c is reserved' after every
	 KbA and KbB had been moved to copies that were then never installed:
	 the definition was refused, Smalltalk kept the old class, and its
	 instances belonged to an orphan that later reshapes never reached.
	 Pharo's and Squeak's class builders check the whole subclass tree
	 first; so does this, from the point every definition passes
	 through, so that a refused definition has changed nothing a
	 refusal of the class's own layout would not have."
	oldClass subclasses do: [:sub | | all used |
		all := names , sub instVarNames.
		all size > 64
			ifTrue:
				[self error: sub name , ' would have ' , all size printString
					, ' instance variables, its superclasses'' included; the bytecode set addresses 64'.
				^true].
		"A byte or word subclass cannot take a named field from above
		 either (Bugs10 KERNB-10): `addInstVarName:' on a class with
		 such a subclass is refused as a definition of the subclass
		 would be."
		(sub isPointers not and: [all notEmpty])
			ifTrue:
				[self error: sub name , ' holds ' , (sub isBytes ifTrue: ['bytes'] ifFalse: ['words'])
					, ', which have no room for named instance variables (' , all first , ')'.
				^true].
		"Symbols, not the constants (Bugs11 COMP-3; see
		 subclassOf:oldClass:instanceVariableNames:... above)."
		used := #(#self #super #thisContext #true #false #nil ) asSet.
		all do:
			[:fieldName |
			(used includes: fieldName)
				ifTrue:
					[self error: fieldName , ' is reserved (maybe in a superclass), and '
						, sub name , ' declares it'.
					^true].
			used add: fieldName].
		(self layoutOfSubclassesOf: sub isRefusedUnder: all) ifTrue: [^true]].
	^false
]

{ #category : '*Kernel-Protocol' }
ClassDescription >> reshapeIsRefusedFor: oldClass [
	"Whether oldClass, which a definition is about to reshape, is one the
	 interpreter holds instances of in its registers -- a context, a
	 process or a compiled method -- or a class one of those inherits
	 from, so that reshaping it would reshape them.  Refused with an
	 error, as the reserved-name and sixty-four-variable checks above
	 refuse, and answered true so the caller can take the bad block if
	 the error is proceeded.

	 A reshape migrates every instance to a new object of the new shape
	 and recompiles every method; for ContextPart that ran under the very
	 contexts being replaced -- thousands of `The block needs more or
	 fewer arguments defined', then `asked to run an object that is not a
	 context', and the image was gone (Bugs6 COMP-12).  The interpreter's
	 registers hold the active context, its method and its process by
	 identity and cache raw pointers into their bodies (see
	 ST_interp_swap_forbidden), so no become: can move them: there is no
	 safe moment for this reshape, and refusing it is the only answer.
	 Asked at both points where a change of shape is first known, before
	 the subclass lists are touched for a new superclass and after the
	 field and format comparison, so that a refusal leaves everything as
	 it was.  A definition that changes nothing never gets here."
	#(ContextPart MethodContext BlockContext Process CompiledMethod) do: [:name | | held |
		held := Smalltalk at: name ifAbsent: [nil].
		(held notNil
			and: [(oldClass includesBehavior: held) or: [held includesBehavior: oldClass]])
				ifTrue: [
					self error: oldClass name, ' cannot be reshaped: the interpreter holds ',
						held name, ' instances in its registers; define a subclass instead'.
					^true]].
	^false
]

{ #category : '*Kernel-Protocol' }
ClassDescription >> protocolNames [
	"The names of my method categories -- Pharo calls them protocols --
	 in my organization's order.

	 Copied under the classes' lock.  The organization answers its own
	 array, which a rename on another worker writes in place, so a copy
	 taken outside the lock could hold half of one (Bugs08 KERNB-3).
	 The lock is a Monitor, which categories takes again inside it."
	^LibraryLocks holdingClasses: [self organization categories copy]
]

{ #category : '*Kernel-Protocol' }
ClassDescription >> selectorsInProtocol: aName [
	"The selectors of my methods in that category, or none if there is no
	 such category."
	^self organization listAtCategoryNamed: aName asSymbol
]

{ #category : '*Kernel-Protocol' }
ClassDescription >> kindOfSubclass [
	"The keyword of the message that defines a class of my shape, as
	 definition writes it -- and so as the Browser shows a class and as
	 fileOut writes it, the text a file-in sends.

	 1983's knew four shapes: plain, variable, variable byte and variable
	 word.  A weak class is a variable pointer class with the weak bit set
	 and an ephemeron class a plain one with the ephemeron bit, so the two
	 were written variableSubclass: and subclass:, the definitions of
	 different, strong classes: filed out and filed into an image without
	 the class, a weak class came back holding its elements strongly (a
	 cache that never empties) and an ephemeron came back an ordinary
	 object (Bugs08 COMP-20).  weakSubclass: and ephemeronSubclass: are the
	 messages that make them (Class), and the ones TonelWriter's
	 `#type : ''weak''' and `''ephemeron''' already stood for."
	self isEphemeron ifTrue: [^' ephemeronSubclass: '].
	self isWeak ifTrue: [^' weakSubclass: '].
	self isVariable
		ifTrue: [self isBits
					ifTrue: [self isBytes
								ifTrue: [^' variableByteSubclass: ']
								ifFalse: [^' variableWordSubclass: ']]
					ifFalse: [^' variableSubclass: ']]
		ifFalse: [^' subclass: ']
]
