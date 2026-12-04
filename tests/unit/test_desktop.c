/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The desktop, driven.
 *
 *  Every other suite here asks the system about itself: the object memory
 *  checks its own invariants, the compiler is held against Chapter 28, the
 *  library against its own SUnit, the interpreter against Xerox's traces.
 *  All of that was green through a run of faults nobody could see from
 *  inside -- a screen whose buttons did nothing, a browser that would not
 *  open, a menu that vanished on press, a caret a character and a half from
 *  where it claimed to be, a window drawn and deaf.  Each was found by a
 *  person using the thing and none by a test, because nothing here drove
 *  the interface and nothing looked at the screen.
 *
 *  This does both.  It stands the real desktop up -- the same startup the
 *  -run path installs -- posts input through the queue SDL's own handlers
 *  post to, and then asserts on the pixels.
 *
 *  Two rules keep it from becoming a wall of brittle golden files:
 *
 *  1.  Assert PROPERTIES, not images.  "A menu appeared under the cursor",
 *      "a window covers the rectangle that was framed", "the caret is where
 *      the image says the next character goes".  A new face or a new size
 *      moves the pixels; it does not move any of those.
 *
 *  2.  Assert what a FAULT would break, not what a change would move.  Every
 *      check below is one a bug of this system's actual history would fail:
 *      that is the standard for adding another.
 *
 *  What it cannot see, said plainly rather than left to be discovered: it
 *  posts events itself, so it does not test SDL's own delivery, real
 *  compositor timing, cursor SHAPES (primitive 101 needs a window), or
 *  anything that only goes wrong at the speed of a hand.  The volume half
 *  of that -- an event ring overrun by a fast drag -- is checked in
 *  test_image.c, where the stream can be read directly.
 */

#include "st_test.h"
#include "om.h"
#include "interp.h"
#include "compiler.h"
#include "bootstrap.h"
#include "profile.h"
#include "gfx.h"
#include "st_sched.h"
#include "st_port.h"
#include "st_atomic.h"
#ifdef ST_HAVE_SDL3
#include <SDL3/SDL.h>       /*  motion from the window system (SIDE-79)  */
#endif

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define PROFILE         "profiles/st2026.profile"
#define SCREEN_W        640
#define SCREEN_H        480
#define SLICE           20000
#define MENU_ROW        26      /*  one line of the face, plus its lead  */

/*  The startup -run installs.  The desktop is this loop and nothing else.  */
#define DESKTOP_STARTUP \
    "Display beDisplay. ScheduledControllers restore." \
    " [true] whileTrue: [ScheduledControllers searchForActiveController]"

static st_names     sources;
static int         *source_dialects;

/*  ----------  Standing the image up  ----------  */

static int
build_desktop(void)
{
    st_bootstrap_result res;
    st_boot_init_report init;
    char                err[256];

#ifndef ST_OM_MT
    /*
     *  Bugs07 X-4.  The bootstrap builds images for the 64-bit object
     *  memory only, which is why test_bootstrap and test_image skip under
     *  OM=bb; this one bootstrapped anyway, and a failed bootstrap is a
     *  failed suite (Bugs6 DOCS-8), so `make OM=bb test' could not pass.
     *  Skipped in the same words.  The clipboard checks in main do not
     *  need an image and still run.
     */
    printf("skipped: the bootstrap targets the 64-bit object memory\n");
    return 0;
#endif
    if (!PROFILE_expand(PROFILE, &sources, &source_dialects, err, sizeof err)) {
        printf("skipped: %s\n", err);
        /*  A failed suite under make, which sets ST2026_BIN (Bugs6 DOCS-8).  */
        if (getenv("ST2026_BIN")) {
            ++st_test_checks;
            ++st_test_failures;
        }
        return 0;
    }
    if (BOOT_build_dialects((const char *const *) sources.items,
                            source_dialects, sources.count, &res) != 0) {
        printf("  bootstrap failed: %s\n", res.error);
        if (getenv("ST2026_BIN")) {
            ++st_test_checks;
            ++st_test_failures;
        }
        return 0;
    }
    if (!BOOT_install_display(SCREEN_W, SCREEN_H)) {
        printf("  no display\n");
        return 0;
    }
    BOOT_run_initializers(&init);
    if (!BOOT_install_scheduler(DESKTOP_STARTUP)) {
        printf("  no startup process\n");
        return 0;
    }
    ST_interp_register();
    if (ST_interp_init(err, sizeof err) != 0) {
        printf("  interpreter: %s\n", err);
        return 0;
    }
    printf("  %u classes, %u methods; desktop %dx%d\n",
           res.classes_created, res.methods_compiled, SCREEN_W, SCREEN_H);
    return 1;
}

/*  Let the image run.  Everything here is posted and then waited out.  */
static void
settle(unsigned slices)
{
    while (slices-- && st_vm.running)
        ST_interp_run(SLICE);
}

/*  ----------  Reading the screen  ----------  */

typedef struct { int left, top, right, bottom; long ink; } region;

static region
scan(int x0, int y0, int x1, int y1)
{
    region      r = { -1, -1, -1, -1, 0 };
    gfx_form    form;
    int         x, y;

    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return r;
    if (x1 > form.width)  x1 = form.width;
    if (y1 > form.height) y1 = form.height;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            uint16_t    word = form.bits[(size_t) y * form.raster + (x >> 4)];

            if ((word >> (15 - (x & 15))) & 1) {
                ++r.ink;
                if (r.left < 0 || x < r.left)   r.left = x;
                if (x > r.right)                r.right = x;
                if (r.top < 0 || y < r.top)     r.top = y;
                if (y > r.bottom)               r.bottom = y;
            }
        }
    }
    return r;
}

static region
whole_screen(void)
{
    return scan(0, 0, SCREEN_W, SCREEN_H);
}

/*
 *  A window body is a run of WHITE inside a screen whose background is a
 *  halftone, so it is found by looking for a row with a long unbroken run of
 *  no ink.  Menus are white too, which is why callers say where to look.
 */
static int
longest_clear_run(int y, int x0, int x1, int *start)
{
    gfx_form    form;
    int         x, run = 0, best = 0, best_start = -1;

    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return 0;
    for (x = x0; x < x1 && x < form.width; ++x) {
        uint16_t    word = form.bits[(size_t) y * form.raster + (x >> 4)];

        if (((word >> (15 - (x & 15))) & 1) == 0) {
            if (run++ == 0)
                best_start = x;
            if (run > best) { best = run; *start = best_start; }
        }  else  {
            run = 0;
        }
    }
    return best;
}

/*
 *  A copy of the screen, and what changed since.
 *
 *  This is how a menu is FOUND rather than assumed.  PopUpMenu opens centred
 *  on its current item -- the first one until something has been chosen, and
 *  the chosen one ever after -- so an item's position on screen depends on
 *  the history of the session.  Reasoning about that is how a test comes to
 *  select `close' while believing it selected `frame', which is a mistake
 *  this author made by hand before writing any of this down.
 *
 *  So: photograph the screen, press, and the rectangle that changed is the
 *  menu.  Nothing about its position is predicted.
 */
static uint16_t *
photograph(void)
{
    gfx_form            form;
    static uint16_t    *shot;
    static uint32_t     words;

    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return NULL;
    if (!shot || words != form.words) {
        free(shot);
        shot  = (uint16_t *) malloc((size_t) form.words * sizeof *shot);
        words = form.words;
    }
    if (shot)
        memcpy(shot, form.bits, (size_t) form.words * sizeof *shot);
    return shot;
}

/*
 *  What changed, inside a box.  The box matters: opening a menu also makes
 *  the window under it deemphasize its label and the desktop repaint, and a
 *  whole-screen diff picks all of that up -- which put the release outside
 *  the menu and chose nothing.  A menu opens centred on the cursor, so a
 *  neighbourhood of the press is where to look and nowhere else is.
 */
static region
changed_in(const uint16_t *shot, int x0, int y0, int x1, int y1)
{
    region      r = { -1, -1, -1, -1, 0 };
    gfx_form    form;
    int         x, y;

    if (!shot || !GFX_form_from_oop(GFX_display_form(), &form))
        return r;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > form.width)  x1 = form.width;
    if (y1 > form.height) y1 = form.height;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            size_t      i = (size_t) y * form.raster + (x >> 4);
            unsigned    bit = 15 - (unsigned) (x & 15);

            if (((form.bits[i] >> bit) & 1) != ((shot[i] >> bit) & 1)) {
                ++r.ink;
                if (r.left < 0 || x < r.left)   r.left = x;
                if (x > r.right)                r.right = x;
                if (r.top < 0 || y < r.top)     r.top = y;
                if (y > r.bottom)               r.bottom = y;
            }
        }
    }
    return r;
}

/*
 *  The y of the index'th item in a menu, found by looking at it.
 *
 *  Items cannot be counted off at a fixed row height alone, because a
 *  PopUpMenu draws a rule wherever its `lines:' argument says and that rule
 *  takes vertical space.  Guessing the row height chose `project' while
 *  believing it had chosen `browser'.
 *
 *  Nor can a rule be told from an item by width: the CURRENT item is drawn
 *  inverted, so it too is a band of full-width ink -- and which item that is
 *  depends on what was chosen last, since a menu reopens on its previous
 *  choice.  Height is what separates them.  A rule is two or three rows; an
 *  item is a whole line of the face.
 */
static int
wide_row(int y, int left, int right, int width)
{
    region  row = scan(left, y, right, y + 1);

    return row.left >= 0 && (row.right - row.left + 1) * 10 >= width * 8;
}

static int
menu_item_y(region menu, int index)
{
    int inner_l = menu.left + 3;
    int inner_r = menu.right - 2;
    int inner_w = inner_r - inner_l;
    int y       = menu.top + 2;
    int n       = 0;

    if (inner_w < 8)
        return -1;
    while (y < menu.bottom - 2) {
        int yy = y;

        while (yy < menu.bottom && wide_row(yy, inner_l, inner_r, inner_w))
            ++yy;
        if (yy - y > 0 && yy - y <= 3) {        /*  a rule: no item here  */
            y = yy;
            continue;
        }
        if (n++ == index)
            return y + MENU_ROW / 2;
        y += MENU_ROW;
    }
    return -1;
}

/*
 *  Write the screen out, so a failure here can be looked at instead of
 *  guessed at.  Only called when something has already gone wrong.
 */
static void
dump_screen(const char *why)
{
    gfx_form    form;
    char        path[256];
    FILE       *f;
    int         x, y;

    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return;
    snprintf(path, sizeof path, "%s/%ld-desktop-%s.pbm",
             st_test_dir(), st_test_pid(), why);
    if (!(f = fopen(path, "w")))
        return;
    fprintf(f, "P1\n%d %d\n", form.width, form.height);
    for (y = 0; y < form.height; ++y) {
        for (x = 0; x < form.width; ++x) {
            uint16_t    word = form.bits[(size_t) y * form.raster + (x >> 4)];
            fprintf(f, "%d ", (word >> (15 - (x & 15))) & 1);
        }
        fputc('\n', f);
    }
    fclose(f);
    printf("       screen written to %s\n", path);
}

