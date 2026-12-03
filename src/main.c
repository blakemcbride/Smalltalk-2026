/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Driver.  For now it loads an image and reports on it, which is how the
 *  object memory gets cross-checked against the Xerox reference dumps.  It
 *  grows into the real entry point: worker pool startup and the SDL3
 *  main-thread pump.
 */

#include "st_port.h"
#include "om.h"
#include "census.h"

#include <sys/stat.h>
#include "interp.h"
#include "gfx.h"
#include "font.h"
#include "st_sched.h"
#include "finalize.h"
#include "worker.h"
#include "prim.h"
#include "st_socket.h"
#include "st_odbc.h"
#include "st_atomic.h"
#include "bootstrap.h"
#include "profile.h"

/*
 *  The dialect an expression is compiled in: -eval, -startup and every
 *  doctest.
 *
 *  Not a switch.  Which dialect a package is written in is its profile's
 *  #dialect to say, and an expression compiled after the image is built is
 *  compiled the way the image was -- see the bootstrap arm below, which is
 *  the only thing that sets this.
 */
static int  eval_dialect = ST_DIALECT_BLUE_BOOK;

#define EVAL_BYTECODE_BUDGET    UINT64_C(200000000)

/*
 *  How long one evaluation may run.
 *
 *  Generous by default, because -eval is given whole programs.  The doctest
 *  runner lowers it a hundredfold: an example written in a method comment
 *  to show what the method does is not a computation, and one that does not
 *  answer inside a couple of million bytecodes has hit something that does
 *  not terminate here.  Left at the default, fifteen hundred of them spend
 *  four seconds each discovering that.  The -tests runner raises it, for
 *  the opposite reason again: a profile's whole suite is one expression.
 */
static uint64_t evaluate_budget = EVAL_BYTECODE_BUDGET;
#include "compiler.h"
#include "chunk.h"
#include "survey.h"
#include "doctest.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <limits.h>
#include <errno.h>
#ifndef ST_WINDOWS
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#endif

/*
 *  SDL3 dropped the static SDLmain library: the translation unit holding
 *  main() includes this header instead.  It matters most on macOS, where SDL
 *  has to be the one that stands up the Cocoa run loop on the thread that
 *  entered main() -- that thread and no other can own the window.
 */
#ifdef ST_HAVE_SDL3
#include <SDL3/SDL_main.h>
#endif

#define ST_VERSION      "1.3"

#if defined(ST_OM_BB)
#define ST_OM_NAME      "bb (16-bit Blue Book, validation harness)"
#elif defined(ST_OM_MT)
#define ST_OM_NAME      "mt (64-bit threaded)"
#else
#define ST_OM_NAME      "none configured"
#endif

/*
 *  Sanitizer builds say so.
 *
 *  A TSAN binary interprets some fifty times slower than a plain one, and
 *  the difference between "this system is slow" and "this binary is
 *  instrumented" is otherwise invisible: same name, same size to the eye,
 *  same version line.
 */
#if defined(__SANITIZE_THREAD__)
#define ST_SANITIZER    "thread sanitizer -- MUCH slower than a plain build"
#elif defined(__SANITIZE_ADDRESS__)
#define ST_SANITIZER    "address sanitizer -- much slower than a plain build"
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define ST_SANITIZER    "thread sanitizer -- MUCH slower than a plain build"
#elif __has_feature(address_sanitizer)
#define ST_SANITIZER    "address sanitizer -- much slower than a plain build"
#endif
#endif

static int  do_disasm(const char *path, const char *class_name,
                      const char *selector);

static void
usage(const char *argv0)
{
    printf("usage: %s [options]\n", argv0);
    printf("\n");
    printf("  -version              print version and build configuration\n");
    printf("  -bootstrap <a.st...> [-profile p] [-manifest f] [-o image]\n");
    printf("                       [-eval expr] [-startup expr]\n");
    printf("                        build an image from source, a file named\n");
    printf("                        here in the profile's dialect; -startup\n");
    printf("                        is what a saved image evaluates when it\n");
    printf("                        resumes\n");
    printf("  -run <image> [n]      run the image, opening a window\n");
    printf("  -serve <image> [-workers n] [args...]\n");
    printf("                        run the image on n native threads (four\n");
    printf("                        per CPU by default, and never more than\n");
    printf("                        %u, which is what the worker table\n",
           (unsigned) (ST_MAX_WORKERS - 1));
    printf("                        holds), no window, until\n");
    printf("                        SIGINT, SIGTERM or Smalltalk quit; the args\n");
    printf("                        are what `Smalltalk arguments' answers.  The\n");
    printf("                        image's startup is what -bootstrap -startup\n");
    printf("                        gave it; a desktop image serves nothing\n");
    printf("  -screenshot <f.pbm>   with -run (before it) or -bootstrap, write\n");
    printf("                        the display; the run fails if it cannot\n");
    printf("  -inject <script>      with -run (before it), post input: m X Y,\n");
    printf("                        d CODE, u CODE, k CODE, W NOTCHES (wheel),\n");
    printf("                        w SLICES (wait), x (expose)\n");
    printf("  -wiggle               with -run (before it), move the pointer\n");
    printf("                        continuously, no clicks; the commands\n");
    printf("                        below refuse these three before them\n");
    printf("                        and any word after what they take\n");
    printf("  -census <image>       load an image and summarize it\n");
    printf("  -classes <image>      list every class, in class.oops format\n");
    printf("  -methods <image>      list every method, in method.oops format\n");
    printf("  -trace2 <image> [n]   bytecode trace, Xerox trace2 format\n");
    printf("  -trace3 <image> [n]   send trace, Xerox trace3 format\n");
    printf("  -inspect <image> <oop>  describe one object (oop in hex)\n");
    printf("  -disasm <image> <Class> <selector>   dump a method's bytecodes\n");
    printf("  -syntax <f.st...>     compile every method and report failures\n");
    printf("  -primitives <f.st...> every primitive that source asks the VM "
           "for\n");
    printf("        -tests            with -bootstrap: run every SUnit test "
           "and exit non-zero\n"
           "                          if any did not pass or an error went "
           "unhandled\n");
    printf("        -doctests <f.st>  with -bootstrap: run the \"expr >>> "
           "value\" examples in\n"
           "                          that file's method comments\n");
    printf("        both of the above also take -profile <p.profile>\n");
    printf("  -help                 this message\n");
    /*
     *  Every variable Appendix A's table lists, in three groups: the
     *  limits an operator sets, the switches that make the system narrate,
     *  and the display's.  The first group was missing, and two of the
     *  switches, so the one place a person at a terminal looks did not
     *  name the grace a -serve gives a stopping image or the two ceilings
     *  that stop a runaway (Bugs08 DOCS-3).
     */
    printf("\n");
    printf("  ST_MAX_CALL_DEPTH     frames a stack may reach before\n"
           "                        RecursionDepthExceeded: 200000; 0 is no "
           "limit, 100 the least\n");
    printf("  ST_MAX_OBJECTS        the object table's ceiling: 67108864; "
           "262144 the least\n");
    printf("  ST_STOP_GRACE_SECONDS how long -serve waits, once a signal has "
           "asked the\n"
           "                        image to stop, for it to quit: 0 to 3600, "
           "30 by default\n");
    printf("\n");
    printf("  ST_EVAL_TRACE=1       trace the bytecodes an -eval runs; =s its "
           "sends\n");
    printf("  ST_NET_TRACE=1        narrate the network thread\n");
    printf("  ST_BOTTOM_LOG=1       report a return off the bottom of a stack\n");
    printf("  ST_ERROR_BACKTRACE=1  print the sender chain under every error "
           "reported\n");
    printf("\n");
    printf("  ST_DISPLAY_THEME      paper (default), classic, dark\n");
    printf("  ST_DISPLAY_SCALE      screen pixels per display pixel\n");
    printf("  ST_DISPLAY_WINDOW     WxH: open the window at this size\n");
    printf("  ST_DISPLAY_FIT=off    keep the image's own screen size instead\n"
           "                        of growing it to fill the window\n");
    printf("  ST_DISPLAY_PRESENTATION  integer, letterbox, stretch\n");
    printf("  ST_DISPLAY_TRACE=1    report why a resize was refused\n");
}

static void
print_version(void)
{
    printf("Smalltalk-2026 %s\n", ST_VERSION);
    printf("  object memory : %s\n", ST_OM_NAME);
#ifdef ST_SANITIZER
    printf("  instrumented  : %s\n", ST_SANITIZER);
#endif
    printf("  CPUs          : %d\n", ST_cpu_count());
    /*  The build configuration, which the sentence in -help promises (Bugs6 DOCS-20).  */
#ifdef ST_HAVE_SDL3
    printf("  display       : SDL3\n");
#else
    printf("  display       : none (HEADLESS)\n");
#endif
#ifdef ST_HAVE_ODBC
    printf("  database      : ODBC\n");
#else
    printf("  database      : none (NODB)\n");
#endif
#ifdef ST_HAVE_TLS
    printf("  TLS           : OpenSSL\n");
#else
    printf("  TLS           : none (NOTLS)\n");
#endif
#if defined(ST_WINDOWS)
    printf("  platform      : Windows\n");
    /*
     *  Whether the manifest took (Bugs07 FILES-10): st2026.exe asks for
     *  UTF-8 as its ANSI code page, so that ODBC text and the environment
     *  are the UTF-8 a String holds, and Windows before 10 version 1903
     *  ignores the request.  Said here because nothing else would say it:
     *  a statement's text outside ASCII then reaches the database as other
     *  characters, without an error.  File names and the command line no
     *  longer depend on it -- they go through the -W calls (Bugs07 X-24).
     */
    if (GetACP() == CP_UTF8)
        printf("  text          : UTF-8\n");
    else
        printf("  text          : code page %u, not UTF-8 -- ODBC text and"
               " environment variables outside ASCII are not what the image"
               " holds (Windows.md)\n",
               (unsigned) GetACP());
#elif defined(__APPLE__)
    printf("  platform      : macOS\n");
#else
    printf("  platform      : POSIX\n");
#endif
}

static int  name_changes_file_after(const char *image_path);
static int  changes_file_of(const char *image_path, char *out,
                            size_t out_len);

/*
 *  How long the name of a changes file may be, `.changes' and all -- the
 *  buffers that hold one, here and in the bootstrap.
 */
#define CHANGES_NAME_MAX    1024

/*
 *  An image path too long to name a changes file beside it is refused,
 *  at -o and at load (Bugs08 FILES-9, the long-path item).  The name was
 *  built with snprintf into 1024 bytes and the answer not looked at: -o
 *  to a 1,027-byte path left a changes file called `ap' beside `app.im',
 *  and to a path of exactly 1,023 bytes the changes file WAS the image --
 *  `(SourceFiles at: 2) name' its path, and the first compile refused
 *  because the image is past four megabytes, where a smaller one would
 *  have had method source appended to it.  And a load of such a path
 *  could name nothing, took no lock, and kept whatever name the image
 *  came with.  Paths that long are rare; truncating one is never right.
 */
static int
refuse_long_image_path(const char *path)
{
    size_t  most = CHANGES_NAME_MAX - sizeof ".changes";

    if (strlen(path) <= most)
        return 0;
    fprintf(stderr,
            "st2026: %s: the path is too long to name a changes file beside"
            " it; an image path may be %u bytes at most\n",
            path, (unsigned) most);
    return 1;
}

static int
load(const char *path)
{
    char    err[256];

    if (refuse_long_image_path(path))
        return -1;
    if (OM_init() != 0) {
        fprintf(stderr, "st2026: cannot allocate object memory\n");
        return -1;
    }
    if (OM_image_load(path, err, sizeof err) != 0) {
        fprintf(stderr, "st2026: %s\n", err[0] ? err : "image load failed");
        return -1;
    }
    if (name_changes_file_after(path) != 0)
        return -1;
    return 0;
}

/*
 *  One process at a time may write an image's changes file (Bugs4 FILES-B).
 *
 *  Held for the life of the process, on a descriptor of our own that nothing
 *  else closes.  flock and not fcntl for exactly that reason: a POSIX record
 *  lock is released when the process closes ANY descriptor on the file, and
 *  the image opens and closes its changes file constantly -- every
 *  releaseExternalViews, every snapshot -- so a record lock would be gone
 *  before the first method was compiled.  An flock belongs to the open file
 *  description that took it and survives all of that.
 *
 *  Refusing is the point.  Two servers on one image do not fail loudly; they
 *  interleave writes into one file with two notions of where it ends and
 *  lose each other's source, which is discovered weeks later as methods that
 *  cannot show their own text.  A second server is nearly always a mistake
 *  -- an image is meant to be copied first -- and when it is not, copying is
 *  a one-line answer that this message gives.
 *
 *  A changes file that cannot even be opened is not refused here: an image
 *  installed where its user cannot write runs, and keeps what it compiles
 *  in memory instead (keep_changes_in_memory_if_unwritable, Bugs08
 *  FILES-11).  Two of those cannot lose each other's source, as neither
 *  writes the file.
 */
/*
 *  The descriptor is ST_changes_lock_fd, in prim.c, so that condenseChanges
 *  can move the lock onto the file that replaces this one (Bugs5 FILES-9).
 *
 *  ON WINDOWS the lock is on a file beside the changes file, `<changes
 *  file>.lock', taken with LockFileEx by ST_file_lock_for_life (Bugs07
 *  FILES-11).  This returned 1 there without locking anything, so two
 *  st2026 -serve or -run on one image were both admitted and corrupted each
 *  other's method source exactly as Bugs4 FILES-B describes -- the refusal
 *  above existed only on POSIX, and nothing told a Windows user so.  Not
 *  the changes file itself, because a Windows lock is mandatory: it would
 *  refuse the image's own reads and writes of the file through its other
 *  handles, and condenseChanges could not rename a new file over a file
 *  held open.  The .lock file keeps its name through a condense, so there
 *  is nothing to carry across one, and it is left in place when st2026
 *  ends: the lock goes with the process, and a file removed at exit could
 *  be removed under a second st2026 that had just opened it.
 */

#ifdef ST_WINDOWS
#define ST_COPY_COMMAND "copy"
#else
#define ST_COPY_COMMAND "cp"
#endif

/*
 *  The changes file hold_the_changes_file made because there was none, until
 *  the image it was made for has loaded.  Taking the lock creates the file,
 *  and the lock is taken before the image is read, so a mistyped image
 *  name -- or a file that is not an image -- left an empty `<name>.changes'
 *  behind on every try, and a later image saved under that name found a
 *  changes file already there that was not its own (Bugs08 COMP-4).  A run
 *  that never started takes away what it made: see
 *  unmake_the_changes_file.
 */
#ifndef ST_WINDOWS
static char changes_made_here[1024];
#endif

/*  Whether this process holds the lock, so that it can be moved with the
 *  file it guards (name_changes_file_after, Bugs08 FILES-7).  */
static int  changes_locked;

static int
hold_the_changes_file(const char *image_path)
{
    char    path[1024];

    if (changes_file_of(image_path, path, sizeof path) <= 0)
        return 1;
#ifdef ST_WINDOWS
    {
        char    lock[sizeof path + sizeof ".lock"];
        int     taken;

        snprintf(lock, sizeof lock, "%s.lock", path);
        taken = ST_file_lock_for_life(lock);
        if (taken == 1)
            changes_locked = 1;
        if (taken != 0)
            return 1;       /*  ours, or a file we cannot open: see above  */
    }
#else
    changes_made_here[0] = '\0';
    ST_changes_lock_fd = open(path, O_RDWR);
    if (ST_changes_lock_fd < 0 && errno == ENOENT) {
        ST_changes_lock_fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0666);
        if (ST_changes_lock_fd >= 0)
            snprintf(changes_made_here, sizeof changes_made_here, "%s", path);
    }
    if (ST_changes_lock_fd < 0)
        return 1;
    if (flock(ST_changes_lock_fd, LOCK_EX | LOCK_NB) == 0) {
        changes_locked = 1;
        return 1;
    }
    close(ST_changes_lock_fd);
    ST_changes_lock_fd = -1;
#endif
    fprintf(stderr,
            "st2026: %s is already open by another st2026; two of them writing\n"
            "st2026: one changes file lose each other's method source.  Copy\n"
            "st2026: the image (" ST_COPY_COMMAND " %s other.im) and serve the copy.\n",
            path, image_path);
    return 0;
}

/*
 *  The image did not load: the changes file this run made for it goes
 *  again, lock and all.  Nothing has written to it -- it was made empty a
 *  moment ago, and only a loaded image writes there.  On Windows the lock
 *  is a file of its own and the changes file is not made here.
 */
static void
unmake_the_changes_file(void)
{
#ifndef ST_WINDOWS
    if (!changes_made_here[0])
        return;
    if (ST_changes_lock_fd >= 0) {
        close(ST_changes_lock_fd);
        ST_changes_lock_fd = -1;
    }
    (void) remove(changes_made_here);
    changes_made_here[0] = '\0';
#endif
}

/*  It loaded: the file made for it is its changes file from now on.  */
static void
keep_the_changes_file(void)
{
#ifndef ST_WINDOWS
    changes_made_here[0] = '\0';
#endif
}

static int
do_census(const char *path)
{
    om_census   c;
    unsigned    i;

    if (load(path) != 0)
        return 1;
    OM_census(&c);
    printf("image            : %s\n", path);
#ifdef ST_OM_MT
    /*
     *  The 64-bit memory's own figures.  The two lines below this were
     *  printed for it too -- an object space and a table in 16-bit words,
     *  which is how the Blue Book file is laid out and which image_mt.c
     *  filled with zero and with the table's entry count -- so the census
     *  of every image this system builds opened `object space : 0 words'
     *  above `words in objects : 2581819', and `object table : 131045
     *  words, 65522 entries' above 67,070,852 `free entries', which were
     *  what the ceiling allows (Bugs10 FILES-16, DOCS-9).  The objects'
     *  words are the census's own line further down.
     */
    printf("object table     : %u entries\n", c.table_entries);
    printf("live objects     : %u\n", c.objects);
    printf("free entries     : %u\n", c.free_entries);
    printf("entries left     : %u, to the ceiling of %u\n", c.entries_left,
           st_om_table_max);
#else
    printf("object space     : %u words (%u bytes)\n",
           st_om_image_object_words, st_om_image_object_words * 2);
    printf("object table     : %u words, %u entries\n",
           st_om_image_ot_words, st_om_image_ot_words / 2);
    printf("live objects     : %u\n", c.objects);
    printf("free entries     : %u\n", c.free_entries);
#endif
    printf("pointer objects  : %u\n", c.pointer_objects);
    printf("non-pointer      : %u\n", c.nonpointer_objects);
    printf("odd-length       : %u\n", c.odd_objects);
    printf("words in objects : %llu\n", (unsigned long long) c.total_words);
    printf("sum of refcounts : %llu\n", (unsigned long long) c.total_refcounts);
    printf("\nreference count histogram (count: objects)\n");
    for (i = 0; i < OM_HISTOGRAM_BUCKETS; ++i) {
        if (c.refcount_histogram[i])
            printf("%6u %u\n", c.refcount_histogram[i], i);
    }
    SCHED_timer_stop();
    OM_shutdown();
    return 0;
}

static int
do_classes(const char *path)
{
    st_oop  p;
    int     n = 0;

    if (load(path) != 0)
        return 1;
    for (p = OM_first_object(); p != ST_OOP_INVALID; p = OM_next_object(p)) {
        char    name[256];

        if (!OM_class_name_of(p, name, sizeof name))
            continue;
        printf("8r%o\t16r%X\t%s\n", (unsigned) p, (unsigned) p, name);
        ++n;
    }
    fprintf(stderr, "%d classes\n", n);
    SCHED_timer_stop();
    OM_shutdown();
    return 0;
}

static void
emit_method(st_oop cls, st_oop selector, st_oop method, void *user)
{
    char    cname[256];
    char    sel[256];

    (void) user;
    OM_class_name_of(cls, cname, sizeof cname);
    OM_string_of(selector, sel, sizeof sel);
    printf("8r%o\t16r%X\t<%s>%s\n", (unsigned) method, (unsigned) method,
           cname, sel);
}

static int
do_methods(const char *path)
{
    uint32_t    n;

    if (load(path) != 0)
        return 1;
    n = OM_walk_methods(emit_method, NULL);
    fprintf(stderr, "%u methods\n", n);
    SCHED_timer_stop();
    OM_shutdown();
    return 0;
}

/*
 *  Run the image with tracing on, so the output can be diffed against the
 *  Xerox reference traces.  `mode` selects trace2 or trace3 shape.
 */
static int
do_trace(const char *path, st_trace_mode mode, uint64_t limit)
{
    char    err[256];

    if (load(path) != 0)
        return 1;
    if (ST_interp_init(err, sizeof err) != 0) {
        fprintf(stderr, "st2026: %s\n", err);
        return 1;
    }
    printf("Copyright (c) 1983 Xerox Corp.  All rights reserved.\n\n");
    ST_trace_set(mode, stdout);
    ST_interp_run(limit);
    ST_trace_set(ST_TRACE_OFF, NULL);
    SCHED_timer_stop();
    OM_shutdown();
    return 0;
}

/*
 *  Run the image for real.
 *
 *  The window cannot be opened until the image tells us how big its display
 *  is, which it does by sending beDisplay -- primitive 102.  So the
 *  interpreter runs first, in slices, and the window appears the moment the
 *  display Form is known.  Between slices thread 0 pumps SDL: that is the
 *  only place events are read and the only place pixels are presented.
 */
#define SLICE_BYTECODES     20000

static const char *shot_path;

/*
 *  Input to post as though it came from the window.
 *
 *  "m X Y" moves the pointer, "d CODE" presses a button, "u CODE" releases
 *  it, "k CODE" taps a key, "W N" turns the wheel N notches, away from the
 *  user for a positive N: 128 is the blue button, 129 yellow, 130 red.
 *  "d" and "u" also hold and let go of the four keys InputState keeps a
 *  state for, 136 to 139 (left shift, right shift, control, lock), since
 *  "k" lets go of a key at once and the interrupt key is control-c: a test
 *  of the way out of a blocked desktop has to be able to press it (Bugs10
 *  GUI-9).
 *  It exists so the interactive half can be driven without a person at the
 *  mouse -- what it posts goes through the same queue SDL fills, so what it
 *  drives is the real path.
 */
static const char *inject_script;
static int         wiggle;

/*
 *  Whether this -run may let the desktop's loops wait for input once any
 *  -inject script is done (Bugs10 SIDE-121; GFX_set_desktop_may_wait in
 *  gfx.h).  An idle desktop used a whole core: 1983's search for an active
 *  controller, and a controller's loop while it holds control, go round a
 *  pass and a yield at a time whether or not anything has happened, and
 *  an idle -run under SDL's dummy driver took 3.98 s of processor in 4 s.
 *  A pass that sees no input taken while it ran now waits for the next
 *  word, or a frame, before the next pass -- but not in a run timed in
 *  bytecodes.  A bytecode limit is reached only by running bytecodes, and
 *  a desktop that waits runs few: every -run in the test suites gives one
 *  and would run on until its timeout killed it.  -inject's `w N' counts
 *  slices of SLICE_BYTECODES, and a slice of a waiting desktop is many
 *  frames of wall-clock time, decided by the clock rather than by the
 *  image -- a script timed in slices would be neither the length nor the
 *  run it was.  And -wiggle posts a move a slice, standing in for a hand
 *  that never rests.  So a run with a limit or -wiggle polls throughout,
 *  and one with a script polls until the script has posted its last; the
 *  scripts are exactly what they were, and a person's run waits.
 */
static int         run_may_wait;

