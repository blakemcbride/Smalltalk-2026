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

So the pointer is read once, the warp is worked out from that one read as
1983's works it out, and it is made only if it would move the pointer: for
a grid of 1@1 and the cursor already shown, never.  A coarser grid still
pulls the pointer onto its grid, as it is meant to, and a cursor with a
new offset is still put on its hot spot as 1983's puts it -- the pointer
moved by the new offset, and once more by currentCursor:, which is 1983's
too.
"
Extension { #name : 'Cursor' }

{ #category : '*Graphics-Fixes' }
Cursor >> showGridded: gridPoint [
	"Make the current cursor shape be the receiver, forcing the location of
	 cursor to the point nearest gridPoint.

	 1983's, with the pointer read once and left alone when it is already
	 where the warp would put it (Bugs10 SIDE-68; the comment above)."

	| here there |
	here := Sensor mousePoint.
	there := (here - Sensor currentCursor offset grid: gridPoint) + self offset.
	there = here ifFalse: [Sensor primCursorLocPut: there].
	Sensor currentCursor: self
]