static region
changed_since(const uint16_t *shot)
{
    return changed_in(shot, 0, 0, SCREEN_W, SCREEN_H);
}

/*  ----------  Posting input  ----------  */

#define BLUE    128
#define YELLOW  129
#define RED     130

static void
move_to(int x, int y)
{
    GFX_inject_mouse(x, y);
    settle(2);
}

static void
press(unsigned button, int x, int y)
{
    move_to(x, y);
    GFX_inject_button(button, 1);
    settle(4);
}

static void
release(unsigned button, int x, int y)
{
    move_to(x, y);
    GFX_inject_button(button, 0);
    settle(8);
}

/*
 *  Press, drag onto an item, release -- the one gesture this interface has.
 *
 *  The item is named by its index from the top of the menu, and the menu is
 *  located by what its appearance changed.  Answers 0 if no menu appeared,
 *  which is itself a finding worth failing on.
 */
static int
choose(unsigned button, int x, int y, int item)
{
    const uint16_t *before = photograph();
    region          menu;
    int             item_y;

    press(button, x, y);
    settle(20);
    /*
     *  A menu is at most a few hundred pixels either way and is centred on
     *  the cursor, so this box contains it and excludes everything else
     *  that repainted.
     */
    menu = changed_in(before, x - 220, y - 260, x + 220, y + 260);
    if (getenv("ST_DESKTOP_DUMP"))
        dump_screen("menu");
    if (menu.top < 0 || menu.bottom - menu.top < MENU_ROW) {
        GFX_inject_button(button, 0);
        settle(20);
        return 0;
    }
    item_y = menu_item_y(menu, item);
    if (getenv("ST_DESKTOP_DUMP"))
        printf("       menu %d..%d x %d..%d, item %d at y=%d\n",
               menu.left, menu.right, menu.top, menu.bottom, item, item_y);
    if (item_y < 0) {
        GFX_inject_button(button, 0);
        settle(20);
        return 0;
    }
    release(button, (menu.left + menu.right) / 2, item_y);
    settle(30);
    return 1;
}

/*  Drag out a rectangle with the red button, which is how a window is placed. */
static void
frame(int x0, int y0, int x1, int y1)
{
    press(RED, x0, y0);
    move_to((x0 + x1) / 2, (y0 + y1) / 2);
    release(RED, x1, y1);
    settle(20);
}

/*  ----------  The scenarios  ----------  */

/*
 *  The menu item offsets are measured from the menu's own geometry rather
 *  than guessed: PopUpMenu opens centred on its CURRENT item, which is the
 *  first one until something has been chosen and the chosen one afterwards.
 *  That is a genuine 1983 behaviour and it caught the author out once, so
 *  the desktop menu is always opened fresh here and the window menu is only
 *  ever used for its first item.
 */
/*
 *  The desktop menu, in order.  Item 1 sits under the cursor when it opens.
 */
enum { M_RESTORE = 0, M_EXIT, M_PROJECT, M_FILELIST, M_BROWSER,
       M_WORKSPACE, M_TRANSCRIPT, M_SYSWORKSPACE, M_SAVE, M_QUIT };

static void
test_the_desktop_comes_up(void)
{
    region  r;

    printf("---- the desktop ----\n");

    settle(60);
    r = whole_screen();
    /*
     *  A bare desktop is the halftone and nothing else: ink everywhere, and
     *  about half of it.  Zero would mean nothing was drawn at all, which is
     *  what a screen the image never learned about looks like.
     */
    ++st_test_checks;
    if (r.ink < (long) SCREEN_W * SCREEN_H / 4) {
        ++st_test_failures;
        printf("  FAIL the desktop drew %ld pixels of %d\n",
               r.ink, SCREEN_W * SCREEN_H);
    }
}

static int open_workspace(int x0, int y0, int x1, int y1);

/*
 *  A window that is opened and closed leaves the screen exactly as it was.
 *
 *  Exactly: not "about right".  The desktop background and Form gray are two
 *  different pieces of code painting the same 50% halftone, and they used to
 *  disagree about its PHASE -- the VM put 0xAAAA on row 0 and
 *  Form class>>initializeMasks puts 0x5555 there.  Both are grey, both have
 *  the same ink count, and the rectangle a window had occupied came back in
 *  the opposite phase and sat there as a patch of visibly different texture.
 *  A count-based check cannot see it; a bit-for-bit one cannot miss it.
 */
static void
test_closing_a_window_restores_the_desktop(void)
{
    const uint16_t *bare;
    region          left_behind;

    printf("---- a closed window leaves no trace ----\n");

    settle(40);
    bare = photograph();
    if (!bare)
        return;
    if (!open_workspace(150, 180, 520, 380))
        return;
    settle(60);
    if (!choose(BLUE, 300, 250, 4)) {           /*  under move frame collapse close  */
        ++st_test_checks; ++st_test_failures;
        printf("  FAIL the window menu did not open\n");
        return;
    }
    settle(120);

    left_behind = changed_since(bare);
    ++st_test_checks;
    if (left_behind.ink != 0) {
        ++st_test_failures;
        printf("  FAIL %ld pixels differ from the bare desktop, x %d..%d "
               "y %d..%d\n", left_behind.ink, left_behind.left,
               left_behind.right, left_behind.top, left_behind.bottom);
        dump_screen("erase");
    }
}

static void
test_the_menu_opens_and_holds(void)
{
    region  before, during, after;

    printf("---- the yellow button raises the system menu ----\n");

    settle(20);
    before = whole_screen();

    /*
     *  Press and HOLD.  The menu must be up while the button is down: a
     *  click puts it up and takes it straight back, which is the single
     *  most common way to conclude this interface is broken.
     */
    press(YELLOW, 300, 120);
    settle(20);
    during = whole_screen();
    ++st_test_checks;
    if (during.ink == before.ink) {
        ++st_test_failures;
        printf("  FAIL no menu appeared while the yellow button was held\n");
    }

    /*  And it comes down again when the button does, choosing nothing.  */
    GFX_inject_button(YELLOW, 0);
    settle(40);
    after = whole_screen();
    ++st_test_checks;
    if (after.ink != before.ink) {
        ++st_test_failures;
        printf("  FAIL the menu did not come down: %ld pixels of ink, "
               "was %ld\n", after.ink, before.ink);
    }
}

/*
 *  Open a window from the menu and place it.  This is two gestures, and the
 *  second one is the part everybody misses: choosing `workspace' ARMS a
 *  window, and the red button then drags out where it goes.
 */
static int
open_workspace(int x0, int y0, int x1, int y1)
{
    if (!choose(YELLOW, 300, 120, M_WORKSPACE)) {
        ++st_test_checks; ++st_test_failures;
        printf("  FAIL the system menu did not open\n");
        return 0;
    }
    settle(40);
    frame(x0, y0, x1, y1);
    settle(60);
    return 1;
}

static void
test_a_workspace_opens_where_it_was_framed(void)
{
    int     start = -1, run;

    printf("---- a window is placed by dragging out its rectangle ----\n");

    open_workspace(120, 200, 480, 400);

    /*
     *  A row through the middle of the frame must be white for most of its
     *  width: that is the window's body, and the halftone it replaced was
     *  not.  Checking the RUN rather than a count is what makes this a
     *  statement about position.
     */
    run = longest_clear_run(300, 0, SCREEN_W, &start);
    ++st_test_checks;
    if (run < 300 || start < 115 || start > 130) {
        ++st_test_failures;
        printf("  FAIL framed 120..480 but the widest clear run on that row "
               "is %d wide starting at %d\n", run, start);
    }
}

static void
test_the_view_answers_the_yellow_button(void)
{
    region  before, during;

    printf("---- a window that is drawn is a window that responds ----\n");

    settle(20);
    before = whole_screen();

    /*
     *  The fault this is written for: the window drawn, perfectly painted,
     *  and every click ignored -- which is what a lost button-release
     *  leaves behind, and what a stale controller rectangle leaves behind.
     *  Both look identical from outside and both fail here.
     */
    press(YELLOW, 300, 300);
    settle(30);
    during = whole_screen();
    ++st_test_checks;
    if (during.ink == before.ink) {
        ++st_test_failures;
        printf("  FAIL the yellow button inside the window did nothing\n");
    }
    GFX_inject_button(YELLOW, 0);
    settle(40);
}

static void
test_typing_reaches_the_window(void)
{
    region  before, after;

    printf("---- the keyboard reaches the window under the pointer ----\n");

    press(RED, 300, 300);
    release(RED, 300, 300);
    settle(30);
    before = scan(120, 200, 480, 400);

    GFX_inject_key('A', 1); GFX_inject_key('A', 0); settle(20);
    GFX_inject_key('B', 1); GFX_inject_key('B', 0); settle(20);
    GFX_inject_key('C', 1); GFX_inject_key('C', 0); settle(30);

    after = scan(120, 200, 480, 400);
    ++st_test_checks;
    if (after.ink <= before.ink) {
        ++st_test_failures;
        printf("  FAIL three keystrokes added %ld pixels to the window\n",
               after.ink - before.ink);
    }
}

/*
 *  The cursor keys, which the Alto keyboard did not have.
 *
 *  Two failures to catch, and they are opposite ones.  Before lib/Keyboard-Map
 *  the arrows never reached the image at all: every SDL keycode above 127
 *  fell off the end of the key branch in display.c.  And a code that DOES
 *  reach the image without a place in the keyboard map decodes to 255,
 *  `unassigned', which is not inert -- ParagraphEditor types it, so the
 *  fix applied by halves would put a box in your text.
 *
 *  Both show as ink, and both are checked without needing to know where
 *  anything is on the screen, by ending each gesture with the caret back
 *  where it started.  Three lefts and three rights type nothing and leave
 *  the caret after the C, so the window must be pixel for pixel what it
 *  was.  Then three lefts, a backspace and three rights: if the arrows
 *  moved the caret it is in front of the A when the backspace arrives,
 *  there is nothing there to delete, and the window is again unchanged.  If
 *  they had been ignored the caret would still have been after the C and
 *  the backspace would have eaten it.
 *
 *  This runs on the workspace the earlier tests opened and typed ABC into.
 */
