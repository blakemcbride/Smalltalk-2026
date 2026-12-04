"
The simulator, taught closures.

ContextPart is the Smalltalk machine written in Smalltalk: step decodes the
next bytecode of a context with the context as the client, and the client
does what the interpreter would.  It is what the Debugger's `step' and
`send' run, and what ContextPart class>>runSimulated: and its tallies run.
1983 had no closures, and nothing taught it them.  The dispatch raised
`unusedBytecode' at the first 143 -- the first block in the method being
stepped (Bugs07 GUI-5) -- and behind that the simulator had no way to make
a closure, nothing to run one with, and no idea where a ^ inside one goes.

Making one.  The five instructions lib/Kernel-Methods/InstructionStream
now decodes are implemented here as the interpreter implements them in
src/interp/interp.c: a new Array, empty or filled from the stack; a
temporary read, stored or popped through the vector a frame slot holds;
and a BlockClosure of the outer context, the pc just past the instruction
and the copied values off the stack, after which the simulation jumps past
the body, which is inline in the method.

Running one.  BlockClosure>>value and its relatives are primitives, and
the simulator tries a primitive by running it for real -- doPrimitive:
plants the number in a template method and sends it.  For a closure that
is the wrong thing twice over: the block would run outside the simulation,
so `send' could never step into it; and a ^ inside it would return from
its home, which is a simulated context on no real stack.  So 201 to 206,
221 and 222 build the activation the interpreter's ST_activate_closure
builds -- a MethodContext of the home method's size, the closure in its
fifth field (the one 1983 called receiverMap), the arguments and then the
copied values as its first temporaries, pc at the closure's start and the
stack pointer just above them -- and the simulation goes on inside it.

Returning from one.  A closure's activation is a MethodContext, so 1983's
`self home sender' sent a ^ inside a block back to the block's caller.  A
^ in a closure returns from the method the closure was written in: its
home is found by following each closure's outerContext out, as
return_value does; a home that is no longer on the stack gets
cannotReturn:, and an ensure: frame between here and the home gets
aboutToReturn:through:, both sent within the simulation, exactly as the
interpreter sends them.  The end of a block (125) returns to its caller,
which is MethodContext>>blockReturnTop beside this file.

And a ^ in a Blue Book block -- a BlockContext, every block of the 1983
library and of a method compileBlueBookSource: made -- goes the same way
(Bugs11 INTERP-4).  The interpreter's return_value has walked to such a
block's home since Bugs10 INTERP-5, but the simulator kept 1983's `return:
value to: self home sender', which unwinds nothing: under runSimulated:
and the Debugger's step an ensure: or ifCurtailed: between the block and
its home was dropped without its block running, so `m critical: [^x]'
left the Mutex held by the debugging process where the run frees it; and
a home that had already returned has a nil sender here, so the jump sent
push: to nil in the process doing the simulating, outside the program,
where the run sends cannotReturn: inside it.  The walk is the closure's
with the block's home field for the home, which is what the interpreter
reads.

A Blue Book block is run as the interpreter runs it too (Bugs11 INTERP-5).
1983 simulated 81, value and its relatives, by BlockContext>>pushArgs:
from: on the block itself: the BlockContext that was valued became the
running frame, its stack emptied and its sender set to the caller.  The
interpreter activates a fresh copy each time (copy_block_for_activation
in src/interp/prim.c), which is what makes a Blue Book block re-entrant,
and a simulation that does not has the same block running twice in one
frame: a recursive block -- `fact value: n - 1' inside fact, a walk that
recurses through collect: -- reset its own running frame under the
caller's half-made expression, and the simulation went wrong silently,
nil with a report where the run answers 120.  `[thisContext] value == b'
was true simulated and false run.  And pushArgs:from:'s check of the
count was `self error:' sent by the simulator's own code, so a wrong
count raised in the process doing the simulating, outside the program,
where the run fails the primitive and its fallback raises inside it,
where an on: Error do: of the program sees it.  So 81 activates a copy
of the block -- its home, starting pc and argument count, in a
BlockContext of its size -- and fails, as the primitive does, for a
count that is not the block's.  82, valueWithArguments:, which 1983 ran
for real -- the block's body on the simulating process's own stack,
unstepped, a ^ in it refused there as from a dead home -- goes the same
way after the primitive's check that the arguments are an Array.

Two more primitives are not run for real, for the same reason as the
closures.  246 and 247 (ContextPart>>primReturn: and primResume:, which
return: and resume: send once they have run the unwind blocks between) are
how an exception handler leaves -- Exception>>return:, resume: and every
on:do: that answers a value end in one of them -- and run for real they
refuse a context that is not on the real stack, which every simulated one
is not.  Here they cut the simulated stack back and push the value, which
is what they do to a real one.

Nor is 251, restartAndJump, which is how an exception's retry and
retryUsing: start their handler's frame again.  Run for real it refuses a
context that is not on the real stack, so a retry failed in the
simulation, `a primitive has failed' (Bugs07 X-26).  Here it cuts the
simulated stack back to the frame and restarts it as MethodContext>>
restart does, temporaries nil.

