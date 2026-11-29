"
An error: something went wrong and there is no sensible value to carry on
with.  Not resumable.
"
Class {
	#name : 'Error',
	#superclass : 'Exception',
	#category : 'Kernel-Exceptions'
}

{ #category : 'accessing' }
Error >> description [
	^'An error has occurred'
]

{ #category : 'testing' }
Error >> errorWhenUnhandled [
	"Unhandled, I am the error reported (see Exception)."
	^self
]

{ #category : 'handling' }
Error >> defaultAction [
	"Nobody was listening -- nearly.

	 Before the error is reported it is offered once more, as an
	 UnhandledError carrying it, and a handler for THAT takes it: so an
	 `on: UnhandledError do:' catches exactly the errors that no other
	 handler takes, wherever it stands on the stack.  That is Pharo's
	 contract, and Pharo code is written against it.  Its Announcer
	 delivers each announcement inside `on: UnhandledError fork:', so that
	 a subscriber that fails is reported from a process of its own while
	 the announcer goes on to the next subscriber and returns.  With no
	 such class the guard was nil, nil handles nothing, and the error came
	 here in the announcing process: the unwinding below ran the
	 registry's ifCurtailed:, which delivered to the remaining subscribers
	 from inside this report, and then a forked announcer was ended, so
	 announce: never returned, and any other announcer carried on and
	 delivered to the same subscribers a second time (Bugs07 KERNB-7).

	 Looked for before it is signalled, so that an error nobody takes in
	 either form costs one walk of the stack and no new frames before the
	 report -- the same walk the signal would make.  When there IS a
	 taker, the signal finds it again: an UnhandledError is not
	 resumable, so the handler either returns from its on:do:, unwinding
	 everything above it including this, or passes it on, and with nothing
	 further out UnhandledError>>defaultAction comes back to
	 unhandledErrorDefaultAction below.  A handler's frame is out of
	 service while it runs, so an error raised inside an UnhandledError
	 handler is not offered back to it."
	| unhandled |
	unhandled := UnhandledError new exception: self.
	(unhandled findHandlerFrom: thisContext) isNil
		ifFalse: [^unhandled signal].
	^self unhandledErrorDefaultAction
]

{ #category : 'handling' }
Error >> unhandledErrorDefaultAction [
	"Nobody was listening, as an Error or as an UnhandledError.

	 The text goes out FIRST and the window second, deliberately.  An
	 unhandled error still reaches the same 1983 NotifierView on the same
	 context -- that has to keep working, it is the debugger.  But opening
	 a window is useless in a headless build and worse than useless in a
	 test, and an error that can only be seen by drawing cannot be seen at
	 all when there is nothing to draw on.  Saying it in words costs one
	 line and means the report survives either way.

	 And when there is nothing to draw on, the CLEANUP still runs.  Opening
	 a notifier headless parks the process in a window nothing can dismiss,
	 holding every lock it held: one worker raising an error inside
	 `aMutex critical:' left every other worker blocked on a mutex that
	 would never be released, and the run hung rather than failed.  So the
	 unwind actions between the signal and the bottom are run here --
	 every ensure: and ifCurtailed: block, innermost first -- and the lock
	 is released on the way past.

	 Unwinding and then ANSWERING is deliberate for the process that
	 evaluates a top-level expression -- a doIt, a doctest, a test runner.
	 A test runner catching its own failures is a process like any other,
	 and terminating it took the whole pharo-time suite down with the
	 first test that signalled outside a handler -- `did not report at
	 all', which is the shape of failure the ratchet exists to catch.
	 Answering is safe there because runUnwindBlock DISARMS each frame it
	 runs: when those frames later return normally their ensure: blocks
	 are already nil and do nothing.

	 A FORKED process whose unwinding ran anything is ENDED instead (Bugs6
	 SCHED-8).  Answering let it carry on at the failed send with every
	 ensure: on its stack already spent: on inside `aMutex critical:'
	 while another process held the Mutex, on past a closed file -- and
	 inside the library, on into `SuspendedDelays add:' after Delay>>wait
	 had raised and given AccessProtect back, so one Delay waited on
	 twice was both ActiveDelay and in the queue.  The manual says fork
	 swallows what its block raises, and a reader takes that for `the
	 process stops there', not `the process goes on without its locks'.
	 So it stops there, once the report is out and the cleanup has run.
	 Only when something WAS torn down: a forked process that raised with
	 no ensure: in sight continues as it always did, which keeps every
	 probe and test that relies on it; and only on a process made by
	 newProcess, which is what fork and forkAt: make -- the top-level
	 evaluators are not, and the bare contexts the test harnesses and the
	 bootstrap run on have no process to end at all.

	 An error that leaves nothing to carry on with ends a forked process
	 whether or not anything was torn down (Bugs10 SIDE-16): an
	 OutOfMemory, which the VM raises in place of a send it found no
	 room for -- the method never entered, the object never made.  Its
	 nil is not the answer of anything, as a doesNotUnderstand's nil is
	 the answer 1983's notifier gave on proceed, and a process at the
	 ceiling that went on with it failed again at once: a task of
	 forkParallel: told inside the terminate it ends with went on to
	 `nil primitive', a fork with no unwind block took the nil for the
	 Array it had asked for, and each such failure was reported and
	 counted as another error nobody handled, until the VM ended the
	 process anyway when its reserve was spent -- with whatever it had
	 stored from the nil in between.  So it ends at the first, reported,
	 tell (see carriesOnWhenUnhandled).  A top-level evaluator still
	 answers, for the reason above: ending the -serve run's own process
	 ends the pool.

	 THE REPORT IS ITSELF PROTECTED, because reporting runs image code and
	 image code can fail.  reportAsText builds its line with `,', which is
	 SequenceableCollection>>copyEmpty:, which sends #species -- so
	 `Object removeSelector: #species' made the report of the resulting
	 doesNotUnderstand raise another doesNotUnderstand, whose report raised
	 another, for ever: one line of ordinary reflection and the image hung
	 with a worker spinning in the handler search, no output and nothing to
	 kill but the process (Bugs4 REFLECTION-7).  Every other core removal
	 in that sweep came back as a clean MessageNotUnderstood, and this one
	 differed only because #species is on the path the reporter itself
	 takes.

	 The fallback line is a literal and sends nothing but
	 reportOnStandardError:, which is a primitive: whatever has been
	 removed, that much can still be said.  Catching Error rather than the
	 narrower class is deliberate -- the point is that NOTHING raised while
	 describing an unhandled error may start the cycle again, not that
	 #species in particular is missing."
	self noteUnhandled.
	[self reportAsText]
		on: Error
		do: [:inner | self reportOnStandardError:
				'an error was raised that could not describe itself'].
	self canOpenNotifier ifTrue: [^self openNotifier].
	((self unwindTo: nil) > 0 or: [self carriesOnWhenUnhandled not]) ifTrue: [
		self isOnForkedProcess ifTrue: [^Processor terminateActive]].
	^nil
]

{ #category : 'handling' }
Error >> carriesOnWhenUnhandled [
	"Whether a forked process that raised me, with nobody handling me and
	 nothing torn down on the way, goes on from the failed send with nil
	 for its answer -- 1983's proceed, which an unhandled error in such a
	 process has always meant and which the probes and tests that fork a
	 failing block rely on.  OutOfMemory says no (Bugs10 SIDE-16; see
	 unhandledErrorDefaultAction).  Asked after the unwinding, so an
	 answer of true costs a send and nothing else."
	^true
]

{ #category : 'private' }
Error >> isOnForkedProcess [
	"Whether the stack this runs on is a forked process's: one whose
	 bottom frame is the context newProcess (or newProcessWith:, or
	 newProcessInside:with:, which newProcessEnsuring: and
	 newProcessIfCurtailed: send, or newProcessInside:withArguments:,
	 which it sends and HttpServer's accept process is made by -- Bugs10
	 SIDE-30) wraps the block in, the one that ends
	 the process when the block is done.  A doIt, a doctest, the startup
	 expression and a test harness's bare context all bottom out
	 elsewhere.

	 newProcessEnsuring: is a wrapper like the other two (Bugs10 SIDE-8):
	 not counted one, its processes -- HttpServer's connections, and
	 forkParallel:'s tasks, made by newProcessIfCurtailed: since Bugs10
	 SIDE-9 -- were taken for top-level evaluators, and one that raised
	 and was not handled ran its unwind blocks, the connection's
	 close-out among them, and then carried on from the failed send
	 without them, Bugs6 SCHED-8's fault: `nil on:do:' and `nil is not a
	 Boolean' from connections whose places had already been given
	 back."
	| ctx bottom wrappers |
	ctx := thisContext.
	[ctx isNil] whileFalse: [bottom := ctx. ctx := ctx sender].
	"Both dialects' wrappers: BlockClosure's (lib/Concurrency) for closure
	 code, and 1983's BlockContext>>newProcess for the Blue Book dialect,
	 which the test harnesses compile their doIts in.  Asked with
	 includesSelector: first: this runs inside defaultAction, where a
	 doesNotUnderstand of its own would come straight back here."
	wrappers := OrderedCollection new.
	(Array with: BlockClosure with: BlockContext) do: [:class |
		#(#newProcess #newProcessWith: #newProcessInside:with:
		  #newProcessInside:withArguments:) do: [:each |
			(class includesSelector: each)
				ifTrue: [wrappers add: (class compiledMethodAt: each)]]].
	^bottom notNil and: [bottom method notNil and: [wrappers includes: bottom method]]
]

{ #category : 'private' }
Error >> noteUnhandled [
	"Tell the VM that an Error went unhandled on this stack (Bugs3 B58).

	 Sent from unhandledErrorDefaultAction, and from UnhandledError's
	 report of an error handled on another process, and nowhere else, so
	 what the VM counts is exactly the errors nobody caught: a handled
	 Error never gets that far, an Error an UnhandledError handler takes
	 and keeps is handled, and a Warning has its own default action.  The
	 count is the reporting worker's.  -eval reads the count to
	 decide its exit code -- the answer to `3 zork' is nil, which a build
	 script could not tell from an expression that answered nil on purpose.
	 Primitive 239, this system's own; a build without it answers self."
	<primitive: 239>
	^self
]

{ #category : 'private' }
Error >> canOpenNotifier [
	"Whether there is a user interface that could run a debugger.

	 Sensor alone does not answer it: an InputSensor exists in every image
	 including a headless one, so `Sensor isNil' -- which is what this used
	 to ask -- was false in exactly the builds that cannot draw.  What is
	 actually needed is a desktop, a process running ScheduledControllers'
	 control loop, and not whether a controller holds control at this
	 instant (Bugs10 GUI-7).  A bootstrap, a test run and a doIt have none.

	 The test itself moved to Object>>canOpenUserInterface when halt,
	 halt:, notify:, confirm: and inspect were given the same guard.
	 Several places asking the same question is fine; several places each
	 deciding what the question means is how they drift apart."
	^self canOpenUserInterface
]

{ #category : 'private' }
Error >> reportAsText [
	^self reportOnStandardError:
		self class name , ': ' , self messageText printString
]

{ #category : 'private' }
Error >> openNotifier [
	Sensor isNil ifTrue: [^nil].
	^NotifierView
		openContext: signalContext
		label: self messageText
		contents: signalContext shortStack
]