/*
 *  ----------  Telling the image its screen changed size  ----------
 *
 *  Growing the display Form is not enough, and the way it fails is worth
 *  writing down because nothing about it looks like a display fault.
 *
 *  ControlManager>>searchForActiveController offers control only to a
 *  controller whose view contains the cursor, and the one that answers for
 *  the desktop is screenController, whose view was windowed to
 *  `Display boundingBox' when the snapshot was taken.  Grow the screen and
 *  that rectangle is stale: with the cursor in the new area NO controller
 *  wants control, the search loop spins for ever, and the buttons are never
 *  read.  The desktop looks right and the mouse does nothing at all.
 *
 *  ControlManager>>restore is the message that fixes it, and sending a
 *  message from C between bytecodes cannot be done safely -- the reply would
 *  land on the stack of whatever frame we interrupted, one slot above where
 *  its own bytecodes expect to find things.  So do what `View>>setWindow:'
 *  does instead, which is a state change and not a computation: set the
 *  window, drop the viewport, and unlock the cached transformation and inset
 *  box so the image recomputes them the next time it asks.
 *
 *  Every field is found BY NAME, through the class's own instanceVariables.
 *  Reaching in by index would be a second copy of a layout the image already
 *  publishes, and would rot silently the first time an image differed.  If
 *  any name is missing the answer is 0 and the screen is not resized at all
 *  -- letterboxing a 640x480 desktop is a much smaller disappointment than a
 *  desktop whose mouse does nothing.
 */

/*  Behavior: superclass methodDict format subclasses; then ClassDescription's
 *  own instanceVariables, which is the Array of names we want.  */
#define CLASS_INSTANCE_VARIABLES    4

/*
 *  A global's value, read from the loaded image's Smalltalk, or nil.
 *
 *  Through BOOT_image_association, which reads both shapes a Dictionary
 *  has in an image this system builds, and not by a walk of its own.
 *  This walked Smalltalk's own slots for an Association, which is 1983's
 *  shape -- a HashedCollection keeps its entries in its indexed part --
 *  and the pharo-collections and pharo-weak profiles supersede Dictionary
 *  with Pharo's, which keeps them in an `array' instance variable, so in
 *  those images Smalltalk is the other shape and every global this file
 *  asks for came back nil.  The screen was not fitted to the window
 *  (`the image has no ScheduledControllers', and the desktop stayed
 *  640x480 letterboxed in a 1024x768 window); nor was any of the changes
 *  file's care done that reads ChangesFileStamps or SourceFiles -- a copy
 *  of an image went on logging into the file of the image it was copied
 *  from (name_changes_file_after), an image saved before a condense was
 *  not given its file back, and a served one's file was never cut back;
 *  and -disasm, whose walk was the same, found no class (Bugs10 SIDE-101).
 *  The bootstrap and the compiler had the same fault when that profile
 *  arrived and BOOT_image_association is where it was mended, so one
 *  reader of the two shapes serves all of them.
 *
 *  It also reads the Xerox VirtualImage, which the walk never did: there
 *  object 18 is the Association `Smalltalk -> a SystemDictionary', not the
 *  dictionary, and the reader's look one level in reaches the entries
 *  through it.  So under OM=bb that image's desktop is fitted to the
 *  window too, which doc/Display.md had put down to this walk, and -disasm
 *  reads it.  Of what reads globals here only load()'s
 *  name_changes_file_after runs before -trace2 and -trace3, and their
 *  output from that image, 2,000 bytecodes of each, was compared before
 *  and after: the same byte for byte.
 */
static st_oop
image_global(const char *name)
{
    if (!OM_is_present(ST_SMALLTALK))
        return ST_NIL;
    return BOOT_global_value_named(name);
}

static int
instvar_index(st_oop class_oop, const char *name)
{
    st_oop  chain[64];
    int     depth = 0;
    int     base  = 0;
    int     i;

    while (OM_is_present(class_oop) && depth < 64) {
        chain[depth++] = class_oop;
        class_oop = OM_fetch_pointer(ST_CLASS_SUPERCLASS, class_oop);
    }
    /*  The root's variables come first, so count downwards.  */
    for (i = depth - 1; i >= 0; --i) {
        st_oop      names = OM_fetch_pointer(CLASS_INSTANCE_VARIABLES,
                                             chain[i]);
        uint32_t    n = (OM_is_present(names) && OM_pointer_bit(names))
                            ? OM_fetch_word_length(names) : 0;
        uint32_t    k;

        for (k = 0; k < n; ++k) {
            char    text[64];

            OM_string_of(OM_fetch_pointer(k, names), text, sizeof text);
            if (strcmp(text, name) == 0)
                return base + (int) k;
        }
        base += (int) n;
    }
    return -1;
}

/*  nil is an object; it is not one of these.  */
static int
is_instance(st_oop p)
{
    return p != ST_NIL && OM_is_present(p) && OM_is_object(p);
}

static int
fetch_named(st_oop object, const char *name, st_oop *out)
{
    int i;

    if (!is_instance(object))
        return 0;
    i = instvar_index(OM_fetch_class(object), name);
    if (i < 0)
        return 0;
    *out = OM_fetch_pointer((uint32_t) i, object);
    return 1;
}

static int
store_named(st_oop object, const char *name, st_oop value)
{
    int i;

    if (!is_instance(object))
        return 0;
    i = instvar_index(OM_fetch_class(object), name);
    if (i < 0)
        return 0;
    OM_store_pointer((uint32_t) i, object, value);
    return 1;
}

/*
 *  An image's changes file is named after the image WE were given, not after
 *  the one it was built as (Bugs4 FILES-B).
 *
 *  The changes file is SourceFiles at: 2, and it is a real FileStream on a
 *  real PosixFile whose fileName went into the image when the bootstrap made
 *  it -- `<the -o path>.changes'.  An image is a file; files get copied and
 *  renamed and handed about; and every one of those copies came up writing
 *  its source into the ORIGINAL's changes file.  `cp priv.im copy.im' and
 *  then a compile in copy.im left no copy.im.changes at all and appended to
 *  priv.im.changes -- so the copy's methods answered getSource out of a file
 *  the copy does not own, and deleting the original deleted the copy's
 *  source.  Worse for a server: two `-serve priv.im' processes each have
 *  their own idea of where that one file ends, so each setToEnd wrote over
 *  what the other had just appended.  A thousand methods compiled in each
 *  left 751 and 181 whose getSource raised or answered another method's
 *  text, against 2 for a single server.
 *
 *  The name is derived here instead, at load, from the path on the command
 *  line, which is the only place that knows which file this actually is.
 *  Nothing is done when the two agree, which is the ordinary case -- an
 *  image served from where it was built -- so this changes nothing for
 *  anyone but the copy, whose changes file follows it.
 *
 *  TWO SPELLINGS, because this system has two.  A bootstrap names the
 *  changes file after the whole -o path, so `st2026.image' goes with
 *  `st2026.image.changes'; SystemDictionary>>saveAs: names it after the
 *  prefix, 1983's way, so `saved.im' goes with `saved.changes'.  An image
 *  saved the second way and loaded here would otherwise be pointed at a
 *  changes file that does not exist, and the source it had already written
 *  would be orphaned beside it.  So the first spelling wins if that file is
 *  there, the second is used if that one is, and the first is made if
 *  neither is -- save that when both are there, the image says which is
 *  its own (choose_the_saved_spelling, Bugs08 FILES-7).
 *
 *  MADE BY COPYING, when there is something to copy (Bugs6 FILES-5).  The
 *  image's own methods point into the changes file it names: every method
 *  accepted before `cp priv.im copy.im' has its source at an offset in
 *  priv.im.changes, and so has every one in an image written by
 *  snapshotAs:, whose copy of the changes file (see copyChangesFileTo:)
 *  may have been left behind when the .im was moved.  An EMPTY file in
 *  that place answered `position out of bounds' for every one of them,
 *  and once a compile or a doit had been logged into it, the text at the
 *  old offset -- another method's, or the doit's -- with no error at all.
 *  So when the name this image gets has nothing behind it and the name it
 *  carries still has the file, the file is copied over: the copy's source
 *  follows it, and a snapshot's does too, wherever the .im went, as long
 *  as the file it names is where it was.  An image moved WITHOUT its
 *  changes file still gets an empty one, which the manual's warning
 *  covers.
 *
 *  The stream is marked closed, so that the first use reopens the File by
 *  its new name and re-reads its length rather than trusting the page and
 *  the lastPageNumber the old file left in the image (Bugs3 B20's fault,
 *  arrived at from the other direction).  The descriptor goes too: it is a
 *  number from another process, which prim.c refuses to believe anyway.
 */
static int
file_is_there(const char *path)
{
    return ST_path_kind(path, NULL) == 0;
}

/*  The length of the file at this path, or -1 when there is no file.  */
static int64_t
file_size_of(const char *path)
{
    int64_t size;

    if (ST_path_kind(path, &size) != 0)
        return -1;
    return size;
}

/*  Whether two paths name one file -- a copy onto itself empties it.  */
static int
same_file(const char *a, const char *b)
{
#ifdef ST_WINDOWS
    return strcmp(a, b) == 0;
#else
    struct stat sa;
    struct stat sb;

    if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
        return 0;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
#endif
}

/*
 *  The contents of `from' onto `to', which may exist already (it does:
 *  hold_the_changes_file made it, empty, and holds a lock on it that a
 *  write through the name keeps).  Zero, or -1 with errno.
 */
static int
copy_file(const char *from, const char *to)
{
    static char buffer[65536];
    FILE       *in;
    FILE       *out;
    size_t      n;
    int         failed = 0;

    in = ST_fopen(from, "rb");
    if (!in)
        return -1;
    out = ST_fopen(to, "wb");
    if (!out) {
        int saved = errno;

        fclose(in);
        errno = saved;
        return -1;
    }
    while ((n = fread(buffer, 1, sizeof buffer, in)) > 0)
        if (fwrite(buffer, 1, n, out) != n) {
            failed = 1;
            break;
        }
    if (ferror(in))
        failed = 1;
    if (fclose(out) != 0)
        failed = 1;
    fclose(in);
    return failed ? -1 : 0;
}

/*
 *  The changes file name_changes_file_after chose for the image it loaded,
 *  when that is not the one changes_file_of finds first (Bugs08 FILES-7),
 *  and the image path it was chosen for: every later question about that
 *  image's changes file -- the put back, the cut back, the fallback to
 *  memory -- is about the file the image was handed.
 */
static char changes_chosen[1024];
static char changes_chosen_for[1024];

/*  Where the changes file of the image at this path is, or should be.  */
static int
changes_file_of(const char *image_path, char *out, size_t out_len)
{
    char        other[1024];
    size_t      len;
    int         n;
    int         m;

    if (changes_chosen[0] && strcmp(image_path, changes_chosen_for) == 0) {
        n = snprintf(out, out_len, "%s", changes_chosen);
        return n > 0 && (size_t) n < out_len ? n : 0;
    }
    n = snprintf(out, out_len, "%s.changes", image_path);
    if (n <= 0 || (size_t) n >= out_len)
        return 0;
    if (file_is_there(out))
        return n;
    len = strlen(image_path);
    if (len <= 3 || strcmp(image_path + len - 3, ".im") != 0)
        return n;
    m = snprintf(other, sizeof other, "%.*s.changes", (int) (len - 3),
                 image_path);
    if (m <= 0 || (size_t) m >= sizeof other || (size_t) m >= out_len
     || !file_is_there(other))
        return n;
    memcpy(out, other, (size_t) m + 1);
    return m;
}

/*  The last component of a path, either separator.  */
static const char *
base_name_of(const char *path)
{
    const char *base = path;
    const char *p;

    for (p = path; *p; ++p)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    return base;
}

/*
 *  Which of the two spellings is this image's, when both are there
 *  (Bugs08 FILES-7).
 *
 *  A bootstrap names the changes file `<image>.changes' (app.im.changes),
 *  and a save from inside the image writes the file beside the image it
 *  saves as `<prefix>.changes' (app.changes): saveAs: makes that copy the
 *  image's own, snapshotAs: writes it and goes on logging where it was.
 *  changes_file_of takes the first spelling whenever that file exists, so
 *  an image saved over the name of one that had been bootstrapped and
 *  used -- anything logged into app.im.changes -- was handed the stale
 *  file: every method trailer of the saved image is an offset into the
 *  file it was saved against, and sourceCodeAt: answered whatever text
 *  sat at that offset in the other one, another method's or half of one,
 *  which the Browser showed as the method's source and an accept filed
 *  back.  And the -serve start that cuts the file back to its saved length
 *  (Bugs08 COMP-24) cut the wrong file.
 *
 *  So the image is asked.  The second spelling is this image's when the
 *  image names it as its changes file -- what saveAs: leaves -- or when
 *  the save that wrote the image noted it in ChangesFileStamps' fourth
 *  element, which snapshotAs: does when it saves under a name whose
 *  first spelling is not the file it logs into (see
 *  SystemDictionary>>changesCopyFor:aside:).  Last components are
 *  compared, since a name was written from wherever the image was run;
 *  and the file must be there.  Otherwise the first spelling wins as it
 *  always has: an image run where it was bootstrapped, or copied by hand
 *  together with its changes file, names the first.
 *
 *  The lock taken on the first spelling before the image was read
 *  (hold_the_changes_file) moves onto the second; another st2026 holding
 *  that one refuses this one, as two on one file are refused at start.
 *  Answers 0, or -1 for that refusal.
 */
static int
choose_the_saved_spelling(const char *image_path, const char *have,
                          char *want, size_t want_len, int *n)
{
    st_oop      stamps = image_global("ChangesFileStamps");
    st_oop      noted;
    char        second[1024];
    char        copy[1024];
    size_t      len = strlen(image_path);
    int         m;

    if (len <= 3 || strcmp(image_path + len - 3, ".im") != 0)
        return 0;
    m = snprintf(second, sizeof second, "%.*s.changes", (int) (len - 3),
                 image_path);
    if (m <= 0 || (size_t) m >= sizeof second || (size_t) m >= want_len
     || strcmp(want, second) == 0 || !file_is_there(second))
        return 0;
    copy[0] = '\0';
    if (is_instance(stamps) && OM_pointer_bit(stamps)
     && OM_fetch_word_length(stamps) >= 4) {
        noted = OM_fetch_pointer(3, stamps);
        if (is_instance(noted) && !OM_pointer_bit(noted))
            OM_string_of(noted, copy, sizeof copy);
    }
    if (!(copy[0] && strcmp(base_name_of(copy), base_name_of(second)) == 0)
     && !(have[0] && (strcmp(base_name_of(have), base_name_of(second)) == 0
                      || same_file(have, second))))
        return 0;
    if (changes_locked && ST_take_changes_lock(second) != 0
     && (errno == EWOULDBLOCK || errno == EAGAIN || errno == EBUSY)) {
        fprintf(stderr,
                "st2026: %s is already open by another st2026; two of them writing\n"
                "st2026: one changes file lose each other's method source.  Copy\n"
                "st2026: the image (" ST_COPY_COMMAND " %s other.im) and serve the copy.\n",
                second, image_path);
        return -1;
    }
    memcpy(want, second, (size_t) m + 1);
    *n = m;
    snprintf(changes_chosen_for, sizeof changes_chosen_for, "%s", image_path);
    memcpy(changes_chosen, second, (size_t) m + 1);
    return 0;
}

/*
 *  Whether name_changes_file_after has said that the file the image's
 *  methods point into could not be copied to the image's own name, which
 *  says what say_if_the_source_is_missing would.
 */
static int  source_loss_said;

static int
name_changes_file_after(const char *image_path)
{
    st_oop      files;
    st_oop      stream;
    st_oop      page;
    st_oop      file;
    st_oop      name;
    st_oop      fresh;
    char        want[1024];
    char        have[1024];
    int         n;
    uint32_t    i;

    if (!image_path || !*image_path)
        return 0;
    n = changes_file_of(image_path, want, sizeof want);
    if (n <= 0)
        return 0;                       /*  a name we cannot hold  */
    files = image_global("SourceFiles");
    if (!is_instance(files) || !OM_pointer_bit(files)
     || OM_fetch_word_length(files) < 2)
        return 0;
    stream = OM_fetch_pointer(1, files);
    /*
     *  A changes stream that is not a file at all -- an image built without
     *  -o has an in-memory ReadWriteStream there -- has no `page' and is
     *  left alone.
     */
    if (!fetch_named(stream, "page", &page)
     || !fetch_named(page, "file", &file)
     || !fetch_named(file, "fileName", &name))
        return 0;
    have[0] = '\0';
    if (is_instance(name) && !OM_pointer_bit(name))
        OM_string_of(name, have, sizeof have);
    if (choose_the_saved_spelling(image_path, have, want, sizeof want,
                                  &n) != 0)
        return -1;
    if (strcmp(have, want) == 0)
        return 0;                       /*  already its own  */
    /*
     *  Nothing behind the new name yet, and the old one still has the
     *  file the image's methods point into: copy it (see the comment at
     *  the top).  A failure is said and not fatal, since the image runs
     *  without its source; it is the Browser that will show nothing.
     */
    if (have[0] && file_size_of(want) <= 0 && file_size_of(have) > 0
     && !same_file(have, want) && copy_file(have, want) != 0) {
        fprintf(stderr,
                "st2026: cannot copy %s to %s: %s; the methods compiled\n"
                "st2026: before this image was saved have no source here.\n",
                have, want, strerror(errno));
        source_loss_said = 1;
    }
    fresh = OM_instantiate_bytes(ST_CLASS_STRING, (uint32_t) n);
    if (!OM_is_present(fresh))
        return 0;
    for (i = 0; i < (uint32_t) n; ++i)
        OM_store_byte(i, fresh, (uint8_t) want[i]);
    store_named(file, "fileName", fresh);
    store_named(file, "fd", ST_NIL);
    store_named(file, "lastPageNumber", ST_NIL);
    store_named(stream, "closed", ST_TRUE);
    return 0;
}

/*
 *  An image saved before its changes file was condensed gets the file it
 *  was saved with back (Bugs08 FILES-15).
 *
 *  condenseChanges writes the source still reachable into a new, shorter
 *  file, renumbers every method it moved IN MEMORY, and puts the new file
 *  in the old one's place.  From that instant the image on disk and its
 *  changes file disagree: every method the condense renumbered has, on
 *  disk, an offset into the old file.  Saved straight away, all is well.
 *  Not saved -- a quit without saving, a server stopped or killed, a
 *  crash -- the next start read each such method's source from its old
 *  offset in the condensed file: `position out of bounds', or, once the
 *  history was long, another method's text.  And nothing on disk could
 *  undo it: the old file was gone.
 *
 *  So the condense keeps the old file beside the new as `<changes>.old',
 *  and writes into the head of the new one the id it gave it; the image
 *  carries, in the global ChangesFileStamps, the id of the file its
 *  methods point into (nil for a file no condense wrote).  Here, with the
 *  image loaded and before anything runs, the two are compared.  They
 *  agree for every image saved since the last condense, and for every
 *  image never condensed at all.  When they do not, this image was saved
 *  before the condense, and if `<changes>.old' carries the image's id it
 *  is the file the image was saved with: it is put back in the changes
 *  file's place, and the condensed file goes, as the save that would have
 *  kept it never happened.  One line says so.  When there is no such
 *  file, nothing is moved and a line says that the source of methods
 *  changed before the condense may read wrong.
 *
 *  The replace goes through ST_replace_changes_file, which carries this
 *  process's lock on the changes file (Bugs4 FILES-B) onto the file put
 *  back, as condenseChanges' own replace does (Bugs5 FILES-9):
 *  hold_the_changes_file has locked the condensed file by the time the
 *  image is loaded, and a lock left on it would admit a second st2026.
 *
 *  And the second element of ChangesFileStamps is set to the first: it is
 *  the id the image ON DISK was saved with, which for a run just started
 *  is the one it was loaded with.  condenseChanges keeps a `.old' only
 *  while the two agree -- a second condense before a save would otherwise
 *  replace the very file the saved image needs with the first condense's.
 */
#define CONDENSED_MARK  "'----CONDENSED "

/*  The id in the head of a condensed changes file, or "" (no file, or a
 *  file no condense wrote).  */
static void
condensed_id_of(const char *path, char *out, size_t out_len)
{
    char    head[96];
    size_t  mark = strlen(CONDENSED_MARK);
    size_t  n;
    size_t  k;
    FILE   *f;

    out[0] = '\0';
    f = ST_fopen(path, "rb");
    if (!f)
        return;
    n = fread(head, 1, sizeof head - 1, f);
    fclose(f);
    head[n] = '\0';
    if (n < mark || memcmp(head, CONDENSED_MARK, mark) != 0)
        return;
    for (k = 0; mark + k < n && head[mark + k] >= '0' && head[mark + k] <= '9'
             && k + 1 < out_len; ++k)
        out[k] = head[mark + k];
    out[k] = '\0';
}

static void
put_back_the_changes_file(const char *image_path)
{
    st_oop  stamps = image_global("ChangesFileStamps");
    st_oop  id = ST_NIL;
    char    path[1024];
    char    old[1040];
    char    want[64];
    char    have[64];
    char    kept[64];

    if (changes_file_of(image_path, path, sizeof path) <= 0)
        return;
    want[0] = '\0';
    if (is_instance(stamps) && OM_pointer_bit(stamps)
     && OM_fetch_word_length(stamps) >= 2) {
        id = OM_fetch_pointer(0, stamps);
        if (is_instance(id) && !OM_pointer_bit(id))
            OM_string_of(id, want, sizeof want);
        else
            id = ST_NIL;
        OM_store_pointer(1, stamps, id);
    }
    if (file_size_of(path) <= 0)
        return;                 /*  no source to disagree with  */
    condensed_id_of(path, have, sizeof have);
    if (strcmp(have, want) == 0)
        return;
    snprintf(old, sizeof old, "%s.old", path);
    condensed_id_of(old, kept, sizeof kept);
    if (file_size_of(old) > 0 && strcmp(kept, want) == 0) {
        if (ST_replace_changes_file(old, path) == 0)
            fprintf(stderr,
                    "st2026: %s\n"
                    "st2026: was condensed after the image was saved; the file the\n"
                    "st2026: image was saved with is put back in its place from\n"
                    "st2026: %s\n",
                    path, old);
        else
            fprintf(stderr,
                    "st2026: %s\n"
                    "st2026: was condensed after the image was saved, and the file\n"
                    "st2026: the image was saved with cannot be put back (%s):\n"
                    "st2026: methods changed before the condense may show the\n"
                    "st2026: wrong source.\n",
                    path, strerror(errno));
    } else
        fprintf(stderr,
                "st2026: %s\n"
                "st2026: was condensed after the image was saved, and the file\n"
                "st2026: the image was saved with is not beside it as `.old':\n"
                "st2026: methods changed before the condense may show the\n"
                "st2026: wrong source.\n",
                path);
}

/*
 *  A -serve start cuts the changes file back to the length it had when the
 *  image was saved, and keeps what it cut as `<changes>.unsaved' (Bugs08
 *  COMP-24).
 *
 *  An image run with -serve is never saved, so each start begins from the
 *  same image and loads the same Tonel services on their first requests,
 *  and the reader appends each one's source to the changes file -- after
 *  everything the starts before it appended, sources that no image points
 *  at.  Nothing took them out: the file grew by the size of the back end
 *  on every start, and once it passed the 4194304 bytes a method's source
 *  position can reach, every compile was refused and every service failed
 *  to load, on every start, for good -- eleven starts for a 400 KB back
 *  end.
 *
 *  So the length of the changes file is noted in the image as the image is
 *  written: the third element of the global ChangesFileStamps, set by
 *  note_changes_length below, which primitive 97 calls with every other
 *  worker parked and -o calls before it writes.  Here, with the image
 *  loaded and before anything runs, a file longer than that has had
 *  appended to it what runs since the save compiled and did not save --
 *  the starts of this server, or a -run that quit without saving.  None of
 *  it is anything this image points into.  It is moved to
 *  `<changes>.unsaved', which holds the last run's and replaces the run
 *  before's, so that the record of last resort for a change made in a
 *  served image survives one restart; and the file is cut back.
 *
 *  Only when the file is the one the image was saved with: when a condense
 *  after the save left it with another condense's id and no `.old' to put
 *  back (put_back_the_changes_file), the noted length is of another file,
 *  and nothing is cut.  Not when the file cannot be written, which
 *  keep_changes_in_memory_if_unwritable, next, deals with.  Not for an
 *  image saved before there was a third element, which notes nothing.
 *  Not for -run: there the image is saved, and the tail is the run's own.
 *  The cut is a copy of the head put in the file's place by the replace
 *  that carries this process's lock onto it, as put_back_the_changes_file
 *  puts `.old' back, so a failure part way leaves the file as it was.
 */