What a frame keeps when it is left (Bugs11 SIDE-9).  The interpreter's
do_return, and leave_for under a jump, make the sender and pc of the frame
being left nil -- the Blue Book's nilContextFields -- and touch nothing
else: its arguments, temporaries and stack stay as they were, and so do
the frames a ^ or a jump unwinds through.  1983's return: value to:, and
the cut-back of 246, 247 and 251 above, sent releaseTo:, which nilled
every slot of every frame from the one left down to the one reached.  A
Blue Book block reads its home's temporaries in the home itself, so one
whose home had returned read their last values run and nil simulated:
for `make | t | t := 5. ^[t + 1]', `make value' answers 6 run and was
`+' not understood by nil under runSimulated: and the Debugger's step.
return:to: is restated to clear what do_return clears, and the three
jumps what leave_for clears.  A closure copies what it reads or reads it
through a vector the frame points at, and was never affected.

What is still run for real is what 1983 ran for real: every other
primitive.  A process primitive (a Semaphore's wait, a Process's suspend)
therefore acts on the process doing the simulating, as it does in 1983
and in Pharo: stepping over `Processor activeProcess suspend' suspends
the Debugger's process, not the one being debugged.

Where a simulation ends.  runSimulated: ran the block on top of its
caller's own frame, so an exception the block did not handle was looked
for in the real frames below, and a handler found there ran inside the
simulation and returned through them -- emptying frames that were still
running and simulating the rest of the caller's program after them
(Bugs07 X-26).  The simulation now stands on a frame of its own with no
sender, as Pharo's does: it ends when that frame is returned to, and
nothing below it is reached.  An exception the block leaves unhandled is
unhandled inside the simulation.  And completeCallee:, which runs a
callee until it returns -- the Debugger's `step' over a send -- stopped
when the simulation unwound past the frame it was completing, as when the
callee's exception was handled below it, and then stepped that frame,
which was no longer on the stack; it answers the frame the simulation
reached instead, and the Debugger goes on from there.

And it stops short of two places where the callee's own course is run for
real (Bugs10 GUI-10): the unhandled default action of an Error, and the
opening of a notifier by halt, halt: or notify:.  Both end in NotifierView
class>>openContext:label:contents:, whose last line, `Processor
activeProcess suspend', is a process primitive.  So it suspended the
Debugger's own process, which is the desktop's, in the middle of `step'.
The desktop went on in a new process behind a notifier whose stack was the
debugged process's.  The Debugger still showed the stepped frame at its
send, with the send half done: its receiver and argument popped, the
callee's frames above it.  `proceed' there resumed that frame with nothing
pushed for the send's answer, so `t := n foo' popped the slot below the
stack and t read back as `Smalltalk'.  An unhandled error is the most
ordinary thing to step over.  completeCallee: now answers the frame that
would do it, at its first bytecode, and the Debugger shows it on top of the
stack.  What went wrong is below it, and `proceed' lets the error go on for
real in the debugged process, which opens its notifier and stops there.

And until now NO primitive ran, closures or not.  tryPrimitiveFor: opened
with a `fast check' that the method's flags were under 4 --
`(method objectAt: 1) > 0' -- which on the Alto, where the header was a
fifteen-bit SmallInteger with the flags at its top, was true exactly when
bit 14 was clear.  Here the header is a sixty-three-bit SmallInteger and is
never negative, so every method looked primitive-free and every primitive
was simulated by its Smalltalk fallback: `3 + 4' went to SmallInteger>>+'s
`super +', the LargeInteger arithmetic, which itself adds SmallIntegers,
and the simulation never came back -- `ContextPart runSimulated: [3 + 4]'
was still going after two hundred million bytecodes, and a Debugger `step'
over any arithmetic hung the desktop.  The flags are what the next line
already read; the fast check is gone.

