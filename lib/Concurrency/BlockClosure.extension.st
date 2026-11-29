"
Scheduling a closure.

BlockContext has had fork and newProcess since 1983.  BlockClosure is ours
and had neither, so in the closures dialect -- which is every profile that
loads lib/ -- `[...] fork' was a doesNotUnderstand.  Nothing noticed
because nothing in the library forked; Processor>>forkParallel: is the
first caller, and it found the hole immediately.

These are the 1983 methods, transcribed.  Process forContext:priority:
wants a block to run and a priority to run it at, and both classes can
supply those, so there is no new mechanism here -- only a class that was
never given the protocol its predecessor had.
"
Extension { #name : 'BlockClosure' }

{ #category : '*Concurrency' }
BlockClosure >> newProcess [
	"Answer a new Process that will run this closure.  It is not
	 scheduled; send it resume."
	^Process
		forContext:
			[self value.
			Processor terminateActive] asContext
		priority: Processor activePriority
]

{ #category : '*Concurrency' }
BlockClosure >> newProcessWith: anArray [
	"As newProcess, binding the closure's arguments to anArray."
	^Process
		forContext:
			[self valueWithArguments: anArray.
			Processor terminateActive] asContext
		priority: Processor activePriority
]

{ #category : '*Concurrency' }
BlockClosure >> newProcessEnsuring: aBlock [
	"Answer a new Process that will run this closure inside `ensure:
	 aBlock', whose ensure: frame is made HERE, by the process sending
	 this, so that the new process starts life inside it.  It is not
	 scheduled; send it resume.

	 `[[work] ensure: [cleanup]] fork' is not the same, and the
	 difference is a window in which the cleanup is lost for good (Bugs10
	 SIDE-8 and SIDE-9).  The forked process makes its block's
	 activation, the closures that block builds and then the ensure:
	 frame itself, all before it is inside the ensure:.  An OutOfMemory
	 the VM tells at any of them is raised with no ensure: in sight, and a
	 RecursionDepthExceeded cannot be, a fresh stack being one frame deep,
	 so it is the allocation that matters.  Nothing then runs the
	 cleanup: Error>>defaultAction reports it and, nothing having been
	 torn down, lets the process carry on from the failed send with nil,
	 to `nil ensure:' or to newProcess's terminateActive -- and the
	 process ends having done neither its work nor its cleanup.  A process
	 terminated before it first runs ends the same way, since a terminate
	 runs only the unwind blocks of frames that exist.  What a cleanup
	 like that is for is bookkeeping somebody else counts on:
	 HttpServer's count of its connections, which then admitted one
	 fewer for the life of the server, and forkParallel:'s Promise, which
	 its asker then waited on for ever.

	 Made here, the frame is there before the process has run a single
	 bytecode: an error at the first allocation it makes is raised inside
	 the ensure:, which runs aBlock on the way out, and a terminate finds
	 the frame and runs aBlock too.  An error in making it is raised
	 here, in the process asking, before there is a process at all."
	^self newProcessInside: #ensure: with: aBlock
]

