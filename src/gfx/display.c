/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The SDL3 front end.
 *
 *  The whole of this file runs on thread 0 and nowhere else.  SDL's video
 *  and event calls are documented main-thread-only, and on macOS "main
 *  thread" means the one that entered main() -- Cocoa's run loop is bound to
 *  it and cannot be moved.  When the worker pool arrives in Phase 7, thread
 *  0 stays a dedicated pump and never executes Smalltalk: a worker parked in
 *  a garbage-collection safepoint at the moment the window server wants a
 *  response would deadlock the compositor.
 *
 *  The Smalltalk display Form is the authoritative pixel store.  This file
 *  only ever reads it, converts damaged regions from 1 bit per pixel into
 *  the texture, and presents.  SDL_LockTexture is write-only and may hand
 *  back garbage, so nothing may be read back out of the texture -- which
 *  suits us, because BitBlt already keeps the truth in the Form.
 *
 *  Built without SDL3 the file degrades to a headless stub, so tests and CI
 *  need no display.
 */

#include "gfx.h"
#include "st_sched.h"
#include "interp.h"
#include "st_port.h"
#include "st_atomic.h"
#include "font.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*  ----------  Display form and damage tracking  ----------  */

static st_oop   display_form = ST_NIL;
/*
 *  Asked before the screen changes size, and refuses on the image's behalf.
 *
 *  Growing the Form is only half of a resize: the image keeps its own idea of
 *  how big the screen is, in the window of the view the desktop belongs to,
 *  and a stale one leaves the mouse dead in the new area.  Whoever knows how
 *  to bring that up to date registers it here, and a 0 answer means the
 *  screen stays the size it is.  Nothing registered -- a test, a headless run
 *  -- means the same.
 */
static int    (*screen_hook)(int width, int height);

/*
 *  Set once, before the run's first bytecode and before any worker thread
 *  is started, and only read after: so a plain int, which the thread
 *  creation orders.  See gfx.h (Bugs10 SIDE-117).
 */
static int      windowless;

void
GFX_set_windowless(void)
{
    windowless = 1;
}

int
GFX_is_windowless(void)
{
    return windowless;
}

/*
 *  Whether the desktop's loops may wait for input between passes (Bugs10
 *  SIDE-121; gfx.h).  Set by -run on the thread that runs the desktop,
 *  and read there by primitive 210, so a plain int.  Asked with the
 *  window open, since until it is no input can come to end a wait.
 */
static int      desktop_may_wait;

void
GFX_set_desktop_may_wait(int may)
{
    desktop_may_wait = may;
}

int
GFX_desktop_may_wait(void)
{
    return desktop_may_wait && GFX_is_open();
}

/*  Defined by whichever half of this file is compiled; see GFX_set_display. */
static void     adopt_display_extent(void);
static int      damage_valid;
static unsigned long damage_calls;
static unsigned long present_calls;
static int      damage_x1;
static int      damage_y1;
static int      damage_x2;
static int      damage_y2;

void
GFX_set_display(st_oop form)
{
    /*  A reference held by C must be counted like any other.  */
    OM_increase_ref(form);
    OM_decrease_ref(display_form);
    display_form = form;
    /*  Published so a snapshot carries it -- see om.h.  */
    st_om_vm_state[ST_VM_DISPLAY] = form;
    /*
     *  The IMAGE can change the screen too, and does.
     *
     *  SystemDictionary>>snapshotAs: shrinks the display to a hundred rows
     *  so the snapshot is small, writes it, and puts the height back:
     *
     *      height _ Display height.
     *      DisplayScreen displayHeight: (height min: 100).
     *      ... snapshotPrimitive ...
     *      DisplayScreen displayHeight: height.
     *
     *  Each of those installs a different Form through beDisplay and lands
     *  here.  Left alone, the texture keeps the size it was made for and
     *  present() declines to upload anything, and the screen controller's
     *  window is the stale rectangle that makes every button do nothing --
     *  the same fault as growing the screen without telling the image, from
     *  the other direction.  So adopt the new extent the same way a resize
     *  does: the window follows the image here, rather than the other way
     *  round.
     */
    adopt_display_extent();
    GFX_damage_all();
}

st_oop
GFX_display_form(void)
{
    return display_form;
}

void
GFX_set_screen_hook(int (*fn)(int width, int height))
{
    screen_hook = fn;
}

/*
 *  Damage accumulates as one bounding rectangle.  A list of rectangles would
 *  upload less, but the union of a frame's worth of edits is usually small
 *  and a single lock and copy beats several.
 */
void
GFX_damage(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    ++damage_calls;
    if (!damage_valid) {
        damage_x1 = x;
        damage_y1 = y;
        damage_x2 = x + w;
        damage_y2 = y + h;
        damage_valid = 1;
        return;
    }
    if (x < damage_x1)
        damage_x1 = x;
    if (y < damage_y1)
        damage_y1 = y;
    if (x + w > damage_x2)
        damage_x2 = x + w;
    if (y + h > damage_y2)
        damage_y2 = y + h;
}

void
GFX_damage_all(void)
{
    gfx_form    form;

    if (!GFX_form_from_oop(display_form, &form))
        return;
    damage_valid = 0;
    GFX_damage(0, 0, form.width, form.height);
}

/*  ----------  Input queue  ----------  */

/*
 *  A ring of Smalltalk event words.  Thread 0 fills it -- the SDL pump, and
 *  -inject between slices -- and the interpreter drains it through
 *  primitive 95.
 *
 *  It is NOT single producer, single consumer, though it once said so, and
 *  that is why a lock guards it rather than an atomic head and tail.  The
 *  consumer writes the tail too: motion is held back in one slot (see
 *  below) and every reader flushes that slot into the ring before it
 *  looks, so whichever thread asks queues the held position.  With the two
 *  ends on different threads, both would store the tail, both would test
 *  and clear the held slot, and a word could be read before it was written
 *  -- plain variables shared that way are a data race, which C11 leaves
 *  undefined and the compiler may reorder or keep in a register (Bugs08
 *  GUI-16).  In this build both ends are thread 0, under -run and -inject
 *  alike; the lock is what keeps that from being the only thing that makes
 *  the ring correct.
 *
 *  input_lock guards the ring, the held motion, the pointer's position,
 *  the button state, the wheel's count and the warp's echo: all of the
 *  input state a producer writes and a consumer reads.  A spin lock, because it needs no
 *  initialisation, every section under it is a few stores, and the two
 *  ends never meet at the speed of a hand.  The semaphore is signalled
 *  after it is let go (signal_input), so no other lock is ever taken
 *  inside it.
 */
#define EVENT_QUEUE_SIZE    1024

static uint16_t event_queue[EVENT_QUEUE_SIZE];
static unsigned event_head;
static unsigned event_tail;
/*
 *  Beside each word, the whole coordinate a location word stands for; and
 *  the whole x and y of the last location words the image has taken.
 *
 *  A location word carries twelve bits, so past 4,095 it says the edge
 *  (location_word_value, below), and InputState's x and y, which come from
 *  those words, stop there.  That did not matter while nothing read them,
 *  but a menu, a window's frame and Sensor waitButton act at the place a
 *  button changed, which only the stream knows -- the pointer has moved on
 *  by the time the image looks -- and EdgeInputState notes x and y as it
 *  takes each button's edge.  On a display wider or taller than 4,096 a
 *  click at the far side was noted at 4,095, and InputSensor>>
 *  buttonEdgePoint could only take such a coordinate from the pointer as it
 *  is: a menu let go at 4500@150 in the same instant as a move to 1000@700
 *  was let go at 1000@150, outside it, and chose nothing (Bugs10 SIDE-51).
 *  A wider word, or a new type of word to carry the rest, would reach an
 *  image built from sources/ alone as `Bad event type' in the one process
 *  that reads input, so the words stay as they are and the whole
 *  coordinate travels beside the word instead.  GFX_next_event_word notes
 *  it as the image takes the word, so taken_x and taken_y always agree with
 *  the words the image has had -- what InputState's x and y would say if a
 *  word could hold them -- and primitive 215 answers them.
 */
static int      event_whole[EVENT_QUEUE_SIZE];
static int      taken_x;
static int      taken_y;
static int      mouse_x;
static int      mouse_y;
static int      button_state;
static unsigned events_dropped;
static st_atomic_int input_lock;

static void
input_enter(void)
{
    int free = 0;

    while (!ST_cas_weak(&input_lock, &free, 1))
        free = 0;
}

static void
input_leave(void)
{
    ST_store_release(&input_lock, 0);
}

/*
 *  ST_INPUT_TRACE=1 prints both ends of this queue.
 *
 *  Input faults divide cleanly in two and look identical from a chair: the
 *  event never arrived, or it arrived and the image did not act on it.  One
 *  is this file's fault and the other is the image's, and no amount of
 *  staring at the screen tells you which.  Queued-and-drained, with the
 *  clock beside each, does.
 */
static int
input_traced(void)
{
    static int  answer = -1;

    if (answer < 0)
        answer = ST_env_switch("ST_INPUT_TRACE");
    return answer;
}

static const char *
event_type_name(unsigned type)
{
    switch (type) {
    case ST_EVENT_XLOCATION:    return "x";
    case ST_EVENT_YLOCATION:    return "y";
    case ST_EVENT_BISTATE_ON:   return "down";
    case ST_EVENT_BISTATE_OFF:  return "up";
    default:                    return "?";
    }
}

/*
 *  ----------  Positions coalesce; transitions never do  ----------
 *
 *  A pointer position is idempotent.  The image reads `Sensor cursorPoint',
 *  not a path, so the only sample that matters is the newest one and every
 *  earlier one may be thrown away without changing any answer.
 *
 *  A bistate is an EDGE, and that asymmetry is the whole of this code.  The
 *  image rebuilds its idea of which buttons are down from the stream --
 *  InputState>>bitState, which every controller polls -- so a lost
 *  BISTATE_OFF leaves it believing a button is still held FOR EVER.  Nothing
 *  corrects it: `Sensor noButtonPressed' never answers true again, no menu
 *  opens, no controller takes control, and the window stays on the screen
 *  looking perfectly fine.  Framing a window is where this bit: it is the
 *  one gesture that drags at full rate with a button held while the image is
 *  busy drawing a rubber band, and 700 moves is 1400 words into a ring of
 *  1024.  Measured, before this: 379 events dropped in one drag.
 *
 *  So motion is held in one slot and appended only when something else has
 *  to go in front of it or when the image comes to read.  Pending motion is
 *  therefore bounded at a single pair, the ring can only be filled by real
 *  transitions -- which arrive at the speed of a hand -- and the events that
 *  cannot be reconstructed are the ones that can no longer be lost.
 */
static int      pending_motion;
static int      pending_x;
static int      pending_y;

/*
 *  Put a word in the ring, with the whole coordinate it stands for if it is
 *  a location word (see event_whole).  Under input_lock; answers how many it
 *  queued.
 */
static int
queue_word_locked(unsigned type, unsigned value, int whole)
{
    unsigned    next = (event_tail + 1) % EVENT_QUEUE_SIZE;

    if (next == event_head)
        ++events_dropped;
    if (input_traced()
     && (next == event_head
      || (type != ST_EVENT_XLOCATION && type != ST_EVENT_YLOCATION)))
        fprintf(stderr, "st2026: %8.3f queued %s %u%s\n",
                (double) ST_time_monotonic_ns() / 1e9, event_type_name(type),
                value, next == event_head ? " -- DROPPED, queue full" : "");
    if (next == event_head)
        return 0;               /*  full: drop, never overwrite  */
    event_queue[event_tail] =
        (uint16_t) ((type << ST_EVENT_TYPE_SHIFT) | (value & ST_EVENT_VALUE_MASK));
    event_whole[event_tail] = whole;
    event_tail = next;
    return 1;
}

/*
 *  Tell the image about words queued, once each, with input_lock let go.
 *
 *  The image's input process is waiting on this semaphore.  Signalling
 *  asynchronously queues it for the next process-switch check rather than
 *  switching underneath a half-executed bytecode.  It takes the scheduler's
 *  own lock, which is why it is not done under input_lock.
 */
static void
signal_input(int words)
{
    while (words-- > 0)
        SCHED_asynchronous_signal(SCHED_input_semaphore());
}

/*
 *  A coordinate as a location word carries it: the nearest of 0 to 4,095,
 *  where queue_word_locked's mask would keep its low twelve bits.
 *
 *  ST_DISPLAY_WINDOW takes sides to 16,384 and the Display Form is grown
 *  to the window, so a pointer can be at 4,500; masked, that reached
 *  InputState as 404 -- a click at 4500@100 left it at 404@100, four
 *  thousand pixels from the pointer and on the wrong side of the screen
 *  (Bugs09 GUI-2).  Nothing better fits in the word: 1983's InputState>>run
 *  takes `word bitAnd: 4095' as the coordinate, and an escape that carried
 *  the rest would be `Bad event type' to every image built from sources/
 *  alone.  So past the edge the word says the edge.  What tracks the
 *  position -- Sensor mousePoint, every click -- has it from primitive 90,
 *  which answers mouse_x and mouse_y whole; what needs the place a button
 *  changed has it from primitive 215, which answers the whole coordinates
 *  of the last location words the image took (see event_whole); and
 *  InputState's x and y are read only by the two primitives' fallbacks.
 */
static unsigned
location_word_value(int v)
{
    if (v < 0)
        return 0;
    if (v > (int) ST_EVENT_VALUE_MASK)
        return ST_EVENT_VALUE_MASK;
    return (unsigned) v;
}

/*
 *  Put the held position into the stream, if there is one.  Under
 *  input_lock, which keeps the two words together and the slot taken once.
 */
static int
flush_motion_locked(void)
{
    int queued;

    if (!pending_motion)
        return 0;
    pending_motion = 0;
    queued  = queue_word_locked(ST_EVENT_XLOCATION,
                                location_word_value(pending_x), pending_x);
    queued += queue_word_locked(ST_EVENT_YLOCATION,
                                location_word_value(pending_y), pending_y);
    return queued;
}

/*
 *  Hold a position.  mouse_x and mouse_y move at once, because primitive 90
 *  reads them directly and must never lag the pointer; only the two words
 *  are deferred.  queue_motion_locked is the same with input_lock held
 *  already, for a move worked out from mouse_x and mouse_y under the same
 *  hold (GFX_move_pointer_by, GFX_grid_pointer), or stored in the hold that
 *  notes or supersedes a warp's echo (GFX_warp_pointer, GFX_inject_mouse;
 *  Bugs10 SIDE-76) -- which leaves the window's motion the one sender of
 *  queue_motion, so a build without a window has none.
 */
static void
queue_motion_locked(int x, int y)
{
    if (x != mouse_x || y != mouse_y) {
        mouse_x        = x;
        mouse_y        = y;
        pending_x      = x;
        pending_y      = y;
        pending_motion = 1;
    }
}

#ifdef ST_HAVE_SDL3
/*
 *  Whether the window's own motion has moved the pointer since the pump last
 *  looked (Bugs10 SIDE-123; the end of GFX_pump has the reason).  Set and
 *  cleared only on the thread that pumps the window, the one sender of
 *  queue_motion, so a plain int.
 */
static int      hand_moved;

static void
queue_motion(int x, int y)
{
    input_enter();
    if (x != mouse_x || y != mouse_y)
        hand_moved = 1;
    queue_motion_locked(x, y);
    input_leave();
}

/*
 *  Put the held position into the stream now, and tell the image, as a
 *  transition or a read would (Bugs10 SIDE-123; the end of GFX_pump).
 */
static void
flush_motion(void)
{
    int queued;

    input_enter();
    queued = flush_motion_locked();
    input_leave();
    signal_input(queued);
}
#endif

/*
 *  How many words wait in the stream for the image, the held motion not
 *  among them: whether a move has been put there yet, for test_desktop's
 *  check of the pump's flush (Bugs10 SIDE-123).  Reads only.
 */
unsigned
GFX_words_queued(void)
{
    unsigned    words;

    input_enter();
    words = (unsigned) ((event_tail + EVENT_QUEUE_SIZE - event_head)
                        % EVENT_QUEUE_SIZE);
    input_leave();
    return words;
}

/*
 *  Anything that is not a position.  The held motion goes first, so a click
 *  is still preceded by the place it happened.
 */
static void
queue_transition(unsigned type, unsigned value)
{
    int queued;

    input_enter();
    queued  = flush_motion_locked();
    queued += queue_word_locked(type, value, (int) value);
    input_leave();
    signal_input(queued);
}

/*  A button's bit in button_state, set or cleared, under input_lock.  */
static void
set_button_bit(int bit, int down)
{
    input_enter();
    if (down)
        button_state |= 1 << bit;
    else
        button_state &= ~(1 << bit);
    input_leave();
}

/*
 *  How many events the ring had no room for.
 *
 *  A dropped event is not a dropped frame: the image rebuilds its whole idea
 *  of which buttons are down from this stream -- InputState>>bitState, which
 *  InputSensor>>primMouseButtons reads and every controller polls -- so a
 *  lost bistate leaves it believing a button is still held, or was never
 *  pressed, until another one happens to correct it.  Nothing else in the
 *  system carries that state: GFX_button_state() exists and no primitive
 *  reads it.  So this number is never allowed to be silent.
 */
unsigned
GFX_events_dropped(void)
{
    unsigned    dropped;

    input_enter();
    dropped = events_dropped;
    input_leave();
    return dropped;
}

void
GFX_draw_counts(unsigned long *damages, unsigned long *presents)
{
    *damages  = damage_calls;
    *presents = present_calls;
}

int
GFX_event_pending(void)
{
    int queued;
    int pending;

    /*
     *  The consumer flushes.  A held position has to be in the stream before
     *  the image is told whether the stream is empty, and doing it here
     *  covers the headless case too -- there is no pump to do it when no
     *  window was opened, and the test suites drive input that way.
     */
    input_enter();
    queued  = flush_motion_locked();
    pending = event_head != event_tail;
    input_leave();
    signal_input(queued);
    return pending;
}

int
GFX_next_event_word(uint16_t *word)
{
    int queued;

    input_enter();
    queued = flush_motion_locked();
    if (event_head == event_tail) {
        input_leave();
        signal_input(queued);
        return 0;
    }
    *word = event_queue[event_head];
    switch (*word >> ST_EVENT_TYPE_SHIFT) {
    case ST_EVENT_XLOCATION:    taken_x = event_whole[event_head];  break;
    case ST_EVENT_YLOCATION:    taken_y = event_whole[event_head];  break;
    default:                    break;
    }
    event_head = (event_head + 1) % EVENT_QUEUE_SIZE;
    input_leave();
    signal_input(queued);
    if (input_traced()) {
        unsigned    type = (unsigned) (*word >> ST_EVENT_TYPE_SHIFT);

        if (type != ST_EVENT_XLOCATION && type != ST_EVENT_YLOCATION)
            fprintf(stderr, "st2026: %8.3f drained %s %u\n",
                    (double) ST_time_monotonic_ns() / 1e9, event_type_name(type),
                    (unsigned) (*word & ST_EVENT_VALUE_MASK));
    }
    return 1;
}

int
GFX_peek_event_word(unsigned i, uint16_t *word)
{
    int queued;
    int there;

    input_enter();
    queued = flush_motion_locked();
    there  = i < (event_tail + EVENT_QUEUE_SIZE - event_head) % EVENT_QUEUE_SIZE;
    if (there)
        *word = event_queue[(event_head + i) % EVENT_QUEUE_SIZE];
    input_leave();
    signal_input(queued);
    return there;
}

