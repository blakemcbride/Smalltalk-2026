"
The root of the exception hierarchy.

Smalltalk-80 has no exceptions.  It has Object>>error:, which opens a
debugger, and the convention of passing a block to run when something is
not found -- Collection>>remove:ifAbsent: and friends.  Neither can be
caught, and neither lets a caller decide what to do.

What makes this implementable at all is that a marked frame can be found
by walking senders.  BlockClosure>>on:do: declares <primitive: 199>, which
is not a primitive: nothing implements it, an unimplemented primitive
fails, so the Smalltalk body runs and the number is left behind as a LABEL
on the frame.  Squeak does exactly this, and doc/PLAN-PHARO.md's phase D0
asked the 1983 image whether it uses 198 or 199 for anything real.  Its
highest primitive is 135.

So signalling is: walk out from here looking for a frame whose method says
199 and whose exception class matches; run its handler block; and answer
its value from that frame.  The last step is the only thing Smalltalk
cannot say, and it is primitive 246.
"
Class {
	#name : 'Exception',
	#superclass : 'Object',
	#instVars : [ 'messageText', 'signalContext', 'handlerContext' ],
	#category : 'Kernel-Exceptions'
}

{ #category : 'signalling' }
Exception class >> signal [
	^self new signal
]

{ #category : 'signalling' }
Exception class >> signal: aMessage [
	^self new signal: aMessage
]

{ #category : 'testing' }
Exception class >> handles: anException [
	^anException isKindOf: self
]

{ #category : 'accessing' }
Exception >> messageText [
	^messageText isNil ifTrue: [self description] ifFalse: [messageText]
]

{ #category : 'accessing' }
Exception >> messageText: aString [
	messageText := aString
]

{ #category : 'accessing' }
Exception >> description [
	^'An exception has occurred'
]

{ #category : 'accessing' }
Exception >> signalContext [
	^signalContext
]

{ #category : 'accessing' }
Exception >> handlerContext [
	^handlerContext
]

{ #category : 'testing' }
Exception >> isResumable [
	^false
]

{ #category : 'testing' }
Exception >> errorWhenUnhandled [
	"The Error that is reported for me if nobody takes me, or nil if my
	 default action is not an unhandled Error's.  An Error answers
	 itself, and TestFailure the AssertionFailure it hands its default
	 action to.  AnyFailure's question, and what its guards report, count
	 and say (Bugs10 KERNB-13, termination guard)."
	^nil
]

{ #category : 'signalling' }
Exception >> signal [
	"thisContext is this activation of #signal, so its sender is where the
	 signal came from -- and the search starts there rather than here.

	 Signalled already, I am being raised again -- from inside my own
	 handler, which the manual's table offers as `re-signal this
	 exception' -- and that goes through resignalFrom:, which keeps my
	 place (Bugs6 KERNB-4)."
	signalContext isNil ifFalse: [^self resignalFrom: thisContext sender].
	signalContext := thisContext sender.
	^self signalFrom: signalContext
]

{ #category : 'signalling' }
Exception >> signal: aMessage [
	messageText := aMessage.
	signalContext isNil ifFalse: [^self resignalFrom: thisContext sender].
	signalContext := thisContext sender.
	^self signalFrom: signalContext
]

{ #category : 'private' }
Exception >> signalFrom: aContext [
	| found |
	found := self findHandlerFrom: aContext.
	found isNil ifTrue: [^self defaultAction].
	handlerContext := found.
	^self runHandler
]

{ #category : 'private' }
Exception >> resignalFrom: aContext [
	"signal, sent to an exception that has been signalled already: look
	 for a handler from aContext, and if that handler resumes, come back
	 here with its value and carry on as before.

	 The two fields are what a resumption returns to and what a handler
	 acts on, and a second signal used to overwrite both on the same
	 object with nothing to put them back.  An inner handler that
	 re-signalled and was resumed by the outer one then finished with
	 handlerContext naming the OUTER on:do:, and runHandler returned from
	 that: whatever followed the inner on:do: in its method never ran.
	 Re-signalled into an on:do: nested inside the handler block, which
	 returned, it finished with the nested frame, gone from the stack, and
	 `a primitive has failed' came out of the inner on:do: in place of its
	 value (Bugs6 KERNB-4).

	 Kept the way outer keeps them: saved, replaced for the duration, and
	 restored on the resumption path, which lands here because
	 signalContext names this activation.  The search starts from the
	 re-signal and not, as outer's does, from below the handler, so that
	 an on:do: inside the handler block is found first -- that is the
	 difference between the two, and `[e signal] on: ... do:' inside a
	 handler is what it is for.  A handler that returns rather than
	 resumes discards this activation and the restore with it; runHandler
	 then puts handlerContext back to the frame whose handler is
	 finishing, which is all return: needs."
	| savedSignal savedHandler result |
	savedSignal := signalContext.
	savedHandler := handlerContext.
	signalContext := thisContext.
	result := self signalFrom: aContext.
	signalContext := savedSignal.
	handlerContext := savedHandler.
	^result
]

{ #category : 'private' }
Exception >> ask: aGuard about: aFrame [
	"Whether aGuard, the guard of the on:do: aFrame, handles me, asked
	 with aFrame out of service, so that a fault inside #handles: does not
	 come back to aFrame (Bugs3 B4; see findHandlerFrom:).

	 A frame of its own, so that a frame out of service while its guard
	 is asked has something on the stack that says so (Bugs10 SIDE-7).
	 findHandlerFrom: did this inline -- `ctx handlerIsActive: false.
	 willing := guard handles: self.  ctx handlerIsActive: true' -- and
	 nothing put the frame back when the asking was cut short: an error
	 inside #handles:, a guard's own or one the VM raised there, that a
	 handler between the signal and aFrame took and returned from
	 unwound past the third statement, and aFrame stayed out of service
	 for the rest of its protected block, so the next exception it was
	 there for went past it to the next handler out.  An exception class
	 whose errorWhenUnhandled raised, signalled inside `on: Error do:'
	 inside `on: AnyFailure do:', did it every time: AnyFailure asks
	 errorWhenUnhandled, the Error went to the inner handler, which
	 returned, and an Error signalled afterwards inside the AnyFailure
	 handler's block went past it to the handler outside.
	 An unwind block would put it back and would cost every handler asked
	 a closure and two activations more.  Instead aFrame is out of service
	 only while a frame of this method or of runHandler names it, in its
	 second temporary, and isLeftOff:, which a search asks of a frame it
	 finds out of service, puts back one that nothing names.  The flag is
	 written with tempAt:put:, a primitive, where handlerIsActive: was an
	 activation each way, so a handler asked costs an activation less
	 than before, not more; and this method is not marked as on:do: is,
	 which would cost a failed primitive a handler asked, because a walk
	 that has to find it -- isLeftOff:'s -- is on the rare path and walks
	 every frame."
	| willing |
	aFrame tempAt: 3 put: false.
	willing := aGuard handles: self.
	aFrame tempAt: 3 put: true.
	^willing
]

{ #category : 'private' }
Exception >> isLeftOff: aFrame [
	"Whether aFrame, an on:do: out of service, was left so by an asking
	 or a handler that was cut short -- and if so, put it back in service
	 (Bugs10 SIDE-7; see ask:about:).  An on:do: is out of service while
	 its handler runs, which runHandler's frame says, and while its guard
	 is asked, which ask:about:'s frame says, each naming it in its
	 second temporary; both stand above it on this stack, so a walk from
	 here to aFrame, a frame at a time, finds whichever is there.
	 Finding neither, nothing under way took it out of service, and it
	 goes back in.  Only a flag that was switched off: a third temporary
	 still nil is an on:do: whose first bytecode has not run, never in
	 service yet, and a frame of runHandler, which findHandlerFrom: does
	 not ask about.  And not when the walk runs off the bottom without
	 meeting aFrame, a frame of some other stack, about which this stack
	 says nothing.
	 Asked only of frames found out of service, which a search meets from
	 inside an asking, from below a running handler, or where one was
	 left -- never on the way to a handler in service, so delivery to one
	 pays nothing for it."
	| runHandler ask h |
	(aFrame tempAt: 3) == false ifFalse: [^false].
	runHandler := Exception compiledMethodAt: #runHandler.
	ask := Exception compiledMethodAt: #ask:about:.
	h := thisContext sender.
	[h == aFrame] whileFalse: [
		h isNil ifTrue: [^false].
		((h method == runHandler or: [h method == ask])
			and: [(h tempAt: 2) == aFrame]) ifTrue: [^false].
		h := h sender].
	aFrame tempAt: 3 put: true.
	^true
]

{ #category : 'private' }
Exception >> findHandlerFrom: aContext [
	"The innermost frame marked by on:do: that is willing to take me.

	 The walk itself is one primitive per hop rather than a send per frame;
	 which handler HANDLES this exception stays a Smalltalk question,
	 because it is one -- it sends #handles: -- and so does whether the
	 handler is currently running and therefore disabled."
	| ctx guard |
	ctx := aContext findNextHandlerContext.
	[ctx isNil] whileFalse: [
		"A nil guard cannot handle anything, and asking it whether it does
		 is how the system HANGS.

		 `on: NotFound do: [...]' where NotFound is undeclared leaves nil
		 as the guard.  Sending #handles: to nil is a doesNotUnderstand,
		 which signals, which searches for a handler, which finds this same
		 frame and sends #handles: to nil again -- forever, and as a loop
		 rather than a stack overflow, because the search walks the sender
		 chain fresh each time.  Nothing reports and nothing stops.

		 Found by Pharo's own AnnouncerTest, which signals NotFound: a class
		 we have not imported, so the global is nil, so this.  Every
		 unimported exception class in the port will arrive the same way.

		 The nil test is kept because it is free, but it is not the fix: it
		 guards one value, and `on: 3 do:' -- or #foo, or a String, or any
		 object that is not an exception class -- went round the same loop
		 for ever (Bugs3 B4).  What actually stops the loop is that the
		 frame is taken OUT OF SERVICE while its guard is being asked.  A
		 fault inside #handles: then searches outward from a frame that is
		 not listening, reaches the next handler out or the default action,
		 and reports; it cannot come back here.  runHandler does the same
		 thing for the same reason while the handler block runs.  The
		 wrong-guard error itself is Object>>handles:, in this package's
		 Object extension, which says what was wrong in one sentence."
		ctx method == (Exception compiledMethodAt: #runHandler)
			ifTrue: [
				"A handler running, and this signal raised inside it: go on
				 from that handler's own on:do:.  Every on:do: between it and
				 the signal it is handling belongs to the protected block,
				 which is not running -- a signal from a handler is the
				 handler's, and ANSI and Pharo both resume the search below
				 its handler context.  This walked them, so
				     [[Error signal] on: ZeroDivide do: [:e | #inner]]
				         on: Error do: [:e | 1/0]
				 ran the INNER handler, which then returned normally from
				 the middle of the protected block and abandoned the outer
				 one (Bugs5 KERN-1).  runHandler carries the handler mark so
				 that the walk stops at it, and keeps its on:do: in its
				 second temporary -- its own copy, not the exception's
				 handlerContext, which a re-signal inside the handler has
				 pointed elsewhere by now (Bugs6 KERNB-4); its third
				 temporary is nil, so nothing else takes it for an on:do:."
				ctx := ctx tempAt: 2.
				ctx isNil ifTrue: [^nil]]
			ifFalse: [
				"Asked in a frame of its own, which says the frame is out of
				 service while it is asked; and a frame found out of service
				 that nothing says is so is put back (Bugs10 SIDE-7; see
				 ask:about: and isLeftOff:)."
				guard := ctx tempAt: 1.
				(guard notNil
					and: [(ctx handlerIsActive or: [self isLeftOff: ctx])
					and: [self ask: guard about: ctx]]) ifTrue: [^ctx]].
		ctx := ctx findNextHandlerContext].
	^nil
]

{ #category : 'private' }
Exception >> runHandler: aBlock of: aFrame [
	"aBlock, the handler of the on:do: aFrame, run with me and aFrame out
	 of service; aFrame back in service if it is cut short (Bugs10
	 KERNB-9; see runHandler).
	 Taken out of service inside the block the ifCurtailed: protects, not
	 before it (Bugs10 SIDE-5).  runHandler did it before sending this,
	 and between that and the ifCurtailed: frame are this activation, two
	 closures and the send of ifCurtailed: -- at which the VM raises
	 OutOfMemory or RecursionDepthExceeded in place of the send -- so an
	 error there that unwound to a frame inside the on:do:'s protected
	 block, the way KERNB-9's `^' out of an ensure: block does, left it
	 out of service for the rest of that block.  Still in service while
	 this starts, it is not found by a search from here: one that meets
	 runHandler goes from it straight to the frame outside its on:do:.
	 Put back where the taking out never happened, it is what it was
	 found as: a handler runs only for an on:do: that is listening."
	^[aFrame handlerIsActive: false.
	  aBlock numArgs = 0
		ifTrue: [aBlock value]
		ifFalse: [aBlock value: self]]
			ifCurtailed: [aFrame handlerIsActive: true]
]

{ #category : 'private' }
Exception >> runHandler [
	"Run the handler with its on:do: turned off, so that anything IT
	 signals goes to the next handler out rather than back to this one.

	 Marked as on:do: is, so that findHandlerFrom:'s walk stops here and
	 can skip from a running handler to its own on:do: (Bugs5 KERN-1).
	 The mark is a tag and always fails into this body; the third
	 temporary, which on:do: keeps true while it is listening, is never
	 written here, so nothing reads this frame as a handler.

	 The frame goes into a temporary first and everything after the block
	 uses the temporary.  What the handler block does to me -- a re-signal
	 caught and returned from inside it -- can leave handlerContext naming
	 another on:do: by the time it finishes, and it is THIS frame whose
	 handler ran, this frame that goes back into service, and this frame
	 that answers (Bugs6 KERNB-4).  The second temporary is also what
	 findHandlerFrom: and resume: read to learn which on:do: a running
	 handler belongs to.

	 The frame goes back into service however the handler is left, not
	 only when it falls off the end: runHandler:of: runs it inside an
	 ifCurtailed:.  The way out the statement after it missed is a `^'
	 out of an ensure: block that the handler's return: runs, to a method
	 inside the protected block: the handler's frames are gone, the
	 protected block goes on, and its on:do: was left out of service for
	 the rest of it, so the next exception of its class there went to the
	 next handler out, or none: `[v := self ensRet. Error signal: ''b''] on:
	 Error do: [...]', ensRet being `[Error signal: ''a''] ensure: [^5]',
	 did not catch `b' (Bugs10 KERNB-9).  Squeak and Pharo put the frame
	 back in an unwind block the same way.  The block is in another
	 method because a block here that named frame or block, both
	 assigned, would move them into a vector, and the second and third
	 temporaries would no longer be the frame and nil."
	| block frame notAHandler result |
	<primitive: 199>
	frame := handlerContext.
	block := frame tempAt: 2.
	result := self runHandler: block of: frame.
	frame handlerIsActive: true.
	handlerContext := frame.
	"Falling off the end of a handler answers its value, like Pharo."
	^self return: result
]

{ #category : 'handling' }
Exception >> return: aValue [
	"Answer aValue from the on:do: that caught me.

	 The unwind first.  Jumping to the handler's frame throws away every
	 frame between it and the signal, and some of those may be ensure: or
	 ifCurtailed: frames whose whole purpose is to run something on the way
	 out.  Without this line

	     [[Error signal] ensure: [flag := true]] on: Error do: [:e | 'caught']

	 answers 'caught' and never sets the flag -- the file is left open, the
	 lock is left held, and nothing says so.  That is the failure mode
	 ensure: exists to prevent, arriving through the one path nobody
	 tested."
	handlerContext isNil ifTrue: [^aValue].
	self unwindTo: handlerContext.
	^handlerContext return: aValue
]

{ #category : 'private' }
Exception >> unwindTo: aContext [
	"Run every unwind action between the signal and aContext, innermost
	 first -- there may be several nested, and each one's ensure: block
	 has to run before the frames outside it are discarded.  Answers how
	 many ran."
	| unwind ctx ran |
	"From HERE, not from the signal.  The handler block and whatever it
	 called sit above signalContext on the stack -- a handler is entered
	 from inside signal -- and they are discarded too.  Walked from
	 signalContext, an ensure: inside the handler was never run: `m
	 critical: [e return: 1]' in a handler left the Mutex locked for ever,
	 and the same for retry, retryUsing:, resume: and pass (Bugs5 KERN-2).

	 Only if aContext is on this stack.  An exception kept and returned
	 from later names a handler that has gone, and a walk looking for it
	 would run every unwind block to the bottom of the process; the jump
	 after this refuses that context anyway.

	 A nil aContext is the bottom of the stack, which is what
	 Error>>defaultAction asks for.  The walk reaches nil by stepping off
	 the bottom, so the equality is tested FIRST: tested second, the nil
	 guard fired one step before the equality would have, and `unwindTo:
	 nil' answered without running anything, leaving the cleanup
	 defaultAction documents as dead code (Bugs6 KERNB-7)."
	ctx := thisContext.
	[ctx == aContext] whileFalse: [
		ctx := ctx sender.
		(ctx isNil and: [aContext notNil]) ifTrue: [^0]].
	ran := 0.
	unwind := thisContext findNextUnwindUpTo: aContext.
	[unwind isNil] whileFalse: [
		unwind runUnwindBlock.
		ran := ran + 1.
		unwind := unwind findNextUnwindUpTo: aContext].
	^ran
]

{ #category : 'handling' }
Exception >> return [
	^self return: nil
]

{ #category : 'handling' }
Exception >> retry [
	"Run the protected block again, with the same handler in place.

	 By RESTARTING the on:do: frame rather than sending it again.  Sending
	 it again works once and nests one frame deeper every time, so a retry
	 that keeps failing exhausts memory instead of looping -- which it did,
	 with a core dump.  Restarting reuses the frame and can go round for
	 ever, which is what a retry that never succeeds should do."
	handlerContext isNil ifTrue: [^self return: nil].
	"Same reason as return:: restarting discards the frames in between."
	self unwindTo: handlerContext.
	handlerContext handlerIsActive: true.
	^handlerContext restartAndJump
]

{ #category : 'handling' }
Exception >> retryUsing: aBlock [
	"Run aBlock in place of the protected block, with this handler still
	 armed for whatever aBlock raises.

	 That last clause is the whole of it, and it is what ANSI asks for:
	 retryUsing: is retry with a substitution, not a return with a value
	 computed on the way.  The body used to be

	     self unwindTo: handlerContext.
	     ^handlerContext return: aBlock value

	 which evaluates aBlock in the frame of whoever sent retryUsing: -- the
	 handler block -- and does it AFTER unwindTo: has run the unwind actions
	 between the signal and the handler and while runHandler still has the
	 frame switched off.  So the replacement ran outside the very handler it
	 was meant to be protected by, and

	     [1/0] on: ZeroDivide do: [:e | e retryUsing: [1/0]]

	 reported ZeroDivide out of the top of the image instead of looping
	 (Bugs4 PROC-2).  A replacement that does not raise never noticed.

	 An on:do: activation's receiver IS its protected block, so the
	 substitution is one field, and the rest is retry: unwind to the handler,
	 put it back in service, and restart the frame."
	handlerContext isNil ifTrue: [^self return: nil].
	"Same reason as return: and retry: restarting discards the frames in
	 between, and their ensure: blocks have to run before they go."
	self unwindTo: handlerContext.
	handlerContext handlerIsActive: true.
	^handlerContext restartWithReceiver: aBlock
]

{ #category : 'handling' }
Exception >> pass [
	"Give the next handler out a chance at me.

	 As though the handler that passes were not there: what happens next
	 is what would have happened had it never caught me.  With a handler
	 further out, that handler runs.  With none, the default action runs,
	 and its value goes where an unhandled signal sends it -- back to the
	 signaller, as the value of signal, when I am resumable.

	 It used to be RETURNED from the passing handler's on:do: in both
	 cases, which for a resumable exception cut the protected block short
	 at a signal nobody outside handled.  A handler that resumes the
	 Warnings it understands and passes the rest,
	     [...] on: Warning do: [:w | (self knows: w)
	         ifTrue: [w resume: x] ifFalse: [w pass]]
	 abandoned its block at the first Warning nobody else took, where with
	 no handler at all the Warning would have been printed and the block
	 carried on (Bugs07 KERNB-6).  signal (signalFrom:) and outer already
	 answer the default action's value to whoever is waiting for it; pass
	 now does the same, through resume:, which unwinds the handler's
	 frames and puts every on:do: between here and the signal back into
	 service, mine included.  Pharo gets there the same way, through
	 `UndefinedObject>>handleSignal:', which resumes with the default
	 action.

	 Not resumable, or never signalled, there is nowhere to resume, and the
	 default action's value is returned from my on:do: as before -- for an
	 Error that has unwound the stack to the bottom already, so the return
	 only reaches anything on a process the default action let go on."
	| outer value |
	outer := handlerContext isNil
		ifTrue: [nil]
		ifFalse: [self findHandlerFrom: handlerContext sender].
	outer isNil ifTrue: [
		value := self defaultAction.
		(self isResumable and: [signalContext notNil])
			ifTrue: [^self resume: value].
		^self return: value].
	handlerContext := outer.
	^self return: self runHandler
]

{ #category : 'handling' }
Exception >> outer [
	"Run the handler enclosing the one now running, and come back here if it
	 resumes.

	 outer and pass find the same handler and run it the same way; they
	 differ in one thing, which is where a resumption lands.  pass hands the
	 exception over for good -- if the outer handler resumes, execution
	 carries on from where the exception was SIGNALLED and this handler is
	 finished with.  outer keeps this handler's place: the resumption value
	 comes back as the value of this send, and the handler that sent outer
	 goes on to decide what to do with it.  That is what makes outer the one
	 to use for 'let whoever is above me have a say, then I will act on the
	 answer'.

	 Which is one field.  A resumption goes to signalContext -- see resume:
	 -- so outer points signalContext at its own activation for the
	 duration and puts back what was there if it gets control again.  A
	 handler that RETURNS rather than resumes unwinds to its own on:do: and
	 never comes back here, which is exactly what pass does, and why the two
	 restores below are on the resumption path only.

	 A non-resumable exception has nowhere to come back to, so it is passed
	 outright.  Named in doc/PLAN-PHARO.md and missing until Bugs4 PROC-7."
	| savedSignal savedHandler found result |
	self isResumable ifFalse: [^self pass].
	found := handlerContext isNil
		ifTrue: [nil]
		ifFalse: [self findHandlerFrom: handlerContext sender].
	found isNil ifTrue: [^self defaultAction].
	savedSignal := signalContext.
	savedHandler := handlerContext.
	signalContext := thisContext.
	handlerContext := found.
	result := self runHandler.
	signalContext := savedSignal.
	handlerContext := savedHandler.
	^result
]

{ #category : 'handling' }
Exception >> resignalAs: replacementException [
	"Raise replacementException in place of me, searching for its handler
	 from where I was signalled rather than from here.

	 That start point is the whole of it, and it is what neither pass nor
	 signal can say.  A handler that declined ME -- its on:do: names a class
	 mine is not a kind of -- sits between the signal and this handler, and
	 the replacement may be exactly what it was written for; searching from
	 here would walk straight past it.  So a driver that catches a low-level
	 fault and re-raises it as the failure its callers actually understand
	 uses this, and the caller's own on:do:, two frames below, sees it.

	 The handler now running stays out of service, which is ANSI's rule that
	 a handler is disabled while it is executing and is also what keeps
	 `e resignalAs: e class new' from going round for ever.  If the
	 replacement's handler resumes, the resumption goes where the ORIGINAL
	 signal was sent, since that is the send still waiting for an answer.

	 Named in doc/PLAN-PHARO.md and missing until Bugs4 PROC-7.

	 And if nobody handles the replacement, its default action's value
	 goes where an unhandled signal's goes: back to the original signal,
	 as its value, when the replacement is resumable -- as pass does, and
	 for the same reason.  signalFrom: hands an unhandled exception's
	 default action back to its sender, which here is this method, and
	 this answered it to the handler block, whose on:do: then returned it:
	 `e resignalAs: Warning new' reported the Warning and then abandoned
	 the protected block it is a Warning to let go on (Bugs08 KERNB-22).
	 Resumed instead, through the replacement, whose signalContext is the
	 original signal's: the handler's frames are unwound and its on:do:
	 put back into service, as a resumption from a handler leaves them.
	 Not resumable, the value is answered here, as it always was."
	| ctx value |
	ctx := signalContext.
	ctx isNil ifTrue: [ctx := thisContext sender].
	replacementException signalContext: ctx.
	value := replacementException signalFrom: ctx.
	replacementException isResumable
		ifTrue: [^replacementException resume: value].
	^value
]

{ #category : 'copying' }
Exception >> detachedCopy [
	"A copy of me that names no frame, for a handler that runs on another
	 process (BlockClosure>>on:fork:).

	 The frames I name are on the stack of the process that signalled me,
	 not the handler's.  Nothing can act on them from another process --
	 primitives 246 and 247 refuse a frame that is not on the active stack
	 -- but pass, outer and the rest read and walk them, and the process
	 they belong to may be running and returning through them on another
	 worker at the same time (Bugs07 KERNB-7).  Without them, pass and
	 outer find no handler further out and run my default action, return:
	 answers its argument, retry and retryUsing: answer nil, resume: says
	 there is no context to resume, and signal raises the copy afresh from
	 where it is sent.  Everything else -- class, text, a subclass's own
	 fields -- is shared with me."
	^self shallowCopy forgetFrames
]

{ #category : 'private' }
Exception >> forgetFrames [
	"See detachedCopy."
	signalContext := nil.
	handlerContext := nil
]

{ #category : 'private' }
Exception >> signalContext: aContext [
	"Where the search for my handler starts, and where a resumption goes.
	 Written by resignalAs:, which raises one exception from another's
	 signal point; signal and signal: set it for the ordinary case."
	signalContext := aContext
]

{ #category : 'handling' }
Exception >> resume: aValue [
	"Carry on from where signal was sent, as though it had answered aValue.

	 Two things have to hold.  The exception must be resumable at all --
	 an Error has nowhere sensible to go back to.  And the context that
	 signalled must still BE there: a returned context has had its
	 instruction pointer nilled, and resuming one would carry on inside a
	 frame nothing refers to any more.  That happens when the exception
	 outlives its handler -- stored in a variable and resumed later -- and
	 it is a mistake worth naming rather than a crash worth having."
	| ctx frame runHandler |
	self isResumable ifFalse: [
		^Error new signal: 'this exception is not resumable'].
	signalContext isNil ifTrue: [
		^Error new signal: 'this exception has no context to resume'].
	"The handler's own frames are above signalContext and are discarded
	 by the jump, so their ensure: blocks run first (Bugs5 KERN-2)."
	self unwindTo: signalContext.
	"Every handler running in those frames is finished with, and its
	 on:do: -- below signalContext, so it stays -- goes back into service.
	 Every one, not only mine: pass and resignalAs: hand me to the handler
	 outside, and when that one resumed, only its own on:do: was put back;
	 the on:do: whose handler did the passing was left switched off for
	 the rest of its protected block, so the next signal of the same kind
	 inside it skipped it and went outside again (Bugs6 KERNB-5).  Each
	 runHandler between here and the signal keeps its frame in its second
	 temporary; a block activation inside one is skipped, since its
	 temporaries are its own."
	runHandler := Exception compiledMethodAt: #runHandler.
	ctx := thisContext sender.
	[ctx isNil or: [ctx == signalContext]] whileFalse: [
		(ctx class == MethodContext and: [ctx method == runHandler]) ifTrue: [
			frame := ctx tempAt: 2.
			frame isNil ifFalse: [frame handlerIsActive: true]].
		ctx := ctx sender].
	"Primitive 247 refuses a context that has already returned, and there
	 is nothing sensible to do about that here but say so."
	^signalContext resume: aValue
]

{ #category : 'handling' }
Exception >> resume [
	^self resume: nil
]

{ #category : 'private' }
Exception >> primitiveFailed: aString [
	^Error new signal: aString
]

{ #category : 'handling' }
Exception >> defaultAction [
	"Nobody was listening.  Subclasses decide what that means."
	^nil
]
