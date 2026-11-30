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

The place noted is not x @ y but primLocationTaken, primitive 215: the
whole coordinates of the location words x and y were taken from (Bugs10
SIDE-51).  A location word carries a coordinate of at most 4095 (the
comment above location_word_value in src/gfx/display.c says why), so on a
display wider or taller than that x and y stop at the edge, and a place at
the far side was noted at 4095; InputSensor>>buttonEdgePoint took such a
coordinate from the pointer as it was, which had moved on by then, and a
menu let go at 4500@150 in the same instant as a move to 1000@700 was let
go at 1000@150, outside it, and chose nothing.  The VM keeps the whole
coordinate beside each word and notes it as the word is taken, so the
primitive's answer agrees with x and y wherever they can say it and goes
on where they cannot.  Where it fails -- a VM without it, or no room for
the Point -- its body answers x @ y, which is what was noted before.

And what is noted is a cursor point: that place less the offset of the
cursor shown as I take the edge (Bugs10 SIDE-58).  The place the queue
gives is where the pointer was, and the image acts at the cursor point,
the pointer less the offset of the cursor shown (InputSensor>>
cursorPoint).  InputSensor>>buttonEdgePoint used to take the offset off
as it was asked, which is the offset of the cursor shown then and not of
the one shown when the button changed, so a gesture that changes the
cursor between the edge and its question was answered a place off by the
difference.  StandardSystemController>>move is one: the window follows
the cursor point under the origin cursor, whose offset is -2@-2, and the
place of the press that puts it down is asked after `showWhile:' has put
the cursor before it back, so the window went down two pixels above and
left of where it was shown following the pointer, and of where 1983's
put it -- test_image's SIDE-50 check had it at 640@420 for a press with
the pointer at 640@420, whose cursor point under the origin cursor is
642@422.  A process that waits for a press under the cross-hair cursor,
offset -7@-7, and asks once it has put the arrow back had the pointer's
400@300 where the cursor point, the pointer untouched since, was
407@307.  The offset is the one SIDE-55's press takes, for the reason
given below, and taking it off here rather than keeping it beside the
place keeps edgePoint one object, written whole.

I also keep the press that a mouse button's going down made until a
controller has taken it (Bugs10 SIDE-55).  Which window and which pane a
press belongs to is decided by questions every control loop asks on every
pass -- Controller>>isControlActive, isControlWanted, viewHasCursor and
the like -- and they asked where the pointer is, read live, while the
button they saw was the one my process had taken from the queue.  A press
with a move after it in one instant is taken in whole before any of them
looks again, so the press went to whatever the pointer had moved onto: a
press in one window's text with a move into another's in the same instant
was taken by the other.  InputSensor>>controlPoint answers those questions
with the place of the press for as long as it is pending, and
Controller>>controlLoop marks it taken once a controller has had a pass
with it; InputSensor's comment says why that and not more.

The press is an Association, made new for every press: its key is the
cursor point where the button went down, and its value whether a
controller has taken it.  The key is edgePoint, the edge's place less
the offset of the cursor shown as I take the edge, which is the cursor
that was shown when the button went down -- my process outranks every
process that could change the cursor, so none has run between the press
and my taking it -- rather than of the cursor shown when somebody asks.
A scroll bar changes the cursor's shape as it decides what a press in it
means, and the change moves the pointer so that the cursor point stays
where it was; the press's place, taken with the later cursor's offset,
moved by the difference.  Only my process makes a press or puts nil
here, and only a controller marks one taken, each writing a whole object
or a single slot, so neither undoes the other: a controller that marks a
press taken after my process has made a newer one marks the old one,
which is no longer pending anyway.

And I keep a click: a press of the red button that comes up before any
controller has taken it, with no other button held (Bugs10 SIDE-61).  A
controller learns of a press by seeing its button held, and a press and
its release that come in one instant -- a quick click the image is slow
to look at, or a script that posts both at once -- are taken in whole by
my process before any controller looks again, so nothing saw the button
down: a bit editor painted no cell for such a click in its view.  The
release leaves the press, as it was, in click, and the next press of any
button puts nil there, so a click is never older than the last press.
InputSensor>>pendingClick answers it while no controller has taken it,
and a controller that acts on it marks it taken with pressTaken:, as it
would a press; and a press a controller has taken before it comes up --
the bit editor marks its own as it paints the first cell -- leaves no
click.  The click is the press itself, the same Association, so marking
either marks both.  The controllers ask about a click where it went down,
as about a press, and those that act on a red press act on it as on a
press and a release at once (Bugs10 SIDE-62; InputSensor's comment has
the fault and Controller's says which); one that no controller acts on is
taken by the pass that knew of it or dropped by the dispatch, and is not
kept for a controller that comes to control later.

And a press that anything has seen held is not a click when it comes up
(Bugs10 SIDE-62).  Every question about the buttons comes to
mouseButtons, which notes the press pending, in seen, whenever it answers
with red down.  A click is what nothing saw held, and those are what the
controllers act on; but a press that comes up untaken was also every
press that something other than a controller waited for and let go --
Sensor waitButton in a do-it, StandardSystemController>>move's wait for
the press that puts a window down, a test that asks Sensor buttons with
no desktop running -- and kept as a click it was acted on afterwards, at
the place it went down, by whatever came to control: test_image's check
that a window under the pointer wants control answered false, the click
of the check before it, which had asked Sensor buttons about the press,
pinning the place every controller asks about.

seen is written by whichever process asks and read by mine as it takes
the release, and the two used to be able to cross (Bugs10 SIDE-66).  My
process outranks every process that asks, so it takes an edge whenever
one comes in, which on the desktop is at the start of a slice, and a
slice ends at whatever bytecode the desktop's process has reached:
inside mouseButtons, between its reading the buttons and its noting the
press, as readily as anywhere.  A release taken there found the press
not yet noted and kept it as a click, and mouseButtons then answered red
down for it, so whoever asked acted on a press held that was also kept
as a click, to be acted on again afterwards: a probe in which a process
of a higher priority took the release of each press at the next tick of
the clock, while a process below it pressed and asked mouseButtons in a
loop, found 61 presses in three seconds that mouseButtons had answered
held and that were kept as clicks all the same.  The controllers that
act on a red press mark it taken, which hid it for them; a modal wait
does not, and since a click is acted on by every kind of controller it
would have been acted on by the next.  So mouseButtons reads the press
and the buttons as one -- the press, the buttons, and the press again
until it has not changed between, every press being a new object -- and
having noted the press as seen, looks at the click: if the press it saw
held has become the click, a release having been taken in between, it
marks it taken, as a controller would, since it saw it held.  My process
takes an edge whole between two bytecodes of the asker's, so a release
taken before the press is read the second time sends mouseButtons round
again to find the buttons up, one taken before the press is noted is
taken back by the look at the click, and one taken after finds the press
noted; there is no other place for it.  That is the one interpreter of
the desktop; under -serve, where processes run on many workers at once,
there is no window and no edge ever comes in.

And the click of every button is kept, with the button that made it, in
button -- 4 for red, 2 for yellow, 1 for blue, as bitState has them
(Bugs10 SIDE-67).  SIDE-61 kept red's alone, the one the controllers it
was made for act on, so a quick click of yellow or blue in a window --
the hand that clicks before the image has looked, the script that posts
both edges at once -- opened no menu and did nothing at all, where a
slow one opens the menu and, let go where it went down, chooses the item
put under the pointer.  pendingClick still answers red's, which is what
the controllers that act on a red press ask for, and pendingClick: the
click of the buttons a mask names; the press is noted as seen whichever
button holds it, a press being pending only while its button is down.
And while a controller acts on a click of yellow or blue I keep, in
acting, that click and the controllers acting on it, so that the menu
the activity opens can take it, and a controller that passes control on
from its activity -- a window with no yellow menu of its own, a text or
a list with none, which send controlActivity again -- does not act on it
twice (InputSensor>>actOnClick:by:during: has the reason).  Only the
desktop's process writes acting; my process never reads it.

And a click stays the last one made, taken or not, until the next press
(Bugs10 SIDE-69).  Whether a controller has taken it is a question for the
controllers; a modal wait asks another -- whether a click has been made
since it began -- and lastClick: answers it whatever any controller has
done.  The waits asked pendingClick:, which answers only a click no
controller has taken, and a wait in a process of its own beside the
desktop's, at the desktop's priority, lost every click the desktop looked
at first: ControlManager>>searchForActiveController drops a click no window
wants, and a controller in control takes the one its pass knew of, so the
wait went on to the next press made slowly, where a press held is seen by
both.  InputSensor's comment has the probe.

InputSensor class>>install makes one of me rather than a plain
InputState, and it is what the bootstrap and every image after it run.
"
Class {
	#name : 'EdgeInputState',
	#superclass : 'InputState',
	#instVars : [ 'edgePoint', 'press', 'click', 'seen', 'button', 'acting' ],
	#category : 'System-Support'
}

{ #category : 'mouse' }
EdgeInputState >> buttonEdgePoint [
	"Answer the cursor point where a mouse button last went down or came
	 up -- the place the input queue gave, less the offset of the cursor
	 shown then (Bugs10 SIDE-58; see the class comment) -- or nil if none
	 has.  A new Point for every edge, never changed in place."

	^edgePoint
]

{ #category : 'private' }
EdgeInputState >> keyAt: index put: value [
	"Take a key's or a button's edge as InputState does, noting first where
	 the pointer was if it is a mouse button's or a keyset key's -- BitMin
	 to BitMax, the codes whose edges are bits of bitState.  Noted before
	 bitState changes: see the class comment."

	(index >= BitMin and: [index <= BitMax]) ifTrue: [
		"The cursor point of the edge, with the offset of the cursor shown
		 as it happened, not of whichever is shown when somebody asks
		 (Bugs10 SIDE-58; see the class comment)."
		edgePoint := self primLocationTaken - self cursorOffset.
		"A mouse button -- the first three codes -- makes a press as it
		 goes down and ends the one pending as it comes up (Bugs10
		 SIDE-55; see the class comment)."
		index <= (BitMin + 2) ifTrue: [
			value = 1
				ifTrue: [
					click := nil.
					press := edgePoint -> false]
				ifFalse: [
					"A button coming up on a press no controller has
					 taken, with neither of the others held, leaves that
					 press as a click (Bugs10 SIDE-61) -- the red button's,
					 and the yellow's and the blue's too, with the button
					 noted first (Bugs10 SIDE-67) -- unless something saw
					 it held (Bugs10 SIDE-62); see the class comment.
					 bitState still has the button down here."
					(press notNil
						and: [press value not and: [press ~~ seen
						and: [(bitState bitAnd: (7 bitXor: (1 bitShift: index - BitMin))) = 0]]])
							ifTrue: [
								button := 1 bitShift: index - BitMin.
								click := press].
					press := nil]]].
	^super keyAt: index put: value
]

{ #category : 'mouse' }
EdgeInputState >> mouseButtons [
	"Answer the status of the mouse buttons, an Integer between 0 and 7,
	 as InputState does, noting the press pending as seen held when a
	 button is down, so that it is not a click when it comes up (Bugs10
	 SIDE-62; see the class comment) -- any button, now that every
	 button's click is kept (Bugs10 SIDE-67).

	 The press and the buttons are read as one, and a press seen held
	 that a release taken meanwhile has made a click is marked taken
	 (Bugs10 SIDE-66; the class comment has the fault)."

	| buttons current |
	[current := press.
	 buttons := bitState bitAnd: 7.
	 current == press] whileFalse.
	(buttons ~= 0 and: [current notNil]) ifTrue: [
		seen := current.
		click == current ifTrue: [current value: true]].
	^buttons
]

{ #category : 'mouse' }
EdgeInputState >> pendingClick [
	"Answer the click the red button last made that no controller has
	 taken, or nil (Bugs10 SIDE-61; see the class comment).  It is the
	 press that came up untaken, an Association as pendingPress answers:
	 its key is the cursor point where the button went down, its value
	 whether it has been taken."

	^self pendingClick: 4
]

{ #category : 'mouse' }
EdgeInputState >> pendingClick: aMask [
	"Answer the click last made that no controller has taken, if the
	 button that made it is one of those aMask has a bit for -- 4 red, 2
	 yellow, 1 blue -- or nil (Bugs10 SIDE-67; see the class comment).
	 The click and its button are read as one, by lastClick:."

	| current |
	current := self lastClick: aMask.
	^(current notNil and: [current value not])
		ifTrue: [current]
		ifFalse: [nil]
]

{ #category : 'mouse' }
EdgeInputState >> lastClick: aMask [
	"Answer the click last made, if the button that made it is one of those
	 aMask has a bit for, whether a controller has taken it or not, or nil:
	 what a modal wait notes as it begins and asks about as it waits, a
	 click that is not the one it noted having been made since (Bugs10
	 SIDE-69; see the class comment).  The click and its button are read as
	 one, as mouseButtons reads the press and the buttons: my process writes
	 both as it takes a release."

	| current made |
	[current := click.
	 made := button.
	 current == click] whileFalse.
	^(current notNil and: [(made bitAnd: aMask) ~= 0])
		ifTrue: [current]
		ifFalse: [nil]
]

{ #category : 'mouse' }
EdgeInputState >> acting [
	"Answer the click of yellow or blue that controllers are acting on and
	 the controllers acting on it, an Association, or nil (Bugs10 SIDE-67;
	 see the class comment and InputSensor>>actOnClick:by:during:)."

	^acting
]

{ #category : 'mouse' }
EdgeInputState >> acting: anAssociation [
	"Note the click controllers are acting on and those acting on it, or
	 nil for none (Bugs10 SIDE-67; see acting)."

	acting := anAssociation
]

{ #category : 'private' }
EdgeInputState >> cursorOffset [
	"Answer the offset of the cursor shown now, which is the one that was
	 shown when the edge I am taking happened (Bugs10 SIDE-55 and
	 SIDE-58; see the class comment).  My process takes every input
	 event, and a failure here would end it, so where nothing has shown a
	 cursor the offset is none."

	| cursor |
	cursor := Sensor isNil ifFalse: [Sensor currentCursor].
	^cursor isNil ifTrue: [0 @ 0] ifFalse: [cursor offset]
]

{ #category : 'mouse' }
EdgeInputState >> pendingPress [
	"Answer the press a mouse button made going down that is still held
	 and that no controller has taken yet, or nil (Bugs10 SIDE-55; see the
	 class comment).  It is an Association: its key is the cursor point
	 where the button went down, its value whether it has been taken."

	| current |
	current := press.
	^(current notNil and: [current value not]) ifTrue: [current] ifFalse: [nil]
]

{ #category : 'private' }
EdgeInputState >> primLocationTaken [
	"Answer where the location words I have taken last put the pointer,
	 whole: x @ y, but past 4095 too, which a word cannot carry (Bugs10
	 SIDE-51; see the class comment).  Fails, and answers x @ y, where the
	 VM has no such primitive or no room for the Point."

	<primitive: 215>
	^x @ y
]