static void
note_changes_length(void)
{
    st_oop  stamps = image_global("ChangesFileStamps");
    st_oop  files = image_global("SourceFiles");
    st_oop  page;
    st_oop  file;
    st_oop  name;
    char    path[1024];
    int64_t size = -1;

    if (!is_instance(stamps) || !OM_pointer_bit(stamps)
     || OM_fetch_word_length(stamps) < 3)
        return;
    /*
     *  The file the image names, by the chain name_changes_file_after
     *  follows.  A changes stream that is not a file (an image built
     *  without -o, or one whose file could not be written) notes nil: there
     *  is nothing on disk to cut.
     */
    if (is_instance(files) && OM_pointer_bit(files)
     && OM_fetch_word_length(files) >= 2
     && fetch_named(OM_fetch_pointer(1, files), "page", &page)
     && fetch_named(page, "file", &file)
     && fetch_named(file, "fileName", &name)
     && is_instance(name) && !OM_pointer_bit(name)) {
        OM_string_of(name, path, sizeof path);
        size = file_size_of(path);
    }
    OM_store_pointer(2, stamps,
                     size >= 0 ? OM_int_oop((st_int) size) : ST_NIL);
}

/*  Copy bytes start to end of one file into another, made anew.  */
static int
copy_range(const char *from, const char *to, int64_t start, int64_t end)
{
    static char buffer[65536];
    FILE       *in;
    FILE       *out;
    int64_t     left = end - start;
    int         failed = 0;

    if (start < 0 || start > LONG_MAX || left < 0)
        return -1;
    in = ST_fopen(from, "rb");
    if (!in)
        return -1;
    out = fseek(in, (long) start, SEEK_SET) == 0 ? ST_fopen(to, "wb") : NULL;
    if (!out) {
        int saved = errno;

        fclose(in);
        errno = saved;
        return -1;
    }
    while (left > 0) {
        size_t  want = left < (int64_t) sizeof buffer
                           ? (size_t) left : sizeof buffer;
        size_t  n = fread(buffer, 1, want, in);

        if (n == 0 || fwrite(buffer, 1, n, out) != n) {
            failed = 1;
            break;
        }
        left -= (int64_t) n;
    }
    if (fclose(out) != 0)
        failed = 1;
    fclose(in);
    return failed ? -1 : 0;
}

static void
cut_back_the_changes_file(const char *image_path)
{
    st_oop  stamps = image_global("ChangesFileStamps");
    st_oop  noted;
    st_oop  id;
    int64_t saved;
    int64_t size;
    char    path[1024];
    char    unsaved[1040];
    char    cutting[1040];
    char    want[64];
    char    have[64];
    FILE   *f;

    if (changes_file_of(image_path, path, sizeof path) <= 0
     || !is_instance(stamps) || !OM_pointer_bit(stamps)
     || OM_fetch_word_length(stamps) < 3)
        return;
    noted = OM_fetch_pointer(2, stamps);
    if (!OM_is_int(noted) || OM_int_value(noted) < 0)
        return;
    saved = (int64_t) OM_int_value(noted);
    size = file_size_of(path);
    if (size <= saved)
        return;
    want[0] = '\0';
    id = OM_fetch_pointer(0, stamps);
    if (is_instance(id) && !OM_pointer_bit(id))
        OM_string_of(id, want, sizeof want);
    condensed_id_of(path, have, sizeof have);
    if (strcmp(have, want) != 0)
        return;                 /*  not the file the image was saved with  */
    f = ST_fopen(path, "ab");
    if (!f)
        return;                 /*  see keep_changes_in_memory_if_unwritable  */
    fclose(f);
    snprintf(unsaved, sizeof unsaved, "%s.unsaved", path);
    snprintf(cutting, sizeof cutting, "%s.cutting", path);
    if (copy_range(path, unsaved, saved, size) != 0
     || copy_range(path, cutting, 0, saved) != 0
     || ST_replace_changes_file(cutting, path) != 0) {
        int reason = errno;

        (void) ST_remove(cutting);
        fprintf(stderr,
                "st2026: %s cannot be cut back to the %lld bytes\n"
                "st2026: the image was saved with (%s), and goes on growing.\n",
                path, (long long) saved, strerror(reason));
        return;
    }
    fprintf(stderr,
            "st2026: %s: the %lld bytes compiled since the image was\n"
            "st2026: saved are moved to %s, and the file is cut\n"
            "st2026: back to the %lld bytes it was saved with.\n",
            path, (long long) (size - saved), unsaved, (long long) saved);
}

/*
 *  An image started without the changes file it was saved with says what
 *  that costs: the source of every method accepted since the image was
 *  built (Bugs08 FILES-23).
 *
 *  It is the oldest way to lose source -- copy app.im somewhere and not
 *  app.im.changes -- and the only thing that said so was, in a directory
 *  that cannot be written, keep_changes_in_memory_if_unwritable's line
 *  that the file `cannot be written (No such file or directory)', which is
 *  about the run's own compiles; in one that can, hold_the_changes_file
 *  made a new empty file and nothing was said at all.  Since FILES-11 an
 *  image alone in a read-only directory starts and serves, so the copy
 *  is easy to deploy by accident, and only the Browser showed that every
 *  method's source was gone.
 *
 *  The image notes the length its changes file had when it was saved
 *  (ChangesFileStamps' third element; see cut_back_the_changes_file).  A
 *  file that is not there, or is empty, where that length is not zero is
 *  the missing file; one that is the file the image was saved with --
 *  the same condense id -- and is shorter is a cut-off one.  A file with
 *  another condense id is put_back_the_changes_file's case and is said
 *  there, and a file name_changes_file_after could not copy to the
 *  image's own name is said there too.  Called after both and before
 *  anything runs.
 */
static void
say_if_the_source_is_missing(const char *image_path)
{
    st_oop  stamps = image_global("ChangesFileStamps");
    st_oop  noted;
    st_oop  id;
    int64_t saved;
    int64_t size;
    char    path[1024];
    char    want[64];
    char    have[64];

    if (source_loss_said
     || changes_file_of(image_path, path, sizeof path) <= 0
     || !is_instance(stamps) || !OM_pointer_bit(stamps)
     || OM_fetch_word_length(stamps) < 3)
        return;
    noted = OM_fetch_pointer(2, stamps);
    if (!OM_is_int(noted) || OM_int_value(noted) <= 0)
        return;
    saved = (int64_t) OM_int_value(noted);
    size = file_size_of(path);
    if (size > 0) {
        want[0] = '\0';
        id = OM_fetch_pointer(0, stamps);
        if (is_instance(id) && !OM_pointer_bit(id))
            OM_string_of(id, want, sizeof want);
        condensed_id_of(path, have, sizeof have);
        if (strcmp(have, want) != 0 || size >= saved)
            return;
        fprintf(stderr,
                "st2026: %s is %lld bytes, and the image was saved\n"
                "st2026: with %lld: methods whose source is past its end show\n"
                "st2026: no source.  The changes file goes with its image.\n",
                path, (long long) size, (long long) saved);
        return;
    }
    fprintf(stderr,
            "st2026: %s is not beside the image: the source of\n"
            "st2026: every method accepted since the image was built was in it\n"
            "st2026: (%lld bytes), and those methods show no source.  The\n"
            "st2026: changes file goes with its image.\n",
            path, (long long) saved);
}

/*
 *  An image whose changes file cannot be written keeps what it compiles in
 *  memory, and says so once (Bugs08 FILES-11).
 *
 *  A server is ordinarily installed where the account that runs it cannot
 *  write: a root-owned /opt/app served by an unprivileged user, a container
 *  with a read-only root, a systemd unit with ProtectSystem=.  Started
 *  there, hold_the_changes_file could not open the changes file and went
 *  on without a word, as it says; and then every compile -- the first
 *  request for a REST service reading its Tonel file, a Browser accept,
 *  `Object compile:' -- appended its source to that file, failed, and
 *  raised: `app.im.changes open:, No such file or directory', or `write:,
 *  Bad file descriptor' when the file was there and read-only.  Nothing
 *  that needed a compile worked, and the class a service file defined was
 *  left in the image with no methods.  The source of a service is its
 *  Tonel file; nothing needs it in the changes log for the server to run.
 *
 *  So when the file cannot be opened for appending, the changes stream
 *  becomes an in-memory ReadWriteStream holding what the file holds: the
 *  sources already in it -- every method's trailer is an offset into it --
 *  stay readable at the same offsets, and what this run compiles is
 *  appended in memory, where getSource reads it back.  It is the stream an
 *  image built without -o keeps its changes in, and it is saved with the
 *  image like any other object, so an image saved from such a run keeps
 *  that source wherever it is saved to.  One line on stderr says so.
 *
 *  Only a changes stream that is a file is replaced: an image built
 *  without -o is already in memory.  And only after the changes file has
 *  been named after this image and any condensed file put back
 *  (name_changes_file_after, put_back_the_changes_file), so that what is
 *  read is the file this image's methods point into.
 */
static uint32_t
named_variable_count(st_oop class_oop)
{
    uint32_t    total = 0;
    int         depth = 0;

    while (OM_is_present(class_oop) && class_oop != ST_NIL && depth++ < 64) {
        st_oop  names = OM_fetch_pointer(CLASS_INSTANCE_VARIABLES, class_oop);

        if (OM_is_present(names) && OM_pointer_bit(names))
            total += OM_fetch_word_length(names);
        class_oop = OM_fetch_pointer(ST_CLASS_SUPERCLASS, class_oop);
    }
    return total;
}

static void
keep_changes_in_memory_if_unwritable(const char *image_path)
{
    char        path[1024];
    st_oop      files;
    st_oop      stream_class;
    st_oop      stream;
    st_oop      page;
    st_oop      text;
    char       *bytes = NULL;
    size_t      size = 0;
    size_t      i;
    int         reason;
    FILE       *f;
    st_held     held;

    if (changes_file_of(image_path, path, sizeof path) <= 0)
        return;
    files = image_global("SourceFiles");
    if (!is_instance(files) || !OM_pointer_bit(files)
     || OM_fetch_word_length(files) < 2
     || !fetch_named(OM_fetch_pointer(1, files), "page", &page))
        return;                 /*  no changes file, or already in memory  */
    f = ST_fopen(path, "ab");
    if (f) {
        fclose(f);
        return;
    }
    reason = errno;
    stream_class = image_global("ReadWriteStream");
    if (!is_instance(stream_class))
        return;
    f = ST_fopen(path, "rb");
    if (f) {
        int64_t length = file_size_of(path);

        if (length > 0 && length < (int64_t) 1 << 30
         && (bytes = malloc((size_t) length)) != NULL)
            size = fread(bytes, 1, (size_t) length, f);
        fclose(f);
    }
    ST_hold_enter(&held);
    stream = OM_instantiate_pointers(stream_class,
                                     named_variable_count(stream_class));
    ST_hold(&held, &stream);
    text = OM_is_present(stream)
               ? OM_instantiate_bytes(ST_CLASS_STRING, (uint32_t) size)
               : ST_NIL;
    if (!OM_is_present(stream) || !OM_is_present(text)) {
        ST_hold_leave(&held);
        free(bytes);
        fprintf(stderr,
                "st2026: %s cannot be written (%s), and there is no\n"
                "st2026: memory to keep its source in instead.\n",
                path, strerror(reason));
        return;
    }
    for (i = 0; i < size; ++i)
        OM_store_byte((uint32_t) i, text, (uint8_t) bytes[i]);
    free(bytes);
    store_named(stream, "collection", text);
    store_named(stream, "position", OM_int_oop((st_int) size));
    store_named(stream, "readLimit", OM_int_oop((st_int) size));
    store_named(stream, "writeLimit", OM_int_oop((st_int) size));
    OM_store_pointer(1, files, stream);
    ST_hold_leave(&held);
    fprintf(stderr,
            "st2026: %s cannot be written (%s); the source of\n"
            "st2026: what this run compiles is kept in memory, and is saved with\n"
            "st2026: the image if the image is saved.\n",
            path, strerror(reason));
}

static st_oop
make_point(int x, int y)
{
    st_oop  p = OM_instantiate_pointers(ST_CLASS_POINT, 2);

    if (!OM_is_present(p))
        return ST_NIL;
    OM_store_pointer(0, p, OM_int_oop((st_int) x));
    OM_store_pointer(1, p, OM_int_oop((st_int) y));
    return p;
}

/*
 *  View>>unlock, which recurses so a composite view recomputes throughout.
 *
 *  Nil goes over whatever is there, a value or the mark a computation in
 *  progress put there (lib/Graphics-Fixes/View.extension.st): the
 *  computation keeps its value only over its own mark, so this nil is
 *  what stops a box worked out from the old window being stored after
 *  the new one is in (Bugs10 SIDE-84).  Skipping a view whose variables
 *  are not values -- 1983's isUnlocked -- would skip exactly those.
 */
static void
unlock_view(st_oop view, int depth)
{
    st_oop      subs;
    uint32_t    n;
    uint32_t    k;

    if (!is_instance(view) || depth > 32)
        return;
    store_named(view, "displayTransformation", ST_NIL);
    store_named(view, "insetDisplayBox", ST_NIL);
    if (!fetch_named(view, "subViews", &subs) || !is_instance(subs)
     || !OM_pointer_bit(subs))
        return;
    n = OM_fetch_word_length(subs);
    for (k = 0; k < n; ++k)
        unlock_view(OM_fetch_pointer(k, subs), depth + 1);
}

/*
 *  Refusing is a legitimate answer, and a silent one is impossible to act on:
 *  what the user sees is a screen that would not grow, with no way to tell a
 *  deliberate refusal from a fault.  ST_DISPLAY_TRACE=1 names the step.
 */
static int
screen_refused(const char *why)
{
    if (ST_env_switch("ST_DISPLAY_TRACE"))
        fprintf(stderr, "st2026: the screen was not resized: %s\n", why);
    return 0;
}

/*
 *  ----------  An image whose face is not this VM's  ----------
 *
 *  The face is painted by the bootstrap and left in the image, so an image
 *  built before the face changed still draws with the old one.  This used to
 *  refresh it on load -- repaint the strike, reset ascent and descent -- on
 *  the reasoning that the 1983 sources carry no font data, so the face was
 *  never the image's to own.
 *
 *  That was wrong, and the way it was wrong is worth keeping.  The face is
 *  not a resource the image merely holds; it is an input to state the image
 *  has already COMPUTED and cannot recompute from here:
 *
 *      TextList class>>initialize does `ListStyle gridForFont: 1 withLead: 0'
 *      into a class variable, and TextStyle class>>default answers a COPY,
 *      so every list pane in the system carries its own line grid, fixed at
 *      the face's height on the day the image was built.
 *
 *      PopUpMenu composes its labels into a Form once and keeps the pixels.
 *      ScreenYellowButtonMenu is built at class-initialisation time and is
 *      eight rows a line for ever.
 *
 *  Repaint the strike underneath those and the glyphs grow while the grids
 *  do not: every list overlaps its own next line.  Measured, it is worse
 *  than the old face was -- which is the whole objection to being clever
 *  with somebody else's cache.
 *
 *  So say so instead.  The rebuild is one command and it is correct by
 *  construction, and an image that is left alone is at least self-consistent.
 */


static void
report_font_age(const char *path)
{
    st_oop      style = image_global("DefaultTextStyle");
    st_oop      fonts;
    st_oop      glyphs;
    gfx_form    strike;

    if (!is_instance(style) || !fetch_named(style, "fontArray", &fonts))
        return;
    if (!is_instance(fonts) || !OM_pointer_bit(fonts)
     || OM_fetch_word_length(fonts) == 0)
        return;
    if (!fetch_named(OM_fetch_pointer(0, fonts), "glyphs", &glyphs))
        return;
    if (!GFX_form_from_oop(glyphs, &strike))
        return;
    if (strike.height == ST_FONT_HEIGHT
     && strike.width == ST_FONT_STRIKE_WIDTH)
        return;                         /*  this VM's face  */

    fprintf(stderr,
            "st2026: this image's font is %d rows tall; this VM's is %d.\n"
            "st2026: the face is built into the image, and the line grids of "
            "its lists and menus\n"
            "st2026: were computed from it, so it cannot be swapped from here."
            "  Rebuild to use the new one:\n"
            "st2026:     st2026 -bootstrap -manifest sources/MANIFEST -o %s\n",
            strike.height, ST_FONT_HEIGHT, path);
}

/*
 *  Keep the window honest while the image is asleep.
 *
 *  ST_interp_run does not return while every process is waiting on a Delay
 *  -- the scheduler sleeps inside it -- so the pump in do_run runs only
 *  between bytecode slices, and a slice that spans several delays spans
 *  seconds of wall clock.  DisplayScreen>>flash: reverses a rectangle,
 *  waits 60 ms, reverses it back and waits again; serviced only at slice
 *  boundaries the window showed one of those two halves for a second at a
 *  time, which is how the confirm dialog's yes/no switches came to sit in
 *  reverse video until the pointer went back over them.
 *
 *  Safe to touch SDL from here for the same reason the pump in do_run is:
 *  the idle wait sits inside SCHED_check_process_switch, which the
 *  interpreter calls between bytecodes, so no Smalltalk code is part-way
 *  through reading the Form a resize would replace -- and here no process
 *  is running at all.
 *
 *  Only the thread that installed this may talk to SDL, and only an open
 *  window can be pumped.  A close seen here is remembered rather than acted
 *  on: the run loop owns the decision to stop, and swallowing the event
 *  would lose it.
 */
static st_thread_id run_thread;
static int          idle_saw_close;
static void         run_inject_script(void);

/*
 *  The window, opened -- or tried -- when the image first has a display
 *  Form.  The run loop opened it as a slice ended, and only there, so a
 *  start-up that waited within its first slice of 20,000 bytecodes -- on a
 *  Delay, on a Semaphore, on the input it was about to ask for -- had no
 *  window for as long as it waited: `Display beDisplay' and a Delay of
 *  300 ms answered `Sensor hasWindow' false after it, and a start-up that
 *  then waited for good ended `every process was blocked; nothing could
 *  run' with no window ever shown, the window being the one thing that
 *  could have ended the wait (Bugs10 SIDE-125).  So the idle pump opens it
 *  too (pump_while_idle), and a window still to open is a wait the window
 *  can end (window_can_end_a_wait), and the scheduler idles for it rather
 *  than give its verdict.  The two places share this: window_tried, which
 *  the injection below asks, and window_failed with its reason, which a
 *  failed open in the idle pump leaves for the run loop to say and end the
 *  run on, as a failed open in the run loop does.
 */
static int          window_tried;
static int          window_failed;
static char         window_error[256];

/*  A display Form to open a window on, and no window yet (Bugs10 SIDE-125).  */
static int
window_to_open(void)
{
    gfx_form    form;

    return !GFX_is_open() && !window_failed && !idle_saw_close
        && GFX_display_form() != ST_NIL
        && GFX_form_from_oop(GFX_display_form(), &form);
}

/*
 *  Open the window on the display Form, and say how it came out: -1, with
 *  window_error set, if it could not be opened; 0 otherwise, open or with
 *  no Form to open it on yet.  From the run loop between slices, and from
 *  the idle pump while every process waits (Bugs10 SIDE-125).
 */
static int
open_the_window(void)
{
    gfx_form    form;

    if (GFX_is_open() || GFX_display_form() == ST_NIL)
        return 0;
    window_tried = 1;
    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return 0;
    if (GFX_open("Smalltalk-2026", form.width, form.height,
                 window_error, sizeof window_error) != 0) {
        window_failed = 1;
        return -1;
    }
    {
        int ww = 0, wh = 0;

        /*  Opening may have resized the screen to the window.  */
        GFX_form_from_oop(GFX_display_form(), &form);
        GFX_window_size(&ww, &wh);
        char    geom[256];

        fprintf(stderr, "st2026: display %dx%d at %dx in a %dx%d "
                        "window, %s\n",
                form.width, form.height, GFX_scale(), ww, wh,
                GFX_presentation());
        /*
         *  The numbers behind that line.  A halftone that comes
         *  out uneven means two of these disagree and the scale
         *  believed the wrong one; printing them turns a round
         *  trip of screenshots into one line of a paste.
         */
        GFX_geometry(geom, sizeof geom);
        fprintf(stderr, "st2026: %s\n", geom);
    }
    return 0;
}

/*
 *  The window holds the image when it is the only thing that can end a
 *  wait: no delay armed, no socket outstanding, and the image waiting on
 *  its input.  Then the scheduler stays in its idle loop until the window
 *  says something, and two things that used to happen between slices have
 *  to happen in here instead, or never happen at all.
 *
 *  A close.  The run loop is what acts on one, and with nothing to run the
 *  scheduler never returns to it, so the window would close on a VM that
 *  went on waiting.  Asking the scheduler to stop is what returns control:
 *  it gives up with no verdict, and the run loop then sees the close and
 *  ends the run as `the window was closed'.  With a delay armed too (Bugs10
 *  SIDE-121).  The close used to wait for the delay, on the grounds that
 *  the delay would return; but what returns to the run loop is the end of
 *  a slice, 20,000 bytecodes, and an image that wakes on a delay to run a
 *  few hundred of them and then waits on another -- the desktop waiting
 *  for input a frame at a time, which is what an idle desktop now does --
 *  took the close in only when the slice was done: a desktop that waited
 *  on a one-second Delay in a loop was closed (by the SIGTERM SDL turns
 *  into a close) 21 seconds after it was asked.  The run is over once the
 *  window is closed, whatever the delay was for.
 *
 *  A script.  -inject posts its events between slices, and with nothing to
 *  run there are no slices, so a script that does a blocking do-it could
 *  post nothing after it -- not even the interrupt key that is the way out
 *  (Bugs10 GUI-9).  While the window holds the image the script goes on at
 *  one step a turn of this pump, and `w N' waits N turns.  Not while a
 *  delay or a socket is outstanding: those waits end on their own, and a
 *  script timed in slices around them is timed as it always was.
 */
static void
pump_while_idle(void)
{
    if (!ST_thread_id_equal(ST_thread_self(), run_thread))
        return;
    /*
     *  A window still to open is opened here, where the run waits, and not
     *  only as a slice ends (Bugs10 SIDE-125; the comment above
     *  window_tried).  Here as safely as there: no process is running, and
     *  the resize that may follow the open is the one a pump makes here.
     *  One that fails stops the run, and the run loop says why.
     */
    if (window_to_open() && open_the_window() != 0) {
        SCHED_request_stop();
        return;
    }
    if (!GFX_is_open())
        return;
    if (!GFX_pump()) {
        idle_saw_close = 1;
        SCHED_request_stop();
        return;
    }
    if (inject_script && !SCHED_outside_wait_pending())
        run_inject_script();
}

/*
 *  The window can still end a wait (Bugs10 GUI-9): it is open, it has not
 *  been closed, and a process waits on the input semaphore that its events
 *  signal.  That last is InputState's process, and it is the one the
 *  interrupt key reaches.  Without it an event would wake nothing, and an
 *  image stuck with its window open is as stuck as one without.
 *
 *  Asked by the scheduler from the run's own thread -- `-run' starts no
 *  workers -- so reading the window here is reading it where it lives.
 *
 *  And a window still to open can end one, by being opened (Bugs10
 *  SIDE-125): the idle pump opens it, and from then on the window answers
 *  as above.  Without this a start-up that waited for good within its
 *  first slice was given the verdict before its window was ever opened.
 */
static int
window_can_end_a_wait(void)
{
    if (window_to_open())
        return 1;
    return GFX_is_open() && !idle_saw_close && SCHED_input_is_awaited();
}

/*
 *  A refused resize puts the old window back -- read from where it was
 *  parked, the new Rectangle's corner, which is reachable from the view
 *  until this store replaces it.  See screen_follows_display.
 */
static int
screen_keeps_old_window(st_oop view, st_oop rect, int corner_at,
                        const char *why)
{
    store_named(view, "window", OM_fetch_pointer((uint32_t) corner_at, rect));
    return screen_refused(why);
}