static void
test_the_cursor_keys_move_the_caret(void)
{
    /*  What display.c sends for them.  lib/Keyboard-Map agrees.  */
    enum { LEFT_KEY = 152, RIGHT_KEY = 153, BACKSPACE_KEY = 8 };
    region  typed, after;
    int     i;

    printf("---- the cursor keys move the caret and type nothing ----\n");

    typed = scan(120, 200, 480, 400);

    for (i = 0; i < 3; ++i) {
        GFX_inject_key(LEFT_KEY, 1); GFX_inject_key(LEFT_KEY, 0); settle(20);
    }
    for (i = 0; i < 3; ++i) {
        GFX_inject_key(RIGHT_KEY, 1); GFX_inject_key(RIGHT_KEY, 0); settle(20);
    }
    settle(30);
    after = scan(120, 200, 480, 400);
    ++st_test_checks;
    if (after.ink != typed.ink) {
        ++st_test_failures;
        printf("  FAIL six cursor keys changed the window by %ld pixels\n",
               after.ink - typed.ink);
    }

    for (i = 0; i < 3; ++i) {
        GFX_inject_key(LEFT_KEY, 1); GFX_inject_key(LEFT_KEY, 0); settle(20);
    }
    GFX_inject_key(BACKSPACE_KEY, 1); GFX_inject_key(BACKSPACE_KEY, 0);
    settle(30);
    for (i = 0; i < 3; ++i) {
        GFX_inject_key(RIGHT_KEY, 1); GFX_inject_key(RIGHT_KEY, 0); settle(20);
    }
    settle(30);
    after = scan(120, 200, 480, 400);
    ++st_test_checks;
    if (after.ink != typed.ink) {
        ++st_test_failures;
        printf("  FAIL a backspace in front of the first character took %ld "
               "pixels\n", typed.ink - after.ink);
    }
}

/*
 *  The rest of the keys a keyboard made since the Alto has: home, end, the
 *  delete that goes forward, and control to widen a step into a word.
 *
 *  Checked the way the arrows above are, by pixels rather than by position:
 *  every gesture here ends with the same three characters and the caret back
 *  where it was, so the window must be bit for bit what it was before.  That
 *  catches both halves of the failure at once -- a key that does nothing and
 *  a key that types a box -- without this test having to know where anything
 *  is on the screen.
 *
 *  A caret is the same shape wherever it stands, so counting ink cannot tell
 *  a caret at the front of the text from one at the end.  These compare the
 *  actual bits, through photograph(), which can.  And a backspace is the
 *  probe that says where the caret really went: at the front of the text it
 *  takes nothing, anywhere else it takes a character, and the difference is
 *  loud.
 *
 *  This runs on the workspace the earlier tests opened, typed ABC into, and
 *  left with the caret after the C.
 */
static void
check_window(const uint16_t *shot, int changed, const char *what)
{
    region  r = changed_in(shot, 120, 200, 480, 400);

    ++st_test_checks;
    if ((r.ink != 0) == (changed != 0))
        return;
    ++st_test_failures;
    printf("  FAIL %s %s the window (%ld pixels)\n", what,
           changed ? "did not change" : "changed", r.ink);
    dump_screen(what);
}

static void
tap(unsigned code)
{
    GFX_inject_key(code, 1);
    GFX_inject_key(code, 0);
    settle(20);
}

/*  The same, with the control key held across it, as a hand would.  */
static void
tap_with_control(unsigned code)
{
    enum { CTRL_KEY = 138 };

    GFX_inject_key(CTRL_KEY, 1);
    settle(5);
    GFX_inject_key(code, 1);
    GFX_inject_key(code, 0);
    settle(20);
    GFX_inject_key(CTRL_KEY, 0);
    settle(20);
}

static void
test_the_editing_keys(void)
{
    /*  What display.c sends for them.  lib/Keyboard-Map agrees.  */
    enum { LEFT_KEY = 152, RIGHT_KEY = 153, HOME_KEY = 156, END_KEY = 157,
           DELETE_KEY = 146, BACKSPACE_KEY = 8, A_KEY = 'A' };
    const uint16_t *typed;
    long            ink;

    printf("---- home, end, control-arrow and delete forward ----\n");

    settle(30);
    ink = scan(120, 200, 480, 400).ink;
    if (!(typed = photograph()))
        return;

    /*
     *  Home and back again types nothing and leaves the caret where it was.
     */
    tap(HOME_KEY);
    tap(END_KEY);
    settle(30);
    check_window(typed, 0, "home-and-end");

    /*
     *  And home really went to the front: a backspace there takes nothing.
     *  Had home been ignored the backspace would have eaten the C.
     */
    tap(HOME_KEY);
    tap(BACKSPACE_KEY);
    tap(END_KEY);
    settle(30);
    check_window(typed, 0, "backspace-after-home");

    /*
     *  Delete at the end of the text has nothing in front of it to take.
     */
    tap(DELETE_KEY);
    settle(30);
    check_window(typed, 0, "delete-past-the-end");

    /*
     *  Control-left is a word and not a character, so from after the C it
     *  lands on the A rather than on the B -- and the backspace takes
     *  nothing again.  Plain left would have left it in the middle.
     */
    tap_with_control(LEFT_KEY);
    tap(BACKSPACE_KEY);
    tap_with_control(RIGHT_KEY);
    settle(30);
    check_window(typed, 0, "backspace-after-control-left");

    /*
     *  Control-home and control-end address the whole text, which on one
     *  line is the same place -- what this checks is that they are not
     *  ignored for having a modifier held, which is how the map used to
     *  answer 255 for anything it did not know.
     */
    tap_with_control(HOME_KEY);
    tap(BACKSPACE_KEY);
    tap_with_control(END_KEY);
    settle(30);
    check_window(typed, 0, "backspace-after-control-home");

    /*
     *  Now the one gesture that must change something: delete forward at the
     *  front takes the A, and the window loses that letter's ink.  Ink and
     *  not pixels, because home moved the caret and that is a change all by
     *  itself -- a key that reached the image and did nothing would pass a
     *  bare change test here.  A caret is the same shape wherever it stands,
     *  so it adds the same ink at either end and cancels out of this.
     */
    tap(HOME_KEY);
    tap(DELETE_KEY);
    settle(30);
    {
        long    after = scan(120, 200, 480, 400).ink;

        ++st_test_checks;
        if (after >= ink) {
            ++st_test_failures;
            printf("  FAIL delete forward left the window %ld pixels of ink, "
                   "was %ld\n", after, ink);
            dump_screen("delete-forward");
        }
    }

    /*
     *  And typing it back and returning to the end restores the window
     *  exactly, which is how we know delete took ONE character and put the
     *  caret where the A had been.
     */
    tap(A_KEY);
    tap(END_KEY);
    settle(30);
    check_window(typed, 0, "retyping-what-delete-took");

    /*
     *  And undo brings back what delete took after the caret has moved
     *  with a key (Bugs09 GUI-5).  The first arrow, Home or End after a
     *  delete ran readKeyboard's preamble, which set the undo to the empty
     *  caret, so the undo from the menu put back nothing and the A stayed
     *  gone.  1983's undo puts what it holds in place of the selection,
     *  wherever that is now -- as it does after the caret is moved with
     *  the mouse -- so the caret goes to the end and back home before it,
     *  two keys that each reset the undo.  Undo selects what it put back;
     *  End collapses that to the caret at the end, where `typed' has it.
     */
    tap(HOME_KEY);
    tap(DELETE_KEY);
    tap(END_KEY);
    tap(HOME_KEY);
    settle(30);
    /*
     *  choose() photographs the screen too, into the one buffer `typed'
     *  points at, so the window as typed is kept aside across it.
     */
    {
        gfx_form    form;
        uint16_t   *kept = NULL;

        if (GFX_form_from_oop(GFX_display_form(), &form)
         && (kept = (uint16_t *) malloc((size_t) form.words * sizeof *kept)))
            memcpy(kept, typed, (size_t) form.words * sizeof *kept);
        if (!kept || !choose(YELLOW, 300, 300, 1)) {
            ++st_test_checks; ++st_test_failures;
            printf("  FAIL the text menu did not open for undo\n");
            free(kept);
            return;
        }
        settle(30);
        tap(END_KEY);
        settle(30);
        check_window(kept, 0, "undo-after-a-caret-move");
        free(kept);
    }
}

/*
 *  How many slots in the heap name an object: every field of every
 *  pointer object, a context's dead stack slots above its stack pointer
 *  among them, since a pop leaves the count where it was.
 */
#ifdef ST_OM_MT
static unsigned long long
slots_naming(st_oop target)
{
    unsigned long long  n = 0;
    uint32_t            limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);
    uint32_t            index;

    for (index = 1; index < limit; ++index) {
        st_oop      p = (st_oop) index << 1;
        uint32_t    i;
        uint32_t    length;

        if (!OM_is_object(p) || !OM_pointer_bit(p))
            continue;
        length = OM_fetch_word_length(p);
        for (i = 0; i < length; ++i)
            if (OM_fetch_pointer(i, p) == target)
                ++n;
    }
    return n;
}
#endif

/*
 *  Bugs11 SIDE-17: after the editing keys the active process was counted
 *  9870 against the 3 a collection rebuilds, and the audit took it for an
 *  increment some input path made with no release.  There is none.  The
 *  count was exactly the slots that named the process and the register:
 *  9,515 of them were the one-slot and two-slot Arrays in which
 *  Mutex>>critical: and Monitor>>critical: keep `me', each held by a
 *  returned context and by the ensure: block that context's dead stack
 *  slot still holds, which points back at it -- a cycle counts cannot
 *  free, the shape test_om_mt's test_collects_cycles is about, which the
 *  collector frees and so leaves out of what it rebuilds.  Every pass of
 *  a workspace's control loop takes such a lock, so it climbs while the
 *  window is open and idle too; before the workspace there was nothing
 *  to climb.  So what is held here is that the counts are exact: the
 *  active process's and the active context's are the slots naming them
 *  and the registers that hold one, which an increment with no release
 *  on any path the keys took would make one too many.  The count that
 *  could not stay exact was the one that came to 2^32, which wrapped
 *  (see OM_COUNT_CEILING and test_om_mt's test_bugs11_side17).
 */
static void
test_the_counts_name_their_holders(void)
{
    st_oop              process = st_vm.active_process;
    st_oop              context = st_vm.active_context;
    unsigned long long  want;

    printf("---- the counts name their holders ----\n");
#ifdef ST_OM_MT
    want = slots_naming(process) + (st_vm.new_process == process);
    want += 1;                  /*  the active-process register  */
    printf("  the active process: counted %u, %llu holders\n",
           OM_count_bits(process), want);
    CHECK_EQ_INT(OM_count_bits(process), want);
    want = slots_naming(context) + 1;   /*  and its register  */
    printf("  the active context: counted %u, %llu holders\n",
           OM_count_bits(context), want);
    CHECK_EQ_INT(OM_count_bits(context), want);
#else
    (void) process;
    (void) context;
    (void) want;
#endif
}

/*
 *  The Browser is the largest thing the interface builds, and the one whose
 *  failure was reported as "I tried to bring a browser up and nothing
 *  happened for a long time" -- which was not slowness but a missing
 *  signal.  Opening it exercises the class list, the four panes and the
 *  whole View tree at once, so it is the broadest single gesture available.
 */
