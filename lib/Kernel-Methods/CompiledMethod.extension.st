"
How big a frame a method runs in (Bugs11 INTERP-8).  1983's frameSize
knew the Alto's two contexts, 12 slots and 32, chosen by the header's
large-frame bit, and the simulator sizes every context it makes from it:
MethodContext class>>sender:receiver:method:arguments:, which every
simulated send activates through, and ContextPart>>activateClosure:
withArgs:, a closure's activation.  The interpreter stopped believing the
bit when methods outgrew it: the compiler states each method's exact frame
in bits the Blue Book never used (header bits 15 to 22 here, 16 to 23 of
the tagged word; ST_HEADER_FRAME_SHIFT in src/interp/interp.h), and
ST_context_slots_for gives a context that many slots and three more,
never fewer than a small context's twelve.  The simulator was never told,
so a method that needs more than 32 slots -- a brace of forty elements,
or fifteen arguments and fifteen temporaries -- ran and answered, but
under runSimulated:, a Debugger step or send and MessageTally the first
push past slot 32 was `subscript is out of bounds: 33', raised in the
process doing the simulating, outside the simulated program.  frameSize
answers what the interpreter allocates: the stated frame and three, at
least twelve; and 1983's twelve or thirty-two where nothing is stated, as
in a method of the Xerox image.  The field is read as the interpreter
reads it, so a header the 1983 code generator made negative (it wrote the
flags 4 to 7 as 4 to 7 less 8, to keep a fifteen-bit SmallInteger) reads
255 here as it reads there.  numStack below, the Debugger's check that a
recompiled method fits the frame it is restarted in, and the Decompiler's
stack follow from it.

How much stack a method has, counted once.

numStack answered 'frameSize - numTemps - numArgs', and numTemps already
counts the arguments -- the same mistake as MethodContext>>restart and for
the same reason.  For BlockClosure>>on:do: it answered 7 where the frame
has 9 slots free.

What the compiler knows about a method and the method does not record --
which slot of which frame holds which name, which characters each send
came from -- is had by compiling the method's source again with the C
compiler, the one that laid out the bytes that run (primitive 228).  The
answer is believed only for a source that compiles to this method's own
header and bytecodes: a method whose source has changed since, or was
decompiled, or was made by the 1983 compiler, gets nil, and a debugger
then shows less rather than something wrong (Bugs07 X-26, X-27).

The C compiler is asked in both of its dialects.  A running image compiles
in the closures dialect, and so did the bootstrap for lib/ and every
#dialect : 'closures' package; but sources/ -- 1983's library, and any
class given on the -bootstrap command line -- is compiled in the Blue Book
dialect, where a block is a blockCopy: send and a BlockContext.  For the
five hundred and more 1983 methods that hold a block only a Blue Book
compile can agree with the bytes, and asking in the closures dialect alone
gave every one of them nil: the Debugger selected nothing in any frame of
inject:into:, detect:ifNone:, a Set's do: or any View, Controller or
Browser method with a block (Bugs08 GUI-9).  A method with no block
compiles the same in both, and the closures dialect is asked first.
"
Extension { #name : 'CompiledMethod' }

{ #category : '*Kernel-Methods-Fixes' }
CompiledMethod >> frameSize [
	"Answer the size of temporary frame needed to run the receiver: the
	 indexed slots the interpreter gives a context of mine.  The frame
	 the compiler states and the interpreter's three spare slots, at
	 least a small context; 1983's two sizes where none is stated.  See
	 the comment above (Bugs11 INTERP-8)."
	| stated |
	stated := (self header bitShift: -15) bitAnd: 255.
	stated = 0 ifTrue: [
		self needsLargeFrame ifTrue: [^LargeFrame].
		^SmallFrame].
	^stated + 3 max: SmallFrame
]

{ #category : '*Kernel-Methods-Fixes' }
CompiledMethod >> numStack [
	"Answer the size of the available stack."
	self isQuick ifTrue: [^0].
	^self frameSize - self numTemps
]

{ #category : '*Kernel-Methods-Fixes' }
CompiledMethod >> recompiledFrom: source in: aClass [
	"What primitive 228 answers for source compiled in aClass -- the
	 Array of eight Compiler class>>primCompile:... describes -- when it
	 compiles to my header and my bytecodes, else nil.  See the comment
	 above."
	(source isString and: [source notEmpty]) ifFalse: [^nil].
	^(self agreesWith: [Compiler
			compileSource: source
			for: aClass
			noPattern: false
			declaringUndeclared: false])
		ifNil: [self agreesWith: [Compiler compileBlueBookSource: source for: aClass]]
]

{ #category : '*Kernel-Methods-Fixes' }
CompiledMethod >> agreesWith: aCompileBlock [
	"The Array of eight that aCompileBlock answers -- a primitive 228
	 compile -- when the method it made has my header and my bytecodes,
	 else nil.  recompiledFrom:in: asks it of each dialect.  See the
	 comment above."
	| answer compiled |
	answer := aCompileBlock on: Error do: [:e | e return: nil].
	(answer isNil or: [answer size < 8]) ifTrue: [^nil].
	compiled := answer at: 1.
	compiled isNil ifTrue: [^nil].
	((compiled objectAt: 1) = (self objectAt: 1)
		and: [compiled endPC = self endPC]) ifFalse: [^nil].
	self initialPC to: self endPC do: [:i |
		(compiled at: i) = (self at: i) ifFalse: [^nil]].
	((answer at: 7) isString and: [(answer at: 8) isString]) ifFalse: [^nil].
	^answer
]