static int
screen_follows_display(int width, int height)
{
    st_oop  manager = image_global("ScheduledControllers");
    st_oop  rect_class = image_global("Rectangle");
    st_oop  screen;
    st_oop  view;
    st_oop  rect;
    st_oop  origin;
    st_oop  corner;
    st_oop  old_window;
    int     origin_at;
    int     corner_at;

    if (!is_instance(manager))
        return screen_refused("the image has no ScheduledControllers");
    if (!is_instance(rect_class))
        return screen_refused("the image has no Rectangle");
    if (!fetch_named(manager, "screenController", &screen))
        return screen_refused("ControlManager has no screenController field");
    if (!fetch_named(screen, "view", &view) || !is_instance(view))
        return screen_refused("the screen controller has no view");
    /*
     *  Everything that can be refused for the SHAPE of things is refused
     *  here, before anything is allocated or stored, so that only a failed
     *  allocation is left to happen after the view has been changed.
     *  The two fields must be among the two slots made below.
     */
    origin_at = instvar_index(rect_class, "origin");
    corner_at = instvar_index(rect_class, "corner");
    if (origin_at < 0 || origin_at > 1 || corner_at < 0 || corner_at > 1)
        return screen_refused("Rectangle has no origin and corner fields");
    if (!fetch_named(view, "window", &old_window))
        return screen_refused("View has no window field");

    /*
     *  Each object is stored where the image can see it BEFORE the next
     *  one is made (Bugs6 OM-7): the Rectangle into the view's window
     *  field as soon as it exists, each Point into the Rectangle as it is
     *  allocated.  The two Points used to sit in C locals across two more
     *  allocations, and a threshold collection landing in either would
     *  have freed them -- the walk rebuilds counts from the roots, and a C
     *  local is not one -- leaving the window Rectangle with a dangling
     *  origin: OM-1's shape, one allocation wide, on a resize.
     *
     *  The OLD window needs the same care, because a refusal puts it back
     *  and the store that installs the new Rectangle is the one that
     *  releases it.  The view's field was very likely its only reference:
     *  that store freed it at once (the Blue Book memory, or this one with
     *  no workers) or left it for the next collection, which the Points'
     *  allocations are exactly where to land.  It was kept in a C local
     *  and written back from there, so a refused resize could leave the
     *  view's window a freed entry -- which the next collection threads
     *  onto the free chain, and the window's class becomes a SmallInteger
     *  (Bugs07 FIXES-5).  So it is parked in the new Rectangle's corner
     *  before the Rectangle is published: from then until the corner Point
     *  replaces it, it is reachable from the view through the very object
     *  that displaced it, and the counted store that parks it holds it
     *  under either memory.  A refusal reads it back from there.  No
     *  Smalltalk runs while this does -- it is called from primitive 102
     *  or from the pump, on the one thread that runs the desktop -- so
     *  what the half-built Rectangle's corner holds meanwhile is this
     *  function's business alone.
     */
    rect = OM_instantiate_pointers(rect_class, 2);
    if (!OM_is_present(rect))
        return screen_refused("no room for the new window rectangle");
    OM_store_pointer((uint32_t) corner_at, rect, old_window);
    if (!store_named(view, "window", rect))
        return screen_refused("View has no window field");
    origin = make_point(0, 0);
    if (!OM_is_present(origin))
        return screen_keeps_old_window(view, rect, corner_at,
                                       "no room for the new window rectangle");
    OM_store_pointer((uint32_t) origin_at, rect, origin);
    corner = make_point(width, height);
    if (!OM_is_present(corner))
        return screen_keeps_old_window(view, rect, corner_at,
                                       "no room for the new window rectangle");
    OM_store_pointer((uint32_t) corner_at, rect, corner);

    /*  View>>setWindow: -- the window is in; now the two caches it invalidates.  */
    store_named(view, "viewport", ST_NIL);
    unlock_view(view, 0);
    return 1;
}

/*
 *  How many slices to wait before reading the next command.
 *
 *  The script used to be posted in one burst, which cannot drive a menu: a
 *  Smalltalk-80 menu tracks the pointer in a loop while the button is held,
 *  so down, move and up arriving in the same instant are seen by that loop
 *  as a button already released.  `w <slices>' gives the image time to run
 *  between events, which is what makes a scripted menu selection -- and so
 *  a scripted browser, and Phase J's thirty minutes of scripted input --
 *  possible at all.
 */
static int inject_wait;

/*
 *  Say so when a script does not parse, rather than posting the wreckage.
 *
 *  The argument to -inject IS the script; it is not a path to read one
 *  from.  Hand it a filename and every letter of that filename is read as a
 *  command -- the `d' of a directory becomes a button press, the `k' of
 *  "Smalltalk-2026" becomes `k -2026', and the image spends the rest of the
 *  run failing to turn -2026 into a Character.  That cost an afternoon
 *  once, and it cost it silently, so the parser now says what it threw away.
 *
 *  Capped, because a rejected script rejects most of itself and eight lines
 *  are enough to see what happened.
 */
static void
inject_reject(const char *what)
{
    static unsigned said;

    if (said >= 8)
        return;
    if (++said == 1)
        fprintf(stderr, "st2026: -inject takes the script itself, not the name "
                        "of a file holding one\n");
    fprintf(stderr, "st2026: -inject: ignoring %s\n", what);
}

static void
run_inject_script(void)
{
    const char *p = inject_script;

    if (inject_wait > 0) {
        --inject_wait;
        return;
    }
    while (p && *p) {
        char    what = *p++;
        long    a = 0;
        long    b = 0;

        while (*p == ' ')
            ++p;
        a = strtol(p, (char **) &p, 10);
        if (what == 'm') {
            while (*p == ' ')
                ++p;
            b = strtol(p, (char **) &p, 10);
            GFX_inject_mouse((int) a, (int) b);
        }  else if (what == 'd' || what == 'u') {
            char    note[96];

            if (a >= 136 && a <= 139) {
                /*  A held shift, control or lock: see the note at the top.  */
                GFX_inject_key((unsigned) a, what == 'd');
            }  else if (a < 128 || a > 135) {
                snprintf(note, sizeof note,
                         "button %ld -- codes are 128 to 135, or 136 to 139 "
                         "for a held key", a);
                inject_reject(note);
            }  else {
                GFX_inject_button((unsigned) a, what == 'd');
            }
        }  else if (what == 'k') {
            char    note[64];

            if (a < 0 || a > 255) {
                snprintf(note, sizeof note,
                         "key %ld -- codes are 0 to 255", a);
                inject_reject(note);
            }  else {
                GFX_inject_key((unsigned) a, 1);
                GFX_inject_key((unsigned) a, 0);
            }
        }  else if (what == 'W') {
            GFX_inject_wheel((int) a);
        }  else if (what == 'x') {
            GFX_inject_expose();
        }  else if (what == 'w') {
            while (*p == ' ' || *p == ';')
                ++p;
            inject_script = p;
            inject_wait = (int) a;
            return;                 /*  resume here after the wait  */
        }  else if (what != ' ' && what != ';') {
            char    note[64];

            snprintf(note, sizeof note, "'%c' -- not one of m d u k W w x",
                     what);
            inject_reject(note);
        }
        while (*p == ' ' || *p == ';')
            ++p;
    }
    inject_script = NULL;
    /*  The script is done: from here the desktop waits as a person's does
     *  (Bugs10 SIDE-121; run_may_wait).  */
    GFX_set_desktop_may_wait(run_may_wait);
}

static int write_screenshot(void);

static int
do_run(const char *path, uint64_t max_cycles)
{
    char        err[256];
    uint64_t    total = 0;
    /*
     *  Why the run ended.
     *
     *  There are four ways out of the loop below and they used to look
     *  identical from outside -- the same "stopped after N bytecodes" line
     *  whether the window had been closed, the image had nothing left to
     *  run, or a limit had been reached.  A system that stops on its own is
     *  the one case where the reason is the whole of what you want to know.
     */
    const char *why = "the image stopped";
    int         shot_failed = 0;        /*  see the screenshot below  */

    if (!hold_the_changes_file(path))
        return 1;
    if (load(path) != 0) {
        unmake_the_changes_file();
        return 1;
    }
    keep_the_changes_file();
    put_back_the_changes_file(path);
    say_if_the_source_is_missing(path);
    keep_changes_in_memory_if_unwritable(path);
    GFX_set_screen_hook(screen_follows_display);
    report_font_age(path);
    SCHED_reset();
    if (ST_interp_init(err, sizeof err) != 0) {
        fprintf(stderr, "st2026: %s\n", err);
        return 1;
    }
    run_thread = ST_thread_self();
    /*  The desktop's process is the run's own (Bugs10 INTERP-6).  */
    ST_interp_set_own_process(OM_fetch_pointer(ST_SCHEDULER_ACTIVE_PROCESS,
                                               SCHED_scheduler()));
    SCHED_set_idle_hook(pump_while_idle);
    SCHED_set_window_wait_hook(window_can_end_a_wait);
    /*  Timed in bytecodes, or not (Bugs10 SIDE-121; run_may_wait).  */
    run_may_wait = max_cycles == 0 && !wiggle;
    GFX_set_desktop_may_wait(run_may_wait && inject_script == NULL);
    while (st_vm.running) {
        total += ST_interp_run(SLICE_BYTECODES);
        /*  The idle pump could not open the window (Bugs10 SIDE-125).  */
        if (window_failed) {
            fprintf(stderr, "st2026: %s\n", window_error);
            return 1;
        }
        /*
         *  Scripted input goes in after the first slice, by which time the
         *  image has started its input process and can drain it.  Posting it
         *  before that would fill the queue and signal a semaphore nobody is
         *  waiting on yet.
         */
        /*
         *  And not before the window has been opened -- or tried: a
         *  script's leading `m X Y' was clamped to the image's 640x480
         *  because the first injection came one block before the open
         *  that fits the screen to the window (Bugs6 GUI-4).
         */
        if (inject_script && total >= SLICE_BYTECODES
         && (GFX_is_open() || window_tried))
            run_inject_script();
        /*
         *  Move the pointer, and nothing else.
         *
         *  A user resting a hand on the mouse posts a stream of motion and
         *  no buttons at all, which is a load nothing else here produces:
         *  two events and two semaphore signals per move, each waking a
         *  process that outranks the one running.  Reproducing that without
         *  a mouse is the only way to test it.
         */
        if (wiggle) {
            static int  step;
            gfx_form    form;

            if (GFX_form_from_oop(GFX_display_form(), &form)) {
                /*  A circle, so it keeps moving and stays on the screen.  */
                double  a = (double) step * 0.05;
                int     cx = form.width / 2;
                int     cy = form.height / 2;

                GFX_inject_mouse(cx + (int) (cos(a) * (form.width / 3)),
                                 cy + (int) (sin(a) * (form.height / 3)));
                ++step;
            }
        }
        if (max_cycles && total >= max_cycles) {
            why = "the bytecode limit was reached";
            break;
        }

        /*  And here as a slice ends, as ever (Bugs10 SIDE-125: there too).  */
        if (open_the_window() != 0) {
            fprintf(stderr, "st2026: %s\n", window_error);
            return 1;
        }
        if (GFX_is_open() && (idle_saw_close || !GFX_pump())) {
            why = "the window was closed";
            break;
        }
    }
    /*
     *  Write the display out as a portable bitmap, so what the image drew
     *  can be looked at without a window -- and so a headless run can prove
     *  it drew anything at all.  One that was asked for and could not be
     *  written, or its coverage plane, makes the run a failed one, said at
     *  the end below (Bugs10 FILES-3, GUI-12).
     */
    shot_failed = write_screenshot() != 0;
    if (GFX_write_coverage(shot_path) != 0)
        shot_failed = 1;
    {
        unsigned long   damages = 0, presents = 0;

        GFX_draw_counts(&damages, &presents);
        if (ST_env_switch("ST_DISPLAY_TRACE"))
            fprintf(stderr, "st2026: %lu draws to the display, %lu presented\n",
                    damages, presents);
    }
    if (GFX_events_dropped())
        fprintf(stderr, "st2026: %u input events were dropped -- the image "
                        "rebuilds its button state from this stream, so it "
                        "may have been left wrong\n",
                GFX_events_dropped());
    if (ST_quit_requested)
        why = "the image quit";
    if (st_vm.blocked_verdict)
        why = "every process was blocked; nothing could run";
    fprintf(stderr, "st2026: %s\n", why);
    fprintf(stderr, "st2026: stopped after %llu bytecodes; "
                    "%u collections reclaimed %u objects; "
                    "%u words and %u table entries free\n",
            (unsigned long long) total, st_om_collections, st_om_reclaimed,
            OM_core_left(), OM_oops_left());
    /*
     *  How deep is the sender chain?  A chain thousands of frames long means
     *  the image is descending without returning; a short one means the
     *  contexts are retained by something else.
     */
    if (ST_env_switch("ST_CHAIN")) {
        st_oop      ctx = st_vm.active_context;
        unsigned    depth = 0;
        char        name[128];

        while (OM_is_present(ctx) && depth < 100000) {
            ++depth;
            ctx = OM_fetch_pointer(0, ctx);     /*  sender or caller  */
        }
        fprintf(stderr, "  active sender chain is %u deep\n", depth);

        /*  And how many contexts are reachable from the scheduler?  */
        {
            st_oop      scheduler = OM_fetch_pointer(ST_ASSOCIATION_VALUE,
                                        ST_SCHEDULER_ASSOCIATION);
            st_oop      active;

            if (OM_is_present(scheduler)) {
                active = OM_fetch_pointer(1, scheduler);
                OM_class_name_of(OM_fetch_class(active), name, sizeof name);
                fprintf(stderr, "  active process is a%s\n", name);
                ctx = OM_fetch_pointer(1, active);
                depth = 0;
                while (OM_is_present(ctx) && depth < 100000) {
                    ++depth;
                    ctx = OM_fetch_pointer(0, ctx);
                }
                fprintf(stderr, "  its suspended chain is %u deep\n", depth);
            }
        }
    }

    /*
     *  Who refers to the contexts that will not die?  Walk back up the
     *  reference graph from one of them; the chain of referrers names the
     *  structure that is retaining the lot.
     */
    if (ST_env_switch("ST_WHO_REFERS")) {
        st_oop      target = ST_OOP_INVALID;
        st_oop      p;
        int         hop;

        for (p = OM_first_object(); p != ST_OOP_INVALID; p = OM_next_object(p)) {
            if (OM_fetch_class(p) == ST_CLASS_METHOD_CONTEXT) {
                target = p;
                break;
            }
        }
        for (hop = 0; hop < 12 && target != ST_OOP_INVALID; ++hop) {
            st_oop      referrer = ST_OOP_INVALID;
            uint32_t    field_no = 0;
            char        name[128];

            for (p = OM_first_object(); p != ST_OOP_INVALID;
                 p = OM_next_object(p)) {
                uint32_t    n;
                uint32_t    i;

                if (p == target || !OM_pointer_bit(p))
                    continue;
                n = OM_fetch_word_length(p);
                for (i = 0; i < n; ++i) {
                    if (OM_fetch_pointer(i, p) == target) {
                        referrer = p;
                        field_no = i;
                        break;
                    }
                }
                if (referrer != ST_OOP_INVALID)
                    break;
            }
            OM_class_name_of(OM_fetch_class(target), name, sizeof name);
            fprintf(stderr, "  16r%X (a%s) count=%u", (unsigned) target,
                    name, OM_count_bits(target));
            if (referrer == ST_OOP_INVALID) {
                fprintf(stderr, " <- nothing found\n");
                break;
            }
            OM_class_name_of(OM_fetch_class(referrer), name, sizeof name);
            fprintf(stderr, " <- field %u of 16r%X (a%s)\n", field_no,
                    (unsigned) referrer, name);
            target = referrer;
        }
    }

    /*  What is holding the object table open?  Count live objects by class. */
    if (ST_env_switch("ST_CLASS_CENSUS")) {
        st_oop      p;
        st_oop      classes[512];
        uint32_t    counts[512];
        int         used = 0;
        int         i;

        memset(counts, 0, sizeof counts);
        memset(classes, 0, sizeof classes);
        for (p = OM_first_object(); p != ST_OOP_INVALID; p = OM_next_object(p)) {
            st_oop  cls = OM_fetch_class(p);

            for (i = 0; i < used; ++i) {
                if (classes[i] == cls)
                    break;
            }
            if (i == used) {
                if (used >= 512)
                    continue;
                classes[used] = cls;
                counts[used]  = 0;
                ++used;
            }
            ++counts[i];
        }
        for (i = 0; i < used; ++i) {
            char    name[128];

            if (counts[i] < 200)
                continue;
            OM_class_name_of(classes[i], name, sizeof name);
            fprintf(stderr, "  %6u instances of %s\n", counts[i],
                    name[0] ? name : "?");
        }
    }
    if (GFX_is_open())
        GFX_close();
    SCHED_timer_stop();
    OM_shutdown();
    /*  A run the scheduler stopped for want of anything to run is a failed run (Bugs6 SCHED-5).  */
    if (st_vm.blocked_verdict)
        return 1;
    /*  And so is one whose screenshot was asked for and is not there (Bugs10 FILES-3, GUI-12).  */
    return shot_failed ? 1 : 0;
}

/*
 *  ----------  Serving  ----------
 *
 *  `st2026 -serve <image> [-workers n] [args...]': run the image on a pool of
 *  native threads, with no window, until asked to stop.
 *
 *  This is the run mode the worker pool was built for and the first one
 *  that uses it.  -run drives the interpreter on the main thread beside the
 *  SDL pump, and -bootstrap -eval runs on one thread too; only the parallel
 *  tests and the benchmark ever called WORKER_start.  A server is the
 *  opposite shape: no window, and every core running Smalltalk.
 *
 *  Worker 0 resumes the image's own startup process -- the one the image
 *  was bootstrapped with, `-startup 'RestServer serve'' or whatever the
 *  image holds -- exactly as -run would.  Every other worker joins the
 *  scheduler with nothing to run and takes ready processes as they appear;
 *  a process the listener forks for a request is picked up by whichever
 *  worker is idle, which is how one request runs on one core.
 *
 *  NOTHING IS COMPILED HERE.  BOOT_install_scheduler resolves globals
 *  through the bootstrap's own tables, which a loaded image does not have,
 *  so a startup expression cannot be given to -serve; it is given to
 *  -bootstrap and saved in the image.  What -serve does pass in is the
 *  words after its options, which the image reads back with
 *  `Smalltalk arguments' -- a configuration file's name, typically.
 *
 *  A desktop image run this way serves nothing.  usage() says so.  Its
 *  display loop, resumed with nobody at it, suspends the desktop's process
 *  at its first pass, where it went round headless on one worker for as
 *  long as the server ran (Bugs10 SIDE-120; ControlManager>>
 *  suspendWhileNobodyCanBeHere); with nothing else to run, the scheduler
 *  then finds every process waiting and the run stops.
 */

static st_atomic_int    serve_ready;        /*  worker 0 has the image up  */
/*
 *  The exit code.  Atomic because every worker whose run ends writes it
 *  -- three gave the scheduler's verdict in one instant under the thread
 *  sanitizer -- and the thread that started them reads it after they
 *  have all gone.
 */
static st_atomic_int    serve_status;

static void
serve_worker(st_worker *self, void *user)
{
    char    err[256];

    (void) user;
    if (self->index == 0) {
        /*
         *  ST_interp_init registers this thread's interpreter itself; a
         *  ST_interp_register before it would take a second slot for the
         *  same thread, and the root walk would read both.
         */
        if (ST_interp_init(err, sizeof err) != 0) {
            fprintf(stderr, "st2026: %s\n", err);
            ST_store_relaxed(&serve_status, 1);
            SCHED_request_stop();
            ST_store_release(&serve_ready, 1);
            return;
        }
        /*
         *  Own the startup process explicitly.  SCHED_active_process falls
         *  back to the scheduler's shared field when this worker's own is
         *  nil, and that field names whichever process some worker switched
         *  to LAST -- so the first switch on any other worker would have
         *  this one parking its registers into somebody else's process.
         *  The count is the one a running process's worker holds for it,
         *  which the switch releases when it moves on.
         */
        st_vm.active_process =
            OM_fetch_pointer(ST_SCHEDULER_ACTIVE_PROCESS, SCHED_scheduler());
        OM_increase_ref(st_vm.active_process);
        /*
         *  And say so where the other workers can see it, since a process
         *  adopted rather than switched to would otherwise look free to a
         *  terminate from one of them.
         */
        SCHED_publish_active();
        /*
         *  The run's own process, whose return off the bottom ends the
         *  pool; any other process's ends that process (Bugs10 INTERP-6).
         */
        ST_interp_set_own_process(st_vm.active_process);
        ST_store_release(&serve_ready, 1);
        ST_interp_run(0);
    }  else  {
        ST_interp_register();
        /*
         *  Wait for the image to be up -- and POLL while waiting, because a
         *  collection worker 0 triggers during its start waits for every
         *  started worker to park, and a thread asleep in a plain loop
         *  never does.
         */
        while (!ST_load_acquire(&serve_ready)) {
            WORKER_poll();
            ST_sleep_ns(100000);
        }
        if (!SCHED_stop_requested()) {
            SCHED_enter_idle();
            if (st_vm.running)
                ST_interp_run(0);
        }
    }
    /*
     *  This worker's run is over.  If nobody asked for that -- no signal,
     *  no `Smalltalk quit' -- the image stopped on its own: the scheduler's
     *  verdict, a stack that overflowed, memory that ran out.  That is a
     *  failure, and the exit code says so.  Either way one worker leaving
     *  ends the pool: with one gone, `every worker idle' can never again be
     *  true for the rest, and they would wait for ever.
     */
    if (!SCHED_stop_requested() && !ST_quit_requested)
        ST_store_relaxed(&serve_status, 1);
    SCHED_request_stop();
    NET_wake();
    ST_interp_unregister();
}

#ifdef ST_WINDOWS
static BOOL WINAPI
on_console_control(DWORD kind)
{
    (void) kind;
    /*  A request to an image that takes them; see on_stop_signal.  */
    if (!NET_ask_stop())
        SCHED_request_stop();
    NET_wake();
    return TRUE;
}

static void
install_stop_handlers(void)
{
    SetConsoleCtrlHandler(on_console_control, TRUE);
}
#else
/*
 *  Async-signal-safe by construction: atomic loads and stores, one
 *  exchange, and one write(2) to the network thread's wake pipe.  Nothing
 *  here takes a lock or allocates.
 *
 *  A REQUEST to an image that takes requests, and a stop of the pool
 *  otherwise (Bugs07 NET-5).  This used to stop the pool every time, and
 *  so no Smalltalk ever ran after the signal: `RestServer serve' never got
 *  to close its listener or let a single request finish, and every client
 *  with one in flight had its connection closed with no reply.  An image
 *  that has asked `Socket stopRequested' is now told and left running;
 *  one that never asked is stopped at once as before; a second signal is
 *  a stop whichever it is.  watch_the_stop keeps the grace clock.
 */
static void
on_stop_signal(int sig)
{
    (void) sig;
    if (!NET_ask_stop())
        SCHED_request_stop();
    NET_wake();
}

static void
install_stop_handlers(void)
{
    struct sigaction    sa;

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    /*
     *  A write to a client that has gone raises SIGPIPE, and the default
     *  disposition ends the process.  The socket layer asks per call and
     *  per socket where the platform allows; this covers the rest.
     */
    signal(SIGPIPE, SIG_IGN);
}
#endif

/*
 *  How long a stop waits for a worker that is inside a native call -- a
 *  database driver, a file system -- once its statement has been
 *  cancelled, before the process ends without it (Bugs10 FILES-9; see
 *  do_serve).  Long enough for a cancelled call to come back, which takes
 *  milliseconds; short beside a service manager's stop timeout.
 */
#define STOP_NATIVE_SECONDS     2

/*
 *  The main thread's part of a stop the image was asked for (Bugs07 NET-5):
 *  wait for the pool to wind down, and stop it if the image has not quit
 *  within the grace period of being asked.
 *
 *  The image is given the request rather than stopped (on_stop_signal) so
 *  that it can close its listener and let the requests in flight finish.
 *  An image that asked and then never quits -- a request that never ends,
 *  a loop that read the flag and forgot to act on it -- must still not
 *  turn SIGTERM into a no-op: a service manager would wait out its own
 *  timeout and SIGKILL, which takes the changes file and every reply with
 *  it.  So the clock starts when the request is first seen here, and when
 *  it runs out the pool is stopped as a signal used to stop it.
 *
 *  This thread is no worker and never touches the object memory, so it
 *  sleeps in plain slices; a twentieth of a second is soon enough for a
 *  clock counted in seconds and is nothing on an idle server.
 */
