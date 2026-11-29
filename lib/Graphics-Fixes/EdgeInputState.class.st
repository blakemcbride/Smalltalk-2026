"
An InputState that remembers where the pointer was when a mouse button
last went down or came up (Bugs10 SIDE-42).

A menu chose the item under the pointer as it was when the desktop's
process came round to look, and not the item under the place where the
button was let go.  It reads the pointer live -- primitive 90 answers
wherever the pointer is at that instant -- and the buttons from what my
process has taken in from the input queue, and its loop, 1983's
PopUpMenu>>startUp:,

	[self buttonPressed: aSymbol] whileTrue: [self manageMarker]

asks about the button first and the pointer after.  A release and a move
that arrive together -- a hand that lets go and moves on before the image
has looked, or a script that posts both in one instant -- are taken in by
my process, which outranks the desktop's, at the start of the next slice;
and when the slice before had ended with the desktop's process between
the two questions, the button having answered `down' and manageMarker not
yet having read the pointer, the menu went on to read the pointer's new
place, marked the item there -- or no item, the pointer having left the
menu -- and then saw the button up and chose what it had marked.  Where
the slice ended is decided by the bytecodes run before it, so the outcome
was fixed for an image and changed with its layout: test_image's GUI-2
check failed on one image every time and passed on the same tree with an
unrelated method added, and SIDE-37 made the test scripts wait after
letting a menu go.  A probe of twenty-four menus, each let go on its first
item in the same instant as a move off the menu, chose nothing for two of
them, the same two every run.

The place a button changed is in the stream already.  The VM puts the
pointer's position into the queue ahead of every button's edge --
queue_transition in src/gfx/display.c flushes the held motion first, and
the window's own button events move the pointer to the event's place
before they queue the edge -- so when my process takes an edge, x and y
are where it happened, whatever the pointer has done since.  keyAt:put:
notes x @ y as it takes a mouse button's edge, before the button state
changes, so that whoever sees the change finds its place already there;
InputSensor>>buttonEdgePoint answers it as a cursor point; and a menu,
once its loop has seen the button change, marks the item under that
point (PopUpMenu>>markAtButtonEdge) and chooses that.

Only my own process writes edgePoint, and it writes it whole: a new Point
each time, never one changed in place, so a reader on another process has
the old place or the new one and never half of each.

A location word carries a coordinate of at most 4095 (the comment above
location_word_value in src/gfx/display.c says why), so on a display wider
or taller than that a place at the far side is noted at the limit;
InputSensor>>buttonEdgePoint takes such a coordinate from the pointer as
it is.

InputSensor class>>install makes one of me rather than a plain
InputState, and it is what the bootstrap and every image after it run.
"
Class {
	#name : 'EdgeInputState',
	#superclass : 'InputState',
	#instVars : [ 'edgePoint' ],
	#category : 'System-Support'
}

{ #category : 'mouse' }
EdgeInputState >> buttonEdgePoint [
	"Answer where the pointer was when a mouse button last went down or
	 came up, as the input queue placed it, or nil if none has."

	^edgePoint
]

{ #category : 'private' }
EdgeInputState >> keyAt: index put: value [
	"Take a key's or a button's edge as InputState does, noting first where
	 the pointer was if it is a mouse button's or a keyset key's -- BitMin
	 to BitMax, the codes whose edges are bits of bitState.  Noted before
	 bitState changes: see the class comment."

	(index >= BitMin and: [index <= BitMax]) ifTrue: [edgePoint := x @ y].
	^super keyAt: index put: value
]
