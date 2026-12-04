# The window, and what the 1983 interface expects of you

Two things about running `./st2026 -run st2026.image` surprise everyone, and neither is a
fault. This file is here so they are surprising once.

## The screen is the window

The Smalltalk display is a `Form` — three fields and a word array — and the image asks
`Display extent` every time it wants to know how big the screen is. Nothing caches it. So
rather than fit a fixed 640x480 screen into whatever window the window manager hands back,
the window is measured when it opens and **the Form is grown to fill it**.

The Form's identity is kept, because `Display` is reachable from `ScheduledControllers`,
from every controller and view, from `Cursor`, and from the VM state word a snapshot
carries. Only the three fields change. The old pixels are copied in and the new area filled
with the desktop halftone, so the screen is right the instant it changes — the image is
never asked to redraw and never learns that anything happened. Windows stay where they
were; the new space is desktop. `ScheduledControllers restore` then re-reads
`Display boundingBox` on its own, which is why "restore display" does the right thing
afterwards without being told.

The window opens as soon as the image has a display Form: at the end of the slice that
made it, and, when every process waits before that slice ends, in the wait (Bugs10
SIDE-125). `-run` opened it only between slices, and a slice is 20,000 bytecodes, so a
start-up that set the display and then waited within its first slice — on a `Delay`, a
`Semaphore`, the key it was about to ask for — had no window for as long as it waited:
`Display beDisplay` and a `Delay` of 300 ms answered `Sensor hasWindow` false, and a
start-up that then waited for a key ended `every process was blocked` before any window
was shown, the window being the one thing that could have ended the wait. The idle pump
(`pump_while_idle` in src/main.c) opens it now, and a window still to open counts as a
wait the window can end, so the scheduler idles for it rather than give its verdict; a
window that cannot be opened ends the run there as it does between slices. test_image's
SIDE-125 check types a key at such a start-up.

This matters most under a **tiling window manager**. i3 answers a request for 1280x960 with
its tile — 956x1557 here. 4:3 does not fit a 0.61 aspect at any scale, so better than half
the tile stayed border however the fitting was done. Now the desktop is 956x1557 and there
is no border at all.

The screen only ever **grows**. Shrinking it would put scheduled windows off the screen,
where MVC gives you no way to reach them.

Past 4,095 pixels the input stream says the edge. The Blue Book's event words carry a
coordinate in twelve bits, and `InputState>>run` takes `word bitAnd: 4095` as it, so on a
Form grown wider or taller than that a position has no word that holds it; the VM puts 4,095
there rather than the low twelve bits, which put a click at 4500@100 at 404@100. Nothing that
tracks the pointer reads those words: `Sensor mousePoint` is primitive 90, which answers the
whole position. What acts where a button changed — a menu's choice, a window's frame,
`Sensor waitButton` — needs the place in the words queued ahead of each button's edge
(`InputSensor>>buttonEdgePoint`, Bugs10 SIDE-42 and SIDE-50), so the VM keeps the whole
coordinate beside each location word and notes it as the image takes the word, and primitive
215 answers the last one taken; `EdgeInputState` notes that as it takes an edge. A coordinate
at 4,095 used to be taken from the pointer as it was by then, which put a menu let go at
4500@150 with a move after it where the pointer had gone (Bugs10 SIDE-51).

And it fills the window at **1:1**. A bigger window is more desktop, not the same desktop
under a magnifier — the two are alternatives, and doing both means dividing the window by a
scale and then growing the Form to fill it again. The automatic scale therefore decides how
big the window *opens* and stops there.

It did not always stop there, and the way it failed is worth keeping. The scale used to be
held for as long as the window could still show the image's own 640x480 at it, tested
against the Form — which only ever grows, so the scale only ever fell and could never climb
back. One window size then had two answers, depending on how it got there, and the
threshold sat right in the middle of the sizes a tile actually takes: on a 3840x1600 desktop
the automatic scale is 2, so i3's two-column tile at 1916 kept the doubling and its
three-column tile at 1276 — 638 a side, two pixels under 640 — did not. Same machine, same
image, same binary, and every window and every glyph twice the size it was the run before,
decided by what else was on the workspace. Resizing the window once fixed it permanently,
which was the ratchet being heard from rather than a cure.

### The image has to be told, or the mouse dies

Growing the Form is only half of it, and the other half fails in a way that looks nothing
like a display fault. `ControlManager>>searchForActiveController` offers control only to a
controller whose view contains the cursor, and the one that answers for the desktop is
`screenController`, whose view was windowed to `Display boundingBox` **when the snapshot was
taken**. Grow the screen and that rectangle is stale: with the cursor in the new area no
controller wants control at all, the search loop spins for ever, and the buttons are never
read. The desktop looks perfect and no mouse button does anything.

`ControlManager>>restore` is the message that fixes it, and a message cannot be sent from C
between bytecodes — the reply would land on the stack of whatever frame was interrupted, one
slot above where its own bytecodes expect to find things. So the VM does what
`View>>setWindow:` does, which is a state change rather than a computation: set the window,
drop the viewport, and unlock the cached transformation and inset box so the image
recomputes them next time it asks.

Between bytecodes means between any two: the pump runs between slices of the desktop's
interpreter, and a slice can end inside a method that has just checked one of those caches.
1983's `View>>insetDisplayBox`, `displayTransformation` and `getViewport` compute the cache
while it is nil and then answer the variable read again, so a desktop caught between the
two answered nil: at start-up, as the display was first fitted to the window,
`ScreenController>>isControlWanted` failed with `expandBy:` sent to nil and put up a
notifier (Bugs10 SIDE-77, SIDE-78). `lib/Graphics-Fixes` restates the three to answer the
value they checked or computed.

A slice can also end inside the computation, after it has read the old window and before it
stores what it made of it, and 1983's stores it over the nil the VM has just put there: the
screen view keeps the box of the old size, and with it the desktop's region for taking control
and opening its menu, until something unlocks the view again. A start-up process asking for
the box in a loop at the first fit kept the 640x480 box on a 1024x768 display in 10 of 20
runs (Bugs10 SIDE-84). So a computation marks the variable before it starts, with an object
of its own, and keeps its value only over that mark, by compare-and-swap; the VM's nil over
the mark makes the swap fail, and the value is answered once and computed again at the next
use. The VM's half is unchanged: it stores nil, as `View>>unlock` does.

Every field is located **by name**, through the class's own `instanceVariables`. If any name
is missing the screen is not resized at all — a letterboxed 640x480 desktop is a much
smaller disappointment than a desktop whose mouse does nothing. `ST_DISPLAY_TRACE=1` names
the step that refused.