static void
watch_the_stop(void)
{
    int64_t grace    = NET_stop_grace_ms() * 1000000;
    int64_t asked_at = -1;

    while (!SCHED_stop_requested()) {
        if (NET_stop_pending()) {
            int64_t now = ST_time_monotonic_ns();

            if (asked_at < 0)
                asked_at = now;
            else if (now - asked_at >= grace) {
                fprintf(stderr, "st2026: the image did not stop within %lld "
                                "s of being asked; stopping it\n",
                        (long long) (grace / 1000000000));
                SCHED_request_stop();
                NET_wake();
                break;
            }
        }
        ST_sleep_ns(50 * 1000000);
    }
}

/*
 *  A word on standard error when a served image's changes file is near the
 *  4194304 bytes a method's source position can reach (Bugs08 COMP-24).
 *
 *  cut_back_the_changes_file, above, takes away what the starts of a
 *  served image append; what is left is the file the image was saved
 *  with, which can itself be near the limit, and each start appends its
 *  services to it.  Past the limit every compile is refused, so every
 *  service fails to load, on every start, and the refusal named only
 *  "source file 2".  This says so while there is still room, and what to
 *  do about it, as the refusal in
 *  CompiledMethod>>checkSourcePosition:inFile: now does at the limit.
 */
#define CHANGES_NEARLY_FULL     (3584LL * 1024)     /*  3.5 MB of 4  */

static void
warn_if_changes_nearly_full(const char *image_path)
{
    char        path[1024];
    int64_t     size;

    if (changes_file_of(image_path, path, sizeof path) <= 0)
        return;
    size = file_size_of(path);
    if (size < CHANGES_NEARLY_FULL)
        return;
    fprintf(stderr,
            "st2026: %s is %lld bytes; a method's source must start before\n"
            "st2026: byte 4194304, and past it nothing compiles -- not even\n"
            "st2026: a service loading for its first request.  Build the\n"
            "st2026: image again, or open it with -run, send Smalltalk\n"
            "st2026: condenseChanges, and save it.\n",
            path, (long long) size);
}

static int
do_serve(const char *path, unsigned workers, int argc, char **argv)
{
    /*
     *  Sixty-four is the size of both the worker table and the interpreter
     *  registry, and the main thread is not a worker but does register in
     *  some modes; sixty-three leaves the room.
     */
    if (workers > ST_MAX_WORKERS - 1) {
        fprintf(stderr, "st2026: -workers %u is more than this build holds; "
                        "using %u\n", workers, ST_MAX_WORKERS - 1);
        workers = ST_MAX_WORKERS - 1;
    }
    if (workers == 0) {
        /*
         *  Four workers per CPU, not one per CPU less one.  WORKER_start's
         *  own default reserves a core for the SDL pump, which a server
         *  has not got; and a server's workers spend much of their time
         *  parked inside the database driver, where a worker holds its
         *  thread but no core (worker.h, `Blocking outside the object
         *  memory').  A pool the size of the machine then leaves cores
         *  idle while the pool waits on the database; four times the
         *  machine keeps them busy, and a worker with nothing to do costs a
         *  parked thread and nothing else.  The cap is the table's, and
         *  is applied silently here because nobody asked for a number.
         */
        int cpus = ST_cpu_count();

        workers = (unsigned) (cpus > 0 ? cpus : 1) * 4;
        if (workers > ST_MAX_WORKERS - 1)
            workers = ST_MAX_WORKERS - 1;
    }
    if (!hold_the_changes_file(path))
        return 1;
    if (load(path) != 0) {
        unmake_the_changes_file();
        return 1;
    }
    keep_the_changes_file();
    put_back_the_changes_file(path);
    cut_back_the_changes_file(path);
    say_if_the_source_is_missing(path);
    keep_changes_in_memory_if_unwritable(path);
    warn_if_changes_nearly_full(path);
    /*
     *  Nobody is ever at a server: no window opens and no input comes.  An
     *  image saved from a running desktop brings the desktop's process with
     *  it, recorded as the desktop's, and here it is resumed into its loop,
     *  as a desktop image's own startup is; so the image took itself for a
     *  desktop, and a menu waited for ever for a click and an error or a
     *  halt opened a notifier nobody could see and stopped its process in
     *  it.  Said before the first bytecode, so that
     *  Object>>canOpenUserInterface answers no whatever the image brought
     *  (Bugs10 SIDE-117; gfx.h), and so that the loop suspends the
     *  desktop's process at its first pass rather than go round headless
     *  on a worker for as long as the server runs (Bugs10 SIDE-120).
     */
    GFX_set_windowless();
    SCHED_reset();
    if (ST_net_init() != 0)
        return 1;
    NET_set_arguments(argc, argv);
    install_stop_handlers();
    ST_store_seq(&serve_ready, 0);
    ST_store_relaxed(&serve_status, 0);

    if (WORKER_start(workers, serve_worker, NULL) != 0) {
        fprintf(stderr, "st2026: cannot start the worker pool\n");
        return 1;
    }
    fprintf(stderr, "st2026: serving %s on %u worker%s\n", path, WORKER_count(),
            WORKER_count() == 1 ? "" : "s");
    /*
     *  WORKER_stop is the join, after the grace clock of a stop the image
     *  was asked for.  Then the network, which the workers armed sockets
     *  on until their last bytecode; then the timer; then the memory --
     *  do_run's order.
     */
    watch_the_stop();
    /*
     *  A worker waiting inside the database driver sees the stop only when
     *  the driver returns, and nothing here could hurry it: SIGTERM was
     *  answered 37 s later behind a locked SQLite database, and with the
     *  driver's default Timeout two of them had not stopped the server in
     *  130 s (Bugs10 FILES-9).  So every statement a worker waits on is
     *  cancelled -- where the driver honours it the cancelled call answers
     *  an error and the worker goes on to its next bytecode, where it sees
     *  the stop -- and a worker still in a native call STOP_NATIVE_SECONDS
     *  after that (SQLite's driver, which takes the cancel and goes on
     *  waiting; a connect or a commit, which no SQLCancel reaches; a file
     *  system that does not answer) is not waited for: it holds nothing of
     *  the object memory, the file primitives write with write(2), so what
     *  the image wrote is with the kernel already, and the process ends
     *  without it.  Nothing after the join is run then -- the network and
     *  the memory are not taken down under a thread that may come back
     *  into them.
     */
    ST_odbc_cancel_waits();
    if (!WORKER_stop_within((int64_t) STOP_NATIVE_SECONDS * 1000000000)) {
        fprintf(stderr, "st2026: a worker was still inside a native call "
                        "%d s after the stop; stopping without it\n",
                STOP_NATIVE_SECONDS);
        fprintf(stderr, "st2026: %s\n",
                ST_quit_requested ? "the image quit"
                : ST_load_relaxed(&serve_status) == 0 ? "stopped as asked"
                : "the image stopped on its own");
        fflush(NULL);
        _exit(ST_load_relaxed(&serve_status));
    }
    NET_shutdown();
    SCHED_timer_stop();
    fprintf(stderr, "st2026: %s\n",
            ST_quit_requested ? "the image quit"
            : ST_load_relaxed(&serve_status) == 0 ? "stopped as asked"
            : "the image stopped on its own");
    OM_shutdown();
    return ST_load_relaxed(&serve_status);
}

/*
 *  An error the 1983 library reports the 1983 way, with nobody to see it.
 *
 *  Under the bluebook profile an unhandled error is not an exception.
 *  Object>>error:, doesNotUnderstand:, halt and the rest open a NotifierView
 *  -- NotifierView class>>openContext:label:contents: -- and a compiler
 *  error with no requestor opens a SyntaxError view; each method's last act
 *  is `Processor activeProcess suspend': the process waits, for ever if
 *  need be, for somebody to choose proceed, debug or accept in the window.
 *  Under -eval there is no window and no controller loop (the startup
 *  process that would run one is not running), so nothing can ever answer
 *  the notifier, and the expression has no answer to print.  Bugs07 COMP-8.
 *
 *  So the evaluation ends there, as an unhandled error, and says what the
 *  window would have said: primitive 88 asks this hook before it parks a
 *  process, and when the process is the expression's own and is
 *  suspending inside one of the two methods below, the hook takes the
 *  method's text argument and stops the run.  Any other suspend -- a
 *  process that suspends itself for a fork to resume, or anything the
 *  st2026 library does -- is left alone.
 *
 *  The methods are looked up afresh by every evaluate, in the image being
 *  built, and held while the run lasts; a profile without these classes
 *  simply has nothing to match.
 */
static const struct {
    const char *class_name;
    const char *selector;           /*  a class-side method  */
    unsigned    text_argument;      /*  which argument says what happened  */
    const char *prefix;
} notifier_openers[] = {
    { "NotifierView", "openContext:label:contents:",        1, "" },
    { "SyntaxError",  "errorInClass:withCode:errorString:", 2, "syntax error: " },
};

#define NOTIFIER_OPENERS \
    (sizeof notifier_openers / sizeof notifier_openers[0])

static st_oop   notifier_methods[NOTIFIER_OPENERS] = { ST_NIL, ST_NIL };
static char     notifier_text[256];
static int      notifier_opened;

static st_oop
class_side_method(const char *class_name, const char *selector)
{
    st_oop      assoc = BOOT_lookup_global(class_name, NULL);
    st_oop      cls;
    st_oop      dict;
    uint32_t    capacity;
    uint32_t    slot;

    if (!OM_is_object(assoc))
        return ST_NIL;
    cls = OM_fetch_pointer(ST_ASSOCIATION_VALUE, assoc);
    if (!OM_is_object(cls))
        return ST_NIL;
    dict = OM_fetch_pointer(ST_CLASS_METHOD_DICT, OM_fetch_class(cls));
    if (!OM_is_object(dict))
        return ST_NIL;
    capacity = OM_method_dict_capacity(dict);
    for (slot = 0; slot < capacity; ++slot) {
        st_oop  key = OM_method_dict_key(dict, slot);
        char    text[64];

        if (!OM_is_object(key))
            continue;
        OM_string_of(key, text, sizeof text);
        if (strcmp(text, selector) == 0)
            return OM_method_dict_value(dict, slot);
    }
    return ST_NIL;
}

static int
eval_suspend_hook(st_oop process)
{
    st_oop      ctx = st_vm.active_context;
    unsigned    depth;
    unsigned    k;

    if (process != st_vm.active_process)
        return 0;
    for (depth = 0; depth < 64 && OM_is_object(ctx); ++depth) {
        st_oop  method = OM_fetch_class(ctx) == ST_CLASS_METHOD_CONTEXT
                             ? OM_fetch_pointer(ST_CTX_METHOD, ctx) : ST_NIL;

        for (k = 0; k < NOTIFIER_OPENERS; ++k) {
            st_oop  text;
            size_t  n;

            if (!OM_is_object(method) || method != notifier_methods[k])
                continue;
            text = OM_fetch_pointer(ST_CTX_TEMP_FRAME_START
                                    + notifier_openers[k].text_argument, ctx);
            snprintf(notifier_text, sizeof notifier_text, "%s",
                     notifier_openers[k].prefix);
            n = strlen(notifier_text);
            if (OM_is_object(text) && !OM_pointer_bit(text))
                OM_string_of(text, notifier_text + n, sizeof notifier_text - n);
            notifier_opened = 1;
            ++st_vm.unhandled_errors;
            st_vm.running = 0;
            return 1;
        }
        ctx = OM_fetch_pointer(ST_CTX_SENDER, ctx);
    }
    return 0;
}

/*
 *  Build an image from source and, optionally, evaluate an expression in it.
 *
 *  Evaluating means compiling the expression as the body of a method,
 *  standing up a context whose sender is nil, and running until it returns.
 *  A return with no sender has nowhere to push its answer, so the
 *  interpreter keeps it and stops -- see st_vm.return_value.
 *
 *  `self' in the expression is `receiver': nil for everything the command
 *  line asks, and the answer itself when -eval asks that answer for its
 *  printString (Bugs07 COMP-10).
 */
static st_oop
evaluate_with(const char *expression, st_oop receiver,
              char *errbuf, size_t errlen)
{
    st_compile_context  ctx;
    st_compile_result   res;
    st_oop              context = ST_NIL;
    st_oop              method = ST_NIL;
    st_oop              image_active = ST_NIL;
    st_held             given;
    st_held             held;
    st_held             kept;
    uint32_t            slots;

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
    ctx.dialect            = eval_dialect;

    /*
     *  Compiled as a BODY, not as a method.
     *
     *  This used to guess: a caret anywhere in the text meant "already a
     *  method body" and it was wrapped as `doIt <text>', and anything else
     *  as `doIt ^<text>'.  The guess is wrong in both directions.  Text
     *  with a caret inside a block -- `coll detect: [:x | ^x]' -- got no
     *  return and answered self; and text with temporaries, which every
     *  multi-statement expression needs, could not be written at all,
     *  because `doIt ^| x | ...' is not a method.
     *
     *  The compiler is told instead: no pattern, and the last statement's
     *  value is the answer.  `| a | a := 2. a * 3' works now, and so does
     *  an explicit ^ wherever it appears.
     */
    ctx.no_pattern = 1;
    /*
     *  The text itself, not a copy of it (Bugs5 DOCS-1).  It went through
     *  `char source[4096]' and snprintf, which cut anything longer off
     *  without a word and compiled the rest: `-eval "$(cat program.st)"',
     *  which chapter 2 recommends, ran part of a program and exited 0, or
     *  complained of an unterminated string the program does not contain.
     *  With no pattern to prepend there was never anything to copy for.
     */
    /*
     *  The receiver can be an object only the caller's C frame names -- the
     *  answer of the evaluation before this one, which the next one's
     *  register clear forgets -- and the compile allocates.  Held until
     *  the context has it.
     */
    ST_hold_enter(&given);
    ST_hold(&given, &receiver);
    if (COMPILE_method(expression, &ctx, &res) != 0) {
        ST_hold_leave(&given);
        snprintf(errbuf, errlen, "%s", res.error);
        return ST_OOP_INVALID;
    }
    /*
     *  The method is held while its context is made, and the context while
     *  its Process is, until the interpreter has both: nothing else the
     *  walk sees refers to either, and with every bootstrap window closed
     *  the forced collections found this one last -- the -eval method
     *  freed under its context, and a SIGSEGV naming method 0 (Bugs07
     *  OM-5, COMP-3).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &method);
    ST_hold(&held, &context);
    method = res.method;

    /*
     *  As large as the method's own frame says, and never smaller than the
     *  32 slots this always had.  A fixed 32 was too few for any
     *  expression whose stack goes deeper than that: a brace of
     *  twenty-eight elements stopped with `a method overflowed its frame at
     *  32 slots' and -eval printed nil (Bugs07 X-11).  The interpreter
     *  sizes every context it makes for a send by ST_context_slots_for;
     *  this one is made by hand and now asks the same question.
     */
    slots = ST_context_slots_for(
                OM_fetch_pointer(ST_METHOD_HEADER_INDEX, method));
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      slots > 32 ? slots : 32);
    if (!OM_is_object(context)) {
        ST_hold_leave(&held);
        ST_hold_leave(&given);
        snprintf(errbuf, errlen, "out of memory building a context");
        return ST_OOP_INVALID;
    }
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, method);
    OM_store_pointer(ST_CTX_RECEIVER, context, receiver);
    /*
     *  The instruction pointer is stored one-relative and counts bytes from
     *  the start of the method, so it begins past the header and literals.
     */
    OM_store_pointer(ST_CTX_IP, context,
                     OM_int_oop((st_int)
                        (BOOT_method_initial_ip(method) + 1)));
    /*
     *  The stack begins ABOVE the temporaries.  A stack pointer of zero puts
     *  the first push on top of temporary zero, so a method that declares
     *  any variables overwrites them with its own working stack -- which
     *  looks exactly like a compiler bug and is not one.
     */
    OM_store_pointer(ST_CTX_SP, context,
                     OM_int_oop((st_int) ST_header_temporary_count(
                                    OM_fetch_pointer(0, method))));

    /*
     *  This thread is about to interpret, so the collector has to be able
     *  to see its stack.  provide_roots also visits the running thread
     *  unconditionally; both are cheap and only one of them can be
     *  forgotten.
     */
    ST_interp_register();
    /*  Not a memset: the frame holding the method and context is linked
     *  into st_vm (see ST_interp_clear_registers).  */
    ST_interp_clear_registers();
    st_vm.active_context = ST_NIL;
    /*
     *  Give the expression a green Process to be, before it runs.
     *
     *  Without one it is a bare context that the scheduler has never heard
     *  of, and that is fine right up until the expression FORKS.  When a
     *  forked process finishes it suspends, the scheduler looks for
     *  something else to run, finds nothing -- the expression that forked
     *  it is not on any ready list because it is not a process at all --
     *  and declares the image deadlocked, stopping the whole evaluation
     *  with whatever return value happened to be lying about.
     *
     *  This is a correctness fix on its own -- an expression that forks
     *  should be something the scheduler can return to -- and it is NOT a
     *  cure for the symptom that prompted it.  With MessageSend>>cull:
     *  added, every AnnouncerTest still passes singly while the expression
     *  that runs them all still answers nil, exactly as before.  So the
     *  driver not being a process was real and was not the cause; see
     *  task #59.
     */
    {
        st_oop  assoc = BOOT_lookup_global("Process", NULL);
        st_oop  cls   = OM_is_object(assoc)
                            ? OM_fetch_pointer(ST_ASSOCIATION_VALUE, assoc)
                            : ST_OOP_INVALID;

        if (OM_is_object(cls)) {
            st_oop  proc = OM_instantiate_pointers(cls, 4);

            if (OM_is_object(proc)) {
                OM_store_pointer(ST_LINK_NEXT, proc, ST_NIL);
                OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT, proc, context);
                OM_store_pointer(ST_PROCESS_PRIORITY, proc, OM_int_oop(4));
                OM_store_pointer(ST_PROCESS_MY_LIST, proc, ST_NIL);
                OM_increase_ref(proc);
                st_vm.active_process = proc;
            }
        }
    }
    ST_set_active_context(context);
    ST_hold_leave(&held);           /*  the interpreter holds them now  */
    ST_hold_leave(&given);          /*  and the context the receiver  */
    /*
     *  And say so in the Processor, for the length of the run.
     *
     *  The expression's Process was this worker's active process and not
     *  the image's: Processor's activeProcess field still named the
     *  startup process BOOT_install_scheduler put there.  The st2026
     *  library never noticed, because its ProcessorScheduler>>activeProcess
     *  asks the VM (primitive 241); 1983's reads the field.  So under the
     *  bluebook profile `Processor activeProcess' was a process that was
     *  not running, and every unhandled error ran for ever (Bugs07
     *  COMP-8): Object>>error: opens a NotifierView, which ends in
     *  `Processor activeProcess suspend', primitive 88 refuses to suspend
     *  a process that is not the active one, primitiveFailed is an error:,
     *  which opens another NotifierView, and so on, a notifier deeper each
     *  time, until two hundred million bytecodes later the budget said
     *  only that the expression did not finish.
     *
     *  The field is put back afterwards, counted and held while it is
     *  out: it is what a written image resumes, and -o writes the image
     *  after the evaluations -- including the one that closes its files.
     *  A switch during the run (a Delay, a fork) writes the field too, so
     *  this also stops an -eval that waited from leaving its own finished
     *  process there for the image to resume.
     */
    ST_hold_enter(&kept);
    ST_hold(&kept, &image_active);
    ST_hold_n(&kept, notifier_methods, NOTIFIER_OPENERS);
    if (OM_is_object(st_vm.active_process)) {
        image_active = OM_fetch_pointer(ST_SCHEDULER_ACTIVE_PROCESS,
                                        SCHED_scheduler());
        OM_increase_ref(image_active);
        OM_exchange_pointer(ST_SCHEDULER_ACTIVE_PROCESS, SCHED_scheduler(),
                            st_vm.active_process);
    }
    /*
     *  Which is what lets a 1983 notifier get as far as its suspend; the
     *  hook ends the run there (see eval_suspend_hook).
     */
    {
        unsigned    k;

        for (k = 0; k < NOTIFIER_OPENERS; ++k)
            notifier_methods[k] =
                class_side_method(notifier_openers[k].class_name,
                                  notifier_openers[k].selector);
    }
    notifier_opened = 0;
    ST_set_suspend_hook(eval_suspend_hook);
    st_vm.running      = 1;
    st_vm.return_value = ST_NIL;
    if (ST_env_switch("ST_EVAL_TRACE"))
        ST_trace_set(getenv("ST_EVAL_TRACE")[0] == 's' ? ST_TRACE_SENDS
                                                       : ST_TRACE_BYTECODES,
                     stderr);
    /*
     *  Generous, because the budget is only here to stop a runaway
     *  expression: two million was enough for a probe and not enough for a
     *  recursive block, and an expression that fails for want of budget
     *  looks exactly like one that is wrong.
     */
    /*
     *  A process the image already has ready above the expression's
     *  priority 4 runs first, as it would had the expression been
     *  resumed rather than installed (Bugs08 OM-18; see there).
     */
    SCHED_look_at_ready_lists();
    /*
     *  The expression's process is the run's own: its return off the
     *  bottom is the answer, and any other process's is a process ended
     *  (Bugs10 INTERP-6; see do_return).
     */
    ST_interp_set_own_process(st_vm.active_process);
    ST_interp_run(evaluate_budget);
    ST_interp_set_own_process(ST_OOP_INVALID);
    ST_trace_set(ST_TRACE_OFF, NULL);
    ST_set_suspend_hook(NULL);
    {
        unsigned    k;

        for (k = 0; k < NOTIFIER_OPENERS; ++k)
            notifier_methods[k] = ST_NIL;
    }
    if (OM_is_object(image_active)) {
        OM_exchange_pointer(ST_SCHEDULER_ACTIVE_PROCESS, SCHED_scheduler(),
                            image_active);
        OM_decrease_ref(image_active);
    }
    ST_hold_leave(&kept);
    if (notifier_opened) {
        snprintf(errbuf, errlen, "stopped in a notifier: %s", notifier_text);
        return ST_OOP_INVALID;
    }
    if (st_vm.running) {
        snprintf(errbuf, errlen, "expression did not finish in %llu bytecodes",
                 (unsigned long long) evaluate_budget);
        return ST_OOP_INVALID;
    }
    return st_vm.return_value;
}

static st_oop
evaluate(const char *expression, char *errbuf, size_t errlen)
{
    return evaluate_with(expression, ST_NIL, errbuf, errlen);
}

/*
 *  Dump a method: its header, its literal frame, and its bytecodes.
 *
 *  The image can do this itself -- CompiledMethod>>symbolic is in the 1983
 *  sources -- but it needs a working image to do it, which is exactly what
 *  one does not have when a method is misbehaving.  This reads the bytes.
 */