static void
test_a_browser_opens(void)
{
    const uint16_t *before;
    region          drawn;

    printf("---- the browser opens, and it is not empty ----\n");

    before = photograph();
    if (!choose(YELLOW, 320, 60, M_BROWSER)) {
        ++st_test_checks; ++st_test_failures;
        printf("  FAIL the system menu did not open\n");
        return;
    }
    frame(40, 40, 600, 300);
    settle(120);

    drawn = changed_since(before);
    ++st_test_checks;
    if (drawn.left < 0) {
        ++st_test_failures;
        printf("  FAIL choosing browser and framing it changed nothing\n");
        return;
    }
    /*
     *  Not merely changed: FILLED.  A browser is four list panes and a code
     *  pane, so most of the rectangle it was given is now white with text in
     *  it.  An empty frame -- a window that opened and drew nothing -- is a
     *  real failure of this system's history and passes a bare change test.
     */
    {
        int start = -1, run = longest_clear_run(150, 0, SCREEN_W, &start);

        ++st_test_checks;
        if (run < 100) {
            ++st_test_failures;
            printf("  FAIL the browser's widest clear run is only %d\n", run);
        }
    }
    /*  And there is text in the class list: ink inside the top-left pane.  */
    {
        region  pane = scan(45, 60, 200, 140);

        ++st_test_checks;
        if (pane.ink < 100) {
            ++st_test_failures;
            printf("  FAIL the browser's first pane has %ld pixels of text\n",
                   pane.ink);
            dump_screen("browser");
        }
    }
}

/*
 *  The wheel scrolls whatever the pointer is over.
 *
 *  1983 had three buttons and no wheel, so nothing in the image was waiting
 *  to be told about one: the notch is a counter the window fills, and the
 *  controller already running under the pointer reads it at the top of the
 *  activity it was going to do anyway.  Which makes this the test that
 *  matters -- not that a primitive answers a number, but that turning the
 *  wheel over a pane moves that pane.
 *
 *  The browser's category list is the pane with the most in it and the least
 *  room to show it, so it is the one that must move.
 */
static void
test_the_wheel_scrolls_the_view_under_the_pointer(void)
{
    const uint16_t *before;
    region          moved;
    region          returned;

    printf("---- the wheel scrolls the view under the pointer ----\n");

    /*
     *  Into the pane FIRST, and settle before the photograph: taking control
     *  draws the scroll bar, and that is a change this must not mistake for
     *  scrolling.
     */
    move_to(120, 100);
    settle(60);
    before = photograph();
    if (!before)
        return;

    GFX_inject_wheel(-1);               /*  toward the user: further down  */
    settle(60);
    moved = changed_in(before, 45, 60, 200, 140);
    ++st_test_checks;
    if (moved.ink == 0) {
        ++st_test_failures;
        printf("  FAIL a wheel notch changed nothing in the list pane\n");
        dump_screen("wheel");
        return;
    }

    /*
     *  And back.  One notch each way is the same distance in both, so the
     *  pane must return to the pixels it started with -- bit for bit, which
     *  is what tells a scroll that went the right distance from one that
     *  went some distance and came back wrong.
     */
    GFX_inject_wheel(1);
    settle(60);
    returned = changed_in(before, 45, 60, 200, 140);
    ++st_test_checks;
    if (returned.ink != 0) {
        ++st_test_failures;
        printf("  FAIL a notch each way left %ld pixels changed\n",
               returned.ink);
        dump_screen("wheel-back");
    }
}

/*
 *  The window menu, and the item that has to work or nothing can be undone:
 *  close.  The blue button raises it anywhere over a window.
 */
static void
test_the_window_menu_closes_a_window(void)
{
    const uint16_t *before;
    region          gone;

    printf("---- the blue button closes a window ----\n");

    before = photograph();
    /*  under move frame collapse close -- close is the fifth.  */
    if (!choose(BLUE, 300, 150, 4)) {
        ++st_test_checks; ++st_test_failures;
        printf("  FAIL the window menu did not open\n");
        return;
    }
    settle(120);
    gone = changed_since(before);
    ++st_test_checks;
    if (gone.ink < 1000) {
        ++st_test_failures;
        printf("  FAIL close changed only %ld pixels\n", gone.ink);
        dump_screen("close");
    }
}

/*
 *  And the invariant that outlives every gesture above: nothing may be left
 *  believing a button is held.  That is the state a dropped release leaves,
 *  and from it the whole interface is dead while looking perfectly well.
 */
static void
test_no_button_is_left_held(void)
{
    printf("---- no button is left held ----\n");

    ++st_test_checks;
    if (GFX_button_state() != 0) {
        ++st_test_failures;
        printf("  FAIL button state is %d after every gesture completed\n",
               GFX_button_state());
    }
    ++st_test_checks;
    if (GFX_events_dropped() != 0) {
        ++st_test_failures;
        printf("  FAIL %u input events were dropped driving the desktop\n",
               GFX_events_dropped());
    }
}

/*
 *  A process switch asked for by the last bytecode of a slice (Bugs08
 *  GUI-2).
 *
 *  The desktop runs the interpreter in slices and pumps the window between
 *  them, and a slice that ended on a `Processor yield' with a second process
 *  ready used to throw the switch away: the yielding process was parked on
 *  the ready list, the process it nominated was put back beside it, and
 *  the next slice went on running the parked one -- queued and running at
 *  once.  The stock desktop never showed it, having one user process; any
 *  process forked beside it corrupted both within seconds.
 *
 *  Slices of ONE bytecode make every bytecode the last of its slice, so
 *  every yield below lands on the boundary rather than one in however many
 *  the period of the loop beats against 20,000.  Two processes at one
 *  priority on one worker must strictly take turns: each records that it
 *  ran, and counts a turn where it finds its own mark still there -- which
 *  is what running on after a yield that should have switched looks like.
 *  Run last: the doIt takes the place of the desktop's own process, and the
 *  forked loop is left on the ready list when it returns.
 *
 *  The desktop's registers are cleared for the doIt by
 *  ST_interp_clear_registers, which lets go of the counts the active
 *  context, active process and nominated process hold, and keeps this
 *  registered thread's scheduler row.  It was a memset of st_vm, which
 *  dropped the three counts without giving them back, so what they named
 *  was left a count higher than its references until the next
 *  collection, a state no run of the interpreter makes (Bugs11 SIDE-13,
 *  as SIDE-7 was in test_image); here the desktop's process, still held
 *  by Processor's activeProcess field, is held to the count a collection
 *  rebuilds once the registers are cleared.  Before: one more.
 */
static void
test_a_switch_at_the_end_of_a_slice_is_kept(void)
{
    static const char  *source =
        "doIt | last twice |"
        " last := 0. twice := 0."
        " [[true] whileTrue: [last = 1 ifTrue: [twice := twice + 1]."
        "   last := 1. Processor yield]] fork."
        " 1 to: 2000 do: [:i | last = 2 ifTrue: [twice := twice + 1]."
        "   last := 2. Processor yield]."
        " ^twice";
    st_compile_context  ctx;
    st_compile_result   res;
    st_oop              context;
    st_oop              desktop;
    uint64_t            slices = 0;

    printf("---- a switch at the end of a slice is kept ----\n");

    /*
     *  Every count as a collection rebuilds it, so that the check after the
     *  clear below is of the clear alone: the desktop's run before this
     *  leaves its process counted far above what a collection rebuilds --
     *  8096 against 2 when this was written -- every one of them a slot
     *  in garbage only the collector frees, the cycles a returned
     *  Mutex>>critical: leaves (Bugs11 SIDE-17; see
     *  test_the_counts_name_their_holders), and only the next collection
     *  settles it.
     */
    OM_collect();
    memset(&ctx, 0, sizeof ctx);
    ctx.intern_symbol      = BOOT_intern_symbol;
    ctx.make_string        = BOOT_make_string;
    ctx.make_float         = BOOT_make_float;
    ctx.make_large_integer = BOOT_make_large_integer;
    ctx.make_large_integer_digits = BOOT_make_large_integer_digits;
    ctx.make_array         = BOOT_make_array;
    ctx.make_byte_array    = BOOT_make_byte_array;
    ctx.make_method_state  = BOOT_make_method_state;
    ctx.make_character     = BOOT_make_character;
    ctx.lookup_global      = BOOT_lookup_global;
    ctx.dialect            = ST_DIALECT_CLOSURES;
    ++st_test_checks;
    if (COMPILE_method(source, &ctx, &res) != 0) {
        ++st_test_failures;
        printf("  FAIL cannot compile the two processes: %s\n", res.error);
        return;
    }
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      ST_LARGE_CONTEXT_SLOTS);
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, res.method);
    OM_store_pointer(ST_CTX_RECEIVER, context, ST_NIL);
    OM_store_pointer(ST_CTX_IP, context,
                     OM_int_oop((st_int)
                        (BOOT_method_initial_ip(res.method) + 1)));
    OM_store_pointer(ST_CTX_SP, context,
                     OM_int_oop((st_int) ST_header_temporary_count(
                                    OM_fetch_pointer(0, res.method))));
    desktop = st_vm.active_process;
    ST_interp_clear_registers();
    st_vm.active_context = ST_NIL;
    ST_set_active_context(context);
    st_vm.running      = 1;
    st_vm.return_value = ST_NIL;
    if (OM_is_present(desktop)
     && desktop == OM_fetch_pointer(ST_SCHEDULER_ACTIVE_PROCESS,
                                    SCHED_scheduler())) {
        unsigned    kept = OM_count_bits(desktop);
        unsigned    rebuilt;

        OM_collect();
        rebuilt = OM_count_bits(desktop);
        ++st_test_checks;
        if (kept != rebuilt) {
            ++st_test_failures;
            printf("  FAIL Bugs11 SIDE-13: once the registers are cleared "
                   "the desktop's process should be counted as a collection "
                   "rebuilds it: got %u, rebuilt %u\n", kept, rebuilt);
        }
    }  else
        printf("  (the desktop's process is not Processor's active one; "
               "its count is not looked at)\n");
    while (st_vm.running && slices < 2000000) {
        ST_interp_run(1);
        ++slices;
    }
    ++st_test_checks;
    if (st_vm.running) {
        ++st_test_failures;
        printf("  FAIL two yielding processes did not finish in %llu "
               "one-bytecode slices\n", (unsigned long long) slices);
        return;
    }
    ++st_test_checks;
    if (!OM_is_int(st_vm.return_value)
     || OM_int_value(st_vm.return_value) != 0) {
        char    text[64];

        ++st_test_failures;
        ST_print_object(st_vm.return_value, text, sizeof text);
        printf("  FAIL a process ran on after its yield: %s turns out of "
               "4000 were taken twice\n", text);
    }
}

/*
 *  ----------  The input ring from two threads  ----------
 *
 *  Bugs08 GUI-16.  The ring of event words src/gfx/display.c keeps called
 *  itself single producer, single consumer, with a plain head and tail --
 *  but every reader flushes the held pointer position into the ring before
 *  it looks, so the reader writes the tail too, and the held slot is
 *  tested and cleared from both ends.  With the two ends on two threads
 *  that loses and duplicates words.  Here a second thread is the producer,
 *  as the SDL pump would be beside an interpreter elsewhere: a move and
 *  then a press or a release, a hundred thousand times, kept fewer than
 *  sixty-four transitions ahead of the reader so the ring never fills.
 *  The reader must see every transition, alternately down and up, and only
 *  positions the producer could have sent.  The image's input semaphore is
 *  taken off for the run, because a word drained here behind the image's
 *  back would leave it a signal for nothing.
 */
