"
What the exception machinery asks of a context.

isHandlerContext and isUnwindContext read the method's primitive number,
which the 1983 CompiledMethod>>primitive already answers correctly for this
VM's header encoding -- BlockClosure>>value reads back as 201.

return: and resume: are the two things Smalltalk cannot say about itself.
"
Extension { #name : 'ContextPart' }

{ #category : '*Kernel-Exceptions' }
ContextPart >> isHandlerContext [
	"Marked by BlockClosure>>on:do:, and not already handling something."
	^self method primitive = 199 and: [self handlerIsActive]
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> handlerIsActive [
	"on:do: keeps this in its third temporary; see the comment there."
	^(self tempAt: 3) == true
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> handlerIsActive: aBoolean [
	self tempAt: 3 put: aBoolean
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> isUnwindContext [
	"Marked by BlockClosure>>ensure: and >>ifCurtailed:."
	^self method primitive = 198
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> return: aValue [
	"Complete the send that made me, answering aValue, and abandon
	 everything I called -- running, first, every ensure: and ifCurtailed:
	 block in the frames abandoned, innermost first.

	 Primitive 246 cuts the stack straight back to me, and the frames
	 between used to go without their unwind blocks: `mutex critical: [me
	 return: 9]' answered 9 and left the Mutex held for ever (Bugs08
	 INTERP-15).  Exception>>return: always unwound before it came here
	 (Bugs5 KERN-2); a generator, an early exit through a saved
	 thisContext or a ported debugger's `return value' did not.  Pharo's
	 return: unwinds the same way.  A block already run is disarmed, so
	 the exception's own unwind and this one do not run it twice.

	 Mine as well, when I am an ensure: or ifCurtailed: frame myself
	 (Bugs09 INTERP-2): return: ends me too, so my block is abandoned with
	 the rest -- Pharo's return: is `sender resume:', which unwinds up to
	 my sender.  The walk stopped before me, and `[[thisContext sender
	 return: 5] ensure: [log add: #ens]] value' answered 5 with the block
	 neither run nor disarmed, the one frame INTERP-15's fix passed over."
	self runUnwindBlocksStoppingAt: self sender.
	^self primReturn: aValue
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> primReturn: aValue [
	"return: without the unwind blocks: primitive 246 alone."
	<primitive: 246>
	^self primitiveFailed
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> resume: aValue [
	"Carry on where I stopped, as though the send I was waiting on had
	 answered aValue, after running every ensure: and ifCurtailed: block
	 in the frames above me, innermost first, as return: does and for the
	 same reason (Bugs08 INTERP-15): `[ctx resume: 5] ensure: [...]' never
	 ran its ensure block.

	 The primitive refuses a context that is no longer on the stack, which
	 is what an exception resumed after its handler returned would be."
	self runUnwindBlocksAbove.
	^self primResume: aValue
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> primResume: aValue [
	"resume: without the unwind blocks: primitive 247 alone."
	<primitive: 247>
	^Error new signal: 'that context has already returned'
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> runUnwindBlocksAbove [
	"Run the unwind block of every ensure: and ifCurtailed: frame between
	 the running context and me, innermost first, as Exception>>unwindTo:
	 does: what resume: and restartAndJump leave, since I go on running."
	^self runUnwindBlocksStoppingAt: self
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> runUnwindBlocksStoppingAt: aContext [
	"Run the unwind block of every ensure: and ifCurtailed: frame from the
	 running context out to aContext, which is me or my sender, innermost
	 first -- and only if I am on the running stack: a context that has
	 returned is refused by the jump after this anyway, and a walk looking
	 for one would run every unwind block to the bottom of the process."
	| ctx unwind |
	ctx := thisContext.
	[ctx == self] whileFalse: [
		ctx := ctx sender.
		ctx isNil ifTrue: [^self]].
	unwind := thisContext findNextUnwindUpTo: aContext.
	[unwind isNil] whileFalse: [
		unwind runUnwindBlock.
		unwind := unwind findNextUnwindUpTo: aContext]
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> restartAndJump [
	"Begin this activation again from its first bytecode, keeping the
	 arguments it already has, and carry on in it -- after running every
	 ensure: and ifCurtailed: block in the frames above me, which the
	 restart abandons, as return: and resume: do (Bugs09 INTERP-2).  This
	 was primitive 251 alone, and a method restarted from inside an
	 ensure: never ran it: Exception>>retry unwinds before it comes here,
	 but a retry helper or a ported `thisContext restart' did not.  Pharo's
	 restart runs them too.

	 Not called restart: MethodContext>>restart is a 1983 method that
	 resets a frame for the Debugger to resume separately, and this does
	 both at once."
	self runUnwindBlocksAbove.
	^self primRestartAndJump
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> primRestartAndJump [
	"restartAndJump without the unwind blocks: primitive 251 alone.  The
	 simulator takes 251 by its number (doPrimitive:receiver:args:)."
	<primitive: 251>
	^self primitiveFailed
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> restartWithReceiver: anObject [
	"restartAndJump, but running anObject in place of the receiver this
	 activation was made with.

	 Field six is a MethodContext's receiver: InstructionStream declares
	 sender and pc, ContextPart adds stackp, and MethodContext adds method,
	 receiverMap and receiver.  Exception>>retryUsing: is the caller and the
	 reason -- an on:do: activation's receiver is its protected block, so
	 swapping that field and restarting the frame is retry with a different
	 block, which is what ANSI asks retryUsing: to be.

	 A frame marked by on:do: is always a method activation, since on:do: is
	 a method and findNextHandlerContext answers nothing else; anything else
	 is refused rather than written, because field six of a BlockContext is
	 its home and overwriting that loses the frame a ^ returns from."
	(self isKindOf: MethodContext) ifFalse: [
		^self error: 'only a method activation can be restarted with a new receiver'].
	self instVarAt: 6 put: anObject.
	^self restartAndJump
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> cannotReturn: aResult [
	"The VM sends this when a block tries to return from a method that has
	 already returned.  Until now nothing implemented it, so the VM stopped
	 quietly and kept the value."
	^Error new signal: 'return from a method that has already returned'
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> closure [
	"The closure this context is running, or nil for a plain method.
	 InstructionStream declares sender and pc, ContextPart adds stackp, and
	 MethodContext adds method, receiverMap and receiver -- so field five is
	 the one Xerox called receiverMap and never used, which is where the VM
	 keeps closureOrNil."
	^self instVarAt: 5
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> homeContext [
	"The method activation a ^ in me would return from.

	 A Blue Book block's is its home, a field of its own: its field five
	 is its starting pc, not a closure, and the walk below sent
	 outerContext to a SmallInteger.  Nothing asked a BlockContext until
	 the VM sent aboutToReturn:through: for a Blue Book block's ^ through
	 an ensure: (Bugs10 INTERP-5)."
	| ctx |
	(self isKindOf: BlockContext) ifTrue: [^self home].
	ctx := self.
	[ctx closure isNil] whileFalse: [ctx := ctx closure outerContext].
	^ctx
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> findNextHandlerContext [
	"The next frame outwards marked by on:do:, or nil.

	 The primitive is Squeak's and is an optimisation only: the body below
	 does the same walk a send at a time, and asks each method for its
	 primitive number through three more sends.  Without the primitive this
	 is slower and not different."
	<primitive: 197>
	| ctx |
	ctx := self sender.
	[ctx isNil] whileFalse: [
		ctx method primitive = 199 ifTrue: [^ctx].
		ctx := ctx sender].
	^nil
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> findNextUnwindUpTo: aContext [
	"The next frame outwards marked by ensure: or ifCurtailed:, stopping at
	 aContext.  Squeak's primitive 195, and an optimisation only."
	<primitive: 195>
	| ctx |
	ctx := self sender.
	[ctx isNil or: [ctx == aContext]] whileFalse: [
		ctx isUnwindContext ifTrue: [^ctx].
		ctx := ctx sender].
	^nil
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> aboutToReturn: aResult through: firstUnwindContext [
	"The VM found an ensure: between a returning block and its home.
	 Run every unwind action between here and the home -- there may be
	 several nested -- and only then let the return finish."
	| home unwind |
	home := self homeContext.
	unwind := firstUnwindContext.
	[unwind isNil] whileFalse: [
		unwind runUnwindBlock.
		unwind := unwind findNextUnwindUpTo: home].
	^home return: aResult
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> runUnwindBlock [
	"An ensure: frame keeps its unwind block in its FIRST temporary: it is
	 the method's only argument, and a method's arguments come first.

	 It disarms itself, because more than one path can pass through the
	 same frame on the way out -- an exception unwinding to a handler and
	 then a non-local return through what is left -- and an ensure: block
	 that ran twice would close the file twice.  Nilling the temporary is
	 what the isNil guard above was always for.

	 An ifCurtailed: frame whose receiver has already returned is
	 disarmed and its block not run: the receiver was not curtailed.
	 ensure: disarms its own frame on the way out normally, but the block
	 an ifCurtailed: frame holds must not run there at all, so its frame
	 stays armed for the store and the return after `self value' -- and a
	 process terminated on one of those two bytecodes, or unwound there by
	 a handler's return, ran the curtail block for a receiver that had
	 finished: `[self commit] ifCurtailed: [self rollBack]' rolled back
	 what had committed, once in eight terminates of a tight loop on four
	 workers (Bugs08 KERNB-1).  Pharo's ifCurtailed: keeps a flag the
	 unwinder reads; the frame's own pc is that flag here (see
	 hasReturnedFromCurtailedReceiver), so there is no window between
	 the return and the setting of it.

	 That question is not asked of a frame that sends this to itself
	 (Bugs10 SIDE-22).  ensure:'s normal path is `thisContext
	 runUnwindBlock', so a frame that is this activation's sender as well
	 as its receiver is an ensure: frame whose block has returned and that
	 asks for its unwind block to run -- an ifCurtailed: frame never sends
	 this -- and the answer could only be no.  Asked anyway, it cost
	 hasReturnedFromCurtailedReceiver's two `compiledMethodAt:
	 #ifCurtailed:', a method dictionary looked up through 1983's at:,
	 at:ifAbsent: and findKey:ifAbsent: with their blocks, about 3.9 us
	 each on one worker, against 0.45 us for `Array new: 1': 200,000
	 `[i] ensure: [i]' took 1525 ms where `[i] ifCurtailed: [i]' took
	 193, and every lock in the library leaves through ensure:'s normal
	 path -- Semaphore>>critical: once, Mutex>>critical: twice (its own
	 and release's), Monitor>>critical: three times, so a million `m
	 critical: [i]' took 27 s.  Asked only on the other paths now -- an
	 exception's unwinding, a non-local return, a terminate, each of
	 which sends this from another frame -- where an ifCurtailed: frame
	 can be what is being unwound."
	| block |
	block := self tempAt: 1.
	block isNil ifTrue: [^nil].
	"Disarmed by a compare-and-swap, not a read then a write: two
	 workers unwinding the same frame three bytecodes apart could both
	 read the block and both run it (Bugs6 KERNB-13).  The first
	 temporary is slot 7 -- after a MethodContext's six named fields."
	(self compareAndSwapSlot: 7 from: block to: nil) ifFalse: [^nil].
	thisContext sender == self ifFalse: [
		self hasReturnedFromCurtailedReceiver ifTrue: [^nil]].
	^block value
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> hasReturnedFromCurtailedReceiver [
	"Whether I am an activation of BlockClosure>>ifCurtailed: or
	 BlockContext>>ifCurtailed: whose receiver has returned to me
	 normally.

	 Read from where I stand in the method, which is `self value' and
	 then the store and the return.  The value send is the first send:
	 before my pc reaches the end of it the receiver has not begun; with
	 my pc at the end of it the receiver is running -- a frame above me,
	 and my stack holding my temporaries alone -- until its answer is
	 pushed onto my stack, and from then on, as from any pc after it, it
	 has returned.  The send is found in the method rather than counted,
	 so a recompiled ifCurtailed: is read as it is; an activation of any
	 other method, or of an ifCurtailed: since replaced, answers false,
	 and its block runs as before.

	 Both ifCurtailed:s, the closure's and the Blue Book dialect's: they
	 are the same five bytecodes, marked 198 alike, and runUnwindBlock
	 takes either.  Only the closure's was asked for, so a BlockContext's
	 curtailed block -- every block a class file named on the -bootstrap
	 line compiles, and the harnesses' doIts -- still ran when its frame
	 was unwound on the store or the return after `self value' had
	 answered: the rollback of work that completed, which Bugs08 KERNB-1
	 closed for closures alone (Bugs09 KERNB-3)."
	| m stream byte end |
	m := self method.
	(m == (BlockClosure compiledMethodAt: #ifCurtailed:)
		or: [m == (BlockContext compiledMethodAt: #ifCurtailed:)])
			ifFalse: [^false].
	(pc isNil or: [stackp isNil]) ifTrue: [^false].
	stream := InstructionStream on: m.
	(stream scanFor: [:b | b >= 176 or: [b between: 131 and: 134]])
		ifFalse: [^false].
	byte := m at: stream pc.
	end := stream pc + (byte >= 176
		ifTrue: [1]
		ifFalse: [byte = 132 ifTrue: [3] ifFalse: [2]]).
	^pc > end or: [pc = end and: [stackp > m numTemps]]
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> isPastFirstSend [
	"Whether my pc is beyond my method's first send -- the question
	 Mutex>>waitFor: and Semaphore>>waitAndMark: are written so that it
	 can be asked: each sends wait and nothing before it, so a process
	 stopped there with its pc past that send, and not taken off the
	 semaphore, has been given it."
	| bounds |
	pc isNil ifTrue: [^false].
	bounds := self firstSendBounds.
	^bounds notNil and: [pc >= (bounds at: 2)]
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> firstSendBounds [
	"Where my method's first send is: an Array of the pc of its first
	 bytecode and the pc just past it, or nil if the method sends
	 nothing.  A short send is one byte, 131 and 133 two, 132 three."
	| stream byte |
	stream := InstructionStream on: self method.
	(stream scanFor: [:b | b >= 208 or: [b between: 131 and: 134]])
		ifFalse: [^nil].
	byte := self method at: stream pc.
	^Array
		with: stream pc
		with: stream pc + (byte >= 208
			ifTrue: [1]
			ifFalse: [byte = 132 ifTrue: [3] ifFalse: [2]])
]

{ #category : '*Kernel-Exceptions' }
ContextPart >> backUpToFirstSend [
	"If my pc is just past my method's first send, set it back onto that
	 send, so that I make the send again when I next run, and answer
	 true; otherwise change nothing and answer false.  Whatever the send
	 left on my stack is the caller's to put right.

	 For a frame of Mutex>>waitFor: or Semaphore>>waitAndMark: that a
	 stop took out of its wait and that is to wait again (Bugs08 SCHED-4,
	 see Process>>backUpWaitIn:on:): the Semaphore the interrupted wait
	 left as its answer is the receiver the send started with, so with
	 the pc back on the send the frame waits again where it waited
	 before, and isPastFirstSend goes on telling whether it has been
	 given the lock."
	| bounds |
	pc isNil ifTrue: [^false].
	bounds := self firstSendBounds.
	(bounds notNil and: [pc = (bounds at: 2)]) ifFalse: [^false].
	pc := bounds at: 1.
	^true
]