/*
 *  The whole x and y of the last location words the image has taken from
 *  the ring -- where InputState's x and y would be if a word could carry a
 *  coordinate past 4,095 (see event_whole; Bugs10 SIDE-51).
 */
void
GFX_taken_location(int *x, int *y)
{
    input_enter();
    *x = taken_x;
    *y = taken_y;
    input_leave();
}

void
GFX_mouse_point(int *x, int *y)
{
    input_enter();
    *x = mouse_x;
    *y = mouse_y;
    input_leave();
}

int
GFX_button_state(void)
{
    int state;

    input_enter();
    state = button_state;
    input_leave();
    return state;
}

/*
 *  ----------  Synthetic input  ----------
 *
 *  The same path a window's events take, driven from C instead of a mouse.
 *
 *  Without it the interactive half of the system can only be tested by a
 *  person sitting in front of it, which in practice means it is not tested.
 *  These do what the SDL handlers do -- move the pointer, set the button
 *  state, queue the event words, signal the input semaphore -- so what they
 *  exercise is the real path and not a parallel one built for the occasion.
 *  They work in a headless build too, which is where the tests run.
 */
/*
 *  The warps whose echoes are still to come, and whether a scripted move
 *  has been made since the newest of them (Bugs08 GUI-5; Bugs10 SIDE-87).
 *  All under input_lock: the interpreter notes a warp, a scripted move
 *  forgets or supersedes the ones before it, and the pump takes their
 *  echoes and ends the wait for the rest (Bugs10 SIDE-88).  These were the
 *  last warp's alone, as the paragraphs before SIDE-87's tell.
 *
 *  SDL reports a warp back as a motion event, and handle_mouse_motion
 *  answers that echo with the point the image asked for (see the note
 *  headed `The position the image last warped to', with the window's half
 *  of this file).  Motion from the window system arrives in order
 *  behind it.  A move from -inject does not: the script runs between
 *  slices, before the pump that delivers the echo, so a move made just
 *  after a warp was followed by the warp's echo, which put the pointer
 *  back where the warp had left it -- and the image read that place until
 *  the script moved again.  A scripted move outranks an echo that is
 *  still on its way, so the echo is dropped.
 *
 *  That dropped one echo, and there is one for every warp (Bugs10
 *  SIDE-68).  SDL posts a motion event for each SDL_WarpMouseInWindow,
 *  to the place the pointer is already at as readily as to a new one, and
 *  a loop that warps on every pass leaves one in the queue for every pass
 *  of the slice.  Rectangle class>>fromUser: waited for its press with
 *  1983's `Cursor origin showGridded:' in the loop, which put the pointer
 *  on its grid point each time round, some seventeen times a slice in the
 *  probe that found this.  The flags above were one warp's -- the last --
 *  so the pump dropped the first echo it met and took every one after it
 *  for the hand's own motion, and a script that moved the pointer, waited
 *  and then pressed found the move undone before the image had seen it:
 *  `m 300 200; w 10; d 130' with fromUser: waiting at 0@0 framed its
 *  rectangle from 2@2, the cursor point of the pointer at 0@0 under the
 *  origin cursor, at user, user-interrupt and low-I/O priority alike (a
 *  do-it above the input process never sees a button at all, as in 1983,
 *  and is not a case of this).  A move and a press posted together were
 *  taken at the right place, the press's location words being in the
 *  ring before the pump ran, and that is why SIDE-64's quick clicks were
 *  right while a slow press made after a move was not.  So a scripted
 *  move also throws away the motion events queued before it
 *  (drop_queued_motion, with the window's half of this file): every one
 *  of them is older than the move, and a position is idempotent -- the
 *  newest is the only one that matters -- so nothing they could say is
 *  lost.  The flags stayed for an echo the window system sends later than
 *  the warp, which SDL's dummy driver never does -- and stayed when the
 *  echo had been thrown away, too (Bugs10 SIDE-79, below).  showGridded:
 *  itself no longer warps a pointer that is on its grid point already,
 *  which was the other half of the fault -- a warp worked out from a read
 *  made before a slice ended undid a move made after it, hand or script
 *  -- and is in lib/Graphics-Fixes (Cursor.extension.st); this half is
 *  for every loop that does warp.
 *
 *  And the mark and the move are one hold of input_lock, the motion
 *  queued before them thrown away first (Bugs10 SIDE-76).  They were two
 *  holds, the mark made before the throwing away and the move after it,
 *  so a warp made by another thread between them -- its place stored and
 *  its echo noted, with nothing yet to mark as superseded -- had its echo
 *  answered over this move, and a move made after the warp was undone,
 *  the fault this note began with.  Nothing does that yet: -run warps
 *  and moves on the one thread that pumps, and -serve has no window to
 *  echo a warp.  The note on GFX_warp_pointer, below, has the other half.
 *  The motion is thrown away before the hold, since SDL takes its own
 *  lock to do it and no other lock is ever taken inside this one; an
 *  echo posted between is of a warp that the hold then supersedes.
 *
 *  And an echo thrown away is forgotten (Bugs10 SIDE-79).  The move
 *  marked the last warp's echo superseded and left it outstanding whether
 *  or not it had just thrown that echo out of the queue, and under the
 *  dummy driver, as under any that posts the echo as it warps, it always
 *  had, so nothing came to clear the mark: the hand's next motion within
 *  a pixel of the warp's place was taken for the echo and dropped, and a
 *  press there, whose place went through handle_mouse_motion as well, was
 *  read at the scripted move's place, until a motion further off cleared
 *  it.  So drop_queued_motion says where the motion it threw away was,
 *  and the move forgets the echo if one of those places is within a pixel
 *  of the warp's -- the test handle_mouse_motion makes of an echo -- and
 *  marks it superseded only when it is still to come, from a window
 *  system that sends it later than the warp.  The places are worked out
 *  as the pump works them out, which SDL allows only on its main thread,
 *  the one that pumps and runs -inject's script; a move made on another
 *  thread -- none is, but test_desktop's -- learns no places and marks the
 *  echo superseded, as before.  Closing the window forgets the echo too
 *  (GFX_close): SDL_Quit throws its queue away, and an echo outstanding
 *  then never comes, so the first motion within a pixel of the warp in a
 *  window opened after was snapped to it.
 *
 *  And a motion that was in SDL's queue before the warp was made is not
 *  its echo (Bugs10 SIDE-81).  The move forgot the echo for any motion it
 *  threw away within a pixel of the warp's place, so a motion of the
 *  hand's there, read in before the warp -- SDL reads the window system
 *  whenever something pumps during a slice -- was taken for the echo,
 *  and the echo, coming after the move from a window system that sends
 *  it later than the warp, as X11 does at the next pump, for the hand's
 *  own: it put the pointer back on the warp over the move.  SDL marks an
 *  echo in no way a motion of the hand's is not -- both come as
 *  SDL_GLOBAL_MOUSE_ID, a place and the buttons, no flag -- and a
 *  timestamp tells the two apart only where SDL stamps both: it stamps
 *  X11's motion at the pump that reads it in and the echoes it posts
 *  itself as it warps (the dummy driver, Windows, macOS, Wayland through
 *  pointer constraints) as it posts them, but a Wayland compositor that
 *  warps through wp_pointer_warp_v1 sends the echo with its own clock,
 *  which SDL carries onto its own only roughly.  Where an event stands in
 *  SDL's queue is exact on every driver: the warp puts its echo there or
 *  something after it does, never anything before.  So a warp notes how
 *  many motion events SDL holds as it is made (motion_queued, counted
 *  before the hold, since SDL takes its own lock to count them),
 *  drop_queued_motion says where in the queue each place it threw away
 *  stood, and the move forgets the echo only for a place within a pixel
 *  of the warp's that stood behind those.  The count holds until the
 *  motion ahead of the echo leaves the queue: the pump delivers it, and
 *  the first motion the pump delivered ended the wait for the echo then,
 *  and each it delivers takes one from the count now (SIDE-87, below);
 *  or a move throws it away, after which nothing older than the warp is
 *  left, and the move sets the count to none.  What was left -- a motion
 *  the window system delivers after the warp and ahead of an echo it
 *  sends later, taken for the echo -- is SIDE-87's, below, which also
 *  found that SDL waits on no compositor for the echo, posting its own as
 *  it warps.  test_desktop puts the hand's motion in the queue before a
 *  warp, takes the warp's echo out from behind it and sends it after a
 *  move: before, the pointer was left on the warp.
 *
 *  And a warp that SDL will not echo is not waited for (Bugs10 SIDE-82).
 *  SDL_WarpMouseInWindow neither warps nor posts anything for a window
 *  SDL has as minimized, on every driver, and the echo was noted all the
 *  same and stayed outstanding until the next motion: the hand's first
 *  motion within a pixel of the warp's place was snapped to it, or
 *  dropped if a scripted move had come between.  On X11 SDL has a window
 *  as minimized whenever it is unmapped without SDL's hiding it, as many
 *  window managers unmap a window on another desktop.  So no echo is
 *  noted while SDL has the window minimized (warp_echoes), and every one
 *  still outstanding when the pump meets the window minimized or
 *  hidden is forgotten: the echo of a warp the window system took while
 *  the window was on the screen is ahead of that event in the queue, and
 *  a warp it took after, into a window off the screen and made before
 *  SDL had heard, gets none -- X11 sends no motion to an unmapped window.
 *  (X11 can say a window is minimized by its state a moment before it
 *  unmaps it, and the echo of a warp taken in that moment comes behind
 *  the event and is taken for the hand's motion, at the warp's place.)
 *  The dummy driver cannot minimize a window, so the first half has no
 *  test; test_desktop sends the event for the second, after a warp whose
 *  echo it takes out of the queue: before, the hand's motion to 301,199
 *  was snapped to the warp at 300,200, and after a scripted move dropped.
 *  What was left -- Wayland's compositor warps only a pointer that is over
 *  the window, and Windows none during a click on the title bar, and
 *  nothing SDL answers says so beforehand, so such a warp's echo was
 *  waited for until the next motion -- is SIDE-88's, below.
 *
 *  And the echo of every warp is awaited, not only the last's (Bugs10
 *  SIDE-87).  The flags above were one warp's, the last, and the first
 *  motion of any kind ended the wait.  Under X11 the echo comes from the
 *  X server and reaches SDL's queue at the next pump, after a script's
 *  move, which throws away nothing of it: a slice that warped to 200,150,
 *  250,170 and 300,200 and a scripted move to 100,120 after it had the
 *  first echo, more than a pixel from the last warp's place, taken for the
 *  hand's -- ending the wait for the last -- and the second and third
 *  too, so the move was undone and the pointer left at 300,200.  And a
 *  motion of the hand's that came ahead of an echo ended the wait for it,
 *  so the echo, coming after, was taken for the hand's as well: it put
 *  the pointer back on the warp over a move made between, and was not
 *  answered with the place asked for, which is the note headed `The
 *  position the image last warped to' (a warp to 300,200 whose echo came
 *  back at 299,199, as at a fractional scale, left the pointer at
 *  299,199).  So the warps whose echoes are awaited are kept in order
 *  (warp_echoes_awaited, the newest WARP_ECHOES_AWAITED of them), and a
 *  motion is a warp's echo when it is within a pixel of the place of the
 *  oldest awaited warp that it does not stand ahead of in SDL's queue (the
 *  count SIDE-81 keeps, now one for each); echoes come in the order of
 *  their warps, so the warps older than that one have had theirs or will
 *  get none, and are forgotten with it.  A motion that is no warp's echo
 *  is the hand's, and leaves every wait as it was.  The echo of the newest
 *  warp is answered with its place, unless a scripted move has been made
 *  since; the echo of an older one is dropped, the pointer being where a
 *  later warp, or a move made after one, has put it already.  A scripted
 *  move forgets the newest awaited warp whose echo it threw away, with
 *  every one older, and supersedes the rest.  A button's place ends no
 *  wait and is never dropped: a press is the hand's, at the place it was
 *  made, and is answered with the newest warp's place only when it is
 *  within a pixel of it and no scripted move has been made since.  Past
 *  WARP_ECHOES_AWAITED warps between two pumps the oldest are forgotten,
 *  and their echoes taken for the hand's: under X11, after a scripted
 *  move, that undoes the move.
 *
 *  And the wait for an echo ends with the first pump that begins after its
 *  warp (Bugs10 SIDE-88), by when the echo has come or never will.  SDL
 *  3.4.20 posts the echo itself, inside SDL_WarpMouseInWindow, under the
 *  dummy driver, Windows, Wayland and macOS -- each sends the place with
 *  SDL_SendMouseMotion as it warps -- so it is in SDL's queue before the
 *  warp returns.  Under X11 the X server makes it: ProcWarpPointer and
 *  ProcXIWarpPointer move the pointer through SetCursorPosition with an
 *  event asked for, and miPointerMove queues a motion event for every such
 *  move, to where the pointer is already as readily as to a new place;
 *  Dispatch processes that queue before it reads the client's next
 *  request, and SDL's warp waits for the reply to one (XSync), so the echo
 *  is in Xlib's queue before the warp returns, and the pump's first
 *  SDL_PollEvent, which reads everything there into SDL's queue, takes it
 *  in.  A pump goes on to the end of what that read in.  The wait outlived
 *  the pump, until the next motion of any kind, and a warp can get no
 *  echo: Wayland's compositor warps only a pointer over the window, and
 *  SDL then neither warps nor posts; Windows warps nothing during a click
 *  on the title bar; and SDL drops an echo at the place of the motion it
 *  posted last, so of two warps to one place that X11 echoes in one pump,
 *  the second's is dropped.  The echo awaited
 *  for such a warp took the hand's next motion within a pixel of the
 *  warp's place for itself, however much later it came, and snapped it to
 *  the warp's place, or dropped it if a scripted move had come between: a
 *  warp to 300,200 that was not echoed and the hand's motion to 301,199 a
 *  pump later left the pointer at 300,200, or at 100,120 after a scripted
 *  move to it.  Ending the wait with the pump bounds a misreading to one
 *  motion within a pixel of each such warp's place, in the pump that
 *  follows it.
 *  It is not the timeout SIDE-81 and SIDE-82 turned down, which could end
 *  the wait for an echo still on its way: the pump is where SDL delivers
 *  every echo it is going to.  What is left is an echo SDL delivers
 *  later than that pump, taken for the hand's: macOS puts a warp off while
 *  the window is being moved and makes it, with its echo, when the move
 *  ends; and a Wayland compositor's own motion after a warp, which SDL
 *  drops as no change unless the compositor's fixed-point place differs
 *  from the one SDL posted.  test_desktop takes echoes out of SDL's queue
 *  and sends them late, as X11 does, or not at all.  (The second of those
 *  is no move now, and the first the pointer's true place: Bugs10
 *  SIDE-96, below.)
 *
 *  And a scripted move reads in what the window system has delivered
 *  before it throws the queued motion away (Bugs10 SIDE-94; the note on
 *  drop_queued_motion).  A hand's motion the window system had delivered
 *  and SDL not yet read in came at the pump after the move and undid it;
 *  and under X11 the move now reads in the echoes of the warps made before
 *  it, which the X server sends before it answers the XSync each warp ends
 *  with, and throws them away, so X11's echoes no longer reach SDL's queue
 *  after a move, as the paragraphs above have them do.  An echo that does
 *  still come after a move -- from a window system that sends it later
 *  than that -- is superseded as before.  test_desktop has a motion
 *  delivered for SDL to read in at its next pump: before, it put the
 *  pointer back where the hand had been.
 *
 *  And an echo is told by its place in the window, within a pixel of the
 *  window's, not by its place on the display (Bugs10 SIDE-95).  The test
 *  was within a pixel of the display, on the place the pump worked the
 *  echo back to, and the window system rounds a warp to its own pixels:
 *  SDL hands it a place in the window's coordinates, a fraction wherever a
 *  display pixel is not a whole number of them, and the X server warps to
 *  the whole pixel the fraction is cut down to (XWarpPointer is given
 *  `(int) x', XIWarpPointer a 16.16 fixed point that ProcXIWarpPointer
 *  cuts to an int), and echoes it there.  Worked back, that is up to a
 *  pixel of the window short of the place, which is more than a pixel of
 *  the display wherever the display is shown below a scale of 1 -- under
 *  ST_DISPLAY_FIT=off with a letterbox or stretch presentation in a window
 *  smaller than the display.  On a real X server, a 640x480 display shown
 *  in a 400x300 window, a scale of 0.625, a warp to 302,203 was echoed at
 *  the window's 188,126 for 188.75,126.875, worked back to 300,201, and a
 *  warp to 3,3 at 1,1, two pixels off: taken for the hand's, it moved the
 *  pointer off the place the image had put it at, and after a scripted
 *  move undid the move.  Every window system's echo is less than a pixel
 *  of the window from the place SDL was given, which is what each warp
 *  keeps now (warp_window): X11's short of it by the fraction cut off,
 *  Windows' own WM_MOUSEMOVE at the pixel SetCursorPos rounds it to, a
 *  Wayland compositor's at its 24.8 fixed point, and SDL's own echo --
 *  every driver but X11's posts one -- at the place itself.  So a motion
 *  is compared with that place in the window's pixels -- its coordinates
 *  times its pixel density, a point being two pixels on a doubled
 *  desktop -- and is an echo when it is less than one of them from it on
 *  each axis.  Where a display pixel is a pixel of the window, as the
 *  desktop fitted to its window has it, that is the pixel itself, where
 *  it was the pixel and the eight around it, so a hand's motion a pixel
 *  from a warp's place is never taken for its echo; it is narrower than a
 *  display pixel wherever the display is magnified.  test_desktop shows a
 *  640x480 display in a 400x300 window and sends a warp's echo back as
 *  X11 would: before, the pointer was left at 300,201, after a scripted
 *  move as well.
 *
 *  And a motion less than a pixel of the window from where the newest warp
 *  left the pointer, while nothing has been seen to take the pointer from
 *  there, is no move (Bugs10 SIDE-96; warp_rest).  Such a motion is the
 *  window system saying again where the pointer is, and it came later
 *  than the wait for an echo lasts and was taken for the hand's: a Wayland
 *  compositor's own motion after a warp, which SDL does not drop as no
 *  change when the compositor's 24.8 fixed point differs from the place SDL
 *  posted, and Windows' WM_MOUSEMOVE at the pixel SetCursorPos rounded the
 *  warp to, after SDL's own echo at the place, which SDL lets through when
 *  it is stamped more than a tick after the warp (SDL_windowsevents.c
 *  drops those up to a tick after it); each undid a scripted move made
 *  between the warp's echo and it, and below a scale of 1 moved the
 *  pointer off the place the image had put it at.  The rest is kept with the
 *  newest warp (warp_rest), the place SDL was given and the count of
 *  motion ahead of it in SDL's queue, which is older than the warp and
 *  says nothing of it.  A motion standing after the warp a pixel of the
 *  window or more from the place, a press anywhere else, the pointer
 *  leaving or entering the window, the window moving, being resized,
 *  minimized, hidden or closed, or a display pixel standing for something
 *  else in the window, takes the rest away; the newest warp's echo, which
 *  says the pointer is there after whatever came before it, puts it back.
 *  A scripted move reads the motion it throws away the same way, oldest
 *  first.  A press at the place after the wait is answered with the warp's
 *  place, as within it, unless a scripted move has been made since.  What
 *  it costs: a warp the window system did not make -- Wayland's with the
 *  pointer off the window, Windows' during a click on the title bar or a
 *  click that brings the window forward, macOS's while it puts the warp
 *  off -- leaves a rest where the pointer is not, and the first event
 *  after it, if it comes less than a pixel of the window from the place
 *  with nothing between, is taken for no move, which leaves the pointer
 *  at the warp's place, or at a scripted move's made since; and the hand's
 *  own motion within that one pixel of the window, where the window system
 *  reports fractions of one, is not seen until it leaves the pixel.  What
 *  this does not touch, and is closed rather than mended: macOS makes a
 *  warp it put off during a move of the window at the end of the move, at
 *  the place on the screen the warp asked for (Cocoa_WarpMouseGlobal keeps
 *  window->x + x as the warp is made, and SDL_cocoawindow.m's
 *  onMovingOrFocusClickPendingStateCleared makes it), so the pointer lands
 *  short of the warp's place in the window by the window's travel, and
 *  the echo SDL posts there is where the pointer is, taken for the hand's
 *  as it should be; a scripted move made during the window's move is
 *  undone by it, as by any motion the window system delivers after a move
 *  (Bugs10 SIDE-94).  test_desktop sends a compositor's motion at the
 *  warp's place a pump after its echo, after a scripted move and below a
 *  scale of 1, and the hand's motion away and back.
 */