`ScheduledControllers` itself is found in `Smalltalk` by the reader the bootstrap and the
compiler use (`BOOT_image_association`), which takes a dictionary in either of its two shapes:
1983's, whose Associations are in its own indexed part, and Pharo's, whose Associations are in
an `array` instance variable, the shape `profiles/pharo-collections` and `pharo-weak` give
`SystemDictionary` by superseding `Dictionary`. The VM used to walk `Smalltalk` for the first
shape only, so in those two profiles' images every global it asked for was nil: the desktop
stayed 640x480 letterboxed in a 1024x768 window (`the image has no ScheduledControllers`), the
changes file was not named after an image copied to a new name, and `-disasm` found no class
(Bugs10 SIDE-101). The same walk never read the Xerox `VirtualImage` either, whose object 18
is the Association `Smalltalk -> a SystemDictionary` rather than the dictionary; the reader
looks one level in and finds it, so that image is resized too, and `-disasm` reads it. Every
image is resized.

| | |
|---|---|
| `ST_DISPLAY_SCALE` | **physical** pixels per display pixel. The only way to magnify while fitting is on, and it is honoured as asked — the desktop becomes the window divided by it |
| `ST_DISPLAY_WINDOW` | `WxH` in **physical** pixels — open the window at exactly this size, 1 to 16384 a side; any other value is reported and the window opens at its usual size. How a tiling manager's behaviour is reproduced anywhere else |
| `ST_DISPLAY_FIT=off` | keep the image's screen size and letterbox it, as before |
| `ST_DISPLAY_THEME` | `paper` (default), `classic` (pure black on pure white), `dark` |
| `ST_DISPLAY_PRESENTATION` | `integer`, `letterbox`, `stretch` — only reachable when fitting is off, or the window is smaller than the screen |
| `ST_DISPLAY_TRACE` | report why a resize was refused |

### Points are not pixels, and the arithmetic counts pixels

Every number above is a count of **physical** pixels on the panel, and for a
while it was not.

SDL measures windows in screen coordinates — points — and on a desktop with
no scaling set a point is a pixel, so the two were interchangeable on every
machine this was developed on. They are not interchangeable on a Windows
desktop at 125% or 150%, or on a Retina Mac. There the Form was grown to fill
the window *in points* and something downstream — the compositor, or SDL's
own renderer — resampled the result up to the panel by a fraction.

That is precisely the thing integer presentation exists to prevent, arrived
at from underneath: some display pixels ended up 1 physical pixel wide and
some 2, and no amount of choosing `SDL_LOGICAL_PRESENTATION_INTEGER_SCALE`
could help, because the fraction was applied after the renderer was done.

A one-bit screen shows this better than anything else could. The desktop
halftone is an exact 50% checkerboard, and a checkerboard is the worst
possible input to a fractional resample: the beat between the pattern and
the sampling grid walks across the screen. It was reported as "the
background is uneven", which is exactly what it is — evenly dithered down
one side and washed out down the other.

So the window is created with `SDL_WINDOW_HIGH_PIXEL_DENSITY`, which makes
the drawable the panel's own size instead of a point-sized surface someone
else stretches, and every measurement — the fit, the presentation choice,
the scale, and the size the startup line reports — is
`SDL_GetWindowSizeInPixels`. The display's own bounds are converted through
`SDL_GetDisplayContentScale` before a scale is chosen from them, so a dense
screen answers with a larger integer scale rather than with a fraction.

On an unscaled display none of this changes anything, which is the point: a
point is a pixel there and every number is what it was.

### A halftone is a moire detector, and will catch your compositor

The desktop background is an exact 50% checkerboard: alternate pixels, ink
and paper. At 1:1 that is flat warm grey to the eye, and it is *supposed* to
be flat — a 50% stipple looks like 50% grey, which is the whole idea.

It is also the most sensitive test pattern in common use. A checkerboard sits
exactly at the Nyquist frequency, so ANY resample, by any ratio however close
to 1, beats against it: bands where the phase aligns and the pixels stay
black and white, bands where it cancels and they average to grey. The result
reads as "the background is uneven", and it is the last thing to have touched
the pixels that did it, not this program.

Worked example, because it cost several rounds to find. A Windows guest under
`quickemu --display sdl` reported, through `ST_DISPLAY_TRACE=1`:

    form 640x480 at 1x, integer -- window 640x480, in pixels 640x480,
    render target 640x480, density 1.00, display scale 1.00

Every number equal, integer presentation, nearest-neighbour texture: no
resample is arithmetically possible inside st2026. The screenshot nevertheless
showed banding. Measuring it settled where from:

- Autocorrelation along a row: -1.00 at lag 1, +1.00 at lag 2. The
  checkerboard is intact and exactly period-2, so nothing *geometric* had
  happened to it.
- The commonest colour in the desktop was (136,133,127), which is the exact
  midpoint of paper (246,242,233) and ink (27,24,21) — averaging, not
  distortion.
- The amplitude envelope had nulls every 480 pixels.

That last number names the culprit. A period-2 pattern scaled by *s* nulls
every `1/(1-s)` pixels, so 480 means `s = 1 - 1/480`, and for a 1920-wide
guest that is a host window 1916 wide — four pixels short, 0.2%. The
tiling window manager on the host hands out 1916-wide tiles; QEMU's SDL
window took one and scaled the guest's 1920 into it. Simulating exactly that
reproduces null spacing 480, 478, 480.

**The rule.** If the halftone bands, check `ST_DISPLAY_TRACE=1` first. If the
form, the window, the pixels and the render target are all equal and the
presentation is integer, st2026 has handed over an exact image and something
downstream — a VM display, a compositor scaling a non-1:1 window, a monitor
not running at its native resolution — is resampling it. The fix is there:
make that stage 1:1, usually by matching the guest or window size to the
framebuffer rather than by changing anything here.

## The menus are press-and-hold

There is no click-to-open menu anywhere in this interface. **Press and keep the button
down**, and the menu stays up only while you hold it; drag onto the item you want and
release there. A click — press and release without moving, quick or slow — is that gesture
with no drag, and it **chooses**: the menu opens with the item last chosen from it (the
first, the first time) under the pointer, and the release chooses the item under the place
the button came up, so a click repeats the menu's last command. In a workspace whose last
yellow-menu choice was `do it`, each yellow click does it again; after `cut`, it cuts. To
put a menu away without choosing anything, move off it before you let go. That is 1983's
`PopUpMenu>>startUp:`, which puts the pointer on the current item (below), and a click
made in one instant acts as a slow one does (Bugs10 SIDE-67). This section said a click
looks like nothing happened, which it did only while a click of yellow or blue was lost
before the menu could see it held (Bugs11 GUI-6).