static int
do_disasm(const char *path, const char *class_name, const char *selector)
{
    st_oop      cls;
    st_oop      method;
    st_oop      header;
    uint32_t    literals;
    uint32_t    start;
    uint32_t    n;
    uint32_t    i;
    int         meta = 0;
    char        name[128];

    if (load(path) != 0)
        return 1;

    snprintf(name, sizeof name, "%s", class_name);
    /*  "Foo class" names the metaclass, where class-side methods live.  */
    {
        char   *space = strstr(name, " class");

        if (space) {
            *space = '\0';
            meta = 1;
        }
    }
    /*
     *  Looked up in the image's own Smalltalk, not the builder's table:
     *  this reads an image off disk, and nothing built it in this process.
     *  Through image_global, which reads Smalltalk in either shape: a walk
     *  of its own here read only 1983's, and found no class in a
     *  pharo-collections or pharo-weak image (Bugs10 SIDE-101).
     */
    cls = image_global(name);
    if (!OM_is_present(cls)) {
        fprintf(stderr, "st2026: no class named %s\n", name);
        return 1;
    }
    if (meta)
        cls = OM_fetch_class(cls);

    /*  Up the chain, as a send would go.  */
    method = ST_NIL;
    {
        st_oop  search = cls;

        while (OM_is_present(search) && !OM_is_present(method)) {
            st_oop      dict = OM_fetch_pointer(1, search);
            uint32_t    capacity = OM_method_dict_capacity(dict);
            uint32_t    slot;

            for (slot = 0; slot < capacity; ++slot) {
                st_oop      key = OM_method_dict_key(dict, slot);
                char        text[128];

                if (!OM_is_present(key))
                    continue;
                OM_string_of(key, text, sizeof text);
                if (strcmp(text, selector) == 0) {
                    method = OM_method_dict_value(dict, slot);
                    break;
                }
            }
            search = OM_fetch_pointer(0, search);    /*  superclass  */
        }
    }
    if (!OM_is_present(method)) {
        fprintf(stderr, "st2026: %s does not understand #%s\n",
                class_name, selector);
        return 1;
    }

    header   = OM_fetch_pointer(0, method);
    literals = ST_header_literal_count(header);
    start    = BOOT_method_initial_ip(method);
    n        = OM_fetch_byte_length(method);

    printf("%s>>%s\n", class_name, selector);
    printf("  header      : %lld (flag %u, %u temporaries, %u literals%s)\n",
           (long long) OM_int_value(header),
           ST_header_flag_value(header),
           ST_header_temporary_count(header),
           literals,
           ST_header_large_context(header) ? ", large context" : "");
    for (i = 0; i < literals; ++i) {
        char    text[128];

        ST_print_object(OM_fetch_pointer(1 + i, method), text, sizeof text);
        printf("  literal %-3u : %s\n", i, text);
    }
    /*  The last three bytes are the source pointer, not code.  */
    if (n > start + 3)
        n -= 3;
    printf("  bytecodes   : %u..%u\n", start, n - 1);
    for (i = start; i < n; ++i) {
        char        text[128];
        uint8_t     b = (uint8_t) OM_fetch_byte(i, method);
        unsigned    extra = ST_bytecode_operand_bytes(b);
        unsigned    k;

        ST_bytecode_name(b, text, sizeof text);
        printf("    %4u: %3u", i, b);
        for (k = 1; k <= extra && i + k < n; ++k)
            printf(" %3u", (unsigned) (uint8_t) OM_fetch_byte(i + k, method));
        for (k = extra; k < 2; ++k)
            printf("    ");
        printf("  %s\n", text);
        i += extra;
    }
    return 0;
}

/*
 *  Write the display out as a portable bitmap, so what the image drew can be
 *  looked at without a window -- and so a headless run can prove it drew
 *  anything at all.  Used by -run and by -bootstrap alike: a bootstrapped
 *  image has a Display of its own now, and being able to see what it put
 *  there is the only way to tell drawing from not drawing.
 *
 *  Answers 0 when the screenshot was written or none was asked for, and -1
 *  when one was asked for and is not there, having said why.  It answered
 *  nothing, and the run that asked for it exited 0 whatever happened: a
 *  path that could not be opened was one line on standard error, and the
 *  bitmap went out through fputc and fclose with neither result looked at,
 *  so on a full disk `wrote /dev/full, 153600 of 307200 pixels are ink' was
 *  printed over a file that held nothing, and a script that judged the run
 *  by its status went on to read a file that was not there, or yesterday's
 *  (Bugs10 FILES-3, GUI-12).  The headless GUI tests judge every run by
 *  this file, and -eval's answer was given the same check by Bugs08
 *  FILES-9: what was asked for and did not happen is a failed run.
 */
static int
write_screenshot(void)
{
    gfx_form    form;
    FILE       *f;
    int         x;
    int         y;
    long        ink = 0;
    int         werr = 0;

    if (!shot_path)
        return 0;
    /*
     *  A run with no Display to write -- an image whose Display was never
     *  set up -- has nothing to show, and that is said rather than passed
     *  over as though the file had been written.
     */
    if (GFX_display_form() == ST_NIL
     || !GFX_form_from_oop(GFX_display_form(), &form)) {
        fprintf(stderr, "st2026: cannot write %s: the image has no "
                        "Display to take it from\n", shot_path);
        return -1;
    }
    errno = 0;
    f = ST_fopen(shot_path, "wb");
    if (!f) {
        fprintf(stderr, "st2026: cannot write %s%s%s\n", shot_path,
                errno ? ": " : "", errno ? strerror(errno) : "");
        return -1;
    }
    fprintf(f, "P1\n%d %d\n", form.width, form.height);
    for (y = 0; y < form.height && !werr; ++y) {
        for (x = 0; x < form.width; ++x) {
            uint16_t    word = form.bits[(size_t) y * form.raster + (x >> 4)];
            int         bit  = (word >> (15 - (x & 15))) & 1;

            ink += bit;
            if (fputc(bit ? '1' : '0', f) == EOF
             || fputc(x + 1 == form.width ? '\n' : ' ', f) == EOF) {
                werr = errno ? errno : EIO;
                break;
            }
        }
    }
    /*
     *  The buffered tail goes out at the flush, so the flush and the close
     *  are where a full disk is usually heard: both are part of the write.
     */
    if (!werr && (fflush(f) != 0 || ferror(f)))
        werr = errno ? errno : EIO;
    if (fclose(f) != 0 && !werr)
        werr = errno ? errno : EIO;
    if (werr) {
        fprintf(stderr, "st2026: cannot write %s: %s\n", shot_path,
                strerror(werr));
        return -1;
    }
    fprintf(stderr, "st2026: wrote %s, %ld of %d pixels are ink\n",
            shot_path, ink, form.width * form.height);
    return 0;
}

static int
bootstrap_is_directory(const char *path)
{
    return ST_path_kind(path, NULL) == 1;
}

/*
 *  What -eval prints: the answer's printString (Bugs07 COMP-10).
 *
 *  It printed the Xerox tracer's name for anything but a String, a Symbol,
 *  a SmallInteger, nil, true or false -- `aArray', `aFraction',
 *  `aOrderedCollection' -- which is neither the answer nor English, and
 *  every probe and every example had to end in `printString' by hand to
 *  see what it had asked for.  So the answer is asked, in the image, as a
 *  print it would ask it: `^self printString' evaluated with the answer as
 *  self.  A String or Symbol still prints as its own text, and nil, true,
 *  false and a SmallInteger as they always did, which is also what their
 *  printString says.
 *
 *  A printOn: of the user's can fail.  Its error is reported where it
 *  happens -- by the library's unhandled-error report under the st2026
 *  profile, by the notifier hook under bluebook -- and the answer is named
 *  by its class instead, with an article, the way Object>>printOn: would
 *  have.  print_answer answers whether the printString was what was
 *  printed, and -eval exits 1 when it was not.
 */
static void
print_text(st_oop text)
{
    uint32_t    n = OM_fetch_byte_length(text);
    uint32_t    k;

    for (k = 0; k < n; ++k)
        putchar((char) OM_fetch_byte(k, text));
    putchar('\n');
}

static int
is_text(st_oop p)
{
    return OM_is_object(p)
        && (OM_fetch_class(p) == ST_CLASS_STRING
         || OM_fetch_class(p) == BOOT_global("Symbol"));
}

static void
print_by_class(st_oop value)
{
    char    name[256];

    if (OM_class_name_of(value, name, sizeof name))
        printf("%s\n", name);          /*  a class names itself  */
    else if (OM_class_name_of(OM_fetch_class(value), name, sizeof name))
        printf("%s %s\n", strchr("AEIOU", name[0]) && name[0] ? "an" : "a",
               name);
    else {
        char    text[256];

        ST_print_object(value, text, sizeof text);
        printf("%s\n", text);
    }
}

static int
print_answer(st_oop value)
{
    char        err[512];
    char        text[256];
    st_oop      printed;
    st_held     shown;
    int         ok;

    if (is_text(value)) {
        print_text(value);
        return 1;
    }
    if (value == ST_TRUE) {
        /*
         *  ST_print_object says `aTrue', faithfully to the Xerox traces it
         *  reproduces (see trace.c); the answer to an expression is
         *  `true', as false's is `false' (Bugs6 COMP-4).
         */
        printf("true\n");
        return 1;
    }
    if (value == ST_NIL || value == ST_FALSE || OM_is_int(value)
     || !OM_is_object(value)) {
        ST_print_object(value, text, sizeof text);
        printf("%s\n", text);
        return 1;
    }
    /*
     *  Held across the second evaluation: its register clear forgets the
     *  first one's answer, and the fallback below still needs it.
     */
    ST_hold_enter(&shown);
    ST_hold(&shown, &value);
    printed = evaluate_with("^self printString", value, err, sizeof err);
    ok = printed != ST_OOP_INVALID && is_text(printed)
      && st_vm.unhandled_errors == 0 && !st_vm.blocked_verdict;
    if (ok)
        print_text(printed);
    else {
        if (printed == ST_OOP_INVALID)
            fprintf(stderr, "st2026: printing the answer: %s\n", err);
        else
            fprintf(stderr, "st2026: the answer's printString failed\n");
        print_by_class(value);
    }
    ST_hold_leave(&shown);
    return ok;
}

/*
 *  The changes file a bootstrap made for the image it was asked to write,
 *  until the image is written; see do_bootstrap.
 */
static char bootstrap_changes_made[1024];

/*
 *  The changes file already at the path, which the one the bootstrap made
 *  replaces once the image is written (Bugs08 FILES-25); see do_bootstrap.
 */
static char bootstrap_changes_replaces[1024];

static void
unmake_unused_bootstrap_changes(void)
{
    if (bootstrap_changes_made[0])
        (void) ST_remove(bootstrap_changes_made);
    bootstrap_changes_made[0] = '\0';
}

static int
do_bootstrap(const char *const *sources, const int *dialects, unsigned count,
             const char *out_path, const char *expression, const char *startup,
             int run_tests, const st_names *doctest_paths)
{
    st_bootstrap_result result;
    char                err[512];
    int                 shot_failed = 0;    /*  see the screenshot below  */

    /*
     *  A bootstrap opens no window and reads no input, for its -eval,
     *  -tests and -doctests as for the build, so a desktop loop one of them
     *  starts has nobody at it, as one under -serve has (Bugs10 SIDE-117;
     *  do_serve, gfx.h), and suspends its process at its first pass
     *  (Bugs10 SIDE-120).
     */
    GFX_set_windowless();
    if (BOOT_build_dialects(sources, dialects, count, &result) != 0) {
        fprintf(stderr, "st2026: bootstrap failed: %s\n", result.error);
        return 1;
    }
    fprintf(stderr, "st2026: %u classes, %u methods, %u symbols\n",
            result.classes_created, result.methods_compiled,
            result.symbols_interned);
    if (result.classes_rejected)
        fprintf(stderr, "st2026: %u class definitions this system cannot build "
                        "were skipped (named above)\n",
                result.classes_rejected);
    if (result.traits_rejected)
        fprintf(stderr, "st2026: %u classes were built without the traits they "
                        "asked for (named above)\n",
                result.traits_rejected);
    {
        /*
         *  Names nothing defined.  Capitalised ones are ordinary forward
         *  references -- Sensor, Display and Transcript are made when an
         *  image is built, long after the code using them is compiled.
         *
         *  A lower-case one is the block-argument fault, and the 1983
         *  library has four; this line used to say so, as "4 lower-case
         *  (probable source bugs)", and went on saying it after lib/
         *  Scope-Fixes corrected all four.  It was counting what the
         *  COMPILER met, and a superseded method takes its references with
         *  it.  So the question is asked of the finished image instead --
         *  the binding is still nil and a method dictionary still names it
         *  -- and each survivor is named with the method that reads it,
         *  because a count answers "how bad" and what one needs is "which".
         */
        const char *names[256];
        unsigned    n = BOOT_undeclared(names, 256);
        unsigned    named = n < 256 ? n : 256;  /*  the ones in names[]  */
        st_undeclared_use   still[32];
        unsigned    unfixed = BOOT_undeclared_still_read(still, 32);
        unsigned    i;

        if (n) {
            fprintf(stderr, "st2026: %u undeclared global%s:", n,
                    n == 1 ? "" : "s");
            {
                unsigned limit = ST_env_switch("ST_BOOT_LOG") ? named : 12;

                for (i = 0; i < named && i < limit; ++i)
                    fprintf(stderr, " %s", names[i]);
                if (n > i)
                    fprintf(stderr, " ... and %u more", n - i);
            }
            fprintf(stderr, "\n");
        }
        if (unfixed) {
            fprintf(stderr, "st2026: %u lower-case name%s nothing defines %s "
                            "still read by a loaded method -- a block "
                            "argument used outside its block:\n",
                    unfixed, unfixed == 1 ? "" : "s",
                    unfixed == 1 ? "is" : "are");
            for (i = 0; i < unfixed; ++i)
                fprintf(stderr, "  %-16s read by %s\n",
                        still[i].name, still[i].readers);
        }
    }

    /*
     *  The screen first: several class initializers ask Display how big it
     *  is, and a nil Display makes them fail for a reason that has nothing
     *  to do with what they are initialising.
     */
    if (!BOOT_install_display(640, 480))
        fprintf(stderr, "st2026: no display installed\n");

    {
        st_boot_init_report init;
        int                 status;

        if (out_path) {
            char    changes[CHANGES_NAME_MAX];

            snprintf(changes, sizeof changes, "%s.changes", out_path);
            /*
             *  The image's FileStream makes the changes file here, long
             *  before the image is written, and a build that then stops
             *  -- a startup that does not compile, a failed -tests or
             *  -doctests, an initializer that cannot run -- wrote no image
             *  and left `x.im.changes' (Bugs08 COMP-4).  One this run makes
             *  is taken away at exit unless the image was written; one that
             *  was there already is left as it was found.
             */
            /*
             *  Nor is a changes file that was there already the new
             *  image's.  Kept, it was the start of the new image's own: the
             *  build appended after it, and a change list or a recovery
             *  offered the work of the image that used to be at the path as
             *  this one's (Bugs08 FILES-25).  It cannot simply go either,
             *  since a build that stops leaves that image as it was, and it
             *  needs its changes.  So the build writes one of its own
             *  beside it, `<changes>.new', which takes the old one's place
             *  once the image is written; loaded, the image names its
             *  changes file after itself again (name_changes_file_after).
             */
            if (file_is_there(changes)) {
                snprintf(bootstrap_changes_replaces,
                         sizeof bootstrap_changes_replaces, "%s", changes);
                snprintf(changes, sizeof changes, "%s.changes.new", out_path);
                (void) ST_remove(changes);  /*  a stopped build's  */
            }
            /*
             *  And a changes file that cannot be made is said here, once,
             *  in a sentence, and the image's FileStream is not asked to
             *  make it (Bugs10 FILES-14).  It was asked, and when the path
             *  was a directory, or a name this process may not create, the
             *  errors its open raised were printed as they fell -- `open:,
             *  Is a directory', two `read:', then asFileStream:, file and
             *  close sent to nil from the half-made stream it answered,
             *  which went into SourceFiles -- and then `wrote x.im' and
             *  status 0, with nothing to say the image keeps its changes in
             *  memory.  It does, which is right: SourceFiles keeps the
             *  in-memory stream install_sources gave it, and the image
             *  saves it, as a start of the image does when its changes file
             *  cannot be written (keep_changes_in_memory_if_unwritable).
             *  The test is the one that start makes, an open to append
             *  that creates the file if it is not there; a file it creates
             *  is this run's, taken away below if no image is written.
             */
            {
                FILE   *probe = NULL;
                int     reason = 0;

                if (ST_path_kind(changes, NULL) == 1)
                    reason = EISDIR;
                else {
                    errno = 0;
                    probe = ST_fopen(changes, "ab");
                    if (!probe)
                        reason = errno ? errno : EACCES;
                    else
                        fclose(probe);
                }
                if (reason) {
                    fprintf(stderr, "st2026: %s cannot be made (%s); the "
                                    "image keeps its changes in memory, and "
                                    "saves them with itself\n",
                            changes, strerror(reason));
                    changes[0] = '\0';
                    bootstrap_changes_replaces[0] = '\0';
                }
            }
            if (changes[0]) {
                snprintf(bootstrap_changes_made,
                         sizeof bootstrap_changes_made, "%s", changes);
                atexit(unmake_unused_bootstrap_changes);
                BOOT_set_changes_file(changes);
            }
        }
        /*
         *  Its failure is the end of the build (Bugs07 X-12).  It answers
         *  -1 when there was no room to seed the symbol table -- before
         *  Smalltalk, the pools or any initializer -- and this went on
         *  regardless: `0 class initializers, 0 ran', a startup compiled
         *  against a library with no Smalltalk, and an image written or
         *  an expression evaluated in it as if nothing had happened.
         */
        status = BOOT_run_initializers(&init);
        if (status == -1) {
            fprintf(stderr, "st2026: the class initializers could not run:"
                            " there was no room to set up the symbol table"
                            " they need; no image is written and nothing is"
                            " evaluated\n");
            return 1;
        }
        /*
         *  And a filing send that did not finish (Bugs08 FIXES-4): the lock
         *  it was holding is held for good, so the image would hang at its
         *  first compile.  Stopped here, before the image is written.
         */
        if (status != 0) {
            fprintf(stderr, "st2026: the library could not be organized: %s;"
                            " no image is written and nothing is"
                            " evaluated\n", init.filing_failure);
            return 1;
        }
        fprintf(stderr, "st2026: %u class initializers, %u ran, %u skipped,"
                        " %u unfinished",
                init.defined, init.ran, init.skipped, init.unfinished);
        if (init.unfinished)
            fprintf(stderr, " (%s)", init.unfinished_names[0]
                            ? init.unfinished_names : init.first_unfinished);
        fprintf(stderr, "; %u of %u symbols in the library table\n",
                init.symbols_seeded, init.symbols_total);
    }

    /*
     *  What the image does when it wakes up.  A saved image needs a process
     *  to resume, and this is the only place that knows what that should be;
     *  it is a string so that it can be changed without changing C.
     */
    /*
     *  In -eval's dialect (Bugs5 OM-11): the startup is a doit like any
     *  other, and an image with closures in it reads doits as closures.
     */
    if (!BOOT_install_scheduler_dialect(startup ? startup :
                                /*
                                 *  beDisplay first: a reloaded image has a
                                 *  DisplayScreen but the VM has not been told
                                 *  which Form is the screen, and that is what
                                 *  primitive 102 is for.
                                 */
                                "Display beDisplay."
                                " ScheduledControllers restore."
                                " [true] whileTrue:"
                                " [ScheduledControllers"
                                " searchForActiveController]",
                                eval_dialect)) {
        /*
         *  An error, and the end of the build (Bugs3 B58).  This used to
         *  say so and carry on: `-startup "3 +"' wrote the image and exited
         *  0, and serving the image answered `active process has no
         *  suspended context' -- a fault reported one step away from its
         *  cause, to somebody who had been told the build succeeded.  An
         *  image with no process to resume is not an image, and a script
         *  that asked for one must be told.
         */
        fprintf(stderr, "st2026: no startup process installed; no image "
                        "is written\n");
        return 1;
    }

    /*
     *  Run every test in the image and answer through the exit code.
     *
     *  The point of SUnit here is to turn "did the port work" from a
     *  judgement into a number, and that only pays off if a build script
     *  can ask.  It runs before -eval so that a failing suite stops there
     *  rather than going on to evaluate something in a broken image.
     */
    /*
     *  Pharo's own examples, run against this image.
     *
     *  They answer the question the port actually cares about.  "st2026
     *  -syntax" says whether Pharo's source parses here; this says whether
     *  it MEANS here what it means there, and it says so in a number that
     *  nobody had to write by hand -- the examples came with the methods.
     *
     *  A doctest is checked by evaluating "(expression) = (expected)",
     *  which is what the notation means.  Four outcomes are told apart,
     *  because they are four different pieces of news: a pass; a WRONG
     *  ANSWER -- the method exists here and does something else; a
     *  failure to run for want of a class or a selector this image has
     *  not got yet, which is a MessageNotUnderstood; and an example that
     *  is BROKEN -- it raised anything else, or would not compile.  The
     *  last two used to be one count, "need something not here", the one
     *  count that is not a bug, and the exit status ignored it: so a
     *  book example that stopped working by raising passed the book's own
     *  gate (Bugs6 COMP-3).  Now each is named with its reason, and the
     *  exit status is 0 only when every doctest passed -- a gate is a
     *  gate, and the counts are on stderr for whoever wants the survey.
     */
    if (doctest_paths->count) {
        st_doctest_list list;
        unsigned        i;
        unsigned        passed = 0;
        unsigned        wrong = 0;
        unsigned        unrunnable = 0;
        unsigned        shown = 0;
        unsigned        broken = 0;
        unsigned        unread = 0;
        uint64_t        saved_budget = evaluate_budget;

        evaluate_budget = UINT64_C(2000000);
        memset(&list, 0, sizeof list);
        /*
         *  A file that could not be read is a failure of the gate, not a
         *  file with nothing in it (Bugs08 COMP-3).  It contributed no
         *  examples, so none of them failed, and the status was 0: a
         *  Makefile line whose path went stale after a rename -- or was
         *  mistyped the day it was written -- passed for ever, the one
         *  line on stderr the only sign.  -syntax and -primitives already
         *  fail on an unreadable file; so does this.
         */
        for (i = 0; i < doctest_paths->count; ++i) {
            char    scan_error[512] = "";

            if (!DOCTEST_scan(doctest_paths->items[i], &list,
                              scan_error, sizeof scan_error)) {
                fprintf(stderr, "st2026: %s: %s\n",
                        doctest_paths->items[i], scan_error);
                ++unread;
            }
        }
        for (i = 0; i < list.count; ++i) {
            /*
             *  Under a handler, so that a selector this image has not got
             *  is told apart from an answer that is merely different.  The
             *  two are different news: one is a method to port, the other
             *  is a method that is here and disagrees -- and only the
             *  second is a bug.  Without the handler every missing
             *  selector counted as a wrong answer and printed a backtrace
             *  on the way past.  The handler answers a String that names
             *  which of the two it saw and carries the exception's own
             *  description, so the report can say why.
             */
            static const char   doctest_frame[] =
                "^[(%s) = (%s)] on: Error do: [:e | "
                "((e isKindOf: MessageNotUnderstood) "
                "ifTrue: ['stDoctestMissing: '] "
                "ifFalse: ['stDoctestBroken: ']), e messageText]";
            char       *source;
            size_t      source_size;
            st_oop      value;
            char        text[512] = "";
            const char *kind;
            const char *reason;

            /*
             *  Sized from the doctest (Bugs5 DOCS-1).  A fixed 2048 cut a
             *  long one off, the cut text did not compile, and a doctest
             *  that answered wrong was counted as needing something this
             *  image has not got -- the one count that is not a bug.
             */
            source_size = sizeof doctest_frame
                          + strlen(list.items[i].expression)
                          + strlen(list.items[i].expected);
            source = malloc(source_size);
            if (source == NULL) {
                fprintf(stderr, "st2026: out of memory running doctests\n");
                exit(1);
            }
            snprintf(source, source_size, doctest_frame,
                     list.items[i].expression, list.items[i].expected);
            err[0] = '\0';
            value = evaluate(source, err, sizeof err);
            free(source);
            if (value == ST_TRUE) {
                ++passed;
                continue;
            }
            if (value == ST_OOP_INVALID) {
                /*  It would not compile, or did not finish.  */
                kind   = "broken";
                reason = err;
                ++broken;
            }  else if (OM_is_object(value)
                    && OM_fetch_class(value) == ST_CLASS_STRING
                    && OM_string_of(value, text, sizeof text) > 0
                    && strncmp(text, "stDoctestMissing: ", 18) == 0) {
                kind   = "missing";
                reason = text + 18;
                ++unrunnable;
            }  else if (text[0] && strncmp(text, "stDoctestBroken: ", 17) == 0) {
                kind   = "broken";
                reason = text + 17;
                ++broken;
            }  else  {
                kind   = "wrong";
                reason = NULL;
                ++wrong;
            }
            /*
             *  A few, named, rather than all of them: the point of the
             *  number is to move, and a thousand lines of output is not
             *  something anybody reads twice.
             */
            if (shown < 12) {
                ++shown;
                fprintf(stderr, "st2026:   %s: %s  (%s:%u, %s)%s%s\n",
                        kind, list.items[i].expression, list.items[i].file,
                        list.items[i].line, list.items[i].where,
                        reason ? ": " : "", reason ? reason : "");
            }
        }
        fprintf(stderr, "st2026: %u doctests in %u methods of %u files: "
                        "%u passed, %u wrong, %u need something not here, "
                        "%u broken",
                list.count, list.methods, list.files,
                passed, wrong, unrunnable, broken);
        if (unread)
            fprintf(stderr, "; %u file%s could not be read", unread,
                    unread == 1 ? "" : "s");
        fputc('\n', stderr);
        DOCTEST_free(&list);
        evaluate_budget = saved_budget;
        if (wrong || unrunnable || broken || unread)
            return 1;
    }

    if (run_tests) {
        /*
         *  One run, asked two questions.
         *
         *  This used to evaluate `TestCase allTests run' twice -- once to
         *  print the report and again to ask whether it passed -- which ran
         *  every test in the image twice and could answer on a different run
         *  than the one it printed.
         *
         *  One expression rather than a global between two, because each
         *  -eval is compiled on its own against the globals the image was
         *  BUILT with: a name put into Smalltalk at run time is not one the
         *  next expression's compiler can see, so it reads as nil and the
         *  question goes to nobody.
         */
        uint64_t    saved_budget = evaluate_budget;
        st_oop      passed;
        unsigned    unhandled;

        /*
         *  A whole suite is not an expression, and the runaway guard has to
         *  say so.
         *
         *  The default budget is sized for -eval, where two hundred million
         *  bytecodes is a very long program and anything longer is a loop
         *  that will not end.  A -tests run is a thousand tests, several of
         *  them deliberately building collections of a thousand elements
         *  and collecting between each one, and it crossed the -eval budget
         *  the moment pharo-weak was given Pharo's own dictionary tests --
         *  reported as "expression did not finish", which points at a
         *  hanging test and was a suite that simply had more work in it
         *  than one -eval is allowed.  The doctest runner lowers the budget
         *  a hundredfold for the opposite reason, three lines up; this
         *  raises it for this one evaluation and puts it back.
         */
        evaluate_budget = UINT64_C(20000000000);
        passed = evaluate(
            "| r | r := TestCase allTests run. r report. ^r hasPassed",
            err, sizeof err);
        evaluate_budget = saved_budget;
        unhandled = st_vm.unhandled_errors;

        if (passed == ST_OOP_INVALID) {
            fprintf(stderr, "st2026: %s\n", err);
            return 1;
        }
        /*
         *  And an Error nobody handled anywhere in the run is a failed run,
         *  as it is a failed -eval (Bugs3 B58), whatever the summary says
         *  (Bugs08 KERNB-4).  TestResult's handlers are on the stack of the
         *  process running the test; a TestFailure or an error on a process
         *  the test forked finds none there, is reported as unhandled in
         *  the middle of the output, and ends that process, and the test,
         *  which returned normally, was counted as passed: `578 run, 578
         *  passed' and status 0, with the failure one line among hundreds.
         *  Counted by the VM, as -eval's are, for this evaluation; under
         *  -bootstrap there is one interpreter, so every process the tests
         *  forked counts.  The summary is left as it is -- which test a
         *  forked process belonged to is not something the count knows.
         */
        if (unhandled) {
            fprintf(stderr, "st2026: %u error%s went unhandled while "
                            "running the tests\n",
                    unhandled, unhandled == 1 ? "" : "s");
            return 1;
        }
        if (passed != ST_TRUE)
            return 1;
    }

    if (expression) {
        st_oop      value = evaluate(expression, err, sizeof err);
        unsigned    unhandled;
        unsigned    blocked;
        int         printed_ok;
        int         answer_errno;

        if (value == ST_OOP_INVALID) {
            fprintf(stderr, "st2026: %s\n", err);
            return 1;
        }
        /*
         *  The evaluation's own verdicts, taken now: asking the answer for
         *  its printString is an evaluation too, and each one starts from
         *  clear registers.
         */
        unhandled = st_vm.unhandled_errors;
        blocked   = st_vm.blocked_verdict;
        printed_ok = print_answer(value);
        /*
         *  Why the answer's own write failed, if it did, taken while errno
         *  still says it: the writes are the last thing print_answer does.
         *  Standard output buffers the answer only when it is fully
         *  buffered.  Line-buffered -- a terminal, or `stdbuf -oL', whose
         *  LD_PRELOAD and _STDBUF_O every process under it inherits --
         *  printf writes the line at once, the write fails there, and the
         *  flush below finds the error flag set and nothing left to write,
         *  so errno was 0 and the line said only that the answer could not
         *  be written: `make test' run under `stdbuf -oL' failed the Bugs08
         *  FILES-9 check for want of `No space left on device'.
         */
        answer_errno = ferror(stdout) ? errno : 0;
        /*
         *  An Error nobody handled is a failed evaluation, whatever the
         *  expression went on to answer (Bugs3 B58).  Error>>defaultAction
         *  reports, unwinds and answers nil, so `-eval "3 zork"' printed
         *  the MessageNotUnderstood and then `nil' and exited 0, and a
         *  build script could not tell it from an expression that answered
         *  nil on purpose.  The answer is still printed -- it is what was
         *  asked for -- and the exit code says what happened on the way.
         *  Counted by the VM, on this worker, from the methods that report
         *  an Error as unhandled (primitive 239; prim.c names them -- there
         *  are three, not the one this said, Bugs07 X-15); a handled one
         *  never gets there.
         */
        if (unhandled) {
            fprintf(stderr, "st2026: %u error%s went unhandled while "
                            "evaluating the expression\n",
                    unhandled, unhandled == 1 ? "" : "s");
            return 1;
        }
        /*
         *  And so is an evaluation the scheduler had to stop because
         *  every process was blocked (Bugs6 SCHED-5): the verdict was
         *  printed, `nil' followed, and the exit code said 0.
         */
        if (blocked) {
            fprintf(stderr, "st2026: the expression did not finish: every "
                            "process was blocked\n");
            return 1;
        }
        /*
         *  And an answer whose printString failed: the error was reported
         *  as it happened, the answer was named by its class instead, and
         *  what was asked for -- the answer, printed -- was not done.
         */
        if (!printed_ok)
            return 1;
        /*
         *  And an answer that never reached anyone (Bugs08 FILES-9, the
         *  -eval item).  Standard output is a file or a pipe here, so the
         *  answer sits in stdio's buffer until exit flushes it, and what
         *  exit's flush answers nobody hears: `-eval "3 + 4" > /dev/full'
         *  wrote nothing and exited 0, and so did one whose standard
         *  output was closed.  A script that captures the answer on a full
         *  disk got an empty string and success.  Flushed here, and a
         *  failure of that flush, or of any write before it, is a failed
         *  -eval.  The reason is the flush's if it failed, or else the
         *  answer's own write's, taken above.
         */
        errno = 0;
        if (fflush(stdout) != 0 || ferror(stdout)) {
            int     why = errno ? errno : answer_errno;

            fprintf(stderr, "st2026: the answer could not be written to "
                            "standard output%s%s\n",
                    why ? ": " : "", why ? strerror(why) : "");
            return 1;
        }
    }
    /*
     *  A screenshot asked for and not written fails the build's run, as it
     *  fails -run's (Bugs10 FILES-3, GUI-12).  The image asked for with -o
     *  is still written: it does not depend on the picture, and a build
     *  that has got this far should not be thrown away for want of one.
     */
    shot_failed = write_screenshot() != 0;
    if (GFX_write_coverage(shot_path) != 0)
        shot_failed = 1;
    if (out_path) {
#ifdef ST_OM_MT
        /*
         *  Close the files the image holds open before writing it, which
         *  is what a snapshot taken from inside the image does and this
         *  path did not.
         *
         *  SystemDictionary>>snapshotAs:thenQuit: sends releaseExternalViews
         *  before its snapshot primitive: it closes SourceFiles, Disk and
         *  every FileStream the directory remembers, so that the image on
         *  disk holds CLOSED streams, and a closed stream re-reads its file
         *  -- page, size, last page number -- the first time it is used
         *  again.  Writing the image from here skipped that, so the changes
         *  stream was saved OPEN, with the page buffer and the File's cached
         *  lastPageNumber as they stood at the moment of the save; the file
         *  layer reopens a descriptor from another life by name, so nothing
         *  noticed.  Every session that resumed the image then took
         *  `setToEnd' as the end the buffer remembered and wrote the next
         *  method's source over whatever the session before had appended
         *  (Bugs3 B20) -- the record the manual calls the undo of last
         *  resort was being erased one restart at a time.
         *
         *  Closing does not truncate: the library leaves the changes stream
         *  readOnly after every write, and a readOnly stream's close flushes
         *  nothing and shortens nothing.  Nothing runs after the save, so
         *  there is no one to reopen for.  A failure here is reported and
         *  not fatal -- an image with open streams is what was being written
         *  before, and is still an image.
         */
        if (evaluate("Smalltalk releaseExternalViews", err, sizeof err)
            == ST_OOP_INVALID)
            fprintf(stderr, "st2026: could not close the image's files before "
                            "saving: %s\n", err);
        /*
         *  And the length of the changes file goes into the image, as a
         *  snapshot from inside it notes it, for a -serve start to cut the
         *  file back to (Bugs08 COMP-24; see cut_back_the_changes_file).
         *  Asked for by a send, which makes the global three long; a
         *  profile without the System package has nothing to note it in.
         */
        (void) evaluate("(Smalltalk respondsTo: #changesFileStamps) "
                        "ifTrue: [Smalltalk changesFileStamps]",
                        err, sizeof err);
        note_changes_length();
        /*
         *  And the finalization process goes into the image ready to run.
         *  Where the collector signals is C state, told to it by the
         *  process's drain, and no image carries it: a bootstrapped image
         *  has always come back with the process on its ready list, to
         *  drain and re-arm before anything else ran (see Finalizer's
         *  class comment).  But the evaluations of a build let it run
         *  first (Bugs08 OM-18), so by now it is asleep on its Semaphore,
         *  and saved so, an image would load with nowhere to signal:
         *  under -serve not one of twenty thousand dead keys in a
         *  WeakKeyDictionary would ever be mourned.  So the Semaphore it
         *  waits on is signalled here, without running anything, which
         *  puts the process on its ready list.
         */
        SCHED_signal_without_preempting(OM_mourn_semaphore());
        if (OM_image_save(out_path, err, sizeof err) != 0) {
            fprintf(stderr, "st2026: %s\n", err);
            return 1;
        }
        if (bootstrap_changes_replaces[0]) {
            /*
             *  An image that never wrote its changes file has none yet,
             *  and an empty one goes in the old one's place all the same.
             */
            if (!file_is_there(bootstrap_changes_made)) {
                FILE   *made = fopen(bootstrap_changes_made, "wb");

                if (made)
                    fclose(made);
            }
            if (ST_file_replace(bootstrap_changes_made,
                                bootstrap_changes_replaces) != 0) {
                fprintf(stderr, "st2026: wrote %s, but cannot put %s in place"
                                " of %s: %s\n", out_path,
                        bootstrap_changes_made, bootstrap_changes_replaces,
                        strerror(errno));
                bootstrap_changes_made[0] = '\0';
                return 1;
            }
        }
        bootstrap_changes_made[0] = '\0';     /*  the image's now  */
        fprintf(stderr, "st2026: wrote %s\n", out_path);
#else
        /*
         *  A bootstrapped image is written in the native format, which
         *  belongs to the 64-bit memory.  The Blue Book build can still
         *  bootstrap and evaluate -- useful for checking the compiler
         *  against an interpreter already proven on the Xerox traces -- but
         *  it has nothing to write the result into.
         */
        fprintf(stderr, "st2026: -o needs the 64-bit object memory "
                        "(build with OM=mt)\n");
        return 1;
#endif
    }
    SCHED_timer_stop();
    OM_shutdown();
    return shot_failed ? 1 : 0;
}

