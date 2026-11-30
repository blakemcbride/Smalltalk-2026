"
Cursor>>showGridded:, which warps the pointer only when it is not on its
grid point already (Bugs10 SIDE-68).

1983's puts the pointer at the grid point nearest the cursor point every
time it is sent, and Rectangle class>>fromUser:, its one sender, sends it
on every pass of both its loops -- while it waits for the press, with the
origin cursor, and while the button is held, with the corner cursor -- so
with the grid of 1@1 that `Rectangle fromUser' uses it warps the pointer
to where it already is, over and over.  On the Alto that was a store to
the place it had just been read from.  Here the image runs in slices, and
the pointer moves between them -- a hand's motion is delivered by the
pump, a script's by -inject, both between slices -- so a slice that ended
after the read and before the warp put the pointer back where it had been
read, undoing whatever move had come in between: a script that ran
`Rectangle fromUser' from a workspace's menu and then moved to 200@400,
waited twenty slices and pressed had the rectangle framed from 298@268,
where the menu had left the pointer, every time; and a hand moving while
fromUser: waits loses the motion of every slice that ends there.  Every
warp is also echoed by SDL as a motion event, and the pump took all but
the first echo after a scripted move for the hand's own motion, which put
the pointer back as well (src/gfx/display.c, drop_queued_motion, has that
half).

So the pointer is read once, the warp is worked out from that one read,
and it is made only if it would move the pointer: for a grid of 1@1 and
the cursor already shown, never.  A coarser grid still pulls the pointer
onto its grid, as it is meant to.

And a cursor with a new offset is shown with its hot spot where the old
one's was, on the grid (Bugs10 SIDE-70).  1983's warps the pointer to the
grid point plus the receiver's offset, which puts the receiver's hot spot
on the grid already, and then sends InputSensor>>currentCursor:, which,
seeing the offset change, moves the pointer by the difference between the
two offsets once more, so that the cursor point came to rest that
difference away from the grid point its comment promises.  Here the
pointer is the cursor -- `Cursor cursorLink: false', which fromUser:
sends first, does nothing (primitive 92) -- so the second warp moves a
pointer the first has moved already, and Rectangle class>>fromUser:, the
one sender, framed its rectangle from two pixels above and left of where
the pointer pointed, the origin cursor's offset being -2@-2 against the
arrow's 0@0, and showed the corner cursor, -14@-14, twelve pixels above
and left of the corner it was to drag: a press and a release with no move
where a menu had left the pointer, 300@270, answered `298@268 corner:
299@269', and the corner cursor was let go at 287@257.  The warp here
puts the cursor point on the grid with the offset of the cursor shown,
and leaves the new offset to currentCursor:, the one place an offset's
change is made good, so the same press and release answer `300@270
corner: 301@271' and leave the cursor point at 301@271.  1983's
currentCursor: was kept as it was: every other cursor change goes through
it alone, and moves the pointer once.  It has since been restated so that
it makes that move in one step, from wherever the pointer is as it moves,
since its read and its warp had the race this method had (Bugs10 SIDE-71;
InputSensor.extension.st).

And the read and the warp here are made in one step too (Bugs10 SIDE-72).
The warp was still worked out from a read through primitive 90 and made
through primitive 91 hundreds of bytecodes later, after Point>>grid:'s
fractions, so the race stayed wherever this warps at all: for a grid
coarser than 1@1 -- `Rectangle fromUser: 40@40', `Form fromUser: 8@8' --
with the pointer off its grid point, which it is after every move.  A
slice that ended between the two put the pointer on the grid point of the
place it had been read at and undid the move made between the slices.  It
takes the read to come late in a slice, after other work, as it does in a
process that shares the processor with a busy one: a probe that sent this
with a grid of 16@16 in a loop after twenty thousand bytecodes of other
work, while a script moved the pointer off the grid and a slice later to
another place, three hundred times, had 21 of the second moves undone.
Moving by the difference through primCursorLocMoveBy: would not have
closed it, since the difference is worked out from the place read before
it: a move made between would be carried along by a snap meant for
another place, and the pointer left as much as a whole step of the grid
from the point nearest the move.  primCursorLocGrid:offset:, primitive
217, reads the pointer, grids it as Point>>grid: does and warps it there
inside one bytecode, warping only if that moves it.
"
Extension { #name : 'Cursor' }

{ #category : '*Graphics-Fixes' }
Cursor >> showGridded: gridPoint [
	"Make the current cursor shape be the receiver, forcing the location of
	 cursor to the point nearest gridPoint.

	 1983's, with the pointer left alone when it is already where the warp
	 would put it (Bugs10 SIDE-68), with the receiver's offset left to
	 currentCursor:, which 1983's applied as well, so that the hot spot
	 moved by it twice (Bugs10 SIDE-70), and with the read and the warp
	 made in one step by primCursorLocGrid:offset:, so that a move made
	 between them is not undone (Bugs10 SIDE-72; the comment above)."

	Sensor primCursorLocGrid: gridPoint offset: Sensor currentCursor offset.
	Sensor currentCursor: self
]