#define WARP_ECHOES_AWAITED 64

typedef struct {
    int     x;          /*  the place, on the display, as the warp stored it */
    int     y;
    float   wx;         /*  and in the window, as SDL was told it  */
    float   wy;
    int     placed;     /*  wx and wy are known  */
    unsigned long seq;  /*  which warp this is  */
    int     behind;     /*  motion events ahead of the echo in SDL's queue  */
    int     pumped;     /*  a pump has begun since the warp  */
} awaited_echo;

/*
 *  The warps whose echoes are awaited, oldest first, each noted in the hold
 *  that stores its place (Bugs10 SIDE-76; the note on GFX_warp_pointer).
 *  The place is kept, not read back, for the reason the note headed `The
 *  position the image last warped to', with the window's half of this
 *  file, gives.  `behind' counts the motion events that were in SDL's
 *  queue when the warp was made, less those that have left it since, none
 *  of which is the echo (Bugs10 SIDE-81).  The place in the window's pixels
 *  is the one SDL was given, worked out by warp_window just after the hold
 *  and kept by `seq' (Bugs10 SIDE-95): it takes SDL to work it out, which
 *  is done outside input_lock, and nothing reads it between, the pump and
 *  the warp being on one thread; a warp still without it is no echo's.
 *  Under input_lock.
 */
static awaited_echo  warp_echoes_awaited[WARP_ECHOES_AWAITED];
static int           warp_echoes_count;
static int           warp_echo_superseded;
static unsigned long warp_echo_seq;

/*
 *  Where the newest warp left the pointer, for as long as nothing has been
 *  seen to take it from there (Bugs10 SIDE-96; the note above
 *  WARP_ECHOES_AWAITED).  `behind' counts the motion events that were in
 *  SDL's queue when the warp was made, less those that have left it since,
 *  as an awaited echo's does: they are older than the warp and say nothing
 *  of where it left the pointer.  `rests' is cleared by a motion or a press
 *  a pixel of the window or more from the place, and set again by the
 *  newest warp's echo, which says the pointer is there after anything that
 *  came before it; `moved' says a scripted move has been made since, which
 *  a press at the place is not answered over.  Under input_lock.
 */
typedef struct {
    int     x;          /*  the place, on the display, as the warp stored it */
    int     y;
    float   wx;         /*  and in the window's pixels, as SDL was told it  */
    float   wy;
    int     placed;     /*  wx and wy are known  */
    unsigned long seq;  /*  which warp this is  */
    int     behind;     /*  motion events ahead of the warp in SDL's queue  */
    int     rests;      /*  nothing has been seen to take the pointer away  */
    int     moved;      /*  a scripted move has been made since the warp  */
} warp_rest_place;

static warp_rest_place  warp_rest;

/*  Forget the oldest awaited warps, up to and with the one at `last'.  */
static void
forget_warp_echoes_locked(int last)
{
    int n = last + 1;

    if (n >= warp_echoes_count) {
        warp_echoes_count    = 0;
        warp_echo_superseded = 0;
        return;
    }
    if (n <= 0)
        return;
    memmove(warp_echoes_awaited, warp_echoes_awaited + n,
            (size_t) (warp_echoes_count - n) * sizeof warp_echoes_awaited[0]);
    warp_echoes_count -= n;
}

static unsigned long
note_warp_echo_locked(int x, int y, int behind)
{
    awaited_echo   *e;

    if (warp_echoes_count == WARP_ECHOES_AWAITED)
        forget_warp_echoes_locked(0);
    e = &warp_echoes_awaited[warp_echoes_count++];
    e->x      = x;
    e->y      = y;
    e->wx     = 0.0f;
    e->wy     = 0.0f;
    e->placed = 0;
    e->seq    = ++warp_echo_seq;
    e->behind = behind;
    e->pumped = 0;
    warp_echo_superseded = 0;
    warp_rest.x      = x;
    warp_rest.y      = y;
    warp_rest.wx     = 0.0f;
    warp_rest.wy     = 0.0f;
    warp_rest.placed = 0;
    warp_rest.seq    = e->seq;
    warp_rest.behind = behind;
    warp_rest.rests  = 1;
    warp_rest.moved  = 0;
    return e->seq;
}

/*
 *  The window's pointer is no longer where the newest warp left it, or its
 *  place there no longer stands for the same place on the display (Bugs10
 *  SIDE-96; the note above WARP_ECHOES_AWAITED).
 */
static void
forget_warp_rest_locked(void)
{
    warp_rest.rests = 0;
}

/*
 *  Whether a place in the window's pixels is a warp's echo: less than a
 *  pixel of the window from the place SDL was given, on each axis (Bugs10
 *  SIDE-95; the note above WARP_ECHOES_AWAITED).  It was within a pixel of
 *  the display, on each axis, of the place the warp stored.
 */
static int
within_a_window_pixel(float x, float y, float ex, float ey)
{
    float dx = x - ex;
    float dy = y - ey;

    return dx > -1.0f && dx < 1.0f && dy > -1.0f && dy < 1.0f;
}

static int
is_echo_of_locked(const awaited_echo *e, float x, float y)
{
    return e->placed && within_a_window_pixel(x, y, e->wx, e->wy);
}

/*
 *  What the motion a scripted move threw away says of where the newest warp
 *  left the pointer, taken oldest first (Bugs10 SIDE-96): as the pump would
 *  have taken it, a motion standing after the warp a pixel of the window or
 *  more from its place takes the pointer away, and the warp's echo, while
 *  it is awaited, puts it back.  The places not kept, the oldest, are not
 *  known, so if any of them stood after the warp the pointer is taken to
 *  have left.  Called before the move forgets the echoes it threw away.
 */
static void
rest_after_thrown_locked(const float *xs, const float *ys, const int *at,
                         int kept, int thrown)
{
    int echo = warp_echoes_count > 0
            && warp_echoes_awaited[warp_echoes_count - 1].seq == warp_rest.seq;
    int start = 0;
    int i;
    int j;

    if (thrown - kept > warp_rest.behind)
        warp_rest.rests = 0;
    for (i = 1; i < kept; ++i)
        if (at[i] < at[start])
            start = i;
    for (j = 0; j < kept; ++j) {
        i = (start + j) % kept;
        if (at[i] < warp_rest.behind)
            continue;
        if (!warp_rest.placed
         || !within_a_window_pixel(xs[i], ys[i], warp_rest.wx, warp_rest.wy))
            warp_rest.rests = 0;
        else if (echo) {
            warp_rest.rests = 1;
            echo = 0;
        }
    }
    warp_rest.behind = 0;
    warp_rest.moved  = 1;
}

/*
 *  How many places of the motion a scripted move throws away are kept for
 *  the test above, the newest: the newest echo the move throws away is the
 *  one that says the most, every older warp's being before it.
 */
#define DROPPED_PLACES  64

static int drop_queued_motion(float *xs, float *ys, int *at, int max,
                              int *thrown);

void
GFX_inject_mouse(int x, int y)
{
    gfx_form    form;
    float       xs[DROPPED_PLACES];
    float       ys[DROPPED_PLACES];
    int         at[DROPPED_PLACES];
    int         dropped;
    int         thrown = 0;
    int         i;
    int         k;

    if (GFX_form_from_oop(display_form, &form)) {
        if (x < 0)
            x = 0;
        if (y < 0)
            y = 0;
        if (x >= form.width)
            x = form.width - 1;
        if (y >= form.height)
            y = form.height - 1;
    }
    dropped = drop_queued_motion(xs, ys, at, DROPPED_PLACES, &thrown);
    input_enter();
    /*
     *  Thrown away, an echo is forgotten, and with it every older warp's;
     *  still to come, it is superseded (Bugs10 SIDE-79 and SIDE-87), and
     *  nothing left in the queue is older than the warp; a motion that was
     *  in the queue before a warp is not its echo (Bugs10 SIDE-81; the
     *  notes above WARP_ECHOES_AWAITED).  What the window system had
     *  delivered was read into the queue before it was thrown away (Bugs10
     *  SIDE-94), X11's echoes with it.  The places are the window's
     *  (Bugs10 SIDE-95).  The motion thrown away still says whether the
     *  pointer is where the newest warp left it, and the move is marked
     *  (Bugs10 SIDE-96).
     */
    rest_after_thrown_locked(xs, ys, at, dropped, thrown);
    for (k = warp_echoes_count - 1; k >= 0; --k) {
        for (i = 0; i < dropped; ++i)
            if (at[i] >= warp_echoes_awaited[k].behind
             && is_echo_of_locked(&warp_echoes_awaited[k], xs[i], ys[i]))
                break;
        if (i < dropped)
            break;
    }
    forget_warp_echoes_locked(k);
    if (warp_echoes_count > 0) {
        warp_echo_superseded = 1;
        for (k = 0; k < warp_echoes_count; ++k)
            warp_echoes_awaited[k].behind = 0;
    }
    queue_motion_locked(x, y);
    input_leave();
}

/*
 *  Move the pointer by dx,dy from where it is -- primitive 216,
 *  InputSensor>>primCursorLocMoveBy: (Bugs10 SIDE-71).
 *
 *  1983's InputSensor>>currentCursor: keeps the hot spot where it is when
 *  a cursor of another offset is shown by reading the pointer and putting
 *  it back the difference of the two offsets away: `self primCursorLocPut:
 *  self cursorPoint + newCursor offset', a read through primitive 90 and a
 *  warp through primitive 91 some twenty bytecodes apart.  On the Alto
 *  nothing moved the pointer in between that the warp could undo.  Here the
 *  desktop's interpreter runs in slices, and the pointer moves between them
 *  -- the pump delivers a hand's motion, -inject a script's -- so a slice
 *  that ended after the read and before the warp put the pointer back where
 *  it had been read, and the move made between was lost: a process that
 *  showed the cross-hair and then the arrow in a loop while a script moved
 *  the pointer three hundred times, two slices apart, had 87 of the moves
 *  undone, the same 87 in three runs, and none when the two cursors had
 *  the same offset.  Every Cursor>>show and showWhile: of a cursor whose
 *  offset differs does this -- a scroll bar's, as the hand moves over it,
 *  and the end of every gesture that put up a cursor of its own.  No order
 *  of Smalltalk statements closes the gap, since a slice can end between
 *  any two of them; this primitive reads the pointer and warps it from that
 *  reading inside one bytecode, and a slice ends only between bytecodes.
 *  The pump and the script run between slices on the thread that runs the
 *  desktop's interpreter (-run is single-threaded), so nothing comes
 *  between the read and the warp; a move made before it is moved by the
 *  difference with the rest, and a move made after it stands.  The sums
 *  are taken wide and brought into an int, since the primitive clamps a
 *  SmallInteger of any size into one; the warp brings them onto the
 *  display.
 */
static int
int_from_wide(int64_t v)
{
    return v < INT32_MIN ? INT32_MIN : v > INT32_MAX ? INT32_MAX : (int) v;
}

/*
 *  And the read and the move are one step for every thread, not only
 *  between slices (Bugs10 SIDE-74).  The two were GFX_mouse_point and
 *  GFX_warp_pointer, each taking input_lock for itself, which is one step
 *  on -run's one thread and two under -serve, where every worker shows
 *  cursors -- Compiler evaluate: the execute cursor and the arrow -- and a
 *  move another worker made between the read and the store was written
 *  over: eight workers each showing the cross-hair, the origin cursor and
 *  the arrow three thousand times, with InputSensor>>currentCursor:'s own
 *  race closed, still left `Sensor cursorPoint' 50, 55 and 144 pixels up
 *  and left of where it began in three runs.  So the place is read, worked
 *  out and stored with input_lock held throughout, and the window's
 *  pointer follows after (warp_window); a pointer that would not move is
 *  not warped, so no echo is asked for.  The display's extent is read
 *  first, outside the lock, since it is an object in the image; a display
 *  that changes size between is brought onto by the next move.  The warp's
 *  echo is noted in the same hold, the window's warp made after it (Bugs10
 *  SIDE-76; the note on GFX_warp_pointer).
 */
static void warp_window(int x, int y, unsigned long seq);
static int  warp_echoes(void);
static int  motion_queued(void);

static int
display_extent(int *width, int *height)
{
    gfx_form    form;

    if (!GFX_form_from_oop(display_form, &form))
        return 0;
    *width = form.width;
    *height = form.height;
    return 1;
}

static void
onto_display(int *x, int *y, int bounded, int width, int height)
{
    if (!bounded)
        return;
    if (*x < 0)                 *x = 0;
    if (*y < 0)                 *y = 0;
    if (*x >= width)            *x = width - 1;
    if (*y >= height)           *y = height - 1;
}

static void
trace_move(const char *what, int x, int y, int moved)
{
    if (input_traced())
        fprintf(stderr, "st2026: %8.3f %s to %d,%d%s\n",
                (double) ST_time_monotonic_ns() / 1e9, what, x, y,
                moved ? "" : " (already there)");
}

void
GFX_move_pointer_by(int dx, int dy)
{
    int     width = 0;
    int     height = 0;
    int     bounded = display_extent(&width, &height);
    int     echoes = warp_echoes();
    int     behind = echoes ? motion_queued() : 0;
    int     x;
    int     y;
    int     moved;
    unsigned long seq = 0;

    input_enter();
    x = int_from_wide((int64_t) mouse_x + dx);
    y = int_from_wide((int64_t) mouse_y + dy);
    onto_display(&x, &y, bounded, width, height);
    moved = x != mouse_x || y != mouse_y;
    queue_motion_locked(x, y);
    if (moved && echoes)
        seq = note_warp_echo_locked(x, y, behind);
    else if (moved)
        forget_warp_rest_locked();      /*  Bugs10 SIDE-96  */
    input_leave();
    trace_move("moved", x, y, moved);
    if (moved && echoes)
        warp_window(x, y, seq);
}

/*
 *  Put the pointer on its grid from where it is -- primitive 217,
 *  InputSensor>>primCursorLocGrid:offset:, which Cursor>>showGridded:
 *  sends (Bugs10 SIDE-72).
 *
 *  showGridded: puts the cursor point on the grid point nearest it, and
 *  Rectangle class>>fromUser: sends it on every pass of both its loops.
 *  SIDE-68 left it reading the pointer once and warping only when the
 *  pointer was off its grid point, which for the grid of 1@1 that
 *  `Rectangle fromUser' uses is never; but `Rectangle fromUser: 40@40', or
 *  `Form fromUser: 8@8', pulls the pointer onto a coarser grid, and there
 *  the read and the warp were still two primitives -- 90, and 91 some
 *  hundreds of bytecodes later, after Point>>grid:'s fractions -- with the
 *  race SIDE-71 took out of InputSensor>>currentCursor:.  A slice that
 *  ended between them, after a move had taken the pointer off its grid
 *  point and before the warp that snaps it, put the pointer on the grid
 *  point of the place it had been read at, and the move made between the
 *  slices -- the pump's for a hand, -inject's for a script -- was undone.
 *  The pointer is off its grid point only until the first pass after a
 *  move, so it takes a loop that reads the pointer late in a slice, which
 *  a process sharing the processor with a busy one does: a probe that ran
 *  showGridded: with a grid of 16@16 in a loop after twenty thousand
 *  bytecodes of other work, while a script moved the pointer off the
 *  grid and, a slice later, to another place, three hundred times, had
 *  21 of the second moves undone (test_image's SIDE-72 check).
 *  Moving by `there - here' through primitive 216 would carry such a move
 *  along instead of undoing it, but the difference was worked out from
 *  the place read before it, so the pointer would land off its grid by up
 *  to half a step and the next pass snap it to a point as much as a whole
 *  step from the one nearest the move.  So the grid point is worked out
 *  here, from the place read here, and the pointer warped to it in the
 *  same bytecode; nothing comes between, as for 216.
 *
 *  The arithmetic is Point>>grid:'s, exactly: `x roundTo: gx', which is
 *  `(x / gx) rounded * gx', halves going away from zero, and 0 where the
 *  grid's component is 0; the offset is taken off before and put back
 *  after, the grid being the cursor point's.  The point is brought onto
 *  the display before it is compared with the pointer, as the warp would
 *  bring it, so that a grid point past the display's edge is not warped
 *  to on every pass, each warp echoed by SDL as a motion event (the note
 *  above GFX_inject_mouse), only to be brought back to the edge again.
 */
static int64_t
round_to(int64_t v, int64_t g)
{
    int64_t a = v < 0 ? -v : v;
    int64_t b = g < 0 ? -g : g;
    int64_t q;

    if (g == 0)
        return 0;
    q = (2 * a + b) / (2 * b);          /*  |v / g|, halves up  */
    return ((v < 0) != (g < 0) ? -q : q) * g;
}

void
GFX_grid_pointer(int gx, int gy, int ox, int oy)
{
    int     width = 0;
    int     height = 0;
    int     bounded = display_extent(&width, &height);
    int     echoes = warp_echoes();
    int     behind = echoes ? motion_queued() : 0;
    int     tx;
    int     ty;
    int     moved;
    unsigned long seq = 0;

    /*
     *  Under input_lock from the read to the store, as GFX_move_pointer_by
     *  is, so that a move made by another worker is not written over
     *  (Bugs10 SIDE-74; the note above GFX_move_pointer_by), and the echo
     *  noted in the same hold (Bugs10 SIDE-76).
     */
    input_enter();
    tx = int_from_wide(round_to((int64_t) mouse_x - ox, gx) + ox);
    ty = int_from_wide(round_to((int64_t) mouse_y - oy, gy) + oy);
    onto_display(&tx, &ty, bounded, width, height);
    moved = tx != mouse_x || ty != mouse_y;
    queue_motion_locked(tx, ty);
    if (moved && echoes)
        seq = note_warp_echo_locked(tx, ty, behind);
    else if (moved)
        forget_warp_rest_locked();      /*  Bugs10 SIDE-96  */
    input_leave();
    if (moved) {
        trace_move("gridded", tx, ty, moved);
        if (echoes)
            warp_window(tx, ty, seq);
    }
}