#define RING_TRANSITIONS    100000

static st_atomic_int    ring_consumed;
static st_atomic_int    ring_produced;
static st_atomic_int    ring_abandoned;

static void
ring_producer(void *arg)
{
    int i;

    (void) arg;
    for (i = 0; i < RING_TRANSITIONS; ++i) {
        int64_t deadline = ST_time_monotonic_ns() + 20000000000LL;

        while (i - ST_load_acquire(&ring_consumed) >= 64) {
            if (ST_time_monotonic_ns() > deadline) {
                ST_store_release(&ring_abandoned, 1);
                return;
            }
        }
        GFX_inject_mouse(10 + i % 300, 10 + i % 200);
        GFX_inject_button(RED, i % 2 == 0);
        ST_store_release(&ring_produced, i + 1);
    }
}

static void
test_the_input_ring_takes_two_threads(void)
{
    st_oop      semaphore = SCHED_input_semaphore();
    st_thread   producer;
    unsigned    dropped = GFX_events_dropped();
    int         transitions = 0, misordered = 0, strange = 0, step = 0;
    int64_t     deadline;
    uint16_t    word;

    printf("---- the input ring, filled and drained from two threads ----\n");

    OM_increase_ref(semaphore);
    SCHED_set_input_semaphore(ST_NIL);
    while (GFX_next_event_word(&word))
        ;
    ST_store_release(&ring_consumed, 0);
    ST_store_release(&ring_produced, 0);
    ST_store_release(&ring_abandoned, 0);
    if (ST_thread_create(&producer, ring_producer, NULL) != 0) {
        ++st_test_failures;
        printf("  FAIL cannot start a producer thread\n");
        SCHED_set_input_semaphore(semaphore);
        OM_decrease_ref(semaphore);
        return;
    }
    deadline = ST_time_monotonic_ns() + 60000000000LL;
    while (transitions < RING_TRANSITIONS && !ST_load_acquire(&ring_abandoned)
        && ST_time_monotonic_ns() < deadline) {
        unsigned    type, value;

        if (!GFX_next_event_word(&word))
            continue;
        type  = (unsigned) (word >> ST_EVENT_TYPE_SHIFT);
        value = (unsigned) (word & ST_EVENT_VALUE_MASK);
        /*
         *  Exactly x, y, button for each transition, in that order and
         *  with the values sent: every move is a new place and is flushed
         *  once, by whichever end gets to it first.
         */
        if (step == 0) {
            if (type != ST_EVENT_XLOCATION
             || value != (unsigned) (10 + transitions % 300))
                ++strange;
            step = type == ST_EVENT_XLOCATION ? 1 : 0;
        }  else if (step == 1) {
            if (type != ST_EVENT_YLOCATION
             || value != (unsigned) (10 + transitions % 200))
                ++strange;
            step = type == ST_EVENT_YLOCATION ? 2 : 0;
        }  else  {
            if (type != ST_EVENT_BISTATE_ON && type != ST_EVENT_BISTATE_OFF)
                ++strange;
            step = 0;
        }
        if (type == ST_EVENT_BISTATE_ON || type == ST_EVENT_BISTATE_OFF) {
            if (value != RED
             || (type == ST_EVENT_BISTATE_ON) != (transitions % 2 == 0))
                ++misordered;
            step = 0;
            ST_store_release(&ring_consumed, ++transitions);
        }
    }
    ST_store_release(&ring_consumed, RING_TRANSITIONS);    /*  release it  */
    ST_thread_join(producer);
    while (GFX_next_event_word(&word))
        ;
    SCHED_set_input_semaphore(semaphore);
    OM_decrease_ref(semaphore);

    CHECK_EQ_INT(transitions, RING_TRANSITIONS);
    CHECK_EQ_INT(misordered, 0);
    CHECK_EQ_INT(strange, 0);
    CHECK_EQ_INT((int) (GFX_events_dropped() - dropped), 0);
    if (transitions != RING_TRANSITIONS || misordered || strange)
        printf("  %d of %d transitions read, %d out of order, %d strange "
               "words, %d sent\n", transitions, RING_TRANSITIONS, misordered,
               strange, ST_load_acquire(&ring_produced));
}

/*
 *  ----------  A scripted move made after a warp  ----------
 *
 *  Bugs08 GUI-5.  The image warps the pointer often -- a pop-up menu onto
 *  its marker, a cursor with a different offset onto its hot spot -- and
 *  SDL reports each warp back as a motion event at the next pump, which
 *  handle_mouse_motion snaps to the point asked for and queues.  A move
 *  from -inject goes in between slices, before that pump, so a move made
 *  after a warp and before its echo was undone by the echo, and the image
 *  saw the pointer back at the warp until the script's next move.  Here
 *  the window is opened under SDL's dummy driver, the pointer warped and
 *  then moved by injection, and the pump run: the move has to stand, both
 *  in the position primitive 90 reads and in the last position queued.  A
 *  warp with nothing after it still lands where it was asked to.  Last of
 *  the desktop's tests, as the one that opens a window: under SDL's dummy
 *  driver, with SDL_VIDEODRIVER left set to it, and closed at the end by
 *  GFX_close, which shuts SDL down as well (SDL_Quit).  This said the
 *  window was closed but SDL not shut down, though GFX_close has called
 *  SDL_Quit since it was written (Bugs10 SIDE-83).  Under SDL3 only, as
 *  every check that reads the ring's positions is.
 */
#ifdef ST_HAVE_SDL3
static void
last_queued_position(int *x, int *y)
{
    uint16_t    word;

    *x = *y = -1;
    while (GFX_next_event_word(&word)) {
        unsigned    type = (unsigned) (word >> ST_EVENT_TYPE_SHIFT);

        if (type == ST_EVENT_XLOCATION)
            *x = (int) (word & ST_EVENT_VALUE_MASK);
        else if (type == ST_EVENT_YLOCATION)
            *y = (int) (word & ST_EVENT_VALUE_MASK);
    }
}

/*
 *  Motion and a press from the window system, as the hand makes them: an
 *  event in SDL's queue for the pump to read, not a move from -inject.
 *  They name no window, so SDL_ConvertEventToRenderCoordinates leaves
 *  their place alone and it is the display's own, whatever scale the
 *  dummy window was opened at (Bugs10 SIDE-79).
 */
static void
post_motion_at(float x, float y)
{
    SDL_Event   e;

    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.x = x;
    e.motion.y = y;
    (void) SDL_PushEvent(&e);
}

static void
post_motion(int x, int y)
{
    post_motion_at((float) x, (float) y);
}

static void
post_button(int x, int y, int down)
{
    SDL_Event   e;

    SDL_zero(e);
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = down ? true : false;
    e.button.clicks = 1;
    e.button.x = (float) x;
    e.button.y = (float) y;
    (void) SDL_PushEvent(&e);
}

/*
 *  An event about the window, as the window system sends it: minimized,
 *  hidden, restored or shown, which the dummy driver cannot do to a window
 *  itself (Bugs10 SIDE-82).
 */
static void
post_window_event(Uint32 type)
{
    SDL_Event   e;

    SDL_zero(e);
    e.type = type;
    (void) SDL_PushEvent(&e);
}

/*
 *  Take the newest motion out of SDL's queue and answer it, leaving the
 *  older ones there in their order: the echo of a warp just made, for a
 *  check that wants it still to come, as a window system that echoes
 *  later than the warp would have it, behind the motion read in before
 *  the warp (Bugs10 SIDE-81).  Answers 0 if there was no motion.
 */
static int
take_out_newest_motion(SDL_Event *newest)
{
    SDL_Event   events[16];
    int         n;

    n = SDL_PeepEvents(events, 16, SDL_GETEVENT,
                       SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION);
    if (n <= 0)
        return 0;
    *newest = events[n - 1];
    if (n > 1)
        (void) SDL_PeepEvents(events, n - 1, SDL_ADDEVENT, 0, 0);
    return 1;
}

/*
 *  Take every motion out of SDL's queue, oldest first, and answer how
 *  many: the echoes of warps just made, for a check that wants them still
 *  to come, as X11's are -- the X server sends them and SDL reads them in
 *  at the next pump (Bugs10 SIDE-87).  send_motion puts them back at the
 *  end of the queue, as that pump would read them in.
 */
static int
take_out_motion(SDL_Event *events, int max)
{
    int n = SDL_PeepEvents(events, max, SDL_GETEVENT,
                           SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION);

    return n > 0 ? n : 0;
}

static void
send_motion(SDL_Event *events, int n)
{
    int i;

    for (i = 0; i < n; ++i)
        (void) SDL_PushEvent(&events[i]);
}

/*
 *  A motion of the hand's that the window system has delivered and SDL has
 *  not yet read in -- in the X connection's socket or Xlib's queue, say --
 *  which SDL reads in at its next pump, whoever pumps (Bugs10 SIDE-94).
 *  SDL runs a callback another thread queues with SDL_RunOnMainThread at
 *  the start of every SDL_PumpEvents, and the callback puts the motion in
 *  SDL's queue then; queued from this thread, the main one, it would run
 *  at once.
 */
static int  hand_x;
static int  hand_y;
static int  hand_queued;

static void SDLCALL
read_in_the_hand(void *arg)
{
    (void) arg;
    post_motion(hand_x, hand_y);
}

static void
queue_the_hand(void *arg)
{
    (void) arg;
    hand_queued = SDL_RunOnMainThread(read_in_the_hand, NULL, false) ? 1 : 0;
}

static int
deliver_hand_motion(int x, int y)
{
    st_thread   t;

    hand_x = x;
    hand_y = y;
    hand_queued = 0;
    if (ST_thread_create(&t, queue_the_hand, NULL) != 0)
        return 0;
    ST_thread_join(t);
    return hand_queued;
}

/*  The place the ring says the pointer was at when the button went down.  */
static void
pressed_position(int *x, int *y)
{
    uint16_t    word;
    int         at_x = -1, at_y = -1, pressed = 0;

    *x = *y = -1;
    while (GFX_next_event_word(&word)) {
        unsigned    type = (unsigned) (word >> ST_EVENT_TYPE_SHIFT);

        if (type == ST_EVENT_XLOCATION)
            at_x = (int) (word & ST_EVENT_VALUE_MASK);
        else if (type == ST_EVENT_YLOCATION)
            at_y = (int) (word & ST_EVENT_VALUE_MASK);
        else if (type == ST_EVENT_BISTATE_ON && !pressed) {
            *x = at_x;
            *y = at_y;
            pressed = 1;
        }
    }
}
#endif

