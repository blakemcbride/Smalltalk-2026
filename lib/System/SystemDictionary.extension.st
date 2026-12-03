"
Asking for a collection.

There is no garbageCollect anywhere in the 1983 library -- the image simply
cannot ask.  That is livable while nothing depends on when a collection
happens, and not livable once weak references exist: a weak slot is cleared
by a collection, so without a way to request one there is no way to observe
the mechanism working, and therefore no way to test it from inside.
"
Extension { #name : 'SystemDictionary' }

{ #category : '*System-Runtime' }
SystemDictionary >> garbageCollect [
	"Collect now, and answer how many objects were reclaimed."
	<primitive: 250>
	^0
]

{ #category : '*System' }
SystemDictionary >> at: aKey put: anObject [
	"Declare a global, holding the lock every writer to Smalltalk holds.

	 Declaring is find-the-slot-then-fill-it, and two workers declaring at
	 once both found the same empty slot: eight workers declaring 200
	 globals each lost 245 of the 1,600.  The body is lockedAt:put:, which
	 is 1983's here and Pharo's in lib/Collections-Compat, where Dictionary
	 is Pharo's and the 1983 insides mean nothing.

	 The name is checked BEFORE the lock is taken (Bugs07 KERNB-2).  An
	 error raised inside it runs its handler inside it -- a handler runs
	 on top of the signal, before anything unwinds -- so a handler that
	 so much as declared another global raised `Mutex is already held',
	 and in the desktop an unhandled one stopped the faulting process
	 with the lock still held, and the next look-up anywhere in the image
	 waited for it for ever.

	 And a name spelt as a String is filed as the Symbol it spells,
	 interned here, before the globals lock, because the system's lock
	 order is Symbols -> Globals (Bugs07 KERNB-8); see globalNameFor:.

	 And every write tells classNames, once it is in the table (Bugs07
	 KERNB-9).  1983 flushed the class names only when a NEW name was
	 filed, and a class definition files its name new only when nothing
	 was compiled against it first: a name some method referred to
	 before the class existed comes over from Undeclared with nil in it,
	 then the class is stored into that binding, and neither step
	 flushed -- so classNames, asked once before, went on leaving the
	 class out, on one thread, for good.  Under
	 profiles/pharo-collections the declaration's lockedAt:put: is
	 Pharo's and flushed nothing at all.  Every value written may be a
	 class, or replace one; the flush costs a classNames that follows
	 it one walk."
	| name |
	name := self globalNameFor: aKey.
	LibraryLocks holdingGlobals: [self lockedAt: name put: anObject].
	self flushClassNameCache.
	^anObject
]

{ #category : '*System' }
SystemDictionary >> globalNameFor: aKey [
	"Answer the Symbol a global named aKey is filed under, or refuse
	 aKey; with no lock held, see at:put:.

	 A global's name is a Symbol.  nil was taken, and turned up in
	 Smalltalk keys (Bugs6 KERNB-12).  A non-empty String is taken as
	 1983 took it, but filed as the Symbol it spells (Bugs07 KERNB-8).
	 This was a check that let the String through and the caller filed
	 aKey as given, so `Smalltalk at: ''X'' put: 3' put a String among
	 the keys -- in every profile, though the comment here said
	 otherwise.  Looking it up by its Symbol still worked, because 1983's
	 look-up asks the key it holds, `''X'' = #X', which is true; but
	 Smalltalk keys answered a String, a later declaration of #X itself
	 found the String's binding, and anything that asked a key for
	 isSymbol, or sent it as a selector, was told otherwise.

	 The Symbol is interned HERE, before any sender takes the globals
	 lock, and not inside it: intern: takes the Symbol lock, and the
	 order of the two system locks is Symbols -> Globals (a compile
	 holds the Symbol lock and reads Smalltalk inside it).  Every
	 declaring method of mine -- at:put:, at:ifAbsentPut:, add: and
	 declare:from: -- sends this first, and so neither profile's
	 lockedAt:put: has to check anything."
	aKey isSymbol ifTrue: [^aKey].
	(aKey isString and: [aKey size > 0]) ifTrue: [^aKey asSymbol].
	^self error: 'a global''s name is a Symbol, not ', aKey printString
]

{ #category : '*System' }
SystemDictionary >> lockedAt: aKey put: anObject [
	"1983's at:put:, to be run with the globals lock held: a name found in
	 Undeclared is adopted rather than duplicated, so a method compiled
	 against the forward reference sees the value.  The name was made a
	 Symbol by globalNameFor: before the lock was taken."
	| index element |
	index := self findKeyOrNil: aKey.
	element := self basicAt: index.
	element == nil
		ifTrue:
			[self
				valueAtNewKey: aKey
				put: anObject
				atIndex: index
				declareFrom: Undeclared]
		ifFalse:
			[element value: anObject].
	^anObject
]

{ #category : '*System' }
SystemDictionary >> add: anAssociation [
	"Under the same lock as at:put:; the two are the only ways in.

	 A new name's Association becomes the binding, so its key is the
	 name, made a Symbol first as at:put: makes it (Bugs07 KERNB-8); and
	 the class names are flushed after it, as at:put: flushes them
	 (KERNB-9).  The body is lockedAdd:, which says what happens when a
	 binding for the name already exists, here or in Undeclared."
	| name |
	name := self globalNameFor: anAssociation key.
	name == anAssociation key ifFalse: [anAssociation key: name].
	LibraryLocks holdingGlobals: [self lockedAdd: anAssociation].
	self flushClassNameCache.
	^anAssociation
]

{ #category : '*System' }
SystemDictionary >> lockedAdd: anAssociation [
	"add:'s body, to be run with the globals lock held: file
	 anAssociation, unless a binding for its name already exists, in
	 which case that binding takes anAssociation's value and stays.

	 A binding that already exists is held by every method compiled
	 against the name, so it is the one the name must go on meaning.
	 Dictionary>>add: knew that for a binding in the table -- both 1983's
	 and Pharo's copy the value into the Association they hold rather
	 than replace it -- and that is super add: below.  It did not know
	 the other place one waits: Undeclared, where removeKey: puts a
	 removed global's binding (Bugs6 KERNB-11) and the compiler puts a
	 name nobody has declared yet.  lockedAt:put: adopts that binding;
	 add: filed a fresh Association beside it, so after `Smalltalk
	 removeKey: #G' and `Smalltalk add: #G -> 1111' a method saying `^G'
	 answered nil, and a name first compiled as undeclared and then
	 declared by add: stayed nil in every method that named it (Bugs08
	 KERNB-11).  Now the waiting binding is taken out of Undeclared,
	 given the value and filed, as lockedAt:put: files it.

	 super's associationAt:ifAbsent: and add:, because mine take the
	 lock this already holds; Undeclared is written only under it (see
	 declare:from:)."
	| key pending |
	key := anAssociation key.
	(super associationAt: key ifAbsent: [nil]) isNil ifTrue: [
		pending := Undeclared isNil
			ifTrue: [nil]
			ifFalse: [Undeclared associationAt: key ifAbsent: [nil]].
		pending isNil ifFalse: [
			Undeclared removeKey: key ifAbsent: [nil].
			pending value: anAssociation value.
			^super add: pending]].
	^super add: anAssociation
]

{ #category : '*System' }
SystemDictionary >> renameClass: aClass as: newName [
	"Rename the class, aClass, to have the title newName, keeping the
	 binding every compiled reference to it holds.

	 1983's takes the class's Association out with removeKey:, re-keys
	 it and adds it back -- `Preserve old reference', its comment says
	 -- because a method that names a class holds that Association, and
	 it is the one object that must still answer the class under its new
	 name.  removeKey: no longer answers it: it moves the binding to
	 Undeclared with its value nilled, which is right for a removal
	 (Bugs6 KERNB-11), and answers a NEW key -> value.  So 1983's body
	 re-keyed and filed the copy, and every method compiled against the
	 class was left holding the original, in Undeclared, holding nil:
	 `^KbR new' raised new-not-understood by nil after `KbR rename:
	 ''KbRenamed''', the Browser's search for references that follows a
	 rename found none of them, and the next class given the old name
	 adopted that binding, so those methods quietly used an unrelated
	 class (Bugs08 KERNB-11).

	 So the binding is moved here, with the unlocked insides, under the
	 globals lock -- out under the old name, re-keyed, in under the new
	 one -- and never passes through Undeclared.  One lock, so no other
	 worker sees the class under neither name.

	 The new name may have a binding of its own already: in Undeclared,
	 when something was compiled against it before the class had it, or
	 in the table, when this is sent directly with a name rename: would
	 refuse.  1983 kept that one and dropped the class's (`self at:
	 newName put: aClass'), so one set of methods or the other was cut
	 off.  Here the class's binding is filed and the other is FORWARDED
	 to it, after the lock is given back (becomeForward: sweeps the
	 object memory at a safepoint): every method that named either name
	 holds the one binding afterwards.  Until the forward the displaced
	 binding already holds the class."
	| oldName name binding displaced |
	oldName := aClass name.
	name := self globalNameFor: newName.
	(self includesKey: oldName) ifFalse: [
		^self error: oldName printString, ' is not a global, so there is no binding to rename'].
	SystemOrganization classify: name under: aClass category.
	SystemOrganization removeElement: oldName.
	SystemChanges renameClass: aClass as: name.
	LibraryLocks holdingGlobals: [
		binding := super associationAt: oldName ifAbsent: [nil].
		binding isNil ifFalse: [
			super removeKey: oldName ifAbsent: [nil].
			displaced := super associationAt: name ifAbsent: [nil].
			displaced isNil
				ifTrue: [
					displaced := Undeclared isNil
						ifTrue: [nil]
						ifFalse: [Undeclared associationAt: name ifAbsent: [nil]].
					displaced isNil ifFalse: [Undeclared removeKey: name ifAbsent: [nil]]]
				ifFalse: [super removeKey: name ifAbsent: [nil]].
			displaced isNil ifFalse: [displaced value: aClass].
			binding key: name.
			super add: binding]].
	self flushClassNameCache.
	binding isNil ifTrue: [
		^self error: oldName printString, ' was removed while it was being renamed'].
	displaced isNil ifFalse: [displaced becomeForward: binding]
]

{ #category : '*System' }
SystemDictionary >> removeKey: key ifAbsent: aBlock [
	"Under the same lock as at:put:: removal closes the gap it leaves by
	 moving later entries back, which a concurrent declare would land in.

	 The binding goes to Undeclared with its value nilled, as Pharo's
	 removeKey: moves it: a compiled method holds the global's
	 Association, and dropping it on the floor left every such method
	 answering the removed value for ever, through a later `at:put:' of
	 the same name that made a new binding (Bugs6 KERNB-11).  Now
	 lockedAt:put: adopts the binding from Undeclared again, and the
	 method sees the new value.  Answers key -> the old value, as 1983
	 answered the Association.

	 aBlock runs after the lock is given back, not inside it (Bugs07
	 KERNB-2); see at:ifAbsent:.  The class names are flushed after a
	 removal, as at:put: flushes them (KERNB-9): 1983's
	 removeClassNamed: flushed for itself, and a class taken out by
	 removeKey: stayed in classNames."
	| removed |
	removed := LibraryLocks holdingGlobals: [self lockedRemoveKey: key].
	removed isNil ifTrue: [^aBlock value].
	self flushClassNameCache.
	^removed
]

{ #category : '*System' }
SystemDictionary >> lockedRemoveKey: key [
	"removeKey:ifAbsent:'s body, to be run with the globals lock held:
	 move key's binding to Undeclared with its value nilled, and answer
	 key -> the old value, or nil when I have no such key.

	 The Association first, by Dictionary's own associationAt:ifAbsent:
	 (super: the one on this class takes the lock this already holds),
	 which both Dictionaries answer alike; what removeKey:ifAbsent:
	 answers is the Association here and the VALUE under
	 profiles/pharo-collections.

	 An entry Undeclared already holds for key is dropped first (Bugs10
	 KERNB-11).  Dictionary>>add:, 1983's and Pharo's, keeps an
	 Association it finds under the key and copies the value into it, so
	 with a stale `key -> nil' there the binding handed over was lost:
	 every method compiled against it -- every method naming the global
	 -- answered nil through any later declaration, which adopts the
	 stale one.  Nothing is bound to that entry: while I hold the name
	 every compile finds my binding before it looks in Undeclared, and a
	 name declared while it waited there is adopted out of it.  It got
	 there by a compile that stored it without asking me, which the
	 compilers no longer do; this is the second line."
	| binding old |
	binding := super associationAt: key ifAbsent: [nil].
	binding isNil ifTrue: [^nil].
	super removeKey: key ifAbsent: [nil].
	old := binding value.
	binding value: nil.
	Undeclared removeKey: key ifAbsent: [nil].
	Undeclared add: binding.
	^key -> old
]

{ #category : '*System' }
SystemDictionary >> removeAssociation: anAssociation ifAbsent: aBlock [
	"Take out the global anAssociation names when I hold its key with an
	 equal value, as removeKey: takes one out, and answer anAssociation;
	 otherwise answer aBlock's value.

	 1983's is Set's remove:ifAbsent:, which empties the slot and moves
	 the rest of its cluster back one entry at a time, with no lock -- a
	 writer to Smalltalk past the lock every other writer holds, so a
	 declaration on another worker could land in a slot the move then
	 filled, or be moved over (Bugs07 X-22).  And it took the binding out
	 of the image, which removeKey: no longer does (Bugs6 KERNB-11): a
	 method compiled against the name went on answering the removed
	 value through any later declaration of it.  Under
	 profiles/pharo-collections, whose Dictionary has no such method,
	 this is the only one.

	 The values are compared with the lock free, because a value's = is
	 anybody's code (see at:ifAbsent:), and the removal is made only if
	 the binding still holds the value that was compared."
	| binding value removed |
	binding := self associationAt: anAssociation key ifAbsent: [nil].
	binding isNil ifTrue: [^aBlock value].
	value := binding value.
	value = anAssociation value ifFalse: [^aBlock value].
	removed := LibraryLocks holdingGlobals: [
		((super associationAt: binding key ifAbsent: [nil]) == binding
				and: [binding value == value])
			ifTrue: [self lockedRemoveKey: binding key]
			ifFalse: [nil]].
	removed isNil ifTrue: [^aBlock value].
	self flushClassNameCache.
	^anAssociation
]

{ #category : '*System' }
SystemDictionary >> rehash [
	"Rebuild my table, under the globals lock (Bugs07 X-22).

	 1983's copies every Association into a new table and become:s it;
	 Pharo's, under profiles/pharo-collections, copies them into a new
	 Dictionary and takes its array.  Either way a declaration made on
	 another worker after the copy went into the table that was about
	 to be dropped, and was lost: four workers declaring two hundred
	 globals each beside four rehashing lost about five hundred of the
	 eight hundred, and under profiles/pharo-collections the run never
	 finished.
	 Inside, both send only Dictionary's own insides and
	 associationsDo:, a reader, which does not take the lock again in
	 the process that holds it."
	LibraryLocks holdingGlobals: [super rehash]
]

{ #category : '*System' }
SystemDictionary >> declare: key from: aDictionary [
	"Under the same lock as at:put:, the whole of it.

	 1983's Dictionary>>declare:from: asks whether I have the key, then
	 whether aDictionary has it -- Undeclared, from the one sender,
	 Metaclass>>name:inEnvironment:subclassOf:..., defining a class whose
	 name some method was compiled against first -- and moves the
	 Association across in two writes.  Mine were under the lock one at a
	 time and the write to Undeclared was under none: a compile on another
	 worker storing a new name into Undeclared at the same moment lost one
	 entry or the other (Bugs6 KERNB-6).  The steps run together under the
	 lock, through the unlocked insides, because the globals lock is a
	 Mutex and does not nest.  The name is made a Symbol first, as
	 at:put: makes it (Bugs07 KERNB-8)."
	| name |
	name := self globalNameFor: key.
	^LibraryLocks holdingGlobals: [
		(super includesKey: name) ifFalse: [
			(aDictionary includesKey: name)
				ifTrue: [
					super add: (aDictionary associationAt: name).
					aDictionary removeKey: name]
				ifFalse: [self lockedAt: name put: nil]]]
]

{ #category : '*System' }
SystemDictionary >> storeOn: aStream [
	"`Smalltalk', for Smalltalk: the one expression that reads back as the
	 same object.  Any other SystemDictionary stores as the Dictionary it
	 is.

	 Inherited, Collection>>storeOn: wrote `((SystemDictionary new) add:
	 ...' and then every global's value, stored -- every class, the
	 Transcript, the Display, the processor -- and among them the binding
	 #Smalltalk -> Smalltalk, round which the walk went for ever: the
	 storeString of Smalltalk, or of anything that holds it, did not
	 finish, and in a running image ran out of stack (Bugs08 KERNA-22).
	 Pharo's writes the name, as this does.  A copy of the system
	 dictionary would be no use if one could be made: its classes would
	 not be the classes, nor its globals the globals."
	self == Smalltalk ifTrue: [^aStream nextPutAll: 'Smalltalk'].
	^super storeOn: aStream
]

{ #category : '*System' }
SystemDictionary >> classNames [
	"Answer a SortedCollection of all class names: a copy of the cached
	 one, made afresh when something has been written since.

	 1983 read CachedClassNames twice -- once to test it for nil and once
	 to answer it -- and flushClassNameCache, which every class definition
	 sends, could set it to nil between the two.  Read once.  What is
	 there is the list or the mark of a flush (see flushClassNameCache),
	 and anything but a list is computed again.

	 A copy (Bugs07 KERNB-9).  The answer was the cached collection
	 itself, so one caller's edit was every caller's:
	 SystemTracer>>allCallsOn:clampedBy: removes from it the names it was
	 told to skip, and those classes were then missing from classNames,
	 and from allClassesDo:, which walks it, until the next definition
	 anywhere."
	| names |
	names := CachedClassNames.
	(names isKindOf: SortedCollection) ifFalse: [^self newClassNames].
	^names copy
]

{ #category : '*System' }
SystemDictionary >> flushClassNameCache [
	"Invalidate the cached class names (see classNames), with a mark no
	 flush has used before.

	 1983 stored nil, and newClassNames stored the list it had computed
	 whatever had happened while it computed it (Bugs07 KERNB-9).  The
	 walk takes a while -- it visits every global -- and a class defined
	 on another worker meanwhile flushed BEFORE the walk stored its
	 list, which did not have that class in it: nil over nil, and then
	 the stale list over that, kept until the next definition anywhere.
	 Four workers defining fifty classes each beside four asking
	 classNames left two to six of the two hundred out, three runs in
	 five.  A fresh object for
	 each flush lets a walk tell: newClassNames reads the mark before it
	 begins and puts its list in place only over that same mark, so a
	 flush in between leaves its own mark there and the list is not
	 kept.  Every writer flushes after its write is in the table, which
	 is what makes it enough: a walk that began before the write either
	 copied the table after it or is overtaken by its flush."
	CachedClassNames := Object new
]

{ #category : '*System' }
SystemDictionary >> newClassNames [
	"Compute the class names, keep them unless a flush has come since
	 this began, and answer a copy; see flushClassNameCache."
	| mark names |
	mark := CachedClassNames.
	names := OrderedCollection new: self size.
	self do: [:each | (each isKindOf: Class) ifTrue: [names add: each name]].
	names := names asSortedCollection.
	"The class variable's binding, compare-and-swapped in its value
	 field: a plain store here is the stale list the comment above
	 describes."
	(self class classPool associationAt: #CachedClassNames)
		compareAndSwapSlot: 2 from: mark to: names.
	^names copy
]

{ #category : '*System' }
SystemDictionary >> at: key ifAbsent: aBlock [
	"Under the globals lock, like the writers -- because of how a Set grows.

	 1983's Set>>grow makes a bigger copy and sends become:, so that every
	 reference to the old collection now refers to the new one.  A reader
	 that had already read the old basicSize and computed its probe from
	 it then probes the NEW table with the old arithmetic, and misses.
	 Eight workers reading `Smalltalk at:' in a loop while others declared
	 globals answered nil for a key that was there.  Globals compiled into
	 methods are bindings and never come through here, so the lock costs
	 the tools and the tests, and buys every reader a table that is not
	 being replaced under it.

	 The LOOK-UP is under the lock; aBlock is not (Bugs07 KERNB-2).  It
	 was handed to Dictionary's at:ifAbsent: inside the lock, which ran
	 the caller's code with the lock held, and two things follow from
	 that.  The lock is a Mutex and refuses re-entry, so a block that
	 touched Smalltalk at all raised `Mutex is already held by this
	 process' -- `Smalltalk at: #X ifAbsentPut: [...]', the standard
	 idiom for a lazily made global, raised every time.  And the order of
	 the two system locks is Symbols -> Globals (a compile holds the
	 Symbol lock and reads Smalltalk inside it), so a block that interned
	 a Symbol took them the other way round: one worker doing that while
	 another compiled anything stopped both, and with them every later
	 compile and intern in the image.  Every method on this class that
	 takes a caller's block does what this one does: the table under the
	 lock, the block after it.  readingGlobals: is the lock unless this
	 process holds it already, which it does when Dictionary's own grow
	 sends associationsDo: from inside a declaration."
	| value absent |
	absent := false.
	value := LibraryLocks readingGlobals: [
		super at: key ifAbsent: [absent := true. nil]].
	absent ifTrue: [^aBlock value].
	^value
]

{ #category : '*System' }
SystemDictionary >> associationAt: key ifAbsent: aBlock [
	"Under the globals lock, and aBlock after it; see at:ifAbsent:."
	| binding |
	binding := LibraryLocks readingGlobals: [
		super associationAt: key ifAbsent: [nil]].
	binding isNil ifTrue: [^aBlock value].
	^binding
]

{ #category : '*System' }
SystemDictionary >> at: key ifAbsentPut: aBlock [
	"The value at key, declaring it as aBlock's value first if there is
	 none.

	 Dictionary's is `self at: key ifAbsent: [self at: key put: aBlock
	 value]', which on Smalltalk was a declaration inside the look-up's
	 lock and raised every time (Bugs07 KERNB-2).  aBlock runs with no
	 lock held, for the reasons at:ifAbsent: gives; the look-up before it
	 and the declaration after it are each under the lock, and the second
	 one looks again, so that when two processes both find the name
	 missing and both make a value, the first declaration stands and
	 both answer it -- the second value is dropped rather than replacing
	 one the first process has already handed out.  The name is made a
	 Symbol first, as at:put: makes it (Bugs07 KERNB-8)."
	| name value absent made |
	name := self globalNameFor: key.
	absent := false.
	value := LibraryLocks readingGlobals: [
		super at: name ifAbsent: [absent := true. nil]].
	absent ifFalse: [^value].
	made := aBlock value.
	^LibraryLocks holdingGlobals: [
		super at: name ifAbsent: [self lockedAt: name put: made]]
]

{ #category : '*System' }
SystemDictionary >> includesKey: key [
	"Under the globals lock; see at:ifAbsent:."
	^LibraryLocks readingGlobals: [super includesKey: key]
]

{ #category : '*System' }
SystemDictionary >> associationsDo: aBlock [
	"Evaluate aBlock with each of my Associations: the ones there when
	 this began, taken under the globals lock, and the block run on them
	 after it is given back (Bugs07 KERNB-2).

	 Walking the table itself is torn by the same grow at:ifAbsent:
	 describes -- 1983's do: reads basicSize once and goes on indexing
	 whatever the table has become, so a declaration on another worker
	 part way through skipped some globals and showed others twice -- and
	 holding the lock for the walk would run the caller's block inside
	 it.  So the walk is of a copy.  Every other enumeration of Smalltalk
	 -- keysDo:, keysAndValuesDo:, select:, keyAtValue:, includes:, keys,
	 allClassesDo: -- comes through here or through do: below, in both
	 Dictionaries."
	| all |
	all := LibraryLocks readingGlobals: [ | stream |
		stream := WriteStream on: (Array new: self size).
		super associationsDo: [:each | stream nextPut: each].
		stream contents].
	all do: aBlock
]

{ #category : '*System' }
SystemDictionary >> do: aBlock [
	"My values, from the copy associationsDo: takes.  1983's Dictionary
	 walks the table here through Set's do:, and Pharo's through
	 valuesDo:, neither of them through associationsDo:."
	self associationsDo: [:each | aBlock value: each value]
]

{ #category : '*System' }
SystemDictionary >> valuesDo: aBlock [
	"As do:; Pharo's walks its array directly."
	self associationsDo: [:each | aBlock value: each value]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> snapshotAs: imageFilePrefix thenQuit: quitIfTrue [
	"Write the whole object memory onto imageFilePrefix, '.im'.  Answer true
	 if this is the run that wrote it, false if it is a run that resumed it.

	 1983's method with its two display steps removed, because in this
	 system neither can succeed and between them they made the documented
	 way to save an image the one way that could not (Bugs4 FILES-4).

	 What 1983 did, and why it cannot be done here.  The Display Form was
	 ordinary object memory on an Alto, so shrinking it to a hundred rows
	 before the write and growing it back afterwards saved real space in
	 the file, and `DisplayScreen displayHeight:' did that by building a
	 smaller Form and sending become:.  Here the Display is the screen the
	 VM draws through: primitive 102 handed C the Form, C holds it in a
	 place with no setter, and the object memory refuses to exchange the
	 body of anything C is holding -- `a pinned object may not exchange at
	 all'.  So the shrink raised, before a single byte of image had been
	 written, and left behind the empty .im file the line above had just
	 created.  `Smalltalk snapshotAs: ''snapA'' thenQuit: false' answered an
	 error and `snapA.im' was zero bytes long.

	 And `self install' after the write cannot succeed either, for a
	 different reason: it ends in `DisplayScreen currentDisplay: Display',
	 which insists the Form's bits be a DisplayBitmap, and this VM builds
	 the screen over a WordArray.  It is also not wanted.  install exists to
	 reconnect an image to hardware it has just been resumed onto; the
	 process that took this snapshot never went anywhere, its screen and its
	 files are still open, and the reconnecting an image needs when it is
	 loaded is done by the VM and by the startup expression, before any
	 Smalltalk of ours runs.

	 What is left is the 1983 sequence otherwise, and that includes Delay's
	 snapshot hooks -- preSnapshot: and postSnapshot: here -- which stop
	 and restart the timing process across a snapshot.  They were
	 unreachable while the line above them raised, which is why nothing had
	 ever run them.

	 And postSnapshot: has to run however the write ends.  preSnapshot:
	 takes Delay's AccessProtect and only postSnapshot: gives it back, and
	 primitive 97 fails for ordinary reasons -- a .tmp it cannot write, a
	 full disk, a worker that would not park within ten seconds.  1983 had
	 no path out of the primitive but the normal one, so the failure left
	 the lock held for ever: the caller's handler caught the error and went
	 on, and the next Delay anyone waited on blocked on AccessProtect and
	 stopped the image with `every process is blocked; nothing can run'
	 (Bugs5 OM-7).

	 And from the instant the lock is taken, not from some later point
	 (Bugs07 SCHED-6).  The hold was taken by a bare wait in preSnapshot,
	 the queue was walked onto the wall clock, the cursor shown, and only
	 then was the ifCurtailed: that gave it back entered: a terminate or a
	 timeout's signalException: landing in between -- on a server that
	 saves its image from a background process and is shut down, say --
	 kept AccessProtect for ever and stopped every Delay in the image.  So
	 the wait is the first thing inside the protected block, marked in
	 `held' the way Semaphore>>critical: marks its own, and the ensure:
	 gives the lock back only if the mark says this process got it:
	 stopped while still waiting, it did not; stopped the moment the wait
	 returned, Process>>noteMutexOwnerIn:waiting: marks it.  ensure: and
	 not the ifCurtailed: this was, so that the normal path releases it in
	 the same one place and no other branch has to; a quit leaves inside
	 the block and releases nothing, as it always did.  The unwind block
	 is also where the queue is put back on this VM's clock, and a
	 terminate lets an unwind block finish, so that pass cannot be left
	 half done either.  The clocks it measures by are read before the
	 lock, where a stop costs nothing, and handed on unless this is the
	 run that wrote the file, which keeps its queue as it is (Bugs08
	 SCHED-8; see Delay class>>snapshotClocks).  Unless justSnapped is
	 true, rather than if it is false, so that a resumed run stopped
	 before it has stored justSnapped still moves its queue onto its own
	 clock.

	 The file is named and not opened (Bugs5 SNAPSHOT-zero-byte).  1983
	 opened it -- `FileStream fileNamed:' and then close -- because on the
	 Alto primitive 97 wrote into the very file it was given.  Here 97
	 writes `<name>.tmp' and renames it over the name, so the open did
	 nothing but create the name, empty, before a byte of image existed;
	 and when 97 then failed, a snapshot to a new name left a zero-byte
	 .im behind that -run refuses as no image at all.  A File that only
	 carries the name is all 128 reads.

	 And it is named after Delay preSnapshot:, inside the block the
	 primitive runs in, not before.  128 and 97 talk through one place in
	 the VM, and preSnapshot: holds Delay's AccessProtect until
	 postSnapshot:; naming the file under that lock is what keeps a second
	 process's snapshotAs: from renaming the first one's image between the
	 two sends.

	 And a run that RESUMED wakes the finalization process once.  The
	 writer puts the ephemerons its own collection fired back on disk as
	 ephemerons, so the loader's collection queues them again (Bugs5
	 OM-9) -- but where to signal is C state no image carries, and the
	 process comes back asleep on a semaphore nothing will signal.  One
	 signal sends it round its loop, and the drain at the top of the loop
	 is what tells the VM where to signal from then on.  A signal and not
	 Finalizer restart, which would terminate a process that may be half
	 way through somebody's #mourn; and looked up rather than named,
	 because the Blue Book profile has no Finalizer.

	 And the changes file goes with the image (Bugs6 FILES-5).  Every
	 method's trailer is an offset in the file SourceFiles at: 2 names.
	 1983's saveAs: copies that file beside the new image and makes the
	 copy the running image's own; snapshotAs: copied nothing, so `x.im'
	 was written, `-run x.im' found no changes file beside it and made an
	 empty one, and every method accepted before the snapshot read its
	 source from the wrong place -- `position out of bounds', or another
	 method's text once anything had been logged there.  The file is
	 copied here too, as `<prefix>.changes', the spelling -run looks for
	 second, but NOT installed: this image goes on running as itself and
	 keeps logging where it was.  The copy is made before the files are
	 released and the image written, and is exactly the file the saved
	 methods were written into, up to this moment.

	 And once the image is written, noteChangesSavedAs: records it when
	 the file a start of it will open is this image's own changes file:
	 the image on disk and the file agree again, which is what lets
	 condenseChanges keep the file as `.old' once more (Bugs08
	 FILES-15).

	 And ChangesFileStamps is made four long first, so that primitive 97
	 has somewhere to note how long the changes file is as it writes the
	 image: a -serve start cuts the file back to that length (Bugs08
	 COMP-24; see changesFileStamps).

	 And the image written notes, in the fourth, the copy a start of it
	 has to open when that is not the file the name would find first
	 (Bugs08 FILES-7; see changesCopyFor:).  Set under Delay's lock with
	 the file's name, so a second process's snapshot cannot write it into
	 this one's image, and cleared with the lock, in this run and in the
	 run that resumes, which has been handed its file by then.

	 And the copy is made aside, as `<prefix>.changes.saving', and put in
	 the place of `<prefix>.changes' only once primitive 97 has answered
	 that the image is written (Bugs09 FILES-1).  It was written straight
	 over `<prefix>.changes' before the image -- which is the changes file
	 of the image already at `<prefix>.im' whenever that one was saved
	 under the name -- and primitive 97 keeps the old image when it fails
	 (a full disk, an fsync error, a worker that would not park); so a
	 failed snapshot left the old image reading its source from this
	 image's history, another method's text at each of its offsets.  A
	 snapshot that fails now takes its copy away again and leaves the pair
	 on disk as it was.  Between the image's rename and the copy's there
	 is still an instant in which the pair disagree; it is two renames in
	 one directory, where it was the whole of the image's write."
	| justSnapped imageFile finalizer socket clocks stamps copy aside inherited desktop |
	Cursor execute show.
	"Holding the sources lock from before the copy until primitive 97 has
	 answered, in the run that writes the image and in the run that
	 resumes (Bugs10 FILES-10).  The copy took the lock and let it go when
	 it was done, so a compile on another worker that had been waiting for
	 it wrote its chunk into the live changes file the moment the copy
	 ended and installed its method while this process was still on its
	 way to primitive 97: the image written held a method pointing past the
	 end of the copy, primitive 97 noted the live file's length, and every
	 start of the saved image said its changes file was short and the
	 method's source was gone -- four snapshots of four, with a 3 MB file
	 and a compile loop beside them.  Held, the copy is exactly the file
	 the saved methods were written into, as the comment above says, and
	 the length primitive 97 notes is the copy's.  A compile that wants the
	 lock meanwhile waits on the Monitor's Semaphore, which does not hold
	 up the safepoint; it goes on when this block ends, in either run,
	 into the changes file that run is using.  Everything this block takes
	 after it is ordered after the sources lock already: the files list
	 and the Transcript are taken inside it by copyChangesTo:, the globals
	 lock by nothing that then wants the sources, and Delay's lock by
	 nothing that writes a method."
	LibraryLocks holdingSources: [
		self logChange: '''----SNAPSHOT----'''.
		Disk == nil ifFalse:
			[imageFile := Disk fileClass new.
			 imageFile fileName: (Disk pathFor: imageFilePrefix , '.im').
			 aside := self changesCopyAsideFor: imageFilePrefix , '.changes'.
			 copy := self changesCopyFor: imageFilePrefix aside: aside].
		"Every other process's open files are left as they are (Bugs10
		 FILES-15).  1983's releaseExternalViews released every FileStream in
		 the image from this process -- flushed its page, marked it closed,
		 zeroed its limits, let go of its descriptor -- with nothing to stop
		 the stream's own process, on another worker at the same moment, from
		 being half way through nextPutAll: on that page: what it put in the
		 buffer after the flush was gone when it next noticed the stream
		 closed and read the page back from the disk, so a log written beside
		 three snapshots lost a line in three runs of six, and in others its
		 page turn found the descriptor gone (`cannot write!!!') and its close
		 `Bad file descriptor'.  The release was for the image on the disk,
		 and that image does not need it: a descriptor a resumed run inherits
		 is not believed by the VM, which reopens the file by name (see
		 prim.c, fd_owner).  What it does need is told below: the run that
		 resumes forgets the streams that were open here, without writing
		 them, so that their next use reads the file as it is then and a quit
		 does not write a page from before the save over it.  The streams
		 that are let go here are the source files, under the lock their
		 readers and writers hold, and the disk, as before."
		self releaseSourceFilesForSnapshot.
		inherited := FileDirectory externalReferences.
		Transcript cr; show: 'Snapshot at: ', Time dateAndTimeNow printString.
		clocks := Delay snapshotClocks.
		stamps := self changesFileStamps.
		"The lock is taken, marked and given back in Delay, whose frame then
		 says to Process>>suspend that this process holds it (Bugs10
		 SCHED-5): the ensure: described above is that method's."
		[Delay holdingAccessProtectForSnapshot: [
			Cursor wait show.
			"Name the file for primitive 97, which is how beSnapshotFile and
			 snapshotPrimitive are one mechanism split across two sends."
			imageFile == nil ifFalse: [imageFile beSnapshotFile. stamps at: 4 put: copy].
			justSnapped := self snapshotPrimitive isNil.
			(justSnapped and: [aside notNil]) ifTrue: [
				self putChangesCopy: aside in: imageFilePrefix , '.changes'].
			"A snapshot that quits releases everything, as quit does: the image is
			 written, nothing goes on writing, and an open stream's last page is
			 wanted on the disk."
			justSnapped & quitIfTrue ifTrue: [self releaseExternalViews. self quitPrimitive]]
		 thenGiveBack: [
			stamps at: 4 put: nil.
			justSnapped == true ifFalse: [clocks]]]
			ifCurtailed: [(justSnapped ~~ true and: [aside notNil])
				ifTrue: [self removeChangesCopy: aside]]].
	(justSnapped and: [imageFile notNil])
		ifTrue: [self noteChangesSavedAs: imageFilePrefix].
	justSnapped ifFalse: [
		finalizer := self at: #Finalizer ifAbsent: [nil].
		(finalizer notNil and: [finalizer process notNil])
			ifTrue: [finalizer mournSemaphore signal].
		"And every Socket the image kept is closed, its waiters woken
		 (Bugs08 NET-14): a process parked on one at the save waited for
		 ever on a Semaphore only the old process's network thread could
		 signal, and a server saved running said it was running and
		 listened on nothing.  Looked up, like Finalizer, because a
		 profile need not load the network."
		socket := self at: #Socket ifAbsent: [nil].
		socket isNil ifFalse: [socket forgetHandlesFromBeforeResume].
		"And every file that was open when the image was written is
		 closed image-side, unwritten (Bugs10 FILES-15; see above)."
		FileDirectory forgetReferencesFromBeforeResume: inherited.
		"And the desktop's process, suspended in the run that wrote the
		 image because nobody could ever be at that run -- a -serve, the
		 image saved by a request -- goes on if somebody can be at this one
		 (Bugs10 SIDE-120; ControlManager>>suspendWhileNobodyCanBeHere):
		 nothing else would ever resume it, and under -run the image would
		 have no desktop.  Looked up and asked, like Finalizer, because a
		 profile with this package need not have the desktop's fixes."
		desktop := self at: #ScheduledControllers ifAbsent: [nil].
		(desktop notNil and: [desktop respondsTo: #wakeDesktopSuspendedBeforeResume])
			ifTrue: [desktop wakeDesktopSuspendedBeforeResume]].
	Cursor normal show.
	^justSnapped
]

{ #category : '*System-Snapshot' }
SystemDictionary >> releaseSourceFilesForSnapshot [
	"What a snapshot lets go of before it writes the image: the source
	 files and the disk, the half of 1983's releaseExternalViews that is
	 the system's own.  The other half, every open stream in the image,
	 is not a snapshot's to touch (Bugs10 FILES-15; see
	 snapshotAs:thenQuit:).

	 Under the sources lock, which every compile holds while it writes a
	 method to the changes file and every sourceCodeAt: while it reads one
	 back: the snapshot closing those two streams from its own process
	 while another worker was part way through a chunk is the same fault
	 as closing any other process's file."
	LibraryLocks holdingSources: [
		SourceFiles == nil ifFalse: [
			SourceFiles do: [:each | each == nil ifFalse: [each close]]]].
	Disk == nil ifFalse: [Disk close]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> snapshotAs: imageFilePrefix [
	"Write the object memory onto imageFilePrefix, '.im' and carry on
	 running.  Answer true if this is the run that wrote it.

	 The manual has documented this one-argument form since chapter 24 and
	 the image did not have it (Bugs4 DOCS-4): only the two-keyword
	 snapshotAs:thenQuit: existed, so the example in the book answered
	 doesNotUnderstand.  Saving and going on is much the commoner of the two
	 things one wants, and `thenQuit: false' is a poor way to have to say
	 it."
	^self snapshotAs: imageFilePrefix thenQuit: false
]

{ #category : '*System' }
SystemDictionary >> condenseChanges [
	"Rewrite the changes file with only the source that is still reachable,
	 and leave every method's source readable afterwards.

	 This is 1983's one remedy for a changes file that has grown too big,
	 and it is what CompiledMethod>>setSourcePosition:inFile: sends the user
	 to when a source position will not fit the three-byte trailer.  It has
	 never worked here, and it did not fail -- it answered, said nothing,
	 and left every method's source unreadable, which is the worst of the
	 three things it could have done with a file it was asked to compact.

	 Three faults, all of them the same fault: 1983 was written for a
	 machine with ONE directory, so it treats a file's name and its place as
	 the same thing.

	   `Disk file: ''ST80.temp''' makes the scratch file where the system
	   was started, and the changes file may be anywhere -- `-serve
	   /tmp/x/img.im' keeps its changes beside the image.  The rename at the
	   end then crosses filesystems, which POSIX refuses outright.  The
	   scratch file is made beside the file it will replace.

	   `Disk removeKey: (SourceFiles at: 2) name' asks a directory keyed by
	   the names it lists to forget a name written as a path, which it does
	   not hold -- `file not found', raised and unhandled, before the
	   rename.  removeOld: is the message that takes a file rather than a
	   key, and it unlinks the name the file opens itself by.

	   Disk stays the directory throughout, as 1983 has it.  It is the one
	   whose names are written from where the system was started, so a name
	   with a path in it is a name it can open; the file's own
	   fileDirectory may be a directory that would prefix the path a second
	   time.

	   And the rename left the File saying the name it no longer had; see
	   PosixFileDirectory>>rename:newName' in lib/Files-Fixes, which is the
	   half of this fix that is not here.

	 The order matters and is 1983's: everything is written and closed
	 before anything is removed, so an interruption anywhere leaves either
	 the old changes file or the new one, and never neither.

	 And the new file takes the old one's place in one step, with the lock
	 (Bugs5 FILES-9).  This removed the old file and then renamed the new
	 one onto the free name, which was a moment with no changes file at
	 all; and the lock that keeps a second st2026 off this image's changes
	 file (Bugs4 FILES-B) is held on the FILE, so it stayed with the one
	 removed, and a second -serve of the image was admitted from then on.
	 Primitive 131's command 7 replaces the old file with the new and moves
	 the lock onto the new one before it takes the name.  It is not the
	 rename:newName: protocol, which must refuse a name that is taken
	 (Bugs5 FILES-8); replacing is the whole point here.  The File is told
	 its new name, as rename:newName: tells it.

	 And the old file is kept, as `<changes>.old', and the new one says
	 which condense made it (Bugs08 FILES-15).  The replace is right for
	 the files and was wrong for the pair that matters, the image ON DISK
	 and its changes file: every method this renumbers still has, in the
	 saved image, its offset into the old file, and the old file was gone.
	 Saved straight after, all was well; quit without saving, or a server
	 stopped or killed, and the next start read each such method's source
	 at an old offset in the much shorter new file -- `position out of
	 bounds', or another method's text -- with nothing on disk that could
	 undo it.  So the old file is copied to `<changes>.old' first, the new
	 one begins with the chunk '----CONDENSED <id>----', and the global
	 ChangesFileStamps holds the id of the file the methods point into and
	 the id the saved image was written with.  A start of an image whose
	 id is not its changes file's puts `.old' back in its place
	 (src/main.c, put_back_the_changes_file), so the saved image goes on
	 working with the file it was saved with until it is saved again.
	 The copy is made only while the two ids agree: a second condense
	 before a save would otherwise replace the file the saved image needs
	 with the first condense's.  snapshotAs:thenQuit: makes them agree
	 again when it writes this image beside this changes file.

	 And changes kept in memory are condensed in memory (Bugs08
	 FILES-20).  An image built without -o, and one started where its
	 changes file cannot be written (Bugs08 FILES-11), keeps them in a
	 ReadWriteStream, and this asked that stream for its file and stopped
	 with `Message not understood: file' -- refusing the one remedy for
	 grown changes to a read-only server install.  The reachable source is
	 written into a new stream, the methods renumbered into it as they are
	 into a file, and the stream put in the old one's place; there is no
	 file to replace, keep as `.old' or stamp, since nothing on disk
	 points into a stream.

	 And a condense that stops part way renumbers nothing (Bugs09
	 FILES-3).  Each method was renumbered into the new file the moment
	 its chunk was written there, and nothing undid it when a later write
	 failed -- a full disk -- or a later method's source could not be
	 read: the error reached the caller, the old file stayed the changes
	 file, and every method moved so far read its source at an offset in
	 the abandoned `.condensing' from the old file -- 1,268 of 1,500
	 methods read other methods' text, and a save made that permanent.
	 The note that `an interruption anywhere leaves either the old changes
	 file or the new one' was true of the files and not of the methods.
	 moveChangesInto:thenDo: now puts every pointer it moved back, and
	 the `.condensing' file is let go without being written and removed.

	 And the switch to the new file is the last act of the region whose
	 undo puts the pointers back (Bugs10 SIDE-8).  moveChangesInto:
	 returned with every method renumbered into the new file, and then
	 `temp readOnly.  old close.  SourceFiles at: 2 put: temp' ran outside
	 it: an error in either send -- a close the system refuses raises
	 (Bugs08 FILES-9), a flush of the old file's last page onto a full
	 disk raises, and an OutOfMemory or RecursionDepthExceeded the VM
	 raised at either does too -- left every method pointing into the new
	 file while the image read the old one, FILES-3's fault after the
	 copy had finished: with the old file's close refused, 400 of 400
	 methods read other text.  So the finishing block closes the new
	 file, opens it for reading and switches SourceFiles, a store that
	 raises nothing, last; until that store anything that raises puts
	 every pointer back.  The old file is closed after it, and a close
	 that fails then is ignored: everything the old file held, a page it
	 had not yet written included, was read through its stream into the
	 new one, which is now the changes file.  And the rename's
	 bookkeeping -- the File told its new name, the stamp that says which
	 condense wrote the file -- is made in an unwind block once the rename
	 has been done, where the VM raises none of its own errors: cut off
	 between the two, the file on the disk was the new one while the
	 stamp named the old, and a start of an image saved then put `.old'
	 back in its place under methods renumbered into the new one."

	| old temp name stamps id abandon renamed |
	"Under the source-file lock throughout: a compile writing to the old
	 file while this copies it would be lost with it (Bugs5 FILES-2)."
	LibraryLocks holdingSources: [
		old := SourceFiles at: 2.
		(old isKindOf: FileStream) ifFalse: [
			temp := ReadWriteStream on: (String new: 4096).
			self moveChangesInto: temp thenDo: [SourceFiles at: 2 put: temp] ifCurtailed: [].
			^self].
		name := old file fileName.
		stamps := self changesFileStamps.
		id := Time utcMicroseconds printString.
		(stamps at: 1) = (stamps at: 2)
			ifTrue: [self copyChangesFileTo: name , '.old'].
		temp := Disk file: name , '.condensing'.
		abandon := [
			temp abandon.
			[Disk doPrimitive: 1 arg1: temp file fileName arg2: nil]
				on: Error do: [:e | e return: nil]].
		[temp nextChunkPut: '''----CONDENSED ' , id , '----'''; cr; cr.
		 temp timeStamp] ifCurtailed: abandon.
		self
			moveChangesInto: temp
			thenDo: [
				temp close.
				temp readOnly.
				SourceFiles at: 2 put: temp]
			ifCurtailed: abandon.
		[old close] on: Error do: [:e | e return: nil].
		renamed := false.
		[renamed := (Disk doPrimitive: 7 arg1: name arg2: temp file) == true]
			ensure: [renamed ifTrue: [
				temp file fileName: name.
				stamps at: 1 put: id]].
		renamed ifFalse: [^self error: 'cannot put ' , temp file fileName ,
			' in the place of ' , name , ', '
			, (temp file errorString: temp file lastError)]]
]

{ #category : '*System' }
SystemDictionary >> moveChangesInto: aStream thenDo: finishBlock ifCurtailed: undoBlock [
	"With the source-file lock held, for condenseChanges: write the source
	 of every method and class comment that is in the changes file onto
	 aStream, renumbering each into it, and evaluate finishBlock; or, if
	 any of that raises or is cut short, put every source pointer back as
	 it was and evaluate undoBlock (Bugs09 FILES-3).

	 What is put back is what was there: each method's last three bytes,
	 its trailer, and each class comment's RemoteString, which is the
	 first variable of a 1983 ClassOrganizer and which
	 moveChangedCommentToFile:numbered: replaces with a new one."
	| methods comments |
	methods := OrderedCollection new.
	comments := OrderedCollection new.
	Smalltalk allBehaviorsDo: [:class | | org remote |
		class methodDict do: [:method | | n |
			method fileIndex > 1 ifTrue: [
				n := method size.
				methods add: (Array with: method with: n - 2
					with: ((n - 2 to: n) collect: [:i | method at: i]))]].
		org := class organization.
		(org isKindOf: ClassOrganizer) ifTrue: [
			remote := org instVarAt: 1.
			remote notNil ifTrue: [comments add: (Array with: org with: remote)]]].
	[Smalltalk allBehaviorsDo: [:class | class moveChangesTo: aStream].
	 finishBlock value]
		ifCurtailed: [
			methods do: [:each | | method |
				method := each at: 1.
				(each at: 3) doWithIndex: [:byte :i |
					method at: (each at: 2) + i - 1 put: byte]].
			comments do: [:each | (each at: 1) instVarAt: 1 put: (each at: 2)].
			undoBlock value]
]

{ #category : '*System' }
SystemDictionary >> changesFileStamps [
	"The global ChangesFileStamps, made when first asked for: an Array of
	 the id of the condense that wrote the changes file the methods point
	 into, and the id the image on disk was saved with -- each nil for a
	 file no condense wrote.  See condenseChanges (Bugs08 FILES-15); the
	 VM reads the first at start-up and sets the second to it.

	 And third, the length of the changes file when the image on disk was
	 written, or nil: the VM notes it as it writes the image, and a -serve
	 start cuts the file back to it, keeping what it cuts as
	 `<changes>.unsaved' (src/main.c, cut_back_the_changes_file; Bugs08
	 COMP-24).

	 And fourth, nil but in the image a snapshotAs: writes: there, the
	 copy of the changes file a start of that image has to open, where the
	 name would find another first (src/main.c,
	 choose_the_saved_spelling; Bugs08 FILES-7).  A shorter Array, from an
	 image saved before there were these, is lengthened here, which is
	 why snapshotAs:thenQuit: asks."
	| stamps longer |
	stamps := self at: #ChangesFileStamps ifAbsent: [nil].
	stamps isNil ifTrue: [^self at: #ChangesFileStamps put: (Array new: 4)].
	stamps size >= 4 ifTrue: [^stamps].
	longer := Array new: 4.
	1 to: stamps size do: [:i | longer at: i put: (stamps at: i)].
	^self at: #ChangesFileStamps put: longer
]

{ #category : '*System-Snapshot' }
SystemDictionary >> noteChangesSavedAs: imageFilePrefix [
	"The image has just been written as imageFilePrefix, '.im'.  If the
	 changes file a start of that image will open is this image's own,
	 the image on disk now agrees with it, and condenseChanges may keep a
	 copy of it as `.old' again (Bugs08 FILES-15).

	 A start opens this image's own file whenever it is one of the two
	 spellings, <prefix>.im.changes or <prefix>.changes: the first because
	 it is found first, the second because the image names it (src/main.c,
	 choose_the_saved_spelling; Bugs08 FILES-7).  A snapshot to another
	 name writes another image against a copy, and leaves this one's saved
	 image where it was."
	| stamps changes mine |
	stamps := self at: #ChangesFileStamps ifAbsent: [^self].
	SourceFiles == nil ifTrue: [^self].
	changes := SourceFiles at: 2.
	(changes isKindOf: FileStream) ifFalse: [^self].
	mine := Disk realPathNamed: changes name.
	mine isNil ifTrue: [^self].
	(Array with: imageFilePrefix , '.im.changes' with: imageFilePrefix , '.changes')
		do: [:each | | target |
			target := Disk pathFor: each.
			((Disk includesKey: target) and: [(Disk realPathNamed: target) = mine])
				ifTrue: [^stamps at: 2 put: (stamps at: 1)]]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> changesCopyAsideFor: newFileName [
	"Copy the changes file beside newFileName, as newFileName, '.saving',
	 for snapshotAs:thenQuit: to put in newFileName's place once the image
	 is written (Bugs09 FILES-1); answer the copy's name, or nil when
	 nothing was copied -- no changes file, or newFileName is the changes
	 file itself, the two cases copyChangesFileTo: copies nothing in.  A
	 copy that fails part way -- a full disk -- is taken away, and
	 newFileName has not been touched."
	| changes target aside |
	SourceFiles == nil ifTrue: [^nil].
	changes := SourceFiles at: 2.
	(changes isKindOf: FileStream) ifFalse: [^nil].
	target := Disk pathFor: newFileName.
	target = changes name ifTrue: [^nil].
	((Disk includesKey: target)
		and: [(Disk realPathNamed: target) = (Disk realPathNamed: changes name)])
		ifTrue: [^nil].
	aside := target , '.saving'.
	[self copyChangesFileTo: aside] ifCurtailed: [self removeChangesCopy: aside].
	^aside
]

{ #category : '*System-Snapshot' }
SystemDictionary >> putChangesCopy: aside in: newFileName [
	"The copy changesCopyAsideFor: made, put in newFileName's place in one
	 step -- see PosixFileDirectory>>replaceFileNamed:with:.  Sent in the
	 run that has just written the image, and in no other."
	| file |
	file := Disk fileClass new.
	file fileName: aside.
	Disk replaceFileNamed: newFileName with: file
]

{ #category : '*System-Snapshot' }
SystemDictionary >> removeChangesCopy: aside [
	"The copy changesCopyAsideFor: made, taken away because the snapshot
	 it was made for did not happen.  Quietly: it may never have been
	 made, and the error that stopped the snapshot is the one to report."
	[(Disk includesKey: aside) ifTrue: [Disk doPrimitive: 1 arg1: aside arg2: nil]]
		on: Error do: [:e | e return: nil]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> changesCopyFor: imageFilePrefix aside: asideOrNil [
	"The copy of the changes file snapshotAs: has just written beside the
	 image it is about to save as imageFilePrefix, '.im', when a start of
	 that image has to be told to open it; nil when it does not.

	 A start opens <prefix>.im.changes when there is one (src/main.c,
	 changes_file_of).  When that is the file this image logs into -- a
	 save under its own name -- it is the file the saved methods point
	 into, and the copy is not wanted.  When it is any other file -- the
	 changes file of an earlier image of that name, which the save
	 overwrites -- the copy is the only file holding what the saved
	 methods point into, and the image written has to say so: without
	 this, its methods read their source from the earlier image's file, at
	 offsets meaning nothing there (Bugs08 FILES-7).  saveAs: has made the
	 copy this image's own, and the image names it; it is answered too.

	 asideOrNil is the copy changesCopyAsideFor: has made, not yet in
	 its place: the name answered is the place it will have (Bugs09
	 FILES-1)."
	| changes copy first mine |
	SourceFiles == nil ifTrue: [^nil].
	changes := SourceFiles at: 2.
	(changes isKindOf: FileStream) ifFalse: [^nil].
	copy := Disk pathFor: imageFilePrefix , '.changes'.
	(asideOrNil notNil or: [Disk includesKey: copy]) ifFalse: [^nil].
	first := Disk pathFor: imageFilePrefix , '.im.changes'.
	mine := Disk realPathNamed: changes name.
	((Disk includesKey: first) and: [(Disk realPathNamed: first) = mine])
		ifTrue: [^nil].
	^copy
]

{ #category : '*System' }
SystemDictionary >> logChange: aStringOrText [
	"Write the argument, a String or Text, onto the changes file -- 1983's,
	 holding the source-file lock (Bugs5 FILES-2)."
	| aFileStream aString |
	SourceFiles == nil ifTrue: [^self].
	aString := (aStringOrText isMemberOf: Text)
		ifTrue: [aStringOrText string]
		ifFalse: [aStringOrText].
	(aString isMemberOf: String) ifFalse: [^self error: 'cant log this change'].
	(aString findFirst: [:char | char isSeparator not]) = 0
		ifTrue: [^self].  "null doits confuse replay"
	LibraryLocks holdingSources: [
		aFileStream := SourceFiles at: 2.
		aFileStream setToEnd; readWrite.
		aFileStream cr; cr; nextChunkPut: aString.
		aFileStream readOnly]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> copyChangesFileTo: newFileName [
	"Copy the changes file to newFileName, for an image about to be saved
	 beside it (see snapshotAs:thenQuit:) -- without making the copy this
	 image's own, which is what 1983's copyChangesTo: does for saveAs:.

	 Nothing is copied when there is no changes file (an image built
	 without -o keeps its changes in memory), or when newFileName is the
	 changes file itself: saveAs: has installed its copy under that very
	 name by the time it sends snapshotAs:, and a copy onto itself would
	 empty the file.  Under the sources lock, which every writer of the
	 changes file holds, so the copy ends at the end of a whole chunk; and
	 through a stream of its own, since the writers' stream is positioned
	 wherever they left it.  Page by page, because a changes file is as
	 long as the image's history."
	| changes old new target |
	SourceFiles == nil ifTrue: [^self].
	changes := SourceFiles at: 2.
	(changes isKindOf: FileStream) ifFalse: [^self].
	target := Disk pathFor: newFileName.
	target = changes name ifTrue: [^self].
	((Disk includesKey: target)
		and: [(Disk realPathNamed: target) = (Disk realPathNamed: changes name)])
		ifTrue: [^self].
	LibraryLocks holdingSources: [
		old := FileStream oldFileNamed: changes name.
		old readOnly.
		new := FileStream fileNamed: target.
		[old atEnd] whileFalse: [new nextPutAll: (old next: 32768)].
		old close.
		new close]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> copyChangesTo: newFileName [
	"Copy the changes file to newFileName and make the copy this image's
	 changes file -- what saveAs:thenQuit: does for every name but
	 `snapshot' -- holding the lock that keeps a second st2026 off it.

	 1983's method, with the lock moved and the copy made through
	 copyChangesFileTo: (Bugs08 FILES-3).  The lock of Bugs4 FILES-B stayed
	 on the file the process had started with, so from the save on this
	 image logged every accepted method into a file it held no lock on: a
	 second `st2026 -serve' of the saved image was admitted, and the two
	 lost each other's method source, which is what the lock is there to
	 refuse.  Command 8 of primitive 131 takes the lock on the new file and
	 lets the old one go, BEFORE anything is copied: a file another st2026
	 holds is refused, the save with it, and is not written over.  Should
	 the copy then fail, the lock goes back to the file this image goes on
	 writing.

	 Nothing is done when there is no changes file (an image built without
	 -o keeps its changes in memory and saves them with itself), or when
	 the new name is the changes file already.  The copy is page by page,
	 under the sources lock, through a stream of its own, and the file is
	 cut at the end of what was copied, where 1983 wrote over a longer
	 file and left its tail.

	 The lock is moved inside the block whose ifCurtailed: moves it back,
	 not before it (Bugs10 SIDE-5), and moved back only if it was moved
	 here.  Moved first, an OutOfMemory or RecursionDepthExceeded the VM
	 raised at the closures or at the send of ifCurtailed: left the lock
	 on the new file while this image went on writing the old one, which
	 then held no lock: the fault of Bugs08 FILES-3 over again.  A move
	 that is refused leaves the lock where it was, and the error that
	 says so leaves by the `^', which moves nothing back."
	| changes old target |
	SourceFiles == nil ifTrue: [^self].
	changes := SourceFiles at: 2.
	(changes isKindOf: FileStream) ifFalse: [^self].
	old := changes name.
	target := Disk pathFor: newFileName.
	target = old ifTrue: [^self].
	((Disk includesKey: target)
		and: [(Disk realPathNamed: target) = (Disk realPathNamed: old)])
		ifTrue: [^self].
	LibraryLocks holdingSources: [ | moved |
		moved := false.
		[(Disk doPrimitive: 8 arg1: target arg2: nil) == true ifFalse: [
			| f |
			f := Disk fileClass new.
			^self error: target , ' cannot be made this image''s changes file: '
				, (f errorString: f lastError)
				, '; another st2026 writing it would lose this one''s method source'].
		 moved := true.
		 Transcript cr; show: 'Copying ' , old , ' to ' , target , '...'.
		 self copyChangesFileTo: newFileName.
		 SourceFiles at: 2 put: ((FileStream oldFileNamed: target) readOnly; yourself).
		 Transcript show: ' done'; cr]
			ifCurtailed: [moved ifTrue: [Disk doPrimitive: 8 arg1: old arg2: nil]]]
]

{ #category : '*System-Snapshot' }
SystemDictionary >> imagePrefixFrom: aString [
	"Answer aString without a trailing '.im' or '.image', in either case.

	 What the save prompt is given is a file PREFIX -- saveAs:thenQuit:
	 adds '.im' and '.changes' to it -- but what a person types is the name
	 of the file they want, and that ends in '.im'.  1983's getImagePrefix
	 took the suffix off only inside its retry loop, after a name had
	 already been refused, so the ordinary case, a legal name typed once,
	 went through untouched: typing zz.im wrote zz.im.im and zz.im.changes
	 (Bugs5 GUI-3).  The same mistake ./run made with a typed name, from
	 the other side."
	| lower |
	lower := aString asLowercase.
	#('.image' '.im') do:
		[:suffix |
		 (lower size > suffix size
		  and: [(lower copyFrom: lower size - suffix size + 1 to: lower size)
				= suffix])
			ifTrue: [^aString copyFrom: 1 to: aString size - suffix size]].
	^aString
]

{ #category : '*System-Snapshot' }
SystemDictionary >> getImagePrefix [
	"Prompt the user for a snapshot file name.  Persist until a legal name
	 is supplied.  Answer the name without its suffix, or an empty string
	 if the user gave none.

	 1983's method, with the typed answer passed through imagePrefixFrom:
	 every time it is read rather than only on a retry (Bugs5 GUI-3); see
	 there.  The block assigns to the temporary because this is compiled
	 with closures, where a block's argument belongs to the block: 1983's
	 `action: [:newPrefix | ]' relied on the Blue Book making a block
	 argument one of the method's own temporaries."
	| default newPrefix prompt |
	SourceFiles == nil ifTrue: [^'snapshot'].
	prompt := 'Enter name for image file:'.
	default := 'snapshot'.
	newPrefix := ''.
	FillInTheBlank
		request: prompt
		displayAt: Sensor cursorPoint
		centered: true
		action: [:answer | newPrefix := self imagePrefixFrom: answer]
		initialAnswer: default.
	[newPrefix isEmpty or:
			[(Disk isLegalFileName: newPrefix , '.changes') not]] whileTrue:
		[newPrefix isEmpty ifTrue: [^newPrefix].
		 prompt := 'Illegal file name: ' , newPrefix , '
Enter name for image file:'.
		 default := Disk checkName: newPrefix , '.changes' fixErrors: true.
		 default := default copyFrom: 1 to: default size - 8.
		 FillInTheBlank
			request: prompt
			displayAt: Sensor cursorPoint
			centered: true
			action: [:answer | newPrefix := self imagePrefixFrom: answer]
			initialAnswer: default].
	^newPrefix
]

{ #category : '*System' }
SystemDictionary >> snapshotPrimitive [
	"Write the object memory on the file beSnapshotFile named; answer nil
	 in the run that wrote it, and the receiver in a run that resumes it.

	 1983's fallback was `self primitiveFailed', so the Error a failed save
	 raised -- the one a Browser's notifier shows and a service that saves
	 on request logs -- said `a primitive has failed', and the reason went
	 to stderr alone: a full disk, a target that is a directory, a worker
	 that would not park (Bugs11 FILES-4).  Primitive 97 files its reason
	 under this process, and primitive 131's command 9 reads it back."
	<primitive: 97>
	| why |
	why := Disk doPrimitive: 9 arg1: nil arg2: nil.
	(why isString and: [why notEmpty]) ifFalse: [why := 'no reason was given'].
	^self error: 'the image could not be written: ', why
]
