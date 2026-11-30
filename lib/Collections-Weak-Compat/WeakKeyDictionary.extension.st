"
A weak-keyed dictionary that the Finalizer never edits under its readers.

Pharo's WeakKeyDictionary is a Dictionary of WeakKeyAssociations, and each
association, when its key dies, asks the dictionary to remove it -- from
the finalization process, which runs on whatever worker is free at the
moment the collector queues it.  So the dictionary has a second writer its
owner cannot see, and two things follow from that.

Its writers have to be serialised against that one.  The owner inside
at:put:, growing the table, and the Finalizer removing an entry from it
lost each other's updates, and a dead key stayed in the array, held
strongly, for ever (Bugs6 OM-6).  Every method here that writes the table
holds LibraryLocks class>>holdingMourning:, and so does the Finalizer's
removal.  The caller's blocks run outside it.  The lock is one for every
weak dictionary in the image, so nothing is done under it that takes
longer than one walk of one table: a mourn marks its entry, and the
entries one drain of the Finalizer marked are taken out together when it
ends, by one rebuild of the table (removeMourned:, Bugs07 FIXES-2).  The
rebuild asks the live keys for their hashes outside the lock, and takes
the lock only to put its table in place if nothing it found a home for
has moved, looking again if something has; and a key whose hash fails is
kept where it stands instead of ending the rebuild with every dead entry
still in the table (finishMourning, Bugs10 SIDE-103 and SIDE-105); a key
whose hash writes the dictionary each time it is asked makes the rebuild
give up until the next, rather than look for ever (Bugs10 SIDE-108).

And its readers have to be safe from it, which no lock the owner could
take would make them (Bugs07 FIXES-4).  Pharo removes an entry by nilling
its slot and then moving the later entries of the cluster back one swap:
at a time, in the live table; an owner probing for a key further down
that cluster -- a key held strongly the whole time -- reached the freed
slot before the entry had moved into it, stopped at the nil and answered
absent, one read in five while a neighbour was mourned on another worker.
So the Finalizer does not edit the table anyone may be reading.  It
builds a new one without the dead entries and puts it in place with one
store: a reader sees the table from before the removal or the table from
after it, never one in between.  And the readers read the table ONCE.  Pharo's
at:ifAbsent: probes `array' in scanFor: and then indexes `array' again
with the answer, and a table put in place between the two would be
indexed with a slot found in the other -- an absent answer, or another
key's value.  Every reader below takes the table into a temporary and
probes and indexes that one; valuesDo: and the select:/reject: shortcuts
walk the table they took, where Pharo's re-read it at every index.  What
the owner itself writes it writes in place, as any Dictionary does: its
own reads come after its own writes, and a dictionary it shares with its
other processes is its to lock (doc/CONCURRENCY.md).