Blue is the window menu, yellow the view's own menu, red selects. On a three-button mouse
that is **left = red, middle = yellow, right = blue**.

### Moving and closing a window

There is no title bar to drag and no close box. **Hold the right button** anywhere over a
window and you get its menu:

```
under  move  frame  collapse  close
```

Drag onto the one you want and release. `close` closes it, `frame` asks for a new rectangle
the way opening did, and `collapse` shrinks the window to just its label tab, which is still
there and still has this menu.

`move` has a second step that surprises everyone: when you release on `move`, **the window
follows the pointer with no button held down**, and you *click* to drop it. That is
`StandardSystemController>>move` —

```smalltalk
form follow: [Sensor cursorPoint] while: [Sensor noButtonPressed]
```

— it tracks *while no button is pressed*, which is the opposite of every drag written since.
All five items were checked end to end: `close` returns the screen to bare desktop, `move`
relocated a window from rows 40–400 to 502–799, `collapse` leaves the tab.

**The pointer jumps onto the menu, and it is supposed to.** A menu is displayed centred on
the cursor, translated if that would put it off the screen, and then it puts the cursor back
on its own current item — `Sensor cursorPoint: marker center`, the second line of
`PopUpMenu>>startUp:`. That warp is primitive 91, and it used to do nothing here, on the
grounds that the host owns the pointer. The host owns the pointer's *shape*; 1983 owns its
*position*. Near an edge the menu moves and the pointer did not follow, so `manageMarker`
found the cursor outside the frame, `markerOff` set the selection to nothing, and releasing
the button chose nothing — a click that did not register, coming right the moment you moved
the mouse into the menu. Red was never affected, because red does not raise a menu.

`StandardSystemController>>move`, `StandardSystemView>>getFrame` and `Rectangle>>fromUser`
warp too, and now work for the same reason.

## The text is antialiased, and the image cannot see it

The display is one bit a pixel and has to stay that way. BitBlt is the Blue Book's, byte for
byte against the Xerox traces, and every rule the image draws with — over, under, reverse,
the grey halftones — is defined on single bits. Giving `Form` a depth would be a different
system. (It departs from the book in one place, where the book's own simulation is wrong: a
Form copied onto itself, rightward along the same rows and within one word, is moved here and
was left unchanged there — Bugs07 GUI-1, which is what `magnifyBy:` of a narrow form relies on.)

So the smooth text is not *in* the image. There is a second plane, ink coverage from 0 to
255, and the window is painted from it wherever it has anything to say. It is filled by
**recognising text**: a blit whose source is exactly the strike — `ST_FONT_STRIKE_WIDTH`
by `ST_FONT_HEIGHT` in `src/gfx/font_face.h`, 1136 by 26 for the checked-in face and
whatever `make font` writes for another, which nothing else in the system is — is a
character being drawn, and the source x says *which* character,
because that is precisely what the xTable means. The same glyph is stamped from an eight-bit
coverage table at the same advance, so the two agree by construction: the image lays out
from the one-bit strike, and the screen shows the eight-bit one. Only a character drawn as
black ink is stamped: rule over, with no mask or a solid black one. The plane holds black
coverage and the window shows it in place of the Form, so a character drawn with any other
rule or mask — reverse, erase, under, a grey halftone — is one more of the blits below
(Bugs10 GUI-3).

Anything else that lands on the display **drops** the coverage under it. That is the
conservative half and it is what keeps this honest — scroll a pane, clear a window, invert a
selection, and the shadow gives up and the one-bit pixels show through. Text comes back
smooth the moment it is drawn again. A selected line is one-bit for exactly this reason.
Modelling what every rule does to coverage is how you end up with a second graphics system
that disagrees with the first.

## The face

`tools/make_font.py` rasterises an outline font into the two tables in `src/gfx/font_face.c`
— the one-bit strike the image measures from, and the coverage map the screen shows.

**Building this system needs no font, and no Python.** Those tables are ordinary checked-in
C. The generator exists only to change the face, its size or its leading, and *it* needs
Pillow and the font installed:

```sh
make font                                    # Inter at 18, lead 3
make font FONT=/path/to/Face.ttf SIZE=15 LEAD=2
make && ./st2026 -bootstrap -profile profiles/st2026.profile -o st2026.image
```

The image must be rebuilt afterwards, for the reason below.

The generated header records the source font's path, name, size, lead and **SHA-256**. The
hash is the part that matters: "Inter" is not one font, and two versions of a family
rasterise differently at the same size, so without it "regenerated from Inter" would not be
a reproducible statement. `make font` against the recorded hash reproduces the checked-in
tables byte for byte.

It is currently **Inter at 18 pixels with 3 rows of lead**, under the SIL Open Font License
1.1. What that obliges, and what to do if you regenerate from a different font, is in
[`LICENSING.md`](LICENSING.md).

Two things the generator has to get right, both found the hard way:

**Each glyph is rendered into its own cell**, not as one long string. A strike font is
columns — the image copies exactly `advance` of them — and several faces have ink left of
the origin. Inter's `j` hooks back under the letter before it, so drawing the row in one go
let it write into the `i` cell, and every `i` in the system then carried a fragment of a `j`
below it.

**The lead is blank rows below the descenders**, and it is the only way this system has of
separating lines. `TextList class>>initialize` fixes a list's grid with
`ListStyle gridForFont: 1 withLead: 0`, and `gridForFont:withLead:` answers
`font height + lead` — so with the lead of zero the 1983 sources ask for, lines sit exactly
one cell apart and a descender nearly touches the next line's ascenders. Padding the cell is
the same thing done where we do have a say.

The face is **proportional**, which is most of what stopped the interface reading as a
terminal from 1980: `widthOf: $A` is 11 and `widthOf: $i` is 4, where every character used
to be 8.

And one thing the *bootstrap* has to get right: `TextStyle>>newFontArray:` takes its line
grid and baseline from `TextConstants` — `DefaultLineGrid` 16 and `DefaultBaseline` 12,
which are 1983's numbers for 1983's font. Any face taller than sixteen rows is clipped by
the default style, with the baseline six rows above where the glyphs were drawn. Lists
escape it because `TextList` calls `gridForFont:withLead:` for itself; nothing else does, so
the bootstrap sends it to the default style too.

Changing the face means rebuilding the image — `TextList` fixes its line grid from
`font height` at class-initialisation time and `PopUpMenu` composes its labels into a Form
once, so an image built with one face cannot be shown another. The VM says so at startup
when they disagree.

## The clipboard is the system's

