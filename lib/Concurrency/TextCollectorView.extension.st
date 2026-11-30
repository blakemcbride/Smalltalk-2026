"
A Transcript window closed while a writer tells it of an entry (Bugs10
SIDE-85).

A TextCollector tells its views of an entry from the process that wrote
it: endEntry, under LibraryLocks' Transcript lock, takes a copy of its
dependents and sends each update: #appendEntry, and the view's
controller puts the entry in its paragraph and draws it.  The desktop
closes the window from its own process: StandardSystemController>>close
sets the window closed and erases it, and controlTerminate releases the
view, which takes it out of the dependents, throws its controller away
and cuts it from its window.  Nothing kept the two apart.  A writer
whose copy of the dependents was taken before the release told the view
after it, and 1983's update: asked `self topView isCollapsed': the view
cut from its window was its own top view, and a TextCollectorView does
not understand isCollapsed.  So a forked process showing a line as the
Transcript was closed -- preempted part-way through its telling, or
running at a priority above the desktop's -- failed with
`isCollapsed not understood', the entry lost with it, and on the desktop
its notifier would hold the writer inside the Transcript's lock, where
every Transcript write after it would wait.  Told after the window was closed but
before it was released, it drew the entry over the grey the close had
just painted where the window had been.

The view is released under the Transcript lock now, and every telling of
it is made under that lock (TextCollector's comment), so a release waits
for a telling in progress and a telling that comes after finds the view
gone from the dependents.  A view told once its window is closed, or
while its window is being released and its own release waits for the
lock, draws nothing: an entry goes to the model, as 1983 sends it there
while the window is collapsed, so that it is in the TextCollector's
contents for a window opened on it later.  A view released by the very
process telling it -- a dependent told before it that closes the window
-- is released without waiting for the lock it holds, and its update:
finds it released and does nothing.  A writer whose telling fails gives
the lock back before its notifier stops it (Bugs10 SIDE-92; LibraryLocks
class>>releaseTranscriptBeforeWaiting), so a release does not wait on a
notifier: it waited for as long as one was open, and the desktop, whose
process the release runs in, answered nothing meanwhile.

What is not done: the desktop's close does not wait for the lock.  A
writer preempted part-way through drawing an entry, when the desktop
closes the window before the writer runs again, finishes its drawing
over the erased place.  Making the close wait would make the desktop
wait on any process writing to the Transcript; and a writer draws into the
Transcript's view, from its own process, while the desktop runs that
view's controller for the user, as in 1983.
"
Extension { #name : 'TextCollectorView' }

{ #category : '*Concurrency' }
TextCollectorView >> release [
	"Break the cycles between the receiver, its model, its controller and
	 its window -- under the Transcript's lock, so that a writer telling
	 the receiver of an entry finishes before the receiver is torn down
	 (Bugs10 SIDE-85; the comment above)."

	LibraryLocks holdingTranscriptUnlessHeld: [super release]
]

{ #category : '*Concurrency' }
TextCollectorView >> update: aParameter [
	"Show what the model, a TextCollector, says has changed: an entry
	 appended, the whole text changed, or the window to be brought to the
	 front.

	 1983's, doing nothing once the receiver is released, and drawing
	 nothing once its window is closed or being released, when an entry
	 goes to the model instead (Bugs10 SIDE-85; the comment above).  The
	 top view's controller is read with getController, not controller,
	 which makes a new one when the variable is nil -- as it is once the
	 window has been released."

	| top topController |
	model == nil ifTrue: [^self].
	top := self topView.
	(top ~~ self
		and: [top model == nil
			or: [(topController := top getController) notNil
				and: [(topController isKindOf: StandardSystemController)
					and: [topController isClosed]]]])
		ifTrue:
			[aParameter == #appendEntry ifTrue: [model appendEntry].
			^self].
	top isCollapsed ifTrue: [model appendEntry].
	(self controller isKindOf: TextCollectorController)
		ifTrue:
			[aParameter == #appendEntry
				ifTrue: [^controller appendEntry].
			aParameter == #update
				ifTrue: [^controller changeText: model contents asText].
			aParameter == #refresh
				ifTrue: [^controller viewToTop]]
]