And the way 1983 ran a primitive for real was to write its number into a
literal of one of five template methods in Object, flush the method cache
and send the template.  Those five methods are every process's, so two
processes simulating at once on two workers each wrote the other's number
there between the write and the send -- the class-variable scratch space
that every class in this system has to give up (doc/CONCURRENCY.md).  The
number now goes into a copy of the template, made for the call, which is
run with withArgs:executeMethod: (primitive 188); nothing shared is
written, and the method cache is left alone.
"
Extension { #name : 'ContextPart' }

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> pushNewArrayOfSize: arraySize [
	"Simulate 138 without its top bit: a vector of arraySize nils, which
	 is how a temporary shared with a block starts."
	self push: (Array new: arraySize)
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> pushConsArrayWithElements: numElements [
	"Simulate 138 with its top bit: an Array of the top numElements values
	 of the stack, deepest first -- a brace array, {a. b}."
	| array |
	array := Array new: numElements.
	numElements to: 1 by: -1 do: [:i | array at: i put: self pop].
	self push: array
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> pushRemoteTemp: remoteTempIndex inVectorAt: tempVectorIndex [
	"Simulate 140: push the temporary at remoteTempIndex (zero-based) of
	 the vector in my temporary tempVectorIndex (zero-based)."
	self push: ((self tempAt: tempVectorIndex + 1) at: remoteTempIndex + 1)
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> storeIntoRemoteTemp: remoteTempIndex inVectorAt: tempVectorIndex [
	"Simulate 141: store the top of the stack into a temporary held in a
	 vector, leaving it on the stack."
	(self tempAt: tempVectorIndex + 1) at: remoteTempIndex + 1 put: self top
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> popIntoRemoteTemp: remoteTempIndex inVectorAt: tempVectorIndex [
	"Simulate 142: pop the top of the stack into a temporary held in a
	 vector."
	(self tempAt: tempVectorIndex + 1) at: remoteTempIndex + 1 put: self pop
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> pushClosureCopyNumCopiedValues: numCopied numArgs: numArgs blockSize: blockSize [
	"Simulate 143: push a BlockClosure whose body is the next blockSize
	 bytes, and go on after the body.  The copied values are the top
	 numCopied of the stack, deepest first.  startpc is one-relative, as
	 pc is, and is where pc stands now -- just past the instruction."
	| closure |
	closure := BlockClosure basicNew: numCopied.
	closure instVarAt: 1 put: self.
	closure instVarAt: 2 put: pc.
	closure instVarAt: 3 put: numArgs.
	numCopied to: 1 by: -1 do: [:i | closure at: i put: self pop].
	self push: closure.
	self jump: blockSize
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> activateClosure: aClosure withArgs: arguments [
	"Answer the context aClosure runs in when I send it value with
	 arguments, built as the interpreter's ST_activate_closure builds it;
	 or #primitiveFail where that primitive fails.

	 The stack pointer is raised over the copied values BEFORE they are
	 stored (Bugs08 OM-4).  setSender:... leaves it at the home method's
	 temporary count, which for a block nested in another block is often
	 less than the arguments and copied values together, and a
	 collection marks a context only as far as its stack pointer and
	 nils every slot above it: a collection between the stores and the
	 raise -- by another worker, or by a process that preempted this one
	 -- took the values already stored, and the simulated block read nil
	 for them (`subscript is out of bounds: 1' from a temporary vector,
	 `Simulated message * not understood' from a copied number)."
	| outer numCopied context |
	(aClosure isKindOf: BlockClosure) ifFalse: [^#primitiveFail].
	arguments size = aClosure numArgs ifFalse: [^#primitiveFail].
	outer := aClosure outerContext.
	(outer isKindOf: MethodContext) ifFalse: [^#primitiveFail].
	numCopied := aClosure basicSize.
	context := MethodContext new: outer method frameSize.
	context
		setSender: self
		receiver: outer receiver
		method: outer method
		arguments: arguments.
	"pc, stackp and the closure: fields 2, 3 and 5."
	context instVarAt: 3 put: arguments size + numCopied.
	1 to: numCopied do: [:i |
		context at: arguments size + i put: (aClosure at: i)].
	context instVarAt: 2 put: aClosure startpc.
	context instVarAt: 5 put: aClosure.
	^context
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> activateBlock: aBlockContext withArgs: arguments [
	"Answer the context the Blue Book block aBlockContext runs in when I
	 send it value with arguments: a copy of it, as the interpreter's
	 primitives 81 and 82 make one, with the arguments pushed and me for
	 its sender; or #primitiveFail where they fail, for a count that is
	 not the block's, so that the method's fallback runs within the
	 simulation.  Never the block itself, which may be running already
	 (Bugs11 INTERP-5; see the comment above).  Field five is the
	 block's starting pc, which BlockContext has no accessor for."
	| activation |
	arguments size = aBlockContext numArgs ifFalse: [^#primitiveFail].
	activation := (BlockContext new: aBlockContext basicSize)
		home: aBlockContext home
		startpc: (aBlockContext instVarAt: 5)
		nargs: aBlockContext numArgs.
	^activation pushArgs: arguments from: self
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> doPrimitive: primitiveIndex receiver: receiver args: arguments [
	"Simulate a primitive method whose index is primitiveIndex.  The
	 simulated receiver and arguments are given as arguments to this
	 message.  If successful, push result and return resuming context,
	 else ^#primitiveFail.

	 1983's, with the closure primitives and the two that move between
	 contexts done within the simulation rather than for real, and a Blue
	 Book block valued in a copy of itself (Bugs11 INTERP-5); see the
	 comment above.  And with 84 and 188, perform:withArguments: and
	 withArgs:executeMethod:, which are sends rather than computations:
	 run for real, the whole callee ran on the simulating process's own
	 stack, outside the simulation, so a ^ in a block it was handed had
	 no home it could find (`return from a method that has already
	 returned') and an Error it raised skipped every simulated on:do:
	 (Bugs08 INTERP-8).  83 was already simulated as a send; 84 now is
	 too, and 188 activates the method within the simulation, each after
	 the checks the primitive makes, failing where it fails."

	| numberArguments primitiveMethod value |
	primitiveIndex = 251 ifTrue: [^self simulateRestartOf: receiver].
	((primitiveIndex between: 201 and: 205)
		or: [primitiveIndex = 221 or: [primitiveIndex = 222]])
			ifTrue: [^self activateClosure: receiver withArgs: arguments].
	primitiveIndex = 206 ifTrue: [
		(arguments size = 1 and: [arguments first class == Array])
			ifFalse: [^#primitiveFail].
		^self activateClosure: receiver withArgs: arguments first].
	(primitiveIndex = 246 or: [primitiveIndex = 247]) ifTrue: [
		^self simulateJumpTo: receiver answering: arguments first
			resuming: primitiveIndex = 247].
	(primitiveIndex = 80 and: [receiver isKindOf: ContextPart])
		ifTrue: [^self push:
					((BlockContext new: receiver size)
						home: receiver home
						startpc: pc + 2
						nargs: arguments first)].
	(primitiveIndex = 81 and: [receiver isMemberOf: BlockContext])
		ifTrue: [^self activateBlock: receiver withArgs: arguments].
	(primitiveIndex = 82 and: [receiver isMemberOf: BlockContext]) ifTrue: [
		(arguments size = 1 and: [arguments first class == Array])
			ifFalse: [^#primitiveFail].
		^self activateBlock: receiver withArgs: arguments first].
	"83, perform: and perform:with:..., through 84's check of the count
	 (Bugs09 INTERP-3).  It was sent with no check at all, so a perform:
	 with the wrong count ran inside the simulation where the real
	 primitive fails: too many arguments went into the callee's
	 temporaries and `3 perform: #yourself with: 1 with: 2' answered 3,
	 too few left them nil and `3 perform: #+' raised another error than
	 the run's -- stepping over a faulty perform: hid the very error being
	 debugged."
	primitiveIndex = 83
		ifTrue: [^self
					simulatePerform: arguments first
					to: receiver
					withArguments: (arguments copyFrom: 2 to: arguments size) asArray].
	primitiveIndex = 84 ifTrue: [
		^self simulatePerform: arguments first to: receiver
			withArguments: (arguments at: 2)].
	primitiveIndex = 188 ifTrue: [
		^self simulateExecute: (arguments at: 2) for: receiver
			withArguments: arguments first].
	numberArguments := arguments size.
	"Six, not four: the compiler is primitive 228, of five arguments and
	 six, and it is how anything is compiled at run time -- refused here,
	 `Compiler evaluate:' under runSimulated: and a Debugger step over
	 anything that compiles ran the fallback's `a primitive has failed'
	 inside the simulation and 23 more errors after it (Bugs10 INTERP-1)."
	numberArguments > 6 ifTrue: [^#primitiveFail].
	"A template of this call's own; see the comment above."
	primitiveMethod := (TryPrimitiveMethods at: numberArguments + 1) copy.
	primitiveMethod
		literalAt: 2
		put: ((primitiveMethod literalAt: 2) bitAnd: -256) + primitiveIndex.
	value := receiver
		withArgs: arguments asArray
		executeMethod: primitiveMethod.
	value == #primitiveFail
		ifTrue: [^value]
		ifFalse: [^self push: value]
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> send: selector to: rcvr with: args super: superFlag [
	"Simulate the send of selector to rcvr with args, from the class above
	 my method's when superFlag.  1983's, with its end changed: when no
	 class has the selector, the interpreter sends rcvr doesNotUnderstand:
	 with a Message, inside the running process, where an `on:
	 MessageNotUnderstood do:' handles it and a class's own
	 doesNotUnderstand: -- a proxy, a forwarding wrapper -- answers it.
	 1983 raised `Simulated message ... not understood' in the process
	 doing the simulating instead, outside the simulation, so neither
	 could be run or stepped (Bugs08 INTERP-3).  The doesNotUnderstand: is
	 simulated now, looked up from the class the failed lookup started
	 at, as the interpreter does it; only doesNotUnderstand: itself not
	 understood is the simulator's own error, as it is the interpreter's.

	 The Message carries its arguments as an Array, as the interpreter's
	 does (send_does_not_understand in src/interp/interp.c).  args is
	 what 1983's send:super:numArgs: collected them into, an
	 OrderedCollection, and handed on as it came it made a simulated
	 doesNotUnderstand: differ from a run one: a forwarding proxy's
	 `^target perform: aMessage selector withArguments: aMessage
	 arguments', which answers when run, was refused under runSimulated:
	 and the Debugger's step with `perform:withArguments: takes an Array
	 of arguments' (Bugs09 INTERP-1)."
	| class meth val |
	class := superFlag
		ifTrue: [(self method literalAt: self method numLiterals) value superclass]
		ifFalse: [rcvr class].
	[class == nil] whileFalse: [
		(class includesSelector: selector) ifTrue: [
			meth := class compiledMethodAt: selector.
			val := self tryPrimitiveFor: meth receiver: rcvr args: args.
			val == #primitiveFail ifFalse: [^val].
			^self activateMethod: meth withArgs: args receiver: rcvr class: class].
		class := class superclass].
	selector == #doesNotUnderstand: ifTrue: [
		^self error: 'Simulated message doesNotUnderstand: not understood'].
	^self
		send: #doesNotUnderstand:
		to: rcvr
		with: (Array with: (Message selector: selector arguments: args asArray))
		super: superFlag
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> simulatePerform: selector to: receiver withArguments: anArray [
	"Primitive 84, perform:withArguments:, sent from me: the send, within
	 the simulation.  Fails, as the primitive does, for something that is
	 not an Array, or a count that is not the method's; a selector nothing
	 understands takes any count, since doesNotUnderstand: does."
	| class |
	anArray class == Array ifFalse: [^#primitiveFail].
	class := receiver class.
	[class isNil or: [class includesSelector: selector]]
		whileFalse: [class := class superclass].
	(class notNil
		and: [(class compiledMethodAt: selector) numArgs ~= anArray size])
			ifTrue: [^#primitiveFail].
	^self send: selector to: receiver with: anArray super: false
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> simulateExecute: aMethod for: receiver withArguments: anArray [
	"Primitive 188, withArgs:executeMethod:, sent from me: aMethod run on
	 receiver within the simulation, its own primitive first as a send's
	 would be.  Fails, as the primitive does, for something that is not
	 an Array, a method that is not a CompiledMethod, or a count that is
	 not the method's."
	| value |
	(anArray class == Array
		and: [(aMethod isKindOf: CompiledMethod)
		and: [aMethod numArgs = anArray size]])
			ifFalse: [^#primitiveFail].
	value := self tryPrimitiveFor: aMethod receiver: receiver args: anArray.
	value == #primitiveFail ifFalse: [^value].
	^self
		activateMethod: aMethod
		withArgs: anArray
		receiver: receiver
		class: receiver class
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> tryPrimitiveFor: method receiver: receiver args: arguments [
	"Simulate a primitive method, method for the receiver and arguments
	 given as arguments to this message.  Answer resuming the context if
	 successful, else answer the symbol, #primitiveFail.  1983's without
	 the Alto's sign test; see the comment above."
	| flag primIndex |
	(flag := method flags) < 5 ifTrue: [^#primitiveFail].
	flag = 5 ifTrue: [^self push: receiver].
	flag = 6 ifTrue: [^self push: (receiver instVarAt: method numTempsField + 1)].
	(primIndex := method primitive) = 0 ifTrue: [^#primitiveFail].
	^self doPrimitive: primIndex receiver: receiver args: arguments
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> simulateJumpTo: aContext answering: value resuming: resuming [
	"Primitives 246 and 247, sent from me to aContext: return value from
	 aContext to its sender, or (resuming) carry on in aContext as though
	 the send it was waiting on had answered value.  Everything above goes,
	 as it does from a real stack.  Fails, as they do, unless aContext is
	 on my stack -- and, for a return, unless it has a sender to return to,
	 because a simulation cannot end a process."
	| target |
	(aContext isKindOf: ContextPart) ifFalse: [^#primitiveFail].
	(self == aContext or: [self hasSender: aContext]) ifFalse: [^#primitiveFail].
	resuming ifTrue: [
		"The frame left loses its sender and pc, as leave_for makes it,
		 and nothing else; 1983's releaseTo: nilled every slot of every
		 frame down to aContext (Bugs11 SIDE-9; see the comment above)."
		self == aContext ifFalse: [
			sender := nil.
			pc := nil].
		^aContext push: value].
	target := aContext sender.
	target isNil ifTrue: [^#primitiveFail].
	^self return: value to: target
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> jump: distance if: condition [
	"Simulate a conditional jump, as the interpreter runs one (Bugs09
	 INTERP-5).  1983's was `(self pop eqv: condition) ifTrue: [...]',
	 which sent eqv: for real to whatever was on the stack: for anything
	 but a Boolean, a MessageNotUnderstood in the process doing the
	 simulating, outside the simulation, so a simulated on: Error do:
	 never saw it and the Debugger's step over `nil ifTrue: [1]' reported
	 eqv: where the program has a NonBooleanReceiver.

	 The interpreter (send_must_be_boolean) sends #mustBeBoolean to the
	 value with the instruction pointer back on the jump, so the jump is
	 tested again on the answer: a handler that resumes with a Boolean
	 takes that arm, and a proxy for a Boolean takes its target's.  Here
	 the same, by simulating the send with pc back at the jump.  Which
	 jump it was is read from its bytes: a short one, a byte of 152 to
	 159, always jumps on false by 1 to 8, the byte being 151 plus the
	 distance; a long one is two bytes whose second is the distance's low
	 byte, which can never be 151 more than the distance itself."
	| value |
	value := self pop.
	(value == true or: [value == false]) ifTrue: [
		value == condition ifTrue: [self jump: distance].
		^self].
	pc := (condition not and: [(self method at: pc - 1) = (151 + distance)])
		ifTrue: [pc - 1]
		ifFalse: [pc - 2].
	^self send: #mustBeBoolean to: value with: #() super: false
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> interpretNextInstructionFor: client [
	"Simulate the next bytecode as the interpreter runs it.  1983's
	 decoder, except for 198 and 199, == and class, which the interpreter
	 runs as primitives 110 and 111 on whatever is on the stack and never
	 looks up -- the Blue Book's rule, and what every compiled == and
	 class relies on.  The decoder made them sends of #== and #class,
	 looked up from the receiver's class, so a class that defines either
	 -- a proxy, a wrapper that reports its target's class, a test double
	 -- got its own method under simulation and never when run: `o == 3'
	 was false run and true under runSimulated:, `o class name' ZzProxy
	 run and String simulated, and the Debugger's step showed a program
	 taking branches it does not take (Bugs10 INTERP-2).  Done here, at
	 the bytecode, because a perform: of #== or a send of it by its
	 literal selector is looked up, as the interpreter looks it up.  The
	 == and class below are the bytecodes themselves, run for real.
	 Only for my own simulation: another client -- a printer, a scanner
	 -- is told of the send, as it always was."
	| byte value |
	client == self ifFalse: [^super interpretNextInstructionFor: client].
	byte := self method at: pc.
	byte = 198 ifTrue: [
		pc := pc + 1.
		value := self pop.
		^self push: self pop == value].
	byte = 199 ifTrue: [
		pc := pc + 1.
		^self push: self pop class].
	^super interpretNextInstructionFor: client
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> methodReturnConstant: value [
	"Simulate a 'return constant' bytecode (^0).  See returnFromMethod:."
	^self returnFromMethod: value
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> methodReturnReceiver [
	"Simulate a 'return receiver' bytecode (^self).  See returnFromMethod:."
	^self returnFromMethod: self receiver
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> methodReturnTop [
	"Simulate a 'return top of stack' bytecode (^something).  See
	 returnFromMethod:."
	^self returnFromMethod: self pop
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> returnFromMethod: value [
	"A ^ in me returns value from my method.  For a method's own
	 activation that is 1983's `return: value to: self sender'.  For a
	 closure's activation, or a Blue Book block's, it is a return from the
	 home method out past every frame between, as the interpreter's
	 return_value does it: cannotReturn: if the home has already returned,
	 aboutToReturn:through: if an ensure: frame lies between, both sent
	 within the simulation.  A closure's home is found through each
	 closure's outerContext; a Blue Book block's is its home field (Bugs11
	 INTERP-4; see the comment above)."
	| home ctx unwind |
	(self closure isKindOf: BlockClosure)
		ifTrue: [
			home := self.
			[home notNil and: [home closure isKindOf: BlockClosure]] whileTrue: [
				ctx := home closure outerContext.
				home := (ctx isKindOf: MethodContext) ifTrue: [ctx] ifFalse: [nil]]]
		ifFalse: [
			home := self home.
			home == self ifTrue: [^self return: value to: self sender]].
	ctx := home isNil ifTrue: [nil] ifFalse: [self sender].
	[ctx isNil or: [ctx == home]] whileFalse: [ctx := ctx sender].
	ctx isNil ifTrue: [
		^self send: #cannotReturn: to: self with: (Array with: value) super: false].
	unwind := self findNextUnwindUpTo: home.
	unwind isNil ifFalse: [
		^self
			send: #aboutToReturn:through:
			to: self
			with: (Array with: value with: unwind)
			super: false].
	^self return: value to: home sender
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> return: value to: sendr [
	"Simulate the return of value to sendr as the interpreter's do_return
	 makes it: my sender and pc are made nil, the Blue Book's
	 nilContextFields, and nothing else is touched -- not my arguments,
	 temporaries or stack, and not the frames between me and sendr that a
	 ^ out of a block leaves.

	 1983's sent releaseTo: sendr, whose singleRelease nilled every slot
	 of me and of every frame down to sendr, to break the reference
	 counter's cycles.  A Blue Book block reads its home's temporaries in
	 the home, so one whose home had returned read their last values run
	 and nil simulated: for `make | t | t := 5. ^[t + 1]', `make value'
	 answered 6 run and raised `+' not understood by nil under
	 runSimulated: and the Debugger's step (Bugs11 SIDE-9; see the
	 comment above).  The marking collector reclaims cycles here, and the
	 interpreter leaves them for it."
	sender := nil.
	pc := nil.
	^sendr push: value
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> runSimulated: aBlock contextAtEachStep: block2 [
	"Simulate the execution of aBlock until it ends.  aBlock MUST NOT
	 contain an ^.  Evaluate block2 with current context prior each
	 instruction executed.  Answer with the simulated value of aBlock.

	 1983's, for a BlockClosure as well as a BlockContext: a closure is
	 not itself a context, so the simulation starts in the activation
	 its value would make, and so does a BlockContext's.  Its sender is a
	 frame of the simulation's own, not me; see the comment above."
	| bottom current |
	aBlock hasMethodReturn
		ifTrue: [self error: 'simulation of blocks with ^ can run loose'].
	self class initPrimitives.
	"The frame the simulation returns to, standing in for me: mine is
	 running, and the frames below it are not the simulation's."
	bottom := MethodContext
		sender: nil
		receiver: self
		method: thisContext method
		arguments: (Array with: aBlock with: block2).
	"A Blue Book block runs in a copy of itself, as value runs it (Bugs11
	 INTERP-5); 1983 ran aBlock itself."
	current := (aBlock isKindOf: BlockClosure)
		ifTrue: [bottom activateClosure: aBlock withArgs: #()]
		ifFalse: [bottom activateBlock: aBlock withArgs: #()].
	current == #primitiveFail ifTrue: [
		^self error: 'runSimulated: takes a block of no arguments'].
	[current == bottom]
		whileFalse:
			[current isNil ifTrue: [
				^self error: 'the simulation returned past where it began'].
			block2 value: current.
			current := current step].
	^bottom pop
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> simulateRestartOf: aContext [
	"Primitive 251, restartAndJump, sent from me: aContext starts again
	 from its first bytecode with its temporaries nil, and the simulation
	 goes on in it.  Everything above it goes, as from a real stack.
	 Fails, as it does, unless aContext is a frame on my stack."
	(aContext isKindOf: MethodContext) ifFalse: [^#primitiveFail].
	(self == aContext or: [self hasSender: aContext]) ifFalse: [^#primitiveFail].
	"The frame left loses its sender and pc, as leave_for makes it, and
	 nothing else (Bugs11 SIDE-9; see the comment above)."
	self == aContext ifFalse: [
		sender := nil.
		pc := nil].
	aContext restart.
	^aContext
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> completeCallee: aContext [
	"Simulate the execution of bytecodes until a return to the receiver,
	 and answer the frame the simulation is in then: the receiver, at its
	 next send or return -- or the frame it unwound to, when what ran
	 returned past the receiver (an exception handled below it, a retry,
	 a ^ from a block whose home lies below), or nil when it returned past
	 the bottom of the stack.  1983's stopped there too, and then stepped
	 the receiver, which was no longer on the stack.  See the comment
	 above.

	 Or the frame of an unhandled error's default action, or of a notifier
	 being opened, at its first bytecode, which the simulation does not
	 run (Bugs10 GUI-10; see stopsSimulation and the comment above)."
	| ctxt current |
	self class initPrimitives.
	ctxt := aContext.
	[ctxt notNil
	 and: [ctxt stopsSimulation not
	 and: [ctxt == current or: [ctxt hasSender: self]]]]
		whileTrue:
			[current := ctxt.
			ctxt := ctxt step].
	ctxt == self ifFalse: [^ctxt].
	self stepToSendOrReturn.
	^self
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart >> stopsSimulation [
	"Whether I am a frame that a Debugger's step stops at rather than
	 simulates (Bugs10 GUI-10; see the comment above): an Error's
	 unhandled default action, or NotifierView's opening of a notifier for
	 halt, halt: or notify:.  Both suspend the process running them, and
	 under simulation that is the Debugger's.  Asked of a frame the
	 simulation has just entered, before any of its bytecodes have run."
	| method |
	method := self method.
	^method == (Error compiledMethodAt: #unhandledErrorDefaultAction)
		or: [method == (NotifierView class compiledMethodAt: #openContext:label:contents:)]
]

{ #category : '*Kernel-Methods-Fixes' }
ContextPart class >> initPrimitives [
	"The templates, from class Object, that doPrimitive:receiver:args: runs
	 a primitive through, one for each number of arguments.  1983's, with
	 five and six (Bugs10 INTERP-1): its longest primitive took four, and
	 this system's compiler, primitive 228, takes five and six, so a
	 simulation refused it and ran its fallback instead."
	TryPrimitiveMethods :=
		#(tryPrimitive0 tryPrimitive1: tryPrimitive2:with: tryPrimitive3:with:with:
			tryPrimitive4:with:with:with: tryPrimitive5:with:with:with:with:
			tryPrimitive6:with:with:with:with:with:)
			collect: [:sel | | method |
				method := Object compiledMethodAt: sel.
				method numLiterals = 3 ifFalse: [self error: 'doPrimitive assumes 3'].
				method]
]
