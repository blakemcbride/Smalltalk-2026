/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Graphics: BitBlt, the display, and the SDL3 front end.
 */

#ifndef ST_GFX_H
#define ST_GFX_H

#include "om.h"

#ifdef __cplusplus
extern "C" {
#endif

/*  ----------  Image-side layouts  ----------
 *
 *  Confirmed against the version 2 sources and the image's own format words:
 *  Form has 4 named instance variables, BitBlt has 14.
 *
 *      DisplayObject -> DisplayMedium -> Form   'bits width height offset'
 *      Object -> BitBlt                         'destForm sourceForm
 *          halftoneForm combinationRule destX destY width height sourceX
 *          sourceY clipX clipY clipWidth clipHeight'
 */
#define ST_FORM_BITS                0
#define ST_FORM_WIDTH               1
#define ST_FORM_HEIGHT              2
#define ST_FORM_OFFSET              3

#define ST_BITBLT_DEST_FORM         0
#define ST_BITBLT_SOURCE_FORM       1
#define ST_BITBLT_HALFTONE_FORM     2
#define ST_BITBLT_RULE              3
#define ST_BITBLT_DEST_X            4
#define ST_BITBLT_DEST_Y            5
#define ST_BITBLT_WIDTH             6
#define ST_BITBLT_HEIGHT            7
#define ST_BITBLT_SOURCE_X          8
#define ST_BITBLT_SOURCE_Y          9
#define ST_BITBLT_CLIP_X            10
#define ST_BITBLT_CLIP_Y            11
#define ST_BITBLT_CLIP_WIDTH        12
#define ST_BITBLT_CLIP_HEIGHT       13

/*  ----------  A form, resolved for bulk access  ----------  */

typedef struct {
    st_oop      oop;
    uint16_t   *bits;       /*  valid until the next allocation  */
    uint32_t    words;
    int         width;
    int         height;
    int         raster;     /*  words per scan line  */
} gfx_form;

typedef struct {
    gfx_form    dest;
    gfx_form    source;
    gfx_form    halftone;
    int         has_source;
    int         has_halftone;
    unsigned    rule;

    /*  As requested by the image.  */
    int         dest_x, dest_y, width, height;
    int         source_x, source_y;
    int         clip_x, clip_y, clip_w, clip_h;

    /*  As clipped, which is what the copy loop uses.  */
    int         dx, dy, w, h, sx, sy;

    /*
     *  The clipped destination rectangle, captured before the copy loop
     *  runs.  The loop advances dy as it walks scan lines, so the caller
     *  cannot read the damaged region back out of dx and dy afterwards.
     */
    int         damage_x, damage_y, damage_w, damage_h;
} gfx_blit;

int     GFX_form_from_oop(st_oop form, gfx_form *out);
int     GFX_blit_from_oop(st_oop bitblt, gfx_blit *b);
void    GFX_copy_bits(gfx_blit *b);

/*  ----------  The display  ----------  */

/*
 *  The Smalltalk Form the image draws into is the authoritative pixel store.
 *  The window is a view of it: thread 0 copies damaged regions out and
 *  presents them, and never writes back.
 */
/*
 *  Post input as though it came from the window.
 *
 *  Buttons use the Smalltalk codes: 128 is blue (the leftmost), 129 yellow,
 *  130 red.  These take the same path SDL's own events do, which is the point
 *  of them -- a test that drove a private queue would prove nothing about the
 *  one the image reads.
 */
void    GFX_inject_mouse(int x, int y);
void    GFX_inject_button(unsigned code, int down);
void    GFX_inject_key(unsigned code, int down);
void    GFX_inject_wheel(int notches);

/*
 *  What the pump does with a key going down or up (an SDL keycode and
 *  modifier mask) and with the text a window system says was typed.  Keys
 *  that are characters are left to the text, which has the layout applied;
 *  see the comment above GFX_key_event in display.c.  Public so a test can
 *  drive the translation without a window; built without SDL3, they do
 *  nothing.
 */
void    GFX_key_event(int down, uint32_t key, unsigned mod);
void    GFX_text_event(const char *utf8, unsigned mod);

/*
 *  Post the window-exposed event a window manager posts when the window
 *  comes back into view.  It goes through SDL_PushEvent, so the pump reads
 *  it exactly as it reads the real one -- which is the point: the repaint
 *  path is otherwise reachable only by a person switching desktops.
 */
void    GFX_inject_expose(void);

void    GFX_set_display(st_oop form);

/*
 *  Consulted before the screen is grown to fill the window.  It must bring
 *  the image's own idea of the screen size up to date and answer non-zero;
 *  answering 0 -- or registering nothing -- leaves the screen as it is.
 */
void    GFX_set_screen_hook(int (*fn)(int width, int height));

/*
 *  Make the pointer look like this Form -- primitive 101, Cursor>>beCursor.
 *  Ignored when there is no window, which is what keeps it off every worker
 *  thread in a headless run.
 */
void    GFX_set_cursor(st_oop form);

/*
 *  Move the pointer -- primitive 91.  Coordinates are the display Form's, not
 *  the window's.  A headless run keeps the VM's own idea of the position in
 *  step and does nothing else, so scripted input warps exactly as a window
 *  would.
 */
void    GFX_warp_pointer(int x, int y);

/*
 *  Move the pointer by dx,dy from wherever it is, the read and the warp in
 *  one step -- primitive 216, InputSensor>>primCursorLocMoveBy:, which
 *  InputSensor>>currentCursor: sends to keep the hot spot where it is when
 *  a cursor of another offset is shown (Bugs10 SIDE-71; the note in
 *  display.c).
 */
void    GFX_move_pointer_by(int dx, int dy);

/*
 *  Put the pointer on its grid from wherever it is, the read and the warp
 *  in one step -- primitive 217, InputSensor>>primCursorLocGrid:offset:,
 *  which Cursor>>showGridded: sends.  The cursor point, the pointer less
 *  ox,oy, goes to the multiple of gx,gy nearest it, halves away from zero
 *  as Point>>grid: rounds, and a component of 0 puts that coordinate at 0
 *  as grid: does; the pointer is warped only if that moves it (Bugs10
 *  SIDE-72; the note in display.c).
 */
void    GFX_grid_pointer(int gx, int gy, int ox, int oy);

/*
 *  The system's clipboard, for the text editor's copy, cut and paste.
 *  GFX_clipboard_text answers a malloc'd copy of what is on it, NULL when
 *  there is no window or nothing on it -- the caller frees it.
 *  GFX_clipboard_set puts text there, 0 on success.  Both call SDL and so
 *  belong to the thread that runs the window, which under -run is the one
 *  running bytecodes; under -serve there is no window and both say so.
 */
char   *GFX_clipboard_text(void);
int     GFX_clipboard_set(const char *text);

/*
 *  Called before a blit lands.  A reversing blit that exactly repeats the one
 *  before it is 1983's flash idiom -- the two cancel -- so the frame worth
 *  showing is the one BEFORE the undo.  See the comment in display.c.
 */
void    GFX_present_if_undoing(const gfx_blit *b);

/*
 *  Told about every blit that lands on the display, after it lands.
 *
 *  It keeps the antialiased shadow of the screen: a blit out of the font
 *  strike with rule over and no mask or a black one stamps ink coverage,
 *  and anything else drops the coverage it drew over (Bugs10 GUI-3).  See the comment in display.c -- this is the whole of how a one-bit
 *  system gets smooth text without BitBlt or the image knowing.
 */
void    GFX_note_blit(const gfx_blit *b);

/*
 *  Dump the coverage plane beside a screenshot, for looking at.  Answers 0
 *  when it was written or there is none to write, -1 when it could not be,
 *  having said why (Bugs10 GUI-12).
 */
int     GFX_write_coverage(const char *shot_path);

/*  Input events the ring had no room for.  Never allowed to be silent.  */
unsigned GFX_events_dropped(void);
void    GFX_draw_counts(unsigned long *damages, unsigned long *presents);
st_oop  GFX_display_form(void);
void    GFX_damage(int x, int y, int w, int h);
void    GFX_damage_all(void);

/*  ----------  SDL3 front end  ----------  */

/*
 *  Bring up the window.  Must be called on the thread that entered main():
 *  on macOS the Cocoa run loop is bound to it and cannot be moved.
 */
int     GFX_open(const char *title, int width, int height, char *errbuf,
                 size_t errlen);
void    GFX_close(void);

/*  Pump events and present any damage.  Main thread only.  Returns 0 to quit. */
int     GFX_pump(void);

/*  Is a window open?  Headless builds and tests run with none.  */
int     GFX_is_open(void);

/*
 *  Say that this run will never open a window nor read input: -serve's and
 *  a bootstrap's, from before their first bytecode.  Primitive 210's
 *  command 3 answers it to the image, whose Object>>canOpenUserInterface
 *  then answers no whatever desktop the image brought with it -- one saved
 *  running, or one its startup starts -- since nobody is ever at that
 *  desktop (Bugs10 SIDE-117); and the desktop's loops ask it at each pass
 *  and suspend the desktop's process at a no, rather than run headless on
 *  a worker for as long as the run lasts (Bugs10 SIDE-120).  -run never
 *  says it, and nor does a program that drives the image itself, as the
 *  test suites do, posting the input a window would.
 */
void    GFX_set_windowless(void);
int     GFX_is_windowless(void);

/*
 *  Say whether the desktop's loops may wait for input between passes, and
 *  ask it: primitive 210's command 4 answers GFX_desktop_may_wait, which
 *  is the flag with the window open (Bugs10 SIDE-121).  An idle desktop's
 *  loops -- ControlManager>>searchForActiveController's and
 *  Controller>>controlLoop's -- went round a pass and a yield at a time
 *  while nothing happened, a core at full speed for as long as the window
 *  was up; where this says yes, a pass that sees no input taken while it
 *  ran waits for the next, or for a frame, before the next pass.  -run
 *  says yes unless the run is timed in bytecodes: given a bytecode limit,
 *  -wiggle, or an -inject script still to post, whose `w N' counts slices
 *  of 20,000 bytecodes, a desktop that waited would take wall-clock time
 *  over every slice and never reach the limit.  Nothing else says it, so
 *  -serve, a bootstrap and the test suites that drive the image
 *  themselves keep the loops as they were.
 *
 *  Where it says yes, a move of the hand is put into the input stream at
 *  the end of the pump that saw it, so a loop waiting for the next word --
 *  the desktop's, and every wait for the person -- is woken by it rather
 *  than at the end of its frame (Bugs10 SIDE-123; GFX_pump).
 */
void    GFX_set_desktop_may_wait(int may);
int     GFX_desktop_may_wait(void);

/*  ----------  Input  ----------
 *
 *  The image reads events as a stream of 16-bit words through primitive 95,
 *  in the Smalltalk-80 encoding: a 4-bit type in the high bits and a 12-bit
 *  value below.  A pointer past 4,095 in either direction, on a desktop
 *  grown that far, is put in a location word as 4,095 (Bugs09 GUI-2);
 *  primitive 90 answers the whole position.
 */
#define ST_EVENT_TYPE_SHIFT     12
#define ST_EVENT_VALUE_MASK     0x0FFF

#define ST_EVENT_NONE           0
#define ST_EVENT_XLOCATION      1
#define ST_EVENT_YLOCATION      2
#define ST_EVENT_BISTATE_ON     3
#define ST_EVENT_BISTATE_OFF    4
#define ST_EVENT_ABSTIME        5
#define ST_EVENT_DELTATIME      6

int     GFX_event_pending(void);
int     GFX_next_event_word(uint16_t *word);
/*
 *  The i'th word still queued, without taking it; 0 past the end.  For the
 *  tests -- taking a word from C leaves the input semaphore holding a
 *  signal for a word the image will never find -- and for primitive 95,
 *  which takes a word only once it has made the image's answer for it.
 */
int     GFX_peek_event_word(unsigned i, uint16_t *word);
/*
 *  How many words are in the stream, the held motion not among them: the
 *  one look at the stream that does not first put a held move into it, for
 *  test_desktop's check that the pump does where the loops wait (Bugs10
 *  SIDE-123).
 */
unsigned GFX_words_queued(void);
void    GFX_mouse_point(int *x, int *y);
/*
 *  The whole x and y of the last location words primitive 95 has handed
 *  the image, which a word itself carries only up to 4,095 (primitive 215;
 *  Bugs10 SIDE-51).
 */
void    GFX_taken_location(int *x, int *y);
int     GFX_button_state(void);

/*
 *  Whole wheel notches since this was last asked, and zero afterwards.
 *
 *  A counter rather than an event, because the two are read differently: the
 *  image drains the event ring from its input process, and a controller asks
 *  about the wheel from its own control loop, which is a poll.  Turning a
 *  notch into a bistate pair would mean a controller that happens not to be
 *  looking at the moment loses it, which is the one thing a wheel must not
 *  do.  Fractions accumulate rather than round, so a trackpad that reports a
 *  tenth of a notch at a time still adds up to one.
 */
int     GFX_wheel_take(void);

#ifdef __cplusplus
}
#endif

/*
 *  Screen pixels per display pixel, as chosen when the window opened.
 *  Answers 1 before there is a window.
 */
int         GFX_scale(void);

/*  The window's current size in screen pixels; zeroes if none.  */
void        GFX_window_size(int *width, int *height);
void        GFX_geometry(char *out, size_t len);

/*  How the display is fitted into the window, and why.  */
const char *GFX_presentation(void);

#endif  /*  ST_GFX_H  */