{ #category : '*Concurrency' }
BlockClosure >> newProcessIfCurtailed: aBlock [
	"As newProcessEnsuring:, but inside `ifCurtailed: aBlock': aBlock
	 runs if the process ends any way but by finishing this closure --
	 an error that unwinds it, a ^ out of it, a terminate, before its
	 first bytecode included -- and not when it finishes.

	 For a process whose finishing already does what aBlock would
	 (Bugs10 SIDE-9): forkParallel:'s task, whose normal end settles its
	 Promise, so that the unwind block that settles one left unsettled
	 has nothing to do on that path.  An ensure: runs it there anyway,
	 through runUnwindBlock, and with a frame made by hand as well
	 20,000 forkParallel: took 8% longer than with the ensure: the task
	 made for itself; an ifCurtailed: runs nothing there, and the same
	 20,000 take 8% less."
	^self newProcessInside: #ifCurtailed: with: aBlock
]

{ #category : '*Concurrency' }
BlockClosure >> newProcessInside: aSelector with: aBlock [
	"The Process newProcessEnsuring: and newProcessIfCurtailed: answer,
	 its first frame an activation of ensure: or ifCurtailed: (aSelector)
	 with this closure for its receiver and aBlock for its argument, made
	 here, by the process sending this.

	 The frame is an ordinary activation of the method, built as
	 ContextPart>>activateMethod:withArgs:receiver:class: builds one for
	 the debugger, and its sender is the context newProcess would have
	 run -- `[Processor terminateActive]', with nil for its sender -- so
	 that when the frame returns its answer the process ends exactly as a
	 forked one does, and the interpreter's test for the bottom of a
	 forked process (bottom_is_a_process_block in src/interp/interp.c)
	 still sees a closure activation there.  The answer is pushed on that
	 context's stack, one slot above what its block itself uses, which
	 every frame has room for.  Error>>isOnForkedProcess knows that
	 context by this method, as it knows newProcess's."
	^self newProcessInside: aSelector withArguments: (Array with: aBlock)
]

{ #category : '*Concurrency' }
BlockClosure >> newProcessInside: aSelector withArguments: anArray [
	"As newProcessInside:with:, for a method of BlockClosure of any number
	 of arguments: the Process whose first frame is an activation of
	 aSelector with this closure for its receiver and anArray for its
	 arguments, made here.  HttpServer>>acceptProcessOn: makes its accept
	 loop's process with on:do: as its first frame, so that the loop's
	 handler is in place from the process's first bytecode (Bugs10
	 SIDE-30); see newProcessInside:with: for the frame, which this builds
	 for both, and Error>>isOnForkedProcess, which knows the bottom
	 context by this method."
	| bottom frame |
	bottom := [Processor terminateActive] asContext.
	frame := MethodContext
		sender: bottom
		receiver: self
		method: (BlockClosure compiledMethodAt: aSelector)
		arguments: anArray.
	^Process forContext: frame priority: Processor activePriority
]

{ #category : '*Concurrency' }
BlockClosure >> fork [
	"Create and schedule a Process running this closure."
	^self newProcess resume
]

{ #category : '*Concurrency' }
BlockClosure >> forkAt: priority [
	"Create and schedule a Process running this closure at the given
	 priority."
	| forked |
	forked := self newProcess.
	forked priority: priority.
	^forked resume
]

{ #category : '*Concurrency' }
BlockClosure >> asContext [
	"A context for this closure that has not been entered, whose sender is
	 nil, and which Process>>forContext: can resume.

	 1983 did not need this: a BlockContext already IS a context, so
	 newProcess handed the block straight to the Process.  A BlockClosure
	 has three fields where a context has six, so doing the same thing
	 reads off the end of the object -- which is what happened, and what
	 the address sanitizer named, the first time anything forked."
	<primitive: 207>
	^self error: 'cannot make a context from this block'
]

{ #category : '*Concurrency' }
BlockClosure >> on: anExceptionClass fork: handlerBlock [
	"Evaluate the receiver.  If anExceptionClass is signalled, fork a green
	 process to run handlerBlock and answer nil at once, without waiting
	 for it.

	 This is our version, not Pharo's, and the difference is worth stating.
	 Pharo builds this out of runUntilErrorOrReturnFrom: and context
	 surgery: it detaches the SIGNALLING context and hands that to the new
	 process, so a handler can still send ex return: or ex resume: and have
	 it mean something to the computation that raised.  doc/PLAN-PHARO.md's
	 Phase E declined that machinery on purpose, in favour of ANSI and
	 early-Squeak semantics.

	 So here the protected block is unwound as an ordinary on:do: would
	 unwind it, and only the handler is forked.  What that buys is what
	 nearly every use of on:fork: actually wants -- the raising process
	 does not block on the handler -- and what it costs is ex return: and
	 ex resume: meaning anything afterwards.  A handler that needs to
	 resume the signalling process wants on:do:, and should say so.

	 The forked handler is given a copy of the exception that names no
	 frame (Exception>>detachedCopy), not the exception itself.  The
	 frames belong to the raising process, which is unwinding through them
	 by the time the handler runs -- on another worker, at the same moment
	 -- and `ex pass' looks for the next handler out by walking from the
	 handler's frame: given the original, it walked that process's stack
	 as it changed, could find an on:do: of that process and run its
	 handler here, and with none found tried to return to a frame on
	 another stack and said `a primitive has failed'.  Pharo's Announcer
	 guards every delivery with `on: UnhandledError fork: [:ex | ex pass]'
	 (Bugs07 KERNB-7).  With the copy, pass and outer find nothing further
	 out and run the default action -- the report -- on the new process,
	 and the handler sees the same class, text and fields.

	 Written on fork and newProcess, which exist now, and on nothing else."
	^self on: anExceptionClass do: [:ex | | detached |
		detached := ex detachedCopy.
		[handlerBlock numArgs = 0
			ifTrue: [handlerBlock value]
			ifFalse: [handlerBlock value: detached]] fork.
		nil]
]