static int
do_inspect(const char *path, const char *oop_text)
{
    unsigned long long  raw = 0;
    char               *end = NULL;
    st_oop              p;
    char                name[256];

    /*
     *  The whole token, in hex, and no wider than an object pointer -- or
     *  it is refused, as every other number on the command line is
     *  (count_argument).  sscanf("%x") into an unsigned took a sign and
     *  negated it, wrapped a number too wide for the int, and stopped at
     *  the first character that was not a hex digit: `-1' and
     *  `ffffffffffffffffffff' both described 16rFFFFFFFF, `10zz' described
     *  16r10, and nothing said that the object shown was not the one
     *  asked for (Bugs08 COMP-16).  And the 64-bit memory's pointers are
     *  64 bits, which the unsigned could not hold.
     */
    errno = 0;
    if (isxdigit((unsigned char) oop_text[0]))
        raw = strtoull(oop_text, &end, 16);
    if (!isxdigit((unsigned char) oop_text[0]) || errno != 0 || !end
     || *end != '\0' || (unsigned long long) (st_oop) raw != raw) {
        fprintf(stderr, "st2026: '%s' is not a hex object pointer\n", oop_text);
        return 1;
    }
    if (load(path) != 0)
        return 1;
    p = (st_oop) raw;

    printf("oop            : 16r%llX (8r%llo, %llu)\n", raw, raw, raw);
    if (OM_is_int(p)) {
        printf("kind           : SmallInteger %lld\n",
               (long long) OM_int_value(p));
        SCHED_timer_stop();
    OM_shutdown();
        return 0;
    }
    if (!OM_is_object(p)) {
        printf("kind           : not a live object\n");
        SCHED_timer_stop();
    OM_shutdown();
        return 0;
    }
    printf("reference count: %u\n", OM_count_bits(p));
    printf("pointer bit    : %u\n", OM_pointer_bit(p));
    printf("odd bit        : %u\n", OM_odd_bit(p));
#ifdef ST_OM_BB
    printf("segment        : %u\n", OM_segment_bits(p));
    printf("location       : 16r%X\n", OM_location(p));
#endif
    printf("size (words)   : %u\n", OM_size_bits(p));
    printf("word length    : %u\n", OM_fetch_word_length(p));
    printf("byte length    : %u\n", OM_fetch_byte_length(p));
    printf("class          : 16r%X", (unsigned) OM_fetch_class(p));
    if (OM_class_name_of(OM_fetch_class(p), name, sizeof name))
        printf(" (%s)", name);
    printf("\n");
    if (OM_class_name_of(p, name, sizeof name))
        printf("is the class   : %s\n", name);
    /*
     *  A CompiledMethod is worth more than a hex dump.  The plan's compiler
     *  gate is a bytecode-for-bytecode diff against the methods Xerox
     *  compiled in 1983, and this is the side of that diff that cannot be
     *  produced any other way.
     */
    if (OM_fetch_class(p) == ST_CLASS_COMPILED_METHOD) {
        st_oop      header = OM_fetch_pointer(0, p);
        unsigned    literals = ST_header_literal_count(header);
        unsigned    start = (literals + ST_METHOD_LITERAL_START)
                            * (unsigned) sizeof(st_oop);
        unsigned    n = OM_fetch_byte_length(p);
        unsigned    i;

        printf("header         : 16r%X\n", (unsigned) header);
        printf("  flag value   : %u\n", ST_header_flag_value(header));
        printf("  temporaries  : %u\n", ST_header_temporary_count(header));
        printf("  literals     : %u\n", literals);
        printf("  large context: %u\n", ST_header_large_context(header));
        for (i = ST_METHOD_LITERAL_START;
             i < literals + ST_METHOD_LITERAL_START; ++i) {
            st_oop  lit = OM_fetch_pointer(i, p);

            printf("  literal %-2u   : 16r%X", i - ST_METHOD_LITERAL_START,
                   (unsigned) lit);
            if (OM_is_int(lit))
                printf(" = %lld", (long long) OM_int_value(lit));
            else if (OM_is_object(lit) && !OM_pointer_bit(lit)) {
                OM_string_of(lit, name, sizeof name);
                printf(" = \"%s\"", name);
            }
            printf("\n");
        }
        printf("bytecodes      :");
        for (i = start; i < n; ++i)
            printf(" %u", OM_fetch_byte(i, p));
        printf("\n");
        SCHED_timer_stop();
    OM_shutdown();
        return 0;
    }
    if (!OM_pointer_bit(p)) {
        OM_string_of(p, name, sizeof name);
        printf("as text        : \"%s\"\n", name);
    }  else  {
        /*
         *  uint32_t, because that is what OM_fetch_word_length answers.
         *  Held in a uint16_t it was truncated BEFORE the clamp below, so
         *  an object of exactly 65536 words became zero and -inspect
         *  printed no fields at all for it -- the one size where the
         *  diagnostic silently says the object is empty.  MSVC C4244 found
         *  it; under OM=mt an Array that big is ordinary.
         */
        uint32_t    n = OM_fetch_word_length(p);
        uint32_t    i;

        if (n > 16)
            n = 16;
        for (i = 0; i < n; ++i) {
            st_oop  field = OM_fetch_pointer(i, p);

            printf("  [%2u]         : 16r%X", i, (unsigned) field);
            if (OM_is_int(field))
                printf(" = %lld", (long long) OM_int_value(field));
            else if (OM_class_name_of(field, name, sizeof name))
                printf(" = %s", name);
            else if (OM_is_object(field) && !OM_pointer_bit(field)) {
                OM_string_of(field, name, sizeof name);
                printf(" = \"%s\"", name);
            }
            printf("\n");
        }
    }
    SCHED_timer_stop();
    OM_shutdown();
    return 0;
}


/*
 *  Feed a survey from the command line: named files, and "-profile p" for
 *  everything a profile names.
 *
 *  A profile is the unit in which this system says what an image is made
 *  of, so it is the unit both of these reports want to be asked about.
 *  Answers 0 if a profile could not be read.
 */
static int
survey_arguments(st_survey *survey, int argc, char **argv)
{
    int     i;

    for (i = 0; i < argc; ++i) {
        st_names    expanded;
        int        *expanded_dialects = NULL;
        char        err[512];
        unsigned    k;

        if (strcmp(argv[i], "-profile") != 0 || i + 1 >= argc) {
            SURVEY_file(survey, argv[i]);
            continue;
        }
        if (!PROFILE_expand(argv[++i], &expanded, &expanded_dialects,
                            err, sizeof err)) {
            fprintf(stderr, "st2026: %s\n", err);
            return 0;
        }
        /*
         *  In the dialect the profile gives each file, not the one its
         *  format suggests: a chunk file in lib/ is closures source under
         *  a closures profile, and the survey read it as the Blue Book
         *  (Bugs6 COMP-16).
         */
        for (k = 0; k < expanded.count; ++k)
            SURVEY_file_in_dialect(survey, expanded.items[k],
                                   expanded_dialects ? expanded_dialects[k] : -1);
        SRC_names_free(&expanded);
        free(expanded_dialects);
    }
    return 1;
}

static int
do_syntax(int argc, char **argv)
{
    st_survey   survey;

    SURVEY_init(&survey);
    if (!survey_arguments(&survey, argc, argv)) {
        SURVEY_free(&survey);
        return 1;
    }
    SURVEY_report(&survey, stdout);
    SURVEY_free(&survey);
    return (survey.failed || survey.unreadable) ? 1 : 0;
}

/*
 *  Which primitives a body of source asks the VM for.
 *
 *  The port's finite question.  Source names primitives by number, the
 *  numbers are enumerable, and what is left after the ones this VM answers
 *  is the work -- so this converts "will Pharo's kernel run here" from a
 *  judgement into a list that gets shorter.
 *
 *  It exits 0 whatever it finds: an unimplemented primitive is the report's
 *  subject, not its failure.  A file it could not read is a failure, exit
 *  1, and the report says how many, as -syntax's does.
 */
static int
do_primitives(int argc, char **argv)
{
    st_survey   survey;

    SURVEY_init(&survey);
    if (!survey_arguments(&survey, argc, argv))
        return 1;
    SURVEY_primitive_report(&survey, stdout);
    SURVEY_free(&survey);
    return survey.unreadable ? 1 : 0;
}


/*  ----------  A growable list of source paths  ----------  */

typedef struct {
    char      **items;
    unsigned    count;
    unsigned    capacity;
} path_list;

/*  The dialect each of those paths is written in, kept in step with it.  */
typedef struct {
    int        *items;
    unsigned    count;
    unsigned    capacity;
} dialect_list;

/*
 *  The dialect of a path named on the -bootstrap command line itself, a
 *  file or a directory: the one the image settles on, decided once every
 *  argument has been read (Bugs08 COMP-26).  Never a real dialect.
 */
#define DIALECT_OF_THE_IMAGE    (-1)

static int
dialect_list_add(dialect_list *l, int dialect)
{
    if (l->count == l->capacity) {
        unsigned    want = l->capacity ? l->capacity * 2 : 32;
        int        *grown = (int *) realloc(l->items, want * sizeof *grown);

        if (!grown)
            return 0;
        l->items    = grown;
        l->capacity = want;
    }
    l->items[l->count++] = dialect;
    return 1;
}

static int
path_list_add(path_list *l, const char *path)
{
    if (l->count == l->capacity) {
        unsigned    want = l->capacity ? l->capacity * 2 : 32;
        char      **grown = (char **) realloc(l->items, want * sizeof *grown);

        if (!grown)
            return 0;
        l->items    = grown;
        l->capacity = want;
    }
    l->items[l->count] = strdup(path);
    if (!l->items[l->count])
        return 0;
    ++l->count;
    return 1;
}

static void
path_list_free(path_list *l)
{
    unsigned    i;

    for (i = 0; i < l->count; ++i)
        free(l->items[i]);
    free(l->items);
}

/*
 *  One path per line.  The class library is 226 files whose directories have
 *  spaces in their names, which is more than a command line wants to carry.
 */
static int
read_manifest(const char *path, path_list *l)
{
    FILE   *f = ST_fopen(path, "r");
    char    line[1024];

    if (!f) {
        fprintf(stderr, "st2026: cannot open manifest %s\n", path);
        return 0;
    }
    while (fgets(line, sizeof line, f)) {
        size_t  n = strlen(line);

        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        if (n && !path_list_add(l, line)) {
            fclose(f);
            return 0;
        }
    }
    fclose(f);
    return 1;
}

/*
 *  A command line that asks for nothing, or asks with a word missing, is a
 *  mistake and exits like one (Bugs4 REFLECTION-4).
 *
 *  `st2026 -frobnicate', `st2026 -serve' with no image, `st2026 -inspect img.im'
 *  with no oop -- each of these fell out of the bottom of the option loop,
 *  where the last two lines were `print_version(); return 0;'.  So a
 *  misspelled switch printed the banner and exited SUCCESS: a build script
 *  that ran the wrong thing was told the right thing had happened, which is
 *  the one failure mode a scripting interface must not have.  The
 *  well-formed errors were already right -- `-serve nosuch.im' says "cannot
 *  open" and exits 1 -- so what was missing was only the report for the
 *  command that never got as far as running.
 *
 *  Two, because they are different mistakes: usage_error names the word
 *  that is wrong, missing_argument names the word that is not there.  Both
 *  go to standard error, both point at -help rather than reprinting it (the
 *  full usage buries the sentence that matters), and both answer 2, which
 *  keeps "I could not understand you" distinct from the 1 that means "I
 *  understood you and it did not work".
 */
#define ST_EXIT_USAGE   2