/*
 *  Put the pointer at x,y -- primitive 91, InputState>>primCursorLocPut:.
 *
 *  The VM's idea of the pointer moves at once, and the image is told,
 *  without waiting for the window system to say so.  The image warps the
 *  pointer and then immediately reads it back -- PopUpMenu>>startUp: does
 *  both in consecutive statements -- so a warp that only takes effect when
 *  SDL gets round to reporting it is a warp that has not happened yet.
 *  The window's pointer follows (warp_window), and the motion event SDL
 *  posts for it is answered with the place stored here (the note headed
 *  `The position the image last warped to', with the window's half of
 *  this file).
 *
 *  The place is stored and the echo noted in one hold of input_lock
 *  (Bugs10 SIDE-76).  They were two: warp_locally clamped the place and
 *  stored it, and the echo was noted afterwards from mouse_x and mouse_y,
 *  in a second hold, so a move made by another thread between the two --
 *  a script's through GFX_inject_mouse, a worker's through primitive 216
 *  -- was taken for the place the warp would echo, and the echo, which
 *  comes back at the warp's place and not within a pixel of the move's,
 *  was then queued as the hand's own motion and put the pointer back on
 *  the warp, over the move made after it; and a move between that marked
 *  an earlier warp's echo superseded had the mark cleared by the second
 *  hold.  The echo is noted from the place the warp stores, which is what
 *  mouse_x and mouse_y said after the first hold when nothing came
 *  between.  Nothing comes between yet: -run warps and moves on the one
 *  thread that pumps and runs -inject's script, and -serve, whose workers
 *  do warp at once, has no window, so no echo.  Primitives 216 and 217
 *  noted theirs in a second hold as well, warp_window's, and note it in
 *  theirs now.  test_desktop warps on one thread while a second moves the
 *  pointer through GFX_inject_mouse, twenty thousand times, and asks that
 *  the pump leave the pointer at the place stored last: 724, 838 and 807
 *  times it did not, in three runs, and 570 and 601 times with this half
 *  alone, GFX_inject_mouse's two holds taking the place of these (the note
 *  above it); never with both.
 */
void
GFX_warp_pointer(int x, int y)
{
    int     width = 0;
    int     height = 0;
    int     bounded = display_extent(&width, &height);
    int     echoes = warp_echoes();
    int     behind = echoes ? motion_queued() : 0;
    int     moved;
    unsigned long seq = 0;

    onto_display(&x, &y, bounded, width, height);
    input_enter();
    moved = x != mouse_x || y != mouse_y;
    queue_motion_locked(x, y);
    if (echoes)
        seq = note_warp_echo_locked(x, y, behind);
    else
        forget_warp_rest_locked();      /*  Bugs10 SIDE-96  */
    input_leave();
    trace_move("warped", x, y, moved);
    if (echoes)
        warp_window(x, y, seq);
}

/*
 *  What the image is able to decode, and why a code outside it must never
 *  reach the ring.
 *
 *  InputState>>keyAt:put: hands any code it does not recognise straight to
 *  KeyboardEvent, which asks Character for `value: code' -- and
 *  CharacterTable has 256 entries.  Anything above that raises
 *  SubscriptOutOfBounds inside the input process, and an unhandled error
 *  there is not fatal: Error>>defaultAction answers nil and the process goes
 *  round its loop for the next event.  So one bad code does not fail once,
 *  it fails forever, and the input process runs at lowIOPriority -- above
 *  the user process that draws.  Everything below it starves.  A window that
 *  stops repainting while the image is plainly busy is what that looks like.
 *
 *  The SDL path never produces one: it drops any keycode it has no mapping
 *  for.  These two take their number from a script, so they hold the same
 *  line rather than trusting the caller.
 */
#define KEY_CODE_MAX        255

/*
 *  The bits InputState reserves for the mouse and keyset -- its BitMin to
 *  BitMax, 8r200 to 8r207.  The shift below is defined only for those: the
 *  code used to be shifted by whatever the caller passed, and `1 << (0 -
 *  128)' is undefined behaviour rather than merely a wrong answer.
 */
#define KEYSET_BIT_FIRST    128
#define KEYSET_BIT_LAST     135

void
GFX_inject_button(unsigned code, int down)
{
    if (code < KEYSET_BIT_FIRST || code > KEYSET_BIT_LAST)
        return;
    set_button_bit((int) (code - KEYSET_BIT_FIRST), down);
    queue_transition(down ? ST_EVENT_BISTATE_ON : ST_EVENT_BISTATE_OFF, code);
}

/*
 *  The four keys InputState keeps a state for rather than queueing: left
 *  shift, right shift, control and lock, 8r210 to 8r213.  The window keeps
 *  its own note of which of them it has told the image are down, so that a
 *  character typed as text can be delivered with them let go and pressed
 *  again (see queue_typed, and the comment above GFX_key_event).
 */
#define KEY_META_FIRST      136
#define KEY_META_LAST       139

static unsigned meta_held;

static void
queue_key(unsigned code, int down)
{
    if (code >= KEY_META_FIRST && code <= KEY_META_LAST) {
        unsigned    bit = 1u << (code - KEY_META_FIRST);

        meta_held = down ? (meta_held | bit) : (meta_held & ~bit);
    }
    queue_transition(down ? ST_EVENT_BISTATE_ON : ST_EVENT_BISTATE_OFF, code);
}

void
GFX_inject_key(unsigned code, int down)
{
    if (code > KEY_CODE_MAX)
        return;
    queue_key(code, down);
}

/*
 *  ----------  The wheel  ----------
 *
 *  1983 had three buttons and no wheel, so there is no event word for one
 *  and no bit of `bitState' that means it.  Inventing either would put a
 *  transition in the ring for something that is not a transition: a notch is
 *  an amount, and two notches are twice as much rather than a second edge.
 *
 *  So it is a counter the window fills and the image drains -- read once,
 *  taken away, and any fraction kept for next time.  A notched mouse reports
 *  a whole 1.0 and a trackpad reports a tenth of one at a time; both add up
 *  here, and neither is rounded away.
 */
static float    wheel_pending;

void
GFX_inject_wheel(int notches)
{
    input_enter();
    wheel_pending += (float) notches;
    input_leave();
}

int
GFX_wheel_take(void)
{
    int whole;

    input_enter();
    whole = (int) wheel_pending;            /*  toward zero, either sign  */
    wheel_pending -= (float) whole;
    input_leave();
    return whole;
}

#ifndef ST_HAVE_SDL3

/*  ----------  Headless build  ----------  */

int
GFX_open(const char *title, int width, int height, char *errbuf, size_t errlen)
{
    (void) title;
    (void) width;
    (void) height;
    if (errbuf && errlen)
        snprintf(errbuf, errlen, "built without SDL3");
    return -1;
}

void    GFX_close(void)     { }
int     GFX_pump(void)      { return 1; }
int     GFX_is_open(void)   { return 0; }
void    GFX_set_cursor(st_oop form) { (void) form; }
void    GFX_inject_expose(void) { }
void    GFX_note_blit(const gfx_blit *b) { (void) b; }
int     GFX_write_coverage(const char *p) { (void) p; return 0; }
static void warp_window(int x, int y, unsigned long seq)
            { (void) x; (void) y; (void) seq; }
static int  warp_echoes(void) { return 0; }
void    GFX_present_if_undoing(const gfx_blit *b) { (void) b; }

/*  No window, so no warp is echoed and no motion is queued but ours.  */
static int  drop_queued_motion(float *xs, float *ys, int *at, int max,
                               int *thrown)
            { (void) xs; (void) ys; (void) at; (void) max;
              *thrown = 0; return 0; }
static int  motion_queued(void) { return 0; }
char   *GFX_clipboard_text(void) { return NULL; }
int     GFX_clipboard_set(const char *text) { (void) text; return -1; }
void    GFX_key_event(int down, uint32_t key, unsigned mod)
            { (void) down; (void) key; (void) mod; }
void    GFX_text_event(const char *utf8, unsigned mod)
            { (void) utf8; (void) mod; }

/*
 *  Nothing to adopt.  The other half of this file rebuilds the texture and
 *  tells the image its screen changed size; here there is no texture and no
 *  window that could have changed, so a new display Form is simply the
 *  display Form.  GFX_set_display calls it unconditionally -- it is above
 *  the #ifdef and belongs to both halves -- so the stub has to exist, and
 *  its absence is what used to keep a headless build from linking at all.
 */
static void
adopt_display_extent(void)
{
}

/*
 *  main.c prints these after GFX_open succeeds, which here it never does,
 *  so nothing calls them in this build.  They are still declared in gfx.h
 *  and referenced from a translation unit that does not know which half was
 *  compiled, and the linker resolves references, not calls.  The answers
 *  are the ones gfx.h documents for "before there is a window".
 */
int
GFX_scale(void)
{
    return 1;
}

void
GFX_window_size(int *width, int *height)
{
    if (width)
        *width = 0;
    if (height)
        *height = 0;
}

const char *
GFX_presentation(void)
{
    return "none -- built without SDL3";
}

void
GFX_geometry(char *out, size_t len)
{
    if (out && len)
        snprintf(out, len, "no window -- built without SDL3");
}

#else   /*  ST_HAVE_SDL3  */

#include <SDL3/SDL.h>

static SDL_Window      *window;
static SDL_Renderer    *renderer;
static SDL_Texture     *texture;
static int              texture_w;
static int              texture_h;

/*
 *  Whether characters come from the window system's text; see the comment
 *  above GFX_key_event.  Set until GFX_open finds otherwise, so a test that
 *  drives the translation with no window gets the path a window takes.
 */
static int              text_input = 1;

static uint8_t *coverage;
static int      coverage_w;
static int      coverage_h;

static void
coverage_resize(int width, int height)
{
    if (width == coverage_w && height == coverage_h)
        return;
    free(coverage);
    coverage   = (uint8_t *) calloc((size_t) width * (size_t) height, 1);
    coverage_w = coverage ? width : 0;
    coverage_h = coverage ? height : 0;
}

/*
 *  The title, kept so ST_DISPLAY_TRACE can rebuild it after a resize.
 *
 *  A screenshot is what anyone sends when the screen looks wrong, and a
 *  screenshot of a window cannot say how many physical pixels its logical
 *  presentation was spread over -- which is the only number that decides
 *  whether a one-bit halftone comes out exact.  Three rounds of images went
 *  by before that was obvious.  So under ST_DISPLAY_TRACE the numbers go in
 *  the title bar, where the screenshot already is.
 */
static char             window_title[96];

/*  The pointer's current shape, kept so an unchanged one is not rebuilt.  */
static SDL_Cursor      *sdl_cursor;
static uint16_t         cursor_bits[16];
static int              cursor_hot_x = -1;
static int              cursor_hot_y = -1;

int
GFX_is_open(void)
{
    return window != NULL;
}

/*
 *  The system's clipboard.  What the text editor copies or cuts goes here
 *  as well as into the image's own CurrentSelection, and what it pastes
 *  comes from here when there is anything, so text moves between a
 *  workspace and the rest of the desktop in both directions.
 *
 *  SDL_GetClipboardText answers an SDL allocation, and an empty string
 *  rather than NULL when there is nothing; the copy handed back is a
 *  plain malloc so that prim.c need know nothing about SDL, and an empty
 *  clipboard is NULL, which is what `nothing there' means to the image.
 */
char *
GFX_clipboard_text(void)
{
    char   *text;
    char   *copy;
    size_t  n;

    if (!window)
        return NULL;
    text = SDL_GetClipboardText();
    if (!text)
        return NULL;
    n = strlen(text);
    if (n == 0) {
        SDL_free(text);
        return NULL;
    }
    copy = (char *) malloc(n + 1);
    if (copy)
        memcpy(copy, text, n + 1);
    SDL_free(text);
    return copy;
}

int
GFX_clipboard_set(const char *text)
{
    if (!window || !text)
        return -1;
    return SDL_SetClipboardText(text) ? 0 : -1;
}
/*
 *  Smalltalk-80 is one bit per pixel and a set bit is ink, so the whole of
 *  the palette is two colours.  1983 had no choice about which two; we do.
 *
 *  Pure #000 on pure #FFF is what the Dorado showed, and on a modern panel
 *  at three times the size it is a glaring white slab -- the same image is
 *  markedly easier to look at against warm paper, for the cost of two
 *  constants.  `classic' is there for anyone who wants the original, and
 *  `dark' inverts the pair, which a one-bit display can do exactly and a
 *  colour one cannot.
 */
static int      open_scale  = 1;
static int      base_scale  = 1;
static int      scale_forced;
static uint32_t pixel_ink   = 0xFF1B1815u;      /*  near-black, faintly warm */
static uint32_t pixel_paper = 0xFFF6F2E9u;      /*  paper rather than snow   */

static void
choose_theme(void)
{
    const char *name = getenv("ST_DISPLAY_THEME");

    if (!name || !name[0] || strcmp(name, "paper") == 0)
        return;                                 /*  the default, set above  */
    if (strcmp(name, "classic") == 0) {
        pixel_ink   = 0xFF000000u;
        pixel_paper = 0xFFFFFFFFu;
    }  else if (strcmp(name, "dark") == 0) {
        pixel_ink   = 0xFFD7D3C8u;
        pixel_paper = 0xFF1B1D22u;
    }  else {
        fprintf(stderr, "st2026: unknown ST_DISPLAY_THEME '%s'; "
                        "known are paper, classic, dark\n", name);
    }
}

/*
 *  How many screen pixels to a display pixel.
 *
 *  The window used to open at the image's own size, which on the machines
 *  anybody now owns is a postage stamp: a 640x480 Smalltalk screen is under
 *  a tenth of a 4K panel, and the 1983 fonts are unreadable at that size.
 *  Resizing it did not help, because LETTERBOX presentation scales by
 *  whatever fraction the window happens to be -- at 1.7x a nearest-neighbour
 *  filter makes some pixels two wide and some three, which is the shimmer
 *  that makes the screen look broken rather than old.
 *
 *  So: an integer scale, chosen to fill about four fifths of the usable
 *  desktop, and INTEGER_SCALE presentation so it stays exact when resized.
 *  Every display pixel is then the same size as every other, which is what
 *  a one-bit screen needs to look deliberate.
 *
 *  What it decides is now narrower than that reads, because fitting arrived
 *  afterwards and answers the same question better.  With fitting on -- the
 *  default -- this picks HOW BIG THE WINDOW OPENS and nothing else: the
 *  desktop then fills that window at 1:1, and a postage stamp was only ever
 *  the complaint that the WINDOW was small.  It is still a magnification
 *  under ST_DISPLAY_FIT=off, where the screen stays 640x480 and something
 *  has to make it fill the window, and under an ST_DISPLAY_SCALE the user
 *  set.  fit_display_to_window says why the automatic one stops there.
 */
/*
 *  The window's size in PHYSICAL pixels, and the display's pixels-per-point.
 *
 *  Everything below counts in pixels, and it used to count in points.
 *  SDL_GetWindowSize answers screen coordinates, and on a desktop with no
 *  scaling set a point IS a pixel -- which is why this was invisible on
 *  Linux for as long as it was, and why the first machine to show it was a
 *  Windows desktop at other than 100%.
 *
 *  There the two diverge, and sizing the Form in points leaves one last hop
 *  to the panel that nobody here controls: a one-bit image resampled by a
 *  fraction.  Every display pixel is then NOT the same size as every other,
 *  which is the single thing choose_presentation below exists to guarantee.
 *  A 50% stipple is the worst thing to hand such a resample and the best at
 *  showing it: the desktop background came out evenly dithered down one side
 *  and washed out down the other.
 *
 *  So: one unit in this file, and it is the panel's.
 */
static void
window_pixels(int *w, int *h)
{
    int ww = 0, wh = 0;

    /*
     *  ASK THE RENDERER, not the window.
     *
     *  The number wanted here is the denominator of the scale: how many
     *  physical pixels the logical presentation is about to be spread over.
     *  Only the renderer knows it.  SDL_GetWindowSizeInPixels answers how
     *  big the window is, and the two are the same on most machines and not
     *  on all of them -- a swapchain can be point-sized under a window that
     *  measures in pixels, and then the Form is grown to a size the surface
     *  cannot hold and MINIFIED back down.
     *
     *  That is not a theory.  Sizing from the window turned the desktop
     *  halftone from a checkerboard resampled up by 1.5 -- alternating
     *  92 and 176 with a drifting amplitude -- into a flat 133 with a
     *  ripple of plus or minus 3: a 50% stipple averaged away, which is
     *  what minification does to it and nothing else does.
     *
     *  SDL_GetRenderOutputSize is the denominator by definition, whatever
     *  the platform thinks a window coordinate is.  Fall back to the window
     *  only before there is a renderer to ask.
     */
    if (renderer)
        SDL_GetRenderOutputSize(renderer, &ww, &wh);
    else if (window)
        SDL_GetWindowSizeInPixels(window, &ww, &wh);
    if (w)
        *w = ww;
    if (h)
        *h = wh;
}

/*  Pixels per point, before there is a window to ask.  1.0 unscaled.  */
static float
display_density(void)
{
    SDL_DisplayID   id = SDL_GetPrimaryDisplay();
    float           d  = id ? SDL_GetDisplayContentScale(id) : 0.0f;

    return d > 0.0f ? d : 1.0f;
}

/*
 *  The largest window ST_DISPLAY_WINDOW may ask for, a side (Bugs08 GUI-7),
 *  and so the largest an ST_DISPLAY_SCALE may make (Bugs09 GUI-6).
 *
 *  Nothing bounded it, so a slipped digit was a 400-megapixel desktop --
 *  20000x20000 is a 50 MB bitmap in the image, a 1.6 GB texture and a
 *  400 MB coverage plane -- and the process was killed for memory during
 *  the open with nothing said, or the machine swapped.  16384 is the
 *  largest texture most renderers make at all.  And `%dx%d' overflowed
 *  in silence: 4294967297x10 opened a 1x10 window.
 */
#define WINDOW_SIDE_MAX     16384

/*
 *  ST_DISPLAY_SCALE is a whole number from 1 to as many as keep the window
 *  within WINDOW_SIDE_MAX a side -- 25 for a 640x480 screen -- and
 *  anything else is said on standard error and the scale chosen as if it
 *  were unset (Bugs09 GUI-6).  It went through atoi and was taken at any
 *  size: 30 for 3 opened a 19,200x14,400 window, 1.1 GB resident under
 *  the dummy driver, past the bound GUI-7 put on ST_DISPLAY_WINDOW;
 *  4000000 overflowed `width * scale' and was killed at the memory cap
 *  with nothing said; and `200k' was 200 and `abc' quietly 1, where
 *  Appendix A says a non-number is named and its default used (DOCS-2).
 */
static int
choose_scale(int width, int height)
{
    const char         *forced = getenv("ST_DISPLAY_SCALE");
    SDL_DisplayID       id;
    SDL_Rect            usable;
    int                 scale = 1;
    int                 most;
    unsigned long long  n;

    most = WINDOW_SIDE_MAX / (width > height ? width : height);
    if (most < 1)
        most = 1;
    switch (ST_env_number("ST_DISPLAY_SCALE", (unsigned long long) most, &n)) {
    case 1:
        if (n >= 1) {
            scale_forced = 1;
            return (int) n;
        }
        /* FALLTHROUGH */
    case -1:
        fprintf(stderr, "st2026: ST_DISPLAY_SCALE=%s is not a whole number "
                        "from 1 to %d, the most that keeps a %dx%d screen's "
                        "window within %d a side; choosing the scale as if "
                        "it were unset\n",
                forced, most, width, height, WINDOW_SIDE_MAX);
        break;
    default:
        break;
    }
    id = SDL_GetPrimaryDisplay();
    if (id != 0 && SDL_GetDisplayUsableBounds(id, &usable)) {
        /*
         *  The bounds come back in points and the scale is counted in
         *  pixels, so convert once here.  This is what keeps the desktop the
         *  same PHYSICAL size on a scaled display instead of shrinking it:
         *  at 150% the answer becomes 3 where it used to be 2, and the extra
         *  factor is spent on exact pixels rather than on a resample.
         *
         *  The ceiling is 8 and was 4.  Four was four points per display
         *  pixel; in pixels it would be two of them on a 200% desktop, which
         *  is the cap becoming twice as tight in the units anyone sees.
         *  Eight restores the reach it had.  The bounds test is what
         *  actually decides -- no ordinary screen goes near either number.
         */
        float   density = display_density();
        int     uw = (int) (usable.w * density);
        int     uh = (int) (usable.h * density);

        while (scale < 8
            && (scale + 1) * width  <= uw * 4 / 5
            && (scale + 1) * height <= uh * 4 / 5)
            ++scale;
    }
    return scale;
}


