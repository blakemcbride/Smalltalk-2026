"
A block argument that IS a temporary of its method, and a recompile that
makes it not one (Bugs10 COMP-1).

1983 hands values out of a block by naming the block's argument after a
temporary the method has already declared:

    | run1 offset1 value1 ... |
    self at: start setRunOffsetAndValue: [:run1 :offset1 :value1 | value1].
    run1 = run2 ifTrue: ...

In the Blue Book dialect, which every profile compiles sources/ in, a block
has no frame: its arguments are slots of the home context, and an argument
named like a temporary in scope is given that temporary's slot.  The block
writes the method's run1, and the method reads it.  Everything compiled after
the bootstrap -- a Browser accept, even of the unchanged text, recompile:,
compileAll, and every method of a class and its subclasses when an instance
variable is added above them -- is compiled in the closures dialect, where the
same text declares a NEW variable for the argument.  The method's own run1 is
never written and stays nil, nothing is refused, and nothing is said: after
one accept of RunArray>>copyFrom:to: `Text copyFrom:to:' failed with `- sent
to nil', after `ContextPart recompile: #mclass' every context's mclass was
nil, and after an instance variable was added to Scanner, ChangeScanner found
two changes in a chunk holding one.

The eight methods of this family that the closures dialect could not compile
at all are restated beside this file (see Behavior.extension.st).  These are
the ones that compiled silently: each declares the name as a temporary as
well, so the closures dialect found a variable to read and read the wrong
one.  Each is 1983's own text with `_' written as `:=' -- the closures
dialect reads `_' as part of an identifier -- and one change: the block
assigns the temporary instead of being it, which means the same thing in
both dialects.  The 1983 methods whose block argument shares a temporary's
name but which assign the temporary themselves before reading it
(Symbol class>>intern:, Browser>>browseClassVariables and the rest) mean
the same in either dialect and are left as they are.
"
Extension { #name : 'RunArray' }

{ #category : '*Scope-Fixes' }
RunArray >> copyFrom: start to: stop [
	"Answer the runs and values of my elements from start to stop.

	 1983's own, its two blocks now writing the temporaries rather than being
	 them (Bugs10 COMP-1; see the head of this file).

	 A range that is not inside 1..size is refused, as Array refuses it:
	 the walk below answers for one past each end, so 1983's `copyFrom: 3
	 to: 4' of three elements answered two, the last one made up, and
	 `copyFrom: 0 to: 1' two where there is one (Bugs10 KERNA-1).  An empty
	 range, stop < start, is the empty RunArray wherever it lies, as 1983
	 has it and copyReplaceFrom:to:with: relies on."

	| run1 offset1 value1 run2 offset2 value2 newRuns |
	stop < start ifTrue: [^RunArray new].
	start < 1 ifTrue: [^self errorSubscriptBounds: start].
	stop > self size ifTrue: [^self errorSubscriptBounds: stop].
	self at: start setRunOffsetAndValue: [:r :o :v | run1 := r. offset1 := o. value1 := v].
	self at: stop setRunOffsetAndValue: [:r :o :v | run2 := r. offset2 := o. value2 := v].
	run1 = run2
		ifTrue:
			[newRuns := Array with: offset2 - offset1 + 1]
		ifFalse:
			[newRuns := runs copyFrom: run1 to: run2.
			newRuns at: 1 put: (newRuns at: 1) - offset1.
			newRuns at: newRuns size put: offset2 + 1].
	^RunArray runs: newRuns values: (values copyFrom: run1 to: run2)
]