static int
usage_error(const char *argv0, const char *fmt, ...)
{
    va_list ap;

    fprintf(stderr, "st2026: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    fprintf(stderr, "st2026: `%s -help' lists what there is\n", argv0);
    return ST_EXIT_USAGE;
}

static int
missing_argument(const char *argv0, const char *option, const char *what)
{
    return usage_error(argv0, "%s needs %s after it", option, what);
}

/*
 *  A whole token as a count, or nothing.
 *
 *  strtoull on its own accepts a prefix and answers zero for a word that is
 *  not a number at all, so `-run img.im -screenshot s.pbm' ran with a
 *  bytecode limit of nought and no screenshot and said nothing about
 *  either.  Answering whether the token WAS a number lets the caller tell
 *  "no count given" from "that is not a count".
 */
static int
count_argument(const char *text, uint64_t *out)
{
    char       *end;
    uint64_t    value;

    if (!text || !*text)
        return 0;
    /*
     *  And a count starts with a digit.  strtoull also skips leading white
     *  space and takes a sign, and a minus it NEGATES in unsigned
     *  arithmetic: `-workers -3' became 18446744073709551613, was clamped
     *  to 65535 and then to the build's 63, and the server started with a
     *  message about a number nobody typed (Bugs5 COMP-11).  Nothing this
     *  reads can be negative, so a token that does not begin with a digit
     *  is not a count.
     */
    if (!isdigit((unsigned char) text[0]))
        return 0;
    /*
     *  Base ten, said so.  With base 0 a leading zero meant octal and `0x'
     *  hex, so `-workers 010' started eight workers and `-run img 010' ran
     *  eight bytecodes, while `-workers 08' was refused as not a number
     *  (Bugs6 COMP-11).  Every other number this system reads from a
     *  person is decimal.
     */
    errno = 0;
    value = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0')
        return 0;
    *out = value;
    return 1;
}

/*
 *  The options that set up a desktop run -- -screenshot, -inject, -wiggle
 *  -- given before a command that runs no desktop, refused with status 2;
 *  0 when none was.
 *
 *  Each is read left to right and kept for the run that comes after it,
 *  and only -run (and -bootstrap, for -screenshot) ever looks at them:
 *  `-screenshot s.pbm -census img', `-screenshot s.pbm -serve img',
 *  `-inject ... -inspect img oop' and the rest ran, wrote no screenshot,
 *  posted no input and exited 0.  Bugs10 FILES-3 refused the screenshot
 *  for -trace2 and -trace3, which draw nothing either; this is that rule
 *  for every other command, and for the other two options (Bugs10 FILES-3,
 *  other options).  -serve runs no window: a desktop image under it has
 *  its display loop suspend the desktop's process at its first pass
 *  (Bugs10 SIDE-120), and nothing reads or shows it.
 */
/*
 *  The two that set up the desktop's INPUT, refused before any command but
 *  -run; refuse_desktop_setup's half that -bootstrap asks too.  -bootstrap
 *  can draw a screenshot and reads no input, and it was the one command
 *  left out of the rule above: `-inject 'k 1' -bootstrap ...' and
 *  `-wiggle -bootstrap ...' built the image, posted nothing, moved
 *  nothing and exited 0 (Bugs11 FILES-2).
 */
static int
refuse_input_setup(const char *argv0, const char *option)
{
    if (inject_script)
        return usage_error(argv0, "-inject goes with -run;"
                                  " %s reads no input", option);
    if (wiggle)
        return usage_error(argv0, "-wiggle goes with -run; %s moves no"
                                  " pointer", option);
    return 0;
}

static int
refuse_desktop_setup(const char *argv0, const char *option)
{
    if (shot_path)
        return usage_error(argv0, "-screenshot goes with -run or -bootstrap;"
                                  " %s writes none", option);
    return refuse_input_setup(argv0, option);
}

/*
 *  A word after the last argument a command takes, refused with status 2;
 *  0 when there is none.  `-census img extra', `-inspect img oop extra'
 *  and `-disasm img Class sel extra' ran and never read it, as `-run img
 *  n extra' did before Bugs10 FILES-3 refused that: a word typed and
 *  silently dropped is usually an option put after the command it was
 *  meant for (Bugs10 FILES-3, other options).
 */
static int
refuse_after(int argc, char **argv, int i, int nargs, const char *what)
{
    if (i + nargs + 1 < argc)
        return usage_error(argv[0], "%s takes %s and nothing after %s, not"
                                    " `%s'; an option goes before %s",
                           argv[i], what, nargs == 1 ? "it" : "them",
                           argv[i + nargs + 1], argv[i]);
    return 0;
}

/*
 *  Can an image be written where -o points, before an image is built?
 *
 *  Asked here because everything downstream assumes it can (Bugs4
 *  REFLECTION-6).  The bootstrap names the changes file after the -o path
 *  and asks the image's own FileStream to open it; when that open fails the
 *  error is signalled inside a bootstrap with no handler, the failed send
 *  answers nil, and the sends after it walk up the file layer on that nil.
 *  `-o' into an unwritable directory printed a NonBooleanReceiver cascade,
 *  then six doesNotUnderstands, and only then the correct `cannot write
 *  ....tmp' and exit 1.  Three screens of noise in front of the one true
 *  sentence, all of it produced after the whole library had been compiled.
 *
 *  The same file the save itself will make -- OM_image_save writes
 *  `<path>.tmp' and renames -- so this tests exactly the thing that has to
 *  work, and removes it again so that a bootstrap which fails later leaves
 *  nothing behind.
 */
static int
image_path_is_writable(const char *out_path)
{
    char    probe[1100];
    FILE   *f;

    if (snprintf(probe, sizeof probe, "%s.tmp", out_path) >= (int) sizeof probe)
        return 0;
    f = ST_fopen(probe, "wb");
    if (!f)
        return 0;
    fclose(f);
    ST_remove(probe);
    return 1;
}

int
main(int argc, char **argv)
{
    int     i;

#ifndef ST_WINDOWS
    /*
     *  A write that would take a file past the process's size limit
     *  (`ulimit -f', systemd's LimitFSIZE=, a container's RLIMIT_FSIZE)
     *  raises SIGXFSZ, and the default action is to end the process with
     *  a core (Bugs07 FILES-12).  One image's one write to one log file
     *  took every worker and every request of a -serve pool with it.
     *  Ignored, the same write fails with EFBIG, which primitive 130
     *  already turns into "File too large" in the process that wrote --
     *  something the image can handle, as it handles a full disk.  Every
     *  mode, not only -serve: a -run or -eval that fills its limit should
     *  say so and let its ensure: blocks run, not dump core.  Nothing here
     *  starts another program, so the ignored disposition is inherited by
     *  nothing.
     */
    signal(SIGXFSZ, SIG_IGN);
#endif
    /*
     *  Paths are UTF-8 on every platform, and on Windows the C runtime
     *  built argv in the ANSI code page: where the manifest is ignored
     *  (before Windows 10 1903) an image path holding a character outside
     *  it arrived as `?' (Bugs07 X-24).  Elsewhere this is argv.
     */
    argv = ST_utf8_arguments(argc, argv);
    /*
     *  What a snapshot from inside the image notes before it writes
     *  (Bugs08 COMP-24; see cut_back_the_changes_file).
     */
    ST_before_snapshot = note_changes_length;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-help") || !strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "-version")) {
            print_version();
            return 0;
        }
        /*
         *  Each command below runs no desktop, and takes exactly what it
         *  names: a desktop option before it, or a word after it, is
         *  refused rather than dropped (Bugs10 FILES-3, other options).
         */
        if (!strcmp(argv[i], "-syntax") || !strcmp(argv[i], "-primitives")) {
            int refused;

            if (i + 1 >= argc)
                return missing_argument(argv[0], argv[i], "at least one .st file");
            if ((refused = refuse_desktop_setup(argv[0], argv[i])) != 0)
                return refused;
            return !strcmp(argv[i], "-syntax")
                 ? do_syntax(argc - i - 1, argv + i + 1)
                 : do_primitives(argc - i - 1, argv + i + 1);
        }
        if (!strcmp(argv[i], "-census") || !strcmp(argv[i], "-classes")
         || !strcmp(argv[i], "-methods")) {
            int refused;

            if (i + 1 >= argc)
                return missing_argument(argv[0], argv[i], "an image");
            if ((refused = refuse_desktop_setup(argv[0], argv[i])) != 0
             || (refused = refuse_after(argc, argv, i, 1, "an image")) != 0)
                return refused;
            if (!strcmp(argv[i], "-census"))
                return do_census(argv[i + 1]);
            if (!strcmp(argv[i], "-classes"))
                return do_classes(argv[i + 1]);
            return do_methods(argv[i + 1]);
        }
        if (!strcmp(argv[i], "-bootstrap")) {
            path_list   sources;
#ifdef ST_OM_BB
            /*
             *  Refused here rather than deep inside the build.
             *
             *  The bootstrap lays its first objects down on the guaranteed
             *  pointers the interpreter is compiled against, and the Blue
             *  Book memory's are not the 64-bit one's, so building an image
             *  in this memory fails on the first object with "fixed object 0
             *  landed on pointer 0, expected 2".  That is a true sentence
             *  and it is no use to anybody: it describes the symptom two
             *  layers below the mistake, which is that this binary is the
             *  validation harness and cannot build images at all.
             */
            fprintf(stderr,
                "st2026: this binary was built with the 16-bit Blue Book object"
                " memory, which\n"
                "st2026: loads the 1983 Xerox image and cannot bootstrap a new"
                " one.  Rebuild:\n"
                "st2026:     make OM=mt\n");
            return 1;
#endif
            const char *out_path = NULL;
            const char *expression = NULL;
            int         run_tests  = 0;
            st_names    doctests;

            memset(&doctests, 0, sizeof doctests);
            const char *startup = NULL;
            int          j;
            int          status;
            dialect_list dialects;

            memset(&sources, 0, sizeof sources);
            memset(&dialects, 0, sizeof dialects);
            /*
             *  -screenshot before it is the bootstrap's to draw; -inject
             *  and -wiggle are not (Bugs11 FILES-2; see refuse_input_setup).
             */
            if ((status = refuse_input_setup(argv[0], "-bootstrap")) != 0)
                return status;
            /*
             *  Every one of these takes a word after it, and a word that is
             *  not there used to be no error at all: `-bootstrap src -o'
             *  fell past the option tests and was added to the source list
             *  as a file called `-o', which failed later as "cannot open -o"
             *  -- or, with -manifest, did not fail at all (Bugs4
             *  REFLECTION-4).
             */
            for (j = i + 1; j < argc; ++j) {
                static const char *const wants_a_word[] = {
                    "-o", "-eval", "-startup", "-doctests", "-screenshot",
                    "-manifest", "-profile"
                };
                unsigned    w;

                for (w = 0; w < sizeof wants_a_word / sizeof *wants_a_word;
                     ++w) {
                    if (!strcmp(argv[j], wants_a_word[w]) && j + 1 >= argc) {
                        path_list_free(&sources);
                        free(dialects.items);
                        return missing_argument(argv[0], argv[j],
                                                "a file or an expression");
                    }
                }
                /*
                 *  One of each of these, refused when there is a second.
                 *  They were assignments, so the second silently replaced
                 *  the first: `-eval '3+4' -eval '5+6'' printed only 11,
                 *  and a script that built two images with two -o's got
                 *  one (Bugs08 DOCS-8).  Refused rather than run in order,
                 *  because a run makes one image and has one startup, and
                 *  which of two -o's or -startup's was meant is the
                 *  writer's to say.
                 */
                /*
                 *  -screenshot too, and one given before -bootstrap counts
                 *  (Bugs11 FILES-2): `-screenshot a1.pbm -bootstrap ...
                 *  -screenshot a2.pbm' wrote a2.pbm alone and exited 0,
                 *  the replacement DOCS-8 refused for -o.
                 */
                if ((!strcmp(argv[j], "-o") && out_path)
                 || (!strcmp(argv[j], "-eval") && expression)
                 || (!strcmp(argv[j], "-startup") && startup)
                 || (!strcmp(argv[j], "-screenshot") && shot_path)) {
                    path_list_free(&sources);
                    free(dialects.items);
                    SRC_names_free(&doctests);
                    return usage_error(argv[0], "%s is given twice, and"
                                       " -bootstrap takes one", argv[j]);
                }
                if (!strcmp(argv[j], "-o") && j + 1 < argc) {
                    out_path = argv[++j];
                    if (refuse_long_image_path(out_path)) {
                        path_list_free(&sources);
                        free(dialects.items);
                        return 1;
                    }
                }  else if (!strcmp(argv[j], "-eval") && j + 1 < argc) {
                    expression = argv[++j];
                }  else if (!strcmp(argv[j], "-startup") && j + 1 < argc) {
                    startup = argv[++j];
                }  else if (!strcmp(argv[j], "-tests")) {
                    run_tests = 1;
                }  else if (!strcmp(argv[j], "-doctests") && j + 1 < argc) {
                    SRC_names_add(&doctests, argv[++j]);
                }  else if (!strcmp(argv[j], "-screenshot") && j + 1 < argc) {
                    shot_path = argv[++j];
                }  else if (!strcmp(argv[j], "-manifest") && j + 1 < argc) {
                    unsigned    before = sources.count;

                    if (!read_manifest(argv[++j], &sources)) {
                        path_list_free(&sources);
                        return 1;
                    }
                    while (dialects.count < sources.count) {
                        (void) before;
                        dialect_list_add(&dialects, ST_DIALECT_BLUE_BOOK);
                    }
                }  else if (!strcmp(argv[j], "-profile") && j + 1 < argc) {
                    st_names    expanded;
                    int        *expanded_dialects = NULL;
                    char        err[512];
                    unsigned    k;

                    if (!PROFILE_expand(argv[++j], &expanded,
                                        &expanded_dialects, err, sizeof err)) {
                        fprintf(stderr, "st2026: %s\n", err);
                        path_list_free(&sources);
                        return 1;
                    }
                    for (k = 0; k < expanded.count; ++k) {
                        if (!path_list_add(&sources, expanded.items[k])
                         || !dialect_list_add(&dialects,
                                              expanded_dialects
                                                ? expanded_dialects[k]
                                                : ST_DIALECT_BLUE_BOOK)) {
                            fprintf(stderr, "st2026: out of memory\n");
                            SRC_names_free(&expanded);
                            free(expanded_dialects);
                            path_list_free(&sources);
                            return 1;
                        }
                    }
                    SRC_names_free(&expanded);
                    free(expanded_dialects);
                }  else if (argv[j][0] == '-') {
                    /*
                     *  A word that looks like an option and is not one of
                     *  these is refused as an option, which is what it is
                     *  everywhere else on the command line (exit 2, see
                     *  usage_error).  It was taken for a source file:
                     *  `-bootstrap -profile p -help' said `bootstrap
                     *  failed: cannot open -help' and exited 1, and so did
                     *  `-workers 2' and `-Eval' -- a message about a file
                     *  nobody meant (Bugs08 DOCS-8).  Nothing in the tree
                     *  names a source starting with a minus; one that does
                     *  is ./-like-this.
                     */
                    path_list_free(&sources);
                    free(dialects.items);
                    SRC_names_free(&doctests);
                    return usage_error(argv[0], "I do not know the option"
                                       " `%s' after -bootstrap", argv[j]);
                }  else if (bootstrap_is_directory(argv[j])) {
                    /*
                     *  A bare directory means every source under it, which
                     *  is what Phase 5's exit criterion asks for:
                     *  `st2026 -bootstrap sources/ -o st2026.image'.  Before
                     *  this the path was handed to the reader as a file and
                     *  failed with "short read on sources/".
                     */
                    st_names    tree;
                    char        err[512];
                    unsigned    k;

                    memset(&tree, 0, sizeof tree);
                    if (!PROFILE_expand_tree(argv[j], &tree, err, sizeof err)) {
                        fprintf(stderr, "st2026: %s\n", err);
                        SRC_names_free(&tree);
                        path_list_free(&sources);
                        return 1;
                    }
                    for (k = 0; k < tree.count; ++k) {
                        if (!path_list_add(&sources, tree.items[k])
                         || !dialect_list_add(&dialects,
                                               DIALECT_OF_THE_IMAGE)) {
                            fprintf(stderr, "st2026: out of memory\n");
                            SRC_names_free(&tree);
                            path_list_free(&sources);
                            return 1;
                        }
                    }
                    SRC_names_free(&tree);
                }  else if (!path_list_add(&sources, argv[j])
                         || !dialect_list_add(&dialects,
                                               DIALECT_OF_THE_IMAGE)) {
                    fprintf(stderr, "st2026: out of memory\n");
                    path_list_free(&sources);
                    return 1;
                }
            }
            if (sources.count == 0) {
                path_list_free(&sources);
                free(dialects.items);
                return missing_argument(argv[0], "-bootstrap",
                                        "source files, a -profile or a"
                                        " -manifest");
            }
            /*  Bugs4 REFLECTION-6; see image_path_is_writable.  */
            if (out_path && !image_path_is_writable(out_path)) {
                fprintf(stderr, "st2026: cannot write %s: %s\n", out_path,
                        strerror(errno));
                path_list_free(&sources);
                free(dialects.items);
                return 1;
            }
            /*
             *  An expression compiled after the image is built is compiled
             *  the way the image was.
             *
             *  -eval, -startup, -serve's argument and every doctest go
             *  through the same compiler as the library, and they were
             *  hard-wired to the Blue Book dialect while the library was
             *  being compiled as closures.  So profiles/st2026.profile said
             *  `#dialect : ''closures''' and
             *
             *    ((1 to: 3) collect: [:i | [i]]) collect: [:b | b value]
             *
             *  answered (3 3 3) at the command line and (1 2 3) inside a
             *  method of the same image -- one image, two languages, and
             *  nothing to say which one an expression was about to be read
             *  in.  A declaration that only some of the compiler honours is
             *  worse than no declaration.
             *
             *  Any file compiled as closures settles it, which is the same
             *  rule as `the image contains closure code, so read expressions
             *  the same way'.  A profile that asks for neither leaves the
             *  Blue Book, which is what -manifest and profiles/bluebook are
             *  for; there is no switch, because a switch that disagrees with
             *  the image only builds one that cannot run its own doits.
             *
             *  A file or directory named on the command line itself is in
             *  that dialect too.  It was always the Blue Book, wherever
             *  -profile stood, so a closure profile and a file beside it
             *  made one image in two languages: the file's blocks were
             *  BlockContexts and its loops shared one variable, while
             *  -eval in the same run, and every doit after, was closures
             *  (Bugs08 COMP-26).  With no profile that asks for closures it
             *  is still the Blue Book, which is what `-bootstrap sources/'
             *  builds.
             */
            {
                unsigned    k;

                for (k = 0; k < dialects.count; ++k) {
                    if (dialects.items[k] == ST_DIALECT_CLOSURES) {
                        eval_dialect = ST_DIALECT_CLOSURES;
                        break;
                    }
                }
                for (k = 0; k < dialects.count; ++k)
                    if (dialects.items[k] == DIALECT_OF_THE_IMAGE)
                        dialects.items[k] = eval_dialect;
            }
            status = do_bootstrap((const char *const *) sources.items,
                                  dialects.items, sources.count, out_path,
                                  expression, startup, run_tests,
                                  &doctests);
            path_list_free(&sources);
            free(dialects.items);
            SRC_names_free(&doctests);      /*  it was leaked, which LeakSanitizer counts as an exit of 1  */
            return status;
        }
        /*
         *  One of each, as -bootstrap takes one -o (Bugs11 FILES-2): a
         *  second -screenshot or -inject before a command silently took
         *  the first one's place, and a run writes one screenshot and
         *  posts one script.  The command is not known yet, so the
         *  sentence does not name it.
         */
        if (!strcmp(argv[i], "-screenshot")) {
            if (i + 1 >= argc)
                return missing_argument(argv[0], "-screenshot", "a .pbm file");
            if (shot_path)
                return usage_error(argv[0], "-screenshot is given twice, and"
                                   " a run writes one");
            shot_path = argv[++i];
            continue;
        }
        if (!strcmp(argv[i], "-wiggle")) {
            wiggle = 1;
            continue;
        }
        if (!strcmp(argv[i], "-inject")) {
            if (i + 1 >= argc)
                /*  The script, not a file of one: inject_reject warns
                 *  about exactly the file name this used to ask for
                 *  (Bugs5 DOCS-10).  */
                return missing_argument(argv[0], "-inject",
                                        "the script itself, such as "
                                        "'m 100 80; d 130; u 130'");
            if (inject_script)
                return usage_error(argv[0], "-inject is given twice, and"
                                   " a run posts one script");
            inject_script = argv[++i];
            continue;
        }
        if (!strcmp(argv[i], "-run") || !strcmp(argv[i], "-trace2")
         || !strcmp(argv[i], "-trace3")) {
            uint64_t    limit = 0;

            if (i + 1 >= argc)
                return missing_argument(argv[0], argv[i], "an image");
            if (i + 2 < argc && !count_argument(argv[i + 2], &limit))
                return usage_error(argv[0],
                                   "%s takes an image and a number, not `%s'",
                                   argv[i], argv[i + 2]);
            /*
             *  And nothing after them.  Options are read left to right and
             *  this one ends the reading, so a word after the count was
             *  never seen: `-run desk.image 3000000 -screenshot late.pbm'
             *  ran, wrote no screenshot and exited 0, and so did `-run
             *  a.image 5 extra words here' (Bugs10 FILES-3).  Bugs08
             *  DOCS-8 refused the word in the count's place; this refuses
             *  the rest, and says where an option belongs.
             */
            if (i + 3 < argc)
                return usage_error(argv[0],
                                   "%s takes an image and a number and "
                                   "nothing after them, not `%s'; an option "
                                   "such as -screenshot goes before %s",
                                   argv[i], argv[i + 3], argv[i]);
            /*
             *  A trace never draws a screenshot, so one asked for with it
             *  would be dropped as silently (Bugs10 FILES-3); nor does it
             *  read input, so -inject and -wiggle are refused with it too
             *  (Bugs10 FILES-3, other options).
             */
            if (strcmp(argv[i], "-run") != 0) {
                int refused = refuse_desktop_setup(argv[0], argv[i]);

                if (refused != 0)
                    return refused;
            }
            if (!strcmp(argv[i], "-run"))
                return do_run(argv[i + 1], limit);
            return do_trace(argv[i + 1],
                            !strcmp(argv[i], "-trace2") ? ST_TRACE_BYTECODES
                                                        : ST_TRACE_SENDS,
                            limit);
        }
        if (!strcmp(argv[i], "-serve")) {
            const char *image;
            uint64_t    count   = 0;
            unsigned    workers = 0;
            int         j;

            if (i + 1 >= argc)
                return missing_argument(argv[0], "-serve", "an image");
            /*
             *  The words after the image are the image's, so only what
             *  came before is asked about (Bugs10 FILES-3, other options).
             */
            {
                int refused = refuse_desktop_setup(argv[0], "-serve");

                if (refused != 0)
                    return refused;
            }
            image = argv[i + 1];
            j = i + 2;
            if (j < argc && !strcmp(argv[j], "-workers")) {
                /*
                 *  Its own message, because `-workers' with nothing after it
                 *  used to be handed to the image as one of `Smalltalk
                 *  arguments' -- the server came up on the default pool and
                 *  ran a first argument nobody meant to write.
                 */
                if (j + 1 >= argc)
                    return missing_argument(argv[0], "-workers", "a number");
                if (!count_argument(argv[j + 1], &count))
                    return usage_error(argv[0],
                                       "-workers takes a number -- 0 for the"
                                       " default pool -- not `%s'",
                                       argv[j + 1]);
                /*
                 *  A number too big for the pool is not an error: do_serve
                 *  says so and uses what it has, which is what it has always
                 *  done and what a script asking for more cores than this
                 *  build holds should get.  Bounded here only so that the
                 *  cast to unsigned cannot wrap a very large number round
                 *  into a small one.
                 */
                workers = (unsigned) (count > 65535 ? 65535 : count);
                j += 2;
            }
            return do_serve(image, workers, argc - j, argv + j);
        }
        if (!strcmp(argv[i], "-inspect")) {
            int refused;

            if (i + 2 >= argc)
                return missing_argument(argv[0], "-inspect",
                                        "an image and an oop in hex");
            if ((refused = refuse_desktop_setup(argv[0], "-inspect")) != 0
             || (refused = refuse_after(argc, argv, i, 2,
                                        "an image and an oop")) != 0)
                return refused;
            return do_inspect(argv[i + 1], argv[i + 2]);
        }
        if (!strcmp(argv[i], "-disasm")) {
            int refused;

            if (i + 3 >= argc)
                return missing_argument(argv[0], "-disasm",
                                        "an image, a class and a selector");
            if ((refused = refuse_desktop_setup(argv[0], "-disasm")) != 0
             || (refused = refuse_after(argc, argv, i, 3,
                                        "an image, a class and a selector")) != 0)
                return refused;
            return do_disasm(argv[i + 1], argv[i + 2], argv[i + 3]);
        }
        return usage_error(argv[0], "I do not know the option `%s'", argv[i]);
    }
    /*
     *  Nothing at all on the command line is not a mistake; it is somebody
     *  asking what this is, and the banner answers.  Getting here with
     *  arguments means every one of them only set something up -- `st2026
     *  -wiggle', `st2026 -screenshot s.pbm' -- and nothing was asked for, and
     *  a command that does nothing must not report success.
     */
    if (argc > 1)
        return usage_error(argv[0], "nothing to do: %s sets up a run and"
                                    " no run was asked for", argv[1]);
    print_version();
    return 0;
}
