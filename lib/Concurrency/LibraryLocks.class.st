"
The locks the 1983 library never had.

Eight pieces of state in sources/ are shared by the whole image and written
without any lock, which was correct under a scheduler that never preempts a
process by one of the same priority and is wrong on cores: the Symbol table
(Symbol class>>intern:), the system dictionary (Smalltalk at:put:), the
dependents table (Object>>addDependent:, one IdentityDictionary for every
model in the image), the list of open directories (FileDirectory's
ExternalReferences), the method dictionaries (Behavior>>addSelector:
withMethod:, one per class but written by every worker that compiles), and
the Transcript's entry stream (TextCollector>>nextPutAll:, one WriteStream
on one String, which grows by become: under whoever is writing to it), and
the source files (SourceFiles, whose two streams every compile writes and
every sourceCodeAt: repositions -- see holdingSources:), and what a class
definition writes besides the global: the organizers (ClassOrganizer, three
parallel Arrays replaced one at a time), every class's Set of subclasses
(grown by become: under whoever is adding), and the system change set --
see holdingClasses:.  Each one lost entries when real workers wrote to it
together -- two workers interning the same new string made two Symbols,
which is the worst of them, because a Symbol that is not identical to
itself cannot be found as a selector.

They are serialized here, one Mutex each (a Monitor where the protected
methods send one another), held by the methods in lib/ that replace the
1983 writers.  The locks live in this class rather than in the classes they
guard because a class in sources/ cannot be given a new class variable
from lib/, and a global would be a lock anyone could forget.

The holding... methods run their block without a lock when the lock does
not exist yet.  That is the bootstrap: class initializers run one after
another on one thread before any worker pool exists, and some of them
intern symbols and declare globals before this class's own initializer has
run.  Once it has, the check is never true again, so the check-then-act
that doc/CONCURRENCY.md forbids is not one here -- nothing else runs until
every initializer has.

What the locks prevent first is two WRITERS each seeing the same empty
slot.  Whether a lock's READERS hold it too depends on how its table
changes, and the answer is not the same for every lock.

A 1983 Dictionary or Set that grows copies itself into a bigger object and
become:s it, and that does not give a reader the old table or the new one,
both consistent, as it may seem to: a reader that had read the old
basicSize and computed its probe from it goes on probing the NEW table
with the old arithmetic, and misses a key that is there (Bugs6 DOCS-22).
So Smalltalk's readers hold the globals lock, as its writers do (see
SystemDictionary>>at:ifAbsent: in lib/System), and Object>>dependents
holds the dependents lock while it copies a model's dependents; the
organizers' and the source files' readers hold their locks for reasons
of their own, given in holdingClasses: and holdingSources:.  Smalltalk's
methods run only their own code inside that lock, never a block they
were handed: the lock is a Mutex, which refuses re-entry, and a caller's
block can do anything, including take the Symbol lock, which is ordered
before this one.

Three are read with no lock, each for a reason that is its own.  Symbol
class>>hasInterned:ifTrue:, the fast path of every asSymbol, reads the
Symbol table once into a temporary: growTable puts a complete new table in
place with one store, and a bucket is replaced by a copy and never edited,
so a reader looks in one whole table and one whole bucket, and a name it
misses is looked for again under the lock.  Sends read the method
dictionaries in the VM, not in Smalltalk; why they need no lock is in
lib/Concurrency/Behavior.extension.st.  And a weak dictionary, which its
owner shares with the Finalizer, is read whole by the owner because the
Finalizer puts its rebuilt table in place with one store; see
holdingMourning:.

And the VM puts off its own two errors, OutOfMemory and
RecursionDepthExceeded, while a process is inside one of these sections
(Bugs10 SIDE-20), as it puts them off inside Delay's AccessProtect section
(Bugs10 SIDE-11) and in an unwind block.  Each holding...: method is marked
with primitive 196, a mark that always fails, so that the VM can tell a
process inside a section by a frame on its stack (put_off_frame in
src/interp/interp.c).  An error due there is raised at the first refusal
or activation over the ceiling after the section has returned, with the
lock given back; the section finishes on the room the VM gives such a
frame, which is bounded -- one reserve of the object table, half the depth
allowance -- so a section that runs away inside it is told after all.

