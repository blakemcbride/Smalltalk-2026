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