/*
 *  Integer scaling is the right default and it is not always available.
 *
 *  Integer presentation keeps every display pixel the same size as every
 *  other, which is what a one-bit screen needs to look deliberate rather
 *  than damaged -- a fractional scale with a nearest-neighbour filter makes
 *  some pixels two screen pixels wide and some three, and that shimmer is
 *  most of what reads as "awful".
 *
 *  But it can only use whole multiples, so it depends on getting a window
 *  of roughly the size asked for, and a TILING window manager does not give
 *  one.  Under i3 the request for 1280x960 came back as 956x1557: 640 does
 *  not go into 956 twice, so the scale collapses to 1 and a 640x480 screen
 *  sits in the middle of a tall tile with a border around three quarters of
 *  the area.  That is the right answer to the wrong question.
 *
 *  So the choice is made after seeing the window we actually got.  If whole
 *  multiples would leave most of it empty, fill the tile instead and accept
 *  the uneven pixels -- a screen that fills its window beats a crisp one
 *  adrift in a frame.  ST_DISPLAY_PRESENTATION=integer|letterbox|stretch
 *  overrides, for anyone who would rather have the other trade.
 */
static const char *presentation_note = "integer";

static SDL_RendererLogicalPresentation
choose_presentation(int width, int height)
{
    const char *forced = getenv("ST_DISPLAY_PRESENTATION");
    int         ww = 0, wh = 0;
    int         k;

    if (forced && forced[0]) {
        if (strcmp(forced, "letterbox") == 0) {
            presentation_note = "letterbox (forced)";
            return SDL_LOGICAL_PRESENTATION_LETTERBOX;
        }
        if (strcmp(forced, "stretch") == 0) {
            presentation_note = "stretch (forced)";
            return SDL_LOGICAL_PRESENTATION_STRETCH;
        }
        if (strcmp(forced, "integer") != 0)
            fprintf(stderr, "st2026: unknown ST_DISPLAY_PRESENTATION '%s'; "
                            "known are integer, letterbox, stretch\n", forced);
        presentation_note = "integer (forced)";
        return SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
    }
    window_pixels(&ww, &wh);
    if (ww <= 0 || wh <= 0)
        return SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
    k = ww / width;
    if (wh / height < k)
        k = wh / height;
    if (k < 1)
        k = 1;
    /*
     *  Half the window is the line.  Below it the border dominates what you
     *  see, and filling matters more than the pixel grid.
     */
    if ((double) (k * width) * (k * height) < 0.5 * (double) ww * wh) {
        presentation_note = "letterbox (the window is not a whole multiple)";
        return SDL_LOGICAL_PRESENTATION_LETTERBOX;
    }
    presentation_note = "integer";
    return SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
}

static void forget_warp_rest(void);

/*
 *  Make the window and the image's own idea of the screen agree with the
 *  display Form as it now is.  Called when the Form is replaced or resized,
 *  from whichever side did it.
 */
static void
adopt_display_extent(void)
{
    gfx_form    form;

    if (!window || !renderer || !GFX_form_from_oop(display_form, &form))
        return;
    if (form.width == texture_w && form.height == texture_h)
        return;                         /*  already what we are showing  */
    if (texture)
        SDL_DestroyTexture(texture);
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                SDL_TEXTUREACCESS_STREAMING,
                                form.width, form.height);
    if (!texture) {
        texture_w = texture_h = 0;
        return;
    }
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
    texture_w = form.width;
    texture_h = form.height;
    SDL_SetRenderLogicalPresentation(renderer, form.width, form.height,
                                     choose_presentation(form.width,
                                                         form.height));
    forget_warp_rest();                 /*  Bugs10 SIDE-96  */
    coverage_resize(form.width, form.height);
    if (screen_hook)
        screen_hook(form.width, form.height);
}

/*
 *  Put the geometry in the title bar, when asked.  Called after every fit,
 *  because a resize is exactly when these numbers change.
 */
static void
retitle_if_tracing(void)
{
    char        geom[256];
    char        title[512];
    gfx_form    form;

    if (!window || !ST_env_switch("ST_DISPLAY_TRACE"))
        return;
    if (!GFX_form_from_oop(display_form, &form))
        return;
    GFX_geometry(geom, sizeof geom);
    snprintf(title, sizeof title, "%s -- form %dx%d at %dx, %s -- %s",
             window_title[0] ? window_title : "Smalltalk-2026",
             form.width, form.height, open_scale, presentation_note, geom);
    SDL_SetWindowTitle(window, title);
}

/*
 *  ----------  The screen is the window  ----------
 *
 *  Scaling and letterboxing both answer "how do I show a 640x480 screen in a
 *  window that is not 640x480", and on a tiling window manager neither
 *  answers it well: i3 hands back a 956x1557 tile, 4:3 does not fit a 0.61
 *  aspect at any scale, and better than half the tile stays border however
 *  the fitting is done.  The border is not the problem; the fixed screen is.
 *
 *  So resize the screen.  A Smalltalk display is a Form, a Form is three
 *  fields and a word array, and nothing in the image caches its extent -- the
 *  1983 code asks `Display extent' every time it wants to know.  Give the
 *  Form a bigger bitmap and the desktop simply becomes bigger, which is what
 *  every Smalltalk since has done and what the user asked for.
 *
 *  The Form's IDENTITY is kept.  `Display' is reachable from ScheduledControllers,
 *  from every controller and view, from Cursor, and from the VM state word a
 *  snapshot carries; replacing the object would strand all of them.  Only the
 *  three fields change.
 *
 *  The old pixels are copied in and the new area filled with the desktop
 *  halftone, so the screen is correct the instant it changes -- the image is
 *  never asked to redraw, and never learns that anything happened.  Windows
 *  stay where they were, and the new space is desktop.
 *
 *  Never SMALLER than the image already is in either axis: shrinking would
 *  put scheduled windows off the screen where no mouse can reach them.
 *  ST_DISPLAY_FIT=off keeps the old fixed-screen behaviour.
 */
static int
resize_display(int width, int height)
{
    gfx_form        form;
    st_oop          new_bits = ST_NIL;
    st_oop          old_bits;
    st_held         held;
    SDL_Texture    *fresh;
    uint32_t        raster = (uint32_t) ((width + 15) / 16);
    int             y;

    if (width <= 0 || height <= 0 || !GFX_form_from_oop(display_form, &form))
        return 0;
    if (form.width == width && form.height == height)
        return 1;
#ifdef ST_OM_BB
    /*
     *  A Blue Book object is addressed by a 16-bit length field, so a bitmap
     *  bigger than that cannot exist.  Say so and keep the screen we have.
     */
    if ((uint64_t) raster * (uint64_t) height > 65000u)
        return 0;
#endif
    /*
     *  Everything that can fail is done before anything is changed (Bugs08
     *  GUI-7): the texture and the bitmap first, then the image is told,
     *  and only then are the Form's fields stored.  The image used to be
     *  told first and the bitmap made after it, so a bitmap that could not
     *  be had left the image believing in a screen larger than the Form it
     *  draws on; and a texture that could not be made came after the
     *  fields were stored, leaving the Form grown with nothing to show it.
     *
     *  The image is still told before its screen changes: if it cannot be
     *  told, the screen is not changed.  A letterboxed 640x480 desktop is a
     *  much smaller disappointment than a desktop whose mouse does nothing.
     *  The new bitmap is held across the telling, which allocates and can
     *  collect, and is only garbage when the image refuses.
     */
    fresh = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                              SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!fresh)
        return 0;
    ST_hold_enter(&held);
    ST_hold(&held, &new_bits);
    old_bits = OM_fetch_pointer(ST_FORM_BITS, display_form);
    new_bits = OM_instantiate_words(OM_fetch_class(old_bits),
                                    raster * (uint32_t) height);
    /*
     *  Re-read the form after the telling: allocating may have collected,
     *  and gfx_form holds a raw pointer into the old bitmap rather than an
     *  oop.
     */
    if (!OM_is_present(new_bits)
     || !screen_hook || !screen_hook(width, height)
     || !GFX_form_from_oop(display_form, &form)) {
        ST_hold_leave(&held);
        SDL_DestroyTexture(fresh);
        return 0;
    }
    {
        uint16_t   *dst  = OM_word_base(new_bits);
        uint32_t    keep = raster < (uint32_t) form.raster
                         ? raster : (uint32_t) form.raster;

        for (y = 0; y < height; ++y) {
            uint16_t   *row = dst + (size_t) y * raster;
            uint32_t    x;

            /*
             *  Form gray, in ITS phase.
             *
             *  Form class>>initializeMasks fills the odd rows of a 16x16
             *  mask with 21845 and the even ones with 43690, so row 0 is
             *  0x5555; and BitBlt indexes a halftone by the DESTINATION
             *  row, so Display row 0 takes halftone row 0.  Painting this
             *  the other way round is 50% grey either way and looks right
             *  on its own -- but every window erase fills with Form gray,
             *  so the rectangle a window used to occupy came back in the
             *  opposite phase and stood out as a patch of different
             *  texture.  Half the pixels differed and the ink COUNT was
             *  identical, which is why it read as debris rather than as a
             *  seam.
             */
            for (x = 0; x < raster; ++x)
                row[x] = (y & 1) ? 0xAAAAu : 0x5555u;
            if (y < form.height)
                memcpy(row, form.bits + (size_t) y * form.raster,
                       (size_t) keep * sizeof *row);
        }
    }
    OM_store_pointer(ST_FORM_BITS,   display_form, new_bits);
    OM_store_pointer(ST_FORM_WIDTH,  display_form, OM_int_oop((st_int) width));
    OM_store_pointer(ST_FORM_HEIGHT, display_form, OM_int_oop((st_int) height));
    ST_hold_leave(&held);

    if (texture)
        SDL_DestroyTexture(texture);
    texture = fresh;
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
    texture_w = width;
    texture_h = height;
    SDL_SetRenderLogicalPresentation(renderer, width, height,
                                     choose_presentation(width, height));
    forget_warp_rest();                 /*  Bugs10 SIDE-96  */
    coverage_resize(width, height);
    GFX_damage_all();
    return 1;
}

/*
 *  Choose the screen the window can hold.  The desktop fills the window, and
 *  the magnification is 1 unless somebody asked for one.
 */
static void
fit_display_to_window(void)
{
    const char *how = getenv("ST_DISPLAY_FIT");
    gfx_form    form;
    int         ww = 0, wh = 0;
    int         scale;

    if (how && (strcmp(how, "off") == 0 || strcmp(how, "0") == 0))
        return;
    if (!window || !renderer || !GFX_form_from_oop(display_form, &form))
        return;
    window_pixels(&ww, &wh);
    if (ww <= 0 || wh <= 0)
        return;
    /*
     *  ONE SCALE, AND IT DOES NOT DEPEND ON HOW THE WINDOW GOT HERE.
     *
     *  This used to hold the opening scale for as long as the window could
     *  still show the image's own screen at it, and drop a step when it
     *  could not:
     *
     *      for (scale = base_scale; scale > 1; --scale)
     *          if (ww / scale >= form.width && wh / scale >= form.height)
     *              break;
     *
     *  Two things are wrong with that, and together they made the size of
     *  everything on the screen a coin toss at startup.
     *
     *  The first is that the test is against the FORM, and the form only
     *  ever grows -- so the scale only ever falls, and can never climb back.
     *  One window size therefore has two answers: 2x if it opened there, 1x
     *  if it ever passed through a size that would not hold the screen
     *  doubled.  The scale was a function of the window's history and not of
     *  the window, which is why resizing once fixed it and fixed it for good.
     *
     *  The second is that the threshold lands in the middle of the sizes a
     *  tile actually takes.  base_scale is 2 on a 3840x1600 desktop, so 2x
     *  survived exactly when the tile was at least 1280 wide: i3's
     *  two-column tile is 1916 and kept it, its three-column tile is 1276 --
     *  638 a side, two pixels under the image's 640 -- and lost it.  Same
     *  machine, same image, same binary, and every window and every glyph
     *  twice the size it was the run before, decided by what else happened
     *  to be on the workspace.
     *
     *  So: 1:1, which is what "the screen is the window" says it should be.
     *  A bigger window is MORE DESKTOP, not the same desktop under a
     *  magnifier -- the Form is grown to fill the window a few lines below,
     *  and dividing here only undoes that.  The automatic scale still sizes
     *  the window at open, which is the job it is actually good at.
     *
     *  A scale the user ASKED for is still theirs, because they said what
     *  they wanted: ST_DISPLAY_SCALE=2 doubles as before, and
     *  ST_DISPLAY_FIT=off keeps the fixed 640x480 screen magnified to fill
     *  the window, which is where an automatic scale still means something.
     */
    scale = scale_forced ? base_scale : 1;
    open_scale = scale;
    {
        int lw = ww / scale;
        int lh = wh / scale;

        if (lw < form.width)
            lw = form.width;
        if (lh < form.height)
            lh = form.height;
        resize_display(lw, lh);
    }
    retitle_if_tracing();
}

/*
 *  ST_DISPLAY_WINDOW's WxH, each side from 1 to WINDOW_SIDE_MAX, with
 *  nothing before, between or after.  Answers 1 and the two sides, or 0.
 */
static int
parse_window_size(const char *text, int *w, int *h)
{
    const char *p = text;
    long        side[2];
    int         i;

    for (i = 0; i < 2; ++i) {
        char   *end;

        if (*p < '0' || *p > '9')
            return 0;
        errno = 0;
        side[i] = strtol(p, &end, 10);
        if (errno != 0 || side[i] < 1 || side[i] > WINDOW_SIDE_MAX)
            return 0;
        p = end;
        if (i == 0 && *p++ != 'x')
            return 0;
    }
    if (*p != '\0')
        return 0;
    *w = (int) side[0];
    *h = (int) side[1];
    return 1;
}

int
GFX_open(const char *title, int width, int height, char *errbuf, size_t errlen)
{
    int scale;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (errbuf)
            snprintf(errbuf, errlen, "SDL_Init: %s", SDL_GetError());
        return -1;
    }
    choose_theme();
    scale = choose_scale(width, height);
    {
        /*
         *  ST_DISPLAY_WINDOW=WxH opens at an explicit size.  A tiling window
         *  manager ignores what we ask for and hands back its tile, so this
         *  is how that case is reproduced anywhere else -- and how anyone who
         *  wants a particular desktop size can just say so.
         */
        const char *want    = getenv("ST_DISPLAY_WINDOW");
        float       density = display_density();
        int         ww = 0, wh = 0;

        if (!(want && parse_window_size(want, &ww, &wh))) {
            ww = width  * scale;
            wh = height * scale;
            /*  Said, as an unknown ST_DISPLAY_THEME is.  */
            if (want)
                fprintf(stderr, "st2026: ST_DISPLAY_WINDOW '%s' is not a "
                                "size from 1x1 to %dx%d; opening at %dx%d\n",
                        want, WINDOW_SIDE_MAX, WINDOW_SIDE_MAX, ww, wh);
        }
        /*
         *  SDL_CreateWindow takes points; the numbers above are pixels, as
         *  everything in this file now is.  Divide once, here, and let
         *  SDL_GetWindowSizeInPixels answer for everything after.
         *  ST_DISPLAY_WINDOW is pixels too, for the same reason.
         *
         *  HIGH_PIXEL_DENSITY is what makes the drawable the panel's own
         *  size rather than a point-sized one the compositor stretches.
         *  Without it there is nothing this code can do about the last hop,
         *  because the last hop is not ours.
         */
        ww = (int) (ww / density);
        wh = (int) (wh / density);
        if (ww < 1) ww = 1;
        if (wh < 1) wh = 1;
        snprintf(window_title, sizeof window_title, "%s",
                 title ? title : "Smalltalk-2026");
        window = SDL_CreateWindow(title, ww, wh,
                                  SDL_WINDOW_RESIZABLE
                                      | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    }
    if (!window) {
        if (errbuf)
            snprintf(errbuf, errlen, "SDL_CreateWindow: %s", SDL_GetError());
        return -1;
    }
    renderer = SDL_CreateRenderer(window, NULL);
    if (!renderer) {
        if (errbuf)
            snprintf(errbuf, errlen, "SDL_CreateRenderer: %s", SDL_GetError());
        return -1;
    }
    SDL_SetRenderLogicalPresentation(renderer, width, height,
                                     choose_presentation(width, height));

    /*
     *  Streaming access is the documented fast path for pixels that change
     *  every frame, which is exactly what a Smalltalk display is.
     *  SDL_UpdateTexture is explicitly described as slow for this use.
     */
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!texture) {
        if (errbuf)
            snprintf(errbuf, errlen, "SDL_CreateTexture: %s", SDL_GetError());
        return -1;
    }
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
    texture_w = width;
    texture_h = height;
    open_scale = scale;
    base_scale = scale;
    {
        gfx_form    form;

        if (GFX_form_from_oop(display_form, &form))
            coverage_resize(form.width, form.height);
    }
    /*
     *  The window manager has now told us what we actually got, which is the
     *  first moment the right screen size is knowable.
     */
    fit_display_to_window();
    retitle_if_tracing();
    GFX_damage_all();
    /*
     *  Characters are taken from the window system's text, which knows the
     *  layout; see the comment above GFX_key_event.  SDL 3 starts text
     *  input only when asked.  Refused, the keys go as they always did and
     *  the image decodes them for a US keyboard, which is worth a line.
     */
    text_input = SDL_StartTextInput(window) ? 1 : 0;
    if (!text_input)
        fprintf(stderr, "st2026: the window system has no text input for this"
                        " window (%s); keys are decoded for a US layout\n",
                SDL_GetError());
    return 0;
}

/*
 *  Forget every awaited warp's echo: SDL threw them away, or they are not
 *  coming (Bugs10 SIDE-79 and SIDE-82; every warp's since SIDE-87; the
 *  note above WARP_ECHOES_AWAITED).  And where the newest warp left the
 *  pointer, which says nothing once the window is closed or gone from the
 *  screen (Bugs10 SIDE-96).
 */
static void
forget_warp_echoes(void)
{
    input_enter();
    forget_warp_echoes_locked(warp_echoes_count - 1);
    forget_warp_rest_locked();
    input_leave();
}

/*
 *  Forget where the newest warp left the pointer, on the thread that
 *  pumps, outside input_lock: the pointer has left the window or come into
 *  it, or the window has moved under it, or a pixel of the window no
 *  longer shows the same place on the display (Bugs10 SIDE-96; the note
 *  above WARP_ECHOES_AWAITED).
 */
static void
forget_warp_rest(void)
{
    input_enter();
    forget_warp_rest_locked();
    input_leave();
}