Raised inside, the error reached its handler with the lock still held, and
a handler runs on top of the stack it was raised on, before anything
unwinds.  A handler that did what any code does without a thought for
locks -- asSymbol on a new name, Smalltalk at:put:, Transcript show: --
took the same lock again, and a Mutex refuses re-entry: `Mutex is already
held by this process', raised inside the handler, where its own on:do: no
longer guards, so the error the handler was written for was lost under
another.  A recursion that interned a new Symbol at its bottom under `on:
RecursionDepthExceeded do:', the handler interning one more, was refused
so at 3 or 4 depths of 91 around a ceiling of 2000, told inside the
Symbol lock's section; the same with Smalltalk at:put: at 2 to 4; and with
the table filled to within 600 entries of its ceiling, a loop interning a
Symbol a turn, the handler interning one more, at 3 trials of 40, and one
writing a global, the handler writing another, at 9 or 10 (seen first in
Bugs10 SIDE-17's sweeps).  The three Monitors let such a handler in
instead, into a section half done: an organizer with one of its three
arrays replaced, a weak dictionary half grown.

And the order of the windows on the screen (Bugs11 GUI-4; holdingWindows:).
A window opened by a process other than the desktop's -- a notifier for its
error, a browser forked from a do-it -- is scheduled, an addFirst: on a copy
of the scheduled controllers made by compare-and-swap (Bugs10 SIDE-86), and
then drawn by that process, two steps that 1983 never let a process of the
same priority come between, and drawing a notifier is tens of thousands of
bytecodes.  Six processes failing together had their notifiers scheduled in
one order and drawn in another, and drawn into each other: in 30 rounds of
six, 15 left a screen that the schedule's order did not give, and in 11 of
those no notifier was whole on top, while a click goes to the first
scheduled window that holds it.  A process other than the desktop's holds
this lock from the scheduling to the end of the drawing
(ControlManager>>scheduleActiveNoTerminate:), so the windows such processes
open are drawn whole, one after another, in the order they are scheduled.
The desktop's own process does not take it, and its search, which walks the
schedule each pass, never waits on it.  It is one of these because its
section runs code that is not the library's own -- a window's display, an
inspector's printString of whatever it shows -- and a process that fails
there must give it back before its notifier, which takes it too, is opened.

These ten and AccessProtect, and no other lock, because these are the
locks code takes without asking for one: interning, a global, the
Transcript, a compile, a weak dictionary's at:put:.  A lock that belongs
to an object the program holds -- a SharedQueue's, a Promise's, a Mutex of
its own -- is one it takes by name, and a runaway inside its critical: is
told where it is, as it always was; so is one in a lock of a subsystem's
own (the Finalizer's, the REST loader's, TonelSource's), taken only by
that subsystem's own sends.  The mark costs a failed primitive per
section, and the frame is looked for only when an error is about to be
raised.

And a process that stops to wait for the person -- in a notifier, or for
the interrupt key -- holds none of the ten while it waits: it gives back
whichever it holds before its notifier is built (releaseHeldBeforeWaiting,
Bugs10 SIDE-92 and SIDE-97).  A stopped process runs no ensure:, so a lock
it stopped inside was held for as long as the notifier was open, by the
Transcript's writers, the weak dictionaries' and the Finalizer, the
dependents table's, and the desktop with them.
"
Class {
	#name : 'LibraryLocks',
	#superclass : 'Object',
	#classVars : [
		'Classes',
		'Dependents',
		'Mourning',
		'Files',
		'Globals',
		'Methods',
		'Sources',
		'Symbols',
		'Transcript',
		'Windows'
	],
	#category : 'Concurrency'
}

{ #category : 'class initialization' }
LibraryLocks class >> initialize [
	"LibraryLocks initialize"
	Symbols := Mutex new.
	Globals := Mutex new.
	Dependents := Mutex new.
	Files := Mutex new.
	Methods := Mutex new.
	Transcript := Mutex new.
	Sources := Monitor new.
	Classes := Monitor new.
	Mourning := Monitor new.
	Windows := Mutex new
]

{ #category : 'holding' }
LibraryLocks class >> holdingTranscript: aBlock [
	"Evaluate aBlock holding the lock on the Transcript's entry stream."
	<primitive: 196>
	^Transcript isNil ifTrue: [aBlock value] ifFalse: [Transcript critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingTranscriptUnlessHeld: aBlock [
	"Evaluate aBlock holding the lock on the Transcript, or without taking
	 it when the active process holds it already.

	 For TextCollectorView>>release, which takes the lock so that a view
	 is not torn down while a writer is telling it of an entry (Bugs10
	 SIDE-85; see that method).  A view released from inside such a
	 telling, by a dependent of the same TextCollector told before it, is
	 released by the process that holds the lock, which a Mutex would
	 refuse; nothing is lost by going on, since only that process can be
	 telling the view anything, and the view, told after, finds itself
	 released.  `owner == me' is safe to ask for the reason readingGlobals:
	 gives.  Not marked 196, for the reason it gives too."
	| me |
	me := Processor activeProcess.
	(me notNil and: [Transcript notNil and: [Transcript owner == me]])
		ifTrue: [^aBlock value].
	^self holdingTranscript: aBlock
]

{ #category : 'holding' }
LibraryLocks class >> releaseHeldBeforeWaiting [
	"Give back every one of these locks that the active process holds, and
	 answer how many it held.  Sent by a process that is about to stop and
	 wait for the person at the screen -- in a notifier for an error
	 nobody handled, a halt or a notify:, or for the interrupt key --
	 before its notifier is built (Bugs10 SIDE-92 and SIDE-97).

	 A stopped process runs nothing -- no ensure: and no ifCurtailed: runs
	 until it is ended or let go -- so a lock it stopped inside stayed
	 held for as long as its notifier was open, and every process that
	 needed the lock waited for the person.  Three of these sections run
	 code that is not the library's own, and so fail in the ordinary way.
	 The Transcript's runs each dependent's update: when an entry is told,
	 and the drawing of the entry in the Transcript's window, and it ran
	 the do: of the collection nextPutAll: is given until SIDE-98 moved
	 that out: `Transcript show: 3', the commonest slip there is, failed
	 inside it with `do:' not understood, and every
	 other write to the Transcript waited, and so did the closing of the
	 Transcript's window, whose view is released under the lock (SIDE-85);
	 done in a workspace the failed write was the desktop's own process,
	 the notifier went on in a new one, and that process's first write to
	 the Transcript, or a click on close in the Transcript's window,
	 waited for the stopped one, after which the desktop answered nothing,
	 the notifier that could have ended it included (SIDE-92).  The weak
	 dictionaries' runs the keys' hash and = (WeakKeyDictionary>>at:put:,
	 removeKey:ifAbsent:, a grow's re-adds): a key whose = or hash failed
	 or halted held every weak dictionary's writers in the image, and the
	 Finalizer, whose removal of a dead key takes the same lock, so nothing
	 was mourned anywhere while the notifier was open, and a failure so in
	 the desktop's own process held the lock the same way (SIDE-97).  And
	 the dependents table's runs the = of the
	 object removeDependent: is given, which 1983's remove:ifAbsent: asks
	 of every dependent: a failing = held every changed: in the image,
	 the desktop's included, and the notifier itself could not open,
	 since a window's views are made dependents of their models under the
	 same lock, which refused the stopped process as a re-entry and sent
	 it to primitiveError: with the lock still held (found with SIDE-97).
	 The other six run only the library's own code, but a section of
	 theirs that fails -- a changes file that cannot be written, a bug of
	 ours -- stops in the same place and holds the same way.  So every
	 lock is given back, not a list of those whose sections are known to
	 fail: a stopped process holds none of them, as the interrupt key
	 already promises for the process it stops (UserInterrupt, Bugs10
	 GUI-8).

	 Before the notifier is built, not after.  Building it is code like
	 any other, which takes these locks without asking -- the dependents
	 lock for every view it makes -- and a Mutex refuses the process that
	 holds it.

	 Given back, not kept for later.  A process the person abandons is
	 unwound from outside, and the ensure: of Mutex>>critical:, and of
	 Monitor>>critical:, asks whether this process is still the owner
	 before it releases anything, so no lock is given back twice, or from
	 under the process that took it next.  One the person proceeds goes on
	 with the rest of its section without the lock, since the debugger's
	 proceed cuts the stack back to the failed frame and runs nothing of
	 the frames it drops: what is left of a failed write to the Transcript
	 is interleaved with the other writers', and what is left of a weak
	 dictionary's at:put: runs beside the Finalizer.  That is the price of
	 a proceed through an error inside one of these sections, which is
	 broken already; the price of holding was every other process.

	 This is for a process that stops.  One that waits for the person and
	 comes back -- a confirm: or a request: made in a Transcript
	 dependent's update: -- goes on with its section, and keeps the lock
	 while the question is open; TextCollector's comment says why it is
	 not given back there (Bugs10 SIDE-98).

	 `owner == me' is safe to ask for the reason readingGlobals: gives; the
	 nil locks are the bootstrap's, before the initializer has run.  One
	 send per lock, and no collection of them made to loop over, since
	 this runs where an error is already being reported.

	 And the finalization process's work, which is not a lock but is held
	 the same way, goes to a new process when the process stopping is the
	 finalization process (Finalizer class>>handOverBeforeWaiting, Bugs10
	 SIDE-102): a halt in a weak key's hash, met by the rebuild at the end
	 of a drain, stopped it in a notifier, nothing was mourned anywhere
	 while the notifier was open, and closing it ended finalization for
	 the rest of the run.  Here because every way of stopping to wait for
	 the person comes through here first; after the locks, because the
	 Finalizer is looked up, Kernel-Finalization loading after this
	 package, and the lookup takes the globals lock.  Not counted in the
	 answer, which is the locks'.  A wait for the person that comes back
	 -- confirm:, a menu, a wait for a click -- hands the work on as well,
	 from the wait itself, and gives back no lock (Bugs10 SIDE-104)."
	| count finalizer |
	count := 0.
	(Transcript notNil and: [Transcript releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Mourning notNil and: [Mourning releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Dependents notNil and: [Dependents releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Globals notNil and: [Globals releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Symbols notNil and: [Symbols releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Methods notNil and: [Methods releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Files notNil and: [Files releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Sources notNil and: [Sources releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Classes notNil and: [Classes releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	(Windows notNil and: [Windows releaseIfHeldByActiveProcess]) ifTrue: [count := count + 1].
	finalizer := Smalltalk at: #Finalizer ifAbsent: [nil].
	finalizer isNil ifFalse: [finalizer handOverBeforeWaiting].
	^count
]

{ #category : 'holding' }
LibraryLocks class >> holdingMethods: aBlock [
	"Evaluate aBlock holding the lock on every method dictionary."
	<primitive: 196>
	^Methods isNil ifTrue: [aBlock value] ifFalse: [Methods critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingSymbols: aBlock [
	"Evaluate aBlock holding the lock on the Symbol table.

	 Marked 196, as every holding...: method here is, so that the VM puts
	 its own errors off to the end of the section (Bugs10 SIDE-20; see the
	 class comment): told inside, a handler that interned a Symbol was
	 refused by this lock as a re-entry."
	<primitive: 196>
	^Symbols isNil ifTrue: [aBlock value] ifFalse: [Symbols critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingGlobals: aBlock [
	"Evaluate aBlock holding the lock on Smalltalk's entries."
	<primitive: 196>
	^Globals isNil ifTrue: [aBlock value] ifFalse: [Globals critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> readingGlobals: aBlock [
	"Evaluate aBlock holding the lock on Smalltalk's entries, or without
	 taking it when the active process holds it already.

	 For Smalltalk's readers, and only for blocks of their own that read
	 the table -- never a caller's block (Bugs07 KERNB-2).  A reader runs
	 inside a writer in one ordinary case: 1983's Dictionary>>grow, sent
	 from the middle of a declaration, copies the table with `self
	 associationsDo:', and Smalltalk's associationsDo: is a reader.  The
	 lock is a Mutex and refuses re-entry, so without this the first
	 declaration that grew the table raised.  Nothing is lost by it: the
	 lock keeps OTHER processes' writes out, and the process holding it
	 is the only one that can be writing.

	 Asking the Mutex for its owner is safe for this one question even
	 though the answer to it can be stale in general: no process but
	 this one ever makes this process the owner or stops it being one,
	 so `owner == me' is true exactly while this process holds it.

	 Not marked 196 as the holding...: methods are (Bugs10 SIDE-20): a
	 process that holds the lock runs the block inside the frame of the
	 holdingGlobals: that took it, which is marked, and one that does not
	 takes it through holdingGlobals:; before that it holds nothing."
	| me |
	me := Processor activeProcess.
	(me notNil and: [Globals notNil and: [Globals owner == me]])
		ifTrue: [^aBlock value].
	^self holdingGlobals: aBlock
]

{ #category : 'holding' }
LibraryLocks class >> holdingWindows: aBlock [
	"Evaluate aBlock holding the lock on the order of the windows on the
	 screen: a window's scheduling and its drawing by a process other than
	 the desktop's (Bugs11 GUI-4; the class comment)."
	<primitive: 196>
	^Windows isNil ifTrue: [aBlock value] ifFalse: [Windows critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingDependents: aBlock [
	"Evaluate aBlock holding the lock on the dependents table."
	<primitive: 196>
	^Dependents isNil ifTrue: [aBlock value] ifFalse: [Dependents critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingFiles: aBlock [
	"Evaluate aBlock holding the lock on the open-directory list."
	<primitive: 196>
	^Files isNil ifTrue: [aBlock value] ifFalse: [Files critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingSources: aBlock [
	"Evaluate aBlock holding the lock on the source files -- SourceFiles,
	 the .sources and .changes streams every compile writes and every
	 sourceCodeAt: reads.

	 One FileStream each, shared by the whole image, and every use of one
	 moves its position: setToEnd, write, readOnly to log a method;
	 position:, nextChunk to read one back.  Eight workers compiling at
	 once interleaved all of that in one stream -- `no writing allowed'
	 when one flipped it readOnly under another, and source pointers that
	 named somebody else's text (Bugs5 FILES-2).

	 A Monitor, not a Mutex, because condenseChanges holds it while it
	 reads and writes every changed method; reentrant for any scheduled
	 process, which is everything that runs it."
	<primitive: 196>
	^Sources isNil ifTrue: [aBlock value] ifFalse: [Sources critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingClasses: aBlock [
	"Evaluate aBlock holding the lock on what a class definition writes
	 besides the global: every ClassOrganizer -- SystemOrganization and
	 each class's own -- every class's Set of subclasses, and the system
	 change set.

	 Metaclass>>name:inEnvironment:subclassOf:... declares the global
	 under the Globals lock and then, with no lock at all, classifies the
	 class in SystemOrganization, adds it to its superclass's subclasses
	 and tells Smalltalk changes.  Eight workers defining fifty classes
	 each under one superclass lost 14-125 of the 400 subclasses and
	 205-229 of the 400 organizer entries every run, printed
	 SubscriptOutOfBounds from the organizer, and one run in six looped
	 for ever on a nil read out of a half-replaced array (Bugs6 KERNB-1).
	 Two REST services loading on their first requests is this case.

	 One lock for the three, because one definition writes all three and
	 nothing else orders them.  A Monitor, not a Mutex: the organizer's
	 methods send one another (classify:under: sends addCategory:,
	 removeElement: and removeCategory:) and each takes the lock for
	 itself, so that every entry is safe whoever sends it.  Readers take
	 it too -- the three arrays are replaced one at a time, and a reader
	 between two of the replacements indexes one array by the other's
	 stops.  Held only inside those methods, never across a whole
	 definition: a definition also compiles, and compiling takes the
	 Methods and Sources locks, which would otherwise have to be ordered
	 against this one.

	 Unlocked, too, while there is no active process.  The bootstrap's
	 last phases -- the subclass graph, every class's organization, the
	 system organization -- run after this class's initializer, each on a
	 bare context that is no Process, and a Monitor tells re-entry from a
	 second process by asking which process is in it: with nobody there
	 it takes the second entry for a second process and waits on a lock
	 it holds itself.  With no process there is nobody else either, which
	 is the same argument as the nil lock above; and nothing runs without
	 a process once the image is up."
	<primitive: 196>
	^(Classes isNil or: [Processor activeProcess isNil])
		ifTrue: [aBlock value]
		ifFalse: [Classes critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> holdingMourning: aBlock [
	"Evaluate aBlock holding the lock on every weak-keyed dictionary's
	 table: what WeakKeyDictionary>>at:put: and removeKey:ifAbsent: take,
	 and what the Finalizer takes through removeMourned: and
	 finishMourning.

	 The second writer to a WeakKeyDictionary is the system.  When a key
	 dies the collector queues the association and the finalization
	 process, on another worker at userInterruptPriority, sends it mourn,
	 which is `container removeKey: key' -- into a dictionary whose owner
	 may be inside at:put:, growing or rehashing it.  The two walks lost
	 each other's updates: associations whose key was dead stayed in the
	 array after their one mourn (the ephemeron bit is cleared when it is
	 queued, so they were never queued again) and held the dead key
	 strongly for ever -- six per cent of twenty thousand on eight
	 workers, none on one (Bugs6 OM-6).  doc/CONCURRENCY.md leaves
	 unsynchronised collections to their owner, but an owner cannot lock
	 against a process it cannot see, so the dictionary's writers and the
	 mourning take one lock here.  A Monitor, because grow re-adds through
	 the same methods.  The same for WeakIdentityKeyDictionary, which is
	 not a WeakKeyDictionary and had no lock at all.

	 Readers are not held, for a reason of this lock's own; the class
	 comment says which locks' readers are held, and why.  Mourning used
	 to edit the table in place -- a nil, then the rest of the cluster
	 swapped back one entry at a time -- and a reader probing for a live
	 key further down stopped at the nil and answered absent (Bugs07
	 FIXES-4).  The Finalizer's removal now builds a new table and puts
	 it in place with one store, and the readers in
	 lib/Collections-Weak-Compat read the table once, so a reader sees one
	 whole table or the other.

	 One lock for every weak dictionary means nothing slow is done under
	 it.  A mourn holds it for one store, the mark on its entry, and the
	 marked entries are taken out of each table once per drain of the
	 Finalizer, in one rebuild; removing them one at a time, each walking
	 its cluster, stalled the owner's writes for minutes on eight workers
	 (Bugs07 FIXES-2)."
	<primitive: 196>
	^(Mourning isNil or: [Processor activeProcess isNil])
		ifTrue: [aBlock value]
		ifFalse: [Mourning critical: aBlock]
]

{ #category : 'holding' }
LibraryLocks class >> isHoldingMourning [
	"Whether the active process holds the weak dictionaries' lock, or
	 runs where holdingMourning: takes none: the bootstrap, a bare
	 context.

	 For WeakKeyDictionary>>finishMourning, which runs the program's code
	 inside holdingMourning: only when its owner will not stop writing,
	 and asks after it whether a halt in that code gave the lock back
	 (releaseHeldBeforeWaiting) and a proceed went on without it, before
	 it puts a table in place that a write made meanwhile would be lost
	 from (Bugs10 SIDE-105).  Exact for the asker, as Monitor>>
	 isHeldByActiveProcess says."
	^Mourning isNil
		or: [Processor activeProcess isNil
		or: [Mourning isHeldByActiveProcess]]
]