/*
 *  Bugs10 SIDE-76: GFX_warp_pointer, primitive 91, stored the place and
 *  noted the echo it would answer in two holds of input_lock, the echo
 *  read back from mouse_x and mouse_y, and GFX_inject_mouse marked an
 *  outstanding echo superseded and stored its move in two holds as well.
 *  A move another thread made between a warp's two holds was taken for
 *  the place the warp would echo, and the echo, coming back at the warp's
 *  place, more than a pixel from that, was queued as the hand's motion
 *  and put the pointer back on the warp over the move made after it; a
 *  warp made between a move's two holds had its echo answered over the
 *  move in the same way.  -run makes both on the one thread that pumps,
 *  and -serve has no window to echo a warp, so it takes two threads here:
 *  this one warps, a second moves the pointer, at once, twenty thousand
 *  times, the warp let go a little later each time so that it falls at
 *  every point of the move, and then the pump runs.  Whichever of the
 *  two stored its place last, the pump must leave the pointer there: the
 *  warp's echo is answered with the warp's place if the warp was last,
 *  and dropped if the move was.  Before: 724, 838 and 807 of the 20,000
 *  left elsewhere in three runs; 570 and 601 with the warp made one hold
 *  and the move left two, and 538 and 550 the other way about; none in
 *  three runs with both made one hold (src/gfx/display.c,
 *  GFX_warp_pointer and GFX_inject_mouse).
 */
#ifdef ST_HAVE_SDL3
#define WARP_RACE_TRIALS    20000

static st_atomic_int    warp_race_go;
static st_atomic_int    warp_race_moved;
static st_atomic_int    warp_race_abandoned;

static void
warp_race_mover(void *arg)
{
    int i;

    (void) arg;
    for (i = 1; i <= WARP_RACE_TRIALS; ++i) {
        int64_t deadline = ST_time_monotonic_ns() + 20000000000LL;

        while (ST_load_acquire(&warp_race_go) < i) {
            if (ST_time_monotonic_ns() > deadline) {
                ST_store_release(&warp_race_abandoned, 1);
                return;
            }
        }
        GFX_inject_mouse(100 + i % 50, 120 + i % 40);
        ST_store_release(&warp_race_moved, i);
    }
}

static void
check_a_warp_and_a_move_at_once(void)
{
    static volatile unsigned    sink;
    st_thread   mover;
    int         undone = 0, trials = 0, i, x, y, px, py;
    unsigned    k;

    ST_store_release(&warp_race_go, 0);
    ST_store_release(&warp_race_moved, 0);
    ST_store_release(&warp_race_abandoned, 0);
    if (ST_thread_create(&mover, warp_race_mover, NULL) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot start a second thread to move the pointer\n");
        return;
    }
    for (i = 1; i <= WARP_RACE_TRIALS; ++i) {
        int64_t deadline = ST_time_monotonic_ns() + 20000000000LL;

        ST_store_release(&warp_race_go, i);
        for (k = 0; k < (unsigned) (i * 7 % 1500); ++k)
            sink = sink + 1;
        GFX_warp_pointer(300 + i % 50, 200 + i % 40);
        while (ST_load_acquire(&warp_race_moved) < i
            && !ST_load_acquire(&warp_race_abandoned)
            && ST_time_monotonic_ns() < deadline)
            ;
        if (ST_load_acquire(&warp_race_moved) < i)
            break;
        GFX_mouse_point(&px, &py);          /*  the place stored last  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        if (x != px || y != py)
            ++undone;
        last_queued_position(&x, &y);
        ++trials;
    }
    ST_store_release(&warp_race_go, WARP_RACE_TRIALS);     /*  release it  */
    ST_thread_join(mover);
    CHECK_EQ_INT(trials, WARP_RACE_TRIALS);
    CHECK_EQ_INT(undone, 0);
    if (undone)
        printf("  %d of %d trials of a warp and a move at once left the"
               " pointer off the place stored last (Bugs10 SIDE-76)\n",
               undone, trials);
}
#endif

/*
 *  Bugs10 SIDE-95: a warp's echo is told by its place in the window's
 *  pixels, less than one of them from the place SDL was given, not by its
 *  place on the display.  The X server warps to the whole pixel of the
 *  window that the place is cut down to, and echoes it there, which worked
 *  back to the display is more than a pixel off wherever the display is
 *  shown below a scale of 1: here a 640x480 display in a 400x300 window,
 *  letterboxed at 0.625 under ST_DISPLAY_FIT=off, as on a real X server,
 *  where a warp to 302,203 came back at the window's 188,126 and a warp to
 *  3,3 at 1,1.  The dummy driver echoes at the place itself, so the test
 *  takes its echo out and sends it back cut down, as X11 does.  Before:
 *  the pointer was left at 300,201 and at 1,1, and after a scripted move
 *  at 300,201 too, the echo taken for the hand's.
 */
#ifdef ST_HAVE_SDL3
static int
open_below_scale_one(int width, int height)
{
    char    err[256];
    int     opened;

    setenv("ST_DISPLAY_FIT", "off", 1);
    setenv("ST_DISPLAY_PRESENTATION", "letterbox", 1);
    setenv("ST_DISPLAY_WINDOW", "400x300", 1);
    opened = GFX_open("test_desktop", width, height, err, sizeof err) == 0;
    unsetenv("ST_DISPLAY_FIT");
    unsetenv("ST_DISPLAY_PRESENTATION");
    unsetenv("ST_DISPLAY_WINDOW");
    if (!opened) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot open a 400x300 dummy window (%s)\n", err);
    }
    return opened;
}

/*  A warp's echo as X11 sends it: SDL's place cut down to a whole pixel.  */
static int
take_out_echo_as_x11(SDL_Event *echo)
{
    if (!take_out_newest_motion(echo))
        return 0;
    echo->motion.x = (float) (int) echo->motion.x;
    echo->motion.y = (float) (int) echo->motion.y;
    return 1;
}

static void
check_echoes_below_scale_one(int width, int height)
{
    SDL_Event   echo;
    int         taken;
    int         x, y;

    printf("---- a warp's echo is told in the window's pixels ----\n");
    if (!open_below_scale_one(width, height))
        return;
    GFX_inject_mouse(50, 50);
    (void) GFX_pump();
    last_queued_position(&x, &y);

    GFX_warp_pointer(302, 203);
    taken = take_out_echo_as_x11(&echo);
    CHECK_EQ_INT(taken, 1);
    CHECK(echo.motion.windowID != 0);       /*  converted, as X11's are  */
    CHECK_EQ_INT((int) echo.motion.x, 188); /*  of 188.75,126.875  */
    CHECK_EQ_INT((int) echo.motion.y, 126);
    if (taken)
        (void) SDL_PushEvent(&echo);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 302);
    CHECK_EQ_INT(y, 203);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 302);
    CHECK_EQ_INT(y, 203);

    GFX_warp_pointer(3, 3);
    taken = take_out_echo_as_x11(&echo);
    CHECK_EQ_INT(taken, 1);
    if (taken)
        (void) SDL_PushEvent(&echo);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 3);
    CHECK_EQ_INT(y, 3);

    GFX_warp_pointer(302, 203);
    taken = take_out_echo_as_x11(&echo);
    CHECK_EQ_INT(taken, 1);
    GFX_inject_mouse(100, 120);
    if (taken)
        (void) SDL_PushEvent(&echo);        /*  after the move  */
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, 120);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, 120);

    GFX_close();
}

/*
 *  Bugs10 SIDE-96: below a scale of 1, a report of the pointer where a warp
 *  left it, a pump after the warp's echo, is no move, and a press there is
 *  read at the warp's place.  A Wayland compositor's motion comes at its
 *  24.8 fixed point, which can stand a 256th of a pixel short of the place
 *  SDL posted: worked back to the display, that is a pixel short of the
 *  warp's place.  Before: a press there, and the compositor's motion after
 *  another warp to the place, each left the pointer at 301,202.
 */
static int
warp_and_keep_the_echo(int x, int y, SDL_Event *echo)
{
    int taken;

    GFX_warp_pointer(x, y);
    taken = take_out_newest_motion(echo);
    if (taken)
        (void) SDL_PushEvent(echo);         /*  SDL's echo, kept  */
    (void) GFX_pump();
    echo->motion.x -= 1.0f / 256.0f;        /*  the compositor's place  */
    echo->motion.y -= 1.0f / 256.0f;
    return taken;
}

static void
check_a_warp_rests_below_scale_one(int width, int height)
{
    SDL_Event   echo;
    SDL_Event   press;
    int         taken;
    int         x, y;

    printf("---- the pointer reported where a warp left it is no move ----\n");
    if (!open_below_scale_one(width, height))
        return;
    GFX_inject_mouse(50, 50);
    (void) GFX_pump();
    last_queued_position(&x, &y);

    taken = warp_and_keep_the_echo(302, 203, &echo);
    CHECK_EQ_INT(taken, 1);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 302);
    CHECK_EQ_INT(y, 203);
    SDL_zero(press);
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.windowID = echo.motion.windowID;
    press.button.button = SDL_BUTTON_LEFT;
    press.button.down = true;
    press.button.clicks = 1;
    press.button.x = echo.motion.x;
    press.button.y = echo.motion.y;
    (void) SDL_PushEvent(&press);
    press.type = SDL_EVENT_MOUSE_BUTTON_UP;
    press.button.down = false;
    (void) SDL_PushEvent(&press);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 302);
    CHECK_EQ_INT(y, 203);
    last_queued_position(&x, &y);

    taken = warp_and_keep_the_echo(302, 203, &echo);
    CHECK_EQ_INT(taken, 1);
    last_queued_position(&x, &y);
    if (taken)
        (void) SDL_PushEvent(&echo);        /*  a pump after the echo  */
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 302);
    CHECK_EQ_INT(y, 203);

    GFX_close();
}
#endif