void
GFX_close(void)
{
    free(coverage);
    coverage = NULL;
    coverage_w = coverage_h = 0;
    if (sdl_cursor)
        SDL_DestroyCursor(sdl_cursor);
    sdl_cursor = NULL;
    if (texture)
        SDL_DestroyTexture(texture);
    if (renderer)
        SDL_DestroyRenderer(renderer);
    if (window)
        SDL_DestroyWindow(window);
    texture  = NULL;
    renderer = NULL;
    window   = NULL;
    SDL_Quit();
    /*
     *  SDL_Quit threw away whatever was queued, the warps' echoes with
     *  it, so they are forgotten: left outstanding, the last one snapped the
     *  first motion within a pixel of the warp in a window opened after, or
     *  dropped it if a scripted move had come between (Bugs10 SIDE-79; the
     *  note above WARP_ECHOES_AWAITED).
     */
    forget_warp_echoes();
}

int
GFX_scale(void)
{
    return open_scale;
}

const char *
GFX_presentation(void)
{
    return presentation_note;
}

void
GFX_window_size(int *width, int *height)
{
    /*  Pixels, so the startup line reports the unit the scale is in.  */
    window_pixels(width, height);
}

/*
 *  Every number the scale arithmetic depends on, in one line.
 *
 *  Three quantities that are equal on an unscaled desktop and need not be
 *  anywhere else -- the window as the window manager counts it, the window
 *  in physical pixels, and the surface the renderer will actually present
 *  onto.  When the halftone comes out wrong it is because two of these
 *  disagree and the code believed the wrong one, so the fastest way to a
 *  diagnosis is to print all three and stop guessing which.
 */
void
GFX_geometry(char *out, size_t len)
{
    int     pw = 0, ph = 0;         /*  window, as SDL counts windows  */
    int     xw = 0, xh = 0;         /*  window, in physical pixels     */
    int     rw = 0, rh = 0;         /*  what the renderer draws onto   */
    float   density = 0.0f;

    if (!out || !len)
        return;
    if (!window) {
        snprintf(out, len, "no window");
        return;
    }
    SDL_GetWindowSize(window, &pw, &ph);
    SDL_GetWindowSizeInPixels(window, &xw, &xh);
    if (renderer)
        SDL_GetRenderOutputSize(renderer, &rw, &rh);
    density = SDL_GetWindowPixelDensity(window);
    snprintf(out, len,
             "window %dx%d, in pixels %dx%d, render target %dx%d, "
             "density %.2f, display scale %.2f",
             pw, ph, xw, xh, rw, rh, (double) density,
             (double) display_density());
}

/*
 *  ----------  The pointer  ----------
 *
 *  A Smalltalk Cursor is a 16 by 16 Form whose `offset' is the hot spot,
 *  negated -- Cursor origin offsets by 0@0 and points at its own top left,
 *  Cursor corner offsets by -15@-15 and points at its bottom right.  SDL
 *  wants two MSB-first bit planes, so the Form's words go across unchanged
 *  and the mask is the shape itself: ink where a bit is set, transparent
 *  everywhere else, which is exactly what a one-plane cursor meant in 1983.
 *
 *  And SDL is told the hot spot is the top left, 0,0, whatever the offset
 *  (Bugs08 GUI-4).  The 1983 display drew the cursor with its TOP LEFT at
 *  the mouse coordinates, and the image is written for that machine:
 *  Sensor cursorPoint is `mousePoint - CurrentCursor offset', the top left
 *  plus the hot spot, and currentCursor: moves the mouse by the difference
 *  of two offsets so that the hot spot stays where it was when the shape
 *  changes.  The hot spot was handed to SDL as well, which draws the
 *  shape with its hot-spot pixel AT the position it reports -- and that
 *  position is what primitive 90 answers as mousePoint, to which the image
 *  added the hot spot again.  Two corrections stacked: the corner cursor's
 *  tip was at P and the image acted at P + 14@14, so a framed window's
 *  corner landed fourteen pixels past the tip, a cross-hair picked a point
 *  seven pixels off; and the warp that kept 1983's hot spot still moved
 *  the visible pointer by the difference at every change of shape.  With
 *  0,0 SDL's position is the shape's top left, as the image assumes, and
 *  the tip it draws is the point the image acts at.  Nothing in the image
 *  changes, nor anything a -inject script sends.
 *
 *  Only ever called with a window open, so it is only ever called from the
 *  thread that pumps SDL.  A headless run -- which is every test -- reaches
 *  the stub above and touches nothing.
 */
/*
 *  The window system's pointer follows the image's, so the two never
 *  disagree about where it is.  SDL reports the warp back as a motion event;
 *  GFX_warp_pointer has already recorded the same position, so
 *  handle_mouse_motion sees no change and queues nothing twice.
 */
void
GFX_inject_expose(void)
{
    SDL_Event   e;

    if (!window)
        return;
    SDL_zero(e);
    e.type = SDL_EVENT_WINDOW_EXPOSED;
    e.window.windowID = SDL_GetWindowID(window);
    SDL_PushEvent(&e);
}

/*
 *  The position the image last warped to, while its echo is outstanding.
 *
 *  SDL_WarpMouseInWindow does not move the pointer silently: it posts a
 *  motion event, and that event arrives back here through
 *  SDL_ConvertEventToRenderCoordinates.  Display to window and back is the
 *  identity only while the scale is 1 -- letterboxed at a fractional scale
 *  a warp to 140,148 came back as 139,147 -- so the echo overwrote the
 *  position the image had just chosen, and queued a motion word nobody
 *  asked for.  The note on GFX_inject_expose says this cannot happen
 *  because the warp recorded the same position first; that holds only at
 *  scale 1.
 *
 *  Sensor cursorPoint: is how the image puts the pointer on a grid point,
 *  or on the hot spot of a cursor it is about to show -- Cursor>>show goes
 *  through it whenever the new shape's offset differs, which is every time
 *  a BinaryChoice switch swaps thumbs up for thumbs down.  Landing a pixel
 *  away from the asked-for point each time is a drift the image cannot see
 *  and cannot correct.
 *
 *  So a warp's own echo is answered with the position that was asked for.
 *  Only a motion that lands within a pixel of the target: anything further
 *  away is the user's own hand and is reported as it arrived.  This was the
 *  first motion after the last warp; it is the newest warp's echo, now, an
 *  older warp's being dropped, with the hand's motions coming between and
 *  ending no wait, and each wait ending with the first pump after its
 *  warp (Bugs10 SIDE-87 and SIDE-88; the note above WARP_ECHOES_AWAITED).
 *  An echo a scripted move has overtaken is not answered at all
 *  (warp_echo_superseded, above).  The place is the one the warp stored,
 *  on the display, and the echo will arrive clamped to it too; it is kept
 *  in warp_echoes_awaited, under input_lock, and noted in the hold that
 *  stores the place (Bugs10 SIDE-76; the note on GFX_warp_pointer).
 *  `Within a pixel' is less than a pixel of the window, on each axis, from
 *  the place SDL was given, which X11 cuts down to a whole pixel of the
 *  window and so, below a scale of 1, to more than a pixel of the display
 *  (Bugs10 SIDE-95; the note above WARP_ECHOES_AWAITED).
 */

/*
 *  Whether a warp is echoed: only with a window to warp the pointer in,
 *  and not while SDL has it minimized, when SDL_WarpMouseInWindow neither
 *  warps nor posts anything, on every driver (Bugs10 SIDE-82; the note
 *  above WARP_ECHOES_AWAITED).  Read on the thread that warps, which is the
 *  thread that pumps whenever there is a window.
 */
static int
warp_echoes(void)
{
    return window && renderer
        && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
}

/*
 *  The window's half of a warp, for a place the VM's idea of the pointer
 *  has been moved to already, on the display, under input_lock, with the
 *  echo noted in the same hold -- a warp, a move by a difference or onto a
 *  grid, worked out and stored in one hold (Bugs10 SIDE-74 and SIDE-76;
 *  the notes on GFX_move_pointer_by and GFX_warp_pointer).  The echo was
 *  noted here, in a second hold, and a move made by another thread between
 *  the two had its mark of an earlier echo as superseded cleared, and the
 *  echo of this warp answered over it.
 *
 *  The place SDL is given, in the window's pixels, is kept with the echo
 *  awaited, in a second hold before the warp is made, and the echo is told
 *  by it (Bugs10 SIDE-95; the note above WARP_ECHOES_AWAITED).  Working it
 *  out takes SDL, which is not called inside input_lock; the hold that
 *  noted the echo is not left open for it, as the paragraph above says
 *  why, and the warp is found again by its number.  Nothing reads the
 *  place between the two holds: the pump and the script's moves run on
 *  this thread, and a move made on another learns no places to compare.
 */
static void
in_window_pixels(float *x, float *y)
{
    float   density = SDL_GetWindowPixelDensity(window);

    if (density > 0.0f) {
        *x *= density;
        *y *= density;
    }
}

static void
place_warp_echo_locked(unsigned long seq, float wx, float wy)
{
    int k;

    if (warp_rest.seq == seq) {
        warp_rest.wx     = wx;
        warp_rest.wy     = wy;
        warp_rest.placed = 1;
    }
    for (k = warp_echoes_count - 1; k >= 0; --k)
        if (warp_echoes_awaited[k].seq == seq) {
            warp_echoes_awaited[k].wx     = wx;
            warp_echoes_awaited[k].wy     = wy;
            warp_echoes_awaited[k].placed = 1;
            return;
        }
}

static void
warp_window(int x, int y, unsigned long seq)
{
    if (window && renderer) {
        float   wx = 0.0f, wy = 0.0f;
        float   px, py;

        SDL_RenderCoordinatesToWindow(renderer, (float) x, (float) y,
                                      &wx, &wy);
        px = wx;
        py = wy;
        in_window_pixels(&px, &py);
        input_enter();
        place_warp_echo_locked(seq, px, py);
        input_leave();
        SDL_WarpMouseInWindow(window, wx, wy);
    }
}

/*
 *  Where an event from the window system is, in the window's pixels: its
 *  place as SDL gave it, before SDL_ConvertEventToRenderCoordinates, times
 *  the window's pixel density (Bugs10 SIDE-95; the note above
 *  WARP_ECHOES_AWAITED).  An event that names no window of ours is left
 *  alone by that conversion, and its place is the display's already -- as
 *  test_desktop's are -- so it is worked forward to the window as a warp's
 *  is.  A motion event or a button event, before its conversion.
 */
static void
event_window_place(const SDL_Event *e, float *px, float *py)
{
    int             motion = e->type == SDL_EVENT_MOUSE_MOTION;
    SDL_WindowID    id = motion ? e->motion.windowID : e->button.windowID;
    float           x  = motion ? e->motion.x : e->button.x;
    float           y  = motion ? e->motion.y : e->button.y;

    if (SDL_GetWindowFromID(id) != window)
        SDL_RenderCoordinatesToWindow(renderer, x, y, &x, &y);
    in_window_pixels(&x, &y);
    *px = x;
    *py = y;
}

/*
 *  Throw away the motion events SDL holds, for a scripted move that is
 *  about to outrank them (Bugs10 SIDE-68; the note above GFX_inject_mouse):
 *  the echoes in the queue of warps the image has made, and any motion the
 *  window system has delivered and the pump not yet read -- all of it
 *  older than the move, and so of no account.  Not every echo is in the
 *  queue yet (Bugs10 SIDE-89).  SDL posts the echo as it warps under the
 *  dummy driver, Windows, Wayland and macOS, but under X11 it comes from
 *  the X server and SDL reads it in at the next pump, which follows the
 *  move; the move supersedes such an echo instead (the note above
 *  WARP_ECHOES_AWAITED).  This said that every echo was in the queue by
 *  now, which holds only where SDL posts it.  (A Wayland compositor's
 *  motion after a warp is no echo SDL waits on: SDL posts its own as it
 *  warps, and the compositor's comes when it comes.)  A button event
 *  carries its own place and is a different type, which this leaves where
 *  it is.  Called between slices, on the thread that pumps.
 *
 *  And what the window system has delivered is read in first (Bugs10
 *  SIDE-94).  SDL's queue was all this threw away, and it holds only what
 *  SDL has read in, at the last pump: a motion the window system delivered
 *  since -- the hand's, in the X connection's socket or Xlib's queue, a
 *  Wayland socket, Windows' message queue or Cocoa's -- was read in at the
 *  pump after the move and put the pointer back where the hand had been,
 *  over the move.  On a real X server (Xwayland under a headless sway), a
 *  motion another client's XWarpPointer caused was not in SDL's queue,
 *  SDL_FlushEvent left it, and the next SDL_PumpEvents brought it in; with
 *  an SDL_PumpEvents before the flush it was thrown away with the rest.
 *  So the window system's queue is read into SDL's before the motion is
 *  thrown away, which SDL does only on its main thread, the one that
 *  pumps and runs -inject's script.  Under X11 that reads in the echo of
 *  every warp made before the move as well, since SDL's warp ends with an
 *  XSync that the X server answers after it has sent the echo, so the move
 *  throws those away and forgets them, where it superseded them.  Window
 *  and button events read in with them stay in the queue, in their order,
 *  for the pump.  What is left is a motion the window system has not
 *  delivered when the move is made -- in the X server, the compositor or
 *  the kernel -- which comes after the move and is the hand's newest
 *  place, as any motion the hand makes after a move is; nothing short of
 *  the window system's own order can put a script's move, which the window
 *  system never sees, after a hand's that is still on its way.
 *
 *  It answers how many places it kept, in xs and ys, of the motion it
 *  threw away -- the newest max of them, each in the window's pixels, as
 *  an echo is told (Bugs10 SIDE-95); they were on the display, as the pump
 *  would have put them -- so that a move which threw a warp's echo away
 *  forgets the echo instead of leaving it outstanding (Bugs10 SIDE-79 and
 *  SIDE-87; the note above WARP_ECHOES_AWAITED).  SDL converts an event's
 *  place only on its main thread, so on any other -- nothing moves the
 *  pointer from one, but test_desktop -- the motion is thrown away
 *  unread and no place is kept.  With each place, in at, it says where
 *  its motion stood among the motion in the queue, from 0 at the front,
 *  so that a motion that was there before the warp is not taken for its
 *  echo (Bugs10 SIDE-81; the note above WARP_ECHOES_AWAITED).  And in
 *  thrown it says how many it threw away, kept or not, so that a move
 *  knows whether motion it did not keep stood after the newest warp
 *  (Bugs10 SIDE-96).
 */
static int
drop_queued_motion(float *xs, float *ys, int *at, int max, int *thrown)
{
    SDL_Event   events[16];
    int         n;
    int         i;
    int         kept = 0;
    int         stood = 0;

    *thrown = 0;
    if (!window)
        return 0;
    if (SDL_IsMainThread())
        SDL_PumpEvents();               /*  Bugs10 SIDE-94, above  */
    if (!renderer || !SDL_IsMainThread() || max <= 0) {
        *thrown = motion_queued();
        SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
        return 0;
    }
    while ((n = SDL_PeepEvents(events, 16, SDL_GETEVENT,
                               SDL_EVENT_MOUSE_MOTION,
                               SDL_EVENT_MOUSE_MOTION)) > 0) {
        for (i = 0; i < n; ++i, ++stood) {
            float   x, y;

            event_window_place(&events[i], &x, &y);
            xs[kept % max] = x;
            ys[kept % max] = y;
            at[kept % max] = stood;
            ++kept;
        }
    }
    *thrown = kept;
    return kept < max ? kept : max;
}

/*
 *  How many motion events SDL holds, for a warp about to be made: none of
 *  them is its echo (Bugs10 SIDE-81; the note above WARP_ECHOES_AWAITED).
 *  Counted before the warp's hold of input_lock, since SDL takes its own
 *  lock to count them; a motion put in the queue between is counted as
 *  behind the warp, where it may be taken for the echo, as every motion
 *  was before.
 */
static int
motion_queued(void)
{
    int n;

    if (!window)
        return 0;
    n = SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT,
                       SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION);
    return n > 0 ? n : 0;
}

/*  Where SDL is told a cursor's hot spot is: its top left, always.  */
#define CURSOR_HOT_X   0
#define CURSOR_HOT_Y   0

void
GFX_set_cursor(st_oop form)
{
    gfx_form    shape;
    Uint8       plane[32];
    SDL_Cursor *made;
    st_oop      offset;
    int         hot_x = 0, hot_y = 0;
    int         y;

    if (!window || !GFX_form_from_oop(form, &shape))
        return;
    if (shape.width != 16 || shape.height != 16 || shape.raster != 1)
        return;                         /*  not a cursor we can hand over  */

    offset = OM_fetch_pointer(ST_FORM_OFFSET, form);
    if (OM_is_present(offset) && OM_pointer_bit(offset)
     && OM_fetch_word_length(offset) >= 2) {
        st_oop  x = OM_fetch_pointer(0, offset);
        st_oop  y_oop = OM_fetch_pointer(1, offset);

        if (OM_is_int(x))
            hot_x = -(int) OM_int_value(x);
        if (OM_is_int(y_oop))
            hot_y = -(int) OM_int_value(y_oop);
    }
    if (hot_x < 0)  hot_x = 0;
    if (hot_y < 0)  hot_y = 0;
    if (hot_x > 15) hot_x = 15;
    if (hot_y > 15) hot_y = 15;
    /*  hot_x and hot_y are kept, to tell one shape from another and for the
     *  trace; SDL is given the top left (see above).  */

    /*  The same shape twice running is the common case: Cursor normal show
     *  goes past here after every menu.  Rebuilding it would be a syscall
     *  and a flicker for nothing.  */
    if (hot_x == cursor_hot_x && hot_y == cursor_hot_y
     && memcmp(cursor_bits, shape.bits, sizeof cursor_bits) == 0)
        return;

    for (y = 0; y < 16; ++y) {
        uint16_t    row = shape.bits[y];

        plane[y * 2]     = (Uint8) (row >> 8);
        plane[y * 2 + 1] = (Uint8) (row & 0xFF);
    }
    made = SDL_CreateCursor(plane, plane, 16, 16, CURSOR_HOT_X, CURSOR_HOT_Y);
    if (!made)
        return;
    SDL_SetCursor(made);
    if (sdl_cursor)
        SDL_DestroyCursor(sdl_cursor);
    sdl_cursor = made;
    if (ST_env_switch("ST_DISPLAY_TRACE"))
        fprintf(stderr, "st2026: cursor shape changed, offset %d@%d,"
                " SDL hot spot %d,%d\n",
                -hot_x, -hot_y, CURSOR_HOT_X, CURSOR_HOT_Y);
    memcpy(cursor_bits, shape.bits, sizeof cursor_bits);
    cursor_hot_x = hot_x;
    cursor_hot_y = hot_y;
}

/*
 *  ----------  The antialiased shadow  ----------
 *
 *  The Smalltalk display is one bit a pixel and must stay that way: BitBlt
 *  is the Blue Book's, byte for byte against the Xerox traces, and every
 *  rule the image draws with -- over, under, reverse, the gray halftones --
 *  is defined on single bits.  Giving Form a depth would be a different
 *  system.  So the smooth text is not IN the image and the image cannot see
 *  it: this is a second plane, ink coverage from 0 to 255, that the window
 *  is painted from where it has anything to say.
 *
 *  It is filled by recognising text.  A blit whose source is exactly the
 *  strike -- ST_FONT_STRIKE_WIDTH by ST_FONT_HEIGHT, which nothing else in
 *  the system is -- is a character being drawn, and the source x says which
 *  one, because that is precisely what the xTable means.  So the same glyph
 *  is stamped from ST_FONT_COVERAGE at the same advance, and the two agree
 *  by construction: the image lays out from the one-bit strike, and the
 *  screen shows the eight-bit one.
 *
 *  Anything else that lands on the display DROPS the coverage under it.
 *  That is the conservative half and it is what keeps this honest -- scroll
 *  a pane, clear a window, invert a selection, and the shadow gives up and
 *  the one-bit pixels show through.  Text comes back smooth the moment it is
 *  drawn again.  The alternative, trying to model what every rule does to
 *  coverage, is how you end up with a second graphics system that disagrees
 *  with the first.
 */