WeakIdentityKeyDictionary is a sibling of this class, not a subclass, and
has the same methods with identity in place of equality; see there.
"
Extension { #name : 'WeakKeyDictionary' }

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> at: key put: anObject [
	"Set the value at key to be anObject.  If key is not found, create a
	new entry for key and set is value to anObject. Answer anObject."

	| index assoc |
	LibraryLocks holdingMourning: [
		index := self findElementOrNil: key.
		assoc := array at: index.
		assoc isNil
			ifTrue: [self atNewIndex: index put: ((WeakKeyAssociation key: key value: anObject) container: self)]
			ifFalse: [
				"An entry mourned in the drain that is running stays in the
				 table until the drain ends, and is dropped then with
				 whatever was stored into it; a key put again in the
				 meantime -- an equal one, since the mourned key itself
				 is gone -- gets an entry of its own (Bugs07 FIXES-2)."
				assoc container == self
					ifTrue: [assoc value: anObject]
					ifFalse: [array at: index put: ((WeakKeyAssociation key: key value: anObject) container: self)]]].
	^ anObject
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> at: key update: updateBlock initial: initBlockOrValue [
	"Pharo's writes the table itself, outside the lock the other writers
	 hold, and with a plain Association, which would hold its key
	 strongly in a dictionary that promises not to.  Through at:put:,
	 with the caller's blocks run outside the lock."
	| assoc |
	assoc := self associationOf: key in: array.
	assoc isNil
		ifTrue: [self at: key put: initBlockOrValue value]
		ifFalse: [self at: key put: (updateBlock value: assoc value)]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> removeKey: key ifAbsent: aBlock [
	"Remove key (and its associated value) from the receiver. If key is not in
	the receiver, answer the result of evaluating aBlock. Otherwise, answer
	the value externally named by key.

	 The owner's removal, in place and under the lock; aBlock outside it.
	 The gap is closed by vacate:in:, one look at each entry after it,
	 and not by Pharo's fixCollisionsFrom:, which probes each of them
	 again from its home: a cluster thousands long made one removal cost
	 seconds, with the lock every weak dictionary's writers share held
	 throughout (Bugs07 FIXES-2)."
	| found |
	found := LibraryLocks holdingMourning: [ | index assoc |
		index := self findElementOrNil: key.
		assoc := array at: index.
		assoc isNil ifFalse: [
			self vacate: index in: array.
			tally := tally - 1].
		assoc].
	^found isNil
		ifTrue: [aBlock value]
		ifFalse: [found value]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> removeAll [
	"Under the lock: a table replaced beside the Finalizer's rebuild would
	 be replaced again by the rebuild, with every entry back in it."
	LibraryLocks holdingMourning: [super removeAll]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> rehash [
	"Under the lock, as removeAll."
	LibraryLocks holdingMourning: [super rehash]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> compact [
	"Under the lock, as removeAll."
	LibraryLocks holdingMourning: [super compact]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> removeMourned: anAssociation [
	"Take anAssociation out of me, for the Finalizer, whose key has died
	 -- once the drain that is mourning it has ended.  It is marked, by
	 belonging to no dictionary any more, and I am given to the Finalizer
	 to be sent finishMourning when the drain is over, which takes out of
	 my table every entry so marked at once.

	 Bugs07 FIXES-2.  Taken out one at a time, each removal walked the
	 rest of its cluster -- Pharo's fixCollisionsFrom: probes every entry
	 in it again from its home slot -- while the owner's next write waited
	 on the lock; a collection that had found thirty thousand dead keys
	 in a table near its growth threshold left clusters nine thousand
	 slots long, every removal cost seconds, and the write that would
	 have grown the table and broken them up was the one waiting.  Eight
	 workers stalled for minutes where one finished in five seconds.  Now
	 a mourn is two stores and the table is rebuilt once per drain, so the
	 owner waits at most for one rebuild.  The mark is made under the
	 lock, which is held for that one store: at:put: looks at it and then
	 stores into the association, and a mark between the two would drop
	 the owner's value with the entry."
	LibraryLocks holdingMourning: [anAssociation container: nil].
	Finalizer afterMourning: self
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> finishMourning [
	"Take out of my table every entry mourned since the last time, for
	 the Finalizer at the end of a drain: into a new table of the same
	 size, put in place with one store, so that a reader sees the old
	 table or the new one and never one being changed (Bugs07 FIXES-4).
	 The rest keep their associations, and the table its size, which
	 Pharo's never shrinks either.

	 A live key whose hash fails does not stop the rebuild (Bugs10
	 SIDE-103).  The rebuild asks every live key for its hash, and the
	 first that raised ended it, with the table as it was: the entries
	 the drain had marked stayed in it, each holding its dead key and its
	 value strongly -- the mark had used up the key's one mourn -- and
	 counted in size; the next death in the dictionary marked one more
	 and failed on the same key, and so on for as long as the key's hash
	 failed, a line on standard error each time and the dead entries
	 never taken out.  Now the dead entries go whatever the live keys'
	 hashes do.  An entry whose key's hash fails is kept, in the slot it
	 held: its key cannot be looked up while its hash fails, by this or
	 by any probe, and wherever it stands it is enumerated and counted as
	 before, and stands in no other key's way, since every other entry is
	 placed after it, probing from its own home.  Should the hash answer
	 again later, the entry is found from that home only if nothing has
	 moved between the two; rehash puts it right.  A hash that answers
	 no slot of the table once divided -- a Float, a nil -- is taken as
	 one that fails, so that nothing done under the lock below can.  Said
	 once per rebuild on standard error, as the Finalizer says a failure
	 of its own, with how many keys failed and the class of the first.

	 And the hashes are asked for outside the lock (Bugs10 SIDE-103 and
	 SIDE-105).  The lock is every weak dictionary's in the image, and a
	 hash is the program's code: a slow one held every weak dictionary's
	 writers for as long as it took, and a halt in one stopped the
	 Finalizer in a notifier with the lock given back (SIDE-97) and the
	 rebuild half done, to be finished without the lock if proceeded --
	 over a table the owner may have written meanwhile, whose writes the
	 rebuild's store then threw away.  SIDE-103 found the homes before it
	 took the lock, beside a copy of what stood in each slot, but found
	 them again under the lock for an entry put in place or moved since,
	 by the owner's at:put: or removeKey: or a grow's new table: a key
	 the owner put between the two, whose hash halted there, stopped the
	 Finalizer inside the lock as before, and a key put while the
	 notifier was open, in a slot the rebuild had passed, was lost when
	 it was proceeded (SIDE-105).  So the lock is taken only to look: if
	 every live entry still stands where a home was found for it, in a
	 table of the size it was found for, the new table is built from
	 those homes and put in place with nothing of the program's run
	 (homesOf:stillIn:, rebuild:from:); if not, the lock is let go, the
	 homes of what has changed are found outside it, and the rebuild
	 looks again.

	 An owner that writes all the time can change the table between
	 every look and the next, so after three looks that found it
	 changed, the fourth and any after it find under the lock the homes
	 of what changed since the last -- the entries written in that short
	 gap, whose hashes the owner's at:put: asked under the same lock a
	 moment before -- and then ask whether this process holds the lock
	 still, and whether the table is as it was.  A halt there gives the
	 lock back before its notifier opens, and a proceeded one goes on
	 without it; it finds the lock not its own, puts nothing in place and
	 looks again, so nothing written meanwhile is thrown away.  A
	 question asked there, a wait and not a stop, holds the lock until it
	 is answered (SIDE-104 says why).

	 And a key whose own hash writes this dictionary each time it is
	 asked is not looked at for ever (Bugs10 SIDE-108).  Every look asks
	 the entries it has no home for yet, and a key whose hash, from the
	 second time it is asked, puts a new key of its own kind -- whose
	 hash at:put: asks once, harmlessly -- puts one at every look: the
	 next look has the new key to ask, which puts another, and the
	 rebuild looked for ever, the finalization process held in it and
	 the dictionary growing a key a look; a probe whose keys stopped
	 after three hundred puts had all three hundred made by one rebuild.
	 (A key whose hash puts a key of another kind is asked once per
	 table, and the look after has only the new key to ask.)  Nobody but
	 this process writes the table while it holds the lock, so from the
	 fourth look on a table that has changed under the asking while the
	 lock is still this process's was changed by the hashes just asked,
	 and no number of looks would end it: the rebuild gives up, leaving
	 the dead entries where they are, as marked, for this dictionary's
	 next rebuild -- the next drain that mourns one of its keys -- and
	 says so on standard error.  It does not ask to be finished again
	 at the end of this drain, which would be the same loop one level
	 up (Finalizer class>>finishMourning takes what is waiting until
	 nothing is).  A table of another size is asked again under the lock
	 from the fourth look on as well, its hashes being the ones the grow
	 asked under the same lock a moment before: a grow at every look --
	 the hashes of keys like these, each putting a key whenever the
	 table is asked again -- would otherwise never reach the question.

	 WeakIdentityKeyDictionary's needs none of this: its homes come from
	 identityHash, which is the VM's and neither fails nor stops."
	| taken homes failure failedClass home ask looks done failed written |
	home := [:assoc :size | | slot |
		slot := [self homeOf: assoc key in: size]
			on: AnyFailure
			do: [:e |
				failure isNil ifTrue: [
					failure := e.
					failedClass := assoc key class].
				0].
		(slot class == SmallInteger and: [slot >= 0 and: [slot <= size]])
			ifTrue: [slot]
			ifFalse: [
				failure isNil ifTrue: [
					failure := slot class.
					failedClass := assoc key class].
				0]].
	"A home for every live entry of table that has none yet for the slot
	 it stands in: taken holds what stood in each slot when its home was
	 found, homes the home, for a table of taken's size."
	taken := homes := #().
	ask := [:table | | size |
		size := table size.
		taken size = size ifFalse: [
			taken := Array new: size.
			homes := Array new: size].
		1 to: size do: [:index | | each |
			each := table at: index.
			(each notNil and: [each container == self and: [(taken at: index) ~~ each]]) ifTrue: [
				homes at: index put: (home value: each value: size).
				taken at: index put: each]]].
	looks := 0.
	written := false.
	[ask value: array.
	 looks := looks + 1.
	 done := LibraryLocks holdingMourning: [ | table known |
		table := array.
		known := taken size = table size and: [self homesOf: table stillIn: taken].
		(known not and: [looks > 3]) ifTrue: [
			ask value: table.
			known := LibraryLocks isHoldingMourning
				and: [array == table
				and: [self homesOf: table stillIn: taken]].
			"Changed while the lock is still mine: by the hashes just asked
			 (Bugs10 SIDE-108; the comment above)."
			written := known not and: [LibraryLocks isHoldingMourning]].
		known ifTrue: [failed := self rebuild: table from: homes].
		known or: [written]].
	 done] whileFalse.
	written ifTrue: [
		^self reportOnStandardError:
			'st2026: the hash of a key of a WeakKeyDictionary wrote the dictionary',
			' each time its dead entries were to be taken out; they are kept',
			' until its next rebuild'].
	failed > 0 ifTrue: [
		self reportOnStandardError:
			'st2026: ',
			(failure isBehavior
				ifTrue: ['a hash answering a ', failure name]
				ifFalse: [failure class name]),
			' in the hash of ', failed printString,
			' key(s) of a WeakKeyDictionary, a ', failedClass name,
			' first, as its dead entries were taken out: ',
			(failure isBehavior
				ifTrue: ['no slot of its table']
				ifFalse: [failure messageText ifNil: ['<no message>']]),
			'; each such entry is kept in the slot it held']
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> homesOf: table stillIn: taken [
	"Whether every live entry of table stands in the slot taken has it
	 in: whether finishMourning has found a home for each where it
	 stands.  Under the lock, and nothing of the program's is run (Bugs10
	 SIDE-105)."
	1 to: table size do: [:index | | each |
		each := table at: index.
		(each notNil and: [each container == self and: [(taken at: index) ~~ each]])
			ifTrue: [^false]].
	^true
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> rebuild: table from: homes [
	"Put in place a new table holding table's live entries, and answer
	 how many of them had no home: first those, each in the slot it held,
	 the entries whose key's hash failed (home 0); then the rest, each
	 from the home homes has for its slot.  For finishMourning, under the
	 lock; nothing of the program's is run, and nothing here can fail,
	 every home being a slot of the table (Bugs10 SIDE-105)."
	| size fresh kept failed |
	size := table size.
	fresh := Array new: size.
	kept := 0.
	failed := 0.
	1 to: size do: [:index | | each |
		each := table at: index.
		(each notNil and: [each container == self and: [(homes at: index) = 0]]) ifTrue: [
			fresh at: index put: each.
			failed := failed + 1]].
	1 to: size do: [:index | | each from |
		each := table at: index.
		(each notNil and: [each container == self]) ifTrue: [
			from := homes at: index.
			from > 0 ifTrue: [
				fresh at: (self emptySlotFrom: from in: fresh) put: each.
				kept := kept + 1]]].
	array := fresh.
	tally := kept + failed.
	^failed
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> emptySlotFrom: home in: table [
	"The first empty slot of a probe that starts at home in table, which
	 has one."
	| size index |
	size := table size.
	index := home.
	[(table at: index) == nil] whileFalse: [index := index \\ size + 1].
	^index
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> homeOf: key in: tableSize [
	"The slot key's probe starts at, in a table of tableSize slots: scanFor:'s."
	^key hash \\ tableSize + 1
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> associationOf: key in: table [
	"key's association in table, or nil.  scanFor:'s probe, over the one
	 table the caller read, answering what it found there rather than
	 where."
	| size start element |
	size := table size.
	start := self homeOf: key in: size.
	start to: size do: [:index |
		(element := table at: index) == nil ifTrue: [^nil].
		element key = key ifTrue: [^element]].
	1 to: start - 1 do: [:index |
		(element := table at: index) == nil ifTrue: [^nil].
		element key = key ifTrue: [^element]].
	^nil
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> vacate: index in: table [
	"Empty slot index of table and close the gap, as Knuth's Algorithm R
	 does: walk on through the cluster from the hole, and move back into
	 the hole each entry whose home slot does not lie cyclically after
	 the hole and at or before where the entry stands -- the hole moving
	 to where that entry was.  Each entry is looked at once, where
	 Pharo's fixCollisionsFrom: probes every one of them again from its
	 home.

	 Every home is found first, into an Array made before anything
	 changes, and only then is the slot emptied (Bugs10 SIDE-34).  The
	 walk emptied the slot and then asked each entry after it for its key
	 and its home -- sends, at any of which the VM can raise an
	 OutOfMemory or a RecursionDepthExceeded -- so an error there left the
	 cluster cut by the empty slot and every entry behind the cut that its
	 probe reaches only across it unfindable: a key gone from at: and a
	 second at:put: of it making a second entry, in fifteen of 123
	 removals from a WeakKeyDictionary swept around a call ceiling.
	 HashedCollection>>closeGapAt:'s order (Bugs10 SIDE-26): after the
	 homes, nothing here allocates, activates or can be refused."
	| size count at homes k hole home |
	size := table size.
	count := 0.
	at := index \\ size + 1.
	[at ~= index and: [(table at: at) ~~ nil]] whileTrue: [
		count := count + 1.
		at := at \\ size + 1].
	count = 0 ifTrue: [^table at: index put: nil].
	homes := Array new: count.
	k := 0.
	at := index.
	[k < count] whileTrue: [
		k := k + 1.
		at := at \\ size + 1.
		homes at: k put: (self homeOf: (table at: at) key in: size)].
	"From here on nothing allocates, activates or can be refused."
	table at: index put: nil.
	hole := index.
	at := index.
	k := 0.
	[k < count] whileTrue: [
		k := k + 1.
		at := at \\ size + 1.
		home := homes at: k.
		(hole < at
			ifTrue: [home <= hole or: [home > at]]
			ifFalse: [home <= hole and: [home > at]])
			ifTrue: [
				table at: hole put: (table at: at).
				table at: at put: nil.
				hole := at]]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> at: key ifAbsent: aBlock [
	"Answer the value associated with the key or, if key isn't found,
	answer the result of evaluating aBlock.

	 Probed in the table read once; see the comment at the top."
	| assoc |
	assoc := self associationOf: key in: array.
	^assoc isNil
		ifTrue: [aBlock value]
		ifFalse: [assoc value]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> at: key ifPresent: aBlock [
	"Probed in the table read once; see the comment at the top."
	| assoc |
	assoc := self associationOf: key in: array.
	^assoc isNil
		ifTrue: [nil]
		ifFalse: [aBlock cull: assoc value]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> associationAt: key ifAbsent: aBlock [
	"Probed in the table read once; see the comment at the top."
	| assoc |
	assoc := self associationOf: key in: array.
	^assoc isNil
		ifTrue: [aBlock value]
		ifFalse: [assoc]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> associationAt: key ifPresent: aBlock [
	"Probed in the table read once; see the comment at the top."
	| assoc |
	assoc := self associationOf: key in: array.
	^assoc isNil
		ifTrue: [nil]
		ifFalse: [aBlock cull: assoc]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> includesKey: key [
	"Probed in the table read once; see the comment at the top."
	^(self associationOf: key in: array) ~~ nil
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> valuesDo: aBlock [
	"Over the table read once.  Pharo's read the size of one table and
	 indexed whichever was in place at each step."
	tally = 0 ifTrue: [^self].
	array do: [:each | each == nil ifFalse: [aBlock value: each value]]
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> select: selectBlock thenCollect: collectBlock [
	"Pharo's shortcut, over the table read once, as valuesDo:."
	| newDictionary |
	newDictionary := self copyEmpty.
	self associationsDo: [:assoc |
		(selectBlock value: assoc value) ifTrue: [
			newDictionary at: assoc key put: (collectBlock value: assoc value)]].
	^newDictionary
]

{ #category : '*Collections-Weak-Compat' }
WeakKeyDictionary >> reject: rejectBlock thenCollect: collectBlock [
	"Pharo's shortcut, over the table read once, as valuesDo:."
	| newDictionary |
	newDictionary := self copyEmpty.
	self associationsDo: [:assoc |
		(rejectBlock value: assoc value) ifFalse: [
			newDictionary at: assoc key put: (collectBlock value: assoc value)]].
	^newDictionary
]