static void
test_a_scripted_move_outlasts_a_warp(void)
{
#ifdef ST_HAVE_SDL3
    st_oop      semaphore = SCHED_input_semaphore();
    gfx_form    form;
    char        err[256];
    int         x, y;

    printf("---- a scripted move made after a warp stands ----\n");
    if (!GFX_form_from_oop(GFX_display_form(), &form)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL no display Form to open a window on\n");
        return;
    }
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    if (GFX_open("test_desktop", form.width, form.height, err, sizeof err)
            != 0) {
        printf("  skipped: no dummy window (%s)\n", err);
        return;
    }
    OM_increase_ref(semaphore);
    SCHED_set_input_semaphore(ST_NIL);

    GFX_inject_mouse(50, 50);
    (void) GFX_pump();
    last_queued_position(&x, &y);

    GFX_warp_pointer(300, 200);
    GFX_inject_mouse(100, 120);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, 120);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, 120);

    GFX_warp_pointer(200, 150);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 200);
    CHECK_EQ_INT(y, 150);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 200);
    CHECK_EQ_INT(y, 150);

    /*
     *  Bugs10 SIDE-68: several warps in one slice, and the move after them
     *  stands too.  Every warp is echoed, to the place the pointer is at as
     *  readily as to a new one, and a loop that warps on every pass --
     *  Rectangle class>>fromUser: put the pointer on its grid point each
     *  time round while it waited for the press -- leaves an echo for each.
     *  Only the first was dropped, and the second put the pointer back:
     *  three warps to 300,200 and a move to 140,160 left it at 300,200, and
     *  warps to 300,200, 300,200 and 310,210 left it at 310,210, the first
     *  echo not being within a pixel of the last warp's place.  The move
     *  throws away the motion queued before it now (drop_queued_motion).
     */
    GFX_warp_pointer(300, 200);
    GFX_warp_pointer(300, 200);
    GFX_warp_pointer(300, 200);
    GFX_inject_mouse(140, 160);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 140);
    CHECK_EQ_INT(y, 160);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 140);
    CHECK_EQ_INT(y, 160);

    GFX_warp_pointer(300, 200);
    GFX_warp_pointer(300, 200);
    GFX_warp_pointer(310, 210);
    GFX_inject_mouse(150, 170);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 150);
    CHECK_EQ_INT(y, 170);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 150);
    CHECK_EQ_INT(y, 170);

    /*
     *  Bugs10 SIDE-71: primitive 216's move by a difference, which
     *  InputSensor>>currentCursor: makes when a cursor of another offset
     *  is shown, goes from where the pointer is when it is made -- a move
     *  made before it is carried along, not put back -- through the same
     *  warp as primitive 91, so its echo is answered and a move after it
     *  stands; and it stops at the display's edge as a warp does.
     *  test_image's SIDE-71 check has the race it closes.
     */
    GFX_inject_mouse(200, 150);
    GFX_move_pointer_by(-7, -7);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 193);
    CHECK_EQ_INT(y, 143);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 193);
    CHECK_EQ_INT(y, 143);
    GFX_move_pointer_by(7, 7);
    GFX_inject_mouse(160, 180);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 160);
    CHECK_EQ_INT(y, 180);
    GFX_inject_mouse(3, 4);
    GFX_move_pointer_by(-14, -14);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 0);
    CHECK_EQ_INT(y, 0);

    /*
     *  Bugs10 SIDE-72: primitive 217's snap to a grid, which
     *  Cursor>>showGridded: makes, grids the cursor point -- the pointer
     *  less the offset -- from where the pointer is when it is made, with
     *  Point>>grid:'s arithmetic: the nearest multiple, a half going away
     *  from zero, and 0 for a component of 0.  It warps through primitive
     *  91's warp, so the place is queued; it does not warp a pointer on its
     *  grid point already, nor one at the display's edge whose grid point
     *  is past it, so nothing is queued for either.  test_image's SIDE-72
     *  check has the race it closes.
     */
    GFX_inject_mouse(113, 111);
    GFX_grid_pointer(40, 40, 0, 0);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 120);
    CHECK_EQ_INT(y, 120);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 120);
    CHECK_EQ_INT(y, 120);
    GFX_inject_mouse(113, 111);
    GFX_grid_pointer(40, 40, -7, -7);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 113);
    CHECK_EQ_INT(y, 113);
    GFX_inject_mouse(100, 60);
    GFX_grid_pointer(40, 0, 0, 0);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 120);
    CHECK_EQ_INT(y, 0);
    GFX_inject_mouse(160, 200);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    GFX_grid_pointer(40, 40, 0, 0);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 160);
    CHECK_EQ_INT(y, 200);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, -1);
    CHECK_EQ_INT(y, -1);
    GFX_inject_mouse(form.width - 1, 100);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    GFX_grid_pointer(form.width, 1, 0, 0);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, form.width - 1);
    CHECK_EQ_INT(y, 100);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, -1);
    CHECK_EQ_INT(y, -1);

    /*
     *  Bugs10 SIDE-79: a scripted move that throws a warp's echo away
     *  forgets the echo with it.  GFX_inject_mouse threw the echo out of
     *  SDL's queue (drop_queued_motion, SIDE-68) and marked it superseded,
     *  but left it outstanding, so the hand's next motion within a pixel of
     *  the warp's place was taken for it and dropped, and a press there,
     *  whose place goes through the same handler, was taken at the move's
     *  place: before, the motion to 301,199 left the pointer at 100,120
     *  with nothing queued, and the press at 300,201 was read at 100,120.
     *  An echo that was not in the queue to be thrown away -- one a window
     *  system sends later than the warp -- is still to come, and still
     *  dropped when it comes: the test takes the echo out of the queue
     *  itself before the move, as such a driver would not yet have put it
     *  there, and sends it after, at the pump after the move, as X11 does.
     *  It sent it a pump later than that, which X11 never does, and an
     *  echo is awaited only until the end of the first pump after its warp
     *  now (Bugs10 SIDE-88, below), a motion after that being the hand's.
     */
    GFX_inject_mouse(50, 50);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    GFX_warp_pointer(300, 200);
    GFX_inject_mouse(100, 120);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    post_motion(301, 199);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);

    GFX_warp_pointer(300, 200);
    GFX_inject_mouse(100, 120);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    post_button(300, 201, 1);
    post_button(300, 201, 0);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 300);
    CHECK_EQ_INT(y, 201);
    pressed_position(&x, &y);
    CHECK_EQ_INT(x, 300);
    CHECK_EQ_INT(y, 201);

    GFX_warp_pointer(300, 200);
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);     /*  not sent yet  */
    GFX_inject_mouse(100, 120);
    post_motion(300, 200);                      /*  sent late  */
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, 120);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, 120);
    post_motion(301, 199);                      /*  and the hand after it  */
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);

    /*
     *  Bugs10 SIDE-81: a motion of the hand's that a scripted move throws
     *  away within a pixel of the last warp's place is not taken for the
     *  warp's echo when it was in SDL's queue before the warp was made.
     *  The move forgot the echo for any such motion, so the echo, coming
     *  after the move from a window system that sends it later than the
     *  warp, was taken for the hand's own and put the pointer back on the
     *  warp over the move.  Here the hand's motion to 301,199 is in the
     *  queue before the warp, as SDL reads it in when something pumps
     *  during a slice, and the warp's echo is taken out of the queue
     *  behind it and sent after the move, as X11's comes at the next pump:
     *  before, the pointer was left at 300,200, that place queued; the move
     *  has to stand, the last place queued its own.  A motion the window
     *  system delivers after the warp may still be its echo and is still
     *  taken for it.  The echo is sent at the pump after the move, as
     *  X11's comes; it was sent a pump later, which the wait no longer
     *  outlasts (Bugs10 SIDE-88, below).
     */
    {
        SDL_Event   echo;
        int         taken;

        GFX_inject_mouse(50, 50);
        (void) GFX_pump();
        last_queued_position(&x, &y);
        post_motion(301, 199);                  /*  the hand's, read in  */
        GFX_warp_pointer(300, 200);
        taken = take_out_newest_motion(&echo);  /*  the echo, not sent  */
        CHECK_EQ_INT(taken, 1);
        GFX_inject_mouse(100, 120);
        if (taken)
            (void) SDL_PushEvent(&echo);        /*  sent late  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
        post_motion(301, 199);                  /*  and the hand after it  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 301);
        CHECK_EQ_INT(y, 199);
    }

    /*
     *  Bugs10 SIDE-82: an echo still outstanding when the window is
     *  minimized or hidden is forgotten.  SDL neither warps nor echoes for
     *  a window it has as minimized, and X11 sends no motion to a window
     *  it has unmapped, so a warp made as the window left the screen got
     *  no echo, and the echo was waited for until the next motion: before,
     *  the hand's motion to 301,199 once the window was back was snapped
     *  to the warp at 300,200, and after a scripted move, dropped.  The
     *  dummy driver can neither minimize a window nor leave a warp
     *  unechoed, so the test takes the echo out of the queue and sends the
     *  window's events itself; a warp made while SDL has the window
     *  minimized, which is not waited for at all, cannot be made under it.
     */
    GFX_inject_mouse(50, 50);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    GFX_warp_pointer(300, 200);
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);     /*  no echo  */
    post_window_event(SDL_EVENT_WINDOW_MINIMIZED);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    post_window_event(SDL_EVENT_WINDOW_RESTORED);
    post_motion(301, 199);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);

    GFX_warp_pointer(300, 200);
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);     /*  no echo  */
    post_window_event(SDL_EVENT_WINDOW_HIDDEN);
    GFX_inject_mouse(100, 120);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    post_window_event(SDL_EVENT_WINDOW_SHOWN);
    post_motion(301, 199);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 199);

    /*
     *  Bugs10 SIDE-87: the echo of every warp is awaited, not only the
     *  last's, and a motion of the hand's ends no wait.  X11 sends the
     *  echoes from the X server, and SDL reads them in at the pump after a
     *  scripted move, so the test takes them out of the queue before the
     *  move and sends them after it.  Before: three warps and a move to
     *  100,120 left the pointer at 300,200, the first echo, being more
     *  than a pixel from the last warp's place, taken for the hand's and
     *  ending the wait, and the other two after it; the hand's motion to
     *  150,160 ahead of a late echo ended the wait for it, and the echo put
     *  the pointer back on 300,200; a newer warp's echo coming back a
     *  pixel off, as at a fractional scale, after an older warp's, was not
     *  answered with the place asked for, the older echo having ended the
     *  wait, and left the pointer at 299,199; and a press at 300,201 after
     *  a move, with a warp's echo still to come, was read at the move's
     *  place, the pointer then put back on 300,200 by the echo.  The newer
     *  echo comes back half a pixel of the window off, at 299.5,199.5,
     *  which is a pixel off on the display, as X11 cuts a warp's place
     *  down: it came a whole pixel off, which in this window, at a scale of
     *  1, no echo is, an echo being told in the window's pixels (Bugs10
     *  SIDE-95, below).
     */
    {
        SDL_Event   echoes[16];
        int         n;

        GFX_inject_mouse(50, 50);
        (void) GFX_pump();
        last_queued_position(&x, &y);
        GFX_warp_pointer(200, 150);
        GFX_warp_pointer(250, 170);
        GFX_warp_pointer(300, 200);
        n = take_out_motion(echoes, 16);        /*  not sent yet  */
        CHECK_EQ_INT(n, 3);
        GFX_inject_mouse(100, 120);
        send_motion(echoes, n);                 /*  sent at the pump  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);

        GFX_warp_pointer(300, 200);
        n = take_out_motion(echoes, 16);        /*  not sent yet  */
        CHECK_EQ_INT(n, 1);
        GFX_inject_mouse(100, 120);
        post_motion(150, 160);                  /*  the hand's  */
        send_motion(echoes, n);                 /*  and the echo after it  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 150);
        CHECK_EQ_INT(y, 160);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 150);
        CHECK_EQ_INT(y, 160);

        GFX_warp_pointer(200, 150);
        GFX_warp_pointer(300, 200);
        n = take_out_motion(echoes, 16);
        CHECK_EQ_INT(n, 2);
        post_motion(200, 150);                  /*  the older warp's echo  */
        post_motion_at(299.5f, 199.5f);         /*  the newer's, cut down  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 300);
        CHECK_EQ_INT(y, 200);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 300);
        CHECK_EQ_INT(y, 200);

        GFX_warp_pointer(310, 210);
        n = take_out_motion(echoes, 16);        /*  not sent yet  */
        CHECK_EQ_INT(n, 1);
        GFX_inject_mouse(100, 120);
        post_button(310, 211, 1);               /*  the hand presses  */
        post_button(310, 211, 0);
        send_motion(echoes, n);                 /*  and the echo comes  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 310);
        CHECK_EQ_INT(y, 211);
        pressed_position(&x, &y);
        CHECK_EQ_INT(x, 310);
        CHECK_EQ_INT(y, 211);
    }

    /*
     *  Bugs10 SIDE-88: the wait for a warp's echo ends with the first pump
     *  after the warp, by when SDL has put every echo it will in its queue
     *  -- as it warps, or under X11 from the X server at that pump -- so a
     *  warp that gets none is not waited for after.  Wayland does not warp
     *  a pointer that is not over the window, nor Windows during a click on
     *  the title bar, and SDL echoes neither; the dummy driver echoes every
     *  warp, so the test takes the echo out of the queue.  Before: the
     *  hand's motion to 301,199 a pump later was snapped to the warp at
     *  300,200, or, after a scripted move, dropped.  And of two warps to one
     *  place before a pump, X11's second echo is dropped by SDL as no
     *  change from the first, so only one comes back: the hand's motion to
     *  301,199 a pump later lands there (which held before as well, the one
     *  echo ending the wait for the last warp's).
     */
    {
        SDL_Event   echoes[16];
        int         n;

        GFX_warp_pointer(300, 200);
        SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION); /*  no echo  */
        (void) GFX_pump();
        last_queued_position(&x, &y);
        post_motion(301, 199);
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 301);
        CHECK_EQ_INT(y, 199);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 301);
        CHECK_EQ_INT(y, 199);

        GFX_warp_pointer(300, 200);
        SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION); /*  no echo  */
        GFX_inject_mouse(100, 120);
        (void) GFX_pump();
        last_queued_position(&x, &y);
        post_motion(301, 199);
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 301);
        CHECK_EQ_INT(y, 199);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 301);
        CHECK_EQ_INT(y, 199);

        GFX_warp_pointer(300, 200);
        GFX_warp_pointer(300, 200);
        n = take_out_motion(echoes, 16);
        CHECK_EQ_INT(n, 2);
        if (n > 0)
            send_motion(echoes, 1);             /*  X11 sends one of two  */
        (void) GFX_pump();
        last_queued_position(&x, &y);
        post_motion(301, 199);
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 301);
        CHECK_EQ_INT(y, 199);
    }

    /*
     *  Bugs10 SIDE-94: a scripted move reads in what the window system has
     *  delivered before it throws the queued motion away.  It threw away
     *  only what SDL had read in, so a motion of the hand's still in the X
     *  connection's socket or Xlib's queue was read in at the pump after
     *  the move and put the pointer back where the hand had been; on a real
     *  X server SDL_FlushEvent left such a motion and the next
     *  SDL_PumpEvents brought it in.  Here the hand's motion to 150,160 is
     *  delivered for SDL to read in at its next pump, as X11's is: before,
     *  the pointer was left at 150,160, that place queued last.
     */
    {
        int delivered;

        GFX_inject_mouse(50, 50);
        (void) GFX_pump();
        last_queued_position(&x, &y);
        delivered = deliver_hand_motion(150, 160);
        CHECK_EQ_INT(delivered, 1);
        GFX_inject_mouse(100, 120);
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
    }

    /*
     *  Bugs10 SIDE-96: a motion less than a pixel of the window from where
     *  the newest warp left the pointer, while nothing has been seen to take
     *  the pointer from there, is no move.  A Wayland compositor may send a
     *  motion of its own at the warp's place after SDL's echo, later than
     *  the wait for the echo lasts: before, after a scripted move to
     *  100,120, it put the pointer back on 300,200.  The hand's motion away
     *  and back to the place is the hand's, and so is a motion there after
     *  the pointer has left the window and come back into it.
     */
    {
        GFX_inject_mouse(50, 50);
        (void) GFX_pump();
        GFX_warp_pointer(300, 200);
        (void) GFX_pump();                      /*  SDL's echo  */
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 300);
        CHECK_EQ_INT(y, 200);
        GFX_inject_mouse(100, 120);
        (void) GFX_pump();
        last_queued_position(&x, &y);
        post_motion(300, 200);                  /*  the compositor's  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 100);
        CHECK_EQ_INT(y, 120);
        last_queued_position(&x, &y);
        CHECK_EQ_INT(x, -1);                    /*  nothing queued  */
        CHECK_EQ_INT(y, -1);

        post_motion(150, 160);                  /*  the hand's  */
        post_motion(300, 200);                  /*  and back  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 300);
        CHECK_EQ_INT(y, 200);

        GFX_warp_pointer(310, 210);
        (void) GFX_pump();
        GFX_inject_mouse(100, 120);
        (void) GFX_pump();
        last_queued_position(&x, &y);
        post_window_event(SDL_EVENT_WINDOW_MOUSE_LEAVE);
        post_window_event(SDL_EVENT_WINDOW_MOUSE_ENTER);
        post_motion(310, 210);                  /*  back in, there  */
        (void) GFX_pump();
        GFX_mouse_point(&x, &y);
        CHECK_EQ_INT(x, 310);
        CHECK_EQ_INT(y, 210);
    }

    check_a_warp_and_a_move_at_once();

    /*
     *  Bugs10 SIDE-79: and closing the window forgets an echo still to
     *  come, which SDL_Quit throws away with the rest of SDL's queue.  A
     *  warp made just before the close left its echo outstanding, and the
     *  first motion within a pixel of it in a window opened after was taken
     *  for it: before, the motion to 301,201 was snapped to 300,200.
     */
    GFX_inject_mouse(50, 50);
    (void) GFX_pump();
    last_queued_position(&x, &y);
    GFX_warp_pointer(300, 200);
    GFX_close();
    if (GFX_open("test_desktop", form.width, form.height, err, sizeof err)
            != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot open the dummy window again (%s)\n", err);
        SCHED_set_input_semaphore(semaphore);
        OM_decrease_ref(semaphore);
        return;
    }
    (void) GFX_pump();
    last_queued_position(&x, &y);
    post_motion(301, 201);
    (void) GFX_pump();
    GFX_mouse_point(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 201);
    last_queued_position(&x, &y);
    CHECK_EQ_INT(x, 301);
    CHECK_EQ_INT(y, 201);

    GFX_close();
    check_echoes_below_scale_one(form.width, form.height);
    check_a_warp_rests_below_scale_one(form.width, form.height);
    SCHED_set_input_semaphore(semaphore);
    OM_decrease_ref(semaphore);