1983's text editor kept its clipboard in a class variable, `CurrentSelection`
of `ParagraphEditor`, and nothing outside the image could see or fill it.
`lib/Clipboard` makes `copy` and `cut` put the selection on the system's
clipboard too (SDL3's `SDL_SetClipboardText`) and `paste` take the system's
whenever it holds text — the image's own copy with its emphasis, anyone
else's as it comes, and straight after typing at the caret rather than over
what was typed — so the last thing copied on either side of the window is
what pastes. Primitive 210 is the
whole of the VM's part — is there a window, what is on it, put this on it —
and it calls SDL only from the thread that runs the window, which under
`-run` is the one running bytecodes; under `-serve` there is no window and
the image is told so, and the editor is left with its own buffer as in 1983.
Its first question, whether there is a window, is `InputSensor>>hasWindow`'s
too: `Object>>canAskUser` asks it, so that under `-run` a menu, a prompt or a
wait for a click asked before the desktop's first search waits for the person
(Bugs10 SIDE-113 and SIDE-118).
Line ends are translated in the image (CR in, LF out); bytes are otherwise
as they come, so a non-ASCII character arrives as its UTF-8. The image's own
copy is recognised by what it comes back as after both translations, kept
beside it when it is put, so a copy holding CR LF or a lone LF — text read
from a file or a socket — pastes back as it was and not as CR CR or CR.

The same primitive's command 3 answers whether a window can ever open in
this run: no under `-serve` and a bootstrap, which never open one nor read
input. `InputSensor>>canHaveUser` asks it for `Object>>canOpenUserInterface`,
so that an image saved from a running desktop, whose desktop's process is
resumed under `-serve`, does not take itself for a desktop there (Bugs10
SIDE-117). The desktop's loops ask it too, at each pass, and suspend the
desktop's process where the answer is no, rather than go round headless on a
worker for as long as the server runs (Bugs10 SIDE-120; doc/CONCURRENCY.md).
And command 4 answers whether the desktop's loops may wait for input between
passes, below.

## An idle desktop waits for input

1983's desktop is two polling loops: `ControlManager>>searchForActiveController`
asks every window whether it wants control, and `Controller>>controlLoop` runs
the activity of the window, and the pane, that has it. Each went round a pass
and a yield at a time whether anything had happened or not, so an idle desktop
held a core at full speed for as long as the window was up -- 3.98 s of
processor in 4 s under SDL's dummy driver with the pointer on the bare desktop,
4.97 s in 5 with it resting in a workspace (Bugs10 SIDE-121).

What a pass asks about changes with input, and every button, key and move is a
word the input process takes; another process that opens, closes or moves a
window, or changes a model, does it and draws it itself. So `EdgeInputState`
counts the words it takes, a pass notes the count as it begins
(`InputSensor>>inputMark`), and a pass that finds nothing wanting control, like
every pass of a controller's loop, ends with `InputSensor>>waitForInputSince:`:
round again at once if a word was taken since, and otherwise a wait on a
Semaphore of its own that the input process signals as it takes the next word,
or a `Delay` of 16 ms signals, whichever is first. The frame bounds how late a
pass sees what no word announces: a notch of the wheel, which the VM counts
apart from the queue, a window another process opens, a pointer another process
warps, a controller that does something of its own each pass. A click or a key
is acted on as soon as it is taken, as before.

The VM says where the loops may wait: primitive 210's command 4, which is yes
under `-run` with the window open unless the run is timed in bytecodes -- given
a bytecode limit, `-wiggle`, or an `-inject` script still to post. A script's
`w N` counts slices of 20,000 bytecodes, and a desktop that waited would stretch
each slice to as many frames as it took to run them, so the script would be
timed by the clock rather than by the image; a limit is reached only by running
bytecodes. So those runs poll as they always did, and every scripted check in
the suites is the run it was; a script's run waits once its last line is
posted. `-serve`, a bootstrap and the suites that drive the image themselves
never wait.

And the VM idles with it. While every process waits, `-run`'s thread pumps the
window between waits on the scheduler's bell of at most a millisecond
(`IDLE_PUMP_WAIT_NS` in src/sched/st_sched.c), where it slept a tenth of one
between pumps, ten thousand pumps a second: a `Delay`, a socket and anything
else that queues a signal ring the bell, so they are as punctual as before, and
the window's input is read within a millisecond. A close of the window ends the
run at once even with a `Delay` armed: it waited for the slice to end, and a
desktop that wakes a few hundred bytecodes at a time took 21 s to close on a
`Delay` loop of a second. An idle desktop took 0.16 s of processor in 13 s.

The waits for the person wait the same way (Bugs10 SIDE-123). `Sensor
waitButton` and `waitNoButton`, a menu waiting for its button and following it,
a window's frame being placed and dragged out, a list, a text selection, a
scroll bar or a bit editor following a held button, a form editor's brush, a
window's label following the pointer: each is a loop of its own that goes round
until the person presses, moves or lets go, and each went round a pass and a
yield at a time (the yield is SIDE-112's), so a desktop sitting in one held a
core for as long as the person took. A desktop image whose start-up forked, at
the desktop's priority, `waitButton`, `waitNoButton` with a button held, a menu
waiting and then following, and a window being framed took 2.13 s of processor
in 3.3 s. Each pass of those loops ends in `InputSensor>>yieldUntilInputSince:`,
the desktop's wait and the yield in one -- wait for the next word, or a frame,
unless one was taken while the pass ran, then yield, then note the mark for the
next pass -- and the same run takes 0.07 s. What each pass asks is unchanged, so
a click made while one waits ends it as before, and where the run polls the pass
is the yield it was. The loops whose pass flashes a rectangle
(`DisplayScreen>>flash:` sleeps 120 ms) are left as they were.

And a move of the hand is a word where the loops wait. Motion is held out of
the stream until a transition or a read takes it (the note above `pending_motion`
in src/gfx/display.c), so a waiting loop was woken by no move at all and saw the
pointer only when its frame ran out: a bit editor painting a stroke, sixty
samples a second, skips a cell of eight pixels at 500 pixels a second. Where the
loops may wait, the pump that sees the window's motion move the pointer puts its
place into the stream as it ends, a pair of words a pump at most, and the loop
goes round once for it; a warp of the image's own, and its echo, wake nothing,
or a loop that warps each pass would wake itself. Where the loops poll the
stream is as it was.

## A question holds the mouse and the keyboard

A question -- `FillInTheBlank request:`'s prompt, the `BinaryChoice` that
`confirm:` opens -- is not a window. It draws itself over whatever is under the
pointer, runs its controller's loop in the process that asked until it is
answered, and puts back what it covered. In 1983 that process was the
desktop's, or one of its priority that the desktop's loop never ran beside.
Here the desktop's loop goes on beside any other process, and since Bugs10
GUI-7 a background process's question is asked on the desktop, so two loops
read one keyboard queue and one mouse (Bugs11 GUI-7 and GUI-5): `hello` typed
into a background prompt came back `hll` and the workspace under it got `eo`; a
click made in one instant on `yes` was marked taken by the desktop's
`searchForActiveController` as a click no window wanted, and the dialog stayed
up; a slow one answered it and also collapsed the selection in the workspace
under it.

So a question holds the input while it is up (`ModalInput class>>holdWhile:`,
in `lib/Graphics-Fixes`): the holder is one class variable, taken and given
back by compare-and-swap. `Controller>>controlLoop` and the desktop's search
ask `ModalInput class>>waitWhileHeldElsewhere` after the yield in each pass,
before they ask about a button or read a key, and a process that does not hold
the input waits there, a frame at a time, until the question is answered. One
question at a time: a second waits for the first to be answered before it draws,
the desktop's own included, so the one on top is the one being answered; a
question asked inside another's answer in the same process goes on at once. A
process that stops in a notifier while it holds the input -- an error in the
question's action, a halt -- gives it back before the notifier is built and
takes it back when `proceed` lets it go on, beside
`LibraryLocks class>>releaseHeldBeforeWaiting`; and the interrupt key, while a
background question is up, stops the process that asked it, the one the person
is answering, as 1983's stopped the desktop's process that was running its
question (`ControlManager>>interruptName:`).

The hold is asked between passes, not inside them, so the desktop's own waits
for the person hold it too (Bugs11 SIDE-10): a desktop already inside a wait of
its own when a background question opened -- a window being framed or moved, a
menu up, a selection following a held button -- read the mouse in that wait
beside the question, and the click meant for `yes` on a dialog drawn over a
window being framed placed the window instead. `StandardSystemView>>getFrame`,
`StandardSystemController>>move` and `PopUpMenu>>startUp:` (with
`startUp:withHeading:` and `startUpAndWaitForSelectionAt:`) hold the input as a
question does, in whatever process they run, and a question waits for them to
end before it draws. And a question asked by a process other than the
desktop's takes the hold only while no mouse button is down
(`ModalInput class>>holdQuestionWhile:`): a button held is a gesture the
desktop is in the middle of, and a selection being dragged is a loop inside a
controller's activity that does not ask about the hold. Only a question: a menu
or a wait for a button that such a process opens while a button is down is
opened for that press (Bugs10 SIDE-52 and SIDE-54) and takes the hold at once.

A background process's own wait for the mouse holds the input too (Bugs11
SIDE-11): `Sensor waitButton`, and `Rectangle class>>fromUser:`,
`fromUserAspectRatio:` and `originFromUser:grid:`, which every other `fromUser`
in the library comes to. Sent from a forked process they read the mouse beside
the desktop's loops, and one press was both their answer and a press in the
window under the pointer: a selection there collapsed to a caret, or was dragged
out again along with the rectangle. And since `waitButton` answers at the press,
a wait from a process other than the desktop's that ends with a button still
down leaves the desktop's loops standing aside until the button comes up
(`ModalInput`'s `Lingering`): the rest of that press is the waiting process's,
and the window under it would take it for a press of its own.

## The rubber band is a flash, not a drawing

Dragging out a new window's size runs this, once per turn of the tracking loop:

```smalltalk
Display fill: frame rule: Form reverse mask: Form gray.
Display fill: frame rule: Form reverse mask: Form gray.
```

Twice, same rectangle, same reversing rule — so the two cancel and the rectangle is **never
left on the Form**. It is not a drawing, it is a flash. On the Alto that was enough: the CRT
scanned display memory continuously, so whatever was there between the two fills was on the
glass.

Here the Form is the truth and the window is a copy taken between bytecode slices. Measured
over one drag: **3474 draws to the display, 67 of them presented** — two per cent, and the
state worth seeing lasts a handful of bytecodes out of thousands. So the rectangle appeared
at random instead of tracking the pointer, which is what "the window blinks a lot" is.

The fix presents at the right moment rather than more often. A reversing blit that exactly
repeats the one before it is, by construction, an undo, so the frame worth showing is the
one before it lands. Two clocks keep it honest: the flash presents at most at the refresh
rate, and while a drag is running the pump's own present stays out of the way — it would
land on the undone state and take the rectangle straight back off, which is the blinking
again by another route.

`ST_DISPLAY_TRACE=1` reports the draw and present counts at exit.

## Opening a browser is two gestures, not one

**The system is not slow. It is waiting for you.**

Choosing `browser` from the yellow-button menu does not open a window. It arms one. The
next thing Smalltalk-80 wants is for you to say *where*: press the **red** (left) button,
drag out a rectangle, release. The window appears when you let go.

**The pointer is what tells you so.** `StandardSystemView>>getFrame` is the whole of it:

```smalltalk
Sensor waitNoButton.
Cursor origin showWhile:
    [[Sensor redButtonPressed] whileFalse: [Processor yield]].
```

It draws nothing and prints nothing. The single signal that a rectangle is wanted is the
cursor turning into a top-left corner, then a bottom-right corner while you drag, then back
to the arrow when the window appears. Primitive 101 used to discard the Form and let the
host draw its own arrow, so there was no signal at all — a frozen screen and a vanished
menu, which reads exactly like a hang. It now hands the image's 16x16 Form to the window
system, drawn from its top left: the image puts the hot spot in itself, as `Sensor
cursorPoint` is the mouse position minus the cursor's offset, so the window system's
position is the shape's top left and the tip it draws is where the image acts.
`ST_DISPLAY_TRACE=1` reports each change.

Measured end to end — load a 31 MB image, open the menu, choose `browser`, frame it, and
draw the whole System Browser — **1.1 seconds**. The browser's model builds in 0 ms.

If you choose `browser` and then wait, nothing happens, forever, and it looks exactly like
a system that has hung. It is the single most common way to conclude this interface is
broken.

Scripted, the whole gesture is:

```sh
./st2026 -inject "m 320 240; w 20; d 129; w 40; m 320 332; w 40; u 129; w 60;
                m 60 60; w 20; d 130; w 20; m 900 1400; w 20; u 130; w 200" \
       -screenshot /tmp/browser.pbm -run st2026.image
```

`m X Y` moves, `d`/`u` press and release a button (128 blue, 129 yellow, 130 red), `k`
types a key, and `w N` waits N bytecode slices so the image has time to respond;
while a script is still to post the desktop polls rather than wait for input, so
a slice is 20,000 bytecodes of the image's (Bugs10 SIDE-121, above).
The menu's items are 26 pixels apart and `browser` is the fifth; a menu opened
before opens with its last choice under the pointer, so a script that opens one
twice has to allow for where the first choice left it. Everything up to the
next `w` is posted at once. A move stands against the image's own warps: SDL
reports every warp back as a motion event, and a scripted move throws away the
motion queued before it, so a script that moves, waits and then presses while
a loop warps on every pass presses where it moved. Only the first such echo
used to be dropped, and the rest put the pointer back where the loop had left
it: with `Rectangle fromUser` waiting, `m 300 200; w 10; d 130` framed the
rectangle from where the do-it began (Bugs10 SIDE-68). A warp stores its place
and notes the echo it will answer in one hold of the input lock, and a
scripted move marks an outstanding echo superseded and stores its place in
one hold, so a warp and a move made at once by two threads leave the pointer
where the later of the two put it (Bugs10 SIDE-76): with two holds each, a
thread warping while another moved had the move undone by the warp's echo in
some 800 of 20,000 trials (`test_desktop`). A move that throws the last warp's
echo away forgets it, and marks it superseded only while it is still to come,
from a window system that echoes later than the warp; closing the window
forgets it too (Bugs10 SIDE-79): left outstanding, the hand's next motion
within a pixel of the warp's place was dropped as the echo, and a press there
read at the scripted move's place. A motion that was in SDL's queue before
the warp is never taken for its echo, since SDL puts the echo behind it
(Bugs10 SIDE-81): a hand's motion there, thrown away by the move, made the
move forget an echo X11 had still to send, and the echo then put the pointer
back on the warp. SDL neither warps nor echoes for a window it has as
minimized, so no echo is awaited for a warp made then, and an echo still
awaited when the window is minimized or hidden is forgotten (Bugs10
SIDE-82): awaited, the hand's first motion within a pixel of the warp's place
once the window was back was snapped to it, or dropped after a scripted move.
The echo of every warp is awaited, in order, not only the last's (Bugs10
SIDE-87): a motion is a warp's echo when it is within a pixel of the place of
the oldest awaited warp it does not stand ahead of in SDL's queue, the newest
warp's echo is answered with its place and an older one's dropped, and a
motion of the hand's ends no wait. X11 sends its echoes from the X server, and
SDL reads them in at the pump after a scripted move: a slice that warped three
times and a move after it had the move undone by the first two echoes, taken
for the hand's, and a hand's motion ahead of an echo ended the wait for it and
let the echo put the pointer back on the warp. A button's place is never
dropped as an echo. And a wait ends with the first pump after its warp (Bugs10
SIDE-88), by when SDL has queued every echo it will -- as it warps, under every
driver but X11, and under X11 from the X server, which sends it before it
answers the `XSync` that SDL's warp ends with -- so a warp that gets no echo
can misread at most a motion within a pixel of its place in that one pump:
Wayland does not warp a pointer that is off the window, Windows does not warp
during a click on the title bar, and of two X11 warps to one place before a
pump SDL drops the second echo as no change. Such a warp was awaited until the
next motion, however late, which was snapped to the warp, or dropped after a
scripted move. A scripted move reads in what the window system has delivered
before it throws the queued motion away (Bugs10 SIDE-94): it threw away only
what SDL had read in at the last pump, so a hand's motion still in the X
connection or Xlib's queue came in at the next pump and put the pointer back
where the hand had been, as it did on a real X server. Under X11 the echoes of
the warps made before the move come in with it now and are thrown away. A
motion the window system has not delivered when the move is made -- still in
the X server, the compositor or the kernel -- comes after the move, as the
hand's newest place; no order SDL offers puts a move the window system never
sees after it. An echo is told by its place in the window's pixels -- its
coordinates times the window's pixel density -- less than one of them from
the place SDL was given, on each axis (Bugs10 SIDE-95): the X server warps to
the whole pixel of the window the place is cut down to and echoes it there,
which below a scale of 1 is more than a pixel of the display off. On a real X
server a 640x480 display letterboxed in a 400x300 window had a warp to 302,203
echoed at 300,201 and one to 3,3 at 1,1, each taken for the hand's, and after
a scripted move undoing it. Where a display pixel is a pixel of the window, as
on the desktop fitted to its window, the test is the warp's own pixel, where it
was that pixel and the eight around it, so a hand's motion a pixel from a
warp's place is no longer taken for its echo. And a motion less than a pixel
of the window from where the newest warp left the pointer, while nothing has
been seen to take the pointer from there, is no move (Bugs10 SIDE-96): a
Wayland compositor's own motion after a warp, and Windows' `WM_MOUSEMOVE` at
the pixel it rounds a warp to when SDL lets it through, come later than the
wait for the echo lasts and were taken for the hand's, undoing a scripted move
made after the echo and, below a scale of 1, moving the pointer off the
warp's place. A motion standing after the warp elsewhere, a press elsewhere,
the pointer leaving or entering the window, and the window moving, being
resized, minimized, hidden or closed or showing the display at another scale
end that; the warp's own echo starts it again; and a press there is read at
the warp's place unless a scripted move has come since. What it costs: a warp
the window system did not make (Wayland's off the window, Windows' during a
click on the title bar or one that brings the window forward, macOS's while it
puts the warp off) leaves it standing for a place the pointer is not, so the
first event after it, if it lands within that pixel, is read as no move; and
a hand's motion within that one pixel, where the window system reports
fractions of one, is not seen until it leaves the pixel. A warp macOS puts off
during a move of the window it makes when the move ends, at the warp's place
on the screen, short of its place in the window by the window's travel; its
echo is where the pointer is and is taken for the hand's, so a scripted move
made during the window's move is undone by it, as by any motion the window
system delivers after a move.
`fromUser` was that
loop: 1983's `Cursor>>showGridded:` puts the pointer on its grid point on
every pass, which for a grid of 1@1 is where it is, and a slice that ended
between its read of the pointer and its warp put the pointer back where it
had been read, undoing a move made between, a hand's as readily as a
script's. `showGridded:` leaves a pointer on its grid point alone now
(`lib/Graphics-Fixes`), so `fromUser` warps only to put a new cursor on its
hot spot. It puts the new cursor's hot spot where the old one's was (Bugs10
SIDE-70): 1983's `showGridded:` moved the pointer by the new cursor's offset
and then sent `InputSensor>>currentCursor:`, which moves it by the change of
offset again, and with the pointer the cursor -- `Cursor cursorLink:` does
nothing here -- `fromUser` framed its rectangle from two pixels above and
left of where the pointer pointed, and showed its corner cursor twelve
pixels above and left of the corner it was to drag. `showGridded:` puts the
pointer on its grid for the cursor shown and leaves the change of offset to
`currentCursor:`, which makes it in one step (Bugs10 SIDE-71): primitive 216,
`InputSensor>>primCursorLocMoveBy:`, reads the pointer and moves it by the
difference of the two offsets from there inside one bytecode. 1983's
`currentCursor:` read the pointer through primitive 90 and warped it through
primitive 91 some twenty bytecodes later, and a slice that ended between the
two put the pointer back over a move made meanwhile, a hand's or a script's,
on every `show` and `showWhile:` of a cursor whose offset differs: a process
that showed the cross-hair and then the arrow in a loop while a script moved
the pointer 300 times, two slices apart, had 87 of the moves undone. And
`showGridded:` puts the pointer on its grid in one step too (Bugs10 SIDE-72):
primitive 217, `InputSensor>>primCursorLocGrid:offset:`, reads the pointer,
works out the grid point nearest the cursor point as `Point>>grid:` does, and
warps it there inside one bytecode, only if that moves it. For a grid coarser
than 1@1 -- `Rectangle fromUser: 40@40`, `Form fromUser: 8@8` -- the pointer
is off its grid point after every move, and the read through primitive 90 and
the warp through primitive 91 hundreds of bytecodes later had the same race: a
loop that read the pointer late in a slice put it on the grid point of the
place it had been read at, over a move made between the slices. A process that
ran `showGridded:` with a grid of 16@16 after twenty thousand bytecodes of other
work, while a script moved the pointer off the grid and a slice later to
another place, three hundred times, had 21 of the second moves undone. Two
processes changing the cursor at once leave the hot spot where it was
(Bugs10 SIDE-74): `currentCursor:` swaps `CurrentCursor` by compare-and-swap
and moves the pointer by the step that swap made, and primitive 216 reads and
stores the pointer under one hold of the input lock, so the moves add up to
the difference between the first cursor and the last in whatever order they
come; eight workers each showing three cursors 3,000 times had moved the hot
spot -370@-372. And the shape on the screen is the current cursor's when
they are done (Bugs10 SIDE-75): `Cursor class>>currentCursor:` and
`Cursor>>changed:` show the cursor `Cursor`'s `CurrentCursor` names, read it
again after the show, and show again until it is still current, so a change
made by another process between the store, or the test, and the show does
not leave a stale shape up; a direct `Cursor currentCursor: Cursor crossHair`
in a loop, stopped by a process of higher priority showing the arrow, had
left the cross-hair on the screen in 22 of 1,000 trials. A menu
chooses the item under the place where its button was let go, wherever the pointer has gone since: it tracks the pointer
live and the buttons as the input process has drained them, and a release with
a move after it and no `w` between used to be taken where the pointer went
(Bugs10 SIDE-37); once its loop sees the button change, it marks the item under
the place the input stream gives for that change and chooses that (Bugs10
SIDE-42; `EdgeInputState`, `PopUpMenu>>markAtButtonEdge`). The gestures that
answer a place do the same with the press or the release that ends them
(Bugs10 SIDE-50; `InputSensor>>buttonEdgePoint`): `Sensor waitButton` and
`waitNoButton`, and so `Line example` and the place FillInTheBlank's
examples open a prompt — for an edge taken while they wait; one that begins
with the buttons already as asked answers the cursor as it is, as 1983 does,
not the place of an edge from before it (Bugs10 SIDE-54); framing a window
(`StandardSystemView>>getFrame`), its origin where red went down and its corner where it came up; the click
that puts a moved window down (`StandardSystemController>>move`);
`Rectangle class>>fromUser:`, `fromUserAspectRatio:` and
`originFromUser:grid:`; and where a bit editor is placed. So do the gestures
that act where a button changed (Bugs10 SIDE-52): a menu started up on the
button that is down opens where that button went down
(`PopUpMenu>>openingPointFor:`); a text selection pivots where red went down
and ends where it came up, each when it is inside the text
(`Paragraph>>mouseSelect:to:`); a list selects the item where red came up
(`ListController>>redButtonActivity`, and `SelectionInListController`'s);
and a scroll bar's marker is let go where the button came up
(`ScrollController>>scrollAbsolute`). While the button is held, each still
tracks the pointer as it is, as 1983 does. The place of an edge is a cursor
point of the cursor shown when the button changed, its offset taken off as the
input process takes the edge, so a gesture that changes the cursor before it
asks is answered where the hand was: `move` asks once the origin cursor is put
away, and put the window down two pixels off while the offset was the one shown
at the question (Bugs10 SIDE-58). Which window and which pane a press
belongs to is decided by the place of the press too (Bugs10 SIDE-55). The
questions every control loop asks on every pass — `isControlActive`,
`isControlWanted`, `viewHasCursor`, `scrollBarContainsCursor` — answer with
`InputSensor>>controlPoint`: where the button went down while no controller
has taken the press, and the pointer as it is otherwise. `EdgeInputState`
keeps the press, with the cursor point of the cursor shown when it was made;
`Controller>>controlLoop` marks it taken once a controller that knew of it
when its pass began has run a pass of its activity with it, and
`ControlManager>>searchForActiveController` once no controller wants it at
all. From then on the questions read the pointer as 1983's did, so what a
held button does is unchanged: a switch the hand leaves before letting go
gives up, a bit editor paints where the pointer goes, and a press on a label
or on the desktop, dragged into a pane, is taken there as a press of its own.
A press that comes while a controller's activity runs, after its pass has
asked those questions, is taken only where it was made as well: a text
selects (`ParagraphEditor>>processMouseButtons`) and a bit editor paints
(`BitEditor>>controlActivity`, Bugs10 SIDE-59) only for a press in its view,
and the next pass sends one made elsewhere where it belongs; a bit editor used
to paint such a press, made in another window, at the cell under the pointer.
A form editor (`FormEditor>>controlActivity`, Bugs10 SIDE-60) reads each button
before it asks whether the press is in its view, as those do; it asked first
and read the buttons after, so a press that came between was taken wherever it
was made. A bit editor paints the cell where red went down first and then
follows the pointer (Bugs10 SIDE-61); it painted only where the pointer was
when it looked, so a press with a move after it in one instant never painted
the cell pressed. A press of red and its release in one instant, which no
controller sees held, is kept as a click (`InputSensor>>pendingClick`,
`EdgeInputState`) until a controller has taken it or the next press, and it
is a press for the questions above until then (`InputSensor>>controlPress`,
Bugs10 SIDE-62): `controlPoint` answers its place, `Controller>>controlLoop`
marks it taken once a pass that knew of it has run, and
`ControlManager>>searchForActiveController` drops it when no window wants it.
The controllers that act on a red press act on a click as on a press and a
release there: a window that is not where it went down gives control up
(`StandardSystemController>>isControlActive`, and `FormEditor>>
isControlActive`), the window where it did hands it to its pane
(`MouseMenuController>>controlActivity`, which also sends a list's
`redButtonActivity`), a text places the caret or selects
(`ParagraphEditor>>processMouseButtons`, pivoting where it went down), a
switch fires (`SwitchController>>isControlWanted` and `controlTerminate`), a
scroll bar scrolls (`ScrollController>>scroll`, `scrollDown`, `scrollUp`,
`scrollAbsolute`), a bit editor paints, and a list whose model is locked
flashes, as it does while a button is held, and takes the click so that it
flashes once (`LockedListController>>feedbackResponseTest` and
`controlActivity`, Bugs10 SIDE-65), reading the click to take only once
the test has answered, so that the click taken is the one the test flashed
for, whatever bytecode the input process took it at (Bugs11 SIDE-21). A
press that anything sees held --
a controller, a modal wait such as `Sensor waitButton`, a do-it asking `Sensor
buttons` -- is not a click when it comes up (`EdgeInputState>>mouseButtons`),
and each controller marks the press or the click it acts on as it does, so
neither is acted on a second time. `mouseButtons` reads the press and the
buttons as one and takes back a press it answers held whose release the input
process took as it asked (Bugs10 SIDE-66): the input process preempts the
desktop's at whatever bytecode a slice ends on, and a release taken between
the read of the buttons and the note of the press left a press answered held
kept as a click too. These used to pass
a click by, as 1983's do, and a click no controller took stayed until the next
press, so a controller that came to control later with the click in its view
took it then: a bit editor opened over the place of a click on the bare
desktop painted it. A click on a place that nothing acts on is taken by the
pass that knew of it, and `FormEditor>>dragForm` ends for one as for a press.
A modal wait for a button ends for a click made while it waits as for a press
at its place, and takes it (Bugs10 SIDE-64): `Sensor waitButton`, the loop a
moved window follows the pointer with (`StandardSystemController>>move`),
the origin of a window being framed (`StandardSystemView>>getFrame`, Bugs11
GUI-3, which then frames the window at its minimum size from the click, as
`fromUser:` does),
`Rectangle class>>fromUser:` and `originFromUser:grid:`, the place a bit editor
is put (`BitEditor class>>locateMagnifiedView:scale:`), and a menu a program
starts up and waits on (`PopUpMenu>>startUp:`, `startUp:withHeading:`,
`startUpAndWaitForSelectionAt:`), each noting the click pending as it begins
and asking `InputSensor>>newClick:since:` for another. They spun until they
saw a button held and lost a click altogether, taking the next press made
slowly; a click made before a wait began is not an answer to it. The click
a wait ends for is one made since it began whether or not a controller has
taken it (Bugs10 SIDE-69; `lastClick:`), as a press held is seen by the wait
and the controllers alike: a wait in a process forked beside the desktop's,
at its priority, asked only for a click no controller had taken, and lost
every one the desktop looked at first -- `searchForActiveController` drops a
click no window wants, and a controller in control takes the one its pass
knew of -- so that `originFromUser:grid:` forked so lost half the clicks it
was given. 1983's `Form exampleMagnify` and `exampleShrink`, which run
until red goes down, and `DisplayText example`, until any button does, end
for a click made since they began in the same way, and take it (Bugs10
SIDE-116); they ran on past one until a press made slowly. And `Form
exampleSketch` begins its pen where `waitButton` says the button went
down and draws its dot there before it follows the pointer, so a click
leaves the dot a slow click does, where it left none.
A click of yellow or blue is kept too, with its button (`EdgeInputState`,
`InputSensor>>pendingClick:`), and is that button's press and release at its
place (Bugs10 SIDE-67): `MouseMenuController>>controlActivity`,
`ParagraphEditor>>processMouseButtons`, `FormEditor>>controlActivity`
(Bugs11 GUI-1) and `BitEditor>>controlActivity` (Bugs11 GUI-2) send the
button's activity for one in
their view, inside `InputSensor>>actOnClick:by:during:`, which keeps it as the
click being acted on so that the menu the activity opens takes it
(`PopUpMenu>>startUp:` asking `clickActedOn:`), opening where it went down and
choosing where it came up, and so that a controller that sends
`controlActivity` again from its activity -- a window with no yellow menu
passing control to its pane, a text or a list with none -- does not act on it
twice (`clickToActOn:by:`); a controller acts on one only while it keeps
control for it. A pane gives up control for a blue click as for a blue press,
so that its window's menu opens (`Controller`, `ListController`,
`ParagraphEditor`, `BitEditor`, `FormEditor` and `FormMenuController>>
isControlActive`, with `InputSensor>>blueButtonPressedOrClicked`), and the
desktop's menu opens for a yellow click on the desktop
(`ScreenController>>isControlWanted` and `isControlActive`). Only red's were
kept, so a quick click of the others opened no menu. A form editor's brush,
which follows the pointer until a button goes down or the place a press is
decided by leaves the view (`FormEditor>>dragForm`), ends for a click of any
button (Bugs11 GUI-1): it ended for red's alone, and a quick yellow click in
the editor pinned that place in the view, so that the brush was drawn at the
pointer over the desktop and the other windows until the next press or key.
A press in a scroll bar is read the same way (Bugs10 SIDE-56):
`ScrollController>>scroll` reads whether a button is down and then the zone
from `controlPoint`, and the `scrollAmount` of `ScrollController`,
`ListController` and `ParagraphEditor` the distance, so a press in the zone
that scrolls toward the beginning scrolls by its own height there even when
the pointer has moved on into the text or to the other zone; a pass that saw
no button down only shows the zone's cursor, so that a press arriving after
the place was read is not taken for one in the zone the pointer was in before.
The questions used to read the pointer as it was when the image came to the
press, and a press in one window's text with a move into another's in the
same instant went to the other, while a press elsewhere with a move back into
the text in control was taken by that text; a press in a scroll bar with a
move into the text scrolled by the zone and the height the pointer had moved
to, or was taken by the text. So a script need not wait after a
press for it to go where it was made, nor after letting go; a move after a
press, waited for or not, is a drag.

A form editor (`FormEditor createOnForm:`, `openOnForm:`, `aForm edit`) shows
a menu of its tools, modes, colours and grids below its window while it has
control, twenty-one buttons whose labels are pictures. 1983's
`FormMenuView class>>initialize` reads the pictures from Xerox `.form` files
that are neither shipped nor ours to ship (doc/LICENSING.md), so the bootstrap
skips it, and every form editor raised SubscriptOutOfBounds as it made its
menu. lib/Graphics-Fixes draws the pictures instead (`FormMenuView
class>>buttonForm:`, Bugs10 SIDE-63), 31 pixels square, the first time a menu
is made, with the offsets, the keys and the buttons that start on as 1983's
had them; they are this system's drawings, not copies of Xerox's.