/*
 *  The coverage plane beside a screenshot, so what the window would have
 *  shown can be looked at without a window.  Same discipline as the .pbm.
 *
 *  Named by putting .cov in place of a trailing .pbm, or after the whole
 *  name when it has none, so it is never the screenshot's own name.  It
 *  was: the .cov went in only for a name ending in exactly .pbm, and any
 *  other -- shot.PBM, shot.pnm, shot -- was used as it stood, so the raw
 *  plane truncated the bitmap just written and `wrote shot.PBM' was
 *  printed over 307,200 bytes with no header; and the name was copied
 *  into 512 bytes, so a longer one sent the plane to a name cut short
 *  (Bugs09 GUI-4).
 */
int
GFX_write_coverage(const char *shot_path)
{
    char   *path;
    FILE   *f;
    size_t  n;
    size_t  want;
    int     werr = 0;

    if (!shot_path || !coverage)
        return 0;
    n = strlen(shot_path);
    path = (char *) malloc(n + 5);
    if (!path) {
        fprintf(stderr, "st2026: no memory to name the coverage plane "
                        "beside %s; not written\n", shot_path);
        return -1;
    }
    memcpy(path, shot_path, n + 1);
    if (n > 4 && strcmp(path + n - 4, ".pbm") == 0)
        n -= 4;
    memcpy(path + n, ".cov", 5);
    /*
     *  Every failure here is said and answered, as the screenshot's are.
     *  The open's failure returned without a word, and the fwrite and
     *  fclose went unchecked, so a full disk left a short plane beside a
     *  bitmap and the run said nothing of it (Bugs10 GUI-12).
     */
    errno = 0;
    f = ST_fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "st2026: cannot write the coverage plane %s%s%s\n",
                path, errno ? ": " : "", errno ? strerror(errno) : "");
        free(path);
        return -1;
    }
    want = (size_t) coverage_w * (size_t) coverage_h;
    errno = 0;
    if (fwrite(coverage, 1, want, f) != want || fflush(f) != 0 || ferror(f))
        werr = errno ? errno : EIO;
    if (fclose(f) != 0 && !werr)
        werr = errno ? errno : EIO;
    if (werr)
        fprintf(stderr, "st2026: cannot write the coverage plane %s: %s\n",
                path, strerror(werr));
    free(path);
    return werr ? -1 : 0;
}

/*
 *  Whether a halftone is solid black, every bit of it ink -- `Form black',
 *  the mask a character is drawn with when it is drawn as itself.  A Form
 *  with no bits is not (Bugs10 GUI-3).
 */
static int
halftone_is_black(const gfx_form *h)
{
    uint32_t    i;
    uint32_t    n;

    if (!h->bits || h->width <= 0 || h->height <= 0 || h->raster <= 0)
        return 0;
    n = (uint32_t) h->raster * (uint32_t) h->height;
    if (n > h->words)
        n = h->words;
    if (n == 0)
        return 0;
    for (i = 0; i < n; ++i) {
        if (h->bits[i] != 0xFFFFu)
            return 0;
    }
    return 1;
}

void
GFX_note_blit(const gfx_blit *b)
{
    int x, y;

    if (!coverage || b->damage_w <= 0 || b->damage_h <= 0)
        return;
    if (b->damage_x < 0 || b->damage_y < 0
     || b->damage_x + b->damage_w > coverage_w
     || b->damage_y + b->damage_h > coverage_h)
        return;

    /*
     *  A blit from the font strike is a character the plane can draw only
     *  when it is black ink put down over what was there: rule 3, `Form
     *  over', with no halftone or an all-black one.  The plane holds black
     *  glyph coverage and present() shows it in place of the Form wherever
     *  it is non-zero, so any other blit from the strike -- `Form reverse',
     *  1983's idiom for drawing something to be taken off by drawing it
     *  again; `Form erase', white text on black; `Form under'; a grey mask
     *  -- left the window showing a black glyph the Form does not hold:
     *  text drawn twice with reverse stayed on the window over a blank
     *  Form, white glyphs cut into a black box were painted back in ink,
     *  and grey text was shown solid (Bugs10 GUI-3).  Those are what the
     *  comment above calls anything else: the coverage under them is
     *  dropped and the Form shows through.
     */
    if (b->has_source
     && b->source.width == ST_FONT_STRIKE_WIDTH
     && b->source.height == ST_FONT_HEIGHT
     && b->rule == 3
     && (!b->has_halftone || halftone_is_black(&b->halftone))) {
        /*
         *  A character.  The clipped rectangle may be a part of it, so the
         *  source corner is taken from how far the destination moved rather
         *  than from the blit's own source fields, which the copy advanced.
         */
        int sx = b->source_x + (b->damage_x - b->dest_x);
        int sy = b->source_y + (b->damage_y - b->dest_y);

        for (y = 0; y < b->damage_h; ++y) {
            int         gy = sy + y;
            uint8_t    *row = coverage + (size_t) (b->damage_y + y)
                                       * coverage_w + b->damage_x;

            if (gy < 0 || gy >= ST_FONT_HEIGHT) {
                memset(row, 0, (size_t) b->damage_w);
                continue;
            }
            for (x = 0; x < b->damage_w; ++x) {
                int gx = sx + x;

                row[x] = (gx >= 0 && gx < ST_FONT_STRIKE_WIDTH)
                             ? ST_FONT_COVERAGE[gy][gx] : 0;
            }
        }
        return;
    }
    for (y = 0; y < b->damage_h; ++y)
        memset(coverage + (size_t) (b->damage_y + y) * coverage_w
                        + b->damage_x, 0, (size_t) b->damage_w);
}

/*
 *  Ink over paper at the given coverage, per channel.  The palette is the
 *  theme's, so this stays right in dark mode, where "more coverage" is a
 *  lighter pixel and the arithmetic must not assume otherwise.
 */
static uint32_t
blend_ink(unsigned c)
{
    uint32_t    out = 0xFF000000u;
    int         shift;

    for (shift = 16; shift >= 0; shift -= 8) {
        unsigned    ink   = (pixel_ink   >> shift) & 0xFF;
        unsigned    paper = (pixel_paper >> shift) & 0xFF;

        out |= (uint32_t) ((ink * c + paper * (255 - c)) / 255) << shift;
    }
    return out;
}

static void
present(void)
{
    gfx_form    form;
    SDL_Rect    rect;
    void       *pixels;
    int         pitch;
    int         y;

    if (!damage_valid || !texture)
        return;
    ++present_calls;
    if (!GFX_form_from_oop(display_form, &form))
        return;

    if (damage_x1 < 0)
        damage_x1 = 0;
    if (damage_y1 < 0)
        damage_y1 = 0;
    if (damage_x2 > form.width)
        damage_x2 = form.width;
    if (damage_y2 > form.height)
        damage_y2 = form.height;
    if (damage_x2 <= damage_x1 || damage_y2 <= damage_y1) {
        damage_valid = 0;
        return;
    }
    /*  The texture was made for the form we opened with.  */
    if (form.width != texture_w || form.height != texture_h) {
        damage_valid = 0;
        return;
    }

    rect.x = damage_x1;
    rect.y = damage_y1;
    rect.w = damage_x2 - damage_x1;
    rect.h = damage_y2 - damage_y1;

    if (!SDL_LockTexture(texture, &rect, &pixels, &pitch)) {
        damage_valid = 0;
        return;
    }
    for (y = 0; y < rect.h; ++y) {
        const uint16_t *row = form.bits + (size_t) (rect.y + y) * form.raster;
        uint32_t       *out = (uint32_t *) ((unsigned char *) pixels
                                            + (size_t) y * (size_t) pitch);
        int             x;

        /*
         *  Bit 15 of a word is its leftmost pixel, so the shift counts down
         *  from the top of each word.
         */
        const uint8_t *cov = coverage
                           ? coverage + (size_t) (rect.y + y) * coverage_w
                           : NULL;

        for (x = 0; x < rect.w; ++x) {
            int         bit  = rect.x + x;
            uint16_t    word = row[bit >> 4];
            unsigned    c    = cov ? cov[bit] : 0;

            /*
             *  Coverage speaks where it has something to say; elsewhere the
             *  one bit does.  A pixel a glyph did not touch is 0 either way,
             *  so the two never argue about the space between letters.
             */
            if (c == 0)
                out[x] = ((word >> (15 - (bit & 15))) & 1) ? pixel_ink
                                                           : pixel_paper;
            else if (c == 255)
                out[x] = pixel_ink;
            else
                out[x] = blend_ink(c);
        }
    }
    SDL_UnlockTexture(texture);
    damage_valid = 0;

    /*
     *  The bars are PAPER, not black.
     *
     *  Integer scaling means the display fills the window only when the
     *  window is an exact multiple of it, and a window manager will hand
     *  back whatever size it likes -- so there is usually a border.  Cleared
     *  to the renderer's default black it reads as a heavy frame around a
     *  small screen, which is the first thing anyone notices and dislikes.
     *  In the paper colour the border is simply where the paper runs out.
     */
    SDL_SetRenderDrawColor(renderer,
                           (Uint8) ((pixel_paper >> 16) & 0xFF),
                           (Uint8) ((pixel_paper >> 8) & 0xFF),
                           (Uint8) (pixel_paper & 0xFF),
                           0xFF);
    SDL_RenderClear(renderer);
    SDL_RenderTexture(renderer, texture, NULL, NULL);
    SDL_RenderPresent(renderer);
}

/*
 *  ----------  The 1983 flash  ----------
 *
 *  StandardSystemView>>getFrame draws the rubber band you drag a new window
 *  out with, and it does this, once per turn round its tracking loop:
 *
 *      Display fill: frame rule: Form reverse mask: Form gray.
 *      Display fill: frame rule: Form reverse mask: Form gray.
 *
 *  Twice, with the same rectangle and the same reversing rule -- so the two
 *  cancel and the rectangle is NEVER left on the Form.  It is not a drawing,
 *  it is a flash, and on the Alto that was enough: the CRT scanned the
 *  display memory continuously, so whatever was there during the gap between
 *  the two fills was on the glass.
 *
 *  Here the Form is the truth and the window is a copy of it taken between
 *  bytecode slices.  Measured over one framing drag: 3474 draws to the
 *  display, 67 of them presented.  Two per cent -- and the state worth
 *  seeing lasts a handful of bytecodes out of thousands, so what reaches the
 *  screen is the rectangle appearing at random and not while it tracks the
 *  pointer.  That is the blinking.
 *
 *  So present at the right moment rather than more often: a reversing blit
 *  that exactly repeats the one before it, on the display, is by
 *  construction an undo, and the frame worth showing is the one before it
 *  lands.  Recognising that idiom is not a trick played on the image -- it
 *  is what a continuously scanned display did for free, done on a display
 *  that has to be told.  It costs one present per flash, which is bounded by
 *  the drag loop and far below presenting everything.
 */
#define RULE_REVERSE    6       /*  Form reverse: source XOR dest  */

/*
 *  Keyed on what the image ASKED for, not on what was touched: the clipped
 *  rectangle is computed inside GFX_copy_bits, and this has to decide before
 *  the copy runs.  The request is the better key anyway -- it is the thing
 *  the image repeats verbatim.
 */
static struct {
    st_oop  dest;
    st_oop  source;
    st_oop  halftone;
    int     valid;
    int     x, y, w, h;
    int     cx, cy, cw, ch;
    int64_t when;
} last_blit;

/*
 *  Two clocks, because the flash and the pump want the screen at once.
 *
 *  Unbounded, a flash present fires as fast as the drag loop turns -- 1351
 *  of them in one drag here -- and each one converts its damaged rectangle a
 *  pixel at a time, which on a full-screen frame is milliseconds.  So it is
 *  held to the refresh rate.
 *
 *  And while a drag is running the pump's own present must stay out of the
 *  way: it would land on the UNDONE state and take the rectangle straight
 *  back off the screen, which is the blinking again by another route.  A
 *  recent flash therefore owns the display, and the pump resumes as soon as
 *  the flashing stops.
 */
#define PRESENT_INTERVAL_NS     INT64_C(16000000)    /*  ~60 Hz  */
#define FLASH_OWNS_SCREEN_NS    INT64_C(50000000)    /*  50 ms   */

/*
 *  How long after a reverse its twin still counts as the undo half of a pair.
 *
 *  Shape cannot say what a pair of identical reverses MEANS, because two
 *  unrelated places draw one and they want opposite things.
 *
 *  StandardSystemView>>getFrame rubber-bands a window's frame with two
 *  statements and nothing between them:
 *
 *      Display fill: frame rule: Form reverse mask: Form gray.
 *      Display fill: frame rule: Form reverse mask: Form gray.
 *
 *  The band exists only for the gap between those two sends -- measured at
 *  0.017 ms, with 1494 of one drag's 1495 pairs inside 0.029 ms and the
 *  slowest at 3.3 ms.  Nothing would ever upload that, so the drawn half has
 *  to be forced out before the undo lands, and the pump held off it.
 *
 *  DisplayScreen>>flash: draws the same shape and means the opposite: two
 *  reverses of one rectangle with `(Delay forMilliseconds: 60) wait' between
 *  them, measured at 60 to 61 ms every time, in every caller.  Both halves
 *  are meant to be seen.  Forcing one out and then pinning the pump off the
 *  other for FLASH_OWNS_SCREEN_NS is what left the confirm dialog's yes/no
 *  switches in reverse video until the pointer came back.
 *
 *  So the rule is about sampling rather than intent: a state that came and
 *  went inside a frame would never be uploaded and must be forced; a state
 *  the image held for longer is one the pump will sample on its own, and
 *  anything forced there only pins half a flash to the screen.
 *
 *  Eight milliseconds is twice the slowest band and a seventh of the fastest
 *  flash, and stays under PRESENT_INTERVAL_NS so a band that straddles a
 *  frame still counts as one pair.
 */
#define UNDO_PAIR_WINDOW_NS     INT64_C(8000000)     /*  8 ms    */

static int64_t  last_flash_ns;

static int
flash_owns_screen(void)
{
    return last_flash_ns != 0
        && ST_time_monotonic_ns() - last_flash_ns < FLASH_OWNS_SCREEN_NS;
}

void
GFX_present_if_undoing(const gfx_blit *b)
{
    int     same;
    int64_t now;

    /*
     *  The window check comes FIRST and writes nothing.  copyBits runs on
     *  every worker, and a headless run -- which is every test -- must not
     *  touch this state at all; with a window there is one thread, the same
     *  one that pumps SDL.  Guarding the writes behind "a window is open" is
     *  what keeps that true, and is the same rule GFX_set_cursor follows.
     */
    if (!window)
        return;
    if (b->dest.oop != display_form || b->rule != RULE_REVERSE) {
        last_blit.valid = 0;
        return;
    }
    now  = ST_time_monotonic_ns();
    same = last_blit.valid
        && now - last_blit.when < UNDO_PAIR_WINDOW_NS
        && last_blit.dest     == b->dest.oop
        && last_blit.source   == (b->has_source ? b->source.oop : ST_NIL)
        && last_blit.halftone == (b->has_halftone ? b->halftone.oop : ST_NIL)
        && last_blit.x  == b->dest_x && last_blit.y  == b->dest_y
        && last_blit.w  == b->width  && last_blit.h  == b->height
        && last_blit.cx == b->clip_x && last_blit.cy == b->clip_y
        && last_blit.cw == b->clip_w && last_blit.ch == b->clip_h;

    if (same) {
        if (now - last_flash_ns >= PRESENT_INTERVAL_NS) {
            present();
            last_flash_ns = now;
        }
        last_blit.valid = 0;    /*  a pair is two, not a run  */
        return;
    }
    last_blit.dest     = b->dest.oop;
    last_blit.source   = b->has_source ? b->source.oop : ST_NIL;
    last_blit.halftone = b->has_halftone ? b->halftone.oop : ST_NIL;
    last_blit.x  = b->dest_x;
    last_blit.y  = b->dest_y;
    last_blit.w  = b->width;
    last_blit.h  = b->height;
    last_blit.cx = b->clip_x;
    last_blit.cy = b->clip_y;
    last_blit.cw = b->clip_w;
    last_blit.ch = b->clip_h;
    last_blit.when  = now;
    last_blit.valid = 1;
}

/*
 *  Mouse buttons carry the Smalltalk-80 bi-state codes.  The image reads
 *  them as bits 0 to 2 of its bitState, and its own accessors name those
 *  bits blue, yellow and red -- so the left button, which selects, is red
 *  and therefore code 130.
 */
#define BUTTON_BLUE     128
#define BUTTON_YELLOW   129
#define BUTTON_RED      130

static unsigned
sdl_button_code(int button)
{
    if (button == SDL_BUTTON_LEFT)
        return BUTTON_RED;
    if (button == SDL_BUTTON_MIDDLE)
        return BUTTON_YELLOW;
    return BUTTON_BLUE;
}

/*
 *  An event's place, in the display's coordinates already, as a point on
 *  the display: the pump's for the motion and the buttons it takes.  It
 *  was drop_queued_motion's too, for the motion a scripted move throws
 *  away (Bugs10 SIDE-79), which is compared in the window's pixels now
 *  (Bugs10 SIDE-95).
 */
static int
display_place(float x, float y, int *nx, int *ny)
{
    gfx_form    form;

    if (!GFX_form_from_oop(display_form, &form))
        return 0;
    *nx = (int) x;
    *ny = (int) y;
    if (*nx < 0)
        *nx = 0;
    if (*ny < 0)
        *ny = 0;
    if (*nx >= form.width)
        *nx = form.width - 1;
    if (*ny >= form.height)
        *ny = form.height - 1;
    return 1;
}

/*
 *  The oldest awaited warp whose echo the event the pump has taken, at
 *  px,py in the window's pixels, can be, or -1: less than a pixel of the
 *  window from the place SDL was given for it (Bugs10 SIDE-95), and with
 *  no motion left ahead of its echo in SDL's queue (Bugs10 SIDE-81 and
 *  SIDE-87; the note above WARP_ECHOES_AWAITED).
 */
static int
awaited_echo_at_locked(float px, float py)
{
    int k;

    for (k = 0; k < warp_echoes_count; ++k)
        if (warp_echoes_awaited[k].behind == 0
         && is_echo_of_locked(&warp_echoes_awaited[k], px, py))
            return k;
    return -1;
}

/*
 *  Whether an event the pump has taken, at px,py in the window's pixels,
 *  finds the pointer where the newest warp left it, with nothing seen to
 *  take it from there: less than a pixel of the window from the place SDL
 *  was given (Bugs10 SIDE-96; the note above WARP_ECHOES_AWAITED).
 */
static int
at_warp_rest_locked(float px, float py)
{
    return warp_rest.rests && warp_rest.placed
        && within_a_window_pixel(px, py, warp_rest.wx, warp_rest.wy);
}