#endif
}

/*
 *  Bugs10 SIDE-123: where the desktop's loops wait for input, a move of the
 *  hand is put into the stream by the pump that saw it, so a loop waiting
 *  for the next word -- a menu following its button, a bit editor painting
 *  -- goes round for it, rather than at the end of its frame of 16 ms, a
 *  bit editor's stroke being sampled sixty times a second.  Where they
 *  poll the move is held as it always was, until a transition or a read
 *  takes it; and a warp of the image's own wakes nothing, or a loop that
 *  warps each pass would wake itself.  GFX_words_queued counts the stream
 *  without putting the held move into it.  Before: 0 words after the move
 *  where the loops wait, as where they poll.
 */
static void
test_a_move_is_a_word_where_the_desktop_waits(void)
{
#ifdef ST_HAVE_SDL3
    st_oop      semaphore = SCHED_input_semaphore();
    gfx_form    form;
    char        err[256];
    uint16_t    word;
    uint16_t    second;

    printf("---- a move is a word where the desktop waits for one ----\n");
    if (!GFX_form_from_oop(GFX_display_form(), &form)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL no display Form to open a window on\n");
        return;
    }
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    if (GFX_open("test_desktop", form.width, form.height, err, sizeof err)
            != 0) {
        printf("  skipped: no dummy window (%s)\n", err);
        return;
    }
    OM_increase_ref(semaphore);
    SCHED_set_input_semaphore(ST_NIL);
    (void) GFX_pump();
    while (GFX_next_event_word(&word))
        ;

    /*  Polling, as under -inject: the move is held.  */
    GFX_set_desktop_may_wait(0);
    post_motion(100, 100);
    (void) GFX_pump();
    CHECK_EQ_INT((int) GFX_words_queued(), 0);
    while (GFX_next_event_word(&word))
        ;

    /*  Waiting: the move is a pair of words, its place.  */
    GFX_set_desktop_may_wait(1);
    post_motion(140, 120);
    (void) GFX_pump();
    CHECK_EQ_INT((int) GFX_words_queued(), 2);
    CHECK(GFX_peek_event_word(0, &word) && GFX_peek_event_word(1, &second));
    CHECK_EQ_INT((int) (word >> ST_EVENT_TYPE_SHIFT), ST_EVENT_XLOCATION);
    CHECK_EQ_INT((int) (word & ST_EVENT_VALUE_MASK), 140);
    CHECK_EQ_INT((int) (second >> ST_EVENT_TYPE_SHIFT), ST_EVENT_YLOCATION);
    CHECK_EQ_INT((int) (second & ST_EVENT_VALUE_MASK), 120);
    while (GFX_next_event_word(&word))
        ;

    /*  A pump that saw no move puts nothing there, nor does a warp.  */
    (void) GFX_pump();
    CHECK_EQ_INT((int) GFX_words_queued(), 0);
    GFX_warp_pointer(200, 150);
    (void) GFX_pump();
    (void) GFX_pump();
    CHECK_EQ_INT((int) GFX_words_queued(), 0);
    while (GFX_next_event_word(&word))
        ;

    GFX_set_desktop_may_wait(0);
    GFX_close();
    SCHED_set_input_semaphore(semaphore);
    OM_decrease_ref(semaphore);
#endif
}

int
main(void)
{
    ST_TEST_BEGIN("desktop");

    /*
     *  The clipboard with no window, which is this test's condition under
     *  both builds: `nothing there' -- NULL to read, -1 to set -- and the
     *  primitive above them answers nil and false.  The real clipboard
     *  needs a window and a person.
     */
    CHECK(GFX_clipboard_text() == NULL);
    CHECK_EQ_INT(GFX_clipboard_set("anything"), -1);

    if (!build_desktop())
        return ST_TEST_END();

    test_the_input_ring_takes_two_threads();
    test_the_desktop_comes_up();
    test_the_menu_opens_and_holds();
    test_a_workspace_opens_where_it_was_framed();
    test_the_view_answers_the_yellow_button();
    test_typing_reaches_the_window();
    test_the_cursor_keys_move_the_caret();
    test_the_editing_keys();
    test_the_counts_name_their_holders();
    test_a_browser_opens();
    test_the_wheel_scrolls_the_view_under_the_pointer();
    test_the_window_menu_closes_a_window();
    test_closing_a_window_restores_the_desktop();
    test_no_button_is_left_held();
    test_a_switch_at_the_end_of_a_slice_is_kept();
    test_a_scripted_move_outlasts_a_warp();
    test_a_move_is_a_word_where_the_desktop_waits();

    return ST_TEST_END();
}