/*
 *  A motion event the pump has taken from the front of SDL's queue, at x,y
 *  on the display and px,py in the window's pixels: the echo of the oldest
 *  awaited warp it does not stand ahead of, if it is less than a pixel of
 *  the window from that warp's place, and the hand's if it is no echo,
 *  which ends no wait (Bugs10 SIDE-87 and SIDE-95; the note above
 *  WARP_ECHOES_AWAITED).  The newest warp's echo is answered with its
 *  place unless a scripted move has overtaken it (Bugs08 GUI-5); an older
 *  warp's is dropped, the pointer being where a later warp, or a move
 *  after one, has put it.  Every awaited echo has one motion fewer ahead of
 *  it in the queue after this, whatever this is (Bugs10 SIDE-81).
 *
 *  A motion that is no echo, standing after the newest warp, and less than
 *  a pixel of the window from where that warp left the pointer, while
 *  nothing has been seen to take the pointer from there, is no move, and
 *  is not queued: the window system saying again that the pointer is where
 *  the image put it, later than the wait for an echo lasts (Bugs10
 *  SIDE-96).  Anything else of the hand's says the pointer has left it.
 *  The newest warp's echo says it is there.
 */
static void
handle_mouse_motion(float x, float y, float px, float py)
{
    int         nx = 0;
    int         ny = 0;
    int         placed = display_place(x, y, &nx, &ny);
    int         k = -1;
    int         answer = 0;
    int         still = 0;
    int         i;

    input_enter();
    if (placed)
        k = awaited_echo_at_locked(px, py);
    if (k >= 0) {
        answer = k == warp_echoes_count - 1 && !warp_echo_superseded;
        if (warp_echoes_awaited[k].seq == warp_rest.seq)
            warp_rest.rests = 1;
        nx = warp_echoes_awaited[k].x;
        ny = warp_echoes_awaited[k].y;
        forget_warp_echoes_locked(k);
    } else if (placed && warp_rest.behind == 0) {
        still = at_warp_rest_locked(px, py);
        if (!still)
            warp_rest.rests = 0;
    }
    for (i = 0; i < warp_echoes_count; ++i)
        if (warp_echoes_awaited[i].behind > 0)
            --warp_echoes_awaited[i].behind;
    if (warp_rest.behind > 0)
        --warp_rest.behind;
    input_leave();
    if (placed && !still && (k < 0 || answer))
        queue_motion(nx, ny);
}

/*
 *  A button event's place, which the hand pressed or let go at: never an
 *  echo, so it ends no wait and is never dropped, but answered with the
 *  newest warp's place when it is within a pixel of it and no scripted move
 *  has overtaken it, as that warp's echo would be.  The place went through
 *  handle_mouse_motion, which ended the wait for the last warp's echo with
 *  it, and dropped it when a scripted move had come since, so a press made
 *  within a pixel of a warp whose echo was still to come was read at the
 *  scripted move's place (Bugs10 SIDE-87; the note above
 *  WARP_ECHOES_AWAITED).  A button event is not a motion event, and the
 *  count of motion ahead of each echo is left alone.  `Within a pixel' is
 *  of the window, as for an echo (Bugs10 SIDE-95).  A press where the
 *  newest warp left the pointer, after its wait has ended, is answered
 *  with the warp's place as well, unless a scripted move has been made
 *  since, and a press anywhere else says the pointer has left that place
 *  (Bugs10 SIDE-96).
 */
static void
handle_button_place(float x, float y, float px, float py)
{
    int         nx;
    int         ny;
    int         k;

    if (!display_place(x, y, &nx, &ny))
        return;
    input_enter();
    k = awaited_echo_at_locked(px, py);
    if (k >= 0 && k == warp_echoes_count - 1 && !warp_echo_superseded) {
        nx = warp_echoes_awaited[k].x;
        ny = warp_echoes_awaited[k].y;
    } else if (at_warp_rest_locked(px, py)) {
        if (!warp_rest.moved) {
            nx = warp_rest.x;
            ny = warp_rest.y;
        }
    } else
        warp_rest.rests = 0;
    input_leave();
    queue_motion(nx, ny);
}

/*
 *  A pump begins and ends: the warps awaited as it begins have their echoes
 *  in SDL's queue by the end of its first SDL_PollEvent, or never will,
 *  and are forgotten when it has taken all of it (Bugs10 SIDE-88; the note
 *  above WARP_ECHOES_AWAITED).  A warp made while it runs, which none is
 *  on -run's one thread, is awaited until the end of the next.
 */
static void
pump_begins_for_echoes(void)
{
    int i;

    input_enter();
    for (i = 0; i < warp_echoes_count; ++i)
        warp_echoes_awaited[i].pumped = 1;
    input_leave();
}

static void
pump_ends_for_echoes(void)
{
    int i;

    input_enter();
    for (i = 0; i < warp_echoes_count && warp_echoes_awaited[i].pumped; ++i)
        ;
    forget_warp_echoes_locked(i - 1);
    input_leave();
}

/*
 *  ----------  Keys and typed text  ----------
 *
 *  What the image is told when a key is struck, and why characters come
 *  from the window system's text rather than from the key (Bugs07 GUI-2).
 *
 *  The image can decode a key itself.  Given the code a key carries --
 *  SDL's keycode for it, which is the layout's character for the key
 *  UNSHIFTED -- and the shift, control and lock keys as they go down and
 *  up, InputSensor's keyboard map turns the two into a character: 1983's
 *  Alto map, corrected in three places for a US keyboard
 *  (lib/Keyboard-Map).  That is right for a US keyboard and for nothing
 *  else, and every key used to be sent that way.  On a German keyboard
 *  Shift-8 is `(' and the map, which thinks it is looking at a US 8, typed
 *  `*'; AltGr, which every European layout uses for the characters
 *  Smalltalk is written in, is not a key the map knows, so AltGr-8 typed
 *  the 8 under the `[' -- a block, a temporaries list and a cascade could
 *  not be typed at all.  The map cannot be taught every layout, and it
 *  does not need to be: the window system has already worked out what
 *  every key typed, layout, Shift, AltGr and dead keys included, and says
 *  so in a text-input event.
 *
 *  So a character comes from the text event, and the key that typed it is
 *  not sent.  It arrives at the image as that character's code with no
 *  modifier held -- the map's unmodified plane gives every printable ASCII
 *  code back as itself, so the image types exactly what the layout typed.
 *  A shift the image believes is down is let go for the character and
 *  pressed again after it (queue_typed), which also covers control when it
 *  is half of AltGr, as Windows reports AltGr.  Nothing changes in the
 *  image, and an image built before this types correctly too.
 *
 *  Keys that are not characters still go as keys: Return, Backspace, Tab,
 *  Escape, the editing keys, the shift, control and lock keys themselves,
 *  and a CONTROL CHORD -- control with a printable key and no Alt, AltGr or
 *  Command -- which is how the editor's few control commands, and the
 *  interrupt key, are reached; the window system types nothing for those.
 *
 *  The keypad: Enter is Return, and with Num Lock off the digits are the
 *  editing keys printed on them; with it on they type, through text.  SDL
 *  gives keypad keys keycodes of their own whatever Num Lock says, above
 *  2^30, which is why the whole keypad, Enter included, typed nothing.
 *
 *  What is not typed: a character outside ASCII -- a sharp s, an umlaut,
 *  an accent.  The desktop's face has no glyph past 126, and a code from 128
 *  up is already something else to the image -- a mouse button, a shift
 *  key, an editing key, or one of the editor's control commands -- so
 *  there is no code that could carry one.  Text pasted from outside still
 *  brings such characters in as the bytes of their UTF-8 (lib/Clipboard).
 *  An Alt or Command chord types nothing either, where it used to type its
 *  bare letter.
 *
 *  If the window system will not start text input, the keys are sent as
 *  they always were and the US map decodes them; the keypad and its Enter
 *  are decoded here in that case, since text would have carried them.
 */
/*  Control held with a printable key, and nothing that makes it a
 *  character instead -- Windows reports AltGr as control and right Alt.  */
static int
control_chord(unsigned mod)
{
    return (mod & SDL_KMOD_CTRL) != 0
        && (mod & (SDL_KMOD_ALT | SDL_KMOD_MODE | SDL_KMOD_GUI)) == 0;
}

/*  A keypad key's code, or 0 when it has none or types through text.  */
static unsigned
keypad_code(SDL_Keycode key, unsigned mod)
{
    if (key == SDLK_KP_ENTER)
        return 13;
    if (!(mod & SDL_KMOD_NUM)) {
        /*  The editing keys printed on the keys; codes as below.  */
        switch (key) {
        case SDLK_KP_4:         return 152;
        case SDLK_KP_6:         return 153;
        case SDLK_KP_8:         return 154;
        case SDLK_KP_2:         return 155;
        case SDLK_KP_7:         return 156;
        case SDLK_KP_1:         return 157;
        case SDLK_KP_PERIOD:    return 146;
        default:                break;
        }
    }
    if (text_input)
        return 0;
    switch (key) {
    case SDLK_KP_DIVIDE:        return '/';
    case SDLK_KP_MULTIPLY:      return '*';
    case SDLK_KP_MINUS:         return '-';
    case SDLK_KP_PLUS:          return '+';
    default:                    break;
    }
    if (!(mod & SDL_KMOD_NUM))
        return 0;
    if (key == SDLK_KP_PERIOD)
        return '.';
    if (key >= SDLK_KP_1 && key <= SDLK_KP_9)
        return '1' + (unsigned) (key - SDLK_KP_1);
    if (key == SDLK_KP_0)
        return '0';
    return 0;
}

/*  What a key sends the image, or 0 for nothing.  */
static unsigned
key_code(SDL_Keycode key, unsigned mod)
{
    switch (key) {
    case SDLK_LSHIFT:       return 136;
    case SDLK_RSHIFT:       return 137;
    case SDLK_LCTRL:
    case SDLK_RCTRL:        return 138;
    case SDLK_CAPSLOCK:     return 139;
    case SDLK_RETURN:       return 13;
    case SDLK_BACKSPACE:    return 8;
    case SDLK_TAB:          return 9;
    case SDLK_ESCAPE:       return 27;
    /*
     *  The keys the Alto keyboard did not have.  Their SDL keycodes
     *  are far above 255 -- all but Delete's, which is 127 and means
     *  something else here -- so they are given codes of their own
     *  inside the range InputState>>keyAt:put: passes through to the
     *  keyboard queue: above the mouse and keyset bits at 128-135 and
     *  the modifier keys at 136-139, and clear of 140-145, which the
     *  1983 keyboard map already spends on the Alto's own special
     *  keys.
     *
     *  Delete is 146 rather than the 158 that would have kept this
     *  block together, because 158 is the code the image already
     *  decodes to BS2 and dispatches to
     *  ParagraphEditor>>leaveBrackets:.  It is not 127 either: 127 is
     *  what SDL reports for the key, and the 1983 map turns 127 into
     *  Cut, because on the Alto DEL was the cut key.  On a keyboard
     *  made since, the key to the right of Backspace deletes forward.
     *
     *  Control is NOT part of the code.  It travels with the event as
     *  meta state -- InputState>>keyAt:put: puts it there and
     *  KeyboardEvent>>hasCtrl reads it back -- so control-left is the
     *  same 152 as left, and the image decides what the pair means.
     *
     *  lib/Keyboard-Map is the other half and has to agree with this
     *  list: InputSensor>>initMap makes these codes decode to
     *  themselves instead of to `unassigned', and
     *  ParagraphEditor>>normalCharacter: moves the caret or deletes
     *  rather than typing them.  InputSensor class>>editingKeyCodes
     *  is where the image says the same seven numbers.
     */
    case SDLK_LEFT:         return 152;
    case SDLK_RIGHT:        return 153;
    case SDLK_UP:           return 154;
    case SDLK_DOWN:         return 155;
    case SDLK_HOME:         return 156;
    case SDLK_END:          return 157;
    case SDLK_DELETE:       return 146;
    default:                break;
    }
    if (key >= SDLK_KP_DIVIDE && key <= SDLK_KP_PERIOD)
        return keypad_code(key, mod);
    /*  A printable key is a character, and the text event brings it.  */
    if (key >= 32 && key < 127)
        return (!text_input || control_chord(mod)) ? (unsigned) key : 0;
    return 0;
}

/*
 *  A character the layout typed: its code, pressed and released with
 *  every key the image keeps a state for let go around it, so that the
 *  map's unmodified plane -- which answers every printable ASCII code as
 *  itself -- is the one that decodes it.
 */
static void
queue_typed(unsigned code)
{
    unsigned    held = meta_held;
    unsigned    i;

    for (i = 0; i <= KEY_META_LAST - KEY_META_FIRST; ++i) {
        if (held & (1u << i))
            queue_key(KEY_META_FIRST + i, 0);
    }
    queue_key(code, 1);
    queue_key(code, 0);
    for (i = 0; i <= KEY_META_LAST - KEY_META_FIRST; ++i) {
        if (held & (1u << i))
            queue_key(KEY_META_FIRST + i, 1);
    }
}

void
GFX_key_event(int down, uint32_t key, unsigned mod)
{
    unsigned    code = key_code((SDL_Keycode) key, mod);

    if (code != 0)
        queue_key(code, down);
}

void
GFX_text_event(const char *utf8, unsigned mod)
{
    const unsigned char *p;

    /*  A control chord went as its key, should a window system also send
     *  it as text.  */
    if (!utf8 || control_chord(mod))
        return;
    /*  Byte by byte: no byte of a longer UTF-8 sequence is below 128, so
     *  each ASCII byte is a whole character and the rest are dropped.  */
    for (p = (const unsigned char *) utf8; *p; ++p) {
        if (*p >= 32 && *p < 127)
            queue_typed(*p);
    }
}

int
GFX_pump(void)
{
    SDL_Event   event;

    if (!window)
        return 1;
    pump_begins_for_echoes();
    while (SDL_PollEvent(&event)) {
        float   px = 0.0f;
        float   py = 0.0f;

        /*
         *  Where a motion or a button is in the window's pixels, which an
         *  echo is told by, before its place is put into the display's
         *  (Bugs10 SIDE-95; the note above WARP_ECHOES_AWAITED).
         */
        if (event.type == SDL_EVENT_MOUSE_MOTION
         || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
         || event.type == SDL_EVENT_MOUSE_BUTTON_UP)
            event_window_place(&event, &px, &py);
        /*
         *  Put the event's coordinates into the display's own space.
         *
         *  The renderer presents a 640 by 480 logical surface letterboxed
         *  into whatever size the window happens to be, and the window is
         *  resizable -- so SDL reports a pointer position in WINDOW pixels
         *  while everything above here counts in the Form's.  The two agree
         *  only when the window is exactly the size of the display and the
         *  screen is not scaled, which is to say on this machine and not on
         *  the next one.
         *
         *  Unconverted, the pointer the image believes in drifts further
         *  from the real one the further from the origin it goes, and by a
         *  factor rather than an offset.  It shows up as a menu that opens
         *  somewhere other than under the cursor, which is a hard thing to
         *  read as a coordinate-space mistake.
         */
        SDL_ConvertEventToRenderCoordinates(renderer, &event);
        switch (event.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            return 0;

        /*
         *  Safe here and nowhere else: GFX_pump runs on the same thread as
         *  the interpreter and only between bytecode slices, so no Smalltalk
         *  code is part-way through reading the Form we are about to change.
         */
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            forget_warp_rest();         /*  Bugs10 SIDE-96  */
            fit_display_to_window();
            break;

        /*
         *  The pointer is no longer where the newest warp left it in the
         *  window, or that pixel of the window is somewhere else on the
         *  screen, or a pixel of it is no longer what it was (Bugs10
         *  SIDE-96; the note above WARP_ECHOES_AWAITED).  The echo of a
         *  warp into the window from outside comes after the entry, under
         *  X11, and says the pointer is there again.
         */
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        case SDL_EVENT_WINDOW_MOVED:
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            forget_warp_rest();
            break;

        /*
         *  The window came back and has to be told to repaint itself.
         *
         *  present() uploads the DAMAGED region and then clears the damage,
         *  which is right while somebody is looking.  Switch to another
         *  desktop and the image goes on drawing, so every frame is
         *  presented into a window nobody can see and the damage is dropped
         *  with it.  Come back and there is nothing outstanding to present,
         *  so the window keeps whatever the compositor kept -- until the
         *  image happens to draw again, which is why moving the mouse inside
         *  it fixes the symptom.  Any damage at all repaints the whole
         *  window, because present() renders the entire texture.
         *
         *  So say the whole screen is damaged whenever the window is shown,
         *  restored or exposed.  It costs one full upload, and only when the
         *  window manager says the window has reappeared.
         */
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
            GFX_damage_all();
            break;

        /*
         *  Gone from the screen, the window is sent no echo of a warp the
         *  window system takes now, and the echo of one it took before is
         *  ahead of this in the queue: no echo still outstanding is
         *  coming (Bugs10 SIDE-82; the note above WARP_ECHOES_AWAITED).
         */
        case SDL_EVENT_WINDOW_MINIMIZED:
        case SDL_EVENT_WINDOW_HIDDEN:
            forget_warp_echoes();
            break;

        case SDL_EVENT_MOUSE_MOTION:
            handle_mouse_motion(event.motion.x, event.motion.y, px, py);
            break;

        /*
         *  Away from the user is up, and FLIPPED means the window system has
         *  already reversed it for the user's preference -- so put it back
         *  and let one sign mean one direction everywhere.
         */
        case SDL_EVENT_MOUSE_WHEEL:
            input_enter();
            wheel_pending += (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
                           ? -event.wheel.y : event.wheel.y;
            input_leave();
            break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            unsigned    code = sdl_button_code(event.button.button);
            int         down = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);

            handle_button_place(event.button.x, event.button.y, px, py);
            set_button_bit((int) (code - BUTTON_BLUE), down);
            queue_transition(down ? ST_EVENT_BISTATE_ON : ST_EVENT_BISTATE_OFF,
                        code);
            break;
        }

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            GFX_key_event(event.type == SDL_EVENT_KEY_DOWN,
                          (uint32_t) event.key.key, (unsigned) event.key.mod);
            break;

        case SDL_EVENT_TEXT_INPUT:
            GFX_text_event(event.text.text, (unsigned) SDL_GetModState());
            break;

        default:
            break;
        }
    }
    pump_ends_for_echoes();
    /*
     *  A move of the hand is a word where the desktop's loops wait for one
     *  (Bugs10 SIDE-123).  Motion is held out of the stream until a
     *  transition or a read takes it (the comment above pending_motion),
     *  and a loop that waits for the next word -- the desktop's (SIDE-121),
     *  and a menu following its button, a list or a bit editor following
     *  the hand, every wait for the person -- was woken by no move at all,
     *  and saw the pointer, read live, only when its frame of 16 ms ran out:
     *  a bit editor painting a stroke at sixty samples a second skips a
     *  cell of eight pixels at 500 pixels a second.  So where the loops
     *  wait, the pointer's new place goes into the stream at the end of
     *  the pump that saw the hand move it, a pair of words a pump at most
     *  -- a turn of the idle pump is a millisecond -- and the waiting loop
     *  goes round once for it.  The window's own motion only: a warp of
     *  the image's, and its echo, wake nothing, or a loop that warps on
     *  each pass would wake itself.  Where the loops poll -- an -inject
     *  script still to post, a bytecode limit, -wiggle -- the stream is as
     *  it was.
     */
    if (hand_moved) {
        hand_moved = 0;
        if (GFX_desktop_may_wait())
            flush_motion();
    }
    if (!flash_owns_screen())
        present();
    return 1;
}

#endif  /*  ST_HAVE_SDL3  */
