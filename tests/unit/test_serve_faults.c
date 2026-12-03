/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  One process's fault stays one process's fault.
 *
 *  Bugs3 found nine ordinary lines that each stopped or hung the whole
 *  image under -serve: a perform: with the wrong number of arguments (B5),
 *  a perform:withArguments: with twelve (B1), a superclass cycle (B6), a
 *  receiver with no doesNotUnderstand: anywhere above it (B7), a method
 *  whose bytes had been rewritten (B11).  Each cleared the interpreter's
 *  running flag, or spun in C, and one worker leaving ends the pool.
 *
 *  None of that can be seen from inside test_image, which runs one green
 *  process on one thread with no pool to lose.  So this drives the real
 *  binary the way the audit did: an image whose startup evaluates each
 *  line of its argument and prints `line ==> answer' on stderr, served on
 *  two workers, given the faulting line and then `3 + 4'.  The check is
 *  the shape of the finding: the fault is reported as an error, and the
 *  expression after it still prints 7, because the pool is still there.
 *
 *  It also holds the two command-line findings of B58 -- a -startup that
 *  does not compile must not write an image, and an unhandled error in
 *  -eval must be an error exit -- and B19's promise that eight workers
 *  printing at once print whole lines.
 *
 *  The image is built once, into the test directory, from the binary the
 *  build just made.  Under OM=bb there is no image format to build, and
 *  the test skips as test_image does.
 */

#include "st_test.h"

#ifdef ST_OM_MT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "st_socket.h"              /*  NET_MAX_SOCKETS  */

#define IMAGE       fixture("bugs3-serve.im")
#define BATCH       fixture("bugs3-serve-batch.st")
#define STARTUP     fixture("bugs3-serve-startup.st")
#define RACE        fixture("bugs3-serve-race.st")
#define BADIMAGE    fixture("bugs3-serve-bad.im")
#define SHARED      fixture("bugs5-serve-shared.st")
#define FORWARD     fixture("bugs5-serve-forward.st")
#define TERMLOCK    fixture("bugs5-serve-terminate.st")
#define RESUMED     fixture("bugs5-serve-resumed.st")
#define MONITOR     fixture("bugs5-serve-monitor.st")
#define WORDS       fixture("bugs5-serve-words.st")
#define SOURCES     fixture("bugs5-serve-sources.st")

/*
 *  The harness from the Bugs3 appendix, verbatim: each line of the first
 *  argument is evaluated and its answer, or the error it raised, is
 *  printed on stderr.
 */
static const char *startup_text =
    "[:strm | [strm atEnd] whileFalse: [[:line | line isEmpty ifTrue: [] "
    "ifFalse: [\n"
    "    (line , ' ==> ', ([(Compiler evaluate: line) printString]\n"
    "        on: Error do: [:e | 'ERR ', e class name, ': ', "
    "(e messageText ifNil: ['<nil>'])])) displayNl]]\n"
    "  value: (strm upTo: Character lf)]]\n"
    "    value: (ReadStream on: (Smalltalk arguments isEmpty ifTrue: [''] "
    "ifFalse: [Smalltalk arguments first]))\n";

static const char *st2026;

/*
 *  How long one server run may take before it is killed as a hang.
 *  Sixty seconds on a plain build; under a sanitizer the interpreter runs
 *  tens of times slower, and since these runs drive this build's own
 *  binary (Bugs5 DOCS-4) -- not the plain one they used to borrow -- the
 *  thirty-two-worker storms met the plain build's limit and were killed
 *  half way, which reported a hang that was only a slow binary.  Forty
 *  minutes under a sanitizer: the OutOfMemory-ceiling checks allocate a
 *  million objects four times over, which the thread sanitizer runs in
 *  twenty-five.
 */
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__) \
 || (defined(__has_feature) && (__has_feature(thread_sanitizer) \
                             || __has_feature(address_sanitizer)))
#define SERVE_SECONDS   "2400"
#else
#define SERVE_SECONDS   "60"
#endif

/*
 *  A fixture's path in this build's scratch directory (see
 *  st_test_dir), made once per name and kept.
 *
 *  With this process's id in it (Bugs5 DOCS-6).  Two runs from one tree --
 *  two terminals, or make test beside a hand run -- shared every one of
 *  these, and each server read whichever batch file the other run had
 *  written last.  fixtures_remove takes them all away at the end, the
 *  image's .changes with them, so that a name per run is not a pile per
 *  run.
 */
/*
 *  Sixty-four, not thirty-two: the Bugs6 file findings brought the count
 *  of names past the old table, and a name the table has no room for
 *  comes back BARE -- so a snapshot was written under the tree's root and
 *  the run that was to resume it looked in the test directory and could
 *  not open it.  Names derived from one fixture (`.im', `.im.changes')
 *  are made with snprintf by their users rather than registered here.
 *
 *  And 256, not 160, for the same reason a third time: Bugs08 COMP-24's
 *  check was the name past the end, and its image, its changes file and
 *  its batch were written into the tree's root and left there.  So a
 *  name with no room is now a failure that says so, rather than a
 *  passing run that leaves files behind for the next table to find.
 *
 *  The table keeps a copy of each name, not the caller's pointer.  Every
 *  caller passed a literal until bugs10_oracle_probe, which formats its
 *  two names into buffers on its own stack: the entries it made pointed
 *  into a frame that was gone once it returned, and the next oracle
 *  probe, called from the same depth, formatted its names into the same
 *  bytes -- so bugs10-om6 found `bugs10-om6.st' already in the table,
 *  under om5's entry, and was handed om5's paths, and om7 after it the
 *  same; and any call after that compared names against whatever the
 *  stack held there next (Bugs10 SIDE-46).  A name found in the table is
 *  also held to the path it was made with, so that an entry whose name
 *  has changed under it is a failure that says so, not a check quietly
 *  run under another check's files.
 *
 *  And 512, not 256: om6's and om7's four names had been riding on om5's
 *  two entries, and with each probe under its own the run needed four
 *  more than the table held -- SIDE-22's probe, KERNB-2's and COMP-24's
 *  image and batch went into the tree's root.
 */
static struct { char *name; char *path; } fixtures_made[512];

/*
 *  A name the table cannot hold -- it is full, or the memory for its copy
 *  could not be had -- is still made under the test directory with this
 *  run's pid, and the check that asked for it is failed aloud (Bugs11
 *  SIDE-2).  The full table counted a failure and answered the bare name;
 *  a malloc that failed answered the bare name with no failure at all, the
 *  fault Bugs11 TESTS-1 took out of st_test_path: the fixture went into
 *  the directory the run started in, the tree's root under `make test',
 *  shared by two runs at once, and nothing said so.  Under the directory
 *  and with the pid, fixtures_left finds such a file at the end and
 *  removes it.  A ring of buffers, not one, because a check asks for its
 *  image, its batch and its changes one after another, and one buffer
 *  would have answered all three with the last.  fixture_refuse_memory is
 *  bugs11_side2's, which checks the second way in without having to run
 *  this process out of memory.
 */
static char fixture_spill[8][1024];
static unsigned fixture_spills;
static int fixture_refuse_memory;

static const char *
fixture(const char *name)
{
    size_t  i;
    size_t  n = 0;
    size_t  len = strlen(name);

    for (i = 0; i < sizeof fixtures_made / sizeof fixtures_made[0]
                && fixtures_made[i].name; ++i)
        if (strcmp(fixtures_made[i].name, name) == 0) {
            const char *path = fixtures_made[i].path;
            size_t      plen = strlen(path);

            if (plen <= len || path[plen - len - 1] != '-'
                    || strcmp(path + plen - len, name) != 0) {
                ++st_test_checks;
                ++st_test_failures;
                printf("  FAIL Bugs10 SIDE-46 fixture %s was found under"
                       " the entry made for %s\n", name, path);
            }
            return path;
        }
    if (i < sizeof fixtures_made / sizeof fixtures_made[0]) {
        n = strlen(st_test_dir()) + len + 32;
        fixtures_made[i].path = fixture_refuse_memory ? NULL : (char *) malloc(n);
        fixtures_made[i].name = fixture_refuse_memory ? NULL : (char *) malloc(len + 1);
    }
    if (i == sizeof fixtures_made / sizeof fixtures_made[0]
     || !fixtures_made[i].path || !fixtures_made[i].name) {
        char   *spill = fixture_spill[fixture_spills++ % 8];

        if (i < sizeof fixtures_made / sizeof fixtures_made[0]) {
            free(fixtures_made[i].path);
            free(fixtures_made[i].name);
            fixtures_made[i].path = NULL;
            fixtures_made[i].name = NULL;
        }
        ++st_test_checks;
        ++st_test_failures;
        if (i == sizeof fixtures_made / sizeof fixtures_made[0])
            printf("  FAIL fixture %s: the table of fixtures is full; make"
                   " fixtures_made longer\n", name);
        else
            printf("  FAIL fixture %s: no memory for its name\n", name);
        snprintf(spill, sizeof fixture_spill[0], "%s/%ld-%s", st_test_dir(),
                 st_test_pid(), name);
        return spill;
    }
    snprintf(fixtures_made[i].path, n, "%s/%ld-%s", st_test_dir(),
             st_test_pid(), name);
    memcpy(fixtures_made[i].name, name, len + 1);
    return fixtures_made[i].path;
}

/*
 *  With the changes file's two companions: `.unsaved', what a -serve
 *  start cuts back to the length the image was saved with, and `.old',
 *  the file a condense replaced.  Both are written beside an image's
 *  changes by the system under test, and both stayed in the build's test
 *  directory after a run that passed (Bugs08 DOCS-3).
 */
static void
fixtures_remove(void)
{
    static const char *const companions[] = {
        ".changes", ".changes.unsaved", ".changes.old"
    };
    char    path[1024];
    size_t  i;
    size_t  j;

    for (i = 0; i < sizeof fixtures_made / sizeof fixtures_made[0]
                && fixtures_made[i].name; ++i) {
        unlink(fixtures_made[i].path);
        for (j = 0; j < sizeof companions / sizeof companions[0]; ++j) {
            snprintf(path, sizeof path, "%s%s", fixtures_made[i].path,
                     companions[j]);
            unlink(path);
        }
    }
}

/*
 *  And when the run is ended by a signal (Bugs10 TESTS-1).  fixtures_remove
 *  was called once, after the last check, so a run stopped by Ctrl-C, by
 *  the Makefile's thirty-minute limit or by a harness that wanted one
 *  check left its image, the image's changes and its scripts behind for
 *  good -- 85 sets in one day, 491 MB.  The handler takes them away and
 *  ends the run with the signal it was sent, so the status says what it
 *  said before.  fixtures_remove only formats names it already holds and
 *  unlinks them, which is as little as a handler can do and still do
 *  this; what a SIGKILL leaves -- the second signal of timeout -k --
 *  st_test_sweep_dead_runs takes at the start of the next run.  (While a
 *  system() runs, the run ignores SIGINT, as system() does: a Ctrl-C then
 *  ends the command, and the run goes on to its next check, where the
 *  next Ctrl-C reaches this.  SIGTERM, which timeout sends, is not
 *  ignored there.)
 */
static void
fixtures_remove_on_signal(int sig)
{
    signal(sig, SIG_DFL);
    fixtures_remove();
    raise(sig);
}

/*
 *  After fixtures_remove at the end of a run: nothing in the test
 *  directory may still carry this run's pid.  What a check's system under
 *  test writes beside a fixture is a name the table never held, and
 *  fixtures_remove cannot know it; st_test_sweep_dead_runs takes such a
 *  leftover only at the start of the next run, so a suite that left one
 *  every time passed every time and nobody looked -- SQLite's hot journal
 *  beside FILES-9's database stayed after every run until it was seen by
 *  hand (Bugs10 SIDE-43).  Each one is named in a failure and then
 *  removed, so that a run that fails here leaves nothing either.
 */
static void
fixtures_left(void)
{
    const char     *dir = st_test_dir();
    DIR            *d = opendir(dir);
    struct dirent  *e;
    char            prefix[32];
    char            path[1024];
    int             left = 0;

    if (!d)
        return;
    snprintf(prefix, sizeof prefix, "%ld-", st_test_pid());
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, prefix, strlen(prefix)) != 0)
            continue;
        ++left;
        printf("  FAIL Bugs10 SIDE-43 the run left %s/%s\n", dir, e->d_name);
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        (void) st_test_remove_tree_(path);
    }
    closedir(d);
    ++st_test_checks;
    if (left)
        ++st_test_failures;
}

/*
 *  Bugs11 SIDE-2.  fixture() answered the bare name when the memory for a
 *  name's copy could not be had, and counted nothing, so the fixture was
 *  written where the run started, with no pid; and the full table, which
 *  did count a failure, answered the bare name too.  Both now fail aloud
 *  and answer a path under the test directory with the pid.  Run last,
 *  before fixtures_remove: a name refused its memory, then the table
 *  filled to its first name it cannot hold, each failure taken back off
 *  the count once it is seen.  Nothing is written under the names.
 *  Before: no failure for the first and the bare `bugs11-side2-memory',
 *  one failure for the second and the bare `bugs11-side2-<n>'.
 */
static void
bugs11_side2(void)
{
    int         checks = st_test_checks;
    int         failures = st_test_failures;
    int         counted[2];
    const char *path[2];
    char        name[64];
    char        pid[32];
    int         i;

    printf("  Bugs11 SIDE-2: a fixture with no room fails aloud (the two"
           " FAIL lines below are this check's own)\n");
    fixture_refuse_memory = 1;
    path[0] = fixture("bugs11-side2-memory");
    fixture_refuse_memory = 0;
    counted[0] = st_test_failures - failures;
    st_test_checks = checks;
    st_test_failures = failures;
    path[1] = NULL;
    for (i = 0; i <= (int) (sizeof fixtures_made / sizeof fixtures_made[0])
                && st_test_failures == failures; ++i) {
        snprintf(name, sizeof name, "bugs11-side2-%d", i);
        path[1] = fixture(name);
    }
    counted[1] = st_test_failures - failures;
    st_test_checks = checks;
    st_test_failures = failures;
    snprintf(pid, sizeof pid, "/%ld-bugs11-side2-", st_test_pid());
    for (i = 0; i < 2; ++i) {
        ++st_test_checks;
        if (counted[i] != 1 || path[i] == NULL
         || strncmp(path[i], st_test_dir(), strlen(st_test_dir())) != 0
         || strstr(path[i], pid) == NULL) {
            ++st_test_failures;
            printf("  FAIL SIDE-2 (Bugs11): %s counted %d failures and"
                   " answered %s; want one, and a path under %s with %s\n",
                   i == 0 ? "a name refused its memory" : "the full table",
                   counted[i], path[i] ? path[i] : "nothing", st_test_dir(),
                   pid + 1);
        }
    }
}

static const char *
find_binary(void)
{
    if (access(st_test_binary(), X_OK) == 0)
        return st_test_binary();
    return NULL;
}

static int
write_file(const char *path, const char *text)
{
    FILE   *f = fopen(path, "w");

    if (!f)
        return -1;
    fputs(text, f);
    return fclose(f);
}

/*
 *  Run a shell command, collecting everything it writes to either stream,
 *  and answer its exit status (or -1).  The output is capped at len, and
 *  every answer this test looks for is near the end, so output past the
 *  cap is a failure rather than a shorter answer (Bugs10 SIDE-23).
 */
static int
run(const char *command, char *out, size_t len)
{
    FILE   *p;
    size_t  got = 0;
    int     status;

    out[0] = '\0';
    p = popen(command, "r");
    if (!p)
        return -1;
    for (;;) {
        size_t  n = fread(out + got, 1, len - 1 - got, p);

        if (n == 0)
            break;
        got += n;
        if (got >= len - 1) {
            char    sink[4096];
            size_t  more = 0;
            size_t  k;

            while ((k = fread(sink, 1, sizeof sink, p)) > 0)
                more += k;
            /*
             *  Output past the buffer is dropped, and that is a failure
             *  that says so (Bugs10 SIDE-23).  It was dropped without a
             *  word, and what a check looks for is near the END: an
             *  expect() of it then failed for a reason it did not give,
             *  and an expect_absent() of an error in the dropped part
             *  passed while testing nothing.  No run of the suite came
             *  near its buffer when this was written.
             */
            if (more) {
                ++st_test_checks;
                ++st_test_failures;
                printf("  FAIL the output of `%.120s' passed its %lu bytes"
                       " by %lu, which were dropped; give it a larger buffer"
                       " (Bugs10 SIDE-23)\n",
                       command, (unsigned long) len, (unsigned long) more);
            }
            break;
        }
    }
    out[got] = '\0';
    status = pclose(p);
    if (status == -1)
        return -1;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

/*
 *  Serve the image on two workers with the batch as its argument.  The
 *  batch goes through a file rather than the command line, because the
 *  expressions are full of quotes.  SERVE_SECONDS and then SIGKILL: a
 *  hang is one of the faults being checked for.
 */
static int
serve(const char *batch, unsigned workers, char *out, size_t len)
{
    char    command[1024];

    if (write_file(BATCH, batch) != 0)
        return -1;
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers %u"
             " \"$(cat %s)\" 2>&1",
             st2026, IMAGE, workers, BATCH);
    return run(command, out, len);
}

static void
expect(const char *out, const char *wanted, const char *what)
{
    ++st_test_checks;
    if (!strstr(out, wanted)) {
        ++st_test_failures;
        printf("  FAIL %s: expected to see \"%s\"\n", what, wanted);
        printf("       output ends:\n%s\n",
               strlen(out) > 1500 ? out + strlen(out) - 1500 : out);
    }
}

static void
expect_absent(const char *out, const char *unwanted, const char *what)
{
    ++st_test_checks;
    if (strstr(out, unwanted)) {
        ++st_test_failures;
        printf("  FAIL %s: did not expect to see \"%s\"\n", what, unwanted);
    }
}

/*
 *  The other expression in the batch still prints: the pool survived.
 */
static void
check_survives(const char *batch, const char *error_text, const char *what)
{
    static char out[65536];
    int         status = serve(batch, 2, out, sizeof out);

    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not run the server\n", what);
        return;
    }
    expect(out, error_text, what);
    expect(out, "3 + 4 ==> 7", what);
    expect_absent(out, "Segmentation", what);
}

/*
 *  How many collections a GC log reports: one "  gc #" line each.
 */
static unsigned
om_collections_logged(const char *out)
{
    unsigned    n = 0;
    const char *p = out;

    while ((p = strstr(p, "  gc #")) != NULL) {
        ++n;
        p += 6;
    }
    return n;
}

/*
 *  How many of those collections reclaimed fewer than `under' objects:
 *  "  gc #N reclaimed R; ..." (Bugs10 SIDE-39).
 */
static unsigned
om_collections_reclaiming_under(const char *out, unsigned long under)
{
    unsigned    n = 0;
    const char *p = out;

    while ((p = strstr(p, "  gc #")) != NULL) {
        const char *r = strstr(p, " reclaimed ");
        const char *eol = strchr(p, '\n');

        p += 6;
        if (r && (!eol || r < eol)
         && strtoul(r + 11, NULL, 10) < under)
            ++n;
    }
    return n;
}

/*
 *  Bugs5 low findings, om.  Each of these needs a pool, a class of its own
 *  or a second run of a saved image, which is why they are here and not in
 *  test_image.
 */
static void
bugs5_low_om(void)
{
    static char out[65536];
    char        command[2048];
    int         status;

    /*
     *  OM-8, found alongside: a ceiling below the table's starting size is
     *  honoured.  ST_MAX_OBJECTS=1048576 used to be silently replaced by
     *  the 64M default, so a runaway never met an OutOfMemory -- it was
     *  still allocating after a hundred seconds and 2.3 GB.  And once the
     *  ceiling was honoured, the second runaway in such an image found the
     *  reserve never re-armed, because the re-arm tested the table's
     *  high-water mark, which the booted image alone holds at 255,177.
     *  And under it lay two faults the high ceiling had hidden: the holes a
     *  loaded image comes with were never put on the free chain, and a
     *  collection that could not lower the table's limit dropped every
     *  index sitting in a worker's magazine -- so a table three quarters
     *  free collected for ever without reaching its OutOfMemory.  A
     *  million: two runaways caught, a few seconds.  The ceiling has to
     *  clear the bootstrap's table high-water mark, which a loaded image
     *  needs whole, and that mark moves in steps: the bootstrap collects
     *  each time its fresh allocations double, so the mark sits just
     *  under a power of two until the library grows past it and then
     *  jumps by the next phase's allocations.  A quarter of a million,
     *  the lowest ceiling accepted, was passed by the Bugs6 critical
     *  fixes; half a million, by the three methods of KERNB-4 (the mark
     *  went from 524,044 to 566,316 and the image could not be loaded
     *  under the ceiling at all).
     */
    if (write_file(BATCH,
            "| a r1 r2 | r1 := [a := OrderedCollection new. [a add: (Array "
            "new: 1)] repeat] on: OutOfMemory do: [:e | e return: a size]. "
            "a := nil. Smalltalk garbageCollect. r2 := [a := OrderedCollection "
            "new. [a add: (Array new: 1)] repeat] on: OutOfMemory do: [:e | e "
            "return: a size]. a := nil. (r1 between: 100000 and: 1048576) & "
            "(r2 between: 100000 and: 1048576) ifTrue: ['survived twice'] "
            "ifFalse: [{r1. r2}]\n") == 0) {
        snprintf(command, sizeof command,
                 "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
                 "-serve %s -workers 4 \"$(cat %s)\" 2>&1",
                 st2026, IMAGE, BATCH);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-8-alongside: could not run the server\n");
        } else {
            expect(out, "==> 'survived twice'",
                   "OM-8-alongside ceiling below the starting size");
        }
    }

    /*
     *  COMP-8: a sharedPools slot that is not a collection is no pools, and
     *  the walk up the superclass chain goes on past it.  It used to ask
     *  about the same class for ever, in C, with the Symbol lock held.
     *  (The walk is bounded against a superclass cycle as well, but a
     *  compile: into a cycled class never reaches it: Behavior's own
     *  instance-variable walk in Smalltalk exceeds the depth limit first.)
     */
    check_survives("Object subclass: #ZZComp8 instanceVariableNames: '' "
                   "classVariableNames: '' poolDictionaries: '' category: 'x'."
                   " (Smalltalk at: #ZZComp8) instVarAt: 9 put: 3."
                   " (Smalltalk at: #ZZComp8) compile: 'h ^Transcript'."
                   " (Smalltalk at: #ZZComp8) new h == Transcript"
                   " ifTrue: ['pools walked'] ifFalse: ['wrong']\n"
                   "3 + 4\n",
                   "==> 'pools walked'", "COMP-8 sharedPools of 3");

    /*
     *  OM-12: one Delay timing process, not two.  The bootstrap runs the
     *  class initializer twice and the first pass's process, not yet run,
     *  read the second pass's TimingSemaphore when it did.
     */
    check_survives("Smalltalk garbageCollect. ((Delay classPool at: "
                   "#TimingSemaphore) size = 1 and: [(Process allInstances "
                   "select: [:p | p priority = Processor timingPriority]) "
                   "size = 1]) ifTrue: ['one timing process'] ifFalse: "
                   "[{(Delay classPool at: #TimingSemaphore) size}]\n"
                   "3 + 4\n",
                   "==> 'one timing process'", "OM-12 timing processes");

    /*
     *  OM-10: idle workers do not stall the reclamation epoch.  One worker
     *  allocating, seven idle: the busy one's dropped Arrays used to wait
     *  for the stop-the-world collector -- six collections where one
     *  worker alone needed one -- because the epoch advanced only when
     *  every worker had published it and an idle one never does.
     */
    if (write_file(BATCH, "| x | 1 to: 3000000 do: [:i | x := Array with: i "
                          "with: (Array new: 3)]. 'allocated'\n") == 0) {
        snprintf(command, sizeof command,
                 "ST_GC_LOG=1 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s "
                 "-workers 8 \"$(cat %s)\" 2>&1", st2026, IMAGE, BATCH);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-10: could not run the server\n");
        } else {
            expect(out, "==> 'allocated'", "OM-10 allocation loop");
            ++st_test_checks;
            if (om_collections_logged(out) > 2) {
                ++st_test_failures;
                printf("  FAIL OM-10: %u collections on eight workers, "
                       "want at most 2\n", om_collections_logged(out));
            }
        }
    }

    /*
     *  OM-9: an ephemeron the snapshot's own collection fired is mourned
     *  in the image that comes back.  The writer queued it and cleared its
     *  ephemeron bit, the queue is not in the file, and the reloaded image
     *  held a plain object no one would ever tell.  The saved image resumes
     *  the batch after the snapshot line, so the last line runs there.
     */
    {
        const char *saved = fixture("bugs5-om9");
        char        batch[2048];

        unlink(fixture("bugs5-om9.im"));
        snprintf(batch, sizeof batch,
                 "Object ephemeronSubclass: #Bugs5OmEph instanceVariableNames:"
                 " 'key' classVariableNames: '' poolDictionaries: '' "
                 "category: 'Bugs5'\n"
                 "(Smalltalk at: #Bugs5OmEph) compile: 'fill key := Object new'"
                 " classified: 'x' notifying: nil\n"
                 "(Smalltalk at: #Bugs5OmEph) compile: 'mourn Smalltalk at: "
                 "#Bugs5OmMourned put: (Smalltalk at: #Bugs5OmMourned) + 1' "
                 "classified: 'x' notifying: nil\n"
                 "Smalltalk at: #Bugs5OmMourned put: 0. Smalltalk at: "
                 "#Bugs5OmKeeper put: (Smalltalk at: #Bugs5OmEph) new. "
                 "(Smalltalk at: #Bugs5OmKeeper) fill. 0\n"
                 "Smalltalk snapshotAs: '%s' thenQuit: true\n"
                 "(Delay forMilliseconds: 100) wait. Smalltalk garbageCollect."
                 " (Delay forMilliseconds: 100) wait. 'mourned ', "
                 "(Smalltalk at: #Bugs5OmMourned) printString\n", saved);
        (void) serve(batch, 2, out, sizeof out);
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2 2>&1",
                 st2026, fixture("bugs5-om9.im"));
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-9: could not run the saved image\n");
        } else {
            expect(out, "==> 'mourned 1'", "OM-9 mourned after a reload");
        }

        /*
         *  OM-14: an image saved while timers fire comes back with every
         *  process on the list it says it is on.  The write used to happen
         *  after the collection's safepoint, with frozen workers still
         *  draining timer signals and moving processes between lists.  A
         *  race, so this cannot fail every time; it is the shape of the
         *  check that would see it.  One worker when reloaded, so the
         *  processes at background priority stay still while it looks.
         */
        unlink(fixture("bugs5-om9.im"));
        snprintf(batch, sizeof batch,
                 "Smalltalk at: #B5OmStop put: false. 1 to: 32 do: [:k | "
                 "[[Smalltalk at: #B5OmStop] whileFalse: [(Delay "
                 "forMilliseconds: 1) wait]] forkAt: Processor "
                 "userBackgroundPriority]. (Delay forMilliseconds: 50) wait. 0\n"
                 "Smalltalk snapshotAs: '%s' thenQuit: true\n"
                 "| bad | bad := 0. Process allInstances do: [:p | | l | l := "
                 "p instVarAt: 4. (l notNil and: [(l isKindOf: LinkedList) "
                 "and: [(l includes: p) not]]) ifTrue: [bad := bad + 1]]. "
                 "Smalltalk at: #B5OmStop put: true. 'bad ', bad printString\n",
                 saved);
        (void) serve(batch, 4, out, sizeof out);
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 1 2>&1",
                 st2026, fixture("bugs5-om9.im"));
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-14: could not run the saved image\n");
        } else {
            expect(out, "==> 'bad 0'", "OM-14 lists after a snapshot");
        }
        unlink(fixture("bugs5-om9.im"));
        unlink(fixture("bugs5-om9.im.changes"));
    }
}

static void
bugs5_low_sched(void)
{
}

static void
bugs5_low_kern(void)
{
}

static void
bugs5_low_comp(void)
{
    static char out[65536];

    /*
     *  COMP-7.  The Decompiler failed on 1,646 of the image's methods --
     *  the C compiler's jump layout and the closure bytecodes, neither of
     *  which 1983's knew.  Every method decompiles now; the count of those
     *  that do not is the number that must stay at nought.  A few seconds
     *  here and more than twenty minutes under TSAN, so not under a
     *  sanitizer; the method below covers the same code in little.
     */
#if !(defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__) \
   || (defined(__has_feature) && (__has_feature(thread_sanitizer) \
                               || __has_feature(address_sanitizer))))
    serve("[:bad | Smalltalk allBehaviorsDo: [:c | c selectors do: [:s |"
          " [(c decompile: s) decompileString] on: Error do: [:e |"
          " bad add: s]]]. bad size] value: OrderedCollection new\n",
          1, out, sizeof out);
    expect(out, "bad size] value: OrderedCollection new ==> 0",
           "COMP-7 every method in the image should decompile");
#endif

    /*
     *  And what it answers is the method.  A closure with a local nobody
     *  uses, a variable two blocks share and assign (a vector, copied into
     *  the inner block), loops with and without a body, and:, or:, a
     *  cascade, brace arrays and a conditional for its value -- decompiled,
     *  compiled again under another name, and run.
     */
    serve("Object compile: 'zzComp7: n | a b | a := 0. b := [:x | | u w |"
          " w := x. a := a + w. [:y | a := a + y + n] value: 1. a]."
          " #(1 2) do: [:e | b value: e]. [a > 100] whileFalse: [a := a * 2]."
          " [a := a + 1. a > 1000] whileFalse. ^{a. n even and: [n > 1]."
          " n odd or: [false]. (OrderedCollection new add: 3; add: 4;"
          " yourself) asArray. {}. [:p | ] value: 1."
          " n > 2 ifTrue: [#big] ifFalse: [#small]}'\n"
          "Object compile: ((Object decompile: #zzComp7:) decompileString"
          " copyReplaceAll: 'zzComp7:' with: 'zzComp7b:')\n"
          "3 zzComp7b: 3\n"
          "(3 zzComp7: 3) = (3 zzComp7b: 3)\n",
          1, out, sizeof out);
    expect(out, "3 zzComp7b: 3 ==> (1001 false true (3 4 ) () nil big )",
           "COMP-7 a decompiled closure method should compile and run");
    expect(out, "(3 zzComp7: 3) = (3 zzComp7b: 3) ==> true",
           "COMP-7 the decompiled method should answer what the original"
           " does");
}

static void
bugs5_low_net(void)
{
    static char out[65536];
    const char *login = fixture("bugs5-net-login.st");
    char        batch[512];
    int         status;

    /*
     *  Bugs5 NET-13: every log line is one line.  Bugs4 NET-6 escaped the
     *  two fields RestDispatcher logs, and the rest of RestLog -- the demo
     *  upload line with a client's file name in it -- and HttpServer>>log:
     *  wrote CRs and ANSI escapes to standard error as they came.  The
     *  batch builds the characters rather than holding them, so that the
     *  only place a raw one could appear is the log line itself.
     */
    status = serve("RestLog info: 'zqA', (String with: (Character value: 13)),"
                   " 'B', (String with: (Character value: 27)), '[2J'\n"
                   "(HttpServer new name: 'zqhs') log: 'C', (String with:"
                   " (Character value: 10)), 'D'\n"
                   "3 + 4\n", 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL NET-13: could not run the server\n");
    } else {
        expect(out, "info: zqA\\x0dB\\x1b[2J", "NET-13 RestLog escapes");
        expect(out, "zqhs: C\\x0aD", "NET-13 HttpServer>>log: escapes");
        expect_absent(out, "zqA\rB", "NET-13 RestLog wrote a raw CR");
        expect_absent(out, "\033[2J", "NET-13 RestLog wrote a raw ESC");
    }

    /*
     *  Bugs5 NET-15, the second half: the demo's Login answered nil at
     *  once for a user name with no row, and only a name that had one paid
     *  for PBKDF2, so the time an `Invalid login' took said which names
     *  exist.  Login is loaded from demo/backend over a database of one
     *  method that finds nobody; the miss must cost at least half of one
     *  PBKDF2 at PasswordHash's iterations -- the best of three of each,
     *  so a busy machine slows both rather than one.
     */
    if (write_file(login,
            "| cls req miss hash |\n"
            "cls := Object subclass: #ZZNetDb instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'ZZNet'.\n"
            "cls compile: 'fetchOne: q with: a ^nil' classified: 'x'.\n"
            "cls compile: 'db ^self' classified: 'x'.\n"
            "TonelReader loadFile: 'demo/backend/Login.class.st'.\n"
            "req := cls new.\n"
            "miss := (1 to: 3) inject: 1000000 into: [:m :i | m min: "
            "(Time millisecondsToRun: [(Smalltalk at: #Login) login: 'nobody' "
            "password: 'pw' outjson: nil request: req])].\n"
            "hash := (1 to: 3) inject: 1000000 into: [:m :i | m min: "
            "(Time millisecondsToRun: [Crypto pbkdf2: 'pw' salt: 'abcdefgh' "
            "iterations: PasswordHash iterations])].\n"
            "^'login-miss ', (miss * 2 >= hash) printString, ' ', "
            "miss printString, '/', hash printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL NET-15: could not write the login script\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", login);
    status = serve(batch, 1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL NET-15: could not run the server\n");
    } else {
        expect(out, "==> 'login-miss true", "NET-15 an unknown user costs a verify");
    }
    unlink(login);
}

/*
 *  Whether there is anything at all at a fixture path.
 */
static int
files_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static void
bugs5_low_files(void)
{
    static char out[65536];
    char        batch[2048];
    char        command[2048];

    /*
     *  FILES-10.  The file layer's errno was one static for every worker.
     *  One process fails to open a missing file, waits a moment, and asks
     *  lastError, while six others open a directory as fast as they can:
     *  it answered their EISDIR, 21, a hundred times in a hundred.
     */
    serve("[:done :stop | | bad | 1 to: 6 do: [:k | [[stop first]"
          " whileFalse: [Disk fileClass new doPrimCommand: 4 name: '/'"
          " page: nil]. done signal] fork]. (Delay forMilliseconds: 50)"
          " wait. bad := (1 to: 100) inject: 0 into: [:n :i | | f |"
          " f := Disk fileClass new. f doPrimCommand: 4 name:"
          " '/nonexistent-bugs5-files10/x' page: nil. 1 to: 2000 do:"
          " [:j | j even]. n + (f lastError = 2 ifTrue: [0] ifFalse: [1])]."
          " stop at: 1 put: true. 6 timesRepeat: [done wait]. bad]"
          " value: Semaphore new value: (Array with: false)\n",
          8, out, sizeof out);
    expect(out, "] value: Semaphore new value: (Array with: false) ==> 0\n",
           "FILES-10 each worker's own errno");

    /*
     *  SNAPSHOT-zero-byte.  snapshotAs: opened the image file before
     *  primitive 97 wrote anything -- and 97 writes a .tmp and renames
     *  it -- so a snapshot that failed left a new name behind as an
     *  empty .im.  The .tmp is made a directory so that 97 fails.
     */
    snprintf(command, sizeof command, "rm -rf %s %s.tmp && mkdir %s.tmp",
             fixture("bugs5-files-snap.im"), fixture("bugs5-files-snap.im"),
             fixture("bugs5-files-snap.im"));
    (void) system(command);
    snprintf(batch, sizeof batch,
             "[Smalltalk snapshotAs: '%s'] on: Error do: [:e | 'failed']\n"
             "(Delay forMilliseconds: 5) wait. 3 + 4\n",
             fixture("bugs5-files-snap"));
    serve(batch, 2, out, sizeof out);
    expect(out, "==> 'failed'", "SNAPSHOT-zero-byte the snapshot fails");
    expect(out, "3 + 4 ==> 7", "SNAPSHOT-zero-byte Delay still works");
    ++st_test_checks;
    if (files_exists(fixture("bugs5-files-snap.im"))) {
        ++st_test_failures;
        printf("  FAIL SNAPSHOT-zero-byte: a failed snapshot left %s\n",
               fixture("bugs5-files-snap.im"));
    }
    snprintf(command, sizeof command, "rm -rf %s.tmp",
             fixture("bugs5-files-snap.im"));
    (void) system(command);

    /*
     *  FILES-9.  After condenseChanges the one-writer lock was held on
     *  the changes file it had removed, and a second -serve of the image
     *  was admitted.  The first server condenses and then stays up; the
     *  second must still be refused.  Started once the first has said
     *  'condensed', not after a fixed sleep -- under TSAN the condense
     *  takes longer than any sleep worth writing -- and the first is then
     *  stopped by its pid rather than left to run out its wait.
     */
    snprintf(command, sizeof command,
             "rm -f %s %s.changes && cp %s %s",
             fixture("bugs5-files-condense.im"),
             fixture("bugs5-files-condense.im"), IMAGE,
             fixture("bugs5-files-condense.im"));
    (void) system(command);
    if (write_file(BATCH, "Smalltalk condenseChanges. 'condensed'\n"
                          "(Delay forSeconds: 600) wait. 'done'\n") == 0) {
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2"
                 " \"$(cat %s)\" >%s.first 2>&1 & first=$!;"
                 " n=0; until grep -qs \"==> 'condensed'\" %s.first"
                 " || [ $n -ge " SERVE_SECONDS "0 ]; do sleep 0.1; n=$((n+1));"
                 " done;"
                 " " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 1"
                 " '3 + 4' 2>&1; kill $first; wait $first; cat %s.first",
                 st2026, fixture("bugs5-files-condense.im"), BATCH,
                 fixture("bugs5-files-condense.im"),
                 fixture("bugs5-files-condense.im"),
                 st2026, fixture("bugs5-files-condense.im"),
                 fixture("bugs5-files-condense.im"));
        run(command, out, sizeof out);
        expect(out, "==> 'condensed'", "FILES-9 the condense ran");
        expect(out, "is already open by another st2026",
               "FILES-9 a second server is refused after a condense");
        expect_absent(out, "3 + 4 ==> 7",
                      "FILES-9 the second server did not run");
        /*
         *  The first server's log, which fixtures_remove does not know
         *  by name: it stayed, one per run (Bugs08 DOCS-3).
         */
        snprintf(command, sizeof command, "%s.first",
                 fixture("bugs5-files-condense.im"));
        unlink(command);
    } else {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL FILES-9: cannot write %s\n", BATCH);
    }

    /*
     *  FILES-12, TonelWriter.  The pattern on the `Class >> pattern ['
     *  line was copied from the source, so a method compiled from one
     *  line wrote `+x' and `at:i put:v', which Pharo's reader splits
     *  wrongly, and a comment in the pattern was taken for a word.
     */
    serve("Object subclass: #B5FilesZork instanceVariableNames: ''"
          " classVariableNames: '' poolDictionaries: '' category: 'B5'."
          " (Smalltalk at: #B5FilesZork) compile: '+x ^x' classified: 'a'."
          " (Smalltalk at: #B5FilesZork) compile: 'at:i put:v ^i + v'"
          " classified: 'a'. (Smalltalk at: #B5FilesZork) compile:"
          " 'foo: \"c[\" a ^a' classified: 'a'. (TonelWriter sourceFor:"
          " (Smalltalk at: #B5FilesZork)) displayNl. 1\n", 2, out,
          sizeof out);
    expect(out, "B5FilesZork >> + x [", "FILES-12 a binary pattern");
    expect(out, "B5FilesZork >> at: i put: v [", "FILES-12 a keyword pattern");
    expect(out, "B5FilesZork >> foo: a [", "FILES-12 a comment in a pattern");
    expect(out, "\"c[\" ^a", "FILES-12 the comment is kept in the body");
}

#include <time.h>
#include <sys/stat.h>

/*
 *  Run a command and answer how many seconds it took, its output in out.
 */
static long
docs_timed_run(const char *command, char *out, size_t len, int *status)
{
    time_t  began = time(NULL);

    *status = run(command, out, len);
    return (long) (time(NULL) - began);
}

/*
 *  make, run from inside `make unit-test', without the parent's job server
 *  or level: only -n is wanted from it, and it is to read the Makefile, not
 *  join the build that is running this.  Nor the sanitizer switches a
 *  `make ASAN=1 unit-test' leaves in the environment: under them the rule
 *  for ./st2026 is the sanitizer one, not the one being checked.
 */
#define DOCS_MAKE   "env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL -u ASAN -u TSAN " \
                    "make --no-print-directory "

static void
bugs5_low_docs(void)
{
    static char out[65536];
    char        command[2048];
    char        path[1024];
    int         status;
    long        took;
    FILE       *f;

    /*
     *  DOCS-10: the message for a bare -inject asks for the script, not for
     *  the file name inject_reject warns about.
     */
    snprintf(command, sizeof command, "%s -inject 2>&1", st2026);
    run(command, out, sizeof out);
    expect(out, "-inject needs the script itself", "DOCS-10 -inject message");
    expect_absent(out, "script file", "DOCS-10 -inject message");

    /*
     *  DOCS-8: tools/timeout.sh's own watchdog -- the path a Mac without
     *  timeout(1) takes, forced here on a machine that has one.  It stops
     *  a hang and says 124, the GNU answer; it passes a command's output
     *  and status through; it does not hold the pipe open for the rest of
     *  the limit after the command is done, which a popen reader would sit
     *  out in full; and a whole serve check runs through it.
     */
    took = docs_timed_run("ST_TIMEOUT_WATCHDOG=1 " ST_TEST_TIMEOUT
                          " -k 1 1 sleep 60; echo status=$?",
                          out, sizeof out, &status);
    expect(out, "status=124", "DOCS-8 watchdog stops a hang");
    ++st_test_checks;
    if (took > 20) {
        ++st_test_failures;
        printf("  FAIL DOCS-8 watchdog took %ld seconds to stop sleep 60\n",
               took);
    }
    took = docs_timed_run("ST_TIMEOUT_WATCHDOG=1 " ST_TEST_TIMEOUT
                          " 60 sh -c 'echo through; exit 3'; echo status=$?",
                          out, sizeof out, &status);
    expect(out, "through\nstatus=3", "DOCS-8 watchdog passes status");
    ++st_test_checks;
    if (took > 20) {
        ++st_test_failures;
        printf("  FAIL DOCS-8 watchdog held the pipe %ld seconds\n", took);
    }
    if (setenv("ST_TIMEOUT_WATCHDOG", "1", 1) == 0) {
        status = serve("3 + 4\n", 2, out, sizeof out);
        unsetenv("ST_TIMEOUT_WATCHDOG");
        expect(out, "3 + 4 ==> 7", "DOCS-8 serve under the watchdog");
    }

    /*
     *  DOCS-7: a profile run that stalls is stopped at the wall-clock
     *  limit and failed by name, with the end of its output.  The binary
     *  is a stand-in that prints a line and then waits for ever, burning
     *  no bytecodes -- the stall the budget could not see.
     */
    snprintf(path, sizeof path, "%s", fixture("docs-stall.sh"));
    if (write_file(path, "#!/bin/sh\necho stalled in the middle of a test\n"
                         "exec sleep 600\n") == 0
     && chmod(path, 0755) == 0
     && write_file(fixture("docs-stall.expected"), "st2026 1 1\n") == 0) {
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 120 env ST_PROFILE_SECONDS=2 "
                 "sh tests/run_profiles.sh %s %s 2>&1; echo status=$?",
                 path, fixture("docs-stall.expected"));
        took = docs_timed_run(command, out, sizeof out, &status);
        expect(out, "FAIL st2026: did not finish in 2 seconds",
               "DOCS-7 stalled profile stopped");
        expect(out, "stalled in the middle of a test",
               "DOCS-7 stalled profile's output shown");
        expect(out, "status=1", "DOCS-7 stalled profile fails");
        ++st_test_checks;
        if (took > 60) {
            ++st_test_failures;
            printf("  FAIL DOCS-7 a 2-second limit took %ld seconds\n", took);
        }
    } else {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL DOCS-7: cannot write the stand-in binary\n");
    }

    /*
     *  Bugs08 TESTS-2: a profile run that is killed at once is not called
     *  a time-out -- SIGKILL is also what the OOM killer and a cgroup's
     *  memory limit send -- and one that prints its score and then dies of
     *  a signal fails, naming it, where it was `ok' at its score.
     */
    {
        static const struct {
            const char *script;
            const char *says;
        } deaths[] = {
            { "#!/bin/sh\necho '1 run, 1 passed, 0 failed, 0 errors'\n"
              "kill -KILL $$\n", "FAIL st2026: killed by signal 9" },
            { "#!/bin/sh\necho '1 run, 1 passed, 0 failed, 0 errors'\n"
              "kill -SEGV $$\n", "FAIL st2026: died of signal 11" }
        };
        unsigned    k;

        for (k = 0; k < sizeof deaths / sizeof *deaths; ++k) {
            snprintf(path, sizeof path, "%s", fixture("tests2-death.sh"));
            if (write_file(path, deaths[k].script) != 0
             || chmod(path, 0755) != 0
             || write_file(fixture("docs-stall.expected"),
                           "st2026 1 1\n") != 0) {
                ++st_test_checks;
                ++st_test_failures;
                printf("  FAIL TESTS-2: cannot write the stand-in binary\n");
                continue;
            }
            snprintf(command, sizeof command,
                     ST_TEST_TIMEOUT " -k 2 120 env ST_PROFILE_SECONDS=30 "
                     "sh tests/run_profiles.sh %s %s 2>&1; echo status=$?",
                     path, fixture("docs-stall.expected"));
            run(command, out, sizeof out);
            expect(out, deaths[k].says, "TESTS-2 a death by signal named");
            expect_absent(out, "did not finish", "TESTS-2 not a time-out");
            expect(out, "status=1", "TESTS-2 a death by signal fails");
        }
    }

    /*
     *  DOCS-6: this run's fixtures carry its pid, so another run's are
     *  other files.
     */
    snprintf(path, sizeof path, "/%ld-", st_test_pid());
    expect(IMAGE, path, "DOCS-6 serve fixture named per run");
    expect(st_test_path("x"), path, "DOCS-6 st_test_path named per run");

    /*
     *  DOCS-5: under make, this program was built with a dependency file
     *  that names the header every suite includes, so editing it rebuilds
     *  them.
     */
    if (getenv("ST_TEST_DIR")) {
        snprintf(path, sizeof path, "%s/test_serve_faults.d", st_test_dir());
        out[0] = '\0';
        if ((f = fopen(path, "r")) != NULL) {
            size_t  n = fread(out, 1, sizeof out - 1, f);

            out[n] = '\0';
            fclose(f);
        }
        expect(out, "st_test.h", "DOCS-5 test binaries track headers");
    }

    /*
     *  DOCS-11 and DOCS-12, from the Makefile itself: clean takes what the
     *  builds and suites leave, and a HEADLESS build does not overwrite
     *  ./st2026 where there is a windowed build to keep.
     */
    run(DOCS_MAKE "-n clean 2>&1", out, sizeof out);
    expect(out, "demo.im", "DOCS-11 clean removes demo.im");
    expect(out, "st2026-parallel-file-test.txt",
           "DOCS-11 clean removes the suites' fixtures");
    expect(out, "demo/DB.sqlite", "DOCS-11 clean removes the demo database");
    run(DOCS_MAKE "-n HEADLESS=1 st2026 2>&1 | tail -5", out, sizeof out);
    expect(out, "ls build/mt/st2026 build/mt-*/st2026",
           "DOCS-12 HEADLESS keeps a windowed ./st2026");
    expect(out, "./st2026 untouched", "DOCS-12 HEADLESS says so");
}

/*
 *  Bugs6, the two critical findings.
 */
static void
bugs6_critical(void)
{
    static char out[65536];
    const char *mutual  = fixture("bugs6-serve-mutual.st");
    const char *classes = fixture("bugs6-serve-classes.st");
    char        batch[512];
    int         status;

    /*
     *  SCHED-1: two processes terminating each other at the same moment.
     *
     *  primDetach: waits for the worker holding its target to park it at
     *  its next bytecode, and a worker inside primDetach: never reaches
     *  one: a and b, each terminating the other, spun both their workers
     *  for ever, and on two workers nothing else in the image ran again.
     *  Two hundred rounds of the audit's pair; every round one of the two
     *  must survive to set the flag.  The old binary failed within sixty
     *  rounds on eight workers and hung outright on two, which here is
     *  the sixty-second kill.
     */
    if (write_file(mutual,
            "| run |\n"
            "run := [:rounds | | ok |\n"
            "  ok := true.\n"
            "  1 to: rounds do: [:i | | go a b finished tries |\n"
            "    ok ifTrue: [\n"
            "      finished := false. go := Semaphore new.\n"
            "      a := [go wait. b terminate. finished := true] newProcess.\n"
            "      b := [go wait. a terminate. finished := true] newProcess.\n"
            "      a resume. b resume.\n"
            "      (Delay forMilliseconds: 1) wait.\n"
            "      go signal. go signal.\n"
            "      tries := 0.\n"
            "      [finished or: [tries >= 1000]] whileFalse: "
            "[(Delay forMilliseconds: 1) wait. tries := tries + 1].\n"
            "      finished ifFalse: [ok := false]]].\n"
            "  ok].\n"
            "^(run value: 200) ifTrue: ['mutual ok'] ifFalse: ['mutual STUCK']\n")
        == 0) {
        unsigned    workers[] = { 2, 8 };
        int         run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", mutual);
        for (run_index = 0; run_index < 2; ++run_index) {
            status = serve(batch, workers[run_index], out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL SCHED-1: could not run the server\n");
                break;
            }
            expect(out, "==> 'mutual ok'", "SCHED-1 mutual terminate");
        }
    }

    /*
     *  KERNB-1: eight workers defining fifty classes each under one
     *  superclass and one category.  The organizer's three arrays were
     *  replaced one at a time with no lock and the superclass's Set of
     *  subclasses grew under whoever was adding to it: every run lost
     *  tens of subclasses and two hundred organizer entries, printed
     *  SubscriptOutOfBounds from the organizer, and now and then looped
     *  for ever on a nil read out of a half-replaced array.  Now every
     *  class is a subclass, is in its category, is in the change set, and
     *  nothing raised.  A handler round each definition so that the old
     *  binary's endless loop reports as a count rather than a hang.
     */
    if (write_file(classes,
            "| sup done lostSub lostOrg lostGlob lostChg errs |\n"
            "Object subclass: #Bugs6KbSup instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' "
            "category: 'Bugs6-KbProbe'.\n"
            "sup := Smalltalk at: #Bugs6KbSup. done := Semaphore new. "
            "errs := 0.\n"
            "1 to: 8 do: [:w | [1 to: 50 do: [:i | [sup subclass: "
            "('Bugs6KbSub', w printString, 'x', i printString) asSymbol "
            "instanceVariableNames: '' classVariableNames: '' "
            "poolDictionaries: '' category: 'Bugs6-KbProbe'] "
            "on: Error do: [:e | errs := errs + 1. e return: nil]]. "
            "done signal] fork].\n"
            "1 to: 8 do: [:i | done wait].\n"
            "lostSub := 400 - sup subclasses size. lostGlob := 0. "
            "lostOrg := 0.\n"
            "1 to: 8 do: [:w | 1 to: 50 do: [:i | | n | "
            "n := ('Bugs6KbSub', w printString, 'x', i printString) asSymbol.\n"
            "  (Smalltalk includesKey: n) ifFalse: [lostGlob := lostGlob + 1].\n"
            "  ((SystemOrganization listAtCategoryNamed: #'Bugs6-KbProbe') "
            "includes: n) ifFalse: [lostOrg := lostOrg + 1]]].\n"
            "lostChg := 400 - (Smalltalk changes changedClasses select: "
            "[:c | c name beginsWith: 'Bugs6KbSub']) size.\n"
            "^'classes lost ', lostSub printString, ' ', lostGlob printString, "
            "' ', lostOrg printString, ' ', lostChg printString, "
            "' errors ', errs printString\n") == 0) {
        int     run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", classes);
        for (run_index = 0; run_index < 2; ++run_index) {
            status = serve(batch, 8, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL KERNB-1: could not run the server\n");
                break;
            }
            expect(out, "==> 'classes lost 0 0 0 0 errors 0'",
                   "KERNB-1 eight workers defining classes");
            expect_absent(out, "SubscriptOutOfBounds",
                          "KERNB-1 the organizer stays whole");
            expect_absent(out, "Segmentation", "KERNB-1 no crash");
        }
    }
}

/*
 *  Bugs6, the object-memory findings among the high ones.
 */
static void
bugs6_high_om(void)
{
    static char out[65536];
    const char *oops = fixture("bugs6-serve-oops.st");
    const char *ctx  = fixture("bugs6-serve-ctx.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    /*
     *  OM-1: doesNotUnderstand: built its Message round a freed Array.
     *
     *  The Array of arguments was allocated first and held in a C local
     *  while the Message was allocated; a collection inside that second
     *  allocation swept the Array, and the handler's `e message
     *  arguments' read a freed entry.  ST_GC_AT_CLASS=32 forces a
     *  collection at every Message allocation, which is the audit's
     *  oracle: the old binary dies with a segmentation fault on the
     *  first unhandled send, and the fixed one answers the arguments.
     */
    snprintf(command, sizeof command,
             "ST_GC_AT_CLASS=32 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 1 \"[:x | ([nil zork: x] on: "
             "MessageNotUnderstood do: [:e | e message arguments]) first == x]"
             " value: (Array with: 1 with: 2 with: 3)\" 2>&1",
             st2026, IMAGE);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-1: could not run the server\n");
    } else {
        expect(out, "value: (Array with: 1 with: 2 with: 3) ==> true",
               "OM-1 the Message's arguments survive a collection");
        expect_absent(out, "Segmentation", "OM-1 no crash");
    }

    /*
     *  OM-2: Smalltalk oopsLeft walked the free chain with no lock while
     *  seven workers took entries off it.  The walk read a header being
     *  relinked and never ended -- inside a primitive, so it never polled,
     *  and the next collection parked every other worker behind it for
     *  ever; or it dereferenced NULL.  The old binary died within a
     *  second of this; the walk is under the table lock now.
     */
    if (write_file(oops,
            "| fin |\n"
            "fin := Semaphore new.\n"
            "1 to: 7 do: [:w | [1 to: 300000 do: [:i | Array new: 3]. "
            "fin signal] fork].\n"
            "[1 to: 20000 do: [:i | Smalltalk oopsLeft]. fin signal] fork.\n"
            "1 to: 8 do: [:w | fin wait].\n"
            "^'oopsLeft survived'\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", oops);
        status = serve(batch, 8, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-2: could not run the server\n");
        } else {
            expect(out, "==> 'oopsLeft survived'",
                   "OM-2 oopsLeft beside allocating workers");
            expect_absent(out, "Segmentation", "OM-2 no crash");
        }
    }

    /*
     *  OM-3: a context below the active one, the home of a block, the
     *  suspendedContext of a waiting process, and the waiting process
     *  itself were all accepted by become: and becomeForward:, and each
     *  one stopped the image -- the sender chain or a Semaphore list was
     *  left naming an Object.  Every one is refused now, with the error
     *  the active context has always got; and an ordinary pair of Arrays
     *  still swaps and forwards.
     */
    if (write_file(ctx,
            "| r p |\n"
            "r := OrderedCollection new.\n"
            "p := [(Delay forSeconds: 30) wait] fork. "
            "(Delay forMilliseconds: 20) wait.\n"
            "r add: ([p suspendedContext becomeForward: Object new. #bad] "
            "on: Error do: [:e | #refused]).\n"
            "r add: ([p become: Object new. #bad] on: Error do: [:e | #refused]).\n"
            "r add: ([p becomeForward: Object new. #bad] "
            "on: Error do: [:e | #refused]).\n"
            "r add: ([thisContext sender becomeForward: Object new. #bad] "
            "on: Error do: [:e | #refused]).\n"
            "r add: ([thisContext home becomeForward: Object new. #bad] "
            "on: Error do: [:e | #refused]).\n"
            "r add: ([thisContext becomeForward: Object new. #bad] "
            "on: Error do: [:e | #refused]).\n"
            "r add: ([(Array new: 2) become: (Array new: 3). #swapped] "
            "on: Error do: [:e | #refused]).\n"
            "r add: ([(Array new: 2) becomeForward: (Array new: 3). #forwarded] "
            "on: Error do: [:e | #refused]).\n"
            "^r asArray\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", ctx);
        status = serve(batch, 1, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-3: could not run the server\n");
        } else {
            expect(out, "==> (refused refused refused refused refused refused "
                        "swapped forwarded )",
                   "OM-3 contexts and waiting processes refuse become:");
            expect(out, "3 + 4 ==> 7", "OM-3 the image survived");
        }
    }
}

/*
 *  Bugs6, the scheduler findings among the high ones: three ways a
 *  terminate or a signalException: lost a lock or tore a queue.  Every
 *  line is deterministic on one worker, where `Processor yield' runs a
 *  forked process up to its next wait or yield.
 */
static void
bugs6_high_sched(void)
{
    static char out[65536];
    const char *probe = fixture("bugs6-serve-sched.st");
    char        batch[512];
    int         status;

    /*
     *  SCHED-2: Delay>>wait kept 1983's `AccessProtect wait ... ensure:
     *  [AccessProtect signal]', so a process terminated after the wait
     *  returned and before the ensure: was entered kept the lock, and
     *  every Delay in the image waited for ever.  The lock is taken,
     *  handed to a process that is then terminated on its ready list,
     *  and must come back: the next Delay has to return.
     *
     *  SCHED-6: signalException: into a process waiting inside an
     *  ensure: block threw the rest of the block away.  The block has
     *  to finish (ensureEnd) before the handler runs (handled).
     *
     *  SCHED-7: terminate of a process parked inside a critical: section
     *  unwound it from the middle.  The section has to finish (1 2)
     *  before the process ends, and the Mutex be free after; then eight
     *  processes looping on short Delays, terminated and replaced at
     *  random for two seconds, must leave Delay working -- the old
     *  binary's timing process died on a nil at the head of the queue
     *  every run.
     */
    if (write_file(probe,
            "| ap p gate log m oc procs killer rnd stop n |\n"
            "ap := Delay classPool at: #AccessProtect. ap wait.\n"
            "p := [(Delay forMilliseconds: 5) wait] fork. Processor yield. "
            "ap signal.\n"
            "p terminate.\n"
            "(Delay forMilliseconds: 1) wait.\n"
            "log := OrderedCollection new. gate := Semaphore new.\n"
            "p := [[[log add: #body] ensure: [log add: #ensureStart. "
            "gate wait. log add: #ensureEnd]] on: Error do: [:e | "
            "log add: #handled]] fork.\n"
            "Processor yield. p signalException: (Error new messageText: "
            "'poke'). gate signal.\n"
            "(Delay forMilliseconds: 20) wait.\n"
            "m := Mutex new. oc := OrderedCollection new.\n"
            "p := [m critical: [oc add: 1. Processor yield. oc add: 2]] fork.\n"
            "Processor yield. p terminate.\n"
            "(Delay forMilliseconds: 20) wait.\n"
            "rnd := Random new. rnd seed: 7. stop := false. n := 0.\n"
            "procs := (1 to: 8) collect: [:i | [[stop] whileFalse: "
            "[(Delay forMilliseconds: 1 + (rnd next * 2) truncated) wait]] fork].\n"
            "killer := [[stop] whileFalse: [ | k | k := (rnd next * 8) "
            "truncated + 1. (procs at: k) terminate. procs at: k put: "
            "[[stop] whileFalse: [(Delay forMilliseconds: 1 + (rnd next * 2) "
            "truncated) wait]] fork. n := n + 1. Processor yield]] fork.\n"
            "(Delay forSeconds: 2) wait. stop := true. "
            "(Delay forMilliseconds: 50) wait.\n"
            "procs do: [:q | q terminate]. killer terminate.\n"
            "(Delay forMilliseconds: 5) wait.\n"
            "^{(ap instVarAt: 3). log asArray. oc asArray. "
            "p suspendedContext isNil. m isHeld. n > 100}\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", probe);
        status = serve(batch, 1, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL SCHED-2/6/7: could not run the server\n");
        } else {
            expect(out, "==> (1 (body ensureStart ensureEnd handled ) (1 2 ) "
                        "true false true )",
                   "SCHED-2/6/7 the lock comes back, the block finishes, "
                   "the section finishes, Delay survives the storm");
            expect(out, "3 + 4 ==> 7", "SCHED-2/6/7 the image survived");
        }
    }
}

/*
 *  Bugs6, the high findings fixed by area: one function per worker.
 */
static void
bugs6_high_comp(void)
{
    static char out[65536];
    const char *lits = fixture("bugs6-comp2.st");
    char        command[2048];
    int         status;

    /*
     *  COMP-2: the literals a compile builds lived in C arrays until the
     *  method was made, and the guard Array the primitive pushed held the
     *  first 256 of them and silently no more.  ST_GC_AT_CLASS=14 forces a
     *  collection at every String allocation, so a 300-string literal
     *  array is collected under 300 times while it is being built: the
     *  old binary answered 299 strings that were not the ones in the
     *  source, and the fixed compiler -- which roots the compile in flight
     *  -- answers every one.  One worker, so that nothing but the compile's
     *  own allocations is in play.
     */
    if (write_file(lits,
                   "[:n | | src a bad | src := WriteStream on: (String new: 4000)."
                   " src nextPutAll: 'bugs6Lits ^#('."
                   " 1 to: n do: [:i | src nextPutAll: '''s'; print: i; nextPutAll: ''' ']."
                   " src nextPutAll: ')'. Object compile: src contents."
                   " a := Object new bugs6Lits. bad := 0."
                   " 1 to: n do: [:i | ((a at: i) class == String and: [(a at: i) = ('s', i printString)])"
                   " ifFalse: [bad := bad + 1]]. 'bad=', bad printString] value: 300\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL COMP-2: cannot write the probe\n");
    } else {
        snprintf(command, sizeof command,
                 "ST_GC_AT_CLASS=14 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                 " %s -serve %s -workers 1 \"$(cat %s)\" 2>&1",
                 st2026, IMAGE, lits);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL COMP-2: could not run the server\n");
        } else {
            expect(out, "==> 'bad=0'",
                   "COMP-2 a literal array's strings survive collections mid-compile");
            expect_absent(out, "Segmentation", "COMP-2 no crash");
        }
    }

    /*
     *  COMP-12: re-evaluating ContextPart's own definition rebuilt the
     *  class under the running contexts -- `asked to run an object that is
     *  not a context', 1383 errors, then nothing -- because the bootstrap's
     *  format word and 1983's recomputed one differ for the same shape.
     *  In its own process, since the old binary does not come back from
     *  it.  An unchanged definition answers the same class; a definition
     *  that would reshape ContextPart is refused before anything is
     *  touched; and the image goes on.
     */
    status = serve("[:old | Compiler evaluate: ContextPart definition logged: false."
                   " old == ContextPart] value: ContextPart\n"
                   "[Object subclass: #ContextPart instanceVariableNames: 'sender pc stackp bugs6'"
                   " classVariableNames: '' poolDictionaries: '' category: 'Kernel-Methods'."
                   " 'not refused'] on: Error do: [:e | e return: e messageText]\n"
                   "ContextPart instVarNames size\n"
                   "3 + 4\n", 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL COMP-12: could not run the server\n");
    } else {
        expect(out, "value: ContextPart ==> true",
               "COMP-12 an unchanged definition keeps the class");
        expect(out, "==> 'ContextPart cannot be reshaped: the interpreter holds "
                    "ContextPart instances in its registers; define a subclass instead'",
               "COMP-12 a reshape of ContextPart is refused");
        expect(out, "3 + 4 ==> 7", "COMP-12 the image goes on");
        expect_absent(out, "recompiling ContextPart", "COMP-12 nothing recompiled");
        expect_absent(out, "not a context", "COMP-12 no wreck");
    }
}

static void
bugs6_high_netgui(void)
{
    static char out[65536];
    const char *multipart = fixture("bugs6-serve-multipart.st");
    const char *parts     = fixture("bugs6-serve-parts.st");
    char        batch[1024];
    int         status;

    /*
     *  NET-1: a multipart POST, unauthenticated, against a RestServer that
     *  requires authentication.  indexOfSubstring:startingAt: compared the
     *  whole boundary at every position of the body, and parseParts ran
     *  it before the login check because the session token is a field of
     *  the form: 300 KB with a 2,000-character boundary left the worker
     *  scanning past the sixty-second mark with no reply.  Now the
     *  boundary is capped at RFC 2046's seventy characters (400 at once),
     *  the search is primitive 220, and a body of more than ten thousand
     *  parts is 400 where the cap is passed.  The client is the image's
     *  own Socket, so the run needs nothing outside the binary; the old
     *  binary answered the first request with nothing in twenty seconds.
     *  Two files, because one doIt may name 63 literals and the whole
     *  of this names more.
     */
    if (write_file(multipart,
            "| crlf server port post reply |\n"
            "crlf := String with: (Character value: 13) with: (Character value: 10).\n"
            "server := RestServer new port: 0; bindAddress: '127.0.0.1';\n"
            "  backendDirectory: 'tests/rest-backend'; requireAuthentication: true;\n"
            "  maxRequestBytes: 1000000; name: 'bugs6'; yourself.\n"
            "server start. port := server port.\n"
            "post := [:bnd :text | | sock buf n |\n"
            "  sock := Socket connectTo: '127.0.0.1' port: port.\n"
            "  sock send: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf,\n"
            "    'Content-Type: multipart/form-data; boundary=', bnd, crlf,\n"
            "    'Content-Length: ', text size printString, crlf,\n"
            "    'Connection: close', crlf, crlf, text.\n"
            "  buf := String new: 12.\n"
            "  n := sock receiveInto: buf timeout: 20000.\n"
            "  sock close.\n"
            "  n isNil ifTrue: ['no reply'] ifFalse: [buf copyFrom: 1 to: n]].\n"
            "reply := (post value: (String new: 2000 withAll: $A)\n"
            "    value: (String new: 300000 withAll: $B)), ' / ',\n"
            "  (post value: (String new: 70 withAll: $A)\n"
            "    value: (String new: 300000 withAll: $B)).\n"
            "server stop.\n"
            "^reply\n") == 0
     && write_file(parts,
            "| crlf body |\n"
            "crlf := String with: (Character value: 13) with: (Character value: 10).\n"
            "body := WriteStream on: (String new: 600000).\n"
            "10001 timesRepeat: [body nextPutAll: '--b'; nextPutAll: crlf;\n"
            "  nextPutAll: 'Content-Disposition: form-data; name=\"f\"';\n"
            "  nextPutAll: crlf; nextPutAll: crlf; nextPutAll: '1'; nextPutAll: crlf].\n"
            "body nextPutAll: '--b--'; nextPutAll: crlf. body := body contents.\n"
            "^'parts cap ', ([(HttpRequest fromString: 'POST /rest HTTP/1.1', crlf,\n"
            "  'Host: x', crlf, 'Content-Type: multipart/form-data; boundary=b', crlf,\n"
            "  'Content-Length: ', body size printString, crlf, crlf, body)\n"
            "    parts size printString] on: HttpError do: [:e | e status printString])\n")
        == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n"
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", multipart, parts);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL NET-1: could not run the server\n");
        }  else  {
            expect(out, "==> 'HTTP/1.1 400 / HTTP/1.1 200'",
                   "NET-1 an unauthenticated multipart POST is answered at once");
            expect(out, "==> 'parts cap 400'",
                   "NET-1 a body of more than ten thousand parts is refused");
        }
    }

    /*
     *  GUI-1: a blit at the accepted coordinate limit, 2^30 on both axes,
     *  overflowed the clip sums and looped 2^26 words for 2^30 rows -- for
     *  ever, inside a primitive, where SIGTERM only sets a flag the loop
     *  never read.  On the old binary this is the sixty-second kill and
     *  the line after it never prints.
     */
    status = serve("Display fill: (1073741824@1073741824 extent: "
                   "1073741824@1073741824) mask: Form black. 'blit returned'\n"
                   "3 + 4\n", 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL GUI-1: could not run the server\n");
    }  else  {
        expect(out, "==> 'blit returned'", "GUI-1 the blit at 2^30 returns");
        expect(out, "3 + 4 ==> 7", "GUI-1 the pool is still there");
    }
}

/*
 *  Bugs6, the file and database findings among the high ones.  Two of them
 *  need two lives of one image -- a handle or a descriptor saved by one
 *  process and presented to the next -- and the third needs eight workers
 *  appending at once, which is why they are here and not in test_image.
 */
static void
bugs6_high_files(void)
{
    static char out[65536];
    const char *db_probe  = fixture("bugs6-serve-files1.st");
    const char *db_a      = fixture("bugs6-files1-a.db");
    const char *db_b      = fixture("bugs6-files1-b.db");
    const char *db_snap   = fixture("bugs6-files1-snap");
    const char *fd_probe  = fixture("bugs6-serve-files2.st");
    const char *fd_data   = fixture("bugs6-files2-data.txt");
    const char *fd_other  = fixture("bugs6-files2-other.txt");
    const char *fd_snap   = fixture("bugs6-files2-snap");
    const char *log_probe = fixture("bugs6-serve-files4.st");
    const char *log       = fixture("bugs6-files4.log");
    char        image[1024];
    char        changes[1024];
    char        batch[512];
    char        command[2048];
    char        text[4096];
    int         status;

    /*
     *  FILES-1.  A DbConnection saved open came back holding handle 0,
     *  and the first connect of the new life took slot 0: the stale
     *  object's fetchAll: read the new connection's rows, its isOpen
     *  answered true, and its close closed the new connection.  Now a
     *  handle carries the serial of its claim: the stale one answers "no
     *  such database connection" for ever and the new one is untouched.
     *  Through SQLite, and skipped where there is no driver, as
     *  test_odbc_parallel skips.
     */
    if (write_file(db_probe, "") == 0) {
        snprintf(text, sizeof text,
            "| ca cb r |\n"
            "ca := [DbConnection open: 'DRIVER=SQLITE3;Database=%s;'] "
            "on: Error do: [:e | nil].\n"
            "ca isNil ifTrue: [^'no sqlite driver'].\n"
            "ca execute: 'create table t (v varchar(20))'. "
            "ca execute: 'insert into t values (?)' with: #('from-A'). "
            "ca commit.\n"
            "Smalltalk at: #Bugs6FilesCA put: ca.\n"
            "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
            "ca := Smalltalk at: #Bugs6FilesCA.\n"
            "cb := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'.\n"
            "cb execute: 'create table t (v varchar(20))'. "
            "cb execute: 'insert into t values (?)' with: #('from-B'). "
            "cb commit.\n"
            "r := [((ca fetchAll: 'select v from t') collect: [:e | e at: 'v']) "
            "printString] on: Error do: [:e | e messageText].\n"
            "ca close.\n"
            "^'stale ', ca isOpen printString, ' ', r, ' / live ', "
            "cb isOpen printString, ' ', ((cb fetchAll: 'select v from t') "
            "collect: [:e | e at: 'v']) asArray printString\n",
            db_a, db_snap, db_b);
        snprintf(image, sizeof image, "%s.im", db_snap);
        snprintf(changes, sizeof changes, "%s.im.changes", db_snap);
        unlink(db_a);
        unlink(db_b);
        unlink(image);
        if (write_file(db_probe, text) == 0) {
            snprintf(batch, sizeof batch,
                     "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                     "contentsOfEntireFile\n", db_probe);
            status = serve(batch, 2, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL FILES-1: could not run the server\n");
            } else if (strstr(out, "==> 'no sqlite driver'")) {
                printf("  skipped FILES-1: no SQLITE3 driver\n");
            } else {
                snprintf(command, sizeof command,
                         ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                         " %s -serve %s -workers 2 2>&1",
                         st2026, image);
                status = run(command, out, sizeof out);
                if (status < 0) {
                    ++st_test_failures;
                    printf("  FAIL FILES-1: could not run the saved image\n");
                } else
                    /*  A String answer is printed with its quotes doubled.  */
                    expect(out, "==> 'stale false no such database connection"
                                " / live true (''from-B'' )'",
                           "FILES-1 a connection from the previous life");
            }
        }
        unlink(db_a);
        unlink(db_b);
        unlink(image);
        unlink(changes);
    }

    /*
     *  FILES-2.  A File saved with descriptor N was believed as soon as
     *  the new life had opened N files: the old File read and wrote
     *  whichever file held N now.  The descriptor is now marked with the
     *  File that opened it, so the stale one is refused and the File is
     *  reopened by name.  Before: read 'OTHER-FILE', and the write went
     *  to the other file.
     */
    snprintf(text, sizeof text,
        "| f streams page r |\n"
        "(FileStream fileNamed: '%s') nextPutAll: 'DATA-OF-F'; close.\n"
        "(FileStream fileNamed: '%s') nextPutAll: 'OTHER-FILE'; close.\n"
        "f := Disk findKey: '%s'. f size. Smalltalk at: #Bugs6FilesF put: f.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "f := Smalltalk at: #Bugs6FilesF.\n"
        "streams := (1 to: 16) collect: [:i | FileStream oldFileNamed: '%s'].\n"
        "page := f readPageNumber: 1.\n"
        "r := (page page copyFrom: 1 to: page size) asString.\n"
        "page page replaceFrom: 1 to: 9 with: 'WRITTEN-F' asByteArray "
        "startingAt: 1. page size: 9. f write: page.\n"
        "^'read ', r, ' data ', (FileStream oldFileNamed: '%s') "
        "contentsOfEntireFile, ' other ', (FileStream oldFileNamed: '%s') "
        "contentsOfEntireFile\n",
        fd_data, fd_other, fd_data, fd_snap, fd_other, fd_data, fd_other);
    snprintf(image, sizeof image, "%s.im", fd_snap);
    snprintf(changes, sizeof changes, "%s.im.changes", fd_snap);
    unlink(image);
    if (write_file(fd_probe, text) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", fd_probe);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL FILES-2: could not run the server\n");
        } else {
            snprintf(command, sizeof command,
                     ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                     " %s -serve %s -workers 2 2>&1",
                     st2026, image);
            status = run(command, out, sizeof out);
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL FILES-2: could not run the saved image\n");
            } else
                expect(out, "==> 'read DATA-OF-F data WRITTEN-F other OTHER-FILE'",
                       "FILES-2 a descriptor from the previous life");
        }
    }
    unlink(fd_data);
    unlink(fd_other);
    unlink(image);
    unlink(changes);

    /*
     *  FILES-4.  Eight workers, each fifty times opening its own stream
     *  on one log file, setToEnd, one line, close: 400 lines must be
     *  there afterwards.  The old binary kept 80 to 106 of them -- each
     *  stream's setToEnd was the end of its own cached page, each write
     *  put the whole page back, and each close truncated at its own
     *  position.
     */
    snprintf(text, sizeof text,
        "| sem n |\n"
        "(FileStream fileNamed: '%s') nextPutAll: ''; close.\n"
        "sem := Semaphore new. n := 8.\n"
        "1 to: n do: [:w | Processor forkParallel: [1 to: 50 do: [:i | | f | "
        "f := FileStream fileNamed: '%s'. f setToEnd; nextPutAll: 'w', "
        "w printString, '-', i printString, (String with: Character cr); "
        "close]. sem signal]].\n"
        "n timesRepeat: [sem wait].\n"
        "^'lines ', ((FileStream oldFileNamed: '%s') contentsOfEntireFile "
        "occurrencesOf: Character cr) printString\n",
        log, log, log);
    if (write_file(log_probe, text) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", log_probe);
        status = serve(batch, 8, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL FILES-4: could not run the server\n");
        } else
            expect(out, "==> 'lines 400'",
                   "FILES-4 eight workers appending to one log");
    }
    unlink(log);
}

/*
 *  Bugs6, the kernel and concurrency findings among the high ones.
 */
static void
bugs6_high_kern(void)
{
    static char out[65536];
    const char *promise = fixture("bugs6-serve-promise.st");
    const char *waiter  = fixture("bugs6-serve-waiter.st");
    const char *storm   = fixture("bugs6-serve-monitor.st");
    char        batch[512];
    int         status;

    /*
     *  KERNB-2: a broken Promise signalled ONE stored Error in every
     *  waiter; eight woken together wrote their handlers into the same
     *  object and answered each other's contexts.  Each must get its
     *  own number back.
     */
    if (write_file(promise,
            "| p results done bad |\n"
            "results := Array new: 8. done := Semaphore new. p := Promise new.\n"
            "1 to: 8 do: [:i | [results at: i put: ([p value] on: Error "
            "do: [:e | e return: i]). done signal] fork].\n"
            "(Delay forMilliseconds: 200) wait.\n"
            "p signalError: (Error new messageText: 'boom').\n"
            "1 to: 8 do: [:i | done wait].\n"
            "bad := 0. 1 to: 8 do: [:i | (results at: i) = i ifFalse: "
            "[bad := bad + 1]].\n"
            "^'promise bad ', bad printString\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", promise);
        status = serve(batch, 8, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL KERNB-2: could not run the server\n");
        } else {
            expect(out, "==> 'promise bad 0'", "KERNB-2 one exception per asker");
            expect_absent(out, "a primitive has failed", "KERNB-2 no stray return:");
        }
    }

    /*
     *  KERNB-3: a Warning poked into a process waiting for a Mutex was
     *  resumed by its own defaultAction straight past the wait, into the
     *  section beside the holder.  The waiter must enter only once the
     *  holder lets go, and the semaphore must count one afterwards.
     */
    if (write_file(waiter,
            "| m holder waiter inside go rel log |\n"
            "m := Mutex new. go := Semaphore new. rel := Semaphore new. "
            "inside := 0. log := OrderedCollection new.\n"
            "holder := [m critical: [go signal. rel wait]] fork. go wait.\n"
            "waiter := [m critical: [inside := inside + 1. "
            "log add: #waiterInside]] fork.\n"
            "(Delay forMilliseconds: 100) wait.\n"
            "waiter signalException: (Warning new messageText: 'poke').\n"
            "(Delay forMilliseconds: 100) wait.\n"
            "log add: (m owner == holder); add: inside.\n"
            "rel signal. (Delay forMilliseconds: 100) wait.\n"
            "log add: inside; add: ((m instVarAt: 1) instVarAt: 3).\n"
            "^log asArray\n") == 0) {
        unsigned    workers[] = { 8, 1 };
        int         run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", waiter);
        for (run_index = 0; run_index < 2; ++run_index) {
            status = serve(batch, workers[run_index], out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL KERNB-3: could not run the server\n");
                break;
            }
            expect(out, "==> (true 0 waiterInside 1 1 )",
                   "KERNB-3 a resumed poke goes back into its wait");
        }
    }

    /*
     *  FIXES-2: a storm of terminates on Monitor waiters left the
     *  Monitor's Mutex owned by nobody with its semaphore at zero, or a
     *  nil in its waiters, and on eight workers the image reported every
     *  process blocked.  A thousand kills of consumers blocked in or
     *  around waitForChange; afterwards critical: must still answer, no
     *  consumer may be left waiting, and the Mutex must be free.
     */
    if (write_file(storm,
            "| m consumers producer killer stop kills fin okCritical live rnd alive |\n"
            "m := Monitor new. stop := false. kills := 0. fin := Semaphore new. "
            "rnd := Random new. consumers := OrderedCollection new.\n"
            "alive := [:i | [[stop] whileFalse: [m critical: [m waitForChange]]] "
            "forkAt: Processor userSchedulingPriority].\n"
            "1 to: 20 do: [:i | consumers add: (alive value: i)].\n"
            "producer := [[stop] whileFalse: [m critical: [m signal]. "
            "Processor yield]] fork.\n"
            "killer := [1 to: 1000 do: [:k | | idx | (Delay forMilliseconds: 1) wait. "
            "idx := (rnd next * consumers size) truncated + 1.\n"
            "    (consumers at: idx) terminate. kills := kills + 1. "
            "consumers at: idx put: (alive value: idx)]. fin signal] fork.\n"
            "fin wait.\n"
            "okCritical := false. [m critical: [okCritical := true]. fin signal] fork. "
            "[(Delay forSeconds: 3) wait. fin signal] fork. fin wait.\n"
            "stop := true. 1 to: 60 do: [:i | m critical: [m signalAll]. "
            "(Delay forMilliseconds: 5) wait].\n"
            "live := consumers count: [:p | p suspendedContext notNil].\n"
            "^{kills. okCritical. live. m hasWaiters. (m instVarAt: 1) owner}\n")
        == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", storm);
        status = serve(batch, 8, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL FIXES-2: could not run the server\n");
        } else {
            expect(out, "==> (1000 true 0 false nil )",
                   "FIXES-2 a terminate storm leaves the Monitor whole");
            expect_absent(out, "sent to a UndefinedObject",
                          "FIXES-2 no nil among the waiters");
            expect_absent(out, "every process is blocked", "FIXES-2 no deadlock");
        }
    }
}

/*
 *  Bugs6, three medium findings in the object memory.
 */
static void
bugs6_medium_om(void)
{
    static char out[65536];
    const char *rss   = fixture("bugs6-serve-rss.st");
    const char *big   = fixture("bugs6-serve-five.bin");
    const char *oom   = fixture("bugs6-serve-oom3.st");
    const char *weak  = fixture("bugs6-serve-weak.st");
    const char *wimg  = fixture("bugs6-serve-weak.im");
    char        batch[1024];
    char        command[2048];
    int         status;

    /*
     *  OM-4: under workers a dead object's body was kept on the magazine
     *  whatever its size, and a small object reusing the entry pinned it:
     *  a hundred five-megabyte Strings dropped and collected left the
     *  process at its high-water mark for good.  Bodies over a page go
     *  back to the allocator when their object dies; the resident size
     *  after the drop must be within 100 MB of the size before.
     */
    /*
     *  Not under a sanitizer: ASAN keeps freed memory in a quarantine and
     *  TSAN in its own allocator, so the resident size does not come back
     *  whatever the collector gave up.
     */
#if !(defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__) \
   || (defined(__has_feature) && (__has_feature(thread_sanitizer) \
                               || __has_feature(address_sanitizer))))
    snprintf(command, sizeof command,
             "dd if=/dev/urandom of=%s bs=1M count=5 2>/dev/null", big);
    (void) run(command, out, sizeof out);
    snprintf(batch, sizeof batch,
             "| rss keep before after |\n"
             "rss := [ | s line v | s := FileStream oldFileNamed: '/proc/self/status'. "
             "v := nil. [s atEnd] whileFalse: [line := s nextLine. "
             "(line beginsWith: 'VmRSS') ifTrue: [v := (line copyFrom: 7 to: line size - 3) "
             "asInteger]]. s close. v].\n"
             "before := rss value. keep := OrderedCollection new.\n"
             "1 to: 100 do: [:i | keep add: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile].\n"
             "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
             "1 to: 300000 do: [:i | Array new: 3]. Smalltalk garbageCollect.\n"
             "after := rss value.\n"
             "^after - before < 102400 ifTrue: ['memory came back'] "
             "ifFalse: [{before. after}]\n", big);
    if (write_file(rss, batch) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", rss);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-4: could not run the server\n");
        } else
            expect(out, "==> 'memory came back'", "OM-4 dead bodies are given back");
    }
#endif

    /*
     *  OM-5: the emergency reserve was lifted once for the whole image, so
     *  the second process to reach the ceiling while the first's handler
     *  unwound found nothing to release and stopped the image, handler or
     *  no handler.  Four runaways at once, each handling OutOfMemory, must
     *  all be caught.  A million, as the runaway check above.
     */
    if (write_file(oom,
            "| fin rs |\n"
            "fin := Semaphore new. rs := Array new: 4.\n"
            "1 to: 4 do: [:w | [ | a | rs at: w put: ([a := OrderedCollection new. "
            "[a add: (Array new: 1)] repeat] on: OutOfMemory do: [:e | e return: #caught]). "
            "a := nil. fin signal] fork].\n"
            "4 timesRepeat: [fin wait].\n"
            "^rs\n") == 0) {
        snprintf(command, sizeof command,
                 "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
                 "-serve %s -workers 8 \"$(cat %s)\" 2>&1",
                 st2026, IMAGE, oom);
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", oom);
        if (write_file(BATCH, batch) == 0) {
            snprintf(command, sizeof command,
                     "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
                     "-serve %s -workers 8 \"$(cat %s)\" 2>&1",
                     st2026, IMAGE, BATCH);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL OM-5: could not run the server\n");
            } else {
                expect(out, "==> (caught caught caught caught )",
                       "OM-5 four handled runaways");
                expect_absent(out, "out of memory activating",
                              "OM-5 the image did not stop");
            }
        }
    }

    /*
     *  OM-6: the Finalizer's mourn raced the owner's at:put: on one
     *  WeakKeyDictionary, so six per cent of dead keys were never removed
     *  and the queue once handed the Finalizer an Array.  Needs the weak
     *  classes, which are the pharo-weak profile's, so that image is
     *  built here; twenty thousand keys die while being added on eight
     *  workers, and once the size settles it must be zero.
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-weak.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, wimg);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL OM-6: cannot build the weak image (exit %d)\n", status);
    } else if (write_file(weak,
            "| d last same fin result |\n"
            "d := WeakKeyDictionary new. fin := Semaphore new. result := nil.\n"
            "[1 to: 20000 do: [:i | d at: Object new put: i. "
            "i \\\\ 2000 = 0 ifTrue: [Smalltalk garbageCollect]]. fin signal] fork.\n"
            "fin wait. last := -1. same := 0.\n"
            "1 to: 120 do: [:i | | s | result isNil ifTrue: [Smalltalk garbageCollect. "
            "(Delay forMilliseconds: 250) wait. s := d size.\n"
            "    s = last ifTrue: [same := same + 1] ifFalse: [same := 0]. last := s.\n"
            "    same >= 8 ifTrue: [result := {s. d keys size. "
            "((d instVarAt: 2) select: [:x | x notNil]) size}]]].\n"
            "^result\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", weak);
        if (write_file(BATCH, batch) == 0) {
            snprintf(command, sizeof command,
                     ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
                     "-serve %s -workers 8 \"$(cat %s)\" 2>&1",
                     st2026, wimg, BATCH);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL OM-6: could not run the weak server\n");
            } else {
                expect(out, "==> (0 0 0 )", "OM-6 every dead key is mourned");
                expect_absent(out, "mourning", "OM-6 only associations are queued");
            }
        }
    }
}

/*
 *  Bugs6, the medium finding in the compiler's one shared dictionary.
 */
static void
bugs6_medium_kern(void)
{
    static char out[65536];
    const char *undeclared = fixture("bugs6-serve-undeclared.st");
    char        batch[1024];
    int         status;

    /*
     *  KERNB-6: eight workers compiling a hundred unknown names each.
     *  Undeclared is a plain Dictionary, and the compiler stored into it
     *  with no lock: two workers found the same empty slot, or one grew
     *  the table under the other, and every run kept 600-700 of the 800
     *  -- and a method compiled against a lost binding held an
     *  Association no declaration could ever adopt.  The store is under
     *  the globals lock now, and so are the class definitions that take
     *  bindings out of Undeclared; eight workers defining classes with a
     *  class variable each run alongside, and every name is where it
     *  should be.  Short names, since each declaration says so on the
     *  Transcript and all of it has to fit the buffer.
     */
    if (write_file(undeclared,
            "| done lost |\n"
            "done := Semaphore new. lost := 0.\n"
            "1 to: 8 do: [:w | [1 to: 100 do: [:i | Compiler evaluate: "
            "'KbU', w printString, 'x', i printString, ' isNil']. done signal] fork].\n"
            "1 to: 8 do: [:w | [1 to: 50 do: [:i | [Object subclass: "
            "('KbC', w printString, 'x', i printString) asSymbol "
            "instanceVariableNames: '' classVariableNames: "
            "'KbV', w printString, 'x', i printString "
            "poolDictionaries: '' category: 'Bugs6-KbProbe'] "
            "on: Error do: [:e | lost := lost + 1000. e return: nil]]. done signal] fork].\n"
            "1 to: 16 do: [:i | done wait].\n"
            "1 to: 8 do: [:w | 1 to: 100 do: [:i | (Undeclared includesKey: "
            "('KbU', w printString, 'x', i printString) asSymbol) "
            "ifFalse: [lost := lost + 1]]].\n"
            "1 to: 8 do: [:w | 1 to: 50 do: [:i | (Smalltalk includesKey: "
            "('KbC', w printString, 'x', i printString) asSymbol) "
            "ifFalse: [lost := lost + 1]]].\n"
            "^'undeclared lost ', lost printString\n") == 0) {
        int     run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", undeclared);
        for (run_index = 0; run_index < 2; ++run_index) {
            status = serve(batch, 8, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL KERNB-6: could not run the server\n");
                break;
            }
            expect(out, "==> 'undeclared lost 0'",
                   "KERNB-6 eight workers compiling unknown names");
            expect_absent(out, "every process is blocked",
                          "KERNB-6 the two locks are taken in one order");
        }
    }
}

/*
 *  Bugs6, the file findings among the medium ones that need a snapshot.
 */
static void
bugs6_medium_files(void)
{
    static char out[65536];
    const char *held_probe = fixture("bugs6-serve-files3.st");
    const char *held       = fixture("bugs6-files3-held.txt");
    const char *held_snap  = fixture("bugs6-files3-snap");
    const char *src_probe  = fixture("bugs6-serve-files5.st");
    const char *src_snap   = fixture("bugs6-files5-snap");
    const char *src_copy   = fixture("bugs6-files5-copy");
    char        image[1024];
    char        changes[1024];
    char        copy[1024];
    char        batch[512];
    char        command[4096];
    char        text[4096];
    int         status;

    /*
     *  FILES-3.  A stream written and not flushed when a snapshot is
     *  taken keeps its bytes: the snapshot releases every open stream,
     *  and release writes out what it holds first.  Before: the file was
     *  empty, in the process that went on as much as in the image saved.
     */
    snprintf(text, sizeof text,
        "| f |\n"
        "f := FileStream fileNamed: '%s'.\n"
        "f nextPutAll: 'hello world'.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: false) ifFalse: [^'resumed'].\n"
        "f close.\n"
        "^(FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
        held, held_snap, held);
    snprintf(image, sizeof image, "%s.im", held_snap);
    snprintf(changes, sizeof changes, "%s.changes", held_snap);
    unlink(held);
    if (write_file(held_probe, text) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", held_probe);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL FILES-3: could not run the server\n");
        } else
            expect(out, "==> 'hello world'",
                   "FILES-3 a stream written across a snapshot");
    }
    unlink(held);
    unlink(image);
    unlink(changes);

    /*
     *  FILES-5.  A method compiled before snapshotAs: has its source in
     *  the image that resumes: the snapshot copies the changes file
     *  beside the image, as saveAs: does.  And an image copied with cp,
     *  which has no changes file of its own, gets a copy of the one it
     *  names at its first load, rather than an empty one.  Before, both
     *  read 'apshotAs: ...' -- the doit logged at that offset of the
     *  empty file the VM had made -- or `position out of bounds'.
     */
    snprintf(text, sizeof text,
        "Object compile: 'zorkA ^''source-of-zorkA''' classified: #probe "
        "notifying: nil.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "^'zorkA source ', ([(Object compiledMethodAt: #zorkA) getSource "
        "asString = 'zorkA ^''source-of-zorkA'''] on: Error do: [:e | "
        "e messageText]) printString\n",
        src_snap);
    snprintf(image, sizeof image, "%s.im", src_snap);
    snprintf(changes, sizeof changes, "%s.changes", src_snap);
    snprintf(copy, sizeof copy, "%s.im", src_copy);
    unlink(image);
    unlink(changes);
    if (write_file(src_probe, text) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", src_probe);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL FILES-5: could not run the server\n");
        } else {
            ++st_test_checks;
            if (access(changes, R_OK) != 0) {
                ++st_test_failures;
                printf("  FAIL FILES-5: the snapshot made no %s\n", changes);
            }
            snprintf(command, sizeof command,
                     ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                     " %s -serve %s -workers 2 2>&1",
                     st2026, image);
            status = run(command, out, sizeof out);
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL FILES-5: could not run the saved image\n");
            } else
                expect(out, "==> 'zorkA source true'",
                       "FILES-5 a method's source after snapshotAs:");
            /*  The cp case: the saved image under a name with nothing beside it.  */
            snprintf(command, sizeof command, "cp %s %s", image, copy);
            status = run(command, out, sizeof out);
            if (status == 0) {
                snprintf(command, sizeof command,
                         ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                         " %s -serve %s -workers 2 2>&1",
                         st2026, copy);
                status = run(command, out, sizeof out);
                ++st_test_checks;
                if (status < 0) {
                    ++st_test_failures;
                    printf("  FAIL FILES-5: could not run the copied image\n");
                } else
                    expect(out, "==> 'zorkA source true'",
                           "FILES-5 a method's source in a copy of the image");
            }
        }
    }
    unlink(image);
    unlink(changes);
    snprintf(changes, sizeof changes, "%s.im.changes", src_snap);
    unlink(changes);
    unlink(copy);
    snprintf(changes, sizeof changes, "%s.im.changes", src_copy);
    unlink(changes);
    snprintf(changes, sizeof changes, "%s.changes", src_copy);
    unlink(changes);
}

/*
 *  Bugs6 FIXES-1 (medium) and COMP-3 (low-medium): the `^' through ensure:
 *  at the top of -eval, and the doctest run that could not fail.  Both are
 *  the binary's own paths, so both are run as commands.
 */
static void
bugs6_medium_eval(void)
{
    static char out[65536];
    const char *mixed = fixture("bugs6-comp3-mixed.class.st");
    const char *clean = fixture("bugs6-comp3-clean.class.st");
    const char *lacks = fixture("bugs6-comp3-lacks.class.st");
    char        command[4096];
    int         status;

    /*
     *  FIXES-1.  The body of -eval is the bottom of its process, and a
     *  `^' from a block with an ensure: or ifCurtailed: between it and
     *  that body answers the value, as `[^9] value. 5' always did.
     *  Before: `Error: 'a primitive has failed'', then 5, exit 1.
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-eval '[[^9] ensure: [1]] value. 5' 2>/dev/null", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0 || strcmp(out, "9\n") != 0) {
        ++st_test_failures;
        printf("  FAIL FIXES-1 -eval ^ through ensure: exit %d, output '%s', "
               "want 9\n", status, out);
    }
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-eval '[:x | [^x] ifCurtailed: [1]] value: 9. 5' 2>/dev/null",
             st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0 || strcmp(out, "9\n") != 0) {
        ++st_test_failures;
        printf("  FAIL FIXES-1 -eval ^ through ifCurtailed: exit %d, "
               "output '%s', want 9\n", status, out);
    }

    /*
     *  COMP-3.  -doctests tells a broken example -- one that raises, or
     *  does not compile -- from one that needs a selector this image has
     *  not got, names each with its reason, reads several examples out of
     *  one comment, lets an example end in a period or hold the separator
     *  in a string, and exits 1 unless every example passed.  Before, the
     *  five that were not `3 + 4 >>> 7' all counted as needing something
     *  not here, and the exit status was 0.
     */
    if (write_file(mixed,
            "Class {\n\t#name : 'Bugs6Dt',\n\t#superclass : 'Object',\n"
            "\t#category : 'Bugs6-Dt'\n}\n\n"
            "Bugs6Dt >> a [\n\t\"3 + 4 >>> 7\"\n\t^1\n]\n\n"
            "Bugs6Dt >> b [\n\t\"3 zork >>> 8\"\n\t^1\n]\n\n"
            "Bugs6Dt >> c [\n\t\"3 + >>> 7\"\n\t^1\n]\n\n"
            "Bugs6Dt >> d [\n\t\"3 + 4 >>> 7.\"\n\t^1\n]\n\n"
            "Bugs6Dt >> e [\n\t\"3 + 4 >>> 7. 2 + 2 >>> 4\"\n\t^1\n]\n\n"
            "Bugs6Dt >> f [\n\t\"(Error signal: 'boom') >>> 5\"\n\t^1\n]\n\n"
            "Bugs6Dt >> g [\n\t\"('a>>>b' size) >>> 5.\n\t 3 + 0.5 >>> 3.5\"\n\t^1\n]\n")
        == 0) {
        snprintf(command, sizeof command,
                 "%s -bootstrap -profile profiles/st2026.profile "
                 "-doctests %s 2>&1", st2026, mixed);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status != 1) {
            ++st_test_failures;
            printf("  FAIL COMP-3 -doctests with broken examples exited %d, "
                   "want 1\n", status);
        }
        expect(out, "9 doctests in 7 methods of 1 files: 6 passed, 0 wrong, "
                    "1 need something not here, 2 broken",
               "COMP-3 the four counts");
        expect(out, "missing: 3 zork  (", "COMP-3 a missing selector named");
        expect(out, "Bugs6Dt): Message not understood: zork",
               "COMP-3 a missing selector's reason");
        expect(out, "broken: (Error signal: 'boom')  (",
               "COMP-3 an example that raises named");
        expect(out, "Bugs6Dt): boom", "COMP-3 the exception's text");
        expect(out, "broken: 3 +  (", "COMP-3 an example that does not compile");
        expect_absent(out, "wrong:", "COMP-3 nothing counted wrong");
    }
    if (write_file(clean,
            "Class {\n\t#name : 'Bugs6Dt',\n\t#superclass : 'Object',\n"
            "\t#category : 'Bugs6-Dt'\n}\n\n"
            "Bugs6Dt >> a [\n\t\"3 + 4 >>> 7. (3 @ 4) >>> 3@4.\"\n\t^1\n]\n")
        == 0) {
        snprintf(command, sizeof command,
                 "%s -bootstrap -profile profiles/st2026.profile "
                 "-doctests %s 2>&1", st2026, clean);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status != 0) {
            ++st_test_failures;
            printf("  FAIL COMP-3 -doctests with every example passing "
                   "exited %d, want 0\n", status);
        }
        expect(out, "2 doctests in 1 methods of 1 files: 2 passed, 0 wrong, "
                    "0 need something not here, 0 broken",
               "COMP-3 two examples in one comment");
    }
    if (write_file(lacks,
            "Class {\n\t#name : 'Bugs6Dt',\n\t#superclass : 'Object',\n"
            "\t#category : 'Bugs6-Dt'\n}\n\n"
            "Bugs6Dt >> a [\n\t\"3 zork >>> 7\"\n\t^1\n]\n")
        == 0) {
        snprintf(command, sizeof command,
                 "%s -bootstrap -profile profiles/st2026.profile "
                 "-doctests %s 2>&1", st2026, lacks);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status != 1) {
            ++st_test_failures;
            printf("  FAIL COMP-3 -doctests needing a selector exited %d, "
                   "want 1\n", status);
        }
    }
    unlink(mixed);
    unlink(clean);
    unlink(lacks);
}

/*
 *  A profile in the fixture directory that adds one package directory to
 *  st2026: what the bootstrap and the survey are asked about below.
 */
static void
write_probe_profile(const char *path, const char *name, const char *package)
{
    char    cwd[2048];
    char    text[4096];

    if (!getcwd(cwd, sizeof cwd))
        cwd[0] = '\0';
    /*
     *  Absolute, both of them: a profile's paths are relative to the
     *  profile's own directory, and the test directory is named relative
     *  to the tree.
     */
    snprintf(text, sizeof text,
             "Profile {\n\t#name : '%s',\n\t#requires : [ '%s/profiles/st2026' ],\n"
             "\t#dialect : 'closures',\n\t#packages : [ '%s%s%s' ]\n}\n",
             name, cwd, package[0] == '/' ? "" : cwd,
             package[0] == '/' ? "" : "/", package);
    write_file(path, text);
}

/*
 *  Bugs6, the low findings that are the binary's own paths: SCHED-5,
 *  COMP-4, COMP-9, COMP-10, COMP-11, COMP-15 and COMP-16.
 */
static void
bugs6_low_vm(void)
{
    static char out[65536];
    static char text[8192];
    const char *dir_a    = fixture("bugs6-comp9a");
    const char *dir_b    = fixture("bugs6-comp9b");
    const char *dir_c    = fixture("bugs6-comp9c");
    const char *dir_lp   = fixture("bugs6-comp10");
    const char *dir_ck   = fixture("bugs6-comp15");
    const char *dir_lit  = fixture("bugs6-comp16");
    const char *prof_a   = fixture("bugs6-comp9a.profile");
    const char *prof_b   = fixture("bugs6-comp9b.profile");
    const char *prof_c   = fixture("bugs6-comp9c.profile");
    const char *prof_lp  = fixture("bugs6-comp10.profile");
    const char *prof_ck  = fixture("bugs6-comp15.profile");
    char        file[1024];
    char        file2[1024];
    char        command[4096];
    int         status;
    unsigned    i;
    size_t      n;

    /*
     *  SCHED-5.  An -eval the scheduler stopped for want of anything to
     *  run exits 1 and says so; it printed the verdict, then nil, and
     *  exited 0.
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-eval 'Semaphore new wait. 1' 2>&1", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 1) {
        ++st_test_failures;
        printf("  FAIL SCHED-5 a blocked -eval exited %d, want 1\n", status);
    }
    expect(out, "every process is blocked", "SCHED-5 the verdict");
    expect(out, "the expression did not finish: every process was blocked",
           "SCHED-5 the exit's reason");

    /*
     *  SCHED-5, found alongside by the thread sanitizer: the idle loop's
     *  five-minute backstop gave the verdict while another worker was
     *  still computing -- one process allocating for six minutes under
     *  TSAN, three workers idle, and the image ended under it as blocked,
     *  the dump showing interpreter 0 executing.  There is no backstop
     *  now (Bugs10 SCHED-4: the count it kept could not reach it, and
     *  ST_IDLE_BACKSTOP_SECONDS=2 here changed nothing): the verdict is
     *  every worker idle, and a six-second loop on one of four workers
     *  must finish with none printed.
     */
    if (write_file(BATCH,
            "| start x | start := Time millisecondClockValue. x := 0. "
            "[Time millisecondClockValue - start < 6000] whileTrue: [x := x + 1]. "
            "'busy done'\n") == 0) {
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                 " %s -serve %s -workers 4 \"$(cat %s)\" 2>&1",
                 st2026, IMAGE, BATCH);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL SCHED-5 backstop: could not run the server\n");
        } else {
            expect(out, "==> 'busy done'", "SCHED-5 one worker busy past the backstop");
            expect_absent(out, "every process is blocked",
                          "SCHED-5 no verdict while a worker runs");
        }
    }

    /*  COMP-4.  -eval prints true as true.  */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-eval '^3 < 4' 2>/dev/null", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0 || strcmp(out, "true\n") != 0) {
        ++st_test_failures;
        printf("  FAIL COMP-4 -eval '^3 < 4': exit %d, output '%s', want true\n",
               status, out);
    }

    /*
     *  COMP-9.  A bootstrap syntax error names the file line it is on:
     *  the same bad line alone, after a three-line comment, and after a
     *  two-line string.  Before: 16, 17 and 18 for 14, 17 and 17.
     */
    mkdir(dir_a, 0755);
    mkdir(dir_b, 0755);
    mkdir(dir_c, 0755);
    snprintf(file, sizeof file, "%s/Lc.class.st", dir_a);
    write_file(file,
        "Class {\n\t#name : 'Lc',\n\t#superclass : 'Object',\n\t#category : 'Lc'\n}\n\n"
        "{ #category : 'x' }\nLc >> good [\n\t^1\n]\n\n"
        "{ #category : 'x' }\nLc >> bad [\n\t^1 foo: )\n]\n");
    snprintf(file, sizeof file, "%s/Lc.class.st", dir_b);
    write_file(file,
        "Class {\n\t#name : 'Lc',\n\t#superclass : 'Object',\n\t#category : 'Lc'\n}\n\n"
        "{ #category : 'x' }\nLc >> good [\n\t^1\n]\n\n"
        "{ #category : 'x' }\nLc >> bad [\n\t\"one\n\t two\n\t three\"\n\t^1 foo: )\n]\n");
    snprintf(file, sizeof file, "%s/Lc.class.st", dir_c);
    write_file(file,
        "Class {\n\t#name : 'Lc',\n\t#superclass : 'Object',\n\t#category : 'Lc'\n}\n\n"
        "{ #category : 'x' }\nLc >> good [\n\t^1\n]\n\n"
        "{ #category : 'x' }\nLc >> bad [\n\t| s |\n\ts := 'one\n\t two'.\n\t^1 foo: )\n]\n");
    write_probe_profile(prof_a, "zzlca", dir_a);
    write_probe_profile(prof_b, "zzlcb", dir_b);
    write_probe_profile(prof_c, "zzlcc", dir_c);
    snprintf(command, sizeof command,
             "%s -bootstrap -profile %s -eval '^1' 2>&1", st2026, prof_a);
    run(command, out, sizeof out);
    expect(out, "Lc.class.st:14: in Lc: unexpected token",
           "COMP-9 the bad line alone");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile %s -eval '^1' 2>&1", st2026, prof_b);
    run(command, out, sizeof out);
    expect(out, "Lc.class.st:17: in Lc: unexpected token",
           "COMP-9 after a three-line comment");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile %s -eval '^1' 2>&1", st2026, prof_c);
    run(command, out, sizeof out);
    expect(out, "Lc.class.st:17: in Lc: unexpected token",
           "COMP-9 after a two-line string");

    /*
     *  COMP-10.  A method pattern longer than 511 bytes is read whole by
     *  the C reader: eleven keywords, a 209-byte selector, 571 bytes in
     *  all, with the 512th byte inside an argument name.
     */
    mkdir(dir_lp, 0755);
    snprintf(file, sizeof file, "%s/Lp.class.st", dir_lp);
    n = (size_t) snprintf(text, sizeof text,
             "Class {\n\t#name : 'Lp',\n\t#superclass : 'Object',\n"
             "\t#category : 'Lp'\n}\n\n{ #category : 'x' }\nLp >> ");
    for (i = 0; i < 11; ++i)
        n += (size_t) snprintf(text + n, sizeof text - n,
                               "k%02uwwwwwwwwwwwwwww: a%02uxxxxxxxxxxxxxxxxxxxxxxxxxxxx%s",
                               i, i, i < 10 ? " " : "");
    snprintf(text + n, sizeof text - n,
             " [\n\t^a00xxxxxxxxxxxxxxxxxxxxxxxxxxxx\n]\n");
    write_file(file, text);
    write_probe_profile(prof_lp, "zzlp", dir_lp);
    snprintf(command, sizeof command, "%s -syntax %s 2>&1", st2026, file);
    status = run(command, out, sizeof out);
    expect(out, "1 files, 1 methods, 1 compiled, 0 failed",
           "COMP-10 the survey reads the whole pattern");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile %s -eval '^((Smalltalk at: #Lp) selectors "
             "collect: [:s | s numArgs]) printString' 2>&1", st2026, prof_lp);
    run(command, out, sizeof out);
    expect(out, "a Set(11 )", "COMP-10 the bootstrap installs eleven arguments");

    /*  COMP-11.  Counts are decimal: 010 is ten, and 0x8 is not a number.  */
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 20 %s -serve %s -workers 010 /dev/null 2>&1",
             st2026, IMAGE);
    run(command, out, sizeof out);
    expect(out, "on 10 workers", "COMP-11 -workers 010 is ten");
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 20 %s -serve %s -workers 0x8 /dev/null 2>&1",
             st2026, IMAGE);
    run(command, out, sizeof out);
    expect(out, "not `0x8'", "COMP-11 -workers 0x8 is refused");

    /*
     *  COMP-15.  A chunk-format class comment written after a method
     *  category is kept.  The same directory holds a chunk file with a
     *  three-character binary selector, for COMP-16 below.
     */
    mkdir(dir_ck, 0755);
    snprintf(file, sizeof file, "%s/Ck4.st", dir_ck);
    write_file(file,
        "Object subclass: #Ck4\n  instanceVariableNames: ''\n  classVariableNames: ''\n"
        "  poolDictionaries: ''\n  category: 'Ck'!\n\n!Ck4 methodsFor: 'x'!\nfoo\n\t^1! !\n\n"
        "Ck4 comment: 'after the methods, no bang'!\n");
    snprintf(file2, sizeof file2, "%s/Bin.st", dir_ck);
    write_file(file2,
        "Object subclass: #Bin\n  instanceVariableNames: ''\n  classVariableNames: ''\n"
        "  poolDictionaries: ''\n  category: 'Ck'!\n\n!Bin methodsFor: 'x'!\nthree\n\t^3 <=> 4! !\n");
    write_probe_profile(prof_ck, "zzck", dir_ck);
    snprintf(command, sizeof command,
             "%s -bootstrap -profile %s -eval '^(Smalltalk at: #Ck4) comment printString' 2>&1",
             st2026, prof_ck);
    run(command, out, sizeof out);
    expect(out, "'after the methods, no bang'", "COMP-15 the comment after the methods");

    /*
     *  COMP-16.  The survey counts literals as the bootstrap will -- a
     *  method of seventy distinct Symbols fails, one of seventy of the
     *  same Symbol passes -- and under -profile reads each file in the
     *  dialect the profile gives it: a chunk file with a three-character
     *  binary selector fails on its own and passes in a closures profile.
     */
    mkdir(dir_lit, 0755);
    snprintf(file, sizeof file, "%s/Lit.class.st", dir_lit);
    n = (size_t) snprintf(text, sizeof text,
             "Class {\n\t#name : 'Lit',\n\t#superclass : 'Object',\n"
             "\t#category : 'Lit'\n}\n\n{ #category : 'x' }\nLit >> many [\n\t^{");
    for (i = 0; i < 70; ++i)
        n += (size_t) snprintf(text + n, sizeof text - n, "#s%u%s", i,
                               i < 69 ? ". " : "");
    snprintf(text + n, sizeof text - n, "}\n]\n");
    write_file(file, text);
    snprintf(command, sizeof command, "%s -syntax %s 2>&1", st2026, file);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 1) {
        ++st_test_failures;
        printf("  FAIL COMP-16 a 70-Symbol method surveyed with exit %d, want 1\n",
               status);
    }
    expect(out, "more than 63 literals referenced", "COMP-16 the ceiling is counted");
    snprintf(file, sizeof file, "%s/Lit2.class.st", dir_lit);
    n = (size_t) snprintf(text, sizeof text,
             "Class {\n\t#name : 'Lit2',\n\t#superclass : 'Object',\n"
             "\t#category : 'Lit'\n}\n\n{ #category : 'x' }\nLit2 >> same [\n\t^{");
    for (i = 0; i < 70; ++i)
        n += (size_t) snprintf(text + n, sizeof text - n, "#same%s",
                               i < 69 ? ". " : "");
    snprintf(text + n, sizeof text - n, "}\n]\n");
    write_file(file, text);
    snprintf(command, sizeof command, "%s -syntax %s 2>&1", st2026, file);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL COMP-16 seventy of one Symbol surveyed with exit %d, want 0\n",
               status);
    }
    snprintf(command, sizeof command, "%s -syntax %s 2>&1", st2026, file2);
    run(command, out, sizeof out);
    expect(out, "1 files, 1 methods, 0 compiled, 1 failed",
           "COMP-16 a chunk file alone is Blue Book");
    snprintf(command, sizeof command, "%s -syntax -profile %s 2>&1", st2026, prof_ck);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL COMP-16 the closures profile's survey exited %d, want 0\n",
               status);
    }
    expect(out, " 0 failed", "COMP-16 the profile's dialect for a chunk file");

    /*
     *  The six source trees go here, with the checks that read them.
     *  fixtures_remove at the end of the run takes files away and not
     *  directories, so each run left all six in the build's test
     *  directory, where the Makefile says the suites leave nothing of a
     *  run that finished (Bugs08 DOCS-3).  The profiles beside them are
     *  files, and fixtures_remove has them.
     */
    snprintf(command, sizeof command, "rm -rf %s %s %s %s %s %s",
             dir_a, dir_b, dir_c, dir_lp, dir_ck, dir_lit);
    (void) system(command);
}

/*
 *  Bugs6 KERNA-24 to KERNA-30, KERNA-32 and KERNA-33: the chronology
 *  findings, which are pharo/System-Time's and so the pharo-time profile's.
 *  Each doIt is run by the binary under that profile, two of them under a
 *  named time zone, since a Date's zone is the host's.
 */
static void
bugs6_low_chron(void)
{
    static char out[65536];
    char        command[4096];

    /*
     *  KERNA-24 and KERNA-25.  A four-digit year is the year it says, the
     *  century rule applies only to one or two digits; leap years agree
     *  with the Julian-day arithmetic.
     */
    snprintf(command, sizeof command,
             "TZ=America/Chicago %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"^{(DateAndTime fromString: '0050-01-02T00:00:00Z') printString. "
             "((DateAndTime fromString: (DateAndTime year: 50 month: 1 day: 2 hour: 0 "
             "minute: 0 second: 0 offset: Duration zero) printString) year). "
             "((Date readFrom: '0050-01-02' pattern: 'yyyy-mm-dd') year). "
             "((Date readFrom: '50-01-02' pattern: 'yy-mm-dd') year). "
             "((Date readFrom: '50-01-02' pattern: 'y-mm-dd') year). "
             "((Date readFrom: '2050-01-02' pattern: 'y-mm-dd') year). "
             "(DateAndTime year: 0 month: 3 day: 1) - (DateAndTime year: 0 month: 2 day: 1). "
             "Year isLeapYear: 0. Year isLeapYear: -1. Year isLeapYear: 2024. "
             "Year isLeapYear: 1900. Year isLeapYear: 2000. "
             "[(Date year: -1 month: 2 day: 29) printString] on: Error do: [:e | 'refused']. "
             "(Year year: -1) daysInYear. (DateAndTime year: -1 month: 12 day: 31) dayOfYear} "
             "printString\" 2>&1", st2026);
    run(command, out, sizeof out);
    expect(out, "('0050-01-02T00:00:00+00:00' 50 50 2050 2050 2050 29:00:00:00 "
                "true false true false true 'refused' 365 365 )",
           "KERNA-24 and KERNA-25 years and leap years");

    /*
     *  KERNA-26, 27, 28 and 30.  A weekday for a negative Julian day,
     *  working days Monday to Friday, a Time equal to no Duration, and
     *  the deprecated methods doing their work.  15 June 5001 BC
     *  (astronomical year -5000) is a Sunday in the proleptic Gregorian
     *  calendar, Julian day number -104987; it read Friday while the
     *  constructor, and asDate after it, rounded a negative quotient
     *  toward zero and each lost a day (Bugs08 KERNA-6).
     */
    snprintf(command, sizeof command,
             "TZ=America/Chicago %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"^{(DateAndTime year: -4714 month: 1 day: 1) dayOfWeek. "
             "(DateAndTime year: -5000 month: 6 day: 15) asDate weekday. "
             "(DateAndTime year: 2026 month: 10 day: 9) dayOfWeekName. "
             "((Timespan starting: (DateAndTime year: 2026 month: 10 day: 5) duration: 7 days) "
             "workDates collect: [:d | d weekday]) asArray. "
             "(Time seconds: 5) = (Duration seconds: 5). (Duration seconds: 5) = (Time seconds: 5). "
             "(Time seconds: 5) = (Time seconds: 5). "
             "[(DateAndTime now + 60) class name] on: Error do: [:e | e messageText]. "
             "['0:01:00:00' asDuration printString] on: Error do: [:e | e messageText]. "
             "['2026-10-09T00:00:00Z' asDateAndTime year] on: Error do: [:e | e messageText]} "
             "printString\" 2>&1", st2026);
    run(command, out, sizeof out);
    expect(out, "(3 Sunday Friday (Monday Tuesday Wednesday Thursday Friday ) false false "
                "true DateAndTime '0:01:00:00' 2026 )",
           "KERNA-26, 27, 28 and 30");

    /*
     *  KERNA-29 and KERNA-33.  A Date from a day count is Pharo's UTC
     *  midnight, as Pharo's DateTest pins it, but it is a whole number of
     *  days from a Date by name west of Greenwich; the Unix time of an
     *  instant before the epoch is its floor.
     *
     *  Under TZ=CST6, a zone six hours west with no daylight-saving rule
     *  (Bugs07 DOCS-1).  This ran under America/Chicago and expected
     *  `-05:00', the offset of the October day it was written: Pharo's
     *  DateAndTime stamps an instant, even one in 1969, with TODAY's local
     *  offset (Time class>>localOffsetSeconds asks about now, as Pharo's
     *  LocalTimeZone does), so from November to March the same doIt
     *  answers `-06:00' and `make test' failed every winter with nothing
     *  wrong.  What the check is about -- the epoch floor and a Date a
     *  whole day west of Greenwich -- holds under any western offset; a
     *  zone with no rule answers the same on every day of the year.
     */
    snprintf(command, sizeof command,
             "TZ=CST6 %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"^{(Date fromDays: 0) start printString. "
             "(Date fromDays: 45000) subtractDate: (Date year: 1901 month: 1 day: 1). "
             "(Date year: 1901 month: 1 day: 1) subtractDate: (Date fromDays: 45000). "
             "(Date fromDays: 0) printString. "
             "(DateAndTime fromString: '1969-12-31T23:59:59.5Z') asUnixTime. "
             "(DateAndTime fromString: '1900-12-31T23:59:59.5Z') asSeconds. "
             "(DateAndTime fromString: '1970-01-01T00:00:00.5Z') asUnixTime. "
             "(DateAndTime fromString: '1970-01-01T00:00:01Z') asUnixTime. "
             "(DateAndTime fromUnixTime: -1) printString} printString\" 2>&1", st2026);
    run(command, out, sizeof out);
    expect(out, "('1901-01-01T00:00:00+00:00' 45000 -45000 '1 January 1901' "
                "-1 -1 0 1 '1969-12-31T17:59:59-06:00' )",
           "KERNA-29 and KERNA-33 under TZ=CST6");

    /*
     *  KERNA-32.  A negative half-hour zone prints its minutes unsigned.
     *  Under TZ=NST3:30, Newfoundland's standard offset with no daylight-
     *  saving rule, for the reason above (Bugs07 DOCS-1): America/St_Johns
     *  is LT-2:30 in summer and LT-3:30 in winter.
     */
    snprintf(command, sizeof command,
             "TZ=NST3:30 %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"DateAndTime localTimeZone abbreviation\" 2>&1", st2026);
    run(command, out, sizeof out);
    expect(out, "\nLT-3:30\n", "KERNA-32 LT-3:30");
}

/*
 *  Bugs6 KERNB-9: eight workers restarting the finalizer at once leave one
 *  finalization process, and the one from before is gone.
 */
static void
bugs6_low_kernb(void)
{
    static char out[65536];
    const char *probe = fixture("bugs6-serve-kernb9.st");
    char        batch[1024];
    int         status;

    if (write_file(probe,
            "| done before after procs |\n"
            "done := Semaphore new. before := Finalizer process.\n"
            "1 to: 8 do: [:w | [Finalizer restart. done signal] fork]. "
            "1 to: 8 do: [:i | done wait].\n"
            "(Delay forMilliseconds: 200) wait. after := Finalizer process.\n"
            "procs := Process allInstances select: [:p | p suspendedContext notNil "
            "and: [p ~~ after and: [p ~~ before and: [p priority = Processor "
            "userInterruptPriority]]]].\n"
            "^'finalizers: ', procs size printString, ' before alive: ', "
            "before suspendedContext notNil printString\n") != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 8, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-9: could not run the server\n");
    }  else
        expect(out, "==> 'finalizers: 0 before alive: false'",
               "KERNB-9 one finalization process after eight restarts");
    unlink(probe);
}

/*
 *  Bugs07, the virtual machine's findings: become:'s pin test, the
 *  receiver that changes shape under its method, the Message pushed onto a
 *  full frame, and the timer thread freeing TimingSemaphore.
 */
static void
bugs7_vm(void)
{
    static char out[65536];
    const char *pins  = fixture("bugs7-serve-pins.st");
    const char *loops = fixture("bugs7-serve-loops.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    /*
     *  KERNB-1: become:'s pin test walked field 3 of ANY object as a
     *  process list and field 0 of each "link" as nextLink.  A Set or an
     *  OrderedCollection grows by become:, and an element whose first
     *  instance variable names the collection's holder made every grow a
     *  refused become: -- the Set stopped at 3 elements, the
     *  OrderedCollection at 10.  A process on a ready list is still
     *  refused, as Bugs6 OM-3 meant.
     */
    if (write_file(pins,
            "| holder r out item p |\n"
            "Object subclass: #Bugs7Holder instanceVariableNames: 'items name' "
            "classVariableNames: '' poolDictionaries: '' category: 'Bugs7'.\n"
            "Object subclass: #Bugs7Item instanceVariableNames: 'owner name' "
            "classVariableNames: '' poolDictionaries: '' category: 'Bugs7'.\n"
            "out := OrderedCollection new.\n"
            "holder := (Smalltalk at: #Bugs7Holder) new. "
            "holder instVarAt: 1 put: Set new.\n"
            "r := [1 to: 200 do: [:i | item := (Smalltalk at: #Bugs7Item) new. "
            "item instVarAt: 1 put: holder. (holder instVarAt: 1) add: item]. #ok] "
            "on: Error do: [:e | e return: #refused].\n"
            "out add: r; add: (holder instVarAt: 1) size.\n"
            "holder := (Smalltalk at: #Bugs7Holder) new. "
            "holder instVarAt: 1 put: OrderedCollection new.\n"
            "r := [1 to: 200 do: [:i | item := (Smalltalk at: #Bugs7Item) new. "
            "item instVarAt: 1 put: holder. (holder instVarAt: 1) addFirst: item]. "
            "#ok] on: Error do: [:e | e return: #refused].\n"
            "out add: r; add: (holder instVarAt: 1) size.\n"
            "p := [3 + 4] forkAt: Processor systemBackgroundPriority.\n"
            "out add: ([p become: Object new. #bad] on: Error do: [:e | #refused]).\n"
            "p terminate.\n"
            "^out asArray\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", pins);
        status = serve(batch, 1, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL KERNB-1: could not run the server\n");
        } else {
            expect(out, "==> (ok 200 ok 200 refused )",
                   "KERNB-1 collections whose elements name their holder grow");
            expect(out, "3 + 4 ==> 7", "KERNB-1 the image survived");
        }
    }

    /*
     *  KERNB-1: an element whose first instance variable is itself made
     *  the walk a cycle, run in C inside the safepoint with every other
     *  worker parked behind it: the image stopped, deaf to SIGTERM.
     */
    if (write_file(loops,
            "| s r item |\n"
            "Object subclass: #Bugs7Loop instanceVariableNames: 'next name' "
            "classVariableNames: '' poolDictionaries: '' category: 'Bugs7'.\n"
            "s := Set new.\n"
            "r := [1 to: 200 do: [:i | item := (Smalltalk at: #Bugs7Loop) new. "
            "item instVarAt: 1 put: item. s add: item]. #ok] "
            "on: Error do: [:e | e return: #refused].\n"
            "^Array with: r with: s size\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", loops);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL KERNB-1: could not run the server\n");
        } else {
            expect(out, "==> (ok 200 )",
                   "KERNB-1 a Set of self-referencing objects grows");
            expect(out, "3 + 4 ==> 7", "KERNB-1 the pool survived the cycle");
        }
    }

    /*
     *  KERNB-1: Pharo's AnnouncementSubscription -> Announcer ->
     *  SubscriptionRegistry -> its IdentitySet is such a chain, and an
     *  Announcer took six subscriptions.
     */
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -bootstrap "
             "-profile profiles/pharo-announcements.profile -eval "
             "\"| ann sub r | ann := Announcer new. sub := Object new. "
             "r := [1 to: 50 do: [:i | ann when: Announcement do: [:a | 1] "
             "for: sub]. #ok] on: Error do: [:e | e return: #refused]. "
             "^{r. ann numberOfSubscriptions} printString\" 2>&1", st2026);
    run(command, out, sizeof out);
    expect(out, "\n(ok 50 )\n", "KERNB-1 an Announcer takes fifty subscriptions");

    /*
     *  KERNB-4: a method running on one worker while another reshapes its
     *  receiver's class.  A variable added in front of `d' made the
     *  running `d := d + 1' write into what was now `c' (28 million
     *  increments landed there); one removed made `d' read past the new
     *  body.  The old activation is abandoned with a CorruptMethod at its
     *  first moved field, and `c' is untouched.  A variable appended at
     *  the end moves nothing, and the same loop runs to the end.
     */
    {
        static const struct {
            const char *fields;
            const char *want;
            const char *what;
        } reshapes[] = {
            { "x a b c d", "==> (CorruptMethod 0 )",
              "KERNB-4 a field inserted under a running method" },
            { "b c d",     "==> (CorruptMethod 0 )",
              "KERNB-4 a field removed under a running method" },
            { "a b c d e", "==> (3000000 0 )",
              "KERNB-4 a field appended under a running method" },
        };
        size_t  k;

        for (k = 0; k < sizeof reshapes / sizeof reshapes[0]; ++k) {
            char    text[2048];

            snprintf(text, sizeof text,
                "| cls obj done r |\n"
                "Object subclass: #Bugs7R instanceVariableNames: 'a b c d' "
                "classVariableNames: '' poolDictionaries: '' category: 'Bugs7'.\n"
                "cls := Smalltalk at: #Bugs7R.\n"
                "cls compile: 'init a := 0. b := 0. c := 0. d := 0'.\n"
                "cls compile: 'spin: n | i | i := 0. [i < n] whileTrue: "
                "[d := d + 1. i := i + 1]. ^d'.\n"
                "obj := cls new init; yourself. done := Semaphore new.\n"
                "[r := [obj spin: 3000000] on: Error do: [:e | e class name]. "
                "done signal] fork.\n"
                "(Delay forMilliseconds: 20) wait.\n"
                "Object subclass: #Bugs7R instanceVariableNames: '%s' "
                "classVariableNames: '' poolDictionaries: '' category: 'Bugs7'.\n"
                "done wait.\n"
                "^Array with: r with: (obj instVarAt: "
                "((Smalltalk at: #Bugs7R) allInstVarNames indexOf: 'c'))\n",
                reshapes[k].fields);
            if (write_file(pins, text) != 0)
                continue;
            snprintf(batch, sizeof batch,
                     "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                     "contentsOfEntireFile\n3 + 4\n", pins);
            status = serve(batch, 4, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL KERNB-4: could not run the server\n");
            } else {
                expect(out, reshapes[k].want, reshapes[k].what);
                expect(out, "3 + 4 ==> 7", "KERNB-4 the pool survived");
            }
        }
    }

    /*
     *  Bugs08 KERNB-2: the same, through a send to super.  B>>work: loops
     *  on `super bump' while A is redefined with its two fields swapped;
     *  C, below B with 150 methods to recompile, holds the window open in
     *  which B's instances are migrated and the literal in B>>work: still
     *  names the old B, so the super send finds the old A>>bump; the
     *  empty inner loop keeps B>>work:, not A>>bump, the method most often
     *  running when the reshape marks it.  The new context carried no
     *  mark, and `a := a + 1' wrote into what was now `b': about 55,000 of
     *  the 3,000,000 in each of four runs.  It carries the sender's mark
     *  now and is refused at `a' (CorruptMethod in four of four); `b' is
     *  untouched whichever way the race goes.
     */
    if (write_file(pins,
            "| sup sub obj done r |\n"
            "Object subclass: #Bugs8nKbA instanceVariableNames: 'a b' "
            "classVariableNames: '' poolDictionaries: '' category: 'Bugs8n'.\n"
            "(Smalltalk at: #Bugs8nKbA) subclass: #Bugs8nKbB "
            "instanceVariableNames: 'e' classVariableNames: '' "
            "poolDictionaries: '' category: 'Bugs8n'.\n"
            "(Smalltalk at: #Bugs8nKbB) subclass: #Bugs8nKbC "
            "instanceVariableNames: 'g' classVariableNames: '' "
            "poolDictionaries: '' category: 'Bugs8n'.\n"
            "sup := Smalltalk at: #Bugs8nKbA. sub := Smalltalk at: #Bugs8nKbB.\n"
            "sup compile: 'init a := 0. b := 1000'.\n"
            "sup compile: 'bump a := a + 1'.\n"
            "sup compile: 'b ^b'.\n"
            "sub compile: 'work: n | i | i := 0. [i < n] whileTrue: "
            "[i := i + 1. 1 to: 20 do: [:j | ]. super bump]. ^#finished'.\n"
            "1 to: 150 do: [:k | (Smalltalk at: #Bugs8nKbC) compile: "
            "'m', k printString, ' ^g'].\n"
            "obj := sub new init; yourself. done := Semaphore new.\n"
            "[r := [obj work: 3000000] on: Error do: [:e | e class name]. "
            "done signal] fork.\n"
            "(Delay forMilliseconds: 100) wait.\n"
            "Object subclass: #Bugs8nKbA instanceVariableNames: 'b a' "
            "classVariableNames: '' poolDictionaries: '' category: 'Bugs8n'.\n"
            "done wait.\n"
            "^Array with: (#(#CorruptMethod #finished) includes: r) "
            "with: obj b\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", pins);
        status = serve(batch, 4, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL KERNB-2: could not run the server\n");
        } else {
            expect(out, "==> (true 1000 )",
                   "Bugs08 KERNB-2 a super send from a reshaped method "
                   "writes no moved field");
            expect(out, "3 + 4 ==> 7", "Bugs08 KERNB-2 the pool survived");
        }
    }

    /*
     *  KERNB-4 (INTERP-4): `self become:' a smaller object and then the
     *  method's own instance variables, in the same frame.  The cached
     *  bound was the old body's: the reads answered other objects' fields
     *  and the writes killed the image.  Both are refused now.
     */
    if (write_file(pins,
            "| cls r1 r2 |\n"
            "Object subclass: #Bugs7B instanceVariableNames: 'a b c d e f g h' "
            "classVariableNames: '' poolDictionaries: '' category: 'Bugs7'.\n"
            "cls := Smalltalk at: #Bugs7B.\n"
            "cls compile: 'shrinkAndRead self become: (Array new: 1). "
            "^Array with: e with: f with: g with: h'.\n"
            "cls compile: 'shrinkAndWrite self become: (Array new: 1). "
            "e := 42. f := 43. g := 44. h := 45'.\n"
            "r1 := [cls new shrinkAndRead] on: Error do: [:e | e class name].\n"
            "r2 := [cls new shrinkAndWrite. #wrote] on: Error do: [:e | e class name].\n"
            "Smalltalk garbageCollect.\n"
            "^Array with: r1 with: r2\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", pins);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL KERNB-4: could not run the server\n");
        } else {
            expect(out, "==> (CorruptMethod CorruptMethod )",
                   "KERNB-4 self become: a smaller object");
            expect(out, "3 + 4 ==> 7", "KERNB-4 the pool survived the shrink");
        }
    }

    /*  The same with no workers at all, three thousand times over.  */
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -bootstrap "
             "-profile profiles/st2026.profile -eval \"| c keep | "
             "c := Object subclass: #Bugs7F instanceVariableNames: "
             "'a b c d e f g h i j' classVariableNames: '' poolDictionaries: '' "
             "category: 'Bugs7'. c compile: 'poke: v self become: Object new. "
             "j := v. i := v. h := v'. keep := (1 to: 3000) collect: [:k | | o | "
             "o := c new. [o poke: k] on: Error do: [:e | nil]. o]. keep := nil. "
             "Smalltalk garbageCollect. ^#survived\" 2>/dev/null", st2026);
    /*  stdout only: each refused poke says so on stderr, and three
     *  thousand lines would push the answer past what run() keeps.  */
    status = run(command, out, sizeof out);
    expect(out, "survived\n", "KERNB-4 three thousand shrinks with no workers");

    unlink(pins);
    unlink(loops);
}

/*
 *  Bugs07 FILES-1 through RestServer: a COMMIT the database refuses is an
 *  error reply, and the pooled connection goes on to the next request
 *  with no transaction open.  The refusal is SQLite's for a deferred
 *  foreign key still violated at COMMIT.  Before: `('true' 'true' 'true'
 *  0 0 )' -- the client was told the orphan went in, the connection went
 *  back to the pool inside the failed transaction, the next request's
 *  valid row was written into it and lost with it, and was reported as
 *  committed too.  The backend is a fixture of its own, so that the
 *  shared tests/rest-backend is not changed under the tests that count
 *  its services.  Skipped where there is no SQLITE3 driver.
 */
static void
bugs7_lib_files1(void)
{
    static char out[65536];
    const char *backend = fixture("bugs7-files1-backend");
    const char *dbfile  = fixture("bugs7-files1-rest.db");
    const char *probe   = fixture("bugs7-serve-files1.st");
    char        services[1024], service[1100], text[2048], batch[1024];
    int         status;

    snprintf(services, sizeof services, "%s/services", backend);
    snprintf(service, sizeof service, "%s/Bugs7Tx.class.st", services);
    mkdir(backend, 0777);
    mkdir(services, 0777);
    unlink(dbfile);
    if (write_file(service,
            "Class {\n"
            "\t#name : 'Bugs7Tx',\n"
            "\t#superclass : 'RestService',\n"
            "\t#category : 'services'\n"
            "}\n\n"
            "{ #category : 'services' }\n"
            "Bugs7Tx >> reset [\n"
            "\tdb autoCommit: true.\n"
            "\tdb executeImmediate: 'DROP TABLE IF EXISTS ch'.\n"
            "\tdb executeImmediate: 'DROP TABLE IF EXISTS p'.\n"
            "\tdb executeImmediate: 'CREATE TABLE p (id INTEGER PRIMARY KEY)'.\n"
            "\tdb executeImmediate: 'CREATE TABLE ch (id INTEGER PRIMARY KEY, "
            "pid INTEGER REFERENCES p(id) DEFERRABLE INITIALLY DEFERRED)'.\n"
            "\tdb executeImmediate: 'PRAGMA foreign_keys=ON'.\n"
            "\tdb autoCommit: false\n"
            "]\n\n"
            "{ #category : 'services' }\n"
            "Bugs7Tx >> orphan [\n"
            "\tdb executeImmediate: 'INSERT INTO ch VALUES (1, 999)'\n"
            "]\n\n"
            "{ #category : 'services' }\n"
            "Bugs7Tx >> parent [\n"
            "\tdb executeImmediate: 'INSERT INTO p VALUES (6)'\n"
            "]\n") != 0)
        return;
    snprintf(text, sizeof text,
            "| server url call r c |\n"
            "c := [DbConnection open: 'DRIVER=SQLITE3;Database=%s;'] on: Error do: [:e | nil].\n"
            "c isNil ifTrue: [^'no sqlite driver']. c close.\n"
            "server := RestServer new port: 0; bindAddress: '127.0.0.1';\n"
            "  backendDirectory: '%s'; database: 'DRIVER=SQLITE3;Database=%s;';\n"
            "  connectionPoolSize: 1; requireAuthentication: false; name: 'bugs7'; yourself.\n"
            "server start.\n"
            "url := 'http://127.0.0.1:', server port printString, '/rest'.\n"
            "call := [:m | ((HttpClient new post: url\n"
            "  body: '{\"_class\":\"services.Bugs7Tx\",\"_method\":\"', m, '\"}'\n"
            "  contentType: 'application/json') json booleanAt: '_Success') printString].\n"
            "r := OrderedCollection new.\n"
            "r add: (call value: 'reset'); add: (call value: 'orphan'); add: (call value: 'parent').\n"
            "server stop.\n"
            "c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'.\n"
            "r add: ((c fetchAll: 'select count(*) as n from p') first at: 'n');\n"
            "  add: ((c fetchAll: 'select count(*) as n from ch') first at: 'n').\n"
            "c close.\n"
            "^r printString\n", dbfile, backend, dbfile, dbfile);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL FILES-1: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver'"))
        printf("  skipped FILES-1 (Bugs07): no SQLITE3 driver\n");
    else
        expect(out, "==> 'an OrderedCollection(''true'' ''false'' ''true'' 1 0 )'",
               "FILES-1 a refused COMMIT is an error reply, and the next request's is kept");
    unlink(probe);
    unlink(service);
    rmdir(services);
    rmdir(backend);
    unlink(dbfile);
}

/*
 *  Bugs07, the library group.  KERNB-2: the blocks handed to Smalltalk
 *  run after its lock is given back.  An ifAbsent: block that interned a
 *  Symbol held the globals lock while it took the Symbol lock, and a
 *  compile takes them the other way round, so four workers doing the one
 *  while four did the other stopped the image -- `every process is
 *  blocked; nothing can run', three runs in three.  The second half is
 *  at:ifAbsentPut: raced eight ways: every process gets the one value
 *  that was declared, the first, and nobody's raises.  test_image holds
 *  the one-thread checks.
 */
static void
bugs7_lib(void)
{
    static char out[65536];
    const char *probe = fixture("bugs7-serve-kernb2.st");
    char        batch[1024];
    int         status;

    if (write_file(probe,
            "| done n answers lazy same |\n"
            "done := Semaphore new. n := 0. answers := Array new: 8.\n"
            "1 to: 4 do: [:w | [1 to: 2000 do: [:i | Smalltalk at: #Bugs7KbNoSuchGlobal "
            "ifAbsent: [('bugs7kbsym', i printString, 'w', w printString) asSymbol]]. "
            "done signal] fork].\n"
            "1 to: 4 do: [:w | [1 to: 200 do: [:i | Compiler evaluate: '3 + 4']. "
            "done signal] fork].\n"
            "1 to: 8 do: [:i | done wait. n := n + 1].\n"
            "1 to: 8 do: [:w | [answers at: w put: ([Smalltalk at: #Bugs7KbLazy "
            "ifAbsentPut: [Object new]] on: Error do: [:e | e messageText]). "
            "done signal] fork].\n"
            "1 to: 8 do: [:i | done wait].\n"
            "lazy := Smalltalk at: #Bugs7KbLazy. same := true.\n"
            "answers do: [:x | x == lazy ifFalse: [same := false]].\n"
            "Smalltalk removeKey: #Bugs7KbLazy.\n"
            "^'finished ', n printString, ' same: ', same printString\n") != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 8, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-2: could not run the server\n");
    } else {
        expect(out, "==> 'finished 8 same: true'",
               "KERNB-2 interning in an ifAbsent: block beside compiles");
        expect_absent(out, "every process is blocked", "KERNB-2 no deadlock");
    }
    unlink(probe);

    bugs7_lib_files1();
}

/*
 *  Bugs07, the scheduler's stop-and-wake findings: one probe file per
 *  check, evaluated by the batch harness on the number of workers given,
 *  and the answer looked for.  A hang is a failure here like any other:
 *  serve kills the server after SERVE_SECONDS and the answer is missing.
 */
static void
bugs7_probe(const char *name, const char *text, unsigned workers,
            const char *wanted, const char *what)
{
    static char out[65536];
    const char *probe = fixture(name);
    char        batch[1024];
    int         status;

    ++st_test_checks;
    if (write_file(probe, text) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not write the probe\n", what);
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    status = serve(batch, workers, out, sizeof out);
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not run the server\n", what);
    }  else  {
        expect(out, wanted, what);
        expect(out, "3 + 4 ==> 7", what);
    }
    unlink(probe);
}

static void
bugs7_sched(void)
{
    /*
     *  SCHED-1: a stopper stopped part-way.  primDetach: left its target
     *  HELD until the stopper released it in an ensure: entered several
     *  bytecodes later (suspend had none), so a stopper terminated in
     *  between left the target held for good -- resume refused it as
     *  `running', every later terminate of it yielded and asked again for
     *  ever -- or, stopped a little later, let it go without resuming it:
     *  on no list, in nobody's hands, holding its Mutex.  Now the detach
     *  and everything done with its answer run where a stop of the
     *  stopper is put off until they are done, and terminate waits that
     *  out.  One worker: a stopper suspending and resuming its target,
     *  terminated every millisecond; nothing else can be running there,
     *  so a refused resume is a leaked hold.  The old binary leaked one
     *  within two kills.
     */
    bugs7_probe("bugs7-sched1-suspender.st",
        "| w k kills bad msg fin |\n"
        "fin := Semaphore new.\n"
        "[w := [[true] whileTrue: [Processor yield]] forkAt: 4.\n"
        " kills := 0. bad := 0.\n"
        " [kills >= 300 or: [bad > 0]] whileFalse: [\n"
        "\tk := [[true] whileTrue: [w suspend. w resume]] forkAt: 4.\n"
        "\t(Delay forMilliseconds: 1) wait.\n"
        "\tk terminate. kills := kills + 1.\n"
        "\tmsg := [w resume. #ok] on: Error do: [:e | e messageText].\n"
        "\tmsg = 'cannot resume a process that is running' "
        "ifTrue: [bad := bad + 1]].\n"
        " bad = 0 ifTrue: [w terminate].\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^'SCHED-1 held after ', kills printString, ' kills: ', "
        "bad printString\n",
        1, "==> 'SCHED-1 held after 300 kills: 0'",
        "SCHED-1 a terminated suspender leaves no hold");

    /*
     *  The terminating kind, on one worker and on eight: a stopper
     *  forking Mutex users and terminating each, itself terminated every
     *  millisecond.  Afterwards no victim may be held, and none may be
     *  parked by nobody -- alive, on no list, in no hands.  The old binary
     *  left one of the second kind, owning its Mutex, within two kills on
     *  either count.
     */
    {
        static const char *text =
            "| m k kills ws held susp fin |\n"
            "fin := Semaphore new.\n"
            "[kills := 0. held := 0. susp := 0.\n"
            " [kills >= 150 or: [held + susp > 0]] whileFalse: [\n"
            "\tws := Array new: 10000. m := Mutex new.\n"
            "\tk := [ | i | i := 0. [true] whileTrue: [ | w |\n"
            "\t\tw := [[true] whileTrue: [m critical: [Processor yield]]] "
            "forkAt: 4.\n"
            "\t\tws at: (i := i + 1) put: w. Processor yield. "
            "w terminate]] forkAt: 4.\n"
            "\t(Delay forMilliseconds: 1) wait.\n"
            "\tk terminate. kills := kills + 1.\n"
            "\tws do: [:w | | where |\n"
            "\t\t(w notNil and: [w suspendedContext notNil]) ifTrue: [\n"
            "\t\t\twhere := w primDetach: false.\n"
            "\t\t\twhere = 6 ifTrue: [held := held + 1].\n"
            "\t\t\t(where = 0 and: [w suspendedContext notNil]) "
            "ifTrue: [susp := susp + 1].\n"
            "\t\t\twhere ~= 6 ifTrue: [w primRelease: false. "
            "w terminate]]]].\n"
            " fin signal] forkAt: 6.\n"
            "fin wait.\n"
            "^'SCHED-1 stoppers killed ', kills printString, "
            "': victims held ', held printString, ', parked by nobody ', "
            "susp printString\n";

        bugs7_probe("bugs7-sched1-terminator.st", text, 1,
            "==> 'SCHED-1 stoppers killed 150: victims held 0, "
            "parked by nobody 0'",
            "SCHED-1 a terminated terminator, one worker");
        bugs7_probe("bugs7-sched1-terminator.st", text, 8,
            "==> 'SCHED-1 stoppers killed 150: victims held 0, "
            "parked by nobody 0'",
            "SCHED-1 a terminated terminator, eight workers");
    }

    /*
     *  A full held table answers 6, and the stopper yields and asks
     *  again.  It waited in C for a slot instead, holding its worker, so
     *  on one worker the holders could never run to free one and the
     *  image stopped: three hundred never-started processes detached and
     *  not released here fill it, an unrelated terminate must then wait,
     *  and must finish once they are released.
     */
    bugs7_probe("bugs7-sched1-full.st",
        "| ps answers x done before fin |\n"
        "fin := Semaphore new.\n"
        "[ps := (1 to: 300) collect: [:i | [Semaphore new wait] newProcess].\n"
        " answers := ps collect: [:p | p primDetach: true].\n"
        " x := [Semaphore new wait] forkAt: 4.\n"
        " done := false.\n"
        " [x terminate. done := true] forkAt: 5.\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " before := done.\n"
        " ps do: [:p | p primRelease: false].\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^{(answers includes: 6). before. done. x suspendedContext isNil}\n",
        1, "==> (true false true true )",
        "SCHED-1 a full held table makes a stopper wait, not the image");

    /*
     *  And an entry counts what it holds.  Sixty processes held and never
     *  released, dropped, collected: their oops were reused and the new
     *  Process that got one was refused its first resume -- fourteen of
     *  two hundred thousand on the old binary.
     */
    bugs7_probe("bugs7-sched1-reuse.st",
        "| ps bad fin |\n"
        "fin := Semaphore new.\n"
        "[ps := (1 to: 60) collect: [:i | [Semaphore new wait] newProcess].\n"
        " ps do: [:p | p primDetach: true].\n"
        " ps := nil.\n"
        " Smalltalk garbageCollect.\n"
        " bad := 0.\n"
        " 1 to: 200000 do: [:i | | p | p := [nil] newProcess. "
        "p priority: 5.\n"
        "\t[p resume] on: Error do: [:e | bad := bad + 1]].\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^'SCHED-1 new processes refused: ', bad printString\n",
        1, "==> 'SCHED-1 new processes refused: 0'",
        "SCHED-1 a held process is not reclaimed");

    /*
     *  SCHED-3: two resumes of one suspended process at the same instant.
     *  Primitive 87 decided `parked and free' by reads with no lock and
     *  no claim, so two workers could both decide it and both resume it:
     *  queued twice, or -- outranking them, as here -- nominated on two
     *  workers and run by two native threads through one context.  Four
     *  resumers released together at a suspended process: at most one of
     *  the four can find it suspended.  The old binary ran it on two
     *  threads within a few hundred rounds -- its counter turned to nil,
     *  `an index past the shared-temporary vector', and the image stopped
     *  -- so the answer below never came.
     *
     *  Once resumed, the process waits on a gate the round opens only
     *  when all four resumers have answered, and only then suspends
     *  itself again (Bugs07 X-8).  It used to be busy for two
     *  milliseconds instead and then suspend, which made a SECOND resume
     *  in the same round legitimate whenever a resumer was descheduled
     *  for longer than that -- and on a loaded machine one was: `two
     *  resumes accepted: 2', in a run the scheduler had got right.  Now a
     *  second resume accepted in a round is two resumes of one
     *  suspension, which is the fault, whatever the machine is doing.
     *  And the gate found one: a resume racing the victim's own `gate
     *  wait' read it as on no list and in nobody's hands, nominated it
     *  while it waited on the gate, and the transfer's check stopped the
     *  image -- every run, on four cores or more (parked() in
     *  st_sched.c).
     */
    bugs7_probe("bugs7-sched3-resume.st",
        "| p count rs oks go many rounds fin spin gate |\n"
        "fin := Semaphore new. gate := Semaphore new.\n"
        "count := 0. many := 0. rounds := 0.\n"
        "spin := [:ms | | end | end := Time millisecondClockValue + ms. "
        "[Time millisecondClockValue < end] whileTrue: []].\n"
        "p := [[true] whileTrue: [count := count + 1. gate wait. "
        "Processor activeProcess suspend]] forkAt: 5.\n"
        "spin value: 5.\n"
        "gate signal.\n"
        "[1 to: 1500 do: [:i |\n"
        "\tgo := false. oks := Array new: 4.\n"
        "\trs := (1 to: 4) collect: [:k | [[go] whileFalse: []. "
        "oks at: k put: ([p resume. true] on: Error do: "
        "[:e | e return: false])] forkAt: 4].\n"
        "\tspin value: 1.\n"
        "\tgo := true.\n"
        "\t[oks includes: nil] whileTrue: [].\n"
        "\t(oks select: [:ok | ok == true]) size > 1 "
        "ifTrue: [many := many + 1].\n"
        "\t(oks includes: true) ifTrue: [gate signal].\n"
        "\trounds := rounds + 1].\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "p terminate.\n"
        "^'SCHED-3 rounds ', rounds printString, ', two resumes accepted: ', "
        "many printString, ', count ', count class name\n",
        8, "==> 'SCHED-3 rounds 1500, two resumes accepted: 0, "
        "count SmallInteger'",
        "SCHED-3 one resume of a suspended process at a time");

    /*
     *  SCHED-2: only the holder lets go.  Primitive 235 released whatever
     *  it was given, whoever sent it, so a stopper's late second release
     *  took away the hold the next stopper had just taken; that one's
     *  own release then failed and left the victim parked by nobody in
     *  the middle of its critical: section, holding the Mutex.  Here a
     *  second process tries to let go of -- and then to resume -- a
     *  process the first holds: neither may touch the hold, so its own
     *  detach still answers 6, and the holder's release resumes the
     *  process.  The old binary let the second process take the hold
     *  away and then take its own (0), and the holder's release failed.
     */
    bugs7_probe("bugs7-sched2-holder.st",
        "| x b r done fin |\n"
        "fin := Semaphore new.\n"
        "[done := false.\n"
        " x := [done := true] newProcess.\n"
        " r := Array new: 6.\n"
        " r at: 1 put: (x primDetach: false).\n"
        " b := [r at: 2 put: ([x primRelease: false. #released] "
        "on: Error do: [:e | #failed]).\n"
        "\tr at: 3 put: ([x primRelease: true. #resumed] "
        "on: Error do: [:e | #failed]).\n"
        "\tr at: 4 put: (x primDetach: false).\n"
        "\t(r at: 4) = 0 ifTrue: [x primRelease: false]] forkAt: 5.\n"
        " (Delay forMilliseconds: 50) wait.\n"
        " r at: 5 put: ([x primRelease: true. #resumed] "
        "on: Error do: [:e | #failed]).\n"
        " (Delay forMilliseconds: 50) wait.\n"
        " r at: 6 put: done.\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^r\n",
        1, "==> (0 released failed 6 resumed true )",
        "SCHED-2 only the holder lets go");

    /*
     *  And the audit's own case: two processes terminating one that is
     *  running inside a Mutex section, a thousand times on eight workers.
     *  Both terminates return, the victim is gone, and the Mutex is free.
     *  The old binary raised `a primitive has failed' out of one of the
     *  terminates in some 44% of rounds and lost the Mutex in 28%.  (On
     *  two workers this probe proves nothing: the main loop spins on one
     *  and the victim never lets the terminators onto the other.)
     *
     *  The victim has 200 ms to be gone, not the 5 ms the round spins
     *  for: a collection in those 5 ms holds the terminators up past
     *  them, and with the bound set from what survived (Bugs08 OM-4) a
     *  freshly bootstrapped image collects five times in this probe where
     *  it collected twice -- `victim alive: 1' to 3 in three runs of four,
     *  every one of them gone 200 ms later.  A terminate that leaves its
     *  victim running still fails it.
     */
    bugs7_probe("bugs7-sched2-twoterm.st",
        "| p m t1 t2 go fin spin rounds failed alive lost msg1 msg2 |\n"
        "fin := Semaphore new. rounds := 0. failed := 0. alive := 0. "
        "lost := 0.\n"
        "spin := [:ms | | end | end := Time millisecondClockValue + ms. "
        "[Time millisecondClockValue < end] whileTrue: []].\n"
        "[1 to: 1000 do: [:i | | ok end |\n"
        "\tm := Mutex new.\n"
        "\tp := [[true] whileTrue: [m critical: "
        "[1 to: 200 do: [:k | k * k]]]] forkAt: 4.\n"
        "\tspin value: 1.\n"
        "\tgo := false. msg1 := msg2 := nil.\n"
        "\tt1 := [[go] whileFalse: []. msg1 := [p terminate. nil] "
        "on: Error do: [:e | e return: e messageText]] forkAt: 4.\n"
        "\tt2 := [[go] whileFalse: []. msg2 := [p terminate. nil] "
        "on: Error do: [:e | e return: e messageText]] forkAt: 4.\n"
        "\tspin value: 1.\n"
        "\tgo := true.\n"
        "\tspin value: 5.\n"
        "\t(msg1 notNil or: [msg2 notNil]) ifTrue: [failed := failed + 1].\n"
        "\tend := Time millisecondClockValue + 200.\n"
        "\t[p suspendedContext notNil and: "
        "[Time millisecondClockValue < end]] whileTrue: [].\n"
        "\tp suspendedContext notNil ifTrue: [alive := alive + 1].\n"
        "\tok := false. [m critical: [ok := true]] forkAt: 4. "
        "spin value: 5.\n"
        "\tok ifFalse: [lost := lost + 1].\n"
        "\trounds := rounds + 1].\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^'SCHED-2 rounds ', rounds printString, ', a terminate raised: ', "
        "failed printString, ', victim alive: ', alive printString, "
        "', Mutex lost: ', lost printString\n",
        8, "==> 'SCHED-2 rounds 1000, a terminate raised: 0, "
        "victim alive: 0, Mutex lost: 0'",
        "SCHED-2 two terminators of a process inside a Mutex section");
}

/*
 *  Bugs07 FIXES-3: a stop put off to the end of a critical: section waits
 *  a grace for it, and no longer.  SCHED-6/7's deferral let a process
 *  caught RUNNING in any critical: finish the section first, which for a
 *  loop inside a user's `aMutex critical:' was never: terminate returned
 *  at once, the process ran on holding the lock, and a timeout signalled
 *  into it never fired.  Now terminate and signalException: wait for the
 *  section through DeferredStop's grace, and a section still running
 *  then is given up -- the process is unwound from outside, or the
 *  exception delivered where it stands -- while a section entered inside
 *  it, a library's, is still let finish.
 */
static void
bugs7b_sched(void)
{
    /*
     *  The audit's probe, as a check: a loop inside a Mutex's and inside a
     *  Semaphore's critical: is terminated, terminate returns with it
     *  gone, it counts no further, and the lock is free.  The old image:
     *  ((false false true true ) (false false true false )).
     */
    bugs7_probe("bugs7b-fixes3-terminate.st",
        "| m p n t q s r1 r2 free e1 e2 |\n"
        "m := Mutex new. n := 0.\n"
        "p := [m critical: [[true] whileTrue: [n := n + 1]]] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "p terminate. e1 := p suspendedContext isNil.\n"
        "(Delay forMilliseconds: 200) wait. t := n. (Delay forMilliseconds: 200) wait.\n"
        "r1 := {e1. p suspendedContext isNil. n > t. m isHeld}.\n"
        "s := Semaphore forMutualExclusion. n := 0.\n"
        "q := [s critical: [[true] whileTrue: [n := n + 1]]] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "q terminate. e2 := q suspendedContext isNil.\n"
        "(Delay forMilliseconds: 200) wait. t := n. (Delay forMilliseconds: 200) wait.\n"
        "free := false. [s critical: [free := true]] fork. (Delay forMilliseconds: 50) wait.\n"
        "r2 := {e2. q suspendedContext isNil. n > t. free}.\n"
        "^{r1. r2}\n",
        3, "==> ((true true false false ) (true true false true ) )",
        "FIXES-3 a loop inside a critical: section is terminated");

    /*
     *  A timeout signalled into such a loop fires, and the lock is given
     *  back; a Monitor's section is its Mutex's, given up once.  The old
     *  image: ((nil true false ) (false nil )).
     */
    bugs7_probe("bugs7b-fixes3-signal.st",
        "| m p n got mon q r |\n"
        "m := Mutex new. n := 0.\n"
        "p := [[m critical: [[true] whileTrue: [n := n + 1]]] on: Error do: [:e | got := e messageText]] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "p signalException: (Error new messageText: #timeout).\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "r := {got. m isHeld. p suspendedContext isNil}.\n"
        "mon := Monitor new. got := nil.\n"
        "q := [mon critical: [[true] whileTrue: [n := n + 1]]] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "q terminate.\n"
        "[mon critical: [got := #in]] fork. (Delay forMilliseconds: 50) wait.\n"
        "^{r. {q suspendedContext isNil. got}}\n",
        3, "==> ((timeout false true ) (true in ) )",
        "FIXES-3 a timeout reaches a loop inside a critical: section");

    /*
     *  A short section is still let finish, and terminate now returns only
     *  when it has: one worker, the victim stopped inside its section on
     *  the ready list, 20 ms of work left in it.  The old image answered
     *  at once, with the section half done: (1 nil false true ).
     */
    bugs7_probe("bugs7b-fixes3-short.st",
        "| m p x y spin |\n"
        "spin := [:ms | | end | end := Time millisecondClockValue + ms. [Time millisecondClockValue < end] whileTrue: []].\n"
        "m := Mutex new.\n"
        "p := [m critical: [x := 1. Processor yield. spin value: 20. y := 2]] fork.\n"
        "Processor yield.\n"
        "p terminate.\n"
        "^{x. y. p suspendedContext isNil. m isHeld}\n",
        1, "==> (1 2 true false )",
        "FIXES-3 a short section is still let finish");

    /*
     *  And the library's own sections, entered from inside the loop that
     *  is given up, are not torn: a loop under a user's Mutex feeding a
     *  SharedQueue and sleeping on a Delay, killed ten times; each time
     *  the queue still hands over an item, the Mutex is free and the
     *  process gone.  The old image left it running seven times in ten.
     */
    bugs7_probe("bugs7b-fixes3-library.st",
        "| bad m q p fin |\n"
        "bad := 0. fin := Semaphore new.\n"
        "[1 to: 10 do: [:i | | got |\n"
        "\tm := Mutex new. q := SharedQueue new.\n"
        "\tp := [m critical: [[true] whileTrue: [q nextPut: i. q next. (Delay forMilliseconds: 1) wait]]] fork.\n"
        "\t(Delay forMilliseconds: 20) wait.\n"
        "\tp terminate.\n"
        "\tgot := nil.\n"
        "\t[[q isEmpty] whileFalse: [q next]. q nextPut: #probe. got := q next] fork.\n"
        "\t(Delay forMilliseconds: 30) wait.\n"
        "\t(p suspendedContext isNil and: [got == #probe and: [q isEmpty and: [m isHeld not]]])\n"
        "\t\tifFalse: [bad := bad + 1]].\n"
        " fin signal] fork.\n"
        "fin wait.\n"
        "^'FIXES-3 a killed loop that uses a SharedQueue and a Delay, 10 rounds, bad ', bad printString\n",
        3, "==> 'FIXES-3 a killed loop that uses a SharedQueue and a Delay, "
        "10 rounds, bad 0'",
        "FIXES-3 a library section inside a given-up one is not torn");
}

/*
 *  As bugs7_probe, on an image other than the st2026 one: the weak
 *  dictionaries are the pharo-weak profile's.
 */
static void
bugs7c_probe_after(const char *image, const char *prelude, const char *name,
                   const char *text, unsigned workers, const char *wanted,
                   const char *what)
{
    static char out[65536];
    const char *probe = fixture(name);
    char        batch[1024];
    char        command[2048];
    int         status;

    ++st_test_checks;
    if (write_file(probe, text) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not write the probe\n", what);
        return;
    }
    snprintf(batch, sizeof batch,
             "%sCompiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", prelude, probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not write the batch\n", what);
        unlink(probe);
        return;
    }
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers %u"
             " \"$(cat %s)\" 2>&1", st2026, image, workers, BATCH);
    status = run(command, out, sizeof out);
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not run the server\n", what);
    }  else  {
        expect(out, wanted, what);
        expect(out, "3 + 4 ==> 7", what);
    }
    unlink(probe);
}

static void
bugs7c_probe_on(const char *image, const char *name, const char *text,
                unsigned workers, const char *wanted, const char *what)
{
    bugs7c_probe_after(image, "", name, text, workers, wanted, what);
}

/*
 *  As bugs7c_probe_on, for a probe that stands a desktop up under -serve
 *  by giving ScheduledControllers an activeControllerProcess that never
 *  runs (Bugs10 SIDE-97's check and the ones after it).  A -serve is a run
 *  nobody can ever be at, and has no desktop whatever the image holds
 *  (Bugs10 SIDE-117), so InputSensor>>canHaveUser is made to answer yes
 *  first, on a line of the batch of its own: the probes have no literal
 *  to spare for it, two of them using all sixty-three a method has.  It
 *  stays so for the rest of the server's run, which ends with the probe;
 *  the probe's own clean-up, which puts the activeControllerProcess back
 *  to nil, is what takes the desktop away again.
 */
static void
bugs10_on_a_desktop(const char *image, const char *name, const char *text,
                    unsigned workers, const char *wanted, const char *what)
{
    bugs7c_probe_after(image,
                       "InputSensor compile: 'canHaveUser ^true' "
                       "classified: 'probe'\n",
                       name, text, workers, wanted, what);
}

/*
 *  Bugs07, round 3: the scheduler group's findings -- Delay's lock across
 *  a snapshot (SCHED-6), the weak dictionaries' mourning (FIXES-2,
 *  FIXES-4) and pharo-time's timeout (KERNB-5).
 */
static void
bugs7c_sched(void)
{
    static char out[65536];
    char        text[4096];
    char        image[1024];
    char        changes[1024];
    char        command[2048];
    const char *snap = fixture("bugs7c-sched6-snap");
    const char *wimg = fixture("bugs7c-serve-weak.im");
    const char *timg = fixture("bugs7c-serve-time.im");
    int         status;

    /*
     *  SCHED-6: Delay class>>preSnapshot took AccessProtect with a bare
     *  wait, and the ifCurtailed: in snapshotAs:thenQuit: that gave it
     *  back was entered only after the queue walk and the cursor: a
     *  process terminated in between kept the lock, and every Delay in
     *  the image waited for ever.  One worker, so that the snapshotter
     *  is exactly where the probe puts it.  First it is handed the lock
     *  and terminated on its ready list before it runs again: the lock
     *  must come back (excess 1) and a Delay work.  Then it is
     *  terminated while still waiting, with the lock held here: it never
     *  got it and must not give it back (excess 0, then 1 once this
     *  process lets go).  Before: the first terminate kept the lock,
     *  the Delay never returned, and the image stopped with every
     *  process blocked.
     */
    snprintf(text, sizeof text,
        "| ap p r |\n"
        "ap := Delay classPool at: #AccessProtect. ap wait.\n"
        "p := [Smalltalk snapshotAs: '%s'] fork. Processor yield.\n"
        "r := OrderedCollection new. r add: p suspendedContext method == "
        "(Semaphore compiledMethodAt: #waitAndMark:).\n"
        "ap signal. p terminate. r add: (ap instVarAt: 3); add: p suspendedContext isNil.\n"
        "(Delay forMilliseconds: 5) wait.\n"
        "p := [Smalltalk snapshotAs: '%s'] fork. ap wait. Processor yield.\n"
        "p terminate. r add: (ap instVarAt: 3). ap signal. r add: (ap instVarAt: 3).\n"
        "(Delay forMilliseconds: 5) wait. r add: #delayWorked.\n"
        "^r asArray\n", snap, snap);
    bugs7_probe("bugs7c-sched6-terminated.st", text, 1,
        "==> (true 1 true 0 1 delayWorked )",
        "SCHED-6 a snapshot terminated with Delay's lock gives it back");

    /*
     *  And the queue still crosses a snapshot.  The resumption times are
     *  written on the writer's clock now and moved by postSnapshot: in
     *  the run that resumes, by the time the file sat on disk: a process
     *  waiting on a three-second Delay when the image was saved wakes in
     *  the resumed image within those three seconds, and a fresh Delay
     *  there works.  Saved without quitting, so that the run that wrote
     *  the file goes through postSnapshot: as well and still answers.
     *
     *  AccessProtect is given back: free within a second of the Delay's
     *  return, where a lock left held stays taken.  Not read at the
     *  instant the wait returns: a Delay resumed on time leaves wait
     *  without taking the lock, and the timing process that resumed it
     *  is still in its section on the other worker, finishing the pass,
     *  when the idle worker's bell (Bugs08 SCHED-9) has the waiter running
     *  -- a read there was 0 after 1,900 of 2,000 one-millisecond waits,
     *  and 194 to 470 before the bell, each free again within the same
     *  millisecond.  The one read was 0 in one run of two.
     */
    snprintf(text, sizeof text,
        "| s t0 t1 ap |\n"
        "s := Semaphore new.\n"
        "[(Delay forMilliseconds: 3000) wait. s signal] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: false) ifTrue: [^'saved'].\n"
        "t0 := Time millisecondClockValue. s wait.\n"
        "(Delay forMilliseconds: 20) wait.\n"
        "t1 := Time millisecondClockValue.\n"
        "ap := Delay classPool at: #AccessProtect.\n"
        "[(ap instVarAt: 3) = 1 or: [Time millisecondClockValue - t1 > 1000]]\n"
        "    whileFalse: [Processor yield].\n"
        "^{'resumed'. t1 - t0 < 3200. ap instVarAt: 3}\n", snap);
    snprintf(image, sizeof image, "%s.im", snap);
    snprintf(changes, sizeof changes, "%s.changes", snap);
    unlink(image);
    bugs7_probe("bugs7c-sched6-save.st", text, 2, "==> 'saved'",
                "SCHED-6 an image saved with a Delay pending");
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 2>&1", st2026, image);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL SCHED-6: could not run the saved image\n");
    } else
        expect(out, "==> ('resumed' true 1 )",
               "SCHED-6 a pending Delay wakes in the resumed image");
    unlink(image);
    unlink(changes);
    snprintf(changes, sizeof changes, "%s.im.changes", snap);
    unlink(changes);

    /*
     *  The weak dictionaries are the pharo-weak profile's, so that image
     *  is built here for the checks that follow.
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-weak.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, wimg);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL FIXES-4: cannot build the weak image (exit %d)\n",
               status);
        return;
    }

    /*
     *  FIXES-4: the Finalizer removed a mourned entry from the live table
     *  -- a nil, then the rest of the cluster swapped back one entry at a
     *  time -- and an owner probing on another worker for a key further
     *  down the cluster stopped at the nil and answered absent, although
     *  the key was held the whole time.  The audit's probe: every key
     *  hashes alike, so all five hundred are one cluster; four hundred
     *  die each round, and a reader asks for the hundred that live until
     *  the size says the dead are mourned.  Before: misses in the
     *  thousands (20683 of 88600), never 0.  And the same with a
     *  WeakIdentityKeyDictionary, whose keys are made to fall in the
     *  first 64 slots of a table that does not grow: it had no lock at
     *  all, and missed 12880 of 58900.
     */
    bugs7c_probe_on(wimg, "bugs7c-fixes4-read.st",
        "| cls d keep fin misses reads |\n"
        "cls := Object subclass: #Bugs7cHKey instanceVariableNames: '' "
        "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'hash ^1'.\n"
        "misses := 0. reads := 0.\n"
        "d := WeakKeyDictionary new.\n"
        "keep := (1 to: 100) collect: [:i | cls new].\n"
        "1 to: 20 do: [:r |\n"
        "\t1 to: 400 do: [:j | d at: cls new put: 2].\n"
        "\tkeep do: [:k | d at: k put: 1].\n"
        "\tfin := Semaphore new.\n"
        "\t[[d size > 100] whileTrue: [\n"
        "\t\tkeep do: [:k | reads := reads + 1. (d includesKey: k) "
        "ifFalse: [misses := misses + 1]]].\n"
        "\t fin signal] fork.\n"
        "\tSmalltalk garbageCollect.\n"
        "\tfin wait].\n"
        "^'FIXES-4 misses: ', misses printString, ' size: ', "
        "d size printString\n",
        4, "==> 'FIXES-4 misses: 0 size: 100'",
        "FIXES-4 a live key is never absent while a neighbour is mourned");
    bugs7c_probe_on(wimg, "bugs7c-fixes4-identity.st",
        "| d cap keep fin misses mk |\n"
        "misses := 0.\n"
        "d := WeakIdentityKeyDictionary new: 3000. cap := d capacity.\n"
        "mk := [ | o | [o := Object new. o identityHash \\\\ cap < 64] "
        "whileFalse. o].\n"
        "keep := (1 to: 100) collect: [:i | mk value].\n"
        "1 to: 10 do: [:r |\n"
        "\t1 to: 300 do: [:j | d at: mk value put: 2].\n"
        "\tkeep do: [:k | d at: k put: 1].\n"
        "\tfin := Semaphore new.\n"
        "\t[[d size > 100] whileTrue: [\n"
        "\t\tkeep do: [:k | (d at: k ifAbsent: [nil]) isNil "
        "ifTrue: [misses := misses + 1]]].\n"
        "\t fin signal] fork.\n"
        "\tSmalltalk garbageCollect.\n"
        "\tfin wait].\n"
        "^'FIXES-4 identity misses: ', misses printString, ' size: ', "
        "d size printString, ' same table size: ', "
        "(d capacity = cap) printString\n",
        4, "==> 'FIXES-4 identity misses: 0 size: 100 same table size: true'",
        "FIXES-4 the same for a WeakIdentityKeyDictionary");

    /*
     *  FIXES-2: each mourn took its entry out under the lock every weak
     *  dictionary's writers share, walking the rest of its cluster with
     *  Pharo's fixCollisionsFrom:, which probes every entry again from
     *  its home.  Thirty thousand dead keys in a table near its growth
     *  threshold made clusters thousands long; every removal cost
     *  seconds, and the owner's next at:put: -- the one that would have
     *  grown the table -- waited on the lock for all of them.  The
     *  audit's program: three hundred rounds of three hundred keys that
     *  die, with three thousand that live read back after each.  Before:
     *  five seconds on one worker, and on eight a stall the server's
     *  time limit kills.  Now a mourn marks its entry and each drain
     *  rebuilds the table once.
     */
    bugs7c_probe_on(wimg, "bugs7c-fixes2-perf.st",
        "| d keep fin |\n"
        "d := WeakKeyDictionary new.\n"
        "keep := (1 to: 3000) collect: [:i | Object new].\n"
        "keep do: [:k | d at: k put: 1].\n"
        "fin := Semaphore new.\n"
        "[1 to: 300 do: [:round |\n"
        "\t1 to: 300 do: [:j | d at: Object new put: 2].\n"
        "\tkeep do: [:k | d includesKey: k]]. fin signal] fork.\n"
        "fin wait.\n"
        "^'FIXES-2 finished, all kept: ', "
        "(keep allSatisfy: [:k | (d at: k ifAbsent: [0]) = 1]) printString\n",
        8, "==> 'FIXES-2 finished, all kept: true'",
        "FIXES-2 an owner's writes do not wait out the mourning");

    /*
     *  Bugs10 SIDE-97: WeakKeyDictionary>>at:put: probes the table under
     *  the lock every weak dictionary's writers and the Finalizer share,
     *  and the probe sends the keys' hash and =.  A key whose hash or =
     *  failed, or halted, stopped its process in a notifier inside that
     *  lock, and a stopped process runs no ensure:, so every other weak
     *  dictionary's at:put: waited for as long as the notifier was open,
     *  and so did the Finalizer, whose removal of a dead key takes the
     *  same lock: nothing was mourned anywhere.  Every library lock is
     *  given back now before the notifier is built (LibraryLocks class>>
     *  releaseHeldBeforeWaiting).  A notifier opens only on a desktop, so
     *  ScheduledControllers is given an activeControllerProcess that never
     *  runs, as test_image's GUI-15 and SIDE-92 checks do; and since
     *  nobody can be at a -serve, which has no desktop whatever the image
     *  holds (Bugs10 SIDE-117), InputSensor>>canHaveUser is made to answer
     *  yes before the probe runs (bugs10_on_a_desktop).  For each way
     *  of failing: whether the stopped writer holds the lock, whether
     *  another process's at:put: got through, and whether a key dead
     *  meanwhile was mourned.  Before: `hash true false false eq true
     *  false false halt true false false'.
     */
    bugs10_on_a_desktop(wimg, "bugs10-side97.st",
        "| i mon own cls d d2 k writer done p r |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "mon := LibraryLocks classPool at: #Mourning.\n"
        "own := Monitor allInstVarNames indexOf: 'owner'.\n"
        "cls := Object subclass: #Bugs10Side97Key instanceVariableNames: 'how' "
        "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'how: h how := h' classified: 'x'.\n"
        "cls compile: 'hash how == #hash ifTrue: [^nil bugs10Side97]. ^1' "
        "classified: 'x'.\n"
        "cls compile: '= x how == #eq ifTrue: [^nil bugs10Side97]. "
        "how == #halt ifTrue: [self halt]. ^self == x' classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " #(#hash #eq #halt) do: [:how |\n"
        "\td := WeakKeyDictionary new.\n"
        "\tk := cls new how: (how == #hash ifTrue: [#none] ifFalse: [how]).\n"
        "\td at: k put: 1.\n"
        "\td2 := WeakKeyDictionary new.\n"
        "\td2 at: Object new put: 1.\n"
        "\twriter := [d at: (cls new how: (how == #hash ifTrue: [how] "
        "ifFalse: [#none])) put: 2] fork.\n"
        "\t(Delay forMilliseconds: 200) wait.\n"
        "\tdone := false.\n"
        "\tp := [WeakKeyDictionary new at: 3 put: 4. done := true] fork.\n"
        "\tSmalltalk garbageCollect.\n"
        "\t(Delay forMilliseconds: 300) wait.\n"
        "\tr nextPutAll: how; space; print: (mon instVarAt: own) == writer; "
        "space; print: done; space; print: d2 isEmpty; space.\n"
        "\tp terminate. writer terminate.\n"
        "\t(Delay forMilliseconds: 50) wait]]\n"
        "\tensure: [(ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController])\n"
        "\t\t\tdo: [:c | ScheduledControllers unschedule: c].\n"
        "\t\tScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem].\n"
        "^r contents\n",
        4, "==> 'hash false true true eq false true true halt false true true '",
        "Bugs10 SIDE-97 a key failing in a weak dictionary's at:put: does"
        " not hold the other writers or the Finalizer");

    /*
     *  Bugs10 SIDE-102: the rebuild at the end of a drain sends the live
     *  keys' hash on the finalization process, and on the desktop a halt
     *  there opened a notifier on that process and stopped it: nothing
     *  was mourned while the notifier was open, and closing it terminated
     *  the process, after which nothing was mourned for the rest of the
     *  run.  A finalization process about to stop hands its work to a
     *  new one now (Finalizer class>>handOverBeforeWaiting), and one that
     *  ends while it is still the one is replaced (workerEnded:).  A
     *  desktop as for SIDE-97.  Proceeded, then closed: for each, how
     *  many notifiers opened, whether a key that died while it was open
     *  was mourned, whether one that died after it was let go was, the
     *  dictionary's size after (a close abandons its rebuild, which waits
     *  for the next death in it), whether the stopped process has ended,
     *  whether another is the finalization process, and how many
     *  processes at its priority are alive.  Then the finalization
     *  process terminated from outside.  Before: `proceed 1 false true 1
     *  false false 1 close 1 false false 2 true false 0 terminated false
     *  false 0'.
     */
    bugs10_on_a_desktop(wimg, "bugs10-side102.st",
        "| i cls d k fin r notes mk dead alive |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "cls := Object subclass: #Bugs10Side102Key instanceVariableNames: "
        "'how' classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'how: h how := h' classified: 'x'.\n"
        "cls compile: 'hash how == #halt ifTrue: [self halt]. ^1' "
        "classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "mk := [ | w | w := WeakKeyDictionary new. w at: Object new put: 1. "
        "w].\n"
        "dead := [:w | Smalltalk garbageCollect. "
        "(Delay forMilliseconds: 300) wait. w isEmpty].\n"
        "alive := [(Process allInstances select: [:p | p suspendedContext "
        "notNil and: [p priority = Processor userInterruptPriority]]) size].\n"
        "[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " #(#proceed #close) do: [:how |\n"
        "\tfin := Finalizer process.\n"
        "\td := WeakKeyDictionary new.\n"
        "\tk := cls new how: #none.\n"
        "\td at: k put: 1.\n"
        "\td at: Object new put: 2.\n"
        "\tk how: #halt.\n"
        "\tSmalltalk garbageCollect.\n"
        "\t(Delay forMilliseconds: 300) wait.\n"
        "\tnotes := ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController].\n"
        "\tr nextPutAll: how; space; print: notes size; space; "
        "print: (dead value: mk value); space.\n"
        "\tk how: #none.\n"
        "\thow == #close\n"
        "\t\tifTrue: [notes do: [:c | c model release. "
        "ScheduledControllers unschedule: c]]\n"
        "\t\tifFalse: [notes do: [:c | ScheduledControllers unschedule: c]. "
        "[fin resume] on: Error do: [:e | nil]].\n"
        "\t(Delay forMilliseconds: 300) wait.\n"
        "\tr print: (dead value: mk value); space; print: d size; space;\n"
        "\t\tprint: fin suspendedContext isNil; space; "
        "print: Finalizer process ~~ fin; space;\n"
        "\t\tprint: alive value; space].\n"
        " fin := Finalizer process.\n"
        " fin terminate.\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " r nextPutAll: 'terminated '; print: (dead value: mk value); space; "
        "print: Finalizer process ~~ fin; space; print: alive value]\n"
        "\tensure: [(ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController])\n"
        "\t\t\tdo: [:c | ScheduledControllers unschedule: c].\n"
        "\t\tScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem].\n"
        "^r contents\n",
        4, "==> 'proceed 1 true true 1 true true 1 close 1 true true 2 true"
        " true 1 terminated true true 1'",
        "Bugs10 SIDE-102 a halt on the finalization process, closed or"
        " proceeded, does not end finalization");

    /*
     *  Bugs10 SIDE-103: the rebuild at the end of a drain asks every live
     *  key for its hash, and the first that raised ended it with the
     *  table as it was: the entries the drain had marked stayed, each
     *  holding its dead key strongly and counted in size, and every later
     *  death in the dictionary marked one more and failed on the same
     *  key.  A key whose hash fails is kept in the slot it held now, and
     *  the dead entries go.  A table that does not grow, a key whose hash
     *  raises, five keys that die, then three more, then one held weakly
     *  here as well, and the key mended.  Before: `first 6 second 9 third
     *  10 false k 0 healed 1 0'.
     */
    bugs7c_probe_on(wimg, "bugs10-side103.st",
        "| cls d k r w |\n"
        "cls := Object subclass: #Bugs10Side103Key instanceVariableNames: "
        "'how' classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'how: h how := h' classified: 'x'.\n"
        "cls compile: 'hash how == #error ifTrue: [^nil bugs10Side103]. ^1' "
        "classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "[d := WeakKeyDictionary new: 64.\n"
        " k := cls new how: #none.\n"
        " d at: k put: 0.\n"
        " 1 to: 5 do: [:j | d at: Object new put: j].\n"
        " k how: #error.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r nextPutAll: 'first '; print: d size; space.\n"
        " 1 to: 3 do: [:j | d at: Object new put: j].\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r nextPutAll: 'second '; print: d size; space.\n"
        " w := WeakArray new: 1.\n"
        " d at: (w at: 1 put: Object new) put: #x.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r nextPutAll: 'third '; print: d size; space; "
        "print: (w at: 1) isNil; space.\n"
        " k how: #none.\n"
        " r nextPutAll: 'k '; print: (d at: k ifAbsent: [#absent]); space.\n"
        " d at: Object new put: 9.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r nextPutAll: 'healed '; print: d size; space; "
        "print: (d at: k ifAbsent: [#absent])]\n"
        "\tensure: [cls removeFromSystem].\n"
        "^r contents\n",
        4, "==> 'first 1 second 1 third 1 true k 0 healed 1 0'",
        "Bugs10 SIDE-103 a key whose hash fails does not keep a weak"
        " dictionary's dead entries");

    /*
     *  And the rebuild asks for the hashes before it takes the lock every
     *  weak dictionary shares (Bugs10 SIDE-103, for SIDE-102's halt).  A
     *  halt in a hash stopped the finalization process inside the lock,
     *  which its notifier gives back (SIDE-97), and a proceed finished
     *  the rebuild without it, over a table the owner had written
     *  meanwhile: a key put while the notifier was open, in a slot the
     *  rebuild had passed, was thrown away with the old table.  The
     *  notifier's count, the size after the proceed, and the two keys'
     *  values.  Before (with SIDE-102's hand-over): `1 1 lost 1'.
     */
    bugs10_on_a_desktop(wimg, "bugs10-side103-proceed.st",
        "| i cls d k z fin r notes |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "cls := Object subclass: #Bugs10Side103Key instanceVariableNames: "
        "'how' classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'how: h how := h' classified: 'x'.\n"
        "cls compile: 'hash how == #halt ifTrue: [self halt]. "
        "how == #zero ifTrue: [^0]. ^1' classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " fin := Finalizer process.\n"
        " d := WeakKeyDictionary new: 64.\n"
        " k := cls new how: #none.\n"
        " d at: k put: 1.\n"
        " d at: Object new put: 2.\n"
        " k how: #halt.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " notes := ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController].\n"
        " r print: notes size; space.\n"
        " z := cls new how: #zero.\n"
        " d at: z put: 3.\n"
        " k how: #none.\n"
        " notes do: [:c | ScheduledControllers unschedule: c].\n"
        " [fin resume] on: Error do: [:e | nil].\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r print: d size; space; print: (d at: z ifAbsent: [#lost]); "
        "space; print: (d at: k ifAbsent: [#lost])]\n"
        "\tensure: [(ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController])\n"
        "\t\t\tdo: [:c | ScheduledControllers unschedule: c].\n"
        "\t\tScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem].\n"
        "^r contents\n",
        4, "==> '1 2 3 1'",
        "Bugs10 SIDE-103 a proceeded rebuild keeps what the owner wrote"
        " while its notifier was open");

    /*
     *  Bugs10 SIDE-104: a #finalize or a #mourn that asked the person
     *  something on the desktop -- confirm:, a menu -- held the
     *  finalization process in the question's loop, and nothing was
     *  finalized anywhere until it was answered: a wait, not a stop, so
     *  SIDE-102's hand-over was never asked for.  Every wait for the
     *  person hands the work on as it begins now (Controller>>startUp,
     *  PopUpMenu's startUps, Sensor waitButton and the rest).  A desktop
     *  as for SIDE-97.  A finalizer asks confirm:, then another object
     *  dies: whether one question is open, whether the second finalizer
     *  was told while it was, whether another process is the
     *  finalization process; the question answered yes, the answer,
     *  whether the asking process has ended, and how many processes at
     *  its priority are alive.  Then the same with a menu, abandoned by
     *  terminating the process that asked.  Before: `confirm 1 false
     *  false true false 1 menu false false none 1'.
     */
    bugs10_on_a_desktop(wimg, "bugs10-side104.st",
        "| i cls fin r answer told q alive reg |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "cls := Object subclass: #Bugs10Side104Finalizer instanceVariableNames: "
        "'action' classVariableNames: '' poolDictionaries: '' "
        "category: 'Probe'.\n"
        "cls compile: 'action: a action := a' classified: 'x'.\n"
        "cls compile: 'finalize action value' classified: 'x'.\n"
        "alive := [(Process allInstances select: [:p | p suspendedContext "
        "notNil and: [p priority = Processor userInterruptPriority]]) size].\n"
        "reg := FinalizationRegistry default.\n"
        "r := WriteStream on: String new.\n"
        "[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " fin := Finalizer process.\n"
        " answer := #none.\n"
        " reg add: Object new finalizer: (cls new action: "
        "[answer := nil confirm: 'go on?']).\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " q := BinaryChoice allInstances reject: [:c | c actionTaken].\n"
        " told := false.\n"
        " reg add: Object new finalizer: (cls new action: [told := true]).\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r nextPutAll: 'confirm '; print: q size; space; print: told; space; "
        "print: Finalizer process ~~ fin; space.\n"
        " q do: [:c | c selectTrue].\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r print: answer; space; print: fin suspendedContext isNil; space; "
        "print: alive value; space.\n"
        " fin := Finalizer process.\n"
        " answer := #none.\n"
        " reg add: Object new finalizer: (cls new action: "
        "[answer := (PopUpMenu labels: 'yes') startUp]).\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " told := false.\n"
        " reg add: Object new finalizer: (cls new action: [told := true]).\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r nextPutAll: 'menu '; print: told; space; "
        "print: Finalizer process ~~ fin; space.\n"
        " fin terminate.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r print: answer; space; print: alive value]\n"
        "\tensure: [(BinaryChoice allInstances reject: [:c | c actionTaken]) "
        "do: [:c | c selectFalse].\n"
        "\t\tScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem].\n"
        "^r contents\n",
        4, "==> 'confirm 1 true true true true 1 menu true true none 1'",
        "Bugs10 SIDE-104 a question asked by a finalizer does not hold"
        " the finalization process");

    /*
     *  Bugs10 SIDE-105: SIDE-103's rebuild asked for the hashes before
     *  it took the lock, and asked again under it for an entry put in
     *  place since: a key the owner put between the two, whose hash
     *  halted there, stopped the finalization process inside the lock,
     *  which its notifier gives back (SIDE-97), and a proceed finished
     *  the rebuild without it -- a key put while the notifier was open,
     *  in a slot the rebuild had passed, was lost.  The lock is taken
     *  only to look now, and the hashes of what changed are asked for
     *  outside it.  A desktop as for SIDE-97; a live key whose hash, the
     *  first time the rebuild asks it, puts a second key, whose hash
     *  halts the next time it is asked.  The notifier's count, the size
     *  after the proceed, and the values of the key put meanwhile, the
     *  first key and the second.  Before: `1 2 lost 1 7'.
     */
    bugs10_on_a_desktop(wimg, "bugs10-side105.st",
        "| i cls d k b z fin r notes |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "cls := Object subclass: #Bugs10Side105Key instanceVariableNames: "
        "'how h other dict' classVariableNames: '' poolDictionaries: '' "
        "category: 'Probe'.\n"
        "cls compile: 'how: x how := x' classified: 'x'.\n"
        "cls compile: 'h: x h := x' classified: 'x'.\n"
        "cls compile: 'put: o in: d other := o. dict := d' classified: 'x'.\n"
        "cls compile: 'hash how == #halt ifTrue: [how := #none. self halt]. "
        "how == #put ifTrue: [how := #none. dict at: other put: 7. "
        "other how: #halt]. ^h' classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " fin := Finalizer process.\n"
        " d := WeakKeyDictionary new: 64.\n"
        " k := (cls new h: 1) how: #none.\n"
        " b := (cls new h: 40) how: #none.\n"
        " d at: k put: 1.\n"
        " d at: ((cls new h: 20) how: #none) put: 2.\n"
        " k put: b in: d; how: #put.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " notes := ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController].\n"
        " r print: notes size; space.\n"
        " z := (cls new h: 0) how: #none.\n"
        " d at: z put: 3.\n"
        " notes do: [:c | ScheduledControllers unschedule: c].\n"
        " [fin resume] on: Error do: [:e | nil].\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r print: d size; space; print: (d at: z ifAbsent: [#lost]); "
        "space; print: (d at: k ifAbsent: [#lost]); space; "
        "print: (d at: b ifAbsent: [#lost])]\n"
        "\tensure: [(ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController])\n"
        "\t\t\tdo: [:c | ScheduledControllers unschedule: c].\n"
        "\t\tScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem].\n"
        "^r contents\n",
        4, "==> '1 3 3 1 7'",
        "Bugs10 SIDE-105 a key put between the rebuild's two looks does"
        " not have its hash asked under the lock");

    /*
     *  And an owner that writes between every look and the next: from
     *  the fourth look on, the rebuild asks under the lock for the homes
     *  of what was written since the last, and then puts its table in
     *  place only if it holds the lock still and the table is as it was
     *  (Bugs10 SIDE-105).  Here each key's hash, the second time it is
     *  asked, puts the next key, in a slot before its own, which the look
     *  has passed, so that four looks find the table changed, and the
     *  last key's halts, under the lock, at the fourth.  The notifier's
     *  count and the size while it is open; the size after the proceed,
     *  and the values of the key put meanwhile, of the first key and of
     *  the four it chained.  Before, the rebuild asked the first chained
     *  key's hash under the lock, and put its table in place without the
     *  key that hash put there, in a slot the walk had passed, so the
     *  chain went no further: `0 2 3 3 1 (8 lost lost lost )'.
     */
    bugs10_on_a_desktop(wimg, "bugs10-side105-looks.st",
        "| i cls d k bs z fin r notes hs |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "cls := Object subclass: #Bugs10Side105Key instanceVariableNames: "
        "'how h calls next dict' classVariableNames: '' poolDictionaries: '' "
        "category: 'Probe'.\n"
        "cls compile: 'h: x how: y h := x. how := y. calls := 0' "
        "classified: 'x'.\n"
        "cls compile: 'next: o in: d next := o. dict := d' classified: 'x'.\n"
        "cls compile: 'quiet how := #none' classified: 'x'.\n"
        "cls compile: 'hash calls := calls + 1. calls = 2 ifTrue: "
        "[how == #chain ifTrue: [dict at: next put: 8]. "
        "how == #halt ifTrue: [self halt]]. ^h' classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "hs := #(29 19 9 4 39 50).\n"
        "[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " fin := Finalizer process.\n"
        " d := WeakKeyDictionary new: 64.\n"
        " bs := (hs copyFrom: 1 to: 3) collect: [:n | cls new h: n how: "
        "#chain].\n"
        " bs := bs copyWith: (cls new h: (hs at: 4) how: #halt).\n"
        " k := cls new h: (hs at: 5) how: #chain.\n"
        " k next: (bs at: 1) in: d.\n"
        " 1 to: 3 do: [:j | (bs at: j) next: (bs at: j + 1) in: d].\n"
        " d at: k put: 1.\n"
        " d at: (cls new h: hs last how: #none) put: 2.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " notes := ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController].\n"
        " r print: notes size; space; print: d size; space.\n"
        " z := cls new h: 0 how: #none.\n"
        " d at: z put: 3.\n"
        " notes do: [:c | ScheduledControllers unschedule: c].\n"
        " [fin resume] on: Error do: [:e | nil].\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " k quiet. bs do: [:b | b quiet].\n"
        " r print: d size; space; print: (d at: z ifAbsent: [#lost]); "
        "space; print: (d at: k ifAbsent: [#lost]); space;\n"
        "\tprint: (bs collect: [:b | d at: b ifAbsent: [#lost]])]\n"
        "\tensure: [(ScheduledControllers scheduledControllers select: "
        "[:c | c isKindOf: NotifierController])\n"
        "\t\t\tdo: [:c | ScheduledControllers unschedule: c].\n"
        "\t\tScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem].\n"
        "^r contents\n",
        4, "==> '1 6 6 3 1 (8 8 8 8 )'",
        "Bugs10 SIDE-105 a rebuild beside an owner that writes between"
        " every look keeps what it wrote");

    /*
     *  Bugs10 SIDE-108: a key whose own hash, from the second time it is
     *  asked, puts a new key of its kind into its dictionary -- the first
     *  asking, at:put:'s, puts nothing -- gave every look of the rebuild
     *  a new key to ask, which put another, and the rebuild looked for
     *  ever, the finalization process held in it and the dictionary
     *  growing a key a look.  From the fourth look on, a table changed
     *  while the rebuild still holds the lock was changed by the hashes
     *  it has just asked, and the rebuild gives up, keeping the dead
     *  entries, marked, for the dictionary's next rebuild.  Here the keys
     *  stop putting after three hundred, so that the tree before ends:
     *  whether fewer were put, how many dead entries the rebuild left,
     *  whether another dictionary's dead key was mourned after it, and,
     *  the keys stopped and one more of the dictionary's keys killed, how
     *  many dead entries are left and how many entries the dictionary has
     *  beyond the live keys.  Before: `false 0 0 0 0', the three hundred
     *  all put by the one rebuild.
     */
    bugs7c_probe_on(wimg, "bugs10-side108.st",
        "| cls d d2 r dead |\n"
        "cls := Object subclass: #Bugs10Side108Key instanceVariableNames: "
        "'h calls dict'\n"
        "\tclassVariableNames: 'Puts Keep' poolDictionaries: '' "
        "category: 'Probe'.\n"
        "cls class compile: 'reset Puts := 0. Keep := OrderedCollection new'"
        " classified: 'x'.\n"
        "cls class compile: 'stop Puts := 300' classified: 'x'.\n"
        "cls class compile: 'puts ^Puts' classified: 'x'.\n"
        "cls class compile: 'keepSize ^Keep size' classified: 'x'.\n"
        "cls class compile: 'keep: o ^Keep add: o' classified: 'x'.\n"
        "cls compile: 'h: x in: aDict h := x. calls := 0. dict := aDict' "
        "classified: 'x'.\n"
        "cls compile: 'hash calls := calls + 1. (calls > 1 and: "
        "[Puts < 300]) ifTrue: [Puts := Puts + 1. dict at: (Keep add: "
        "(self class new h: h + 1000 in: dict)) put: 0]. ^h' "
        "classified: 'x'.\n"
        "r := WriteStream on: String new.\n"
        "dead := [(d instVarAt: (d class allInstVarNames indexOf: "
        "'array'))\n"
        "\tcount: [:a | a notNil and: [a container ~~ d]]].\n"
        "[cls reset.\n"
        " d := WeakKeyDictionary new: 64.\n"
        " d at: (cls keep: (cls new h: 7 in: d)) put: 1.\n"
        " 5 timesRepeat: [d at: Object new put: 2].\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 500) wait.\n"
        " r print: cls puts < 300; space; print: dead value; space.\n"
        " d2 := WeakKeyDictionary new.\n"
        " d2 at: Object new put: 3.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 500) wait.\n"
        " r print: d2 size; space.\n"
        " cls stop.\n"
        " d at: Object new put: 4.\n"
        " Smalltalk garbageCollect.\n"
        " (Delay forMilliseconds: 500) wait.\n"
        " r print: dead value; space; print: d size - cls keepSize]\n"
        "\tensure: [cls removeFromSystem].\n"
        "^r contents\n",
        4, "==> 'true 5 0 0 0'",
        "Bugs10 SIDE-108 a key whose hash writes its own dictionary at"
        " every asking does not keep the rebuild looking");
    unlink(wimg);

    /*
     *  valueWithin:onTimeout: is the pharo-time profile's.
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-time.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, timg);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-5: cannot build the time image (exit %d)\n",
               status);
        return;
    }

    /*
     *  KERNB-5: the watchdog tested the shared theProcess and then read
     *  it again to signal, while the caller's ensure: stored nil into it
     *  on another worker: work that finished as its time ran out had
     *  `nil signalException:' in the watchdog, or a TimedOut raised in
     *  the caller after the call had returned -- in its next critical:,
     *  in an unwind block.  The audit's probe: eight processes, three
     *  hundred two-millisecond waits under two-millisecond timeouts
     *  each, with an outer handler that records a TimedOut arriving
     *  outside the call.  Before: 73-223 of 2400 calls came back, the
     *  rest of each process lost to a late TimedOut.  And timeouts
     *  still time out, nested either way, and the work that ends in
     *  time still answers.
     */
    bugs7c_probe_on(timg, "bugs7c-kernb5-race.st",
        "| done late lock n |\n"
        "done := Semaphore new. late := OrderedCollection new.\n"
        "lock := Mutex new. n := 0.\n"
        "1 to: 8 do: [:w | [[[1 to: 300 do: [:i |\n"
        "\t[[(Delay forMilliseconds: 2) wait] valueWithinMilliseconds: 2 "
        "onTimeout: [nil]] on: Error do: [:e | e return: nil].\n"
        "\tlock critical: [n := n + 1]]]\n"
        "\t\ton: TimedOut do: [:e | lock critical: [late add: "
        "e signalContext sender printString]]]\n"
        "\t\tensure: [done signal]] fork].\n"
        "1 to: 8 do: [:i | done wait].\n"
        "^'KERNB-5 calls that returned: ', n printString, ' of 2400; late: ', "
        "late asArray printString\n",
        8, "==> 'KERNB-5 calls that returned: 2400 of 2400; late: ()'",
        "KERNB-5 a TimedOut never arrives after its valueWithin: returned");
    bugs7c_probe_on(timg, "bugs7c-kernb5-still.st",
        "| r t |\n"
        "r := OrderedCollection new. t := Time millisecondClockValue.\n"
        "r add: ([(Delay forMilliseconds: 500) wait. #done] "
        "valueWithinMilliseconds: 50 onTimeout: [#timedOut]).\n"
        "r add: (Time millisecondClockValue - t) < 300.\n"
        "r add: ([#fast] valueWithinMilliseconds: 500 onTimeout: [#timedOut]).\n"
        "r add: ([[(Delay forMilliseconds: 500) wait. #inner] "
        "valueWithinMilliseconds: 1000 onTimeout: [#innerT]] "
        "valueWithinMilliseconds: 50 onTimeout: [#outerT]).\n"
        "r add: ([[(Delay forMilliseconds: 500) wait. #inner] "
        "valueWithinMilliseconds: 50 onTimeout: [#innerT]] "
        "valueWithinMilliseconds: 1000 onTimeout: [#outerT]).\n"
        "^r asArray\n",
        4, "==> (timedOut true fast outerT innerT )",
        "KERNB-5 a timeout still times out");
    unlink(timg);
}

/*
 *  Bugs07, round 2: the VM group's medium findings that need a server.
 */
static void
bugs7b_vm(void)
{
    static char out[65536];
    const char *oom = fixture("bugs7b-serve-oom.st");
    char        batch[1024];
    char        command[2048];
    int         status;
    size_t      k;
    static const struct {
        const char *element;
        const char *what;
    } runaways[] = {
        { "[:x | x + i]", "INTERP-3 a runaway building closures" },
        { "{i. i}",       "INTERP-3 a runaway building brace Arrays" },
    };

    /*
     *  INTERP-3: a runaway that ran the object table out while building
     *  a closure (bytecode 143) or a brace Array (138) cleared the
     *  interpreter's running flag -- the worker ended, and with it the
     *  pool: the program's `on: Error do:' never ran, and the server
     *  exited with `the image stopped on its own'.  The same runaway
     *  allocating through a send was told.  Both bytecodes raise an
     *  OutOfMemory now, and the pool carries on.  A million entries, as
     *  the OM-5 check.
     */
    for (k = 0; k < sizeof runaways / sizeof runaways[0]; ++k) {
        char    text[1024];

        snprintf(text, sizeof text,
            "| c i r |\n"
            "c := Array new: 2000000. i := 1.\n"
            "r := [[true] whileTrue: [c at: i put: %s. i := i + 1]] "
            "on: Error do: [:e | c := nil. e class name].\n"
            "^Array with: r with: #after\n", runaways[k].element);
        if (write_file(oom, text) != 0)
            continue;
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", oom);
        if (write_file(BATCH, batch) != 0)
            continue;
        snprintf(command, sizeof command,
                 "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                 " %s -serve %s -workers 4 \"$(cat %s)\" 2>&1",
                 st2026, IMAGE, BATCH);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL INTERP-3: could not run the server\n");
            continue;
        }
        expect(out, "==> (OutOfMemory after )", runaways[k].what);
        expect(out, "3 + 4 ==> 7", "INTERP-3 the pool carried on");
    }
    unlink(oom);

    /*
     *  INTERP-3, the doesNotUnderstand: half.  Its argument Array and its
     *  Message were never checked: at the ceiling the one that failed was
     *  oop 0, and the selector or the arguments were stored through it.
     *  A runaway that keeps every Message -- a doesNotUnderstand: that
     *  answers it -- reaches the ceiling at exactly those two allocations,
     *  since the context each one runs in is freed and taken again.  With
     *  no workers, where that is deterministic.
     */
    {
        static const char *const sends[] = { "zork", "zork: i" };

        for (k = 0; k < sizeof sends / sizeof sends[0]; ++k) {
            snprintf(command, sizeof command,
                     "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 "
                     SERVE_SECONDS " %s -bootstrap -profile "
                     "profiles/st2026.profile -eval \"| cls z c i r | "
                     "cls := Object subclass: #Bugs7bEcho instanceVariableNames: '' "
                     "classVariableNames: '' poolDictionaries: '' "
                     "category: 'Bugs7b'. "
                     "cls compile: 'doesNotUnderstand: aMessage ^aMessage'. "
                     "z := cls new. c := Array new: 2000000. i := 1. "
                     "r := [[true] whileTrue: [c at: i put: (z %s). i := i + 1]] "
                     "on: Error do: [:e | c := nil. e class name]. "
                     "^(Array with: r with: i > 1000 with: #after) printString\" "
                     "2>&1", st2026, sends[k]);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status != 0) {
                ++st_test_failures;
                printf("  FAIL INTERP-3 a doesNotUnderstand: at the ceiling "
                       "(%s): exit %d\n", sends[k], status);
            }
            expect(out, "(OutOfMemory true after )",
                   "INTERP-3 a doesNotUnderstand: at the ceiling");
        }
    }
}

/*
 *  Bugs07, round 3: the GUI group's thread-safety findings.  Each is a
 *  piece of 1983 graphics state that every process shares and writes,
 *  and that one green process at a time never caught out; so each check
 *  is eight workers at once, each answering for what it alone did.
 */
static void
bugs7c_gui(void)
{
    /*
     *  GUI-3: every text scanner wrote its selectors into its FONT's
     *  stop-conditions Array, and the scanners disagree about the space
     *  slot -- #space for a composer, nil for a displayer or a hit test.
     *  Four workers compose a paragraph in the image's own style and
     *  compare the line starts with the ones composed alone first; four
     *  display one and find a character in it.  Before: about three
     *  compositions in four broke mid-word, and some twelve hundred
     *  displays died with `space' not understood or `perform: nil'.
     */
    bugs7_probe("bugs7c-gui3-stops.st",
        "| done text ref compose bad errs n |\n"
        "done := Semaphore new. n := 150.\n"
        "bad := Array new: 8 withAll: 0. errs := Array new: 8 withAll: 0.\n"
        "text := 'the quick brown fox jumps over the lazy dog and keeps on "
        "running past the old mill while nobody watches it go by at all' "
        "asText.\n"
        "compose := [Paragraph withText: text style: DefaultTextStyle\n"
        "\tcompositionRectangle: (0@0 extent: 120@1000) "
        "clippingRectangle: (0@0 extent: 120@1000)].\n"
        "ref := [:p | (1 to: p numberOfLines) collect: [:i | "
        "(p lineAt: i) first]] value: compose value.\n"
        "1 to: 8 do: [:w | w odd\n"
        "  ifTrue: [[1 to: n do: [:i | [ | p | p := compose value.\n"
        "\t((1 to: p numberOfLines) collect: [:k | (p lineAt: k) first]) "
        "= ref\n"
        "\t\tifFalse: [bad at: w put: (bad at: w) + 1]]\n"
        "\t\ton: Error do: [:e | errs at: w put: (errs at: w) + 1]]. "
        "done signal] fork]\n"
        "  ifFalse: [[ | p f | f := Form extent: 130@200. "
        "p := compose value.\n"
        "\t1 to: n * 2 do: [:i | [p displayOn: f. "
        "(p characterBlockForIndex: 40) stringIndex = 40\n"
        "\t\t\tifFalse: [bad at: w put: (bad at: w) + 1]]\n"
        "\t\ton: Error do: [:e | errs at: w put: (errs at: w) + 1]]. "
        "done signal] fork]].\n"
        "8 timesRepeat: [done wait].\n"
        "^'GUI-3 wrong ', (bad inject: 0 into: [:a :b | a + b]) "
        "printString,\n"
        "\t', errors ', (errs inject: 0 into: [:a :b | a + b]) "
        "printString\n",
        8, "==> 'GUI-3 wrong 0, errors 0'",
        "GUI-3 text composed and displayed on eight workers at once");

    /*
     *  GUI-4: Form>>valueAt: and valueAt:put: blitted through one 1x1
     *  Form in a class variable, two steps with nothing held between.
     *  Each worker reads a pixel of a form it shares with three others,
     *  black for the odd workers and white for the even, and writes the
     *  same pixel of a form of its own and reads the word back.  Before:
     *  about 25,000 of the 80,000 answers wrong.
     */
    bugs7_probe("bugs7c-gui4-onebit.st",
        "| done bad blk wht n |\n"
        "done := Semaphore new. n := 5000. bad := Array new: 8 withAll: 0.\n"
        "blk := Form extent: 8@8. blk black. wht := Form extent: 8@8. "
        "wht white.\n"
        "1 to: 8 do: [:w | [ | f e own |\n"
        "\tf := w odd ifTrue: [blk] ifFalse: [wht]. "
        "e := w odd ifTrue: [1] ifFalse: [0].\n"
        "\town := Form extent: 8@8.\n"
        "\t1 to: n do: [:i |\n"
        "\t\t(f valueAt: 3@3) = e ifFalse: [bad at: w put: (bad at: w) + 1].\n"
        "\t\town valueAt: 3@3 put: e.\n"
        "\t\t((own bits at: 4) bitAnd: 16r1000) = (e * 16r1000)\n"
        "\t\t\tifFalse: [bad at: w put: (bad at: w) + 1]].\n"
        "\tdone signal] fork].\n"
        "8 timesRepeat: [done wait].\n"
        "^'GUI-4 wrong ', (bad inject: 0 into: [:a :b | a + b]) "
        "printString\n",
        8, "==> 'GUI-4 wrong 0'",
        "GUI-4 pixels read and written on eight workers at once");

    /*
     *  GUI-5: the simulator the Debugger steps with ran a primitive for
     *  real by writing its number into one of five template methods in
     *  Object and sending it -- methods every process shares.  It writes
     *  into a copy of its own now.  Eight workers each simulate a block
     *  whose loop sends +, -, *, //, \\, max: and bitAnd:, and compare
     *  the answer with the block run for real.  With the shared templates
     *  put back the workers ran one another's primitives -- `Simulated
     *  message + not understood', eqv: sent to a SmallInteger -- and the
     *  probe never answered; before the GUI-5 fix nothing could be
     *  simulated at all.
     */
    bugs7_probe("bugs7c-gui5-simulate.st",
        "| done bad errs n blk |\n"
        "done := Semaphore new. n := 30.\n"
        "bad := Array new: 8 withAll: 0. errs := Array new: 8 withAll: 0.\n"
        "blk := [:k | | s | s := 0.\n"
        "\t1 to: 12 do: [:i | s := s + (i * k) - (i // 3) + (k \\\\ 5) "
        "max: (k bitAnd: 7)].\n"
        "\ts].\n"
        "1 to: 8 do: [:w | [1 to: n do: [:i | [ | got |\n"
        "\tgot := ContextPart runSimulated: [blk value: w * 7 + i].\n"
        "\tgot = (blk value: w * 7 + i) "
        "ifFalse: [bad at: w put: (bad at: w) + 1]]\n"
        "\t\ton: Error do: [:e | errs at: w put: (errs at: w) + 1]].\n"
        "\tdone signal] fork].\n"
        "8 timesRepeat: [done wait].\n"
        "^'GUI-5 wrong ', (bad inject: 0 into: [:a :b | a + b]) "
        "printString,\n"
        "\t', errors ', (errs inject: 0 into: [:a :b | a + b]) "
        "printString\n",
        8, "==> 'GUI-5 wrong 0, errors 0'",
        "GUI-5 blocks simulated on eight workers at once");
}

/*  ----------  Bugs07 round 3, NET: a server and a client, by hand  ----------
 *
 *  The checks above talk to the image through the batch harness, which is
 *  a server only in name.  The NET findings of this round are about what a
 *  real RestServer does when a client is in the middle of a request and
 *  the operating system says something -- a SIGTERM, a refused descriptor
 *  -- so these run the production startup (`RestServer serve') as its own
 *  process, speak HTTP to it from here over the loopback, and send the
 *  signal to the st2026 process itself.  Not through tools/timeout.sh:
 *  GNU timeout answers a SIGTERM by arming a SIGKILL for its -k grace,
 *  which would end a server that is doing exactly what it should, which
 *  is taking its time.  The deadlines are kept here instead.
 */

static int64_t
net_now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void
net_sleep_ms(long ms)
{
    struct timespec ts;

    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

/*
 *  Start st2026 with `args' (NULL-terminated, after the binary's own
 *  name), its standard output and error in `log', its environment this
 *  process's plus `env' (NAME=VALUE, or NULL), and the soft and hard
 *  descriptor limits `soft' and `hard' where they are not zero.  The
 *  st2026 process's own id, or -1.
 */
static pid_t
net_spawn(const char *const *args, const char *log, const char *env,
          unsigned long soft, unsigned long hard)
{
    const char *argv[16];
    pid_t       pid;
    int         n;

    argv[0] = st2026;
    for (n = 0; args[n] && n < 14; ++n)
        argv[n + 1] = args[n];
    argv[n + 1] = NULL;
    /*
     *  The last run's log goes now, in this process: emptied by the child
     *  it would still be read here, whole, by a caller that got in first.
     */
    unlink(log);
    pid = fork();
    if (pid != 0)
        return pid;
    {
        int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);

        if (fd < 0)
            _exit(126);
        dup2(fd, 1);
        dup2(fd, 2);
        close(fd);
    }
    if (env)
        putenv((char *) env);
    if (soft || hard) {
        struct rlimit   rl;

        if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
            if (hard)
                rl.rlim_max = (rlim_t) hard;
            if (soft)
                rl.rlim_cur = (rlim_t) soft;
            if (setrlimit(RLIMIT_NOFILE, &rl) != 0)
                _exit(125);
        }
    }
    execv(st2026, (char *const *) argv);
    _exit(127);
}

/*  The log as it stands, into a static buffer.  */
static const char *
net_log(const char *log)
{
    static char text[262144];
    FILE       *f = fopen(log, "r");
    size_t      n = 0;

    text[0] = '\0';
    if (!f)
        return text;
    n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';
    return text;
}

static int
net_count(const char *text, const char *what)
{
    int     n = 0;

    while ((text = strstr(text, what)) != NULL) {
        ++n;
        text += strlen(what);
    }
    return n;
}

/*  Whether `what' appears `times' times in the log within `ms'.  */
static int
net_log_wait(const char *log, const char *what, int times, long ms)
{
    int64_t deadline = net_now_ms() + ms;

    for (;;) {
        if (net_count(net_log(log), what) >= times)
            return 1;
        if (net_now_ms() > deadline)
            return 0;
        net_sleep_ms(20);
    }
}

/*  The port from `listening on port N', or -1.  */
static int
net_log_port(const char *log)
{
    const char *at = strstr(net_log(log), "listening on port ");

    return at ? atoi(at + strlen("listening on port ")) : -1;
}

/*  A connection to 127.0.0.1:port, or -1 with errno.  */
static int
net_connect(int port)
{
    struct sockaddr_in  a;
    int                 fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0)
        return -1;
    memset(&a, 0, sizeof a);
    a.sin_family      = AF_INET;
    a.sin_port        = htons((unsigned short) port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *) &a, sizeof a) != 0) {
        int saved = errno;

        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

/*  A /rest POST of `json', the connection to be closed after it.  */
static int
net_post(int fd, const char *json)
{
    char    request[4096];
    int     n = snprintf(request, sizeof request,
                         "POST /rest HTTP/1.1\r\nHost: x\r\n"
                         "Content-Type: application/json\r\n"
                         "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                         strlen(json), json);
    int     sent = 0;

    while (sent < n) {
        ssize_t k = send(fd, request + sent, (size_t) (n - sent), MSG_NOSIGNAL);

        if (k <= 0)
            return -1;
        sent += (int) k;
    }
    return 0;
}

/*
 *  Everything the peer sends until it closes, or until `ms' have passed;
 *  NUL-terminated.  The byte count, or -1 for a timeout.
 */
static long
net_read_all(int fd, char *out, size_t len, long ms)
{
    int64_t deadline = net_now_ms() + ms;
    size_t  got = 0;

    out[0] = '\0';
    for (;;) {
        struct pollfd   p;
        int64_t         left = deadline - net_now_ms();
        ssize_t         k;

        if (left <= 0)
            return -1;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, (int) left) <= 0)
            continue;
        k = recv(fd, out + got, len - 1 - got, 0);
        if (k <= 0)
            break;
        got += (size_t) k;
        out[got] = '\0';
        if (got >= len - 1)
            break;
    }
    return (long) got;
}

/*
 *  Wait up to `ms' for the process to end; its exit status, or 128 plus
 *  the signal that ended it.  -1 when it was still running and had to be
 *  killed.
 */
static int
net_reap(pid_t pid, long ms)
{
    int64_t deadline = net_now_ms() + ms;
    int     status;

    for (;;) {
        pid_t   r = waitpid(pid, &status, WNOHANG);

        if (r == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status)
                 : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        if (r < 0)
            return -1;
        if (net_now_ms() > deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return -1;
        }
        net_sleep_ms(20);
    }
}

static void
net_check(int ok, const char *what, const char *log)
{
    ++st_test_checks;
    if (!ok) {
        const char *text = log ? net_log(log) : "";
        size_t      n    = strlen(text);

        ++st_test_failures;
        printf("  FAIL %s\n", what);
        if (log)
            printf("       server log ends:\n%s\n", n > 1500 ? text + n - 1500 : text);
    }
}

/*
 *  The RestServer image of this round's NET checks: the production startup,
 *  `RestServer serve', baked in as the demo's is (Makefile, demo.im), with
 *  a back end of one slow service that says on the log when it has begun.
 *  Answers the port the server listens on, -1 when it did not come up.
 */
#define NET_RIMAGE      fixture("bugs7c-net-rest.im")
#define NET_BACKEND     fixture("bugs7c-net-backend")
#define NET_CONFIG      fixture("bugs7c-net.json")
#define NET_LOG         fixture("bugs7c-net.log")

static int
net_build_rest_image(void)
{
    static char out[65536];
    char        command[2048];
    char        path[1024];

    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-startup 'RestServer serve' -o %s 2>&1", st2026, NET_RIMAGE);
    if (run(command, out, sizeof out) != 0) {
        printf("  FAIL cannot build the RestServer image:\n%s\n", out);
        return -1;
    }
    snprintf(path, sizeof path, "%s/services", NET_BACKEND);
    snprintf(command, sizeof command, "mkdir -p %s", path);
    if (system(command) != 0)
        return -1;
    snprintf(path, sizeof path, "%s/services/Slow.class.st", NET_BACKEND);
    if (write_file(path,
            "Class { #name : 'Slow', #superclass : 'RestService', "
            "#category : 'services' }\n\n"
            "{ #category : 'services' }\n"
            "Slow >> wait [\n"
            "\tRestLog info: 'slow: started'.\n"
            "\t(Delay forMilliseconds: (injson integerAt: 'ms')) wait.\n"
            "\toutjson at: 'done' put: true\n]\n") != 0)
        return -1;
    snprintf(command, sizeof command,
             "{\"port\": 0, \"bindAddress\": \"127.0.0.1\", "
             "\"backendDirectory\": \"%s\", \"requireAuthentication\": false}\n",
             NET_BACKEND);
    return write_file(NET_CONFIG, command);
}

static void
net_remove_rest_image(void)
{
    char    command[1024];

    snprintf(command, sizeof command, "rm -rf %s", NET_BACKEND);
    (void) system(command);
}

/*
 *  Start the RestServer image on `config' (NET_CONFIG unless another is
 *  given); its pid, with *port set, or -1.
 */
static pid_t
net_start_rest_on(const char *config, const char *env, unsigned long soft,
                  unsigned long hard, int *port)
{
    const char *args[] = { "-serve", NET_RIMAGE, "-workers", "2", config, NULL };
    pid_t       pid = net_spawn(args, NET_LOG, env, soft, hard);

    *port = -1;
    if (pid < 0)
        return -1;
    if (!net_log_wait(NET_LOG, "info: rest: serving", 1, 60000)) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        return -1;
    }
    *port = net_log_port(NET_LOG);
    return pid;
}

static pid_t
net_start_rest(const char *env, unsigned long nofile, int *port)
{
    return net_start_rest_on(NET_CONFIG, env, nofile, 0, port);
}

/*
 *  A request to the slow service on a connection of its own, answered only
 *  when the service's `slow: started' has appeared `nth' times: the file
 *  descriptor, or -1.
 */
static int
net_slow_request(int port, long ms, int nth)
{
    char    json[256];
    int     fd = net_connect(port);

    if (fd < 0)
        return -1;
    snprintf(json, sizeof json,
             "{\"_class\": \"services.Slow\", \"_method\": \"wait\", \"ms\": %ld}", ms);
    if (net_post(fd, json) != 0
     || !net_log_wait(NET_LOG, "slow: started", nth, 60000)) {
        close(fd);
        return -1;
    }
    return fd;
}

/*
 *  Bugs07 NET-5: SIGTERM to `-serve' cut every request in flight off with
 *  no reply.  The signal stopped every worker at its next bytecode check,
 *  so `RestServer serve' -- stop accepting, let the requests finish, quit
 *  -- never ran past its polling loop.  The first signal is now a request
 *  to an image that asks for one, and these check what that promises: the
 *  request in flight answered, the listener closed meanwhile, the image
 *  quitting by itself with exit code 0; a second signal and the grace
 *  period each still stopping it; and an image that never asks still
 *  stopped at once, as before.
 */
static void
bugs7c_net_stop(void)
{
    static char reply[65536];
    int         port;
    int         fd;
    int         status;
    int         refused;
    int64_t     t0;
    pid_t       pid;

    /*  The request in flight is answered, and only then does the image quit.  */
    pid = net_start_rest(NULL, 0, &port);
    net_check(pid > 0 && port > 0, "NET-5 the RestServer came up", NET_LOG);
    if (pid <= 0 || port <= 0)
        return;
    fd = net_slow_request(port, 10, 1);             /*  loads the class  */
    if (fd >= 0) {
        net_read_all(fd, reply, sizeof reply, 30000);
        close(fd);
    }
    fd = net_slow_request(port, 3000, 2);
    net_check(fd >= 0, "NET-5 the slow request began", NET_LOG);
    kill(pid, SIGTERM);
    t0 = net_now_ms();
    /*  The listener closes within a poll of the signal; the request does not.  */
    refused = 0;
    while (!refused && net_now_ms() - t0 < 2500) {
        int probe = net_connect(port);

        if (probe < 0 && errno == ECONNREFUSED)
            refused = 1;
        else {
            if (probe >= 0)
                close(probe);
            net_sleep_ms(50);
        }
    }
    net_check(refused, "NET-5 the listener is closed while the request finishes",
              NET_LOG);
    if (fd >= 0) {
        net_read_all(fd, reply, sizeof reply, 30000);
        close(fd);
    }
    net_check(fd >= 0 && strstr(reply, "\"done\":true") != NULL
                      && strstr(reply, "HTTP/1.1 200") != NULL,
              "NET-5 the request in flight at the SIGTERM is answered", NET_LOG);
    status = net_reap(pid, 30000);
    net_check(status == 0, "NET-5 the server exits 0 after the request", NET_LOG);
    net_check(strstr(net_log(NET_LOG), "info: stopping as asked") != NULL
           && strstr(net_log(NET_LOG), "st2026: the image quit") != NULL,
              "NET-5 RestServer serve stopped the server and quit", NET_LOG);

    /*  A second signal stops it at once, the request with it.  */
    pid = net_start_rest(NULL, 0, &port);
    if (pid > 0 && port > 0) {
        fd = net_slow_request(port, 20000, 1);
        kill(pid, SIGTERM);
        net_sleep_ms(300);
        t0 = net_now_ms();
        kill(pid, SIGTERM);
        status = net_reap(pid, 10000);
        net_check(status == 0 && net_now_ms() - t0 < 5000,
                  "NET-5 a second SIGTERM stops the server at once", NET_LOG);
        net_check(strstr(net_log(NET_LOG), "st2026: stopped as asked") != NULL,
                  "NET-5 ... and says it was asked", NET_LOG);
        if (fd >= 0)
            close(fd);
    } else
        net_check(0, "NET-5 the RestServer came up again", NET_LOG);

    /*
     *  The grace: two seconds of it, so RestServer gives its request one
     *  and quits without it, saying so -- and not twenty seconds later.
     */
    pid = net_start_rest("ST_STOP_GRACE_SECONDS=2", 0, &port);
    if (pid > 0 && port > 0) {
        fd = net_slow_request(port, 20000, 1);
        t0 = net_now_ms();
        kill(pid, SIGTERM);
        status = net_reap(pid, 15000);
        net_check(status == 0 && net_now_ms() - t0 < 8000,
                  "NET-5 a request longer than the grace does not keep the "
                  "server up", NET_LOG);
        net_check(strstr(net_log(NET_LOG), "1 request(s) still in flight") != NULL,
                  "NET-5 ... and RestServer says what it left", NET_LOG);
        if (fd >= 0)
            close(fd);
    } else
        net_check(0, "NET-5 the RestServer came up a third time", NET_LOG);

    /*
     *  An image that asked and then never quits is stopped when the grace
     *  runs out; one that never asked is stopped at once.  The batch
     *  harness is both, according to whether its batch asks.
     */
    {
        const char *log = fixture("bugs7c-net-batch.log");
        const char *asks[] = { "-serve", IMAGE, "-workers", "2",
                               "Socket stopRequested\n(Delay forSeconds: 600) wait\n",
                               NULL };
        const char *deaf[] = { "-serve", IMAGE, "-workers", "2",
                               "'up'\n(Delay forSeconds: 600) wait\n", NULL };

        pid = net_spawn(asks, log, "ST_STOP_GRACE_SECONDS=1", 0, 0);
        if (pid > 0 && net_log_wait(log, "==> false", 1, 60000)) {
            t0 = net_now_ms();
            kill(pid, SIGTERM);
            status = net_reap(pid, 15000);
            net_check(status == 0 && net_now_ms() - t0 >= 900
                                  && net_now_ms() - t0 < 8000,
                      "NET-5 an image that asks and never quits is stopped "
                      "after the grace", log);
            net_check(strstr(net_log(log), "did not stop within 1 s") != NULL,
                      "NET-5 ... and the VM says so", log);
        } else {
            net_check(0, "NET-5 the asking batch ran", log);
            if (pid > 0)
                net_reap(pid, 0);
        }

        pid = net_spawn(deaf, log, NULL, 0, 0);
        if (pid > 0 && net_log_wait(log, "==> 'up'", 1, 60000)) {
            t0 = net_now_ms();
            kill(pid, SIGTERM);
            status = net_reap(pid, 15000);
            net_check(status == 0 && net_now_ms() - t0 < 3000,
                      "NET-5 an image that never asks is stopped at once", log);
        } else {
            net_check(0, "NET-5 the deaf batch ran", log);
            if (pid > 0)
                net_reap(pid, 0);
        }
        unlink(log);
    }
}


/*
 *  A /rest POST on a kept-alive connection, and its whole response: the
 *  head, then as many bytes as Content-Length says.  The byte count, or -1.
 */
static long
net_request_keep(int fd, const char *json, char *out, size_t len, long ms)
{
    char        request[4096];
    int         n = snprintf(request, sizeof request,
                             "POST /rest HTTP/1.1\r\nHost: x\r\n"
                             "Content-Type: application/json\r\n"
                             "Content-Length: %zu\r\n\r\n%s", strlen(json), json);
    int64_t     deadline = net_now_ms() + ms;
    size_t      got = 0;

    if (send(fd, request, (size_t) n, MSG_NOSIGNAL) != n)
        return -1;
    out[0] = '\0';
    for (;;) {
        const char     *end = strstr(out, "\r\n\r\n");
        const char     *cl  = strstr(out, "Content-Length: ");
        struct pollfd   p;
        int64_t         left = deadline - net_now_ms();
        ssize_t         k;

        if (end && cl && cl < end
         && got >= (size_t) (end + 4 - out) + (size_t) atol(cl + 16))
            return (long) got;
        if (left <= 0 || got >= len - 1)
            return -1;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, (int) left) <= 0)
            continue;
        k = recv(fd, out + got, len - 1 - got, 0);
        if (k <= 0)
            return -1;
        got += (size_t) k;
        out[got] = '\0';
    }
}

/*
 *  `n' connections that each send one byte of a request and then nothing,
 *  so that the server holds each one for its whole request deadline; the
 *  count made.
 */
static int
net_open_idle(int port, int *fds, int n)
{
    int     i;

    for (i = 0; i < n; ++i) {
        fds[i] = net_connect(port);
        if (fds[i] < 0)
            break;
        (void) send(fds[i], "G", 1, MSG_NOSIGNAL);
    }
    return i;
}

static void
net_close_all(int *fds, int n)
{
    int     i;

    for (i = 0; i < n; ++i)
        if (fds[i] >= 0)
            close(fds[i]);
}

/*  A fresh client's first line, within `ms': "HTTP/1.1 503" or the like.  */
static int
net_fresh_status(int port, char *out, size_t len, long ms)
{
    int     fd = net_connect(port);

    out[0] = '\0';
    if (fd < 0)
        return -1;
    (void) send(fd, "GET / HTTP/1.1\r\nHost: x\r\n\r\n", 27, MSG_NOSIGNAL);
    net_read_all(fd, out, len, ms);
    close(fd);
    return 0;
}

/*
 *  Bugs07 NET-3: under the usual soft descriptor limit -- 1,024 under
 *  systemd and in an Ubuntu shell, 256 on macOS -- idle connections used
 *  every descriptor while there were still fewer than maxConnections of
 *  them.  The documented 503 never came, a fresh client waited in the
 *  backlog with no answer, and a request in flight that needed a
 *  descriptor failed with `Too many open files'.  Here, at 256 soft and
 *  hard so that nothing can be raised: the default maxConnections leaves
 *  room, so the fresh client is told 503 and the request in flight loads
 *  its service file; with maxConnections set past the descriptors, the
 *  spare descriptor still answers 503, twice, and the server serves again
 *  once the connections have gone.  And where the hard limit allows, the
 *  soft one is raised and the default is the full 1,024.
 */
static void
bugs7c_net_descriptors(void)
{
    static char reply[65536];
    static int  idle[300];
    const char *max = fixture("bugs7c-net-max.json");
    char        text[1024];
    int         port;
    int         keep;
    int         n;
    int         status;
    pid_t       pid;
    struct rlimit   own;

    /*  This process holds three hundred client sockets of its own.  */
    if (getrlimit(RLIMIT_NOFILE, &own) == 0 && own.rlim_cur != RLIM_INFINITY
     && own.rlim_cur < 1024) {
        own.rlim_cur = own.rlim_max == RLIM_INFINITY || own.rlim_max >= 1024
                     ? 1024 : own.rlim_max;
        (void) setrlimit(RLIMIT_NOFILE, &own);
    }

    /*  The default maxConnections: the fresh client is told, the work in flight done.  */
    pid = net_start_rest_on(NET_CONFIG, NULL, 256, 256, &port);
    net_check(pid > 0 && port > 0, "NET-3 the RestServer came up at 256 descriptors",
              NET_LOG);
    if (pid > 0 && port > 0) {
        keep = net_connect(port);
        net_request_keep(keep, "{\"_class\": \"\", \"_method\": \"LoginRequired\"}",
                         reply, sizeof reply, 20000);
        net_check(strstr(reply, "\"_Success\":true") != NULL,
                  "NET-3 a kept-alive connection is served", NET_LOG);
        n = net_open_idle(port, idle, 250);
        net_fresh_status(port, reply, sizeof reply, 10000);
        net_check(strncmp(reply, "HTTP/1.1 503", 12) == 0,
                  "NET-3 past the default maxConnections a fresh client is told 503",
                  NET_LOG);
        /*  The service file is first read now, in a descriptor of its own.  */
        net_request_keep(keep, "{\"_class\": \"services.Slow\", \"_method\": \"wait\", "
                         "\"ms\": 10}", reply, sizeof reply, 20000);
        net_check(strstr(reply, "\"done\":true") != NULL,
                  "NET-3 a request in flight still has a descriptor for its work",
                  NET_LOG);
        net_check(strstr(net_log(NET_LOG), "Too many open files") == NULL,
                  "NET-3 no descriptor ran out", NET_LOG);
        net_close_all(idle, n);
        close(keep);
        kill(pid, SIGTERM);
        status = net_reap(pid, 30000);
        net_check(status == 0, "NET-3 the server stops as asked", NET_LOG);
    }

    /*  maxConnections past the descriptors: the spare still says 503, again and again.  */
    snprintf(text, sizeof text,
             "{\"port\": 0, \"bindAddress\": \"127.0.0.1\", \"backendDirectory\": \"%s\", "
             "\"requireAuthentication\": false, \"maxConnections\": 4000}\n", NET_BACKEND);
    if (write_file(max, text) == 0
     && (pid = net_start_rest_on(max, NULL, 256, 256, &port)) > 0 && port > 0) {
        int     round;

        net_check(strstr(net_log(NET_LOG), "maxConnections 4000 is more than the 256") != NULL,
                  "NET-3 a maxConnections past the descriptors is said at start",
                  NET_LOG);
        for (round = 1; round <= 2; ++round) {
            int64_t t0;

            n = net_open_idle(port, idle, 270);
            net_fresh_status(port, reply, sizeof reply, 10000);
            net_check(strncmp(reply, "HTTP/1.1 503", 12) == 0,
                      round == 1 ? "NET-3 out of descriptors a fresh client is told 503"
                                 : "NET-3 ... and told 503 again: the spare came back",
                      NET_LOG);
            net_close_all(idle, n);
            /*  Served again once the connections have gone.  */
            t0 = net_now_ms();
            do {
                int fd = net_connect(port);

                reply[0] = '\0';
                if (fd >= 0) {
                    net_request_keep(fd, "{\"_class\": \"\", \"_method\": \"LoginRequired\"}",
                                     reply, sizeof reply, 3000);
                    close(fd);
                }
                if (strstr(reply, "\"_Success\":true") == NULL)
                    net_sleep_ms(200);
            } while (strstr(reply, "\"_Success\":true") == NULL
                     && net_now_ms() - t0 < 10000);
            net_check(strstr(reply, "\"_Success\":true") != NULL,
                      "NET-3 the server serves again when the connections close",
                      NET_LOG);
        }
        kill(pid, SIGTERM);
        net_reap(pid, 30000);
    } else
        net_check(0, "NET-3 the RestServer came up with maxConnections 4000", NET_LOG);
    unlink(max);

    /*
     *  The limit, as the image sees it: raised from a soft 1,024 to the
     *  socket table and a thousand more where the hard limit allows, with
     *  the full default then; left at a hard 256, with a quarter kept.
     */
    {
        const char *log = fixture("bugs7c-net-limit.log");
        const char *line = "{Socket descriptorLimit. HttpServer new maxConnections}\n";
        const char *args[] = { "-serve", IMAGE, "-workers", "1", line, NULL };
        struct rlimit   rl;
        unsigned long   want = NET_MAX_SOCKETS + 1024;
        char            expected[128];

        if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_max != RLIM_INFINITY
         && rl.rlim_max < (rlim_t) want)
            want = (unsigned long) rl.rlim_max;
        pid = net_spawn(args, log, NULL, 1024, 0);
        status = pid > 0 ? net_reap(pid, 60000) : -1;
        snprintf(expected, sizeof expected, "==> (%lu %lu )", want,
                 want < 1024 ? want : 1024);
        /*  A batch that ends is an image that stopped on its own: exit 1.  */
        net_check(status >= 0 && strstr(net_log(log), expected) != NULL,
                  want > 1024 ? "NET-3 a soft limit of 1,024 is raised"
                              : "NET-3 a soft limit of 1,024 is kept", log);
        pid = net_spawn(args, log, NULL, 256, 256);
        status = pid > 0 ? net_reap(pid, 60000) : -1;
        net_check(status >= 0 && strstr(net_log(log), "==> (256 192 )") != NULL,
                  "NET-3 a hard limit of 256 gives 192 connections", log);
        unlink(log);
    }
}

static void
bugs7c_net(void)
{
    if (net_build_rest_image() != 0) {
        net_check(0, "bugs7c_net: cannot set up the RestServer image", NULL);
        net_remove_rest_image();
        return;
    }
    bugs7c_net_stop();
    bugs7c_net_descriptors();
    net_remove_rest_image();
    unlink(NET_LOG);
}

/*
 *  Bugs07, round 3: the VM group's findings.
 */
static void
bugs7c_vm(void)
{
    static char out[65536];
    const char *oom = fixture("bugs7c-serve-oom.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    /*
     *  INTERP-3b.  A process that handles its OutOfMemory and then
     *  allocates on in the handler has spent its reserve, and when it next
     *  needs a context activate_new_method cleared the interpreter's
     *  running flag -- the worker ended, and with it the pool: the batch
     *  never printed another line and the server exited `the image stopped
     *  on its own'.  Now that process alone is ended and the rest go on.
     *  The batch waits for the runaway's handler without allocating (a
     *  Semaphore, then primitives only: the Delay timing process would
     *  have to allocate while the table is full), then forks a process so
     *  that the worker the runaway ended on has something else to run --
     *  until it did, its registers held the runaway's stack, which an idle
     *  worker now lets go of at once (Bugs07 X-2; bugs7f_om).  The first
     *  line may itself be told OutOfMemory if the runaway is still filling
     *  the table when it runs; the second must answer.
     */
    if (write_file(oom,
            "| t told |\n"
            "told := Semaphore new.\n"
            "[ | a | a := OrderedCollection new.\n"
            "  [[a add: (Array new: 1)] repeat] on: OutOfMemory do: [:e | "
            "told signal. [a add: (Array new: 1)] repeat]] fork.\n"
            "told wait.\n"
            "t := Time millisecondClockValue.\n"
            "[Time millisecondClockValue - t < 4000] whileTrue: [Processor yield].\n"
            "[nil] fork.\n"
            "t := Time millisecondClockValue.\n"
            "[Time millisecondClockValue - t < 1000] whileTrue: [Processor yield].\n"
            "^#waited\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", oom);
        if (write_file(BATCH, batch) == 0) {
            snprintf(command, sizeof command,
                     "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 "
                     SERVE_SECONDS " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
                     st2026, IMAGE, BATCH);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL INTERP-3b: could not run the server\n");
            } else {
                expect(out, "out of memory activating a method; the process "
                       "is ended", "INTERP-3b the runaway alone was ended");
                expect(out, "contentsOfEntireFile ==> ",
                       "INTERP-3b the batch line was answered");
                expect(out, "3 + 4 ==> 7", "INTERP-3b the pool carried on");
            }
        }
        unlink(oom);
    }

    /*
     *  OM-2.  Handled OutOfMemory, one runaway at a time, each followed by
     *  something kept and a collection.  The reserve's holders were bare
     *  oops: the third round's Process was given the second's dead entry,
     *  found "itself" on the list and was refused, and the image stopped.
     *  With the processes kept alive -- no entry reused -- every lift
     *  stayed spent because the kept Array lived above the ceiling, and
     *  the seventeenth round stopped the image.  Six rounds of the first
     *  and twenty of the second, each past where it stopped; a ceiling a
     *  little above what the image needs to start, and a collection sized
     *  for the runaway so growing it leaves no garbage to collect.  A round
     *  still fills the table and collects some twenty times on the way, a
     *  couple of seconds apiece, so the second form outlasts the usual
     *  sixty-second limit on a busy machine: ten times that here.
     */
    {
        static const struct {
            int         rounds;
            const char *temps;
            const char *keep;
            const char *what;
        } forms[] = {
            { 6, "", "", "OM-2 sequential handled runaways" },
            { 20, " procs p", "p := ",
              "OM-2 sequential handled runaways, processes kept" },
        };
        size_t  k;

        for (k = 0; k < sizeof forms / sizeof forms[0]; ++k) {
            char    text[2048];
            char    want[64];

            snprintf(text, sizeof text,
                "| rs fin keep%s |\n"
                "rs := OrderedCollection new. keep := OrderedCollection new.\n"
                "%s\n"
                "1 to: %d do: [:round |\n"
                "    fin := Semaphore new.\n"
                "    %s[ | a r | r := [a := OrderedCollection new: 1000000. "
                "[a add: (Array new: 1)] repeat] on: OutOfMemory do: "
                "[:e | e return: #caught].\n"
                "      a := nil. rs add: r. fin signal] fork.\n"
                "    %s\n"
                "    fin wait.\n"
                "    keep add: (Array new: 3).\n"
                "    Smalltalk garbageCollect].\n"
                "^'seq: ', (rs select: [:x | x == #caught]) size printString, "
                "' caught'\n",
                forms[k].temps,
                *forms[k].keep ? "procs := OrderedCollection new." : "",
                forms[k].rounds,
                forms[k].keep,
                *forms[k].keep ? "procs add: p." : "");
            if (write_file(oom, text) != 0)
                continue;
            snprintf(batch, sizeof batch,
                     "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                     "contentsOfEntireFile\n3 + 4\n", oom);
            if (write_file(BATCH, batch) != 0)
                continue;
            snprintf(command, sizeof command,
                     "ST_MAX_OBJECTS=655360 " ST_TEST_TIMEOUT " -k 2 "
                     SERVE_SECONDS "0 %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
                     st2026, IMAGE, BATCH);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL OM-2: could not run the server\n");
                continue;
            }
            snprintf(want, sizeof want, "==> 'seq: %d caught'",
                     forms[k].rounds);
            expect(out, want, forms[k].what);
            expect_absent(out, "out of memory activating",
                          "OM-2 no runaway was refused its reserve");
            expect(out, "3 + 4 ==> 7", "OM-2 the pool carried on");
        }
        unlink(oom);
    }
}

/*
 *  Bugs07 round 3, the object memory's: OM-5, found independently as
 *  COMP-3 -- the bootstrap, -startup, -eval and the image's compile
 *  primitive held fresh objects in C variables across further
 *  allocations, and a collection in any of those windows freed them.
 *  C now says which variables hold objects (ST_hold, interp.h) and the
 *  root walk reads them.
 *
 *  The oracle is ST_GC_AT_CLASS, a collection at every allocation of one
 *  class.  Each class below opened a window the old binary died in on
 *  its first forced collection: MethodDictionary in compile_into (a
 *  class's first class-side method freed and its dictionary mapping #new
 *  to itself), Point in BOOT_install_display (the DisplayScreen freed for
 *  its own origin), Process in install_processor_object (the scheduler
 *  freed for its first process).  The expression then asks after exactly
 *  those objects.  Two of the classes have no fixed oop, so the image is
 *  asked for them first.  Array and String opened more windows still and
 *  now pass the same way, but a collection at every one the initializers
 *  make is six to nine minutes of bootstrap each; the served compile
 *  below takes Array instead.
 */
static void
bugs7c_om(void)
{
    static char out[65536];
    char        command[2048];
    char        md[32] = "";
    char        process[32] = "";
    int         status;
    unsigned    k;
    struct { const char *name; const char *oop; } forced[] = {
        { "MethodDictionary", md },
        { "Point",            "26" },
        { "Process",          process },
    };

    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -bootstrap -profile profiles/st2026.profile -eval "
             "\"^'oops ', (MethodDictionary asOop * 2) printString, ' ', "
             "(Process asOop * 2) printString\" 2>/dev/null", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    {
        const char *at = strstr(out, "oops ");

        if (status != 0 || !at
         || sscanf(at, "oops %31s %31s", md, process) != 2) {
            ++st_test_failures;
            printf("  FAIL OM-5: cannot ask the image for its class oops "
                   "(exit %d):\n%s\n", status, out);
            return;
        }
    }

    for (k = 0; k < sizeof forced / sizeof forced[0]; ++k) {
        char    what[128];

        snprintf(command, sizeof command,
                 "ST_GC_AT_CLASS=%s " ST_TEST_TIMEOUT " -k 2 900"
                 " %s -bootstrap -profile profiles/st2026.profile -eval "
                 "\"^'held ', (3 + 4) printString, ' ', "
                 "(ArrayedCollection class compiledMethodAt: #new) class name, ' ', "
                 "Array new size printString, ' ', "
                 "Display class name, ' ', Display bits size printString, ' ', "
                 "Display offset printString, ' ', Processor class name, ' ', "
                 "Processor activeProcess class name, ' ', "
                 "(Object instVarNames isEmpty and: [Point instVarNames = #('x' 'y')]) "
                 "printString\" 2>&1",
                 forced[k].oop, st2026);
        status = run(command, out, sizeof out);
        snprintf(what, sizeof what,
                 "OM-5/COMP-3 a bootstrap with a collection at every %s",
                 forced[k].name);
        ++st_test_checks;
        if (status != 0) {
            ++st_test_failures;
            printf("  FAIL %s: exit %d\n", what, status);
        }
        expect(out, "held 7 CompiledMethod 0 DisplayScreen 19200 0@0 "
                    "ProcessorScheduler Process true", what);
    }

    /*
     *  The `Object compile:' finding: in a loaded image the new selector's
     *  Symbol was held in C alone while its symbol-table bucket was copied
     *  into an Array one longer, and a collection there freed it.  The old
     *  binary answered a random object for the selector -- `FilePage
     *  class(Behavior)>>superclasses' -- and the send that followed did
     *  not understand itself.  A collection at every Array, one worker.
     */
    if (write_file(BATCH,
                   "(Object compile: 'bugs7cOmBrace ^{3. 4}') == #bugs7cOmBrace\n"
                   "nil bugs7cOmBrace\n"
                   "(Object compile: 'bugs7cOmLits ^#(1 $a 2.5 (3 4))') size\n"
                   "nil bugs7cOmLits\n"
                   "Object removeSelector: #bugs7cOmBrace; removeSelector: #bugs7cOmLits\n"
                   "3 + 4\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-5: cannot write the batch\n");
        return;
    }
    snprintf(command, sizeof command,
             "ST_GC_AT_CLASS=16 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 1 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-5 compile: could not run the server\n");
        return;
    }
    expect(out, "== #bugs7cOmBrace ==> true",
           "OM-5 a compiled selector's Symbol survives a collection");
    expect(out, "nil bugs7cOmBrace ==> (3 4 )",
           "OM-5 the method compiled under a collection at every Array");
    expect(out, "nil bugs7cOmLits ==> (1 $a 2.5 (3 4 ) )",
           "OM-5 a literal-array method compiled under the same");
    expect(out, "3 + 4 ==> 7", "OM-5 the server carried on");
}

/*
 *  Bugs07 round 5, the interpreter's.
 *
 *  INTERP-7: primitive 230, relinquishProcessorForMicroseconds:, slept in
 *  C without parking, so a collection asked for on another worker waited
 *  out the whole sleep -- `Smalltalk garbageCollect' took 5.7 s behind a
 *  six-second relinquish -- and a count of hours hung the image for hours.
 *  The sleeper is now parked like a database call and its count clamped to
 *  a second.  The collection must not wait for the sleeper (it has 800 ms
 *  of its clamped second left, and 500 is the bar); a fifth of a second
 *  must still be a real sleep; ten thousand seconds must come back within
 *  the clamp (unfixed, the probe never answers and serve kills it); and
 *  the primitive answers its receiver, refusing a count that is not a
 *  SmallInteger.
 */
static void
bugs7e_vm(void)
{
    bugs7_probe("bugs7e-relinquish.st",
        "| t0 gc short long answer started |\n"
        "Object compile: 'relinquish: n <primitive: 230> ^#failed' "
        "classified: 'x'.\n"
        "started := Semaphore new.\n"
        "[started signal. nil relinquish: 6000000] fork.\n"
        "started wait.\n"
        "(Delay forMilliseconds: 200) wait.\n"
        "t0 := Time millisecondClockValue.\n"
        "Smalltalk garbageCollect.\n"
        "gc := Time millisecondClockValue - t0.\n"
        "t0 := Time millisecondClockValue.\n"
        "answer := 7 relinquish: 200000.\n"
        "short := Time millisecondClockValue - t0.\n"
        "t0 := Time millisecondClockValue.\n"
        "7 relinquish: 10000000000.\n"
        "long := Time millisecondClockValue - t0.\n"
        "^{gc < 500. short >= 150. answer. long < 3000. "
        "3 relinquish: -5. 3 relinquish: 1.5} printString\n",
        4, "'(true true 7 true 3 failed )'",
        "INTERP-7 a relinquish parks its worker, clamped to a second");
}

/*
 *  Bugs07 round 5, NET-10: RestServer>>stop with a database.  It closed
 *  the listener and then the pool -- `pool := nil' -- under the requests
 *  in flight: a request that had committed sent release: to nil from its
 *  ensure:, and the MessageNotUnderstood that escaped made its reply a
 *  bare `500 internal server error'; its connection was never closed; and
 *  a kept-alive connection's next request ran its service against the
 *  nil pool and answered `Message not understood: acquire'.  Through HTTP,
 *  as the audit drove it, in one -serve run on two workers with SQLite: a
 *  kept-alive connection answered once; a 1.5 s request in flight across
 *  `stop'; the kept-alive connection used again once stop has returned.
 *  Before: `(true false false true '...Message not understood: acquire...'
 *  (0 1500 ) )' -- stop returned at once, the request it cut across was
 *  not answered `done' though its row is there, its connection was still
 *  open, and the next request reached the nil pool.  Now stop waits for
 *  the request (it takes more than a second), the request is answered
 *  `done', its connection is closed when it comes back, and the request
 *  after stop gets no reply and its service never runs (no row 7): the
 *  kept-alive connection it was sent on was idle at the stop, and since
 *  Bugs07 NET-13 stop closes such a connection (before that it was read
 *  and refused with `the server has stopped', its pool being closed).
 *  Whether the send or the read then fails, or the read finds the end,
 *  is the network's timing; none of them is a reply.  Skipped where there
 *  is no SQLITE3 driver.
 */
static void
bugs7e_net_stop(void)
{
    static char out[65536];
    const char *backend = fixture("bugs7e-net10-backend");
    const char *dbfile  = fixture("bugs7e-net10.db");
    const char *probe   = fixture("bugs7e-serve-net10.st");
    char        services[1024], service[1100], text[4096], batch[1024];
    int         status;

    snprintf(services, sizeof services, "%s/services", backend);
    snprintf(service, sizeof service, "%s/Net10.class.st", services);
    mkdir(backend, 0777);
    mkdir(services, 0777);
    unlink(dbfile);
    if (write_file(service,
            "Class { #name : 'Net10', #superclass : 'RestService', "
            "#category : 'services' }\n\n"
            "{ #category : 'services' }\n"
            "Net10 >> wait [\n"
            "\tdb executeImmediate: 'CREATE TABLE IF NOT EXISTS t (ms INTEGER)'.\n"
            "\tdb executeImmediate: 'INSERT INTO t VALUES (', "
            "(injson integerAt: 'ms') printString, ')'.\n"
            "\tSmalltalk at: #Bugs7eNetDb put: db.\n"
            "\t(Delay forMilliseconds: (injson integerAt: 'ms')) wait.\n"
            "\toutjson at: 'done' put: true\n]\n\n"
            "{ #category : 'probe' }\n"
            "Net10 class >> send: aSocket ms: anInteger [\n"
            "\t| body crlf |\n"
            "\tcrlf := String with: (Character value: 13) with: (Character value: 10).\n"
            "\tbody := '{\"_class\":\"services.Net10\",\"_method\":\"wait\",\"ms\":', "
            "anInteger printString, '}'.\n"
            "\taSocket send: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, "
            "'Content-Type: application/json', crlf, 'Content-Length: ', "
            "body size printString, crlf, crlf, body\n]\n\n"
            "{ #category : 'probe' }\n"
            "Net10 class >> read: aSocket [\n"
            "\t| in status line len |\n"
            "\tin := SocketStream on: aSocket. in readTimeout: 10000.\n"
            "\t^[status := in nextLine. len := 0.\n"
            "\t  [(line := in nextLine) isEmpty] whileFalse: [\n"
            "\t\t(line asLowercase startsWith: 'content-length:')\n"
            "\t\t\tifTrue: [len := (line copyFrom: 16 to: line size) trimmed asInteger]].\n"
            "\t  status, ' ', (in next: len)] on: Error do: [:e | 'ERR ', e messageText]\n]\n\n"
            "{ #category : 'probe' }\n"
            "Net10 class >> stop: server database: aString [\n"
            "\t| kept slow r c sem reply t0 |\n"
            "\tr := OrderedCollection new.\n"
            "\tkept := Socket connectTo: '127.0.0.1' port: server port.\n"
            "\tself send: kept ms: 0. r add: ((self read: kept) includesSubstring: '\"done\":true').\n"
            "\tSmalltalk removeKey: #Bugs7eNetDb ifAbsent: [].\n"
            "\tsem := Semaphore new.\n"
            "\tslow := Socket connectTo: '127.0.0.1' port: server port.\n"
            "\t[self send: slow ms: 1500. reply := self read: slow. sem signal] fork.\n"
            "\t[Smalltalk includesKey: #Bugs7eNetDb] whileFalse: [(Delay forMilliseconds: 20) wait].\n"
            "\tt0 := Time millisecondClockValue. server stop.\n"
            "\tr add: Time millisecondClockValue - t0 > 1000.\n"
            "\tsem wait.\n"
            "\tr add: ((reply startsWith: 'HTTP/1.1 200') and: [reply includesSubstring: '\"done\":true']).\n"
            "\tr add: (Smalltalk at: #Bugs7eNetDb) isOpen.\n"
            "\tr add: (([self send: kept ms: 7. self read: kept] on: Error do: [:e | 'ERR'])\n"
            "\t\tbeginsWith: 'HTTP/') not.\n"
            "\tkept close. slow close. Smalltalk removeKey: #Bugs7eNetDb ifAbsent: [].\n"
            "\tc := DbConnection open: aString.\n"
            "\tr add: ((c fetchAll: 'select ms from t order by ms') collect: [:row | row at: 'ms']) asArray.\n"
            "\tc close.\n"
            "\t^r\n]\n") != 0)
        return;
    snprintf(text, sizeof text,
            "| server c |\n"
            "c := [DbConnection open: 'DRIVER=SQLITE3;Database=%s;'] on: Error do: [:e | nil].\n"
            "c isNil ifTrue: [^'no sqlite driver']. c close.\n"
            "server := RestServer new port: 0; bindAddress: '127.0.0.1';\n"
            "  backendDirectory: '%s'; database: 'DRIVER=SQLITE3;Database=%s;';\n"
            "  connectionPoolSize: 2; requireAuthentication: false; name: 'bugs7e'; yourself.\n"
            "server start.\n"
            "^((server loader classFor: 'services.Net10') stop: server\n"
            "  database: 'DRIVER=SQLITE3;Database=%s;') printString\n", dbfile, backend, dbfile, dbfile);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL NET-10: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver'"))
        printf("  skipped NET-10 (Bugs07): no SQLITE3 driver\n");
    else {
        expect(out, "==> 'an OrderedCollection(true true true false true "
                    "(0 1500 ) )'",
               "NET-10 stop lets the request in flight finish, then refuses");
        expect_absent(out, "MessageNotUnderstood", "NET-10 nothing sent to a nil pool");
    }
    unlink(probe);
    unlink(service);
    rmdir(services);
    rmdir(backend);
    unlink(dbfile);
}

/*
 *  Bugs07 round 5, NET: one function per finding, run in order.
 */
static void
bugs7e_net(void)
{
    bugs7e_net_stop();
}

/*
 *  Bugs07 round 5, the file findings that need workers.
 *
 *  FILES-8: the streams chapter's own log -- any number of processes,
 *  each `setToEnd; nextPutAll: line; cr; close' through a stream of its
 *  own -- must come out with every line whole.  A line that crossed a
 *  512-byte page boundary went to the file as two appends, the head when
 *  the page turned and the tail at close, and another worker's line
 *  landed between them.  Eight workers, forty lines each, of 30 to 730
 *  bytes so that most cross a boundary somewhere: the old binary tore
 *  about half of them (227 of 480 in a run of sixty each); one line not
 *  in the set of lines written, or a line missing, fails.
 */
static void
bugs7e_files(void)
{
    const char *log = fixture("bugs7e-files8.log");
    char        text[2048];

    unlink(log);
    /*
     *  The log is made before the workers start, so that what is tested is
     *  the appends and only the appends.  Eight first opens racing to
     *  CREATE it meet a different fault: FileDirectory>>findOrAdd: finds
     *  no file, another process makes it, and PosixFileDirectory>>addNew:
     *  refuses with `already exists' -- that worker dies, its semaphore is
     *  never signalled, and the run ends `every process is blocked' in
     *  one run of ten to twenty-five.  That race is reported beside Bugs07
     *  X-25, not fixed here: it is not what this test is for.
     */
    snprintf(text, sizeof text,
        "| line sem expected lines torn |\n"
        "line := [:w :i | 'w', w printString, ' i', i printString, ' ', "
        "(String new: 20 + (i * 97 \\\\ 700) withAll: (Character value: 96 + w)), "
        "' end'].\n"
        "(FileStream fileNamed: '%s') close.\n"
        "sem := Semaphore new.\n"
        "1 to: 8 do: [:w | Processor forkParallel: [1 to: 40 do: [:i | | f |\n"
        "  f := FileStream fileNamed: '%s'.\n"
        "  f setToEnd; nextPutAll: (line value: w value: i); cr; close].\n"
        "  sem signal]].\n"
        "8 timesRepeat: [sem wait].\n"
        "expected := Set new.\n"
        "1 to: 8 do: [:w | 1 to: 40 do: [:i | expected add: (line value: w value: i)]].\n"
        "lines := (FileStream oldFileNamed: '%s') contentsOfEntireFile "
        "subStrings: (String with: Character cr).\n"
        "torn := lines reject: [:each | expected includes: each].\n"
        "^'lines ', lines size printString, ' torn ', torn size printString\n",
        log, log, log);
    bugs7_probe("bugs7e-files8.st", text, 8, "==> 'lines 320 torn 0'",
                "FILES-8 eight workers' lines across page boundaries arrive whole");
    unlink(log);
}

/*
 *  Bugs07, round 5: the scheduler group's findings.
 *
 *  One server run that must end in the deadlock verdict: the probe leaves
 *  every process blocked on purpose, and the verdict -- and the exit 1
 *  that goes with it -- is the answer.  A run in which something still
 *  claims to be a wait somebody will end never gives it and is killed at
 *  SERVE_SECONDS instead.
 */
static void
bugs7e_verdict_probe(const char *name, const char *text, unsigned workers,
                     const char *marker, const char *what)
{
    static char out[65536];
    const char *probe = fixture(name);
    char        batch[1024];
    char        command[2048];
    int         status;

    ++st_test_checks;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    if (write_file(probe, text) != 0 || write_file(BATCH, batch) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not write the probe\n", what);
        return;
    }
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers %u"
             " \"$(cat %s)\" 2>&1", st2026, IMAGE, workers, BATCH);
    status = run(command, out, sizeof out);
    if (status != 1) {
        ++st_test_failures;
        printf("  FAIL %s on %u worker%s: exit %d, want 1 (the verdict)\n",
               what, workers, workers == 1 ? "" : "s", status);
    }
    expect(out, marker, what);
    expect(out, "every process is blocked", what);
    unlink(probe);
}

static void
bugs7e_sched(void)
{
    /*
     *  SCHED-7: a socket wait that does not come back.  terminate and
     *  signalException: take the waiter off the socket's Semaphore and
     *  unwind it, and the timed wait retired its watchdog and gave its
     *  interest back only on the ordinary path, the untimed one never
     *  gave it back at all.  So the watchdog's Delay kept the timer
     *  armed for the rest of its term, and the socket stayed armed for as
     *  long as it was open -- both of which the scheduler reads as a wait
     *  somebody will end -- and an image whose every process had stopped
     *  never said so.  And a Delay retired early, the watchdog's on every
     *  timed wait that ended in time, left the timer armed for its old
     *  deadline when it was the last in the queue, which held the verdict
     *  off just the same with the queue empty.
     *
     *  Each probe below ends with every process blocked; the verdict must
     *  come at once.  The terms are an hour, longer than any SERVE_SECONDS,
     *  so a run that waits them out is killed and fails.  Before the fix
     *  all five were killed: the first and last by the timer armed for the
     *  hour, the others by the socket left armed.  Waiting for the waiter
     *  to be ON the socket's Semaphore, rather than for a fixed time, makes
     *  sure it is the wait that is cut short and not the setting up.  The
     *  last probe waits for its accept by yielding and not on a Delay of
     *  its own: a Delay queued in front of the watchdog's when that is
     *  retired re-arms the timer for itself and hides the fault.
     */
    static const struct { const char *name, *text, *marker, *what; } probes[] = {
        { "bugs7e-sched7-terminate-timed.st",
          "| srv p |\n"
          "srv := ServerSocket listenOn: 0.\n"
          "p := [srv acceptTimeout: 3600000] fork.\n"
          "[(srv instVarAt: 2) isEmpty] whileTrue: [(Delay forMilliseconds: 5) wait].\n"
          "p terminate. srv close.\n"
          "('SCHED-7 timed ended ', p suspendedContext isNil printString) displayNl.\n"
          "Semaphore new wait.\n"
          "^#unreachable\n",
          "SCHED-7 timed ended true",
          "SCHED-7 a terminated timed wait retires its watchdog" },
        { "bugs7e-sched7-terminate-untimed.st",
          "| srv p |\n"
          "srv := ServerSocket listenOn: 0.\n"
          "p := [srv accept] fork.\n"
          "[(srv instVarAt: 2) isEmpty] whileTrue: [(Delay forMilliseconds: 5) wait].\n"
          "p terminate.\n"
          "('SCHED-7 untimed ended ', p suspendedContext isNil printString) displayNl.\n"
          "Semaphore new wait.\n"
          "^#unreachable\n",
          "SCHED-7 untimed ended true",
          "SCHED-7 a terminated untimed wait disarms its open socket" },
        { "bugs7e-sched7-signal-timed.st",
          "| srv p r |\n"
          "srv := ServerSocket listenOn: 0.\n"
          "p := [r := [srv acceptTimeout: 3600000] on: Error do: [:e | #caught]] fork.\n"
          "[(srv instVarAt: 2) isEmpty] whileTrue: [(Delay forMilliseconds: 5) wait].\n"
          "p signalException: Error new.\n"
          "[p suspendedContext isNil] whileFalse: [(Delay forMilliseconds: 5) wait].\n"
          "('SCHED-7 timed unwound ', r printString) displayNl.\n"
          "Semaphore new wait.\n"
          "^#unreachable\n",
          "SCHED-7 timed unwound caught",
          "SCHED-7 a timed wait unwound by an exception cleans up" },
        { "bugs7e-sched7-signal-untimed.st",
          "| srv p r |\n"
          "srv := ServerSocket listenOn: 0.\n"
          "p := [r := [srv accept] on: Error do: [:e | #caught]] fork.\n"
          "[(srv instVarAt: 2) isEmpty] whileTrue: [(Delay forMilliseconds: 5) wait].\n"
          "p signalException: Error new.\n"
          "[p suspendedContext isNil] whileFalse: [(Delay forMilliseconds: 5) wait].\n"
          "('SCHED-7 untimed unwound ', r printString) displayNl.\n"
          "Semaphore new wait.\n"
          "^#unreachable\n",
          "SCHED-7 untimed unwound caught",
          "SCHED-7 an untimed wait unwound by an exception disarms" },
        { "bugs7e-sched7-retired-last.st",
          "| srv p c a |\n"
          "srv := ServerSocket listenOn: 0.\n"
          "p := [a := srv acceptTimeout: 3600000] fork.\n"
          "[(srv instVarAt: 2) isEmpty] whileTrue: [(Delay forMilliseconds: 5) wait].\n"
          "c := Socket connectTo: '127.0.0.1' port: srv localPort.\n"
          "[a isNil] whileTrue: [Processor yield].\n"
          "('SCHED-7 accepted ', a isOpen printString) displayNl.\n"
          "Semaphore new wait.\n"
          "^#unreachable\n",
          "SCHED-7 accepted true",
          "SCHED-7 the last Delay retired early cancels the timer" },
    };
    unsigned    k;

    for (k = 0; k < sizeof probes / sizeof probes[0]; ++k) {
        bugs7e_verdict_probe(probes[k].name, probes[k].text, 1,
                             probes[k].marker, probes[k].what);
        bugs7e_verdict_probe(probes[k].name, probes[k].text, 4,
                             probes[k].marker, probes[k].what);
    }
}

/*
 *  Bugs07, round 5: the KERN group's findings that need a server or a
 *  profile of their own.
 */
static void
bugs7e_kern(void)
{
    static char out[65536];
    char        command[2048];
    const char *aimg = fixture("bugs7e-serve-ann.im");
    const char *probe = fixture("bugs7e-kernb7.st");
    const char *at;
    int         status;
    int         reports = 0;

    /*
     *  KERNB-7: the pharo-announcements Announcer, byte for byte Pharo's,
     *  guards each delivery with `on: UnhandledError fork: [:ex | ex
     *  pass]', and UnhandledError did not exist.  A subscriber's error
     *  reached the default action in the announcing process: a forked
     *  announcer was ended there, so announce: never returned, and one
     *  that was not delivered to the later subscribers twice and let the
     *  failing one carry on past its error.  Now each announce: returns,
     *  every subscriber hears it once, and the error is reported once,
     *  from the forked handler, which says nothing else.  The image runs
     *  the probe file as its startup, NOT through the batch harness,
     *  which evaluates each line inside an `on: Error do:' that would
     *  take the second announcer's error first -- as it should.  The
     *  subscribers' order is the registry's, so the log is sorted.
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-announcements.profile "
             "-startup \"Compiler evaluate: (FileStream oldFileNamed: "
             "Smalltalk arguments first) contentsOfEntireFile. Smalltalk quit\" "
             "-o %s 2>&1", st2026, aimg);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-7: cannot build the announcements image "
               "(exit %d)\n", status);
        return;
    }
    ++st_test_checks;
    if (write_file(probe,
            "| mk a log done r |\n"
            "mk := [:l | | an | an := Announcer new.\n"
            "\tan when: Announcement do: [:x | l add: #s1] for: l.\n"
            "\tan when: Announcement do: [:x | l add: #s2. 1/0. l add: #s2After] for: l.\n"
            "\tan when: Announcement do: [:x | l add: #s3] for: l. an].\n"
            "r := OrderedCollection new.\n"
            "log := OrderedCollection new. a := mk value: log. done := Semaphore new.\n"
            "[[a announce: Announcement new. log add: #returned] "
            "ensure: [done signal]] fork.\n"
            "done wait. r add: (log asSortedCollection: [:p :q | p <= q]) asArray.\n"
            "log := OrderedCollection new. a := mk value: log.\n"
            "a announce: Announcement new. log add: #returned.\n"
            "r add: (log asSortedCollection: [:p :q | p <= q]) asArray.\n"
            "(Delay forMilliseconds: 300) wait.\n"
            "('KERNB-7 ', r asArray printString) displayNl.\n") != 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-7: could not write the probe\n");
        unlink(aimg);
        return;
    }
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2"
             " %s 2>&1", st2026, aimg, probe);
    status = run(command, out, sizeof out);
    unlink(probe);
    unlink(aimg);
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-7: could not run the server\n");
        return;
    }
    expect(out, "KERNB-7 ((returned s1 s2 s3 ) (returned s1 s2 s3 ) )",
           "KERNB-7 a failing subscriber is reported and the rest still hear it");
    for (at = strstr(out, "ZeroDivide: 'division by 0'"); at;
         at = strstr(at + 1, "ZeroDivide: 'division by 0'"))
        ++reports;
    ++st_test_checks;
    if (reports != 2) {
        ++st_test_failures;
        printf("  FAIL KERNB-7: %d reports of the subscriber's error, "
               "want one per announce:\n", reports);
    }
    expect_absent(out, "a primitive has failed",
                  "KERNB-7 the forked handler's pass says nothing else");
}

/*
 *  Bugs07, round 6: the file group's low findings.
 *
 *  FILES-12: a write past the process's file-size limit raised SIGXFSZ,
 *  whose default action ended the whole pool with a core.  Now it is
 *  ignored and the write fails as "File too large" in the process that
 *  wrote, which handles it, and the pool carries on.  Two ways of meeting
 *  the limit: page-sized appends, one of which STARTS at the limit -- the
 *  signal, on the old binary -- and one write far longer than the limit,
 *  which the kernel cuts short at it and which used to be reported as
 *  "Input/output error".  `ulimit -f' counts 512- or 1024-byte blocks by
 *  shell; sixteen of either is a multiple of the 512-byte page, which is
 *  what makes the first probe start a write exactly at the limit.
 */
static void
bugs7f_files_limit(const char *name, const char *body, const char *what)
{
    static char out[65536];
    const char *probe = fixture(name);
    const char *big   = fixture("bugs7f-files12.txt");
    char        text[2048];
    char        batch[1024];
    char        command[2048];
    int         status;

    unlink(big);
    snprintf(text, sizeof text,
        "| f |\n"
        "f := FileStream fileNamed: '%s'.\n"
        "^[[%s. 'no error'] ensure: [f close]]\n"
        "  on: Error do: [:e | e return: 'FILES-12 ', e messageText]\n",
        big, body);
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    ++st_test_checks;
    if (write_file(probe, text) != 0 || write_file(BATCH, batch) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not write the probe\n", what);
        return;
    }
    snprintf(command, sizeof command,
             "ulimit -c 0; ulimit -f 16; "
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2"
             " \"$(cat %s)\" 2>&1", st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    if (status < 0 || status >= 128) {
        ++st_test_failures;
        printf("  FAIL %s: the server ended with status %d\n", what, status);
    }
    expect(out, "File too large", what);
    expect(out, "3 + 4 ==> 7", what);
    unlink(probe);
    unlink(big);
}

/*
 *  Bugs07, round 6: the KERNB group's lows that need workers or another
 *  profile, X-28's fileNamed: race and X-29's forkParallel: reports.
 *  test_image's test_bugs7f_kernb holds the one-thread checks.
 */
static void
bugs7f_kernb(void)
{
    static char out[65536];
    char        command[2048];
    int         status;

    /*
     *  KERNB-8, under profiles/pharo-collections, whose Dictionary is
     *  Pharo's and whose lockedAt:put: is its own: nil is refused there
     *  too, and a String is filed as its Symbol.  The check was in
     *  lib/System's lockedAt:put:, which this profile replaces, so nil
     *  was accepted and turned up in Smalltalk keys -- mended when
     *  KERNB-2 moved the check into at:put:, which both profiles share --
     *  and no profile made the String a Symbol.  Before: (refused 3 1 ).
     */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-collections.profile -eval "
             "\"^{[Smalltalk at: nil put: 3. #accepted] on: Error do: [:e | #refused]. "
             "Smalltalk at: 'Bugs7fKbPc' put: 3. "
             "(Smalltalk keys reject: [:k | k isSymbol]) size} printString\" 2>&1",
             st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL KERNB-8: the pharo-collections -eval exited %d\n", status);
    }
    expect(out, "\n(refused 3 0 )\n",
           "KERNB-8 Smalltalk's keys under pharo-collections");

    /*
     *  KERNB-9: four workers defining fifty classes each beside four
     *  asking Smalltalk classNames in a loop.  A definition that landed
     *  while a walk was computing the list flushed before the walk
     *  stored it, and the stale list stayed the cache.  Before: two to
     *  six of the two hundred missing, three runs in five on eight
     *  workers; the deterministic case is in test_image.
     */
    bugs7_probe("bugs7f-kernb9.st",
        "| done stop missing names |\n"
        "done := Semaphore new. stop := false.\n"
        "1 to: 4 do: [:w | [1 to: 50 do: [:i | Object subclass: ('Bugs7fCN', "
        "w printString, 'x', i printString) asSymbol instanceVariableNames: '' "
        "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f']. "
        "done signal] fork].\n"
        "1 to: 4 do: [:w | [[stop] whileFalse: [Smalltalk classNames size]. "
        "done signal] fork].\n"
        "1 to: 4 do: [:i | done wait]. stop := true. 1 to: 4 do: [:i | done wait].\n"
        "names := Smalltalk classNames. missing := 0.\n"
        "1 to: 4 do: [:w | 1 to: 50 do: [:i | (names includes: ('Bugs7fCN', "
        "w printString, 'x', i printString) asSymbol) ifFalse: [missing := missing + 1]]].\n"
        "^'classNames missing ', missing printString\n",
        8, "==> 'classNames missing 0'",
        "KERNB-9 classNames beside definitions on eight workers");

    /*
     *  KERNB-10: lib/Probe ships in every st2026 image and its class-side
     *  state is any worker's.  Eight workers each take MeasureTable's
     *  default -- made on first use, so it is reset first -- and add two
     *  thousand Lengths to it.  Before: Measure made counted 15,892 and
     *  15,857 of 16,000, two defaults were made, and the shared
     *  OrderedCollection lost thousands of entries and raised on others.
     */
    bugs7_probe("bugs7f-kernb10.st",
        "| done before tables go |\n"
        "MeasureTable instVarAt: (MeasureTable class allInstVarNames indexOf: 'default') "
        "put: nil.\n"
        "done := Semaphore new. go := Semaphore new. before := Measure made. "
        "tables := Array new: 8.\n"
        "1 to: 8 do: [:w | [go wait. tables at: w put: MeasureTable default. "
        "1 to: 2000 do: [:i | [(tables at: w) add: (Length of: i)] on: Error do: "
        "[:e | e return: nil]]. done signal] fork].\n"
        "(Delay forMilliseconds: 50) wait. 1 to: 8 do: [:i | go signal].\n"
        "1 to: 8 do: [:i | done wait].\n"
        "^'made ', (Measure made - before) printString, ' defaults ', "
        "tables asSet size printString, ' held ', MeasureTable default size printString\n",
        8, "==> 'made 16000 defaults 1 held 16000'",
        "KERNB-10 lib/Probe's counter and default table on eight workers");

    /*
     *  X-22: Smalltalk rebuilt beside declarations.  1983's rehash copies
     *  the table and become:s the copy, with no lock, so a global
     *  declared on another worker after the copy went into the table
     *  being dropped.  Four workers declaring two hundred globals each
     *  beside four rehashing; and under pharo-collections, Pharo's rehash
     *  and compact beside the same.  Before: 509 and 481 of the 800
     *  missing, and under pharo-collections the server did not finish
     *  in two hundred seconds.
     */
    {
        static const char x22[] =
            "| done stop missing |\n"
            "done := Semaphore new. stop := false.\n"
            "1 to: 4 do: [:w | [1 to: 200 do: [:i | Smalltalk at: ('Bugs7fX22w', "
            "w printString, 'x', i printString) asSymbol put: i]. done signal] fork].\n"
            "1 to: 4 do: [:w | [[stop] whileFalse: [w odd ifTrue: [Smalltalk rehash] "
            "ifFalse: [(Smalltalk respondsTo: #compact) ifTrue: [Smalltalk perform: #compact] "
            "ifFalse: [Smalltalk rehash]]]. done signal] fork].\n"
            "1 to: 4 do: [:i | done wait]. stop := true. 1 to: 4 do: [:i | done wait].\n"
            "missing := 0.\n"
            "1 to: 4 do: [:w | 1 to: 200 do: [:i | (Smalltalk includesKey: ('Bugs7fX22w', "
            "w printString, 'x', i printString) asSymbol) ifFalse: [missing := missing + 1]]].\n"
            "^'rebuilt beside declarations, missing ', missing printString\n";
        const char *pimg = fixture("bugs7f-serve-pc.im");

        bugs7_probe("bugs7f-x22.st", x22, 8,
                    "==> 'rebuilt beside declarations, missing 0'",
                    "X-22 Smalltalk rehash beside declarations on eight workers");
        snprintf(command, sizeof command,
                 "%s -bootstrap -profile profiles/pharo-collections.profile "
                 "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, pimg);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status != 0) {
            ++st_test_failures;
            printf("  FAIL X-22: cannot build the pharo-collections image "
                   "(exit %d)\n", status);
        } else {
            bugs7c_probe_on(pimg, "bugs7f-x22pc.st", x22, 8,
                            "==> 'rebuilt beside declarations, missing 0'",
                            "X-22 Pharo's rehash and compact beside declarations");
        }
        unlink(pimg);
    }

    /*
     *  X-28: eight workers opening the same five hundred new names with
     *  fileNamed:, so that most names are made by one worker between
     *  another's find and its add.  The add refused a name that was
     *  there, and the open raised `already exists' -- one first open in
     *  fifteen runs of bugs7e_files's probe, whose writer then wrote
     *  nothing and the probe hung.  Before: eight to thirteen of the four
     *  thousand opens refused, in every one of six runs.
     */
    {
        static char text[2048];
        const char *dir = fixture("bugs7f-x28-dir");
        char        path[1024];
        int         i;

        (void) mkdir(dir, 0755);
        snprintf(text, sizeof text,
            "| sem errs mtx first |\n"
            "sem := Semaphore new. errs := 0. mtx := Semaphore forMutualExclusion.\n"
            "1 to: 8 do: [:w | Processor forkParallel: [\n"
            "  1 to: 500 do: [:i | [| f | f := FileStream fileNamed: '%s/f', "
            "i printString, '.txt'.\n"
            "    f setToEnd; nextPutAll: 'w'; close]\n"
            "      on: Error do: [:e | mtx critical: [errs := errs + 1.\n"
            "        first isNil ifTrue: [first := e messageText]]]].\n"
            "  sem signal]].\n"
            "8 timesRepeat: [sem wait].\n"
            "^'opens refused ', errs printString, ' ', first printString\n", dir);
        bugs7_probe("bugs7f-x28.st", text, 8, "==> 'opens refused 0 nil'",
                    "X-28 fileNamed: on names eight workers are making at once");
        for (i = 1; i <= 500; ++i) {
            snprintf(path, sizeof path, "%s/f%d.txt", dir, i);
            (void) unlink(path);
        }
        (void) rmdir(dir);
    }

    /*
     *  X-29: an error a forkParallel: block does not handle is reported
     *  where it is raised, as fork's is, and the process ends there --
     *  the promise holds the failure, and the block does not go on.  It
     *  was only kept in the promise, so a promise nobody asked for said
     *  nothing at all.  parallelCollect: asks every promise, and its
     *  tasks still leave the error to it: handled there, it is reported
     *  nowhere.  Before: not one of the four reports; the ending, the
     *  lock and the promise were already as they are.
     */
    {
        const char *at;
        int         reports = 0;

        status = serve("Processor forkParallel: [1/0]. "
                       "(Delay forMilliseconds: 500) wait. 6\n"
                       "Processor forkParallel: [nil bugs7fX29]. "
                       "(Delay forMilliseconds: 500) wait. 7\n"
                       "Processor forkParallel: [self error: 'bugs7f plain']. "
                       "(Delay forMilliseconds: 500) wait. 8\n"
                       "| p log m | log := OrderedCollection new. m := Mutex new. "
                       "p := Processor forkParallel: [m critical: [1/0. log add: #after]]. "
                       "(Delay forMilliseconds: 500) wait. {p isBroken. log size. "
                       "m isHeld. [p value] on: ZeroDivide do: [:e | e class name]}\n"
                       "[Processor parallelCollect: #(2 0) do: [:x | 10 / x]] "
                       "on: ZeroDivide do: [:e | #caughtByTheAsker]\n"
                       "3 + 4\n", 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL X-29: could not run the server\n");
        } else {
            expect(out, "MessageNotUnderstood: 'Message not understood: bugs7fX29",
                   "X-29 a forkParallel: doesNotUnderstand is reported");
            expect(out, "Error: 'bugs7f plain'",
                   "X-29 a forkParallel: error: is reported");
            expect(out, "==> (true 0 false ZeroDivide )",
                   "X-29 the process ends at the error, its lock released and "
                   "its promise broken with it");
            expect(out, "==> caughtByTheAsker",
                   "X-29 parallelCollect: hands the error to its asker");
            expect(out, "3 + 4 ==> 7", "X-29 the server goes on");
            for (at = strstr(out, "ZeroDivide: 'division by 0'"); at;
                 at = strstr(at + 1, "ZeroDivide: 'division by 0'"))
                ++reports;
            ++st_test_checks;
            if (reports != 2) {
                ++st_test_failures;
                printf("  FAIL X-29: %d reports of ZeroDivide, want two -- one "
                       "per forkParallel:, none from the handled parallelCollect:\n",
                       reports);
            }
        }
    }
}

/*
 *  Bugs07 round 6, COMP: the line a Tonel method's errors and doctests are
 *  reported on.
 */
static void
bugs7f_comp(void)
{
    static char out[65536];
    char        command[2048];
    const char *allman = fixture("bugs7f-comp5-LnA.class.st");
    const char *own    = fixture("bugs7f-comp5-LdA.class.st");
    const char *wrap   = fixture("bugs7f-comp6-LnM.class.st");
    const char *cr     = fixture("bugs7f-comp6-Cr1.class.st");
    const char *dw     = fixture("bugs7f-comp7-Dw.class.st");

    /*
     *  COMP-5.  A `[' on the line under the pattern: the `)' is on line 12
     *  and was reported on 11.  And the doctests of a method whose `['
     *  stands alone, and of one whose class name stands on a line of its
     *  own: on lines 10 and 17, reported on 9 and 16.
     */
    write_file(allman,
        "Class {\n\t#name : 'LnA',\n\t#superclass : 'Object',\n"
        "\t#category : 'Ln'\n}\n\n{ #category : 'x' }\nLnA >> m1\n[\n"
        "\t| x |\n\tx := 1.\n\tx := ) .\n\t^x\n]\n");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile %s -eval 1 2>&1",
             st2026, allman);
    run(command, out, sizeof out);
    expect(out, "LnA.class.st:12: in LnA: unexpected token",
           "COMP-5 an error under a `[' on its own line");
    write_file(own,
        "Class {\n\t#name : 'LdA',\n\t#superclass : 'Object',\n"
        "\t#category : 'Ln'\n}\n\n{ #category : 'x' }\nLdA class >> m1\n"
        "[\n\t\"3 + 4 >>> 8\"\n\t^1\n]\n\n{ #category : 'x' }\nLdA\n"
        "  class >> m3 [\n\t\"3 + 4 >>> 10\"\n\t^1\n]\n");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile %s -doctests %s 2>&1",
             st2026, own, own);
    run(command, out, sizeof out);
    expect(out, "LdA.class.st:10, LdA class)",
           "COMP-5 a doctest under a `[' on its own line");
    expect(out, "LdA.class.st:17, LdA class)",
           "COMP-5 a doctest of a method whose class name stands alone");
    unlink(allman);
    unlink(own);

    /*
     *  COMP-6.  A pattern over two lines: the bootstrapped source held the
     *  file's line feed, which the image's TonelReader turns into a
     *  carriage return, so the two readers made different methods of one
     *  file and the class could not be filed out.  Before: `(true 7
     *  false)'.  And a file whose lines end in CR alone: the `)' on line
     *  16 was reported on line 1's count.
     */
    write_file(wrap,
        "Class {\n\t#name : 'LnM',\n\t#superclass : 'Object',\n"
        "\t#category : 'Ln'\n}\n\n{ #category : 'x' }\nLnM >> m1: a\n"
        "\twith: b [\n\t^a + b\n]\n");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile %s -eval \"| a b | "
             "a := (LnM sourceCodeAt: #m1:with:) asString. "
             "TonelReader loadFile: '%s'. b := (LnM sourceCodeAt: #m1:with:) asString. "
             "^{a includes: (Character value: 10). LnM new m1: 3 with: 4. a = b} "
             "printString\" 2>&1", st2026, wrap, wrap);
    run(command, out, sizeof out);
    expect(out, "(false 7 true )",
           "COMP-6 a two-line pattern is read alike by both readers");
    write_file(cr,
        "Class {\r\t#name : 'Cr1',\r\t#superclass : 'Object',\r"
        "\t#category : 'Ln'\r}\r\r{ #category : 'x' }\rCr1 >> m1 [\r"
        "\t| x |\r\tx := 1.\r\r\r\r\r\r\tx := ) .\r\t^x\r]\r");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile %s -eval 1 2>&1",
             st2026, cr);
    run(command, out, sizeof out);
    expect(out, "Cr1.class.st:16: in Cr1: unexpected token",
           "COMP-6 a file of CR line ends is counted line by line");
    unlink(wrap);
    unlink(cr);

    /*
     *  COMP-7.  An expected value over two lines put the examples after it
     *  in its comment a line early: on 14 and 15, reported on 13 and 14.
     */
    write_file(dw,
        "\"\nx\n\"\nClass {\n\t#name : #Dw,\n\t#superclass : #Object,\n"
        "\t#category : #Dw\n}\n\n{ #category : #x }\nDw class >> one [\n"
        "\t\"#(1 2 3) reversed >>> #(3\n\t  2 1).\n\t 2 + 2 >>> 5.\n"
        "\t 3 + 3 >>> 7\"\n\t^1\n]\n");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile -doctests %s 2>&1",
             st2026, dw);
    run(command, out, sizeof out);
    expect(out, "Dw.class.st:14, Dw class)",
           "COMP-7 the example after a two-line expected value");
    expect(out, "Dw.class.st:15, Dw class)",
           "COMP-7 the example after that");
    expect(out, "3 doctests in 1 methods of 1 files: 1 passed, 2 wrong",
           "COMP-7 the two-line expected value is read whole");
    unlink(dw);
}

static void
bugs7f_files(void)
{
    bugs7f_files_limit("bugs7f-files12a.st",
        "200 timesRepeat: [f nextPutAll: (String new: 512 withAll: $x); flush]",
        "FILES-12 a write that starts at the file-size limit is an Error");
    bugs7f_files_limit("bugs7f-files12b.st",
        "f nextPutAll: (String new: 100000 withAll: $x)",
        "FILES-12 a write the limit cuts short says File too large");
}

/*
 *  Bugs07 round 6, the scheduler's.
 */
static void
bugs7f_sched(void)
{
    /*
     *  X-5: a stopper SUSPENDED in the middle of its stop -- inside
     *  detach:thenDo:, holding the process it stopped -- went on holding
     *  it until somebody resumed it: resume refused the victim and every
     *  terminate of it yielded and asked again for as long as the stopper
     *  slept.  A suspend now lets the stop finish first, as a terminate
     *  does, and catches the stopper outside it.  One worker: a stopper
     *  whose stop takes fifty milliseconds is suspended ten into it; the
     *  suspend must leave it suspended (its counter still), and a
     *  terminate of its victim must then finish.  The old image:
     *  (false false true true ).
     */
    bugs7_probe("bugs7f-x5-suspend.st",
        "| v s t done fin r n1 n2 count |\n"
        "fin := Semaphore new. count := 0.\n"
        "[v := [[true] whileTrue: [Processor yield]] forkAt: 4.\n"
        " s := [v stopTakingFromSemaphore: true thenDo: [:where | | end |\n"
        "\tend := Time millisecondClockValue + 50.\n"
        "\t[Time millisecondClockValue < end] whileTrue: [Processor yield].\n"
        "\ttrue].\n"
        "\t[true] whileTrue: [count := count + 1. Processor yield]] "
        "forkAt: 4.\n"
        " (Delay forMilliseconds: 10) wait.\n"
        " s suspend.\n"
        " n1 := count. (Delay forMilliseconds: 50) wait. n2 := count.\n"
        " done := false.\n"
        " t := [v terminate. done := true] forkAt: 4.\n"
        " (Delay forMilliseconds: 200) wait.\n"
        " r := {done. v suspendedContext isNil. n1 = n2. "
        "s suspendedContext notNil}.\n"
        " s terminate. t terminate.\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^r\n",
        1, "==> (true true true true )",
        "X-5 a stopper suspended in its stop lets its victim go first");

    /*
     *  And the retry itself.  A stopper that finds its victim held by
     *  another (answer 6) yielded and asked again, and a yield runs only
     *  processes of the sender's priority: a terminator above the holder
     *  on one worker went round for ever and the holder never ran to let
     *  go -- the old image never answered here at all.  It waits on a
     *  Delay now, which lets the holder finish.
     */
    bugs7_probe("bugs7f-x5-priority.st",
        "| v s t done fin r |\n"
        "fin := Semaphore new.\n"
        "[v := [[true] whileTrue: [Processor yield]] forkAt: 3.\n"
        " s := [v stopTakingFromSemaphore: true thenDo: [:where | | end |\n"
        "\tend := Time millisecondClockValue + 30.\n"
        "\t[Time millisecondClockValue < end] whileTrue: [Processor yield].\n"
        "\ttrue]] forkAt: 3.\n"
        " (Delay forMilliseconds: 10) wait.\n"
        " done := false.\n"
        " t := [v terminate. done := true] forkAt: 5.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " r := {done. v suspendedContext isNil}.\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^r\n",
        1, "==> (true true )",
        "X-5 a held victim's terminator lets a lower-priority holder run");

    /*
     *  X-7: the Delay timing process told OutOfMemory.  It is told it like
     *  any process when it must run while the table is full, and a pass
     *  cut short that way armed nothing again: the tick that woke it was
     *  the last, and every Delay waited for ever -- until some later wait
     *  happened to re-arm the timer.  The timer is armed for a retry now
     *  for a pass cut short -- before every pass until Bugs10 SIDE-57, by
     *  the handler the error reaches since, as its first act.  First the
     *  error itself, told by signalException:
     *  where a refused send tells it, inside the pass: the timing process
     *  is woken while the probe holds AccessProtect, and told OutOfMemory
     *  while it waits for it.  The Delay must still come due, unaided,
     *  within three seconds.  The old image: (false true ).
     */
    bugs7_probe("bugs7f-x7-told.st",
        "| t d1 d2 dl ts ap tp r1 |\n"
        "ts := Delay classPool at: #TimingSemaphore.\n"
        "ap := Delay classPool at: #AccessProtect.\n"
        "d1 := false. d2 := false.\n"
        "dl := Delay forMilliseconds: 300.\n"
        "[dl delaySemaphore wait. d1 := true] fork.\n"
        "dl schedule.\n"
        "ap wait.\n"
        "Processor signal: ts atTime: "
        "Time millisecondClockValue + 1 \\\\ 1073741824.\n"
        "t := Time millisecondClockValue.\n"
        "[ap isEmpty and: [Time millisecondClockValue - t < 2000]] "
        "whileTrue: [Processor yield].\n"
        "tp := ap first.\n"
        "tp signalException: OutOfMemory new.\n"
        "t := Time millisecondClockValue.\n"
        "[Time millisecondClockValue - t < 50] whileTrue: [Processor yield].\n"
        "ap signal.\n"
        "t := Time millisecondClockValue.\n"
        "[d1 or: [Time millisecondClockValue - t > 3000]] "
        "whileFalse: [Processor yield].\n"
        "r1 := d1.\n"
        "[(Delay forMilliseconds: 10) wait. d2 := true] fork.\n"
        "t := Time millisecondClockValue.\n"
        "[d2 or: [Time millisecondClockValue - t > 2000]] "
        "whileFalse: [Processor yield].\n"
        "^{r1. d2}\n",
        1, "==> (true true )",
        "X-7 a timing process told OutOfMemory in its pass comes round again");

    /*
     *  And told by the table.  A Delay is queued with the timer cancelled,
     *  so it comes due unnoticed; a runaway fills the table and holds it
     *  in its handler, the probe takes what little is left, and only then
     *  wakes the timing process, which finds no room for its pass.  A
     *  second later the room is given back, and the Delay must come due
     *  within five.  The old image reported the timing process's
     *  OutOfMemory and answered (false true ).
     *
     *  The second Delay is made only once the runaway has unwound: the
     *  first can come due on the room the probe gave back while the
     *  runaway still holds the rest -- its handler runs above the add:
     *  that was refused, whose frame holds the collection until the
     *  handler returns -- and a process forked then is told OutOfMemory
     *  itself, rightly.  Under load that answered (true false ).
     *
     *  The probe takes its own OutOfMemory inside its handler's protection
     *  and holds the full table from there (Bugs08 OM-1).  A process with
     *  no lift that needs room while what is alive is at the ceiling is
     *  told now, after one collection, where it used to collect and take
     *  whatever entry the collection's magazine hand-back put on the chain
     *  -- so there is no `little that is left' for the probe to take:
     *  entering its on:do: after the runaway was told, it was told on the
     *  way in, outside its own handler, and the harness's on: Error do:
     *  answered ERR OutOfMemory.  So it is inside its on:do: before the
     *  runaway is told (`told wait' is the protected block's first
     *  statement), and it wakes the timing process, waits out its second
     *  and gives the room back inside the handler, the one place it holds
     *  a lift of its own; outside it, while the runaway holds the table,
     *  any allocation of its own is refused.  The timing process is told
     *  as before, and the Delay's waiter, which its retry resumes while
     *  the table is still full, is told at the terminateActive its block
     *  ends with -- which used to return off the bottom of its stack and
     *  stop the pool, and now ends that process alone.  And the timing
     *  process, told at the on:do: of its pass in a frame it never leaves,
     *  gives its lift back once the table has room: before, the reserve
     *  stayed lifted for the life of the image -- oopsLeft four lifts
     *  above what it was before the runaway.
     *
     *  Beside other load it answered ERR OutOfMemory now and then, `no
     *  object table entry for a method's context', and the re-armed line
     *  was missing behind it (Bugs10 SIDE-48): the main process, its
     *  handler done and the runaway let go, asked to grow the full table,
     *  a collection asked for meanwhile was served first, freed the
     *  runaway's array and re-armed the reserve, and the growth and then
     *  the main process were refused
     *  with a million entries free.  The allocator asks the table again
     *  when a collection has finished since it last looked and left what
     *  is alive short of the ceiling by more than its slack (om_mt.c,
     *  instantiate_entry).  The window wants the main process to find no
     *  entry without being refused, and another worker's collection to be
     *  served ahead of its growth, and nothing in Smalltalk can arrange
     *  either, so this check still catches the old allocator only now and
     *  then: two runs of thirty-one beside other load.
     */
    {
        static char out[65536];
        const char *probe = fixture("bugs7f-x7-full.st");
        char        batch[1024];
        char        command[2048];
        int         status;

        if (write_file(probe,
                "| t told hold gone d1 d2 dl ts k r1 before |\n"
                "told := Semaphore new. hold := Semaphore new. gone := false.\n"
                "ts := Delay classPool at: #TimingSemaphore.\n"
                "d1 := false. d2 := false.\n"
                "Smalltalk garbageCollect. before := Smalltalk oopsLeft.\n"
                "dl := Delay forMilliseconds: 100.\n"
                "[dl delaySemaphore wait. d1 := true] fork.\n"
                "dl schedule.\n"
                "Processor signal: nil atTime: 0.\n"
                "k := OrderedCollection new: 200000.\n"
                "[ | a | a := OrderedCollection new: 1100000.\n"
                "  [[a add: (Array new: 1)] repeat] on: OutOfMemory do: "
                "[:e | told signal. hold wait. a := nil]. gone := true] fork.\n"
                "[told wait. [k add: (Array new: 1)] repeat] "
                "on: OutOfMemory do: "
                "[:e | Processor signal: ts atTime: "
                "Time millisecondClockValue + 1 \\\\ 1073741824.\n"
                "  t := Time millisecondClockValue.\n"
                "  [Time millisecondClockValue - t < 1000] "
                "whileTrue: [Processor yield].\n"
                "  k := nil.\n"
                "  hold signal.\n"
                "  e return: nil].\n"
                "t := Time millisecondClockValue.\n"
                "[d1 or: [Time millisecondClockValue - t > 5000]] "
                "whileFalse: [Processor yield].\n"
                "r1 := d1.\n"
                "t := Time millisecondClockValue.\n"
                "[gone or: [Time millisecondClockValue - t > 5000]] "
                "whileFalse: [Processor yield].\n"
                "[(Delay forMilliseconds: 10) wait. d2 := true] fork.\n"
                "t := Time millisecondClockValue.\n"
                "[d2 or: [Time millisecondClockValue - t > 2000]] "
                "whileFalse: [Processor yield].\n"
                "Smalltalk garbageCollect.\n"
                "('reserve re-armed: ', ((Smalltalk oopsLeft - before) abs "
                "< 65536) printString) displayNl.\n"
                "^{r1. d2}\n") == 0) {
            snprintf(batch, sizeof batch,
                     "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                     "contentsOfEntireFile\n3 + 4\n", probe);
            if (write_file(BATCH, batch) == 0) {
                snprintf(command, sizeof command,
                         "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 "
                         SERVE_SECONDS " %s -serve %s -workers 2 "
                         "\"$(cat %s)\" 2>&1",
                         st2026, IMAGE, BATCH);
                status = run(command, out, sizeof out);
                ++st_test_checks;
                if (status < 0) {
                    ++st_test_failures;
                    printf("  FAIL X-7: could not run the server\n");
                } else {
                    expect(out, "contentsOfEntireFile ==> (true true )",
                           "X-7 a timing process refused room comes round "
                           "again");
                    expect(out, "3 + 4 ==> 7", "X-7 the pool carried on");
                    expect(out, "reserve re-armed: true",
                           "Bugs08 OM-1 a lift held in a frame that never "
                           "returns ends once the table has room");
                }
            }
            unlink(probe);
        }
    }
}

/*
 *  Bugs07, round 6: the object memory group's findings.
 */
static void
bugs7f_om(void)
{
    static char out[65536];
    const char *script = fixture("bugs7f-serve-symbols.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    /*
     *  X-3.  The bootstrap's C cache of Symbols is a root only in a process
     *  that built its image, and a loaded image's compiles went on filling
     *  and reading it.  A selector whose method is removed is held by
     *  USTable alone; `Symbol rehash' drops it and the entry is freed.
     *  Filling the table with Strings of the same characters, up to the
     *  ceiling, hands that entry to one of them -- and the cache, which
     *  compares bytes, took it for the Symbol: the method compiled next was
     *  installed under a String, `selector class' answered String and the
     *  send was not understood ('X-3 true String ''DNU''', every run).  The
     *  room the second compile needs is ballast made before the Symbol was
     *  freed, so it cannot be the entry in question; the name is built at
     *  run time so that no literal in the batch holds the Symbol.
     */
    if (write_file(script,
            "| name sym dropped ballast keep r |\n"
            "ballast := (1 to: 5000) collect: [:i | Array new: 1].\n"
            "name := 'zorkQ987', '6'.\n"
            "Object compile: name, ' ^42' classified: 'bugs7f'.\n"
            "sym := Object selectors detect: [:s | s size = 9 and: "
            "[(s copyFrom: 1 to: 5) = 'zorkQ']] ifNone: [nil].\n"
            "Object removeSelector: sym.\n"
            "sym := nil.\n"
            "Smalltalk garbageCollect. Symbol rehash.\n"
            "Smalltalk garbageCollect. Symbol rehash.\n"
            "Smalltalk garbageCollect.\n"
            "dropped := (Symbol hasInterned: name ifTrue: [:s | ]) not.\n"
            "keep := OrderedCollection new: 1100000.\n"
            "[[keep addLast: name copy] repeat] on: OutOfMemory do: "
            "[:e | e return: nil].\n"
            "ballast := nil.\n"
            "Object compile: name, ' ^43' classified: 'bugs7f'.\n"
            "sym := Object selectors detect: [:s | s size = 9 and: "
            "[(s copyFrom: 1 to: 5) = 'zorkQ']] ifNone: [nil].\n"
            "r := [Object new perform: name asSymbol] on: MessageNotUnderstood "
            "do: [:e | e return: 'DNU'].\n"
            "keep := nil.\n"
            "Object removeSelector: sym.\n"
            "^'X-3 ', dropped printString, ' ', sym class name, ' ', "
            "r printString\n") == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", script);
        if (write_file(BATCH, batch) == 0) {
            snprintf(command, sizeof command,
                     "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 "
                     SERVE_SECONDS " %s -serve %s -workers 1 \"$(cat %s)\" 2>&1",
                     st2026, IMAGE, BATCH);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL X-3: could not run the server\n");
            } else {
                expect(out, "==> 'X-3 true Symbol 43'",
                       "X-3 a loaded image's compile interns a Symbol, not "
                       "a String in a reused entry");
                expect(out, "3 + 4 ==> 7", "X-3 the server carried on");
            }
        }
        unlink(script);
    }

    /*
     *  X-2.  A worker kept the process it last ran -- its active process
     *  and active context, both counted roots -- until it ran something
     *  else, so an idle worker held an ended process's whole stack.  Two
     *  workers: the batch keeps one busy without yielding, the forked
     *  process ends on the other, which then idles; a collection must
     *  reclaim what only that process's frames held.  First a process that
     *  terminates itself ('X-2 true false' before: ended, its Array kept);
     *  then one the interpreter abandons -- a send with nothing anywhere
     *  to deliver its doesNotUnderstand: to, the quick way to the path a
     *  runaway's spent reserve takes -- which also left it parked with its
     *  stack rather than ended ('X-2 abandoned false false' before).  The
     *  batch waits for the end without allocating, and without a Delay,
     *  whose timing process would have to run on the idle worker and so
     *  release it anyway.  The second leaves the server without
     *  doesNotUnderstand:, which is why it is a server of its own.
     */
    {
        static const struct {
            const char *text;
            const char *wanted;
            const char *what;
        } forms[] = {
            { "| w p t |\n"
              "w := WeakArray new: 1.\n"
              "p := [ | m | m := Array new: 3. w at: 1 put: m. "
              "Processor terminateActive] fork.\n"
              "t := Time millisecondClockValue.\n"
              "[p suspendedContext isNil or: "
              "[Time millisecondClockValue - t > 10000]] whileFalse.\n"
              "Smalltalk garbageCollect.\n"
              "^'X-2 ', p suspendedContext isNil printString, ' ', "
              "(w at: 1) isNil printString\n",
              "==> 'X-2 true true'",
              "X-2 an idle worker lets go of a terminated process's stack" },
            { "| w p t |\n"
              "w := WeakArray new: 1.\n"
              "Object removeSelector: #doesNotUnderstand:.\n"
              "Object removeSelector: #cannotInterpret:.\n"
              "p := [ | m | m := Array new: 3. w at: 1 put: m. 3 zork] fork.\n"
              "t := Time millisecondClockValue.\n"
              "[p suspendedContext isNil or: "
              "[Time millisecondClockValue - t > 10000]] whileFalse.\n"
              "Smalltalk garbageCollect.\n"
              "^'X-2 abandoned ', p suspendedContext isNil printString, ' ', "
              "(w at: 1) isNil printString\n",
              "==> 'X-2 abandoned true true'",
              "X-2 an abandoned process is ended and its objects reclaimed" },
        };
        size_t  k;

        for (k = 0; k < sizeof forms / sizeof forms[0]; ++k) {
            if (write_file(script, forms[k].text) != 0)
                continue;
            snprintf(batch, sizeof batch,
                     "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                     "contentsOfEntireFile\n3 + 4\n", script);
            if (write_file(BATCH, batch) == 0) {
                snprintf(command, sizeof command,
                         "ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT " -k 2 "
                         SERVE_SECONDS " %s -serve %s -workers 2 "
                         "\"$(cat %s)\" 2>&1",
                         st2026, IMAGE, BATCH);
                status = run(command, out, sizeof out);
                ++st_test_checks;
                if (status < 0) {
                    ++st_test_failures;
                    printf("  FAIL %s: could not run the server\n",
                           forms[k].what);
                } else {
                    expect(out, forms[k].wanted, forms[k].what);
                    expect(out, "3 + 4 ==> 7", "X-2 the server carried on");
                }
            }
            unlink(script);
        }
    }
}

/*
 *  Bugs07, round 6: the KERN group's findings that need a profile or a
 *  time zone of their own.
 */
static void
bugs7f_kern(void)
{
    static char out[65536];
    char        command[4096];

    /*
     *  KERNA-12.  LocalTimeZone>>abbreviation printed the hours with their
     *  sign and the minutes without one, so a zone less than an hour west
     *  of UTC, whose hours are 0, lost its sign: UTC-0:30 and UTC+0:30
     *  both printed LT0:30.  POSIX TZ strings count westward, so UTC+0:30
     *  is half an hour WEST and is LT-0:30.  Each answer is printed after
     *  the zone it was asked under, so a sign put on the wrong side shows;
     *  the zone east of UTC with minutes of its own keeps the form it had,
     *  and KERNA-32 above keeps one west by more than an hour.
     */
    snprintf(command, sizeof command,
             "TZ=UTC+0:30 %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"'UTC+0:30 ', DateAndTime localTimeZone abbreviation\" 2>&1; "
             "TZ=UTC-0:30 %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"'UTC-0:30 ', DateAndTime localTimeZone abbreviation\" 2>&1; "
             "TZ=UTC-5:45 %s -bootstrap -profile profiles/pharo-time.profile -eval "
             "\"'UTC-5:45 ', DateAndTime localTimeZone abbreviation\" 2>&1",
             st2026, st2026, st2026);
    run(command, out, sizeof out);
    expect(out, "\nUTC+0:30 LT-0:30\n", "KERNA-12 half an hour west is LT-0:30");
    expect(out, "\nUTC-0:30 LT0:30\n", "KERNA-12 half an hour east is LT0:30");
    expect(out, "\nUTC-5:45 LT5:45\n", "KERNA-12 five and three quarters east is LT5:45");
}

/*
 *  Bugs08 FIXES-4.  An application with enough selectors to take the image
 *  past 8,192 symbols was built broken and reported as built.  The symbol
 *  table was seeded with 512 buckets whatever the count, the first intern
 *  the image made for itself grew it -- inside classify:under:, under the
 *  Symbol lock, in one of the bootstrap's budgeted sends -- and a grow to
 *  16,384 buckets did not fit the budget.  The lock stayed held: ten
 *  thousand classify sends each printed `Mutex is already held by this
 *  process', the build said `0 unfinished', wrote the image and exited 0,
 *  and serving it said `every process is blocked' without printing a word.
 *
 *  So: 2,400 one-line methods, built and served; and then the check that
 *  stands behind the seed -- a filing send that does not finish, or that
 *  raises, ends the build with a line naming it, exit 1 and no image.
 *  ClassOrganizer>>classify:under: is replaced in those two profiles by
 *  one that loops, or raises, for one heading and files nothing else, so
 *  that a build that ignores the answer runs to the end quickly.
 */
static void
bugs8_fixes4(void)
{
    static char out[65536];
    const char *big_dir   = fixture("bugs8-fixes4-big");
    const char *big_prof  = fixture("bugs8-fixes4-big.profile");
    const char *big_image = fixture("bugs8-fixes4-big.im");
    const char *big_hello = fixture("bugs8-fixes4-hello.st");
    const char *dirs[2]   = { fixture("bugs8-fixes4-loop"),
                              fixture("bugs8-fixes4-raise") };
    const char *profs[2]  = { fixture("bugs8-fixes4-loop.profile"),
                              fixture("bugs8-fixes4-raise.profile") };
    const char *images[2] = { fixture("bugs8-fixes4-loop.im"),
                              fixture("bugs8-fixes4-raise.im") };
    static const char *const bodies[2] = { "[true] whileTrue: []",
                                           "self error: 'refused'" };
    static const char *const hows[2] = {
        "classify:under: of a method did not finish within its budget"
        " (Fx4>>one under 'fixes4'); no image is written",
        "classify:under: of a method raised an error nothing handled"
        " (Fx4>>one under 'fixes4'); no image is written" };
    char        file[1024];
    char        command[4096];
    char       *text;
    size_t      cap = 2400 * 80 + 256;
    size_t      used;
    int         status;
    unsigned    i;

    mkdir(big_dir, 0755);
    text = (char *) malloc(cap);
    if (!text) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL FIXES-4 no memory for the package text\n");
        return;
    }
    used = (size_t) snprintf(text, cap,
                "Class {\n\t#name : 'Big',\n\t#superclass : 'Object',\n"
                "\t#category : 'Big'\n}\n");
    for (i = 0; i < 2400 && used < cap; ++i)
        used += (size_t) snprintf(text + used, cap - used,
                    "\n{ #category : 'accessing' }\nBig >> bigSelector%u [\n"
                    "\t^%u\n]\n", i, i);
    snprintf(file, sizeof file, "%s/Big.class.st", big_dir);
    write_file(file, text);
    free(text);
    snprintf(file, sizeof file, "%s/package.st", big_dir);
    write_file(file, "Package { #name : 'Big' }\n");
    write_probe_profile(big_prof, "zzbig", big_dir);
    write_file(big_hello, "'big image says hello' displayNl. Smalltalk quit\n");

    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 300 %s -bootstrap -profile %s -o %s "
             "-startup \"Compiler evaluate: (FileStream fileNamed: Smalltalk "
             "arguments first) contentsOfEntireFile. Smalltalk quit\" 2>&1",
             st2026, big_prof, big_image);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL FIXES-4 the big profile's build exited %d, want 0\n",
               status);
    }
    expect_absent(out, "Mutex is already held",
                  "FIXES-4 the big profile files its methods");
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2 "
             "%s 2>&1", st2026, big_image, big_hello);
    run(command, out, sizeof out);
    expect(out, "\nbig image says hello\n",
           "FIXES-4 the big image compiles a doit");
    expect_absent(out, "every process is blocked",
                  "FIXES-4 the big image is not stuck on the Symbol lock");

    for (i = 0; i < 2; ++i) {
        char    extension[1024];

        mkdir(dirs[i], 0755);
        snprintf(extension, sizeof extension,
                 "Extension { #name : 'ClassOrganizer' }\n\n"
                 "{ #category : '*Fx4' }\n"
                 "ClassOrganizer >> classify: element under: heading [\n"
                 "\theading = 'fixes4' ifTrue: [%s].\n\t^self\n]\n",
                 bodies[i]);
        snprintf(file, sizeof file, "%s/ClassOrganizer.extension.st",
                 dirs[i]);
        write_file(file, extension);
        snprintf(file, sizeof file, "%s/Fx4.class.st", dirs[i]);
        write_file(file,
            "Class {\n\t#name : 'Fx4',\n\t#superclass : 'Object',\n"
            "\t#category : 'Fx4'\n}\n\n"
            "{ #category : 'fixes4' }\nFx4 >> one [\n\t^1\n]\n");
        snprintf(file, sizeof file, "%s/package.st", dirs[i]);
        write_file(file, "Package { #name : 'Fx4' }\n");
        write_probe_profile(profs[i], i ? "zzfx4raise" : "zzfx4loop",
                            dirs[i]);
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 300 %s -bootstrap -profile %s -o %s "
                 "-startup \"Smalltalk quit\" 2>&1",
                 st2026, profs[i], images[i]);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status != 1) {
            ++st_test_failures;
            printf("  FAIL FIXES-4 a filing send that %s: the build exited"
                   " %d, want 1\n", i ? "raises" : "never ends", status);
        }
        expect(out, hows[i], i ? "FIXES-4 a raising classify is named"
                               : "FIXES-4 an unfinished classify is named");
        ++st_test_checks;
        if (access(images[i], F_OK) == 0) {
            ++st_test_failures;
            printf("  FAIL FIXES-4 an image was written after a filing send"
                   " %s\n", i ? "raised" : "ran out of its budget");
        }
    }

    /*  The directories: fixtures_remove takes files only.  */
    snprintf(file, sizeof file, "%s/Big.class.st", big_dir);
    unlink(file);
    snprintf(file, sizeof file, "%s/package.st", big_dir);
    unlink(file);
    rmdir(big_dir);
    for (i = 0; i < 2; ++i) {
        snprintf(file, sizeof file, "%s/ClassOrganizer.extension.st", dirs[i]);
        unlink(file);
        snprintf(file, sizeof file, "%s/Fx4.class.st", dirs[i]);
        unlink(file);
        snprintf(file, sizeof file, "%s/package.st", dirs[i]);
        unlink(file);
        rmdir(dirs[i]);
    }
}

/*
 *  Bugs08 NET-1.  An HttpServer kept every request's body and reply until
 *  the next collection, and a collection came only when the object table
 *  had to grow past its bound -- about 7,000 requests, whatever they
 *  weighed.  The request and the reply are held by serveOne's activation,
 *  which the blocks it makes point back at, so no count frees them; 250
 *  POSTs of 4 MB on one kept-alive connection took a server to its 2 GB
 *  ceiling and the kernel killed it.  The collector's byte bound (KERNA-14)
 *  is what bounds this: here 120 echoes of 4 MB, after which the server
 *  must have collected more than once and, where /proc says, be resident
 *  in under 400 MB -- it grew by about 3.9 MB a request, to near 500, and
 *  collected only at load.
 */
#define NET1_BODY       4000000
#define NET1_REQUESTS   120

/*
 *  One POST of `len' bytes to /echo on a kept-alive connection; the length
 *  of the reply's body, or -1.
 */
static long
net1_echo(int fd, const char *body, size_t len, char *reply, size_t cap)
{
    char        head[256];
    int         n = snprintf(head, sizeof head,
                             "POST /echo HTTP/1.1\r\nHost: x\r\n"
                             "Content-Length: %zu\r\n\r\n", len);
    size_t      sent = 0;
    size_t      got = 0;
    size_t      want = 0;
    char       *end = NULL;
    int64_t     deadline = net_now_ms() + 30000;

    if (send(fd, head, (size_t) n, MSG_NOSIGNAL) != n)
        return -1;
    while (sent < len) {
        ssize_t k = send(fd, body + sent, len - sent, MSG_NOSIGNAL);

        if (k <= 0)
            return -1;
        sent += (size_t) k;
    }
    for (;;) {
        struct pollfd   p;
        ssize_t         k;

        if (end && got - (size_t) (end + 4 - reply) >= want)
            return (long) want;
        if (got >= cap - 1 || net_now_ms() > deadline)
            return -1;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, 1000) <= 0)
            continue;
        k = recv(fd, reply + got, cap - 1 - got, 0);
        if (k <= 0)
            return -1;
        got += (size_t) k;
        reply[got] = '\0';
        if (!end && (end = strstr(reply, "\r\n\r\n")) != NULL) {
            const char *cl = strstr(reply, "Content-Length: ");

            if (!cl || cl > end)
                return -1;
            want = (size_t) strtoul(cl + strlen("Content-Length: "), NULL, 10);
        }
    }
}

static void
bugs8_net1(void)
{
    const char *log = fixture("bugs8-net1.log");
    const char *batch =
        "Smalltalk at: #Net1Server put: (HttpServer new port: 0; "
        "bindAddress: '127.0.0.1'; yourself)\n"
        "Net1Server at: '/echo' put: [:r | HttpResponse text: r body]\n"
        "Net1Server start\n"
        "'listening on port ', Net1Server port printString\n"
        "Semaphore new wait\n";
    const char *args[] = { "-serve", IMAGE, "-workers", "4", batch, NULL };
    char       *body  = (char *) malloc(NET1_BODY);
    size_t      cap   = NET1_BODY + 4096;
    char       *reply = (char *) malloc(cap);
    char        statm[64];
    long        rss_mb = -1;
    unsigned    answered = 0;
    unsigned    i;
    pid_t       pid;
    int         port;
    int         fd = -1;

    if (!body || !reply) {
        free(body);
        free(reply);
        net_check(0, "NET-1 no memory for the bodies", NULL);
        return;
    }
    memset(body, 'x', NET1_BODY);
    pid = net_spawn(args, log, "ST_GC_LOG=1", 0, 0);
    net_check(pid > 0 && net_log_wait(log, "listening on port ", 1, 60000),
              "NET-1 the echo server came up", log);
    port = net_log_port(log);
    if (pid > 0 && port > 0)
        fd = net_connect(port);
    for (i = 0; fd >= 0 && i < NET1_REQUESTS; ++i) {
        if (net1_echo(fd, body, NET1_BODY, reply, cap) != NET1_BODY)
            break;
        ++answered;
    }
    snprintf(statm, sizeof statm, "/proc/%ld/statm", (long) pid);
    {
        FILE           *f = pid > 0 ? fopen(statm, "r") : NULL;
        unsigned long   size;
        unsigned long   resident;

        if (f) {
            if (fscanf(f, "%lu %lu", &size, &resident) == 2)
                rss_mb = (long) (resident * (unsigned long) sysconf(_SC_PAGESIZE)
                                 >> 20);
            fclose(f);
        }
    }
    printf("  NET-1: %u echoes of 4 MB, %u collections, %ld MB resident\n",
           answered, om_collections_logged(net_log(log)), rss_mb);
    net_check(answered == NET1_REQUESTS, "NET-1 every echo answered whole", log);
    net_check(om_collections_logged(net_log(log)) >= 3,
              "NET-1 the bodies brought collections, not only the load's",
              log);
    ++st_test_checks;
    if (rss_mb > 400) {
        ++st_test_failures;
        printf("  FAIL NET-1 the server holds %ld MB after %u echoes of 4 MB,"
               " want under 400\n", rss_mb, answered);
    }
    if (fd >= 0)
        close(fd);
    if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    free(body);
    free(reply);
}

/*
 *  Bugs08, group B (the scheduler): what a snapshot written by one run
 *  must carry to the run that resumes it -- and what it must leave alone
 *  in the run that wrote it.
 */
static void
bugs8_sched_snapshots(void)
{
    static char out[65536];
    const char *probe = fixture("bugs8-sched6.st");
    const char *snap  = fixture("bugs8-sched6-snap");
    char        image[1024];
    char        changes[1024];
    char        batch[512];
    char        command[2048];
    char        text[4096];
    int         status;

    /*
     *  SCHED-6.  A stopper holds the process it stopped from primitive
     *  231 to 235, in a table in C; a snapshot taken in between wrote the
     *  stopper inside detach:thenDo: and its victim on no list, and in
     *  the run that resumed it the stopper's release found no hold:
     *  `a primitive has failed' out of the stop, and the victim never ran
     *  again.  Now the table is published in the image and taken again
     *  when it is loaded.  On one worker, so that the saver preempts a
     *  stopper inside its hold; and the saver itself saves from inside a
     *  stop of its own.  Before, the resumed run answered `stopper 'a
     *  primitive has failed', saver 'a primitive has failed', victims ran
     *  on false false'.
     */
    snprintf(text, sizeof text,
        "| fin go n1 n2 v1 v2 r1 r2 snapped b1 b2 report |\n"
        "fin := Semaphore new. go := Semaphore new. n1 := 0. n2 := 0.\n"
        "v1 := [[true] whileTrue: [n1 := n1 + 1. Processor yield]] forkAt: 3.\n"
        "v2 := [[true] whileTrue: [n2 := n2 + 1. Processor yield]] forkAt: 3.\n"
        "[go wait.\n"
        " r2 := [v2 stopTakingFromSemaphore: true thenDo: [:where |\n"
        "     snapped := Smalltalk snapshotAs: '%s'. true]. #ok]\n"
        "   on: Error do: [:e | e return: e messageText].\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " b1 := n1. b2 := n2.\n"
        " (Delay forMilliseconds: 200) wait.\n"
        " report := (snapped ifTrue: ['written'] ifFalse: ['resumed']), "
        "': stopper ', r1 printString, ', saver ', r2 printString, "
        "', victims ran on ', (n1 > b1) printString, ' ', (n2 > b2) printString.\n"
        " fin signal] forkAt: 5.\n"
        "[r1 := [v1 stopTakingFromSemaphore: true thenDo: [:where | go signal. true]. #ok]\n"
        "   on: Error do: [:e | e return: e messageText]] forkAt: 4.\n"
        "fin wait.\n"
        "v1 terminate. v2 terminate.\n"
        "^report\n",
        snap);
    snprintf(image, sizeof image, "%s.im", snap);
    snprintf(changes, sizeof changes, "%s.changes", snap);
    unlink(image);
    unlink(changes);
    if (write_file(probe, text) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", probe);
        status = serve(batch, 1, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL SCHED-6: could not run the server\n");
        } else {
            expect(out, "==> 'written: stopper ok, saver ok, victims ran on "
                        "true true'", "SCHED-6 the run that wrote the image");
            snprintf(command, sizeof command,
                     ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                     " %s -serve %s -workers 1 2>&1", st2026, image);
            status = run(command, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL SCHED-6: could not run the saved image\n");
            } else
                expect(out, "==> 'resumed: stopper ok, saver ok, victims ran "
                            "on true true'",
                       "SCHED-6 holds carried across a snapshot");
        }
    }
    unlink(image);
    unlink(changes);
    snprintf(changes, sizeof changes, "%s.im.changes", snap);
    unlink(changes);

    /*
     *  SCHED-8.  The run that wrote an image moved its own pending Delays
     *  by how far its monotonic clock had gone since snapshotClocks less
     *  how far the wall clock had -- nothing, unless the wall clock was
     *  stepped during the save, and then the whole step: set back a
     *  minute, every sleeper slept a minute longer.  Now that run keeps
     *  its queue as it is.  The step is made by a snapshotClocks that
     *  reads the wall clock a minute ahead, which is how a step back of a
     *  minute between the read and postSnapshot: looks to the shift.
     *  Before: (true false ), the 500 ms Delay still asleep.
     */
    snprintf(text, sizeof text,
        "| s t0 slept r |\n"
        "Delay class compile: 'snapshotClocks ^Array with: Time "
        "millisecondClockValue with: Time utcMicroseconds // 1000 + 60000' "
        "classified: 'test'.\n"
        "s := Semaphore new.\n"
        "[t0 := Time millisecondClockValue. (Delay forMilliseconds: 500) wait.\n"
        " slept := Time millisecondClockValue - t0. s signal] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "r := Smalltalk snapshotAs: '%s' thenQuit: false.\n"
        "(Delay forMilliseconds: 1500) wait.\n"
        "^{r. slept notNil and: [slept < 1400]}\n", snap);
    snprintf(changes, sizeof changes, "%s.changes", snap);
    unlink(image);
    unlink(changes);
    if (write_file(probe, text) == 0) {
        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", probe);
        status = serve(batch, 1, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL SCHED-8: could not run the server\n");
        } else
            expect(out, "==> (true true )",
                   "SCHED-8 a wall-clock step during a save moves no Delay "
                   "of the run that wrote it");
    }
    unlink(image);
    unlink(changes);
    snprintf(changes, sizeof changes, "%s.im.changes", snap);
    unlink(changes);
}

/*
 *  Bugs08 SCHED-10.  A process made ready while every worker was busy
 *  preempted only the worker that woke it: when that worker ran
 *  something of the same priority or higher, the woken process waited
 *  on its ready list while another worker ran LOWER-priority work, for
 *  as long as both computations lasted.  Two workers: a priority-3 loop
 *  on one, and on the other a priority-4 loop that signals a priority-4
 *  waiter and spins on.  The signal comes 200 ms after the driver has
 *  gone back to sleep, so that both workers are settled on their loops
 *  and neither is looking for work.  The waiter must run at once, on
 *  the worker the priority-3 loop gives up -- not when the loops end,
 *  1.3 s later.  Driven from priority 7, so that the driver is never
 *  the one kept waiting.  Before: 'late 1300', five runs in five.
 */
static void
bugs8_sched10(void)
{
    static char out[65536];
    const char *probe = fixture("bugs8-sched10.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| fin sem go stop t0 t1 woke |\n"
        "fin := Semaphore new. sem := Semaphore new. go := false. stop := false.\n"
        "[[sem wait. woke := Time millisecondClockValue] forkAt: 4.\n"
        " [[stop] whileFalse: []] forkAt: 3.\n"
        " [[go] whileFalse: [].\n"
        "  t1 := Time millisecondClockValue.\n"
        "  [Time millisecondClockValue - t1 < 200] whileTrue: [].\n"
        "  t0 := Time millisecondClockValue. sem signal.\n"
        "  [stop] whileFalse: []] forkAt: 4.\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " go := true.\n"
        " (Delay forMilliseconds: 1500) wait.\n"
        " stop := true.\n"
        " (Delay forMilliseconds: 50) wait.\n"
        " fin signal] forkAt: 7.\n"
        "fin wait.\n"
        "^(woke notNil and: [woke - t0 < 500]) ifTrue: ['prompt'] "
        "ifFalse: ['late ', (woke ifNotNil: [:w | w - t0]) printString]\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL SCHED-10: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL SCHED-10: could not run the server\n");
    } else
        expect(out, "==> 'prompt'",
               "SCHED-10 a woken process preempts a lower-priority worker");
}

/*
 *  Bugs08 SCHED-14.  The same shape as SCHED-10's, by the other route: a
 *  process already READY at priority 2, behind a priority-3 loop on one
 *  worker and a priority-4 loop on the other, is given priority 5 by the
 *  priority-4 loop, which spins on.  It must run at once, on the worker
 *  the priority-3 loop gives up -- not when the loops end, 1.3 s later.
 *  Before: 'late 1300', two runs in two.
 */
static void
bugs8_sched14(void)
{
    static char out[65536];
    const char *probe = fixture("bugs8-sched14.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| fin go stop t0 t1 woke q |\n"
        "fin := Semaphore new. go := false. stop := false.\n"
        "[q := [woke := Time millisecondClockValue] forkAt: 2.\n"
        " [[stop] whileFalse: []] forkAt: 3.\n"
        " [[go] whileFalse: [].\n"
        "  t1 := Time millisecondClockValue.\n"
        "  [Time millisecondClockValue - t1 < 200] whileTrue: [].\n"
        "  t0 := Time millisecondClockValue. q priority: 5.\n"
        "  [stop] whileFalse: []] forkAt: 4.\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " go := true.\n"
        " (Delay forMilliseconds: 1500) wait.\n"
        " stop := true.\n"
        " (Delay forMilliseconds: 50) wait.\n"
        " fin signal] forkAt: 7.\n"
        "fin wait.\n"
        "^(woke notNil and: [woke - t0 < 500]) ifTrue: ['prompt'] "
        "ifFalse: ['late ', (woke ifNotNil: [:w | w - t0]) printString]\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL SCHED-14: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL SCHED-14: could not run the server\n");
    } else
        expect(out, "==> 'prompt'",
               "SCHED-14 a ready process raised above a busy worker runs");
}

/*
 *  Bugs08 OM-13.  A safepoint waited for every running worker to park, and
 *  an idle worker parked only at the poll after its tenth-of-a-millisecond
 *  sleep, so every become: on a quiet pool waited out the longest of the
 *  idle workers' remaining sleeps: about 100 microseconds each with eight
 *  workers, against 3 to 5 on one.  An idle worker is parked for the whole
 *  of its sleep now.  Eight workers, the driver's the only busy one,
 *  20,000 become:s, under 500 ms.  After: 70 to 98 ms.  Before: 2,080 and
 *  2,147 ms.
 */
static void
bugs8_om13(void)
{
    static char out[65536];
    const char *probe = fixture("bugs8-om13.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| a b t |\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "a := Array new: 2. b := Array new: 3.\n"
        "t := Time millisecondsToRun: [20000 timesRepeat: [a become: b]].\n"
        "('  OM-13: 20,000 become: on an idle pool of eight took ', "
        "t printString, ' ms') displayNl.\n"
        "^t < 500\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-13: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 8, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-13: could not run the server\n");
    } else {
        if (strstr(out, "  OM-13: "))
            printf("%.*s\n", (int) strcspn(strstr(out, "  OM-13: "), "\n"),
                   strstr(out, "  OM-13: "));
        expect(out, "contentsOfEntireFile ==> true",
               "Bugs08 OM-13 a become: does not wait out idle workers' sleeps");
    }
}

/*
 *  Bugs08 OM-1: one server run of a probe on a small table, its answer and
 *  the pool's looked for, and the log handed back for counting.
 */
static int
bugs8_om1_run(const char *name, const char *text, unsigned workers,
              char *out, size_t len)
{
    const char *probe = fixture(name);
    char        batch[1024];
    char        command[2048];
    int         status = -1;

    if (write_file(probe, text) != 0)
        return -1;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    if (write_file(BATCH, batch) == 0) {
        snprintf(command, sizeof command,
                 "ST_GC_LOG=1 ST_MAX_OBJECTS=1048576 " ST_TEST_TIMEOUT
                 " -k 2 " SERVE_SECONDS " %s -serve %s -workers %u "
                 "\"$(cat %s)\" 2>&1",
                 st2026, IMAGE, workers, BATCH);
        status = run(command, out, len);
    }
    unlink(probe);
    return status;
}

/*
 *  Bugs08 OM-1.  While one process's OutOfMemory handler ran, every other
 *  process that needed a fresh entry past the ceiling collected and took
 *  one entry from what the collection's magazine hand-back had put on the
 *  chain: a whole-table collection every few allocations, nobody told,
 *  and a handler whose work takes 60 ms alone not finished in 110 s.  A
 *  process with no lift that finds what is alive still at the ceiling
 *  after its one collection is told now, with a lift of its own.
 *
 *  First that.  Three requests are inside their on:do: before P1 runs
 *  away -- under this rule a process that may need room beside a runaway
 *  has its handler in place first -- and run away when P1 is told, while
 *  P1's handler makes 20,000 printStrings.  They report once P1 has
 *  returned.  The answers were the same before, only later; what moved is
 *  the handler's work, 0.21 s alone: 0.35 s in the handler now, 6.9 s
 *  before (the audit's shape, 5,000 printStrings, took 28 s here and did
 *  not finish there).  The collections are counted as well: 26 now, each
 *  request paying one, and 170 before.
 *
 *  Then a process that ENDS beside a runaway.  It is refused the context
 *  for the terminateActive its newProcess block ends with, told, has no
 *  handler of its own out there, and the report answered nil: the block
 *  returned off the bottom of its stack, which stopped its worker and so
 *  the pool -- no answer, `the image stopped on its own'.  Before this
 *  finding the retry nearly always found it an entry; told now, it has to
 *  end some other way, and ends alone.  The probe drains what the
 *  collection put back on the chain with stores that make no context, so
 *  the waiter's terminateActive finds nothing to reuse.
 */
static void
bugs8_om1(void)
{
    static char out[65536];
    int         status;
    unsigned    collections;

    status = bugs8_om1_run("bugs8-om1-handler.st",
        "| a done r lock fin work answers go released base t |\n"
        "answers := OrderedCollection new.\n"
        "work := [:k | 1 to: k do: [:i | i printString]].\n"
        "base := Time millisecondsToRun: [work value: 20000].\n"
        "go := Semaphore new. released := Semaphore new.\n"
        "done := Semaphore new. fin := Semaphore new.\n"
        "lock := Semaphore forMutualExclusion.\n"
        "1 to: 3 do: [:k | [| rr b | rr := [go wait. "
        "b := OrderedCollection new. [b add: (Array new: 1)] repeat] "
        "on: OutOfMemory do: [:e | b := nil. e return: #told]. "
        "released wait. lock critical: [answers add: rr]. "
        "fin signal] fork].\n"
        "[r := [a := OrderedCollection new. [a add: (Array new: 1)] repeat] "
        "on: OutOfMemory do: [:e | 3 timesRepeat: [go signal]. "
        "t := Time millisecondsToRun: [work value: 20000]. a := nil. "
        "e return: #caught]. 3 timesRepeat: [released signal]. "
        "done signal] fork.\n"
        "done wait.\n"
        "3 timesRepeat: [fin wait].\n"
        "('  OM-1: the handler''s work took ', t printString, ' ms, ', "
        "base printString, ' ms alone') displayNl.\n"
        "^{r. answers asArray}\n",
        4, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-1: could not run the server\n");
    } else {
        collections = om_collections_logged(out);
        if (strstr(out, "  OM-1: "))
            printf("%.*s, %u collections\n",
                   (int) strcspn(strstr(out, "  OM-1: "), "\n"),
                   strstr(out, "  OM-1: "), collections);
        /*
         *  The handler's time is printed and not compared.  It was held
         *  to `base * 5 + 2000' ms, and that is the collection count in
         *  other units: each whole-table collection stalls the handler
         *  about 40 ms on top of the ~235 its printStrings take alone, so
         *  the bound was crossed at about 73 collections, below the 85
         *  allowed for them -- and a run on four CPUs beside a build made
         *  78 and answered false, 3,352 ms against 3,155 (Bugs09 TESTS-1).
         *  The count is the fault's signature, and it is checked below.
         */
        expect(out, "==> (caught (told told told ) )",
               "Bugs08 OM-1 the others are told while a handler runs");
        expect(out, "3 + 4 ==> 7", "Bugs08 OM-1 the pool carried on");
        /*
         *  The bound is set against the 170 the fault made, not as a
         *  margin over the 26 an idle machine makes: how many collections
         *  the three runaways pay depends on how far each gets while P1's
         *  handler runs, which is scheduling.  47 was seen once beside a
         *  full build, and 45 failed it (Bugs08 TESTS-7); restricted to
         *  four CPUs, sixteen runs spread from 13 to 78, which 85 left a
         *  margin of seven for (Bugs09 TESTS-1).  120 is as far under the
         *  fault's 170 as it is over that 78, and the fault's count only
         *  grows with load -- each collection it paid made the handler
         *  slower, and a slower handler let the runaways pay more.
         */
        ++st_test_checks;
        if (collections > 120) {
            ++st_test_failures;
            printf("  FAIL Bugs08 OM-1: %u collections, want 120 or fewer\n",
                   collections);
        }
    }

    status = bugs8_om1_run("bugs8-om1-end.st",
        "| told hold go k gone t arr |\n"
        "told := Semaphore new. hold := Semaphore new. go := Semaphore new.\n"
        "gone := false.\n"
        "k := OrderedCollection new: 100000. arr := Array new: 50000.\n"
        "[go wait] fork.\n"
        "[ | a | a := OrderedCollection new: 1100000.\n"
        "  [[a add: (Array new: 1)] repeat] on: OutOfMemory do: "
        "[:e | told signal. hold wait. a := nil]. gone := true] fork.\n"
        "[told wait. [k add: (Array new: 1)] repeat] on: OutOfMemory do: "
        "[:e |\n"
        "  1 to: 50000 do: [:i | arr at: i put: (Array new: 1)].\n"
        "  go signal.\n"
        "  t := Time millisecondClockValue.\n"
        "  [Time millisecondClockValue - t < 500] "
        "whileTrue: [Processor yield].\n"
        "  k := nil. arr := nil. hold signal.\n"
        "  t := Time millisecondClockValue.\n"
        "  [gone or: [Time millisecondClockValue - t > 5000]] "
        "whileFalse: [Processor yield].\n"
        "  e return: nil].\n"
        "^gone\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-1: could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> true",
               "Bugs08 OM-1 a process ending beside a runaway ends alone");
        expect(out, "3 + 4 ==> 7",
               "Bugs08 OM-1 the pool outlived a process refused its end");
    }
}

/*
 *  Bugs08 OM-16.  OM-1 told a process with no lift after one collection
 *  that left what is alive at the ceiling, and left the FIRST runaway --
 *  the one the reserve is lifted for -- on the old loop: a whole-table
 *  collection that freed what its own churn had used, a retry, and back,
 *  twenty times at ST_MAX_OBJECTS=1048576 before it was told.  One
 *  runaway alone, on two workers; it is told after one collection at the
 *  ceiling now, beside the few the table's growth to it takes.
 */
static void
bugs8_om16(void)
{
    static char out[65536];
    int         status;
    unsigned    collections;

    status = bugs8_om1_run("bugs8-om16.st",
        "| a r |\n"
        "r := [a := OrderedCollection new. [a add: (Array new: 1)] repeat]\n"
        "  on: OutOfMemory do: [:e | a := nil. e return: #caught].\n"
        "^r\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-16: could not run the server\n");
    } else {
        collections = om_collections_logged(out);
        printf("  OM-16: a lone runaway was told after %u collections\n",
               collections);
        expect(out, "contentsOfEntireFile ==> caught",
               "Bugs08 OM-16 the runaway is told");
        expect(out, "3 + 4 ==> 7", "Bugs08 OM-16 the pool carried on");
        ++st_test_checks;
        if (collections > 12) {
            ++st_test_failures;
            printf("  FAIL Bugs08 OM-16: %u collections, want 12 or fewer\n",
                   collections);
        }
    }
}

/*
 *  Bugs09 OM-2: the runaway BESIDE one that has been told.  OM-16's slack
 *  went to the first runaway's test alone; the test for a process holding
 *  no lift while another holds one asked for what is alive at the ceiling
 *  exactly, so a second runaway started while the first sat in its
 *  handler collected again and again, each collection freeing what its
 *  own churn had used: 77 collections between the two being told in the
 *  audit, 22 to 105 here, and up to four seconds.  Giving that test the
 *  slack told B after a collection or two, and told every bystander that
 *  needed room during a holder's handler as well -- Bugs07 X-7's main
 *  process among them -- so it was taken back.  Within the slack, B is
 *  told now for what it has kept since the reserve was raised, at least
 *  the room left and at least 64 entries (kept_record in om_mt.c), which
 *  a bystander does not keep: 6 to 8 collections here.  The collections
 *  are counted between A's report and B's, and held to 15, under the 22
 *  the fault never went below.
 *
 *  A's handler starts B and B's lets A go, so that nothing else needs
 *  room meanwhile: this process waits in aDone the whole time.  A third
 *  process that asks for room while A holds the table full is told as
 *  well, as OM-1 has it.  And then this process needs room, once both
 *  handlers have returned, and is not told.  A's runaway outlived the
 *  first collections after its handler returned, held by A's Process
 *  until A ended -- its suspendedContext named the handler's frame A had
 *  waited in, until Bugs10 SIDE-47 (bugs10_side47); the collection that
 *  found no holder left re-armed the reserve with the table a few dozen
 *  entries short of the ceiling, and the first process to need room was
 *  told by the test for a table with no lift held -- ERR OutOfMemory in
 *  two runs of four.  The reserve stays raised until a collection finds
 *  a slack's worth of room now (OM_rearm_table_reserve).  Before:
 *  `(A B told )' or ERR, and 22 to 30 collections.
 */
static void
bugs9_om2(void)
{
    static char out[65536];
    int         status;
    unsigned    collections = 0;
    const char *a;
    const char *b;
    const char *p;

    status = bugs8_om1_run("bugs9-om2.st",
        "| hold aDone bDone resA resB runB |\n"
        "hold := Semaphore new. aDone := Semaphore new.\n"
        "bDone := Semaphore new.\n"
        "runB := [ | b | resB := [b := OrderedCollection new.\n"
        "      [b add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e |\n"
        "      nil reportOnStandardError: 'OM-2 MARK B'. b := nil.\n"
        "      hold signal. e return: #B]. bDone signal].\n"
        "[ | a | resA := [a := OrderedCollection new.\n"
        "      [a add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e |\n"
        "      nil reportOnStandardError: 'OM-2 MARK A'. runB fork.\n"
        "      hold wait. a := nil. e return: #A]. aDone signal] fork.\n"
        "aDone wait. bDone wait.\n"
        "^{resA. resB. [(1 to: 2000) collect: [:i | Array new: 1]. #fine]\n"
        "    on: OutOfMemory do: [:e | e return: #told]}\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL OM-2: could not run the server\n");
        return;
    }
    a = strstr(out, "OM-2 MARK A");
    b = a ? strstr(a, "OM-2 MARK B") : NULL;
    ++st_test_checks;
    if (!a || !b) {
        ++st_test_failures;
        printf("  FAIL Bugs09 OM-2: the two reports are missing\n");
        return;
    }
    for (p = a; (p = strstr(p, "  gc #")) != NULL && p < b; p += 6)
        ++collections;
    printf("  OM-2: the second runaway was told after %u collections\n",
           collections);
    expect(out, "==> (A B fine )",
           "Bugs09 OM-2 a process needing room after both handlers is not told");
    ++st_test_checks;
    if (collections > 15) {
        ++st_test_failures;
        printf("  FAIL Bugs09 OM-2: the second runaway was told after %u "
               "collections, want 15 or fewer\n", collections);
    }
}

/*
 *  Bugs10 KERNB-5.  Under the pharo-collections and pharo-weak profiles a
 *  method removal ended in Pharo's `self copyFrom: copy', atomic on
 *  Pharo's VM and here a Smalltalk loop storing a field at a time, so a
 *  lookup on another worker read the selectors of one layout beside the
 *  methods of the other: a selector nobody was removing ran another's
 *  method, or was not understood.  lib/Collections-Compat finishes the
 *  removal with become: now, as 1983's MethodDictionary does.  One
 *  process removes a random one of 22 methods and puts it back for three
 *  seconds; three others perform all 22 and count an answer that is
 *  another method's, and a doesNotUnderstand: for a selector that was
 *  not the one being removed.  Before: thousands of each.
 */
static void
bugs10_kernb5(void)
{
    static char out[65536];
    const char *image = fixture("bugs10-kernb5.im");
    const char *setup = fixture("bugs10-kernb5-setup.st");
    const char *race = fixture("bugs10-kernb5-race.st");
    char        command[2048];
    char        batch[2048];
    char        changes[1024];
    int         status;

    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-collections.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, image);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-5: cannot build the pharo-collections "
               "image (exit %d)\n", status);
        return;
    }
    if (write_file(setup,
            "| c | c := Object subclass: #Kernb5Probe instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
            "1 to: 22 do: [:i | c compile: 'k', i printString, ' ^', "
            "i printString classified: 'x'].\n"
            "c compile: 'doesNotUnderstand: aMessage ^#dnu' classified: 'x'.\n"
            "Smalltalk at: #Kernb5State put: (Array with: false with: 0 with: 0).\n"
            "^c selectors size\n") != 0
     || write_file(race,
            "| st sels meths wrong spurious done lock t0 r |\n"
            "st := Kernb5State. done := Semaphore new. lock := Mutex new.\n"
            "wrong := 0. spurious := 0.\n"
            "sels := (1 to: 22) collect: [:i | ('k', i printString) asSymbol].\n"
            "meths := sels collect: [:s | Kernb5Probe compiledMethodAt: s].\n"
            "1 to: 3 do: [:w | [ | o myWrong mySpur |\n"
            "  o := Kernb5Probe new. myWrong := 0. mySpur := 0.\n"
            "  [st at: 1] whileFalse: [1 to: 22 do: [:i | | s1 r1 res |\n"
            "    s1 := st at: 2. r1 := st at: 3.\n"
            "    res := o perform: (sels at: i).\n"
            "    res = i ifFalse: [res == #dnu\n"
            "      ifTrue: [(s1 = (st at: 2) and: [r1 ~= i]) ifTrue: [mySpur := mySpur + 1]]\n"
            "      ifFalse: [myWrong := myWrong + 1]]]].\n"
            "  lock critical: [wrong := wrong + myWrong. spurious := spurious + mySpur].\n"
            "  done signal] fork].\n"
            "r := 99. t0 := Time millisecondClockValue.\n"
            "[Time millisecondClockValue - t0 < 3000] whileTrue: [ | i |\n"
            "  r := (r * 1103515245 + 12345) \\\\ 2147483648.\n"
            "  i := 1 + (r // 65536 \\\\ 22).\n"
            "  st at: 3 put: i. st at: 2 put: (st at: 2) + 1.\n"
            "  Kernb5Probe removeSelector: (sels at: i).\n"
            "  Kernb5Probe addSelector: (sels at: i) withMethod: (meths at: i).\n"
            "  st at: 2 put: (st at: 2) + 1. st at: 3 put: 0].\n"
            "st at: 1 put: true. 3 timesRepeat: [done wait].\n"
            "^{wrong. spurious. (1 to: 22) allSatisfy: [:i | "
            "(Kernb5Probe new perform: (sels at: i)) = i]}\n") != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-5: cannot write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, race);
    if (write_file(BATCH, batch) != 0)
        return;
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
             "-serve %s -workers 4 \"$(cat %s)\" 2>&1", st2026, image, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-5: could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> 23",
               "Bugs10 KERNB-5 the probe class has its 23 methods");
        expect(out, "==> (0 0 true )",
               "Bugs10 KERNB-5 a lookup never sees half a removal");
    }
    snprintf(changes, sizeof changes, "%s.changes", image);
    unlink(changes);
    unlink(image);
    unlink(setup);
    unlink(race);
}

/*
 *  Bugs10 NET-12.  The dispatcher gives every service call a pooled
 *  connection for as long as its method runs, and the demo's
 *  OllamaQuery>>ask, which never uses the database, held one for the
 *  whole of the model's answer: eight questions outstanding took the
 *  demo's eight, and Login, the CRUD screen and addNumbers were each
 *  refused after thirty seconds.  OllamaQuery gives the connection back
 *  before it asks.  The demo's back end on a pool of one, an Ollama that
 *  accepts and never answers, an ask in flight, and then addNumbers, which
 *  must answer 7 within five seconds.  Skipped where there is no SQLITE3
 *  driver.  Before: the addNumbers call timed out after thirty seconds,
 *  waiting behind the ask for the one connection.
 */
static void
bugs10_net12(void)
{
    static char out[65536];
    const char *dbfile = fixture("bugs10-net12.db");
    const char *setup = fixture("bugs10-net12-setup.st");
    const char *probe = fixture("bugs10-net12.st");
    char        text[4096];
    char        batch[2048];
    int         status;

    unlink(dbfile);
    snprintf(text, sizeof text,
            "| c server mock held |\n"
            "c := [DbConnection open: 'DRIVER=SQLITE3;Database=%s;'] on: Error do: [:e | nil].\n"
            "c isNil ifTrue: [Smalltalk at: #Bugs10Net12 put: nil. ^'no sqlite driver']. c close.\n"
            "mock := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 8.\n"
            "held := OrderedCollection new.\n"
            "[[[held add: mock accept] repeat] on: Error do: [:e | nil]] fork.\n"
            "server := RestServer new port: 0; bindAddress: '127.0.0.1';\n"
            "  backendDirectory: 'demo/backend'; database: 'DRIVER=SQLITE3;Database=%s;';\n"
            "  connectionPoolSize: 1; requireAuthentication: false; name: 'net12'; yourself.\n"
            "server environmentAt: 'OllamaUrl' put: 'http://127.0.0.1:', mock localPort printString.\n"
            "server start.\n"
            "Smalltalk at: #Bugs10Net12 put: (Array with: server with: mock with: held).\n"
            "^'set up'\n", dbfile, dbfile);
    if (write_file(setup, text) != 0
     || write_file(probe,
            "| server mock held url call r t0 |\n"
            "Bugs10Net12 isNil ifTrue: [^'no sqlite driver'].\n"
            "server := Bugs10Net12 at: 1. mock := Bugs10Net12 at: 2. held := Bugs10Net12 at: 3.\n"
            "url := 'http://127.0.0.1:', server port printString, '/rest'.\n"
            "call := [:cls :m :rest | (HttpClient new post: url\n"
            "  body: '{\"_class\":\"services.', cls, '\",\"_method\":\"', m, '\"', rest, '}'\n"
            "  contentType: 'application/json') json].\n"
            "[call value: 'OllamaQuery' value: 'ask' value: ',\"model\":\"m\",\"prompt\":\"hi\"'] fork.\n"
            "(Delay forMilliseconds: 500) wait.\n"
            "t0 := Time millisecondClockValue.\n"
            "r := [call value: 'MyService' value: 'addNumbers' value: ',\"num1\":3,\"num2\":4']\n"
            "  on: Error do: [:e | e return: nil].\n"
            "r := r isNil ifTrue: [{#refused}] ifFalse: [{r at: '_Success'. r at: 'num3' ifAbsent: [nil].\n"
            "  Time millisecondClockValue - t0 < 5000. held notEmpty}].\n"
            "mock close. held do: [:s | s close].\n"
            "server stop. Smalltalk removeKey: #Bugs10Net12.\n"
            "^r\n") != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 NET-12: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver'"))
        printf("  skipped Bugs10 NET-12: no SQLITE3 driver\n");
    else
        expect(out, "==> (true 7 true true )",
               "Bugs10 NET-12 a request is served while an Ollama ask waits");
    unlink(setup);
    unlink(probe);
    unlink(dbfile);
}

/*
 *  Bugs10 KERNB-4.  Pharo's Announcer kept suspendedCount, the prevented
 *  set and the stored announcements right only because no process of its
 *  own priority ran between a read and the store after it: eight workers
 *  making balanced suspendAllWhile: calls left the count at 79, so every
 *  later announce: went to nobody, and prevent:during: put back a set
 *  taken before another worker's prevention began, which left that class
 *  prevented for good.  The three are changed under a Mutex of the
 *  announcer's own now (a local edit, pharo/Announcements-Core/
 *  PROVENANCE.md).  The real Announcer is the pharo-announcements
 *  profile's, so that image is built here.  Before: (99 0 0 1 ) or
 *  thereabouts -- the count well above zero, nothing delivered after, and
 *  the class still prevented.
 */
static void
bugs10_kernb4(void)
{
    static char out[65536];
    const char *image = fixture("bugs10-kernb4.im");
    const char *setup = fixture("bugs10-kernb4-setup.st");
    const char *race = fixture("bugs10-kernb4-race.st");
    char        command[2048];
    char        batch[2048];
    char        changes[1024];
    int         status;

    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-announcements.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, image);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-4: cannot build the pharo-announcements "
               "image (exit %d)\n", status);
        return;
    }
    if (write_file(setup,
            "Object subclass: #Kernb4Sub instanceVariableNames: 'n' "
            "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
            "Kernb4Sub compile: 'got: a n := (n ifNil: [0]) + 1' classified: 'x'.\n"
            "Kernb4Sub compile: 'n ^n ifNil: [0]' classified: 'x'.\n"
            "Announcement subclass: #Kernb4Ann instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
            "^Kernb4Sub selectors size\n") != 0
     || write_file(race,
            "| a done s r |\n"
            "r := OrderedCollection new. a := Announcer new. done := Semaphore new.\n"
            "1 to: 8 do: [:w | [5000 timesRepeat: [a suspendAllWhile: [nil]]. "
            "done signal] fork].\n"
            "8 timesRepeat: [done wait].\n"
            "r add: a suspendedCount.\n"
            "s := Kernb4Sub new. a when: Kernb4Ann send: #got: to: s. "
            "a announce: Kernb4Ann new. r add: s n.\n"
            "a := Announcer new.\n"
            "1 to: 8 do: [:w | [2000 timesRepeat: [a prevent: Kernb4Ann during: [nil]]. "
            "done signal] fork].\n"
            "8 timesRepeat: [done wait].\n"
            "s := Kernb4Sub new. a when: Kernb4Ann send: #got: to: s. "
            "a announce: Kernb4Ann new. r add: s n; add: a preventedAnnouncements size.\n"
            "^r asArray\n") != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-4: cannot write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, race);
    if (write_file(BATCH, batch) != 0)
        return;
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
             "-serve %s -workers 8 \"$(cat %s)\" 2>&1", st2026, image, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-4: could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> 2",
               "Bugs10 KERNB-4 the probe subscriber has its two methods");
        expect(out, "==> (0 1 1 0 )",
               "Bugs10 KERNB-4 balanced suspensions and preventions leave "
               "the announcer as it was");
    }
    snprintf(changes, sizeof changes, "%s.changes", image);
    unlink(changes);
    unlink(image);
    unlink(setup);
    unlink(race);
}

/*
 *  Bugs10 KERNB-11.  A compile that failed on an unknown name put `name ->
 *  nil' into Undeclared without asking Smalltalk, which another worker
 *  may have given the name since the compile looked: two bindings for one
 *  name, and the next removeKey: handed the real one to Undeclared's add:,
 *  which kept the stale one and dropped it -- every method compiled in the
 *  race then answered nil through any later declaration.  The store asks
 *  Smalltalk and Undeclared under the globals lock now, and removeKey:
 *  drops a stale entry before it files the binding.  Two hundred rounds of
 *  a compile racing `Smalltalk at:put:' of the name it uses, each then
 *  removed and declared again; the answer is (rounds that left the name
 *  in Undeclared, methods that did not answer the new value).  Before:
 *  about (180 180 ).
 */
static void
bugs10_kernb11(void)
{
    static char out[65536];
    const char *setup = fixture("bugs10-kernb11-setup.st");
    const char *race = fixture("bugs10-kernb11-race.st");
    char        batch[2048];
    int         status;

    if (write_file(setup,
            "Object subclass: #Kb11Probe instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Kb11Probe'.\n"
            "^Kb11Probe printString\n") != 0
     || write_file(race,
            "| stale wrong r next |\n"
            "stale := 0. wrong := 0. r := 12345.\n"
            "next := [r := (r * 1103515245 + 12345) \\\\ 2147483648. r // 65536].\n"
            "1 to: 200 do: [:i | | go done name sel k sym |\n"
            "  go := Semaphore new. done := Semaphore new.\n"
            "  name := 'Kb11G', i printString. sel := ('kb11a', i printString) asSymbol.\n"
            "  k := next value \\\\ 3000.\n"
            "  [go wait. Kb11Probe compile: sel, ' ^', name classified: 'x'. done signal] fork.\n"
            "  [go wait. 1 to: k do: [:j | j * j]. Smalltalk at: name asSymbol put: i.\n"
            "    done signal] fork.\n"
            "  go signal; signal. done wait; wait.\n"
            "  sym := name asSymbol.\n"
            "  (Undeclared includesKey: sym) ifTrue: [stale := stale + 1].\n"
            "  Smalltalk removeKey: sym. Smalltalk at: sym put: 1000 + i.\n"
            "  (Kb11Probe new perform: sel) = (1000 + i) ifFalse: [wrong := wrong + 1]].\n"
            "^Array with: stale with: wrong\n") != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, race);
    status = serve(batch, 8, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-11: could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> 'Kb11Probe'",
               "Bugs10 KERNB-11 the probe class is defined");
        expect(out, "contentsOfEntireFile ==> (0 0 )",
               "Bugs10 KERNB-11 a compile racing a declaration leaves one "
               "binding, and its method sees the name declared again");
    }
    unlink(setup);
    unlink(race);
}

/*
 *  Bugs10 KERNB-12.  The C compiler looked a global up in Smalltalk and
 *  then in Undeclared with no lock, and a class definition moves a name
 *  from Undeclared into Smalltalk -- add, then remove -- under the globals
 *  lock: read between the two, the name was in neither, and a compile
 *  that had just declared it failed again on it and gave up with
 *  `undeclared variable', the method not installed.  The compile holds
 *  the globals lock now.  Two hundred rounds of a compile racing the
 *  definition of the class it names, with the name new and with it
 *  interned first; the answer is (compiles refused, methods that did not
 *  answer the class defined again after removeFromSystem).  Before: (3 3 )
 *  to (6 6 ).
 */
static void
bugs10_kernb12(void)
{
    static char out[65536];
    const char *setup = fixture("bugs10-kernb12-setup.st");
    const char *race = fixture("bugs10-kernb12-race.st");
    char        batch[2048];
    int         status;

    if (write_file(setup,
            "Object subclass: #Kb12Probe instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Kb12Probe'.\n"
            "^Kb12Probe printString\n") != 0
     || write_file(race,
            "| refused wrong r next |\n"
            "refused := 0. wrong := 0. r := 12345.\n"
            "next := [r := (r * 1103515245 + 12345) \\\\ 2147483648. r // 65536].\n"
            "#(1 2) do: [:mode | 1 to: 200 do: [:i | | go done name sym sel k cls |\n"
            "  go := Semaphore new. done := Semaphore new.\n"
            "  name := 'Kb12C', mode printString, '_', i printString.\n"
            "  sel := ('kb12g', mode printString, '_', i printString) asSymbol.\n"
            "  mode = 2 ifTrue: [name asSymbol].\n"
            "  k := next value \\\\ 300.\n"
            "  [go wait. [Kb12Probe compile: sel, ' ^', name classified: 'x']\n"
            "    on: Error do: [:e | refused := refused + 1. e return: nil]. done signal] fork.\n"
            "  [go wait. 1 to: k do: [:j | j * j].\n"
            "    Object subclass: name asSymbol instanceVariableNames: '' classVariableNames: ''\n"
            "      poolDictionaries: '' category: 'Kb12Probe'.\n"
            "    done signal] fork.\n"
            "  go signal; signal. done wait; wait.\n"
            "  sym := name asSymbol.\n"
            "  (Smalltalk at: sym) removeFromSystem.\n"
            "  cls := Object subclass: sym instanceVariableNames: '' classVariableNames: ''\n"
            "    poolDictionaries: '' category: 'Kb12Probe'.\n"
            "  ([Kb12Probe new perform: sel] on: Error do: [:e | e return: #noMethod]) == cls\n"
            "    ifFalse: [wrong := wrong + 1]]].\n"
            "^Array with: refused with: wrong\n") != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, race);
    status = serve(batch, 8, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-12: could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> 'Kb12Probe'",
               "Bugs10 KERNB-12 the probe class is defined");
        expect(out, "contentsOfEntireFile ==> (0 0 )",
               "Bugs10 KERNB-12 a compile racing the definition of the class "
               "it names is never refused, and its method sees the class");
    }
    unlink(setup);
    unlink(race);
}

/*
 *  Bugs10 NET-13.  DbRecord>>insert checks its column names against the
 *  catalogue, and on a connection that had not been asked about the table
 *  yet that read ran inside the transaction the INSERT then wrote in: on
 *  SQLite each of two first inserts on two connections held SHARED from
 *  the read and wanted to write, and one was refused `database is locked'
 *  after the busy timeout -- two users of the demo pressing Add at once.
 *  A catalogue read made before the transaction has run a statement now
 *  ends that transaction when it is done.  Connection A inserts and holds
 *  its write uncommitted; B's first insert, on a worker of its own, must
 *  wait for A's commit and then succeed.  The answer is (B's outcome, rows
 *  in the table).  Before: ('the statement would not execute: SQLExecute:
 *  [HY000] [SQLite]database is locked (5)' 1 ).
 */
static void
bugs10_net13(void)
{
    static char out[65536];
    const char *dbfile = fixture("bugs10-net13.db");
    const char *probe = fixture("bugs10-net13.st");
    char        text[4096];
    char        batch[2048];
    int         status;

    unlink(dbfile);
    snprintf(text, sizeof text,
            "| cs a b r done n |\n"
            "cs := 'DRIVER=SQLITE3;Database=%s;Timeout=5000;'.\n"
            "a := [DbConnection open: cs] on: Error do: [:e | nil].\n"
            "a isNil ifTrue: [^'no sqlite driver'].\n"
            "a execute: 'CREATE TABLE t (x INTEGER)'. a commit. a close.\n"
            "a := DbConnection open: cs. b := DbConnection open: cs.\n"
            "(a newRecord: 't') at: 'x' put: 1; insert.\n"
            "done := Semaphore new.\n"
            "[r := [(b newRecord: 't') at: 'x' put: 2; insert. b commit. #ok]\n"
            "    on: Error do: [:e | [b rollback] on: Error do: [:x | nil]. e messageText].\n"
            "  done signal] fork.\n"
            "(Delay forMilliseconds: 300) wait.\n"
            "a commit. done wait.\n"
            "n := (a fetchAll: 'SELECT x FROM t') size.\n"
            "a close. b close.\n"
            "^Array with: r with: n\n", dbfile);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 4, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 NET-13: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver'"))
        printf("  skipped Bugs10 NET-13: no SQLITE3 driver\n");
    else
        expect(out, "==> (ok 2 )",
               "Bugs10 NET-13 a second connection's first insert waits for "
               "the first one's commit, and is not refused");
    unlink(probe);
    unlink(dbfile);
}

/*
 *  Bugs10 FILES-8.  tableExists: and columnsOf: handed the table's name to
 *  SQLTables and SQLColumns, whose table argument is a search pattern, so
 *  `_' in it matched any character: tableExists: 'user_log' answered true
 *  where only userslog existed, columnsOf: 'a_b' answered a_b's columns
 *  and axb's together, and DbRecord>>checkColumns: let axb's column y into
 *  an INSERT into a_b for the database to refuse.  The answer is
 *  (tableExists: 'user_log', of '%', of 'A_B', a_b's columns, user_log's
 *  column count, and what checkColumns: says of y in a_b and of a record of
 *  user_log).  Before: (true true true ('ID' 'X' 'Y' 'Z' ) 2 'the statement
 *  would not execute: ... table a_b has no column named Y (1)' 'the
 *  statement would not execute: ... no such table: user_log (1)' ).
 */
static void
bugs10_files8(void)
{
    static char out[65536];
    const char *dbfile = fixture("bugs10-files8.db");
    const char *probe = fixture("bugs10-files8.st");
    char        text[4096];
    char        batch[2048];
    int         status;

    unlink(dbfile);
    snprintf(text, sizeof text,
            "| db r e1 e2 |\n"
            "db := [DbConnection open: 'DRIVER=SQLITE3;Database=%s;']\n"
            "    on: Error do: [:e | nil].\n"
            "db isNil ifTrue: [^'no sqlite driver'].\n"
            "db executeImmediate: 'create table userslog (id integer primary key, "
            "other_col varchar(10))'.\n"
            "db executeImmediate: 'create table a_b (id integer primary key, "
            "x varchar(10))'.\n"
            "db executeImmediate: 'create table axb (id integer primary key, "
            "y varchar(10), z integer)'.\n"
            "db commit.\n"
            "r := Array new: 5.\n"
            "r at: 1 put: (db tableExists: 'user_log');\n"
            "  at: 2 put: (db tableExists: '%%');\n"
            "  at: 3 put: (db tableExists: 'A_B');\n"
            "  at: 4 put: (db columnsOf: 'a_b') keys asSortedCollection asArray;\n"
            "  at: 5 put: (db columnsOf: 'user_log') size.\n"
            "e1 := [(db newRecord: 'a_b') at: 'id' put: 1; at: 'y' put: 'v'; insert.\n"
            "    'inserted'] on: Error do: [:e | e messageText].\n"
            "e2 := [(db newRecord: 'user_log') at: 'id' put: 1; insert.\n"
            "    'inserted'] on: Error do: [:e | e messageText].\n"
            "db close.\n"
            "^r , (Array with: e1 with: e2)\n", dbfile);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-8: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver'"))
        printf("  skipped Bugs10 FILES-8: no SQLITE3 driver\n");
    else
        expect(out, "==> (false false true ('ID' 'X' ) 0 "
               "'table a_b has no column named ''Y''' "
               "'there is no table named ''user_log''' )",
               "Bugs10 FILES-8 a table's name is not a pattern to "
               "tableExists: and columnsOf:");
    unlink(probe);
    unlink(dbfile);
}

/*
 *  Bugs10 FILES-10.  snapshotAs: copied the changes file under the sources
 *  lock and let it go when the copy was done, before primitive 97 wrote
 *  the image, so a compile on another worker that had waited for the lock
 *  wrote its chunk into the live file and installed its method in the
 *  window: the saved image held a method pointing past the end of the
 *  copy, and every start of it said the changes file was short.  The lock
 *  is now held from the copy through primitive 97.  A 3 MB chunk makes the
 *  copy long enough for a compile loop on another worker to be waiting
 *  when it ends; the saved image, resumed, reads every method's source
 *  back.  Before: 'unreadable 1' and `the image was saved with N'.
 */
static void
bugs10_files10(void)
{
    static char out[65536];
    const char *prefix = fixture("bugs10-files10");
    const char *probe = fixture("bugs10-files10.st");
    char        text[4096];
    char        batch[2048];
    char        image[1024];
    char        changes[1024];
    char        saving[1100];
    char        command[2048];
    int         status;

    snprintf(image, sizeof image, "%s.im", prefix);
    snprintf(changes, sizeof changes, "%s.changes", prefix);
    snprintf(saving, sizeof saving, "%s.changes.saving", prefix);
    unlink(image);
    unlink(changes);
    unlink(saving);
    snprintf(text, sizeof text,
        "| bad n |\n"
        "Smalltalk at: #B10F10N put: 0.\n"
        "Smalltalk at: #B10F10Stop put: false.\n"
        "Smalltalk logChange: '\"', (String new: 3000000 withAll: $x), '\"'.\n"
        "[[Smalltalk at: #B10F10Stop] whileFalse: [| k |\n"
        "    k := (Smalltalk at: #B10F10N) + 1.\n"
        "    Object class compile: 'b10f10m', k printString, ' ^', k printString\n"
        "        classified: #probe.\n"
        "    Smalltalk at: #B10F10N put: k]] forkAt: Processor userBackgroundPriority.\n"
        "(Delay forMilliseconds: 400) wait.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "Smalltalk at: #B10F10Stop put: true.\n"
        "(Delay forMilliseconds: 200) wait.\n"
        "bad := 0. n := 0.\n"
        "1 to: (Smalltalk at: #B10F10N) do: [:k | | sel |\n"
        "    sel := ('b10f10m', k printString) asSymbol.\n"
        "    (Object class includesSelector: sel) ifTrue: [\n"
        "        n := n + 1.\n"
        "        ([(Object class compiledMethodAt: sel) getSource asString]\n"
        "            on: Error do: [:e | 'ERR'])\n"
        "          = ('b10f10m', k printString, ' ^', k printString)\n"
        "            ifFalse: [bad := bad + 1]]].\n"
        "^'compiled ', (n > 0) printString, ' unreadable ', bad printString\n",
        prefix);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 3, out, sizeof out);
    ++st_test_checks;
    if (status < 0 || access(image, R_OK) != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-10: the snapshot was not written\n");
    } else {
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                 " %s -serve %s -workers 3 2>&1",
                 st2026, image);
        status = run(command, out, sizeof out);
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL Bugs10 FILES-10: could not run the saved image\n");
        } else {
            expect(out, "==> 'compiled true unreadable 0'",
                   "Bugs10 FILES-10 every method compiled beside a snapshot "
                   "reads its source in the saved image");
            expect_absent(out, "and the image was saved",
                          "Bugs10 FILES-10 the saved image's changes file is "
                          "as long as the image says");
        }
    }
    unlink(probe);
    unlink(image);
    unlink(changes);
    unlink(saving);
}

/*
 *  Bugs10 FILES-11.  The file list's editor saved by writing over the file
 *  in place, so a save the system refused part way -- here a file-size
 *  limit, `ulimit -f' -- left the new text's head on the old text's tail.
 *  It now writes the text whole beside the file and renames it over the
 *  old one.  The file is opened through a symbolic link and is mode 0751:
 *  a refused 400,000-character accept leaves its 300,000 O's alone, and a
 *  small accept then saves through the link, which stays a link, into a
 *  file that keeps its mode and leaves no .part behind.  The answer is
 *  (the refused accept, whether the file was untouched, the small one).
 *  Before: ('refused' false 'saved' ), 102,400 new bytes over the old.
 */
static void
bugs10_files11(void)
{
    static char out[65536];
    const char *file = fixture("bugs10-files11.txt");
    const char *link = fixture("bugs10-files11-link.txt");
    const char *probe = fixture("bugs10-files11.st");
    const char *target;
    char        part[1100];
    char        text[4096];
    char        batch[2048];
    char        command[4096];
    char        contents[64];
    char       *big;
    struct stat st;
    FILE       *f;
    size_t      n;
    int         status;

    snprintf(part, sizeof part, "%s.part", file);
    unlink(file);
    unlink(link);
    unlink(part);
    big = malloc(300000);
    if (big == NULL)
        return;
    memset(big, 'O', 300000);
    f = fopen(file, "wb");
    if (f == NULL || fwrite(big, 1, 300000, f) != 300000) {
        if (f != NULL)
            fclose(f);
        free(big);
        printf("  FAIL Bugs10 FILES-11: could not write the file\n");
        ++st_test_failures;
        return;
    }
    fclose(f);
    free(big);
    /*
     *  The link names the file's own name: a link's target is read from
     *  the link's directory, and the fixture paths are relative to the
     *  directory the suite runs in, so `symlink(file, link)' made a link to
     *  build/mt/tests/build/mt/tests/..., which opened nothing.
     */
    target = strrchr(file, '/');
    target = target != NULL ? target + 1 : file;
    if (chmod(file, 0751) != 0 || symlink(target, link) != 0) {
        printf("  skipped Bugs10 FILES-11: no mode or symbolic link here\n");
        unlink(file);
        return;
    }
    snprintf(text, sizeof text,
        "| m r1 r2 f s ok |\n"
        "m := FileModel fileStream: (FileStream oldFileNamed: '%s').\n"
        "r1 := [m acceptText: (String new: 400000 withAll: $N) asText from: nil.\n"
        "    'saved'] on: Error do: [:e | 'refused'].\n"
        "f := FileStream oldFileNamed: '%s'. f readOnly.\n"
        "s := f contentsOfEntireFile. f close.\n"
        "ok := s size = 300000 and: [(s occurrencesOf: $O) = 300000].\n"
        "r2 := [m acceptText: 'a new text' asText from: nil. 'saved']\n"
        "    on: Error do: [:e | e messageText].\n"
        "^Array with: r1 with: ok with: r2\n", link, file);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    if (write_file(BATCH, batch) != 0)
        return;
    /*  The limit is on the server alone, in a shell of its own.  */
    snprintf(command, sizeof command,
             "(ulimit -f 100; " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 1 \"$(cat %s)\") 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-11: could not run the server\n");
    } else {
        expect(out, "==> ('refused' true 'saved' )",
               "Bugs10 FILES-11 a refused save leaves the file as it was");
        n = 0;
        f = fopen(file, "rb");
        if (f != NULL) {
            n = fread(contents, 1, sizeof contents - 1, f);
            fclose(f);
        }
        contents[n] = '\0';
        ++st_test_checks;
        if (strcmp(contents, "a new text") != 0
         || lstat(link, &st) != 0 || !S_ISLNK(st.st_mode)
         || stat(file, &st) != 0 || (st.st_mode & 07777) != 0751
         || access(part, F_OK) == 0) {
            ++st_test_failures;
            printf("  FAIL Bugs10 FILES-11: the save through the link "
                   "read \"%s\", or lost the link, the mode 0751 or the "
                   ".part file\n", contents);
        }
    }
    unlink(probe);
    unlink(link);
    unlink(file);
    unlink(part);
}

/*
 *  Bugs10 KERNB-12, class variables.  Dictionary>>declare:from:, which
 *  moves a class variable's binding out of Undeclared into the class pool
 *  -- addClassVarName: and a definition's classVariableNames: both come
 *  to it -- took it out of Undeclared under the globals lock and added it
 *  to the pool after letting the lock go.  A compile holds the lock across
 *  its look at the pool, Smalltalk and Undeclared, and one that looked
 *  between the two found the name in none of them, declared it again in
 *  Undeclared and bound its method to that: a variable the class's setter
 *  never set.  The move is one step under the lock now.  The window is a
 *  few instructions wide, so the probe class's pool is a Dictionary whose
 *  add: is slow -- a worker preempted there; two hundred rounds of a
 *  compile of a reader racing addClassVarName: of the name a setter
 *  already holds through Undeclared; the answer is (compiles refused,
 *  names left in Undeclared, readers that do not see the setter's value).
 *  Before: (0 96 72 ) and (0 109 81 ).
 */
static void
bugs10_kernb12_cvar(void)
{
    static char out[65536];
    const char *setup = fixture("bugs10-kernb12c-setup.st");
    const char *race = fixture("bugs10-kernb12c-race.st");
    char        batch[2048];
    int         status;

    if (write_file(setup,
            "Dictionary subclass: #Kb12cPool instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Kb12cProbe'.\n"
            "Kb12cPool compile: 'add: anAssociation 1 to: 20000 do: [:j | j * j]. "
            "^super add: anAssociation' classified: 'x'.\n"
            "Object subclass: #Kb12cProbe instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Kb12cProbe'.\n"
            "Kb12cProbe instVarAt: (Class allInstVarNames indexOf: 'classPool') "
            "put: Kb12cPool new.\n"
            "^Kb12cProbe classPool class printString\n") != 0
     || write_file(race,
            "| refused stale wrong r next |\n"
            "refused := 0. stale := 0. wrong := 0. r := 12345.\n"
            "next := [r := (r * 1103515245 + 12345) \\\\ 2147483648. r // 65536].\n"
            "1 to: 200 do: [:i | | go done name sym sel set k k2 |\n"
            "  go := Semaphore new. done := Semaphore new.\n"
            "  name := 'Kb12cV', i printString. sym := name asSymbol.\n"
            "  sel := ('kb12cg', i printString) asSymbol.\n"
            "  set := ('kb12cs', i printString, ':') asSymbol.\n"
            "  Kb12cProbe compile: set, ' x ', name, ' := x' classified: 'x'.\n"
            "  k := next value \\\\ 3000. k2 := next value \\\\ 3000.\n"
            "  [go wait. 1 to: k2 do: [:j | j * j]. [Kb12cProbe compile: sel, ' ^', name\n"
            "    classified: 'x'] on: Error do: [:e | refused := refused + 1. e return: nil].\n"
            "    done signal] fork.\n"
            "  [go wait. 1 to: k do: [:j | j * j]. Kb12cProbe addClassVarName: name.\n"
            "    done signal] fork.\n"
            "  go signal; signal. done wait; wait.\n"
            "  (Undeclared includesKey: sym) ifTrue: [stale := stale + 1. Undeclared removeKey: sym].\n"
            "  Kb12cProbe new perform: set with: i.\n"
            "  ([Kb12cProbe new perform: sel] on: Error do: [:e | e return: #noMethod]) = i\n"
            "    ifFalse: [wrong := wrong + 1]].\n"
            "^Array with: refused with: stale with: wrong\n") != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, race);
    status = serve(batch, 8, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 KERNB-12 (class variables): could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> 'Kb12cPool'",
               "Bugs10 KERNB-12 (class variables) the probe class is defined");
        expect(out, "contentsOfEntireFile ==> (0 0 0 )",
               "Bugs10 KERNB-12 (class variables) a compile racing the "
               "declaration of the class variable it names binds the class's");
    }
    unlink(setup);
    unlink(race);
}

/*
 *  Bugs10 KERNA-19.  A shared JSONArray refusing an index for its size
 *  found the index outside in one critical section and asked `self size'
 *  for the message in a second, later one, so with another worker adding
 *  in between the refusal named a size the index fits: `index 1 is
 *  outside an array of 2 elements'.  The size is read in the section
 *  that refused.  Eight workers: two adding 3,000 Strings each, slowly,
 *  and six refusing through removeFirst, at: 1 and stringAt: 1 on the
 *  array they keep empty until the two are done.  Every refusal names 0
 *  elements; the library before named another size in 5,219 of 5,950,
 *  and 5,262 of 6,024.
 */
static void
bugs10_kerna19(void)
{
    bugs7_probe("bugs10-kerna19.st",
        "| a done finished refused wrong lock |\n"
        "a := JSONArray new. done := Semaphore new. finished := 0.\n"
        "refused := 0. wrong := 0. lock := Mutex new.\n"
        "1 to: 8 do: [:p | [| r w | r := 0. w := 0.\n"
        "  p <= 2\n"
        "    ifTrue: [1 to: 3000 do: [:i | a add: i printString.\n"
        "        1 to: 300 do: [:j | j * j]].\n"
        "      lock critical: [finished := finished + 1]]\n"
        "    ifFalse: [[finished < 2] whileTrue: [#(1 2 3) do: [:k |\n"
        "      [k = 1 ifTrue: [a removeFirst]. k = 2 ifTrue: [a at: 1].\n"
        "       k = 3 ifTrue: [a stringAt: 1]]\n"
        "        on: JSONError do: [:e | r := r + 1.\n"
        "          e messageText = 'index 1 is outside an array of 0 elements'\n"
        "            ifFalse: [w := w + 1]]]]].\n"
        "  lock critical: [refused := refused + r. wrong := wrong + w].\n"
        "  done signal] fork].\n"
        "8 timesRepeat: [done wait].\n"
        "^Array with: refused > 0 with: wrong\n",
        8, "==> (true 0 )",
        "Bugs10 KERNA-19 a JSONArray's refusal names the size it was refused against");
}

/*
 *  Bugs10 OM-3.  A runaway whose handler keeps what it built leaves the
 *  table resting within the slack of its ceiling, where the reserve is
 *  never re-armed, and each lift was made from the top of the last one --
 *  whose holder had long gone -- so every request told after that took
 *  the maximum up another reserve: the sixteenth found the room above the
 *  ceiling spent, was ended inside its own on:do: with `out of memory
 *  activating a method', and the pool stopped with every process blocked.
 *  A lift is made from the ceiling plus the lifts still held now (or the
 *  limit, if higher).  Thirty requests, one at a time, each told and each
 *  handled.  Before: fifteen, then the end.
 */
static void
bugs10_om3(void)
{
    static char out[65536];
    int         status;

    status = bugs8_om1_run("bugs10-om3.st",
        "| keep res told done fine |\n"
        "keep := OrderedCollection new.\n"
        "res := [[keep add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: #A].\n"
        "done := Semaphore new. told := 0. fine := 0.\n"
        "1 to: 30 do: [:k |\n"
        "    [ | r | r := [(1 to: 5000) collect: [:i | Array new: 1]. #fine]\n"
        "        on: OutOfMemory do: [:e | e return: #told].\n"
        "      r == #told ifTrue: [told := told + 1].\n"
        "      r == #fine ifTrue: [fine := fine + 1].\n"
        "      done signal] fork.\n"
        "    done wait].\n"
        "^{res. told + fine. keep size > 0}\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 OM-3: could not run the server\n");
        return;
    }
    expect(out, "==> (A 30 true )",
           "Bugs10 OM-3 every request told near the ceiling is handled");
    expect_absent(out, "out of memory activating",
                  "Bugs10 OM-3 no request was refused its reserve");
    expect(out, "3 + 4 ==> 7", "Bugs10 OM-3 the pool carried on");
}

/*
 *  Save a probe's image with no oracle, then run the saved image under
 *  ST_GC_AT_CLASS=`gc_class' on two workers and look for `want' in what
 *  it answers.  The probe snapshots itself at `%s' (its one format
 *  argument, the path the image is saved under) and goes on in the
 *  saved life; saving first keeps its compile out from under the oracle,
 *  which would collect at every allocation of the class.
 */
static void
bugs10_oracle_probe(const char *name, const char *format, const char *gc_class,
                    const char *want, const char *what)
{
    static char out[65536];
    char        probe_name[256];
    char        snap_name[256];
    const char *probe;
    const char *snap;
    char        image[1024];
    char        changes[1024];
    char        batch[1024];
    char        command[2048];
    char        text[4096];
    int         status;

    snprintf(probe_name, sizeof probe_name, "%s.st", name);
    snprintf(snap_name, sizeof snap_name, "%s", name);
    probe = fixture(probe_name);
    snap  = fixture(snap_name);
    snprintf(image, sizeof image, "%s.im", snap);
    snprintf(changes, sizeof changes, "%s.im.changes", snap);
    unlink(image);
    snprintf(text, sizeof text, format, snap);
    if (write_file(probe, text) != 0)
        return;
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0 || access(image, R_OK) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: could not save the probe's image\n", what);
    } else {
        snprintf(command, sizeof command,
                 "ST_GC_AT_CLASS=%s " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                 " %s -serve %s -workers 2 2>&1", gc_class, st2026, image);
        status = run(command, out, sizeof out);
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL %s: could not run the saved image\n", what);
        } else
            expect(out, want, what);
    }
    unlink(probe);
    unlink(image);
    unlink(changes);
}

/*
 *  Bugs10 OM-5.  An allocation is a safepoint, and an activation read the
 *  length of the Array it spreads -- perform:withArguments:,
 *  valueWithArguments: -- before allocating its context and copied that
 *  many elements after: another worker's become: run at the safepoint
 *  gave the Array an empty body in between, and the method was handed
 *  what lay past it, an Association and a Character, in 6 sends of 69.
 *  Now the activation takes the elements first (a method) or finds the
 *  change and starts again (a block, which then fails for the wrong
 *  count, as it would had the become: come first).  The oracle collects
 *  at every MethodContext, which is what puts the other worker's
 *  safepoint inside the allocation; the probe compiles and snapshots
 *  first, so that the compile does not run under it (see
 *  bugs10_oracle_probe), and the saved image runs for fifteen seconds.
 *  A send either answers 7 or is refused for its count; nothing outside
 *  the Array is ever an argument.  Before: the server dumped core, three
 *  runs of three of the 25-second probe.
 */
static void
bugs10_om5(void)
{
    bugs10_oracle_probe("bugs10-om5",
        "| cls obj shared other bad n stop done t0 first |\n"
        "cls := Object subclass: #OmSpread10 instanceVariableNames: '' "
        "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'a: a1 b: a2 c: a3 d: a4 e: a5 f: a6 g: a7 h: a8 i: a9 "
        "j: a10 k: a11 l: a12\n"
        "    ^(a1 == 7 and: [a6 == 7 and: [a12 == 7]]) ifTrue: [7] "
        "ifFalse: [{a1 class name. a6 class name. a12 class name}]'.\n"
        "obj := cls new.\n"
        "shared := Array new: 12 withAll: 7. other := Array new: 0.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "bad := 0. n := 0. stop := false. done := Semaphore new.\n"
        "t0 := Time millisecondClockValue.\n"
        "[[stop] whileFalse: [ | r |\n"
        "    r := [obj perform: #a:b:c:d:e:f:g:h:i:j:k:l: "
        "withArguments: shared]\n"
        "      on: Error do: [:e | #err].\n"
        "    (r == #err or: [r == 7]) ifFalse: [bad := bad + 1. "
        "first isNil ifTrue: [first := r]].\n"
        "    n := n + 1]. done signal] fork.\n"
        "[[Time millisecondClockValue - t0 < 15000] whileTrue: "
        "[shared become: other].\n"
        "  stop := true. done signal] fork.\n"
        "done wait. done wait.\n"
        "^'om5 ', (n > 0) printString, ' bad ', bad printString, ' ', "
        "first printString\n",
        "22", "==> 'om5 true bad 0 nil'",
        "Bugs10 OM-5 a spread Array swapped in the allocation");
}

/*
 *  Bugs10 OM-6.  The method a send has just looked up was held by nothing
 *  but a C register while its context was allocated, and another worker
 *  replacing it in its dictionary left it unreachable: a collection in
 *  the allocation freed it, and the send was abandoned with CorruptMethod,
 *  `a context whose method is not a CompiledMethod' -- 13 sends of 7,795
 *  in the audit's minute.  The method is held across the allocation now,
 *  and across a primitive that may fail into it.  Twenty seconds, one
 *  worker sending `foo' and one installing a copy of it over and over,
 *  with a collection at every MethodContext.  Before: `errs' above nought
 *  in most runs.
 */
static void
bugs10_om6(void)
{
    bugs10_oracle_probe("bugs10-om6",
        "| cls obj m stop errs wrong n done t0 |\n"
        "cls := Object subclass: #OmRace10 instanceVariableNames: '' "
        "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'foo ^1'.\n"
        "obj := cls new. m := cls compiledMethodAt: #foo.\n"
        "cls addSelector: #foo withMethod: m copy.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "stop := false. errs := 0. wrong := 0. n := 0. done := Semaphore new.\n"
        "t0 := Time millisecondClockValue.\n"
        "[[stop] whileFalse: [ | r |\n"
        "    r := [obj foo] on: Error do: [:e | #err].\n"
        "    r == #err ifTrue: [errs := errs + 1]\n"
        "      ifFalse: [r = 1 ifFalse: [wrong := wrong + 1]].\n"
        "    n := n + 1]. done signal] fork.\n"
        "[[Time millisecondClockValue - t0 < 20000] whileTrue: [\n"
        "    cls addSelector: #foo withMethod: m copy].\n"
        "  stop := true. done signal] fork.\n"
        "done wait. done wait.\n"
        "^'om6 ', (n > 0) printString, ' errs ', errs printString, "
        "' wrong ', wrong printString\n",
        "22", "==> 'om6 true errs 0 wrong 0'",
        "Bugs10 OM-6 a method replaced while its send is activated");
}

/*
 *  Bugs10 OM-7.  perform: held its selector in a C local alone from the
 *  shuffle to the send, and a String selector -- in no Symbol table and
 *  no method -- was freed when a collection ran in doesNotUnderstand:'s
 *  allocations: the Message named whatever the image made later in that
 *  entry.  With a collection at every Array, 200 of 200 did.  The
 *  selector is counted from the shuffle to the send now, and held across
 *  the Message's making.  test_image checks the same with no workers,
 *  where the count alone was the fault.
 */
static void
bugs10_om7(void)
{
    bugs10_oracle_probe("bugs10-om7",
        "| bad n |\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "bad := 0. n := 0.\n"
        "1 to: 30 do: [:i | | r |\n"
        "    r := [3 perform: ('zo', 'rk:') with: 4] on: MessageNotUnderstood\n"
        "        do: [:e | e return: e message selector].\n"
        "    n := n + 1.\n"
        "    (r isString and: [r = 'zork:']) ifFalse: [bad := bad + 1]].\n"
        "^'om7 ', n printString, ' bad ', bad printString\n",
        "16", "==> 'om7 30 bad 0'",
        "Bugs10 OM-7 a String selector not understood under a collection");
}

/*
 *  Bugs10 SCHED-1.  SCHED-10's shape from the other side: the process a
 *  wake DISPLACES.  A priority-5 process signals a priority-6 one, which
 *  takes its worker and spins 500 ms, while the other worker runs a
 *  priority-3 loop.  The priority-5 process went onto its ready list and
 *  nobody was asked to look, so it waited out the whole of the
 *  priority-6 run.  It goes on at once now, on the worker the priority-3
 *  loop gives up.  Before: 'late 500', three runs of three.
 */
static void
bugs10_sched1(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-sched1.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| fin s lat low |\n"
        "fin := Semaphore new. s := Semaphore new.\n"
        "[ | t0 |\n"
        "  low := [ | end | end := Time millisecondClockValue + 3000.\n"
        "      [Time millisecondClockValue < end] whileTrue] forkAt: 3.\n"
        "  [ | end | s wait. end := Time millisecondClockValue + 500.\n"
        "      [Time millisecondClockValue < end] whileTrue] forkAt: 6.\n"
        "  (Delay forMilliseconds: 300) wait.\n"
        "  t0 := Time millisecondClockValue.\n"
        "  s signal.\n"
        "  lat := Time millisecondClockValue - t0.\n"
        "  low terminate.\n"
        "  fin signal] forkAt: 5.\n"
        "fin wait.\n"
        "^lat < 250 ifTrue: ['prompt'] ifFalse: ['late ', lat printString]\n")
            != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-1: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-1: could not run the server\n");
    } else
        expect(out, "==> 'prompt'",
               "Bugs10 SCHED-1 a displaced process goes on on a lower worker");
    unlink(probe);
}

/*
 *  Bugs10 SCHED-2.  A process running on another worker, lowered by
 *  `priority:', and a priority-4 process beside it on two busy workers
 *  (the other runs priority 6).  Three ways: woken AFTER another process
 *  lowered the loop from 5 to 2 (the worker's row went on saying 5, so
 *  the wake asked nobody); ready BEFORE another lowered it; ready before
 *  the loop lowered ITSELF (nothing looked at the ready lists for a
 *  lowering).  Each must run within a scheduling instant of the lowering
 *  or the wake, in place of the priority-2 loop.  Before: 'late (1000
 *  1000 1000)', the whole of each 1,000 ms wait, every run.
 *
 *  And `late (1000 0 0 )' once, in a full run beside other load (Bugs10
 *  SIDE-47): the waiter's wait handed its worker the lowered loop, and
 *  the signal 50 ms later came while that worker's row still said 4, the
 *  waiter's own priority, before the switch had published the loop's 2.
 *  A window of a few instructions, unless the host takes the worker off
 *  its core inside it.  The switch reads the ready lists again once it
 *  has published now (look_again_after_publishing in st_sched.c); a VM
 *  that sleeps 100 ms there before publishing a priority-2 process
 *  answers `late (1000 0 0 )' in every run without that read and
 *  'prompt' with it.
 */
static void
bugs10_sched2(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-sched2.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| fin lats |\n"
        "fin := Semaphore new. lats := OrderedCollection new.\n"
        "[#(#wake #ready #self) do: [:mode |\n"
        "  | s p q t0 lat stop lower e |\n"
        "  s := Semaphore new. stop := false. lower := false.\n"
        "  p := [[stop] whileFalse: [lower ifTrue: [lower := false.\n"
        "      Processor activeProcess priority: 2]]] forkAt: 5.\n"
        "  (Delay forMilliseconds: 200) wait.\n"
        "  mode == #wake ifTrue: [\n"
        "    q := [s wait. lat := Time millisecondClockValue - t0] forkAt: 4.\n"
        "    p priority: 2.\n"
        "    e := Time millisecondClockValue + 50.\n"
        "    [Time millisecondClockValue < e] whileTrue.\n"
        "    t0 := Time millisecondClockValue.\n"
        "    s signal].\n"
        "  mode == #ready ifTrue: [\n"
        "    t0 := Time millisecondClockValue.\n"
        "    q := [lat := Time millisecondClockValue - t0] forkAt: 4.\n"
        "    p priority: 2].\n"
        "  mode == #self ifTrue: [\n"
        "    t0 := Time millisecondClockValue.\n"
        "    q := [lat := Time millisecondClockValue - t0] forkAt: 4.\n"
        "    lower := true].\n"
        "  e := Time millisecondClockValue + 1000.\n"
        "  [lat isNil and: [Time millisecondClockValue < e]] whileTrue.\n"
        "  lats add: (lat ifNil: [1000]).\n"
        "  stop := true. p terminate. q terminate].\n"
        "  fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "^(lats allSatisfy: [:l | l < 250]) ifTrue: ['prompt']\n"
        "    ifFalse: ['late ', lats asArray printString]\n")
            != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-2: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-2: could not run the server\n");
    } else
        expect(out, "==> 'prompt'",
               "Bugs10 SCHED-2 a lowered running process makes way");
    unlink(probe);
}

/*
 *  Bugs10 FILES-2.  A failed ODBC call's words, and a failed file
 *  primitive's errno, were kept per worker THREAD and asked for by a
 *  second primitive: a process preempted between the two -- three 1 ms
 *  timers at userInterruptPriority on three workers do it -- read another
 *  thread's, the words of whichever process last failed there.  Six
 *  processes each query a table of their own name that does not exist,
 *  then six each open a directory or a missing file of their own, and
 *  every error must name what its own process did.  The words are filed
 *  under the process now.  The database half is skipped where there is
 *  no SQLITE3 driver.  Before: 'db 6000 wrong 56; files 30000 wrong 14'
 *  (and 58, 18).
 */
static void
bugs10_files2(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-files2.st");
    const char *db    = fixture("bugs10-files2-j");
    const char *dir   = fixture("bugs10-files2-dir");
    const char *gone  = fixture("bugs10-files2-nosuch");
    char        text[8192];
    char        batch[512];
    char        path[1024];
    int         status;
    int         i;

    mkdir(dir, 0755);
    snprintf(text, sizeof text,
        "| done lock dbBad dbTotal fBad fTotal stop c |\n"
        "c := [DbConnection open: 'DRIVER=SQLITE3;Database=%s0;'] "
        "on: Error do: [:e | nil].\n"
        "c isNil ifFalse: [c close].\n"
        "done := Semaphore new. lock := Mutex new. stop := false.\n"
        "dbBad := 0. dbTotal := 0. fBad := 0. fTotal := 0.\n"
        "1 to: 3 do: [:t | [[stop] whileFalse: [(Delay forMilliseconds: 1) "
        "wait. 50 timesRepeat: [t * 3]]] forkAt: Processor "
        "userInterruptPriority].\n"
        "c isNil ifFalse: [\n"
        " 1 to: 6 do: [:id | [ | db name myBad myTotal text |\n"
        "  name := 'nosuch_', id printString, '_x'. myBad := 0. "
        "myTotal := 0.\n"
        "  [db := DbConnection open: 'DRIVER=SQLITE3;Database=%s', "
        "id printString, ';'.\n"
        "   1 to: 1000 do: [:k |\n"
        "     text := nil.\n"
        "     [db fetchAll: 'select * from ', name] on: DbError do: [:e |\n"
        "       text := e messageText. e return: nil].\n"
        "     myTotal := myTotal + 1.\n"
        "     (text notNil and: [(text indexOfSubCollection: name "
        "startingAt: 1) > 0]) ifFalse: [myBad := myBad + 1]].\n"
        "   db close] ensure: [lock critical: [dbBad := dbBad + myBad.\n"
        "     dbTotal := dbTotal + myTotal]. done signal]] "
        "forkAt: Processor userBackgroundPriority].\n"
        " 6 timesRepeat: [done wait]].\n"
        "1 to: 6 do: [:id | [ | path want myBad myTotal text |\n"
        "  path := id odd ifTrue: ['%s'] ifFalse: ['%s', id printString].\n"
        "  want := id odd ifTrue: ['directory'] ifFalse: ['No such file'].\n"
        "  myBad := 0. myTotal := 0.\n"
        "  [1 to: 5000 do: [:k |\n"
        "     text := nil.\n"
        "     [FileStream oldFileNamed: path] on: Error do: [:e |\n"
        "       text := e messageText. e return: nil].\n"
        "     myTotal := myTotal + 1.\n"
        "     (text notNil and: [(text indexOfSubCollection: want "
        "startingAt: 1) > 0]) ifFalse: [myBad := myBad + 1]]]\n"
        "   ensure: [lock critical: [fBad := fBad + myBad.\n"
        "     fTotal := fTotal + myTotal]. done signal]] "
        "forkAt: Processor userBackgroundPriority].\n"
        "6 timesRepeat: [done wait].\n"
        "stop := true.\n"
        "^(c isNil ifTrue: ['no sqlite driver'] ifFalse: ['db ', "
        "dbTotal printString, ' wrong ', dbBad printString]), '; files ', "
        "fTotal printString, ' wrong ', fBad printString\n",
        db, db, dir, gone);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-2: could not write the probe\n");
        rmdir(dir);
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 3, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-2: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver; files 30000 wrong 0'")) {
        printf("  skipped Bugs10 FILES-2's database half: no SQLITE3 driver\n");
    } else
        expect(out, "==> 'db 6000 wrong 0; files 30000 wrong 0'",
               "Bugs10 FILES-2 every failure's words are its own process's");
    unlink(probe);
    for (i = 0; i <= 6; ++i) {
        snprintf(path, sizeof path, "%s%d", db, i);
        unlink(path);
    }
    rmdir(dir);
}

/*
 *  Bugs10 FILES-4.  Opening a FIFO this user may read and not write
 *  failed the read-and-write open with EACCES, and the read-only fallback
 *  then blocked the worker inside open(2), outside any native region,
 *  until a writer came: the next collection waited for it, and every
 *  worker with it.  The open does not wait now and refuses a FIFO at once
 *  with `Illegal seek'.  One process opens it, another collects half a
 *  second later.  Before: the collection waited for ever -- for as long
 *  as the open did, 9,991 ms in the audit's run with a writer let in --
 *  and this server was killed at its time limit.
 */
static void
bugs10_files4(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-files4.st");
    const char *fifo  = fixture("bugs10-files4-fifo");
    char        text[2048];
    char        batch[512];
    int         status;

    unlink(fifo);
    if (mkfifo(fifo, 0444) != 0) {
        printf("  skipped Bugs10 FILES-4: no FIFO could be made\n");
        return;
    }
    snprintf(text, sizeof text,
        "| r t0 |\n"
        "[r := [(FileStream oldFileNamed: '%s') next: 5]\n"
        "    on: Error do: [:e | e messageText]] fork.\n"
        "(Delay forMilliseconds: 500) wait.\n"
        "t0 := Time millisecondClockValue.\n"
        "Smalltalk garbageCollect.\n"
        "t0 := Time millisecondClockValue - t0.\n"
        "(Delay forMilliseconds: 200) wait.\n"
        "^(t0 < 2000 ifTrue: ['prompt'] ifFalse: ['late ', t0 printString]),"
        " ' ', ((r isString and: [(r indexOfSubCollection: 'Illegal seek'"
        " startingAt: 1) > 0]) ifTrue: ['refused'] ifFalse: [r printString])\n",
        fifo);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-4: could not write the probe\n");
        unlink(fifo);
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-4: could not run the server\n");
    } else
        expect(out, "==> 'prompt refused'",
               "Bugs10 FILES-4 a FIFO is refused at its open, not waited on");
    unlink(probe);
    unlink(fifo);
}

/*
 *  Bugs10 FILES-9.  The pool's stop joined every worker, and a worker
 *  inside the database driver saw the stop only when the driver returned:
 *  behind a SQLite database another connection holds locked, after the
 *  driver's Timeout.  The second connection's insert here waits on a
 *  60-second Timeout, and the SIGTERM comes while it waits.  The stop
 *  cancels the statement now and does not wait past two seconds for a
 *  worker still in a native call.  Before: the server ended a minute
 *  after the probe began, killed here at twenty seconds.  Skipped where
 *  there is no SQLITE3 driver.
 *
 *  The server is stopped with the first connection's insert uncommitted,
 *  which is the point of the probe, and the stop does not wait for the
 *  worker in the driver -- so nothing rolls that transaction back, and
 *  SQLite leaves its rollback journal beside the database as a hot
 *  journal for the next opener to roll back, as it does after any crash.
 *  The check removed the database and not the journal, and every run of
 *  the suite left `<pid>-bugs10-files9.db-journal' in the test directory
 *  (Bugs10 SIDE-43).  It goes with the database now, and fixtures_left
 *  fails a run that leaves anything else.
 */
static void
bugs10_files9(void)
{
    const char *probe = fixture("bugs10-files9.st");
    const char *db    = fixture("bugs10-files9.db");
    const char *log   = fixture("bugs10-files9.log");
    char        journal[1024];
    char        text[4096];
    char        batch[512];
    const char *args[] = { "-serve", IMAGE, "-workers", "2", batch, NULL };
    int64_t     t0;
    int64_t     took;
    int         status;
    pid_t       pid;

    snprintf(journal, sizeof journal, "%s-journal", db);
    unlink(db);
    unlink(journal);
    snprintf(text, sizeof text,
        "| a b |\n"
        "a := [DbConnection open: 'DRIVER=SQLITE3;Database=%s;Timeout=60000;']"
        " on: Error do: [:e | nil].\n"
        "a isNil ifTrue: [^'no sqlite driver'].\n"
        "a executeImmediate: 'create table t (id integer primary key)'.\n"
        "a commit.\n"
        "b := DbConnection open: 'DRIVER=SQLITE3;Database=%s;Timeout=60000;'.\n"
        "a execute: 'insert into t (id) values (1)'.\n"
        "Transcript show: 'files9: waiting'; cr.\n"
        "b execute: 'insert into t (id) values (2)'.\n"
        "^'not stopped'\n",
        db, db);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-9: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    pid = net_spawn(args, log, NULL, 0, 0);
    if (pid < 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-9: could not run the server\n");
        unlink(probe);
        return;
    }
    if (!net_log_wait(log, "files9: waiting", 1, 30000)) {
        status = net_reap(pid, 30000);
        if (strstr(net_log(log), "'no sqlite driver'"))
            printf("  skipped Bugs10 FILES-9: no SQLITE3 driver\n");
        else
            net_check(0, "Bugs10 FILES-9 the probe reached its wait", log);
        unlink(probe);
        unlink(db);
        unlink(journal);
        return;
    }
    net_sleep_ms(500);              /*  into the driver's wait  */
    t0 = net_now_ms();
    kill(pid, SIGTERM);
    status = net_reap(pid, 20000);
    took = net_now_ms() - t0;
    net_check(status >= 0 && took < 8000,
              "Bugs10 FILES-9 a stop does not wait on a locked database", log);
    if (status < 0 || took >= 8000)
        printf("       the server ended %lld ms after the SIGTERM%s\n",
               (long long) took, status < 0 ? " (killed)" : "");
    unlink(probe);
    unlink(db);
    unlink(journal);
}

/*
 *  Bugs10 SCHED-5.  A process looping on snapshotAs:thenQuit: is
 *  suspended from another worker at random moments, and each time a
 *  5 ms Delay is forked and given 300 ms to fire before the saver is
 *  resumed.  The snapshot holds Delay's AccessProtect across the write of
 *  the image, and suspend let only a process inside holdingAccessProtect:
 *  finish its section, so the saver was parked holding the lock and no
 *  Delay fired until it was resumed.  The snapshot's hold is a section of
 *  its own now, and a suspend lets it finish.  Before: 'suspended true
 *  unfired 8', every suspend made (7 of 9 in the audit's run).
 */
static void
bugs10_sched5(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-sched5.st");
    const char *snap  = fixture("bugs10-sched5");
    char        text[4096];
    char        batch[512];
    char        path[1024];
    int         status;

    snprintf(text, sizeof text,
        "| v n done tries made dead busy r |\n"
        "n := 0. done := Semaphore new. tries := 0. made := 0. dead := 0.\n"
        "busy := [:ms | | e | e := Time millisecondClockValue + ms.\n"
        "  [Time millisecondClockValue < e] whileTrue].\n"
        "v := [1 to: 8 do: [:i | (Smalltalk snapshotAs: '%s' thenQuit: false)\n"
        "  ifTrue: [n := n + 1]]. done signal] forkAt: 4.\n"
        "r := 7.\n"
        "[v suspendedContext notNil and: [n < 8 and: [tries < 20]]] whileTrue: [\n"
        "  | ok fired |\n"
        "  r := r * 1103515245 + 12345 \\\\ 2147483648.\n"
        "  busy value: 3 + (r \\\\ 25).\n"
        "  tries := tries + 1.\n"
        "  ok := [v suspend. true] on: Error do: [:e | false].\n"
        "  ok ifTrue: [\n"
        "    made := made + 1. fired := false.\n"
        "    [(Delay forMilliseconds: 5) wait. fired := true] forkAt: 5.\n"
        "    busy value: 300.\n"
        "    fired ifFalse: [dead := dead + 1].\n"
        "    [v resume] on: Error do: [:e | nil]]].\n"
        "done wait.\n"
        "^'suspended ', (made > 0) printString, ' unfired ', dead printString\n",
        snap);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-5: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 4, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-5: could not run the server\n");
    } else
        expect(out, "==> 'suspended true unfired 0'",
               "Bugs10 SCHED-5 a suspended snapshot does not stop every Delay");
    unlink(probe);
    snprintf(path, sizeof path, "%s.im", snap);
    unlink(path);
    snprintf(path, sizeof path, "%s.changes", snap);
    unlink(path);
    snprintf(path, sizeof path, "%s.changes.saving", snap);
    unlink(path);
}

/*
 *  Bugs11 SCHED-1.  `p priority: 3' sent by another process while p is
 *  inside Delay class>>holdingAccessProtect: -- raised to the timing
 *  priority and holding the timer queue's lock -- stored 3 at once, and
 *  p held the lock at priority 3: with work at 4 to 7 on every worker no
 *  Delay in the image fired again.  Here p takes the section and waits
 *  inside it on a Semaphore that a priority-3 process signals 300 ms
 *  later, and the main process lowers p meanwhile; p notes the priority
 *  it has when the wait returns, still inside.  The lowering now waits
 *  for the section to end, and takes effect then.  Beside it, a process
 *  outside the section is lowered at once, and one at the timing
 *  priority itself (waiting on a Semaphore, which the lowering takes it
 *  off and puts it back on) is lowered too.  Then the audit's own
 *  probe: a 1 ms sleeper lowered from 5 to 3 and back every 2 ms by a
 *  priority-6 supervisor beside two priority-4 loops on 3 workers, whose
 *  main process's 2 s Delay never returned in 4 runs of 6 (6 of 6 in the
 *  coordinator's).  Before: 'seen 3 after 3 waited false ...'.
 */
static void
bugs11_sched1(void)
{
    static char out[65536];
    const char *probe = fixture("bugs11-sched1.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| sem done p seen t0 took clock q qt r stop v busy lowered woke |\n"
        "clock := [Time millisecondClockValue].\n"
        "sem := Semaphore new. done := Semaphore new.\n"
        "p := [Delay holdingAccessProtect: [sem wait.\n"
        "    seen := Processor activeProcess priority].\n"
        "  done signal] forkAt: 5.\n"
        "[sem isEmpty] whileTrue: [Processor yield].\n"
        "[| e | e := clock value + 300.\n"
        "  [clock value < e] whileTrue: [Processor yield].\n"
        "  sem signal] forkAt: 3.\n"
        "t0 := clock value. p priority: 3. took := clock value - t0.\n"
        "done wait.\n"
        "q := [Semaphore new wait] forkAt: 5.\n"
        "t0 := clock value. q priority: 2. qt := clock value - t0.\n"
        "r := [Semaphore new wait] forkAt: 8.\n"
        "r priority: 2.\n"
        "stop := Array with: false. lowered := 0. woke := false.\n"
        "v := [[(stop at: 1)] whileFalse: [(Delay forMilliseconds: 1) wait]]\n"
        "  newProcess.\n"
        "v priority: 5. v resume.\n"
        "busy := (1 to: 2) collect: [:i |\n"
        "  [[(stop at: 1)] whileFalse: [Processor yield]] forkAt: 4].\n"
        "[[(stop at: 1)] whileFalse: [v priority: 3. lowered := lowered + 1.\n"
        "  (Delay forMilliseconds: 2) wait. v priority: 5.\n"
        "  (Delay forMilliseconds: 2) wait]] forkAt: 6.\n"
        "(Delay forMilliseconds: 2000) wait. woke := true.\n"
        "stop at: 1 put: true.\n"
        "^'seen ', seen printString, ' after ', p priority printString,\n"
        "  ' waited ', (took >= 200) printString, ' outside ', q priority printString,\n"
        "  ' at once ', (qt < 100) printString,\n"
        "  ' timing-priority ', r priority printString,\n"
        "  ' r waits ', (r suspendingList isKindOf: Semaphore) printString,\n"
        "  ' woke ', woke printString, ' lowered ', (lowered > 10) printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs11 SCHED-1: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 3, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SCHED-1: could not run the server\n");
    } else
        expect(out, "==> 'seen 8 after 3 waited true outside 2 at once true"
               " timing-priority 2 r waits true woke true lowered true'",
               "Bugs11 SCHED-1 a lowered process keeps the timing priority"
               " inside Delay's section");
    unlink(probe);
}

/*
 *  Bugs11 FILES-1.  A compile logged its source under the source-file
 *  lock and installed the method after letting the lock go, and a
 *  condenseChanges between the two -- which finds what to move in the
 *  method dictionaries -- neither moved the new method nor knew of it,
 *  so it was installed pointing into the changes file the condense had
 *  just replaced.  The log and the install are one step under the lock
 *  now.  Here the compile is held between the two by a change set that
 *  waits when the compile reports the method to it (the change set is
 *  swapped in through the one association every sender of `Smalltalk
 *  changes' reads), and a condense is started on another worker while
 *  it waits.  On an image of its own, since the condense replaces the
 *  changes file.  Before: ('new5' 'Attempt to set the position of a
 *  PositionableStream out of bounds' ...): the method runs and its
 *  source is gone.  After: ('new5' 'k5 ^''new5''' 'k7 ^''old7''' ),
 *  which the server prints as a String's printString, every quote in it
 *  doubled once more -- the check as first written left that doubling
 *  out of the sources' own quotes and failed against the right answer.
 */
static void
bugs11_files1(void)
{
    static char out[65536];
    static char command[2048];
    const char *probe = fixture("bugs11-files1.st");
    const char *image = fixture("bugs11-files1.im");
    int         status;

    if (write_file(probe,
        "| c h hook real arrived gate done r cell |\n"
        "c := Object subclass: #Bugs11F1Probe instanceVariableNames: '' "
        "classVariableNames: '' poolDictionaries: '' category: 'Bugs11-Probe'.\n"
        "1 to: 20 do: [:i | c compile: 'k', i printString, ' ^''old', i "
        "printString, '''' classified: 'x'].\n"
        "h := Object subclass: #Bugs11F1Changes instanceVariableNames: 'real "
        "gate arrived' classVariableNames: '' poolDictionaries: '' category: "
        "'Bugs11-Probe'.\n"
        "h compile: 'real: r gate: g arrived: a real := r. gate := g. arrived "
        ":= a' classified: 'x'.\n"
        "h compile: 'pause | g | g := gate. gate := nil. g isNil ifFalse: "
        "[arrived signal. g wait]' classified: 'x'.\n"
        "h compile: 'addSelector: s class: k self pause. ^real addSelector: s "
        "class: k' classified: 'x'.\n"
        "h compile: 'changeSelector: s class: k self pause. ^real "
        "changeSelector: s class: k' classified: 'x'.\n"
        "h compile: 'doesNotUnderstand: m ^real perform: m selector "
        "withArguments: m arguments' classified: 'x'.\n"
        "cell := (SystemDictionary compiledMethodAt: #changes) literals "
        "detect: [:l | l isKindOf: Association].\n"
        "real := cell value.\n"
        "arrived := Semaphore new. gate := Semaphore new. done := Semaphore "
        "new.\n"
        "hook := h new real: real gate: gate arrived: arrived.\n"
        "cell value: hook.\n"
        "[[c compile: 'k5 ^''new5''' classified: 'x'] ensure: [done signal]] "
        "fork.\n"
        "arrived wait.\n"
        "cell value: real.\n"
        "[[Smalltalk condenseChanges] ensure: [done signal]] fork.\n"
        "(Delay forMilliseconds: 200) wait.\n"
        "gate signal.\n"
        "done wait. done wait.\n"
        "r := {c new k5. [(c sourceCodeAt: #k5) asString] on: Error do: [:e | "
        "e messageText]. [(c sourceCodeAt: #k7) asString] on: Error do: [:e | "
        "e messageText]}.\n"
        "c removeFromSystem. h removeFromSystem.\n"
        "^r printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs11 FILES-1: could not write the probe\n");
        return;
    }
    snprintf(command, sizeof command,
             "rm -f %s %s.changes && cp %s %s && "
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2"
             " \"Compiler evaluate: (FileStream oldFileNamed: '%s')"
             " contentsOfEntireFile\" 2>&1",
             image, image, IMAGE, image, st2026, image, probe);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs11 FILES-1: could not run the server\n");
    } else
        expect(out, "==> '(''new5'' ''k5 ^''''new5'''''' ''k7 ^''''old7'''''' )'",
               "Bugs11 FILES-1 a condense between a compile's log and its"
               " install leaves the method's source readable");
    unlink(probe);
    snprintf(command, sizeof command, "rm -f %s %s.changes %s.changes.old"
             " %s.changes.unsaved %s.changes.condensing",
             image, image, image, image, image);
    (void) system(command);
}

/*
 *  Bugs11 NET-3.  RestRequest>>closeConnection handed the pooled
 *  connection back with its transaction open -- neither committed nor
 *  rolled back -- and the next request to draw it started inside it.
 *  On a pool of two, which the requests draw in turn: a read handed back
 *  so kept SQLite's SHARED lock, and the insert after it, on the other
 *  connection, waited out the one-second busy timeout and was refused
 *  `database is locked' (b); an insert handed back so (u) kept its
 *  pending write, the next insert (k) was refused the same way, and the
 *  one after (m), drawing the same connection, committed u with its own.
 *  The pool rolls back whatever comes back now, and closeConnection
 *  rolls back itself.  Before: ('true' 'true' 'false' 'true' 'false'
 *  'true' ('a' 'm' 'u' )); after, every insert answered and kept but u,
 *  which its request handed back unkept.  The backend is a fixture of
 *  its own.  Skipped where there is no SQLITE3 driver.
 */
static void
bugs11_net3(void)
{
    static char out[65536];
    const char *backend = fixture("bugs11-net3-backend");
    const char *dbfile  = fixture("bugs11-net3.db");
    const char *probe   = fixture("bugs11-net3.st");
    char        services[1024], service[1100], text[4096], batch[1024];
    int         status;

    snprintf(services, sizeof services, "%s/services", backend);
    snprintf(service, sizeof service, "%s/Bugs11Tx.class.st", services);
    mkdir(backend, 0777);
    mkdir(services, 0777);
    unlink(dbfile);
    if (write_file(service,
            "Class {\n"
            "\t#name : 'Bugs11Tx',\n"
            "\t#superclass : 'RestService',\n"
            "\t#category : 'services'\n"
            "}\n\n"
            "{ #category : 'services' }\n"
            "Bugs11Tx >> insert [\n"
            "\tdb execute: 'INSERT INTO t VALUES (?)' with: (Array with: "
            "(injson stringAt: 'v'))\n"
            "]\n\n"
            "{ #category : 'services' }\n"
            "Bugs11Tx >> read [\n"
            "\toutjson at: 'n' put: (db fetchAll: 'SELECT * FROM t') size.\n"
            "\trequest closeConnection\n"
            "]\n\n"
            "{ #category : 'services' }\n"
            "Bugs11Tx >> write [\n"
            "\tdb execute: 'INSERT INTO t VALUES (?)' with: (Array with: "
            "(injson stringAt: 'v')).\n"
            "\trequest closeConnection\n"
            "]\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs11 NET-3: could not write the service\n");
        return;
    }
    snprintf(text, sizeof text,
            "| server url call r c db |\n"
            "db := 'DRIVER=SQLITE3;Database=%s;Timeout=1000;'.\n"
            "c := [DbConnection open: db] on: Error do: [:e | nil].\n"
            "c isNil ifTrue: [^'no sqlite driver'].\n"
            "c executeImmediate: 'CREATE TABLE t (v VARCHAR(20))'. c commit. c close.\n"
            "server := RestServer new port: 0; bindAddress: '127.0.0.1';\n"
            "  backendDirectory: '%s'; database: db;\n"
            "  connectionPoolSize: 2; requireAuthentication: false; name: 'bugs11net3'; yourself.\n"
            "server start.\n"
            "url := 'http://127.0.0.1:', server port printString, '/rest'.\n"
            "call := [:m :v | ((HttpClient new post: url\n"
            "  body: '{\"_class\":\"services.Bugs11Tx\",\"_method\":\"', m, '\",\"v\":\"', v, '\"}'\n"
            "  contentType: 'application/json') json booleanAt: '_Success') printString].\n"
            "r := OrderedCollection new.\n"
            "r add: (call value: 'insert' value: 'a'); add: (call value: 'read' value: '');\n"
            "  add: (call value: 'insert' value: 'b'); add: (call value: 'write' value: 'u');\n"
            "  add: (call value: 'insert' value: 'k'); add: (call value: 'insert' value: 'm').\n"
            "server stop.\n"
            "c := DbConnection open: db.\n"
            "r add: ((c fetchAll: 'SELECT v FROM t ORDER BY v') collect: [:row | row stringAt: 'v']) asArray.\n"
            "c close.\n"
            "^r asArray printString\n", dbfile, backend);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs11 NET-3: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs11 NET-3: could not run the server\n");
    } else if (strstr(out, "==> 'no sqlite driver'"))
        printf("  skipped Bugs11 NET-3: no SQLITE3 driver\n");
    else
        expect(out, "==> '(''true'' ''true'' ''true'' ''true'' ''true'' ''true'' "
                    "(''a'' ''b'' ''k'' ''m'' ) )'",
               "Bugs11 NET-3 a connection handed back by closeConnection goes "
               "into the pool with no transaction open");
    unlink(probe);
    unlink(service);
    rmdir(services);
    rmdir(backend);
    unlink(dbfile);
}

/*
 *  Bugs10 SCHED-7.  Four workers: the waker at priority 6, two loops at
 *  4, and a priority-3 process inside a key derivation, a native call.
 *  The waker signals a priority-5 process, which does not outrank it, so
 *  the worker running the lowest priority below 5 is asked to look -- and
 *  that was the worker inside the call, which cannot look until the call
 *  returns, while the two at priority 4 were asked nothing.  A worker in
 *  a native call is passed over now, and one of the priority-4 workers
 *  gives way at once.  Before: 'late 1000', the whole of the waker's
 *  spin after the signal.
 */
static void
bugs10_sched7(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-sched7.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| s lat t0 stop e w busy fin |\n"
        "s := Semaphore new. stop := false. fin := Semaphore new.\n"
        "busy := [:ms | e := Time millisecondClockValue + ms.\n"
        "  [Time millisecondClockValue < e] whileTrue].\n"
        "[w := [s wait. lat := Time millisecondClockValue - t0] forkAt: 5.\n"
        " busy value: 100.\n"
        " Processor workerCount - 2 timesRepeat: [[[stop] whileFalse] forkAt: 4].\n"
        " busy value: 100.\n"
        " [Crypto pbkdf2: 'password' salt: 'saltsaltsaltsalt'\n"
        "   iterations: 4000000] forkAt: 3.\n"
        " busy value: 300.\n"
        " t0 := Time millisecondClockValue.\n"
        " s signal.\n"
        " busy value: 1000.\n"
        " stop := true.\n"
        " fin signal] forkAt: 6.\n"
        "fin wait.\n"
        "(Delay forMilliseconds: 1500) wait.\n"
        "^lat isNil ifTrue: ['never'] ifFalse: [lat < 250 ifTrue: ['prompt']\n"
        "  ifFalse: ['late ', lat printString]]\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-7: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 4, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-7: could not run the server\n");
    } else
        expect(out, "==> 'prompt'",
               "Bugs10 SCHED-7 a wake does not ask a worker in a native call");
    unlink(probe);
}

/*
 *  Bugs10 SCHED-11.  Two workers: a priority-4 process inside a key
 *  derivation, a native call, is terminated by a priority-5 process
 *  while a priority-3 process ticks on 5 ms Delays.  The terminator
 *  waited inside primitive 231 for the call to return, in C, and its
 *  worker ran nothing else -- the ticker, and the Delay timing process
 *  with it, stopped for the rest of the call.  The terminator waits as a
 *  process now, on a Delay, and the ticker goes on.  The terminated
 *  process must still stop where its call returns, not run on to the
 *  statement after it.  Before: 'stalled 1101 ended' (the remaining
 *  length of the call).
 */
static void
bugs10_sched11(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-sched11.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| p done stop gap last ticks fin r |\n"
        "done := false. stop := false. gap := 0. ticks := 0.\n"
        "fin := Semaphore new.\n"
        "[[last := Time millisecondClockValue.\n"
        "  [stop] whileFalse: [| now |\n"
        "    (Delay forMilliseconds: 5) wait.\n"
        "    now := Time millisecondClockValue.\n"
        "    now - last > gap ifTrue: [gap := now - last].\n"
        "    last := now. ticks := ticks + 1]] forkAt: 3.\n"
        " p := [Crypto pbkdf2: 'password' salt: 'saltsaltsaltsalt'\n"
        "   iterations: 4000000. done := true] forkAt: 4.\n"
        " (Delay forMilliseconds: 300) wait.\n"
        " p terminate.\n"
        " (Delay forMilliseconds: 100) wait.\n"
        " stop := true.\n"
        " fin signal] forkAt: 5.\n"
        "fin wait.\n"
        "r := gap < 250 ifTrue: ['ticked'] ifFalse: ['stalled ', gap printString].\n"
        "^r, (done ifTrue: [' ran on'] ifFalse: [' ended'])\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-11: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-11: could not run the server\n");
    } else
        expect(out, "==> 'ticked ended'",
               "Bugs10 SCHED-11 a stop of a process in a native call waits"
               " as a process");
    unlink(probe);
}

/*
 *  Bugs10 INTERP-6.  Three forked processes return off a method frame
 *  whose sender is not a context: one given 3 for a sender, one given
 *  nil, and one with a blank MethodContext spliced under it while it
 *  waited.  The first two were taken for the bottom of the world, the
 *  third reached it when its blank frame was abandoned, and each ended
 *  the pool.  Each ends its own process now, with a line on stderr, and
 *  the rest of the batch runs.  Before: `the image stopped on its own'
 *  and no 7.
 */
static void
bugs10_interp6(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-interp6.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| c r1 r2 s p |\n"
        "c := Object subclass: #Bugs10I6 instanceVariableNames: ''\n"
        "  classVariableNames: '' poolDictionaries: '' category: 'Bugs10'.\n"
        "c compile: 'inner: v thisContext sender instVarAt: 1 put: v. ^7'\n"
        "  classified: 'probe' notifying: nil.\n"
        "c compile: 'outer: v ^(self inner: v) + 1'\n"
        "  classified: 'probe' notifying: nil.\n"
        "r1 := Array new: 2. r2 := Array new: 2.\n"
        "[r1 at: 1 put: ([c new outer: 3] ensure: [r1 at: 2 put: #ran])] fork.\n"
        "[r2 at: 1 put: ([c new outer: nil] ensure: [r2 at: 2 put: #ran])] fork.\n"
        "s := Semaphore new.\n"
        "p := [s wait. 5] fork.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "p suspendedContext instVarAt: 1 put: (MethodContext basicNew: 20).\n"
        "s signal.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "Smalltalk removeClassNamed: #Bugs10I6.\n"
        "^r1 printString, r2 printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 INTERP-6: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 INTERP-6: could not run the server\n");
    } else {
        const char *what = "Bugs10 INTERP-6 a process returning to a sender "
                           "that is nil or no object ends, not the pool";

        expect(out, "==> '(nil nil )(nil nil )'", what);
        expect(out, "3 + 4 ==> 7", what);
        expect(out, "is not a context; the process is ended", what);
        expect(out, "its sender is nil and it is not the bottom of a process",
               what);
    }
    unlink(probe);
}

/*
 *  Bugs10 SCHED-10.  The millisecond clock is the host's monotonic one,
 *  which counts from when the machine booted, and nothing carried it
 *  across a snapshot: an image resumed on a machine up for less time read
 *  a clock below every reading it had kept, and a Rest-Server session
 *  saved three seconds idle read -199,994 seconds idle and was never
 *  purged.  The image is saved here with a reading of the clock, and
 *  resumed in a Linux time namespace whose monotonic clock is all but
 *  this machine's uptime behind -- a machine booted a few seconds ago --
 *  and the clock must read on from the saved reading, by no more than a
 *  minute, with a Delay still timed right.  Skipped where unshare(1) or
 *  an unprivileged time namespace is not to be had, or where this
 *  machine has not been up a minute.  Before: `sched10 false false
 *  delay true' -- the clock all but the machine's uptime below the
 *  saved reading.
 */
static void
bugs10_sched10(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-sched10.st");
    const char *snap  = fixture("bugs10-sched10");
    char        image[1024];
    char        changes[1024];
    char        text[2048];
    char        batch[1024];
    char        command[2048];
    struct timespec now;
    long long   back;
    int         status;

    clock_gettime(CLOCK_MONOTONIC, &now);
    back = (long long) now.tv_sec - 5;
    if (back < 60) {
        printf("  skipped Bugs10 SCHED-10: this machine has not been up a "
               "minute\n");
        return;
    }
    snprintf(command, sizeof command,
             "unshare --user --map-root-user --time --monotonic=-%lld true"
             " >/dev/null 2>&1", back);
    if (run(command, out, sizeof out) != 0) {
        printf("  skipped Bugs10 SCHED-10: no unprivileged time namespace\n");
        return;
    }
    snprintf(image, sizeof image, "%s.im", snap);
    snprintf(changes, sizeof changes, "%s.im.changes", snap);
    unlink(image);
    snprintf(text, sizeof text,
        "| before after w |\n"
        "before := Time millisecondClockValue.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "after := Time millisecondClockValue.\n"
        "w := Time utcMicroseconds.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "w := Time utcMicroseconds - w // 1000.\n"
        "^'sched10 ', (after >= before) printString, ' ', "
        "((after - before) between: 0 and: 60000) printString, ' delay ', "
        "(w between: 250 and: 5000) printString\n", snap);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-10: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0 || access(image, R_OK) != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SCHED-10: could not save the probe's image\n");
    } else {
        snprintf(command, sizeof command,
                 "unshare --user --map-root-user --time --monotonic=-%lld "
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
                 " %s -serve %s -workers 2 2>&1", back, st2026, image);
        status = run(command, out, sizeof out);
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL Bugs10 SCHED-10: could not resume the image\n");
        } else
            expect(out, "==> 'sched10 true true delay true'",
                   "Bugs10 SCHED-10 the clock reads on across a resume on a "
                   "machine booted since");
    }
    unlink(probe);
    unlink(image);
    unlink(changes);
}

/*
 *  Bugs10 FILES-2, sockets.  FILES-2's shape in the socket layer: the
 *  words of a failed socket call were kept per worker thread and read by
 *  Socket class>>check: with two more primitives, so a process preempted
 *  in between raised a NetError with another process's words.  Six
 *  processes each listen where they cannot, three times in four thousand
 *  -- the odd ones on a port this probe holds, `Address already in use',
 *  the even ones on 192.0.2.1, an address no host here has, `Cannot
 *  assign requested address' -- beside FILES-2's three 1 ms timers at
 *  userInterruptPriority, and every NetError must carry its own process's
 *  words.  The words are filed under the process now.  Skipped where the
 *  host lets a socket bind an address it does not have.  Before:
 *  `sockets 24000 wrong 79', a number that varies from run to run.
 */
static void
bugs10_files2_sockets(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-files2-sockets.st");
    char        batch[512];
    int         status;

    if (write_file(probe,
        "| done lock bad total stop held port foreign |\n"
        "held := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 4.\n"
        "port := held localPort.\n"
        "foreign := [(ServerSocket listenOn: 0 address: '192.0.2.1' "
        "backlog: 4) close. true] on: NetError do: [:e | e return: false].\n"
        "foreign ifTrue: [held close. ^'binds a foreign address'].\n"
        "done := Semaphore new. lock := Mutex new. stop := false.\n"
        "bad := 0. total := 0.\n"
        "1 to: 3 do: [:t | [[stop] whileFalse: [(Delay forMilliseconds: 1) "
        "wait. 50 timesRepeat: [t * 3]]] forkAt: Processor "
        "userInterruptPriority].\n"
        "1 to: 6 do: [:id | [ | address want myBad myTotal text |\n"
        "  address := id odd ifTrue: ['127.0.0.1'] ifFalse: ['192.0.2.1'].\n"
        "  want := id odd ifTrue: ['in use'] ifFalse: ['assign'].\n"
        "  myBad := 0. myTotal := 0.\n"
        "  [1 to: 4000 do: [:k |\n"
        "     text := nil.\n"
        "     [(ServerSocket listenOn: port address: address backlog: 4) "
        "close] on: NetError do: [:e | text := e messageText. "
        "e return: nil].\n"
        "     myTotal := myTotal + 1.\n"
        "     (text notNil and: [(text indexOfSubCollection: want "
        "startingAt: 1) > 0]) ifFalse: [myBad := myBad + 1]]]\n"
        "   ensure: [lock critical: [bad := bad + myBad.\n"
        "     total := total + myTotal]. done signal]] "
        "forkAt: Processor userBackgroundPriority].\n"
        "6 timesRepeat: [done wait].\n"
        "stop := true. held close.\n"
        "^'sockets ', total printString, ' wrong ', bad printString\n")
        != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-2, sockets: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    status = serve(batch, 3, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 FILES-2, sockets: could not run the server\n");
    } else if (strstr(out, "==> 'binds a foreign address'")) {
        printf("  skipped Bugs10 FILES-2, sockets: this host binds an "
               "address it does not have\n");
    } else
        expect(out, "==> 'sockets 24000 wrong 0'",
               "Bugs10 FILES-2, sockets every NetError's words are its own "
               "process's");
    unlink(probe);
}

/*
 *  Bugs10 INTERP-4.  The depth a parked process keeps (Bugs09 INTERP-7)
 *  was taken back at the switch in unless a sender had been written
 *  since, and two writes did not count: one process cut its own stack
 *  from 2,000 frames to a few with swapSender: (and another with
 *  instVarAt:put:) and parked with the depth from before the cut, and a
 *  third, parked 2,000 deep, had its chain cut by another process with
 *  compareAndSwapSlot:from:to:, which did not move the epoch.  Each then
 *  recurses 1,500 under a ceiling of 3,000, which a stack a few frames
 *  deep is nowhere near.  One case at a time: run together, an edit
 *  one made moved the epoch for all and hid another's fault.  Before:
 *  `(spurious spurious spurious )'.
 */
static void
bugs10_interp4(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-interp4.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    if (write_file(probe,
        "| c r go done s here k cutter |\n"
        "c := Object subclass: #Bugs10I4 instanceVariableNames: ''\n"
        "  classVariableNames: '' poolDictionaries: '' category: 'Bugs10'.\n"
        "c compile: 'down: n then: aBlock ^n = 0 ifTrue: [aBlock value] "
        "ifFalse: [(self down: n - 1 then: aBlock) + 0]'\n"
        "  classified: 'probe' notifying: nil.\n"
        "c compile: 'rec: n ^n = 0 ifTrue: [0] ifFalse: [1 + (self rec: n - 1)]'\n"
        "  classified: 'probe' notifying: nil.\n"
        "r := Array new: 3. go := Semaphore new. done := Semaphore new.\n"
        "s := Semaphore new.\n"
        "cutter := [:i :how |\n"
        " [[c new down: 2000 then: [ | k1 | k1 := thisContext. 1995 "
        "timesRepeat: [k1 := k1 sender]. how value: thisContext value: k1. 0]]\n"
        "   on: RecursionDepthExceeded do: [:e | e return: #cutErr].\n"
        "  go wait.\n"
        "  r at: i put: ([c new rec: 1500] on: RecursionDepthExceeded do: "
        "[:e | e return: #spurious]).\n"
        "  done signal] fork.\n"
        " (Delay forMilliseconds: 300) wait. go signal. done wait].\n"
        "cutter value: 1 value: [:ctx :to | ctx swapSender: to].\n"
        "cutter value: 2 value: [:ctx :to | ctx instVarAt: 1 put: to].\n"
        "[[c new down: 2000 then: [here := thisContext. s wait.\n"
        "     r at: 3 put: ([c new rec: 1500] on: RecursionDepthExceeded do: "
        "[:e | e return: #spurious]). 0]]\n"
        "   on: RecursionDepthExceeded do: [:e | r at: 3 put: #cutErr].\n"
        " done signal] fork.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "k := here. 1990 timesRepeat: [k := k sender].\n"
        "here compareAndSwapSlot: 1 from: here sender to: k.\n"
        "s signal. done wait.\n"
        "Smalltalk removeClassNamed: #Bugs10I4.\n"
        "^r printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 INTERP-4: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 INTERP-4: could not write the batch\n");
        unlink(probe);
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_CALL_DEPTH=3000 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 INTERP-4: could not run the server\n");
    } else
        expect(out, "==> '(1500 1500 1500 )'",
               "Bugs10 INTERP-4 a stack cut by hand is counted from where "
               "it was cut");
    unlink(probe);
}

/*
 *  Bugs10 TESTS-1: a run's fixtures go however the run ends.  First the
 *  sweep at the start of a run: entries of st_test_dir named for a pid
 *  that is no process -- a child that has exited and been reaped -- a
 *  file and a directory with a file in it, go; one named for a running
 *  process (this one's parent) and one of this run's own stay.  Then the
 *  handler: a child of this run, given a fixture of its own and an empty
 *  table otherwise, sends itself SIGTERM, and must die of it with its
 *  fixture gone.  Before: the sweep did not exist and every entry stayed,
 *  and the child died of SIGTERM with its fixture still there.
 */
static void
bugs10_tests1(void)
{
    char        dead_file[1024];
    char        dead_dir[1024];
    char        dead_inner[1100];
    char        live_file[1024];
    char        signalled[1024];
    const char *own = fixture("bugs10-tests1-own.st");
    pid_t       child;
    int         status = 0;
    long        dead;
    int         ok;

    child = fork();
    if (child == 0)
        _exit(0);
    if (child < 0 || waitpid(child, &status, 0) != child) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-1: cannot make a pid that is gone\n");
        return;
    }
    dead = (long) child;
    snprintf(dead_file, sizeof dead_file, "%s/%ld-bugs10-tests1.im",
             st_test_dir(), dead);
    snprintf(dead_dir, sizeof dead_dir, "%s/%ld-bugs10-tests1-dir",
             st_test_dir(), dead);
    snprintf(dead_inner, sizeof dead_inner, "%s/inner.txt", dead_dir);
    snprintf(live_file, sizeof live_file, "%s/%ld-bugs10-tests1-live.im",
             st_test_dir(), (long) getppid());
    (void) mkdir(dead_dir, 0700);
    ok = write_file(dead_file, "left\n") == 0
      && write_file(dead_inner, "left\n") == 0
      && write_file(live_file, "running\n") == 0
      && write_file(own, "mine\n") == 0;
    (void) st_test_sweep_dead_runs();
    ++st_test_checks;
    if (!ok || access(dead_file, F_OK) == 0 || access(dead_dir, F_OK) == 0
     || access(live_file, F_OK) != 0 || access(own, F_OK) != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-1: the sweep should take a dead run's"
               " file (%s) and directory (%s) and leave a live run's (%s)"
               " and this run's (%s)\n",
               access(dead_file, F_OK) == 0 ? "left" : "gone",
               access(dead_dir, F_OK) == 0 ? "left" : "gone",
               access(live_file, F_OK) == 0 ? "kept" : "gone",
               access(own, F_OK) == 0 ? "kept" : "gone");
    }
    unlink(dead_inner);
    rmdir(dead_dir);
    unlink(dead_file);
    unlink(live_file);
    unlink(own);

    /*
     *  The child formats its fixture's name before it is forked, into a
     *  buffer of its own, so that nothing it does between the fork and
     *  the signal allocates: a run that has had threads may hold the
     *  allocator's lock in one that does not exist in the child.
     */
    snprintf(signalled, sizeof signalled, "%s/", st_test_dir());
    fflush(stdout);
    child = fork();
    if (child == 0) {
        static char path[1100];
        char        pid_text[24];
        int         fd;
        int         n = 0;
        long        me = (long) getpid();
        char        digits[24];

        do
            digits[n++] = (char) ('0' + me % 10);
        while ((me /= 10) > 0 && n < (int) sizeof digits);
        for (fd = 0; fd < n; ++fd)
            pid_text[fd] = digits[n - 1 - fd];
        pid_text[n] = '\0';
        strcpy(path, signalled);
        strcat(path, pid_text);
        strcat(path, "-bugs10-tests1-signalled.im");
        memset(fixtures_made, 0, sizeof fixtures_made);
        fixtures_made[0].name = "bugs10-tests1-signalled.im";
        fixtures_made[0].path = path;
        fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
        if (fd < 0)
            _exit(4);
        if (write(fd, "x\n", 2) != 2)
            _exit(4);
        close(fd);
        kill(getpid(), SIGTERM);
        _exit(3);
    }
    ++st_test_checks;
    if (child < 0 || waitpid(child, &status, 0) != child) {
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-1: cannot run the signalled child\n");
        return;
    }
    snprintf(signalled + strlen(signalled), sizeof signalled - strlen(signalled),
             "%ld-bugs10-tests1-signalled.im", (long) child);
    if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGTERM
     || access(signalled, F_OK) == 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-1: a run ended by SIGTERM should die of"
               " it (%s) with its fixtures gone (%s)\n",
               WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM
                   ? "it did" : "it did not",
               access(signalled, F_OK) == 0 ? "left" : "gone");
    }
    unlink(signalled);
}

/*
 *  Bugs10 TESTS-2: a parked process's chain rewritten from outside is
 *  counted again when the process comes back.  Bugs09 INTERP-7's memo
 *  hands a resumed process the depth it parked with only while no sender
 *  has been written since (chain_epoch), and nothing checked that half:
 *  with the epoch comparison taken out of ST_switch_to_context every
 *  check passed.  (Bugs10 INTERP-4's third case, a chain cut short from
 *  outside, catches it since; these are the other two the finding asks
 *  for.)  A process parked 10 frames deep has a chain 2,000 deep spliced
 *  under it -- another process's, parked for the purpose -- and is
 *  resumed to recurse 1,500 under ST_MAX_CALL_DEPTH=3000, which it must
 *  be told is too deep; it puts its own chain back before it returns.
 *  Then a process parked has a sender written that makes its chain a
 *  loop, and must be ended at the switch that finds it, never running
 *  the statement after its wait.  Expected `(told false )'; with the
 *  epoch comparison removed, `(1500 true )'.
 */
static void
bugs10_tests2(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-tests2.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    if (write_file(probe,
        "| c r s qs done here deep k saved ran p |\n"
        "c := Object subclass: #Bugs10T2 instanceVariableNames: ''\n"
        "  classVariableNames: '' poolDictionaries: '' category: 'Bugs10'.\n"
        "c compile: 'down: n then: aBlock ^n = 0 ifTrue: [aBlock value] "
        "ifFalse: [(self down: n - 1 then: aBlock) + 0]'\n"
        "  classified: 'probe' notifying: nil.\n"
        "c compile: 'rec: n ^n = 0 ifTrue: [0] ifFalse: [1 + (self rec: n - 1)]'\n"
        "  classified: 'probe' notifying: nil.\n"
        "r := Array new: 2. s := Semaphore new. qs := Semaphore new.\n"
        "done := Semaphore new. ran := false.\n"
        "[c new down: 2000 then: [deep := thisContext. qs wait. 0]] fork.\n"
        "[c new down: 10 then: [here := thisContext. s wait.\n"
        "    r at: 1 put: ([c new rec: 1500] on: RecursionDepthExceeded do: "
        "[:e | e return: #told]).\n"
        "    k instVarAt: 1 put: saved. 0].\n"
        "  done signal] fork.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "k := here. 5 timesRepeat: [k := k sender]. saved := k sender.\n"
        "k instVarAt: 1 put: deep.\n"
        "s signal. done wait. qs signal.\n"
        "p := [c new down: 10 then: [here := thisContext. s wait.\n"
        "    ran := true. 0]] fork.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "k := here sender sender. k instVarAt: 1 put: here.\n"
        "s signal. (Delay forMilliseconds: 300) wait.\n"
        "r at: 2 put: ran.\n"
        "Smalltalk removeClassNamed: #Bugs10T2.\n"
        "^r printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-2: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-2: could not write the batch\n");
        unlink(probe);
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_CALL_DEPTH=3000 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 TESTS-2: could not run the server\n");
    } else
        expect(out, "==> '(told false )'",
               "Bugs10 TESTS-2 a parked chain rewritten from outside is "
               "counted again at the switch in");
    unlink(probe);
}

/*
 *  Bugs10 OM-1: the second runaway that works for what it keeps.  Bugs09
 *  OM-2 told a process holding no lift within the slack once what it had
 *  kept reached the room left, which bugs9_om2's runaway, keeping every
 *  Array it makes, does after 5 collections; a runaway that prints, or
 *  copies, or makes a Symbol before each add: keeps a fraction of an
 *  object per collection beside the holder, and was told after 21, 46 to
 *  52, and 321 to 350 whole-table collections -- 355 and 20 s in the
 *  audit, for the third.  A process is told within the slack too once
 *  objects it made in two different rounds since it first needed room
 *  there have each outlived three collections (KEPT_AGE in om_mt.c): 5
 *  or 6, 5, and 8 or 9 here.  bugs9_om2's probe with B's body changed,
 *  collections counted between the two reports and held to the same 15.
 *
 *  And then what the rule must not do: a process within the slack of a
 *  handler's data that stays, churning the third body for three seconds
 *  and keeping none of it, is never told -- the bystander the owner's
 *  decision on Bugs10 OM-2 spares.  It is here so that a later rule that
 *  tells by what is made, not by what is kept, fails.
 *
 *  It passed where it was written and failed in every full run of the
 *  suite after, answering `(A 7 true true )': told seven times (Bugs10
 *  OM-1, the bystander told by position).  Its file's path is in the
 *  batch line, so its length -- this run's process id is in it -- moves
 *  every allocation after it, and with them where the first runaway was
 *  told and how much room its data left: some 250 entries a collection
 *  at most lengths, 187 at some, and there a turn of the loop, six or
 *  seven hundred fresh entries, ran across three collections and four,
 *  and its own on:do:'s two closures and its two OrderedCollections,
 *  made in two rounds, outlived three of them.  Run by hand at path
 *  lengths a character apart, 6 of 25 answered `(A 3 true true )' to
 *  `(A 7 true true )' on the old rule -- one length in three over some
 *  stretches, none over a stretch of six.  What a frame on the stack
 *  holds is not counted now (kept_unheld_rounds in om_mt.c), and it
 *  answers `(A 0 true true )' at 30 of 30 lengths; the probe is run at
 *  ten lengths a character apart, so that a position at which it is told
 *  cannot hide behind the one this run's path happens to give.
 *
 *  The runaways' probe gives the second runaway room of its own, a spare
 *  300 Arrays the holder drops in its handler, where it used to leave it
 *  whatever the first runaway's tell left: some 250 entries a collection
 *  at most lengths of the path, and 25 at one in ten, where the first
 *  runaway went round its loop five more collections before it was told.
 *  At 25 a turn of the churning body spans 26 collections, so it has
 *  kept nothing in the first 15 that the bystander does not hold as
 *  well, and a rule that spares the bystander cannot tell it within
 *  them: the old rule told it after 14 there, and the Symbol body after
 *  9, for their turns' own objects, which is what told the bystander;
 *  counting what they keep, 64 and 13.  The bound is the rule's, not the
 *  position's; with the room given, the three bodies are told after 5,
 *  5 or 6, and 5 to 8 collections at ten lengths of the path, twice
 *  over, and each is run at three here.
 */
static int
bugs10_om1_run(const char *name, const char *body, char *out, size_t len)
{
    char        text[2048];
    int         collections = 0;
    const char *a;
    const char *b;
    const char *p;

    snprintf(text, sizeof text,
        "| hold aDone bDone resA resB runB |\n"
        "hold := Semaphore new. aDone := Semaphore new.\n"
        "bDone := Semaphore new.\n"
        "runB := [ | b n | n := 0. resB := [b := OrderedCollection new.\n"
        "      [%s] repeat]\n"
        "    on: OutOfMemory do: [:e |\n"
        "      nil reportOnStandardError: 'OM-1 MARK B'. b := nil.\n"
        "      hold signal. e return: #B]. bDone signal].\n"
        "[ | a spare | spare := (1 to: 300) collect: [:i | Array new: 1].\n"
        "    resA := [a := OrderedCollection new.\n"
        "      [a add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e |\n"
        "      nil reportOnStandardError: 'OM-1 MARK A'. spare := nil.\n"
        "      runB fork.\n"
        "      hold wait. a := nil. e return: #A]. aDone signal] fork.\n"
        "aDone wait. bDone wait.\n"
        "^{resA. resB. [(1 to: 2000) collect: [:i | Array new: 1]. #fine]\n"
        "    on: OutOfMemory do: [:e | e return: #told]}\n", body);
    ++st_test_checks;
    if (bugs8_om1_run(name, text, 2, out, len) < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 OM-1: could not run the server for %s\n", name);
        return -1;
    }
    a = strstr(out, "OM-1 MARK A");
    b = a ? strstr(a, "OM-1 MARK B") : NULL;
    ++st_test_checks;
    if (!a || !b) {
        ++st_test_failures;
        printf("  FAIL Bugs10 OM-1: the two reports are missing for %s\n",
               name);
        return -1;
    }
    for (p = a; (p = strstr(p, "  gc #")) != NULL && p < b; p += 6)
        ++collections;
    return collections;
}

static void
bugs10_om1(void)
{
    static char out[65536];
    /*
     *  Each body at three lengths of its probe's path, as the bystander
     *  is run at ten (see above).
     */
    static const struct {
        const char *name;
        const char *body;
    } shapes[] = {
        { "bugs10-om1-print.st", "n := n + 1. b add: n printString" },
        { "bugs10-om1-printx.st", "n := n + 1. b add: n printString" },
        { "bugs10-om1-printxx.st", "n := n + 1. b add: n printString" },
        { "bugs10-om1-symbol.st",
          "n := n + 1. b add: (n printString , n printString reversed) "
          "asSymbol printString size printString" },
        { "bugs10-om1-symbolx.st",
          "n := n + 1. b add: (n printString , n printString reversed) "
          "asSymbol printString size printString" },
        { "bugs10-om1-symbolxx.st",
          "n := n + 1. b add: (n printString , n printString reversed) "
          "asSymbol printString size printString" },
        { "bugs10-om1-churn.st",
          "n := n + 1. b add: ((1 to: 40) asOrderedCollection collect: "
          "[:i | i * n]) asArray size printString" },
        { "bugs10-om1-churnx.st",
          "n := n + 1. b add: ((1 to: 40) asOrderedCollection collect: "
          "[:i | i * n]) asArray size printString" },
        { "bugs10-om1-churnxx.st",
          "n := n + 1. b add: ((1 to: 40) asOrderedCollection collect: "
          "[:i | i * n]) asArray size printString" },
    };
    /*
     *  The bystander's probe at ten lengths of its path, a character
     *  apart: see above (Bugs10 OM-1, the bystander told by position).
     */
    static const char *const bystanders[] = {
        "bugs10-om1-bystander.st",
        "bugs10-om1-bystanderx.st",
        "bugs10-om1-bystanderxx.st",
        "bugs10-om1-bystanderxxx.st",
        "bugs10-om1-bystanderxxxx.st",
        "bugs10-om1-bystanderxxxxx.st",
        "bugs10-om1-bystanderxxxxxx.st",
        "bugs10-om1-bystanderxxxxxxx.st",
        "bugs10-om1-bystanderxxxxxxxx.st",
        "bugs10-om1-bystanderxxxxxxxxx.st",
    };
    size_t      i;
    int         status;

    for (i = 0; i < sizeof shapes / sizeof shapes[0]; ++i) {
        int     collections = bugs10_om1_run(shapes[i].name, shapes[i].body,
                                             out, sizeof out);

        if (collections < 0)
            continue;           /*  reported  */
        printf("  OM-1: the second runaway (%s) was told after %d "
               "collections\n", shapes[i].name, collections);
        expect(out, "==> (A B fine )",
               "Bugs10 OM-1 both runaways told, and a process needing room "
               "after both handlers is not");
        ++st_test_checks;
        if (collections > 15) {
            ++st_test_failures;
            printf("  FAIL Bugs10 OM-1: the second runaway (%s) was told "
                   "after %d collections, want 15 or fewer\n",
                   shapes[i].name, collections);
        }
    }

    for (i = 0; i < sizeof bystanders / sizeof bystanders[0]; ++i) {
        const char *answer;
        const char *end;

        status = bugs8_om1_run(bystanders[i],
            "| keep res t0 n told |\n"
            "keep := OrderedCollection new.\n"
            "res := [[keep add: (Array new: 1)] repeat]\n"
            "    on: OutOfMemory do: [:e | e return: #A].\n"
            "Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
            "t0 := Time millisecondClockValue. n := 0. told := 0.\n"
            "[Time millisecondClockValue - t0 < 3000] whileTrue: [\n"
            "    [n := n + 1. ((1 to: 40) asOrderedCollection collect: "
            "[:i | i * n]) asArray size printString]\n"
            "        on: OutOfMemory do: [:e | told := told + 1. "
            "e return: 0]].\n"
            "^{res. told. n > 0. keep size > 0}\n",
            2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL Bugs10 OM-1: could not run the server for the "
                   "bystander (%s)\n", bystanders[i]);
            continue;
        }
        ++st_test_checks;
        if (!strstr(out, "contentsOfEntireFile ==> (A 0 true true )")) {
            answer = strstr(out, "contentsOfEntireFile ==> ");
            answer = answer ? answer + strlen("contentsOfEntireFile ==> ")
                            : "(no answer)";
            end = strchr(answer, '\n');
            ++st_test_failures;
            printf("  FAIL Bugs10 OM-1 a process churning beside another's "
                   "data, keeping nothing, is not told: %s answered "
                   "%.*s, want (A 0 true true )\n", bystanders[i],
                   end ? (int) (end - answer) : 80, answer);
        }
        expect(out, "3 + 4 ==> 7", "Bugs10 OM-1 the pool carried on");
    }
}

/*
 *  The Symbols lock left held by an OutOfMemory, found beside Bugs10
 *  OM-2.  A handler's data stays and holds the table at its ceiling --
 *  the bystander's state of bugs10_om1, the owner's decision on OM-2 --
 *  and a loop beside it interns a Symbol a turn and retries on
 *  OutOfMemory.
 *  Every asSymbol takes the Symbols lock, LibraryLocks class>>
 *  holdingSymbols:, a Mutex, and gives it back in two unwind blocks:
 *  critical:'s `owner == me ifTrue: [self release]' and release's
 *  `[owner := nil] ensure: [semaphore signal]'.  An unwind block is
 *  disarmed before it runs, and an OutOfMemory replaces the send it is
 *  told at: told in hasReturnedFromCurtailedReceiver, runUnwindBlock's
 *  first send after the disarm of release's frame, the lock was left
 *  with no owner and its Semaphore unsignalled, and the next asSymbol
 *  waited for ever -- `every process is blocked', three runs in three of
 *  this probe on 1.2; told there for critical:'s own frame, the lock
 *  stayed held by the loop and its next asSymbol raised `Mutex is
 *  already held by this process', which the same loop handling each
 *  turn's OutOfMemory on its own got three in three.  An unwind block is
 *  given room now, and not told (cleanup_lift_locked in src/om/om_mt.c):
 *  the loop runs its four seconds, told at refusals outside the
 *  give-back, and the Symbols lock interns a fresh Symbol after,
 *  `(A true true true )' three in three.
 */
static void
bugs10_symbols_lock(void)
{
    static char out[65536];
    int         status;

    status = bugs8_om1_run("bugs10-symbols-lock.st",
        "| keep res t0 n kept |\n"
        "keep := OrderedCollection new.\n"
        "res := [[keep add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: #A].\n"
        "Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "t0 := Time millisecondClockValue. n := 0.\n"
        "[[Time millisecondClockValue - t0 < 4000] whileTrue: [n := n + 1.\n"
        "    (n printString , n printString reversed) asSymbol printString "
        "size printString]]\n"
        "        on: OutOfMemory do: [:e | e retry].\n"
        "kept := keep size > 0. keep := nil. Smalltalk garbageCollect.\n"
        "^{res. n > 0. kept. #fresh asString asSymbol == #fresh}\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 the Symbols lock: could not run the server\n");
        return;
    }
    expect_absent(out, "every process is blocked",
                  "Bugs10 the Symbols lock is not left held by an "
                  "OutOfMemory");
    expect(out, "==> (A true true true )",
           "Bugs10 the Symbols lock: the loop interning Symbols beside a "
           "handler's data answers");
    expect(out, "3 + 4 ==> 7", "Bugs10 the Symbols lock: the pool carried "
                               "on");
}

/*
 *  Bugs10 SIDE-6: ensure:'s own send of runUnwindBlock.  Mutex>>release
 *  is `[owner := nil] ensure: [semaphore signal]', and once its block has
 *  run, ensure: sends `thisContext runUnwindBlock'; an OutOfMemory told
 *  in place of that send left the frame armed, so the signal came when
 *  the error unwound past it -- after the handler, which saw a Mutex with
 *  no owner and no signal, and one that took the same Mutex there waited
 *  for good.  Each trial fills the table to within 3,000 entries of where
 *  a first run was told, plus one more entry per trial, and then loops
 *  `m acquire.  m release' keeping an Array a turn, so that the telling
 *  lands on each of the loop's allocations in turn; the handler asks
 *  whether the Mutex is in that state, and the trial whether it says
 *  what its semaphore says once the error has unwound.  Before: 2 to 4 of
 *  the 24 trials told in that send, `(4 0 true )'.  The ensure: frame's
 *  send to itself is not refused now (put_off_frame in
 *  src/interp/interp.c).  The last element says the tellings landed in
 *  the Mutex's own methods at all.
 */
static void
bugs10_side6(void)
{
    static char out[1048576];   /*  the collector's log of 24 fills  */
    int         status;

    status = bugs8_om1_run("bugs10-side6.st",
        "| m keep n0 traps bads inMutex |\n"
        "keep := Array new: 1100000. n0 := 0. traps := 0. bads := 0. "
        "inMutex := 0.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "0 to: 23 do: [:pad |\n"
        "  m := Mutex new. keep := Array new: 1100000.\n"
        "  Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "  [ | i | i := 0.\n"
        "    1 to: n0 - 3000 + pad do: [:j | keep at: (i := i + 1) put: "
        "(Array new: 1)].\n"
        "    [m acquire. m release. keep at: (i := i + 1) put: "
        "(Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | | c |\n"
        "        (m owner isNil and: [((m instVarAt: 1) instVarAt: 3) = 0])\n"
        "          ifTrue: [traps := traps + 1].\n"
        "        c := thisContext.\n"
        "        [c notNil and: [(c printString endsWith: '>>outOfMemory') "
        "not]]\n"
        "          whileTrue: [c := c sender].\n"
        "        [c notNil and: [c sender notNil]] whileTrue: [\n"
        "          (c printString includesSubstring: 'Mutex')\n"
        "            ifTrue: [inMutex := inMutex + 1. c := nil]\n"
        "            ifFalse: [c := c sender]].\n"
        "        e return: nil].\n"
        "  keep := nil.\n"
        "  (m isHeld = (((m instVarAt: 1) instVarAt: 3) = 1))\n"
        "    ifTrue: [bads := bads + 1]].\n"
        "Smalltalk garbageCollect.\n"
        "^{traps. bads. inMutex > 10}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-6: could not run the server\n");
        return;
    }
    expect(out, "==> (0 0 true )",
           "Bugs10 SIDE-6 no handler sees a Mutex>>release cut off at "
           "ensure:'s send of runUnwindBlock");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-6 the pool carried on");
}

/*
 *  Bugs10 SIDE-4: Monitor>>waitForChangeWithin: scheduled its timer, and
 *  retired it in the handler's take-back, inside the on: Exception do:
 *  that guards the wait.  schedule and retire hold Delay's AccessProtect,
 *  a Semaphore, and a handler runs before anything unwinds, so an error
 *  the VM raised inside schedule's section -- RecursionDepthExceeded at a
 *  send in armTimer -- reached the guard's handler with AccessProtect
 *  still this process's, and `timer retire' there waited on it for good,
 *  every Delay in the image with it.  waitForChangeWithin: at the bottom
 *  of a recursion inside critical: at 91 depths around a ceiling of 2000,
 *  each trial asking inside the section that the monitor is this
 *  process's at depth 1 and afterwards that it is free.  Here, not in
 *  test_image, because what it did was stop the image: before, `every
 *  process is blocked' at depth 1962 (on 1.2 as on the SIDE-3 build).
 *  The told and untold counts say the depths straddle the ceiling.
 */
static void
bugs10_side4(void)
{
    static char out[65536];
    const char *probe = fixture("bugs10-side4.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    if (write_file(probe,
        "| rec m held free bad deep ok r |\n"
        "rec := nil.\n"
        "rec := [:i :blk | i = 0 ifTrue: [blk value]\n"
        "  ifFalse: [rec value: i - 1 value: blk]].\n"
        "free := [:mon | (mon instVarAt: 3) isNil and: [(mon instVarAt: 4) = 0\n"
        "  and: [(mon instVarAt: 1) isHeld not\n"
        "  and: [(((mon instVarAt: 1) instVarAt: 1) instVarAt: 3) = 1\n"
        "  and: [(mon instVarAt: 2) isEmpty]]]]].\n"
        "bad := OrderedCollection new. deep := 0. ok := 0.\n"
        "1920 to: 2010 do: [:d |\n"
        "  m := Monitor new. held := nil.\n"
        "  m critical: [\n"
        "    r := [rec value: d value: [m waitForChangeWithin: 1]. #ok]\n"
        "      on: RecursionDepthExceeded do: [:e | e return: #deep].\n"
        "    held := m isHeldByActiveProcess\n"
        "      and: [(m instVarAt: 1) owner == Processor activeProcess\n"
        "      and: [(m instVarAt: 4) = 1]]].\n"
        "  r == #deep ifTrue: [deep := deep + 1] ifFalse: [ok := ok + 1].\n"
        "  (held and: [free value: m]) ifFalse: [bad add: d]].\n"
        "(Delay forMilliseconds: 5) wait.\n"
        "^{bad asArray. deep > 0. ok > 0} printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-4: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-4: could not write the batch\n");
        unlink(probe);
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_CALL_DEPTH=2000 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-4: could not run the server\n");
    } else {
        expect(out, "==> '(() true true )'",
               "Bugs10 SIDE-4 an error inside the timer's schedule does not "
               "reach the waiter's handler holding AccessProtect");
        expect_absent(out, "every process is blocked",
                      "Bugs10 SIDE-4 the image did not stop");
        expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-4 the pool carried on");
    }
    unlink(probe);
}

/*
 *  Bugs10 SIDE-5: Delay class>>holdingAccessProtect: raised the caller to
 *  the timing priority before its ensure: was entered, and Delay>>wait
 *  queued the Delay before its own; an OutOfMemory told at the closures
 *  or at the send of ensure: between left the process at the timing
 *  priority for good, or the Delay queued with nothing to retire it.
 *  The table is filled to within 600 entries of where a first run was
 *  told, and each of forty trials keeps one entry more than the last and
 *  then waits on a fresh zero-millisecond Delay in a loop that keeps an
 *  Array a turn, so that the telling lands on each of the wait's
 *  allocations in turn; after each, the process's priority must be what
 *  it was and the trial's Delay out of the queue.  Before: 2 to 7 of the
 *  forty trials left the priority raised, `(40 (5 6 7 8 21 23 39 ) )'.
 */
static void
bugs10_side5(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side5.st",
        "| keep extra pads n0 bad p0 pool told |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. pads := Array new: 100.\n"
        "p0 := Processor activeProcess priority. pool := Delay classPool.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad | | dl |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  [ | i | i := 0.\n"
        "    [dl := Delay forMilliseconds: 0. dl wait.\n"
        "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1. e return: nil].\n"
        "  extra := nil.\n"
        "  Processor activeProcess priority ~= p0 ifTrue: [\n"
        "    bad add: pad. Processor activeProcess priority: p0].\n"
        "  ((pool at: #ActiveDelay) == dl\n"
        "    or: [(pool at: #SuspendedDelays) includes: dl])\n"
        "      ifTrue: [bad add: pad negated]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-5: could not run the server\n");
        return;
    }
    expect(out, "==> (40 () )",
           "Bugs10 SIDE-5 a Delay wait told OutOfMemory leaves its priority "
           "and the queue as they were");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-5 the pool carried on");
}

/*
 *  Bugs10 SIDE-10: Delay>>scheduleMarking: made a shorter Delay the head
 *  and only then put the head it displaced onto SuspendedDelays, so an
 *  OutOfMemory told at that add -- at its sends, or where the collection
 *  grows -- left the displaced Delay neither the head nor queued, and its
 *  waiter slept for good.  A process waits on a 60-second Delay, the
 *  table is filled to within 600 entries of where a first run was told,
 *  and each of forty trials keeps one entry more than the last and then
 *  waits on fresh zero-millisecond Delays in a loop that keeps an Array a
 *  turn, each displacing the long one; after each trial the long Delay
 *  must still be the head or queued.  Before: lost at 6 to 8 trials of
 *  forty, `(40 (1 2 3 4 5 6 11 32 ) )', the OutOfMemory told at the add,
 *  inside it, or at the send before it.  activate queues the old head
 *  first and publishes the new one last.
 */
static void
bugs10_side10(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side10.st",
        "| keep extra pads n0 bad pool told bd b queued |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. pads := Array new: 100. pool := Delay classPool.\n"
        "queued := [:x | (pool at: #ActiveDelay) == x\n"
        "  or: [(pool at: #SuspendedDelays) includes: x]].\n"
        "bd := Delay forMilliseconds: 60000. b := [bd wait] fork.\n"
        "(Delay forMilliseconds: 5) wait.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad | | dl |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  [ | i | i := 0.\n"
        "    [dl := Delay forMilliseconds: 0. dl wait.\n"
        "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1. e return: nil].\n"
        "  extra := nil.\n"
        "  (queued value: bd) ifFalse: [\n"
        "    bad add: pad. b terminate.\n"
        "    bd := Delay forMilliseconds: 60000. b := [bd wait] fork.\n"
        "    (Delay forMilliseconds: 5) wait]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "b terminate.\n"
        "^{told. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-10: could not run the server\n");
        return;
    }
    expect(out, "==> (40 () )",
           "Bugs10 SIDE-10 a Delay displaced from the head by a schedule "
           "told OutOfMemory stays queued");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-10 the pool carried on");
}

/*
 *  Bugs10 SIDE-11, the owner's decision of 2026-11-28: the VM puts off
 *  its own two errors inside Delay's AccessProtect section, as it does in
 *  an unwind block.  Raised there, an OutOfMemory or RecursionDepthExceeded
 *  reached its handler with the timer queue's lock held, and a handler
 *  that waited on a Delay waited for good on the lock its own process
 *  held, every Delay in the image behind it.  `holding' asks, from the
 *  handler, whether a Semaphore>>critical: of AccessProtect on this stack
 *  has the lock (its `got' cell, in the frame's temporary vector); a
 *  handler that does not hold it waits a millisecond on a Delay, as a
 *  retry would.  The depth sweep runs a Delay wait at the bottom of a
 *  recursion at 91 depths around a ceiling of 2000: before, told inside
 *  the section at four depths, `((1972 1973 1974 1975 ) true true )', and
 *  with the handler waiting on a Delay at every depth the image stopped
 *  with `every process is blocked'.  The table sweep fills the table to
 *  within 600 entries of where a first run was told and waits on fresh
 *  zero-millisecond Delays in a loop that keeps an Array a turn: before,
 *  told inside the section at 9 to 16 trials of 40.  Frames of
 *  holdingAccessProtect: and holdingAccessProtectForSnapshot:thenGiveBack:
 *  are marked 196, and put_off_frame in src/interp/interp.c answers them.
 */
static void
bugs10_side11(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    const char *probe = fixture("bugs10-side11.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    if (write_file(probe,
        "| rec r bad deep ok ap crit holding |\n"
        "rec := nil. bad := OrderedCollection new. deep := 0. ok := 0.\n"
        "ap := Delay classPool at: #AccessProtect.\n"
        "crit := Semaphore compiledMethodAt: #critical:.\n"
        "holding := [ | c g | c := thisContext. g := nil.\n"
        "  [c notNil and: [g isNil]] whileTrue: [\n"
        "    (c method == crit and: [c receiver == ap\n"
        "      and: [(c tempAt: 2) class == Array]]) ifTrue: [\n"
        "        g := c tempAt: 2.\n"
        "        (g at: 1) class == Array ifTrue: [g := g at: 1]].\n"
        "    c := c sender].\n"
        "  g notNil and: [(g at: 1) == true]].\n"
        "rec := [:i :blk | i = 0 ifTrue: [blk value]\n"
        "  ifFalse: [rec value: i - 1 value: blk]].\n"
        "1920 to: 2010 do: [:d |\n"
        "  r := [rec value: d value: [(Delay forMilliseconds: 1) wait]. #ok]\n"
        "    on: RecursionDepthExceeded do: [:e |\n"
        "      holding value ifTrue: [bad add: d]\n"
        "        ifFalse: [(Delay forMilliseconds: 1) wait].\n"
        "      e return: #deep].\n"
        "  r == #deep ifTrue: [deep := deep + 1] ifFalse: [ok := ok + 1]].\n"
        "^{bad asArray. deep > 0. ok > 0} printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-11: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-11: could not write the batch\n");
        unlink(probe);
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_CALL_DEPTH=2000 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-11: could not run the server\n");
    } else {
        expect(out, "==> '(() true true )'",
               "Bugs10 SIDE-11 RecursionDepthExceeded is not raised inside "
               "Delay's AccessProtect section");
        expect_absent(out, "every process is blocked",
                      "Bugs10 SIDE-11 the image did not stop");
        expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-11 the pool carried on");
    }
    unlink(probe);

    status = bugs8_om1_run("bugs10-side11-om.st",
        "| keep extra pads n0 bad told ap crit holding |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. pads := Array new: 100.\n"
        "ap := Delay classPool at: #AccessProtect.\n"
        "crit := Semaphore compiledMethodAt: #critical:.\n"
        "holding := [ | c g | c := thisContext. g := nil.\n"
        "  [c notNil and: [g isNil]] whileTrue: [\n"
        "    (c method == crit and: [c receiver == ap\n"
        "      and: [(c tempAt: 2) class == Array]]) ifTrue: [\n"
        "        g := c tempAt: 2.\n"
        "        (g at: 1) class == Array ifTrue: [g := g at: 1]].\n"
        "    c := c sender].\n"
        "  g notNil and: [(g at: 1) == true]].\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  [ | i | i := 0.\n"
        "    [(Delay forMilliseconds: 0) wait.\n"
        "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1.\n"
        "        holding value ifTrue: [bad add: pad]. e return: nil].\n"
        "  extra := nil].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-11: could not run the table sweep\n");
        return;
    }
    expect(out, "==> (40 () )",
           "Bugs10 SIDE-11 OutOfMemory is not raised inside Delay's "
           "AccessProtect section");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-11 the pool carried on after "
           "the table sweep");
}

/*
 *  Bugs10 SIDE-11, the refusal raised outside the section: an error a
 *  section of Delay's AccessProtect raised itself was not the VM's and
 *  was not put off, and reached its handler with the lock held, where a
 *  handler that waited on a Delay waited for good.  A second wait on a
 *  Delay already waiting (1983's setResumption refusing it), a wait on a
 *  Delay made with new (NonBooleanReceiver, its delayInProgress nil), an
 *  Error inside the snapshot's hold, and one in the block that hands the
 *  hold its clocks, which also left the lock held for good; each handler
 *  pauses a millisecond on a Delay, as a retry would.  Before: the first
 *  stopped the image with `every process is blocked'.  The refusals are
 *  decided inside and raised once the lock is given back, and the hold
 *  raises what it caught once it has given the lock back.  The first
 *  handler also says it runs at the waiter's own priority, no longer the
 *  timing priority the section is held at.
 */
static void
bugs10_side11_refusal(void)
{
    bugs7_probe("bugs10-side11-refusal.st",
        "| d p0 r u s c |\n"
        "p0 := Processor activeProcess priority.\n"
        "d := Delay forMilliseconds: 300.\n"
        "[d wait] fork.\n"
        "(Delay forMilliseconds: 5) wait.\n"
        "r := [d wait. #again] on: Error do: [:e |\n"
        "  (Delay forMilliseconds: 1) wait.\n"
        "  {e messageText = 'This Delay is already waiting'.\n"
        "   Processor activeProcess priority = p0}].\n"
        "u := [Delay new wait. #woke] on: Error do: [:e |\n"
        "  (Delay forMilliseconds: 1) wait.\n"
        "  e messageText = 'uninitialized Delay'].\n"
        "s := [Delay holdingAccessProtectForSnapshot: [nil error: 'written']\n"
        "    thenGiveBack: [nil]]\n"
        "  on: Error do: [:e | (Delay forMilliseconds: 1) wait.\n"
        "    e messageText = 'written'].\n"
        "c := [Delay holdingAccessProtectForSnapshot: [#done]\n"
        "    thenGiveBack: [nil error: 'clocks']]\n"
        "  on: Error do: [:e | (Delay forMilliseconds: 1) wait.\n"
        "    e messageText = 'clocks'].\n"
        "(Delay forMilliseconds: 400) wait.\n"
        "^{r. u. s. c. (Delay forMilliseconds: 1) wait; yourself} printString\n",
        2, "==> '((true true ) true true true a Delay )'",
        "Bugs10 SIDE-11 a refusal inside Delay's AccessProtect section is "
        "raised once the lock is given back");
}

/*
 *  Bugs10 SIDE-8, the pool: RestConnectionPool>>acquire drew a connection
 *  from its queue and only then sent closedMark, critical: and lent add:,
 *  with nothing to put it back, so an OutOfMemory told at any of them took
 *  the connection out of the pool for good -- in no queue, in no lent set,
 *  and not in the caller's hands.  SIDE-5's sweep: the table filled to
 *  within 600 entries of where a first run was told, and each of forty
 *  trials keeps one entry more than the last and then acquires from a
 *  pool of two stand-in connections and gives each back, in an unwind
 *  block so that the probe's own giving back is not cut short, keeping an
 *  Array a turn.  After each, the two must be in the queue or lent.
 *  Before: 8 of the 40 trials lost one, `(40 (0 2 7 18 33 35 36 37 ) )'.
 */
static void
bugs10_side8_pool(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side8-pool.st",
        "| keep extra pads n0 bad told pool q |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. pads := Array new: 100.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  pool := RestConnectionPool on: 'none' size: 2.\n"
        "  q := pool instVarAt: 2. q nextPut: 'c1' copy; nextPut: 'c2' copy.\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  [ | i c | i := 0.\n"
        "    [c := pool acquire.\n"
        "     [] ensure: [(pool instVarAt: 6) remove: c. q nextPut: c].\n"
        "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1. e return: nil].\n"
        "  extra := nil.\n"
        "  pool available + pool lentCount ~= 2 ifTrue: [bad add: pad]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-8 pool: could not run the server\n");
        return;
    }
    expect(out, "==> (40 () )",
           "Bugs10 SIDE-8 an acquire told OutOfMemory leaves the pool's "
           "connections in it");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-8 pool: the pool carried on");
}

/*
 *  Bugs10 SIDE-8, the server's count: HttpServer>>serve: counted a
 *  connection and then made its HttpConnection, made it known and forked
 *  its process, and that process made five objects before its ensure:
 *  existed -- with nothing at any of them to give the place back.  Each
 *  of twenty trials makes forty accepted sockets, fills the table until
 *  it is told, lets go of sixty entries and one more per trial, and serves
 *  the sockets one after another on a server that is not running, keeping
 *  an Array a turn: each connection's process closes its socket at once
 *  and gives its place back.  After each, the count must be 0 and live
 *  empty.  The fill is held in 20,000 slots: the room a trial finds is
 *  the 3,000 entries left and what the last trial's connections leave
 *  to collect, which outgrew 4,000 once.
 *  Before: 16 of the 20 trials left the count at 1, and the run
 *  took 28 s where it takes 10 (forty trials took more than the minute
 *  the server is given, with the collector's log on and the machine
 *  busy).  The OutOfMemory reports and the `http: connection:' lines
 *  are the tellings landing in the connections' processes, which now
 *  end once their close-out has run.
 */
static void
bugs10_side8_serve(void)
{
    static char out[1048576];   /*  twenty trials' reports  */
    int         status;

    status = bugs8_om1_run("bugs10-side8-serve.st",
        "| keep extra more n0 bad told ls srv clients servers |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0.\n"
        "ls := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 128.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 3000 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 19 do: [:pad | | j |\n"
        "  srv := HttpServer new.\n"
        "  clients := Array new: 40. servers := Array new: 40.\n"
        "  1 to: 40 do: [:k |\n"
        "    clients at: k put: (Socket connectTo: '127.0.0.1' port: ls "
        "localPort).\n"
        "    servers at: k put: ls accept].\n"
        "  extra := Array new: 20000. more := Array new: 4000. j := 0.\n"
        "  Smalltalk garbageCollect.\n"
        "  [[extra at: (j := j + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "  j - 60 - pad to: j do: [:k | extra at: k put: nil].\n"
        "  Smalltalk garbageCollect.\n"
        "  [ | i | i := 0.\n"
        "    [i < 40] whileTrue: [srv serve: (servers at: i + 1).\n"
        "     more at: (i := i + 1) put: (Array new: 1)]]\n"
        "      on: OutOfMemory do: [:e | told := told + 1. e return: nil].\n"
        "  extra := more := nil.\n"
        "  Smalltalk garbageCollect.\n"
        "  (Delay forMilliseconds: 100) wait.\n"
        "  clients do: [:c | [c close] on: Error do: [:e | nil]].\n"
        "  servers do: [:c | [c close] on: Error do: [:e | nil]].\n"
        "  (Delay forMilliseconds: 100) wait.\n"
        "  ((srv instVarAt: 14) ~= 0 or: [(srv instVarAt: 19) notEmpty])\n"
        "    ifTrue: [bad add: pad]].\n"
        "ls close.\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told > 15. bad asArray}\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-8 serve: could not run the server\n");
        return;
    }
    expect(out, "==> (true () )",
           "Bugs10 SIDE-8 a connection told OutOfMemory gives its place in "
           "the server's count back");
    /*
     *  Bugs10 SIDE-39: the run is two workers within a hundred entries of
     *  the ceiling, and a magazine refill took the whole of the chain's
     *  last few dozen entries, so the other worker found it dry and
     *  collected the whole table for the handful its own churn had made:
     *  60 to 771 collections that reclaimed fewer than ten entries in eight
     *  runs, 399 to 1,514 collections in all, and now and then more than
     *  the minute the server is given.  A refill takes its share of a
     *  short chain now: 5 to 17 such collections in six runs, 377 to 542
     *  in all, 18 to 25 s.  Forty is far from both, and the count does
     *  not depend on where in the run the collections fall.
     */
    {
        unsigned    tiny = om_collections_reclaiming_under(out, 10);

        ++st_test_checks;
        if (tiny >= 40) {
            ++st_test_failures;
            printf("  FAIL Bugs10 SIDE-39: %u collections reclaimed fewer"
                   " than ten entries, want fewer than 40\n", tiny);
        }
    }
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-8 serve: the pool carried on");
}

/*
 *  Bugs10 SIDE-12: OrderedCollection>>moveBasicFrom:to:by: moved the
 *  slots and then allocated the Array of nils it cleared the vacated
 *  ones with, and its callers moved firstIndex and lastIndex once it had
 *  returned, so an OutOfMemory there left the slots moved and the
 *  indices not -- the collection garbled.  The sweep for that shape found
 *  it in four more places: removeFirst: and removeLast: took elements
 *  off one at a time into an answer that an OutOfMemory never handed
 *  back, and SortedCollection>>addAll:'s fast path and sortBlock: changed
 *  the collection and then re-sorted it, and reSort put the sorted
 *  elements back a send at a time.  Each case makes a fresh collection
 *  and does one thing to it in a loop that keeps an Array a turn, the
 *  table filled to within 600 entries of where a first run was told and
 *  one entry more kept for each trial, and after each trial the
 *  collection being worked on when the OutOfMemory came must hold what
 *  it held or what the operation makes, with nil in every slot outside
 *  its indices -- and a SortedCollection must be in the order its block
 *  says.  Two runs, so that each stays well inside the server's limit:
 *  the slides, forty trials each, and the rest, twenty each, where every
 *  other trial or so was hit.  Before, in one run of forty each:
 *  addFirst: 4 of 40 reading (1 2 3 1 2 ), addLast: 3 reading (5 6 7 8 7
 *  8 ), `removeFirst: 3' 12 answering (2 3 4 5 ) or (3 4 5 ), `removeLast:
 *  3' 21, `addAll: #(4 2)' on 1 3 5 17 leaving (1 3 5 4 2 ) or (1 3 5 4 ),
 *  and sortBlock: 15 leaving the new block over the old order.
 */
static void
bugs10_side12(void)
{
    static char out[1048576];   /*  the collector's log of the trials  */
    static char text[8192];
    static const char *const cases[2] = {
        " {#addFirst. [(OrderedCollection new: 8) addFirst: 3; addFirst: 2;"
        " addFirst: 1; addLast: 4; addLast: 5; yourself]."
        " [:x | x addFirst: 0]. #(#(1 2 3 4 5) #(0 1 2 3 4 5))}.\n"
        " {#addLast. [(OrderedCollection new: 8) addLast: 4; addLast: 5;"
        " addLast: 6; addLast: 7; addLast: 8; addFirst: 3; yourself]."
        " [:x | x addLast: 9]. #(#(3 4 5 6 7 8) #(3 4 5 6 7 8 9))}\n",
        " {#removeFirst. [(OrderedCollection new: 8) addAll: #(1 2 3 4 5);"
        " yourself]. [:x | x removeFirst: 3]. #(#(1 2 3 4 5) #(4 5))}.\n"
        " {#removeLast. [(OrderedCollection new: 8) addAll: #(1 2 3 4 5);"
        " yourself]. [:x | x removeLast: 3]. #(#(1 2 3 4 5) #(1 2))}.\n"
        " {#addAll. [#(1 3 5) asSortedCollection]. [:x | x addAll: #(4 2)]."
        " #(#(1 3 5) #(1 2 3 4 5))}.\n"
        " {#sortBlock. [#(1 2 3) asSortedCollection: [:a :b | a <= b]]."
        " [:x | x sortBlock: [:a :b | a >= b]]. #(#(1 2 3) #(3 2 1))}\n"
    };
    static const int trials[2] = { 40, 20 };
    static const char *const wanted[2] = { "==> (80 () )", "==> (80 () )" };
    int         run;

    for (run = 0; run < 2; ++run) {
        int status;

        snprintf(text, sizeof text,
            "| keep extra pads n0 bad told whole cases c |\n"
            "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
            "told := 0. pads := Array new: 200.\n"
            "whole := [:x | | f l | f := x instVarAt: 1. l := x instVarAt: 2.\n"
            "  (1 to: x basicSize) allSatisfy: [:k |\n"
            "    (k between: f and: l) or: [(x basicAt: k) isNil]]].\n"
            "cases := {\n%s}.\n"
            "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
            "    on: OutOfMemory do: [:e | e return: nil].\n"
            "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
            "keep := Array new: n0.\n"
            "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
            "cases doWithIndex: [:case :ci |\n"
            " 0 to: %d do: [:pad |\n"
            "  pads at: (ci - 1 * %d) + pad + 1 put: (Array new: 1).\n"
            "  extra := Array new: 4000. c := nil.\n"
            "  Smalltalk garbageCollect.\n"
            "  [ | i | i := 0.\n"
            "    [c := (case at: 2) value. (case at: 3) value: c.\n"
            "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
            "      on: OutOfMemory do: [:e | told := told + 1. e return: nil].\n"
            "  extra := nil.\n"
            "  (c isNil or: [((case at: 4) includes: c asArray)\n"
            "      and: [whole value: c]])\n"
            "    ifFalse: [bad add: (case at: 1) -> pad -> c asArray].\n"
            "  ((case at: 1) == #sortBlock and: [c notNil]) ifTrue: [\n"
            "    (c sortBlock value: 1 value: 2) = (c asArray first = 1)\n"
            "      ifFalse: [bad add: #order -> pad -> c asArray]]]].\n"
            "keep := nil. Smalltalk garbageCollect.\n"
            "^{told. bad asArray}\n",
            cases[run], trials[run] - 1, trials[run]);
        status = bugs8_om1_run(run == 0 ? "bugs10-side12-slide.st"
                                        : "bugs10-side12-rest.st",
                               text, 1, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL Bugs10 SIDE-12: could not run the server\n");
            return;
        }
        expect(out, wanted[run], run == 0
               ? "Bugs10 SIDE-12 a slide told OutOfMemory leaves an "
                 "OrderedCollection whole"
               : "Bugs10 SIDE-12 removeFirst:, removeLast:, addAll: and "
                 "sortBlock: told OutOfMemory leave the collection whole");
        expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-12 the pool carried on");
    }
}

/*
 *  Bugs10 SIDE-38: the room past the ceiling went to everyone.  A lift is
 *  made from the top of what is in use, a handler runs on fresh entries
 *  above the ceiling, and what it made, freed as it returned, went back
 *  to the chain every process draws from; whatever the handler kept held
 *  the limit up there, so the next lift was made from it and the next
 *  handler's entries were added to the rest.  A process near the ceiling
 *  used them all before it was refused and told: its room was the
 *  ceiling plus what every handler before it had made.  SIDE-12's slide
 *  failed on it in one image layout of two, the room growing by some
 *  fifty a trial until its Array overflowed.  Here the handler makes
 *  three thousand Arrays and keeps one, so that the growth, if any, is
 *  three thousand a round whatever the layout: eight rounds of a loop
 *  that keeps an Array a turn until it is told, the table filled to
 *  within 600 entries of where a first run was told, two collections
 *  between rounds.  The rooms must not grow.  Before: `(false (599 2893
 *  5098 8161 11036 13544 16688 19171 ) )'.
 */
static void
bugs10_side38(void)
{
    static char out[1048576];   /*  the collector's log of the rounds  */
    int         status;

    status = bugs8_om1_run("bugs10-side38.st",
        "| keep extra n0 counts tops |\n"
        "keep := Array new: 1100000. n0 := 0.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "counts := Array new: 8. tops := Array new: 8.\n"
        "1 to: 8 do: [:round | | i |\n"
        "  extra := Array new: 40000. i := 0.\n"
        "  Smalltalk garbageCollect.\n"
        "  [[extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | | made |\n"
        "      made := Array new: 3000.\n"
        "      1 to: 3000 do: [:k | made at: k put: (Array new: 1)].\n"
        "      tops at: round put: (Array new: 1).\n"
        "      e return: nil].\n"
        "  counts at: round put: i.\n"
        "  extra := nil.\n"
        "  Smalltalk garbageCollect. Smalltalk garbageCollect].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{(counts at: 8) - (counts at: 2) < 1000. counts}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-38: could not run the server\n");
        return;
    }
    expect(out, "==> (true (",
           "Bugs10 SIDE-38 the room a process near the ceiling is given "
           "does not grow by what handlers made past it");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-38 the pool carried on");
}

/*
 *  Bugs10 SIDE-40: a runaway within the slack is told for what it keeps
 *  once it is the one going round the loop, and that was judged only by
 *  how many of the collections since its first refusal it had asked for
 *  itself -- one in two.  A runaway whose turn forks a helper shares the
 *  turn's allocations with it, and the helper empties the free chain in
 *  most of the collections, so the runaway kept an Array a turn for a
 *  hundred and more turns, a whole-table collection or two each, and was
 *  told only when what it kept met the room: SIDE-13's sweep, a fresh
 *  waiter forked a turn, ran 2,794 collections and 107 s against its
 *  60 s, in two trials of three.  A process that was waiting on a
 *  Semaphore at fewer than one in two of those collections counts as
 *  going round the loop now, and one that waits while others work -- Bugs10
 *  OM-3's forker -- is spared as before.  Three trials, the table filled to
 *  within 300 entries of where a first run was told: each turn forks a
 *  helper that makes 150 Arrays and dies, makes fifty itself, yields until
 *  the helper is done, and keeps one; the turns until it is told are
 *  counted.  Before: `(false (136 135 130 ) )', 1,291 collections and
 *  45 s; after, `(true (12 6 6 ) )', 83 and 3.9 s.
 */
static void
bugs10_side40(void)
{
    static char out[262144];    /*  the collector's log  */
    int         status;

    status = bugs8_om1_run("bugs10-side40.st",
        "| keep extra n0 turns results |\n"
        "keep := Array new: 1100000. n0 := 0. results := OrderedCollection new.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 300 do: [:j | keep at: j put: (Array new: 1)].\n"
        "1 to: 3 do: [:trial |\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  turns := 0.\n"
        "  [[ | done |\n"
        "     done := false.\n"
        "     [[(1 to: 150) do: [:i | Array new: 1]] on: Error do: [:e | nil].\n"
        "      done := true] fork.\n"
        "     (1 to: 50) do: [:i | Array new: 1].\n"
        "     [done] whileFalse: [Processor yield].\n"
        "     extra at: (turns := turns + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | e return: nil].\n"
        "  extra := nil.\n"
        "  Smalltalk garbageCollect.\n"
        "  results add: turns].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{results allSatisfy: [:t | t < 40]. results asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-40: could not run the server\n");
        return;
    }
    expect(out, "==> (true (",
           "Bugs10 SIDE-40 a runaway whose turn forks a helper is told for "
           "what it keeps");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-40 the pool carried on");
}

/*
 *  Bugs10 SIDE-47: a running process held the frame it had last parked
 *  in.  Its suspendedContext is written when it parks and went on naming
 *  that frame while it ran, and a collection walks the field like any
 *  other: a process that parked in a handler and went on past it held
 *  the exception, its signal context and whatever those frames held, for
 *  as long as it ran without parking again.  Bugs09 OM-2's check failed
 *  so once in a full run beside other load, `(A B told )' -- the first
 *  runaway, slow to end after its handler, held its million entries
 *  through five of the main process's collections -- and Bugs07 X-7's
 *  probe failed the same way (Bugs10 SIDE-48).  Each worker brings its
 *  process's field up to the frame it is in as it parks for a safepoint
 *  now (SCHED_note_running_context).
 *
 *  Two shapes, each run on two workers.  A process parks on a Semaphore
 *  in the handler of an Error whose protected block holds an Array, is
 *  let go, returns from the handler and runs on without parking while
 *  the main process collects: the Array, held weakly as well, must be
 *  gone.  Before, `'SIDE-47 true false'' in every run.  And Bugs09
 *  OM-2's probe with its first runaway made slow on purpose: it runs on
 *  for three seconds after its handler has returned and signalled, and
 *  the main process's 2,000 Arrays must find the room.  Before, `(A B
 *  told )' in every run, where the probe as OM-2 has it answers `(A B
 *  fine )'.
 */
static void
bugs10_side47(void)
{
    static char out[262144];    /*  the collector's log  */
    int         status;

    status = bugs8_om1_run("bugs10-side47-frame.st",
        "| w p go out done t r |\n"
        "w := WeakArray new: 1. go := Semaphore new. out := false. "
        "done := false.\n"
        "p := [[ | m | m := Array new: 3. w at: 1 put: m. "
        "Error signal: 'jump']\n"
        "    on: Error do: [:e | go wait. e return: nil].\n"
        "  out := true.\n"
        "  [done] whileFalse] fork.\n"
        "t := Time millisecondClockValue.\n"
        "[go isEmpty and: [Time millisecondClockValue - t < 10000]] "
        "whileTrue.\n"
        "go signal.\n"
        "[out or: [Time millisecondClockValue - t > 10000]] whileFalse.\n"
        "Smalltalk garbageCollect.\n"
        "r := (w at: 1) isNil.\n"
        "done := true.\n"
        "^'SIDE-47 ', out printString, ' ', r printString\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-47: could not run the server\n");
    } else {
        expect(out, "==> 'SIDE-47 true true'",
               "Bugs10 SIDE-47 a running process lets go of the frame it "
               "parked in");
        expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-47 the pool carried on");
    }

    status = bugs8_om1_run("bugs10-side47-om2.st",
        "| hold aDone bDone resA resB runB |\n"
        "hold := Semaphore new. aDone := Semaphore new.\n"
        "bDone := Semaphore new.\n"
        "runB := [ | b | resB := [b := OrderedCollection new.\n"
        "      [b add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e |\n"
        "      b := nil. hold signal. e return: #B]. bDone signal].\n"
        "[ | a t | resA := [a := OrderedCollection new.\n"
        "      [a add: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e |\n"
        "      runB fork. hold wait. a := nil. e return: #A]. aDone signal.\n"
        "  t := Time millisecondClockValue.\n"
        "  [Time millisecondClockValue - t < 3000] whileTrue] fork.\n"
        "aDone wait. bDone wait.\n"
        "^{resA. resB. [(1 to: 2000) collect: [:i | Array new: 1]. #fine]\n"
        "    on: OutOfMemory do: [:e | e return: #told]}\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-47: could not run the server\n");
    } else {
        expect(out, "==> (A B fine )",
               "Bugs10 SIDE-47 a runaway running on after its handler does "
               "not hold what it made");
        expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-47 the pool carried on");
    }
}

/*
 *  Bugs10 SIDE-16: a forked process told OutOfMemory, with no handler and
 *  no unwind block, went on from the failed send with nil for its answer
 *  -- the rule for an unhandled Error in a fork that tore nothing down --
 *  and at the ceiling failed again at once: SIDE-8's and SIDE-9's sweeps
 *  were full of `nil primitive' from the terminate a forkParallel: task
 *  ends with, told in its walk for unwind blocks, and of `nil is not a
 *  Boolean', each one more error reported and counted unhandled.  An
 *  unhandled OutOfMemory ends a forked process now, once its report is out
 *  and its unwind blocks have run, whether or not anything was torn down.
 *  The table filled to within 600 entries of where a first run was told,
 *  and three processes: a runaway with nothing around it, which logs
 *  #carriedOn if the Array it asked for comes back nil; the same runaway
 *  inside an ensure:, which ended before as well and whose unwind block
 *  must still run; and, with the table let go, `nil foo' in a fork, which
 *  still carries on, as an unhandled doesNotUnderstand always has.
 *  Before: `(true true true (carriedOn unwound afterMNU ) )'.
 */
static void
bugs10_side16(void)
{
    static char out[1048576];   /*  the collector's log  */
    int         status;

    status = bugs8_om1_run("bugs10-side16.st",
        "| keep n0 log runaway p p2 q |\n"
        "keep := Array new: 1100000. n0 := 0. log := OrderedCollection new.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "runaway := [ | a i x stop | a := Array new: 4000. i := 0. stop := false.\n"
        "  [stop] whileFalse: [x := Array new: 1.\n"
        "    x isNil ifTrue: [log add: #carriedOn. stop := true]\n"
        "      ifFalse: [a at: (i := i + 1) put: x]]].\n"
        "Smalltalk garbageCollect.\n"
        "p := runaway newProcess. p resume.\n"
        "(Delay forMilliseconds: 1000) wait.\n"
        "Smalltalk garbageCollect.\n"
        "p2 := [runaway ensure: [log add: #unwound]] newProcess. p2 resume.\n"
        "(Delay forMilliseconds: 1000) wait.\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "q := [nil foo. log add: #afterMNU] newProcess. q resume.\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "^{p suspendedContext isNil. p2 suspendedContext isNil.\n"
        "  q suspendedContext isNil. log asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-16: could not run the server\n");
        return;
    }
    expect(out, "==> (true true true (unwound afterMNU ) )",
           "Bugs10 SIDE-16 a forked process that does not handle "
           "OutOfMemory ends at it");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-16 the pool carried on");
}

/*
 *  Bugs10 SIDE-17: `Mutex is already held by this process' in SIDE-9's
 *  sweeps came from forkParallel:'s handler.  A task's fulfill: was told
 *  OutOfMemory inside Monitor>>critical:, at ensure:'s `self value' --
 *  after Mutex>>waitFor: had handed it the monitor's mutex and before the
 *  monitor wrote its owner -- and the handler, running on top of that
 *  stack, sent signalError:, whose critical: on the same monitor found
 *  owner nil, went for the mutex as a second process would and was
 *  refused as a re-entry.  The refusal was raised inside the handler,
 *  reported, and the promise broken by the task's last-resort unwind
 *  block with the OutOfMemory lost.  A process holding the mutex is let
 *  in as the process inside the monitor now.  SIDE-12's sweep: the table
 *  filled to within 600 entries of where a first run was told, forty
 *  trials keeping one entry more each, each entering a fresh Monitor in a
 *  loop that keeps an Array a turn, with a handler that enters it again
 *  and answers whether it holds it there, inside an `on: Error do:' that
 *  answers a refusal's text; after each the monitor must be free.
 *  Before: `(40 38 (1->'Mutex is already held by this process' 2->'Mutex
 *  is already held by this process' ) )', two runs in two.
 */
static void
bugs10_side17(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side17.st",
        "| keep extra pads n0 bad told m hits |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. hits := 0. pads := Array new: 100.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad | | r |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  m := Monitor new.\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  r := [[ | i | i := 0.\n"
        "    [m critical: [i]. extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1.\n"
        "        e return: (m critical: [(m instVarAt: 1) owner == "
        "Processor activeProcess])]]\n"
        "    on: Error do: [:e | e return: e messageText].\n"
        "  extra := nil.\n"
        "  r == true ifTrue: [hits := hits + 1].\n"
        "  ((r == true or: [r == false]) and: [(m instVarAt: 3) isNil\n"
        "     and: [(m instVarAt: 4) = 0 and: [(m instVarAt: 1) isHeld not]]])\n"
        "    ifFalse: [bad add: pad -> r]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told. hits. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-17: could not run the server\n");
        return;
    }
    expect(out, "==> (40 40 () )",
           "Bugs10 SIDE-17 a handler of an error raised inside a Monitor's "
           "entry takes the monitor again");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-17 the pool carried on");
}

/*
 *  Bugs10 SIDE-13: Promise>>fulfill: set `settled' and then sent
 *  signalAll, SharedQueue>>nextPut: added its item and then sent it, and
 *  Monitor>>signalAll took every waiter off the list at once and then
 *  woke them a block activation at a time.  An OutOfMemory told in the
 *  wake left the promise settled, or the item queued, with the waiter
 *  asleep -- and taken off the list, nothing could wake it again, not
 *  even the settling or the item that came after.  Each trial makes a
 *  fresh promise or queue in a loop that keeps an Array a turn, with a
 *  process waiting on it and the main process settling it or putting an
 *  item, the table filled to within 300 entries of where a first run was
 *  told and one entry more kept for each trial; after the trial the
 *  promise or queue being worked on is settled late or given a late item,
 *  as forkParallel:'s unwind block and a producer's next item would, and
 *  its waiter must have woken.  Before: asleep for good after 2 of 20
 *  fulfill:s and 4 of 20 nextPut:s, `(40 (fulfill->5 fulfill->18
 *  nextPut->12 nextPut->14 nextPut->16 nextPut->18 ) )'.  The waiters are
 *  woken first now and the change made after, and signalAll takes each
 *  waiter off the list as it wakes it.
 */
static void
bugs10_side13(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side13.st",
        "| keep extra pads n0 bad told cases c w got |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. pads := Array new: 200.\n"
        "cases := {\n"
        " {#fulfill. [Promise new]. [:x | x value]. [:x :i | x fulfill: i].\n"
        "  [:x | x breakIfUnsettled: (Error new messageText: 'late')]}.\n"
        " {#nextPut. [SharedQueue new]. [:x | x next]. [:x :i | x nextPut: i].\n"
        "  [:x | x nextPut: #late]}}.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 300 do: [:j | keep at: j put: (Array new: 1)].\n"
        "cases doWithIndex: [:case :ci |\n"
        " 0 to: 19 do: [:pad |\n"
        "  pads at: (ci - 1 * 20) + pad + 1 put: (Array new: 1).\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  [ | i | i := 0.\n"
        "    [c := (case at: 2) value. got := nil.\n"
        "     w := [got := false. [(case at: 3) value: c] on: Error do: [:e | nil].\n"
        "       got := true] fork.\n"
        "     Processor yield.\n"
        "     (case at: 4) value: c value: i.\n"
        "     Processor yield.\n"
        "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1. e return: nil].\n"
        "  extra := nil.\n"
        "  Smalltalk garbageCollect.\n"
        "  (case at: 5) value: c.\n"
        "  (Delay forMilliseconds: 20) wait.\n"
        "  got == false ifTrue: [bad add: (case at: 1) -> pad. w terminate]]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-13: could not run the server\n");
        return;
    }
    expect(out, "==> (40 () )",
           "Bugs10 SIDE-13 a fulfill: or nextPut: told OutOfMemory leaves "
           "its waiter to be woken");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-13 the pool carried on");
}

/*
 *  Bugs10 SIDE-15: HttpServer>>acceptOn: caught only the accept's
 *  NetError, so an OutOfMemory told in a pass -- in accept's Socket and
 *  Semaphores, in serve:'s HttpConnection and process -- ended the accept
 *  loop with the listener open and the server running: every connection
 *  after it sat in the kernel's backlog with nothing to read it.  Each of
 *  twenty trials starts the loop on a fresh listener in a process of its
 *  own and lets it settle into its accept, fills the table until it is
 *  told, lets go of sixty entries and one more per trial, and then makes
 *  forty connections with the primitive alone, which costs the table
 *  nothing, so that what the loop accepts and hands over it makes in
 *  what is left.  300 ms later the loop must still be running; then the
 *  fill is dropped and the server stopped, and the loop must end.
 *  Before: the loop had ended in 14 and 19 of 20 trials, `((0 1 3 4 5 6
 *  7 8 9 12 16 17 18 19 ) 20 )'.  A pass is protected as a whole now: its
 *  OutOfMemory is one connection lost and a `side15: accept loop:' line,
 *  of which there are fifty-odd in a run.
 *
 *  The sweep took 16 to 18 s while the ceiling crept, and 31 to 80 s of
 *  the server's 60 once SIDE-38 held it, failing beside other load: the
 *  Delay timing process went round its loop without waiting for as long
 *  as the table stayed full, each pass two or three whole-table
 *  collections, 579 of a run's 1,101 (Bugs10 SIDE-57, bugs10_side57
 *  below).  26 to 35 s since, in 683 to 919 collections.
 */
static void
bugs10_side15(void)
{
    static char out[1048576];   /*  the collector's log of twenty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side15.st",
        "| keep extra n0 bad srv ls p ended handles port d alive trials |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "handles := Array new: 40. trials := 0.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 3000 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 19 do: [:pad | | j |\n"
        "  srv := HttpServer new name: 'side15'; yourself.\n"
        "  ls := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 128.\n"
        "  port := ls localPort.\n"
        "  srv instVarAt: 3 put: ls; instVarAt: 16 put: true.\n"
        "  ended := false.\n"
        "  p := [srv acceptOn: ls] newProcessEnsuring: [ended := true].\n"
        "  p resume.\n"
        "  (Delay forMilliseconds: 20) wait.\n"
        "  Socket primCommand: 20 with: '127.0.0.1' with: port with: nil.\n"
        "  d := Delay forMilliseconds: 300.\n"
        "  extra := Array new: 40000. j := 0.\n"
        "  Smalltalk garbageCollect.\n"
        "  [[extra at: (j := j + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "  j - 60 - pad to: j do: [:k | extra at: k put: nil].\n"
        "  Smalltalk garbageCollect.\n"
        "  [1 to: 40 do: [:k | handles at: k put:\n"
        "     (Socket primCommand: 11 with: '127.0.0.1' with: port with: 0)].\n"
        "   d wait] on: OutOfMemory do: [:e | e return: nil].\n"
        "  alive := ended == false.\n"
        "  extra := nil.\n"
        "  Smalltalk garbageCollect.\n"
        "  alive ifFalse: [bad add: pad].\n"
        "  srv stop.\n"
        "  ls close.\n"
        "  1 to: 150 do: [:k | ended ifFalse: [(Delay forMilliseconds: 10) wait]].\n"
        "  ended ifFalse: [bad add: pad negated. p terminate].\n"
        "  handles do: [:h | h isInteger ifTrue: [\n"
        "    Socket primCommand: 7 with: h with: nil with: nil]].\n"
        "  (Delay forMilliseconds: 50) wait.\n"
        "  trials := trials + 1].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{bad asArray. trials}\n",
        2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-15: could not run the server\n");
        return;
    }
    expect(out, "==> (() 20 )",
           "Bugs10 SIDE-15 an accept loop told OutOfMemory goes on "
           "accepting, and ends when the server stops");
    expect(out, "side15: accept loop: OutOfMemory",
           "Bugs10 SIDE-15 the sweep told the accept loop");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-15 the pool carried on");
}

/*
 *  Bugs10 SIDE-57: the Delay timing process armed a retry before every
 *  pass, ten milliseconds on, and a pass that completed replaced it; but
 *  a pass that took longer than ten milliseconds found the retry already
 *  fired and its signal banked on the timing semaphore, and replacing the
 *  request did not take the signal back -- so the loop's next wait
 *  returned at once for a pass nobody had asked for, which armed a retry
 *  of its own, and the loop went round without waiting for as long as
 *  each pass took that long.  Beside SIDE-15's sweep every pass did, each
 *  of its refusals at the ceiling a whole-table collection: the timing
 *  process asked for 579 of a run's 1,101 collections, and the sweep took
 *  31 to 80 s of the 60 the server is given.  Here a pass is made long
 *  another way, deterministically: two processes take AccessProtect, which
 *  every pass takes, in turn and hold it 20 ms at a time, so that it is
 *  never free and one of them is always queued for it ahead of the timing
 *  process; and one Delay gives the timing process a first pass to make.
 *  For the next 600 ms no Delay is waiting on anything and no pass is due,
 *  and at the end of each section the holder counts whether the timing
 *  process is somewhere other than waiting on its TimingSemaphore.  One
 *  holder will not do: the timing process is queued behind it, takes the
 *  lock as it lets go and is through before the holder is back, so the
 *  count catches it between passes most of the time (2 to 10 of 30 in
 *  three runs, where two holders give 31 of 31 in three of three).
 *  Before: `SIDE-57: 31 of 31' in three runs of three.  A retry is armed
 *  now only for a pass that did not complete, by the handler its failure
 *  reaches: `SIDE-57: 0 of 31' in three of three.
 */
static void
bugs10_side57(void)
{
    bugs7_probe("bugs10-side57.st",
        "| ts stop finished sections busy t hog |\n"
        "ts := Delay classPool at: #TimingSemaphore.\n"
        "stop := false. finished := Array new: 2. sections := 0. busy := 0.\n"
        "hog := [:k |\n"
        "  [stop] whileFalse: [\n"
        "    Delay holdingAccessProtect: [ | until |\n"
        "      until := Time millisecondClockValue + 20.\n"
        "      [Time millisecondClockValue < until] whileTrue: [].\n"
        "      t notNil ifTrue: [\n"
        "        sections := sections + 1.\n"
        "        ts isEmpty ifTrue: [busy := busy + 1]]]].\n"
        "  finished at: k put: true].\n"
        "[hog value: 1] fork. [hog value: 2] fork.\n"
        "(Delay forMilliseconds: 1) wait.\n"
        "t := Time millisecondClockValue + 600.\n"
        "[Time millisecondClockValue < t] whileTrue: [Processor yield].\n"
        "stop := true.\n"
        "[(finished at: 1) == true and: [(finished at: 2) == true]] "
        "whileFalse: [Processor yield].\n"
        "('  SIDE-57: ', busy printString, ' of ', sections printString)"
        " displayNl.\n"
        "^{sections > 5. busy < 3}\n",
        2, "==> (true true )",
        "Bugs10 SIDE-57 a timing pass slower than its retry leaves no "
        "signal behind it to start another");
}

/*
 *  Bugs10 SIDE-27: the accept loop's pass took the Socket accept answered
 *  and then sent `socket isNil' and serve:, and serve: made two blocks and
 *  entered its ifCurtailed: -- sends at which the VM raises OutOfMemory,
 *  before anything that closes the socket was in place -- so an error
 *  raised there was one pass lost, as SIDE-15 made it, and one connection
 *  left open in the VM for good, its client never answered: one to four
 *  sockets of SIDE-15's twenty trials.  Here the error is put exactly
 *  there: a server whose serve: is told OutOfMemory as it is entered
 *  accepts five connections, is stopped, and its clients are closed; no
 *  socket may be left.  Before: `(true 5 )'.  The pass accepts inside an
 *  ifCurtailed: that closes what it holds now.
 */
static void
bugs10_side27(void)
{
    bugs7_probe("bugs10-side27.st",
        "| cls srv ls port s0 hs p ended t0 left |\n"
        "cls := HttpServer subclass: #Side27Server\n"
        "	instanceVariableNames: '' classVariableNames: '' poolDictionaries: '' category: 'Side27'.\n"
        "cls compile: 'serve: aSocket\n"
        "	^OutOfMemory new signal: ''told at the activation of serve:'''.\n"
        "s0 := Socket openCount.\n"
        "srv := cls new name: 'side27'; yourself.\n"
        "ls := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 8.\n"
        "port := ls localPort.\n"
        "srv instVarAt: 3 put: ls; instVarAt: 16 put: true.\n"
        "ended := false.\n"
        "p := [srv acceptOn: ls] newProcessEnsuring: [ended := true].\n"
        "p resume.\n"
        "hs := (1 to: 5) collect: [:k | Socket primCommand: 11 with: '127.0.0.1' with: port with: 0].\n"
        "(Delay forMilliseconds: 800) wait.\n"
        "srv stop.\n"
        "t0 := Time millisecondClockValue.\n"
        "[ended not and: [Time millisecondClockValue - t0 < 2000]] whileTrue: [(Delay forMilliseconds: 10) wait].\n"
        "hs do: [:h | Socket primCommand: 7 with: h with: nil with: nil].\n"
        "(Delay forMilliseconds: 100) wait.\n"
        "left := Socket openCount - s0.\n"
        "Smalltalk removeKey: #Side27Server ifAbsent: [nil].\n"
        "^{ended. left}\n"
        , 2, "==> (true 0 )",
        "Bugs10 SIDE-27 a pass cut short after its accept closes the socket");
}

/*
 *  Bugs10 SIDE-30: HttpServer>>start forked `[self acceptOn: socket]',
 *  and acceptOn: made its Delay and its blocks and entered the on:do:
 *  that covers its loop in the new process, where an OutOfMemory or
 *  RecursionDepthExceeded the VM raised was the process's own and ended
 *  it with the server running and nothing accepting; and what start did
 *  after setting running -- the fork, the lines in the log, the
 *  descriptors' limit -- was where the VM's error left start raising
 *  with the server running and listening, a start its caller was told
 *  had failed.  Eighty starts, each after the table is filled until it
 *  is told and given back as many entries as the trial's number: a start
 *  that answers must have a running server whose accept process is
 *  waiting, and one that raises must leave the server not running and
 *  no socket open; either way, after stop, no socket is open.  Before:
 *  48 of the 49 starts that raised left the server running and its
 *  listener open.  The accept process is made whole by start now, its
 *  first frame the loop's on:do:, and the rest of start is inside a
 *  protection that gives back what start took.
 */
static void
bugs10_side30(void)
{
    static char out[1048576];   /*  the collector's log of eighty trials  */
    int         status;

    status = bugs8_om1_run("bugs10-side30.st",
        "| keep extra n0 srv s0 j bad oks errs |\n"
        "s0 := Socket openCount.\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new. oks := 0. errs := 0.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 3000 do: [:i | keep at: i put: (Array new: 1)].\n"
        "0 to: 79 do: [:pad | | r t0 p |\n"
        "  srv := HttpServer new port: 0; bindAddress: '127.0.0.1'; name: 'side30'; yourself.\n"
        "  extra := Array new: 40000. j := 0.\n"
        "  Smalltalk garbageCollect.\n"
        "  [[extra at: (j := j + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "  j - pad to: j do: [:k | extra at: k put: nil].\n"
        "  Smalltalk garbageCollect.\n"
        "  r := [srv start. #ok] on: Error do: [:e | e return: e class name].\n"
        "  extra := nil.\n"
        "  Smalltalk garbageCollect.\n"
        "  t0 := Time millisecondClockValue.\n"
        "  [Time millisecondClockValue - t0 < 40] whileTrue: [Processor yield].\n"
        "  p := srv instVarAt: 4.\n"
        "  r == #ok\n"
        "    ifTrue: [oks := oks + 1.\n"
        "      (srv isRunning and: [p notNil and: [p suspendedContext notNil]])\n"
        "        ifFalse: [bad add: pad -> #deadLoop]]\n"
        "    ifFalse: [errs := errs + 1.\n"
        "      srv isRunning ifTrue: [bad add: pad -> #running].\n"
        "      Socket openCount = s0 ifFalse: [bad add: pad -> #open]].\n"
        "  srv stop.\n"
        "  t0 := Time millisecondClockValue.\n"
        "  [Time millisecondClockValue - t0 < 20] whileTrue: [Processor yield].\n"
        "  Socket openCount = s0 ifFalse: [bad add: pad -> (Socket openCount - s0)]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{bad asArray. oks > 0. errs > 0}\n"
        , 2, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-30: could not run the server\n");
        return;
    }
    expect(out, "==> (() true true )",
           "Bugs10 SIDE-30 a start told OutOfMemory either starts whole or "
           "leaves nothing running or open");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-30 the pool carried on");
}

/*
 *  Bugs10 SIDE-31: the Delay timing process was forked on a loop whose one
 *  protection was the on:do: around each pass, and that on:do: is a send
 *  the loop's own frame makes, outside the handler it installs.  The VM
 *  told it OutOfMemory there while SIDE-15's sweep held the table full,
 *  nothing handled it, and since an unhandled OutOfMemory ends a forked
 *  process (SIDE-16) the timing process ended: every Delay after it waited
 *  for good, in one run of the sweep in three.  Here the error is put
 *  where nothing of the loop's handled it, deterministically: the timing
 *  process is told OutOfMemory with signalException: while it waits on
 *  its TimingSemaphore, between passes.  It must still be the process
 *  waiting there afterwards, and a Delay waited on after must come due.
 *  Before: `(false false false )', the OutOfMemory reported from the
 *  loop's frame.  The process's first frame is the loop's own on:do: now,
 *  whose handler retries the loop.
 */
static void
bugs10_side31(void)
{
    bugs7_probe("bugs10-side31.st",
        "| ts tp d t |\n"
        "ts := Delay classPool at: #TimingSemaphore.\n"
        "t := Time millisecondClockValue.\n"
        "[ts isEmpty and: [Time millisecondClockValue - t < 2000]] "
        "whileTrue: [Processor yield].\n"
        "tp := ts first.\n"
        "tp signalException: OutOfMemory new.\n"
        "t := Time millisecondClockValue.\n"
        "[Time millisecondClockValue - t < 50] whileTrue: [Processor yield].\n"
        "d := false.\n"
        "[(Delay forMilliseconds: 10) wait. d := true] fork.\n"
        "t := Time millisecondClockValue.\n"
        "[d or: [Time millisecondClockValue - t > 2000]] "
        "whileFalse: [Processor yield].\n"
        "^{d. tp suspendedContext notNil. ts isEmpty not and: [ts first == tp]}\n",
        2, "==> (true true true )",
        "Bugs10 SIDE-31 the timing process told OutOfMemory between passes "
        "carries on");
}

/*
 *  Bugs10 SIDE-22: ContextPart>>runUnwindBlock asked every frame it ran
 *  hasReturnedFromCurtailedReceiver, two compiledMethodAt:s, on ensure:'s
 *  normal path too, and skips the question there now, so every ensure:
 *  allocates less and SIDE-10's sweep above runs out of room in other
 *  places: in its first trial at the activation of the timing process's
 *  on:do:, outside its pass.  On the tree before SIDE-31 the timing
 *  process ended there, an unhandled OutOfMemory ending a forked process
 *  since SIDE-16, and the sweep stopped with every process blocked; it
 *  carries on now, and this is the same hand-off on one worker, where the
 *  timing process and the main process take turns on the one interpreter.
 *  The probe hands the waiting timing process an OutOfMemory and then
 *  waits on a 10 ms Delay.  Before SIDE-31: `(false true 0 )', the Delay
 *  never due, the process ended and nobody waiting on TimingSemaphore.
 */
static void
bugs10_side22(void)
{
    bugs7_probe("bugs10-side22.st",
        "| ts tp d t |\n"
        "ts := Delay classPool at: #TimingSemaphore.\n"
        "tp := ts first.\n"
        "tp signalException: OutOfMemory new.\n"
        "t := Time millisecondClockValue.\n"
        "[Time millisecondClockValue - t < 100] whileTrue: [Processor yield].\n"
        "d := false.\n"
        "[(Delay forMilliseconds: 10) wait. d := true] fork.\n"
        "t := Time millisecondClockValue.\n"
        "[d or: [Time millisecondClockValue - t > 2000]] "
        "whileFalse: [Processor yield].\n"
        "^{d. tp suspendedContext isNil. ts size}\n",
        1, "==> (true false 1 )",
        "Bugs10 SIDE-22 the timing process handed an OutOfMemory while it "
        "waits goes on resuming Delays");
}

/*
 *  Bugs10 SIDE-74: InputSensor>>currentCursor: keeps the hot spot still
 *  when a cursor of another offset is shown by moving the pointer by the
 *  difference of the two offsets, and two changes made at once both moved
 *  it from the same cursor.  It read CurrentCursor, a class variable, for
 *  the offset it was leaving and stored the new cursor after the move, so
 *  a change made between by another worker was counted twice; and
 *  primitive 216 read the pointer and stored the moved place under two
 *  holds of input_lock, so a move another worker made between was written
 *  over.  Every worker shows cursors -- Compiler evaluate: shows the
 *  execute cursor and the arrow -- and a GUI gesture's cursors have other
 *  offsets.  Eight workers each show the cross-hair, the origin cursor and
 *  the arrow three thousand times; the arrow shown at the end, the cursor
 *  point has to be where it began, and the cursor shown and InputSensor's
 *  and Cursor's current cursors the arrow.  CurrentCursor is changed by
 *  compare-and-swap now, the pointer moved by the step that swap made
 *  (lib/Graphics-Fixes/InputSensor.extension.st), and the read and the
 *  store of a move are one hold (src/gfx/display.c, GFX_move_pointer_by).
 *  Before: `(-370@-372 true true )' and `(70@10 true true )'; with the
 *  library's half alone `(-50@-50 true true )', `(-55@-55 true true )'
 *  and `(-144@-144 true true )', and with the VM's half alone
 *  `(-486@-386 true true )', `(72@12 true true )' and `(117@57 true
 *  true )'.
 */
static void
bugs10_side74(void)
{
    bugs7_probe("bugs10-side74.st",
        "| done p0 |\n"
        "Sensor primCursorLocPut: 500@400. Cursor normal show.\n"
        "p0 := Sensor cursorPoint. done := Semaphore new.\n"
        "1 to: 8 do: [:w | [3000 timesRepeat: [Cursor crossHair show.\n"
        "  Cursor origin show. Cursor normal show]. done signal] fork].\n"
        "8 timesRepeat: [done wait].\n"
        "Cursor normal show.\n"
        "^{Sensor cursorPoint - p0. Sensor currentCursor == Cursor normal.\n"
        "  Cursor currentCursor == Cursor normal}\n",
        8, "==> (0@0 true true )",
        "Bugs10 SIDE-74 cursors shown on eight workers at once leave the "
        "hot spot where it was");
}

/*
 *  Bugs10 SIDE-107: with no desktop -- here, a -serve worker -- a menu
 *  (PopUpMenu's three startUps, and ActionMenu class>>confirm through
 *  them), FillInTheBlank's request: and every variant of it, Text
 *  fromUser, and BinaryChoice asked directly each waited for a button
 *  or a key nothing can press and never answered, where Sensor
 *  waitButton, Rectangle fromUser and confirm: answer at once; and
 *  FillInTheBlank's message:..., which hands its window to the desktop,
 *  terminated the process that asked, with no answer and no error.
 *  Each is a question with an answer that means `nothing chosen' or
 *  `never mind', so each is asked as confirm: asks it now: a resumable
 *  Warning, resumed with the answer (lib/Graphics-Fixes, PopUpMenu,
 *  FillInTheBlank and BinaryChoice).  Each question is asked in a
 *  process of its own, given a second to answer and terminated if it
 *  has not: unhandled, a menu answers 0, ActionMenu confirm false, a
 *  prompt the empty String and BinaryChoice no; a handler's resumption
 *  is the answer, an index that is no item being nothing chosen.
 *  Before: `SIDE-107 menus spin spin spin spin spin' and `SIDE-107
 *  prompts spin spin ended spin spin spin'.
 *
 *  And the menu's loops yielded to nothing: 1983's `whileFalse: []' and
 *  `whileTrue: [self manageMarker]' are bare backward jumps, so a menu up
 *  held its worker from every other process at its priority.  On one
 *  worker, with a desktop as for SIDE-97 (an activeControllerProcess that
 *  never runs, and InputSensor>>canHaveUser answering yes, Bugs10
 *  SIDE-117), a menu waits -- startUp:, startUp:withHeading: and
 *  startUpAndWaitForSelectionAt:, and the first two again with its
 *  button held, a subclass's buttonPressed: answering true, so that it
 *  tracks -- beside a counter at the same priority, and the counter has
 *  to have run.  Before: `startUp starved head starved at starved
 *  startUpHeld starved headHeld starved'.
 */
static void
bugs10_side107(void)
{
    static const char try_block[] =
        "try := [:block | | p res |\n"
        "\tres := nil.\n"
        "\tp := [res := block value] fork.\n"
        "\t1 to: 50 do: [:k | res isNil ifTrue: "
        "[(Delay forMilliseconds: 20) wait]].\n"
        "\tres isNil ifTrue: [\n"
        "\t\tres := p suspendedContext isNil ifTrue: ['ended'] "
        "ifFalse: ['spin'].\n"
        "\t\tp terminate].\n"
        "\tr nextPutAll: res; space].\n";
    static char text[4096];

    snprintf(text, sizeof text,
        "| r try m |\n"
        "r := WriteStream on: String new.\n"
        "%s"
        "m := 'a\\b' withCRs.\n"
        "try value: [(PopUpMenu labels: m) startUp printString].\n"
        "try value: [([(PopUpMenu labels: m) startUp: #redButton "
        "withHeading: 'h']\n"
        "\ton: Warning do: [:e | e resume: 2]) printString].\n"
        "try value: [([(PopUpMenu labels: m) "
        "startUpAndWaitForSelectionAt: 10@10]\n"
        "\ton: Warning do: [:e | e resume: 7]) printString].\n"
        "try value: [ActionMenu confirm printString].\n"
        "try value: [([ActionMenu confirm] on: Warning do: "
        "[:e | e resume: 1]) printString].\n"
        "^'SIDE-107 menus ', r contents\n", try_block);
    bugs7_probe("bugs10-side107-menus.st", text,
        4, "==> 'SIDE-107 menus 0 2 0 false true '",
        "Bugs10 SIDE-107 a menu with no desktop is asked as confirm: is");

    snprintf(text, sizeof text,
        "| r try |\n"
        "r := WriteStream on: String new.\n"
        "%s"
        "try value: ['<', (FillInTheBlank request: 'q'), '>'].\n"
        "try value: ['<', ([FillInTheBlank request: 'q' "
        "initialAnswer: 'x']\n"
        "\ton: Warning do: [:e | e resume: 'abc']), '>'].\n"
        "try value: [| g |\n"
        "\tFillInTheBlank message: 'm' displayAt: 0@0 centered: true\n"
        "\t\taction: [:a | g := a] initialAnswer: 'x'.\n"
        "\t'<', g, '>'].\n"
        "try value: [Text fromUser string isEmpty printString].\n"
        "try value: [| g |\n"
        "\tBinaryChoice message: 'b' displayAt: 0@0 centered: true\n"
        "\t\tifTrue: [g := 'yes'] ifFalse: [g := 'no'].\n"
        "\tg].\n"
        "try value: [| g |\n"
        "\t[BinaryChoice message: 'b' displayAt: 0@0 centered: true\n"
        "\t\tifTrue: [g := 'yes'] ifFalse: [g := 'no']]\n"
        "\t\t\ton: Warning do: [:e | e resume: true].\n"
        "\tg].\n"
        "^'SIDE-107 prompts ', r contents\n", try_block);
    bugs7_probe("bugs10-side107-prompts.st", text,
        4, "==> 'SIDE-107 prompts <> <abc> <> true no yes '",
        "Bugs10 SIDE-107 a prompt or a choice with no desktop is asked as "
        "confirm: is");

    bugs10_on_a_desktop(IMAGE, "bugs10-side107-yields.st",
        "| i r cls menu counter count done |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "cls := PopUpMenu subclass: #Bugs10Side107Menu "
        "instanceVariableNames: ''\n"
        "\tclassVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
        "cls compile: 'buttonPressed: aSymbol ^true' classified: 'probe'.\n"
        "r := WriteStream on: String new.\n"
        "done := Semaphore new.\n"
        "[[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " #(#startUp #head #at #startUpHeld #headHeld) do: [:how | | m |\n"
        "\tm := (how == #startUpHeld or: [how == #headHeld])\n"
        "\t\tifTrue: [cls labels: 'a'] ifFalse: [PopUpMenu labels: 'a'].\n"
        "\tcount := 0.\n"
        "\tmenu := [(how == #startUp or: [how == #startUpHeld]) "
        "ifTrue: [m startUp: #redButton].\n"
        "\t\t(how == #head or: [how == #headHeld]) "
        "ifTrue: [m startUp: #redButton withHeading: 'h'].\n"
        "\t\thow == #at ifTrue: [m startUpAndWaitForSelectionAt: "
        "100@100]]\n"
        "\t\t\tforkAt: Processor userSchedulingPriority.\n"
        "\tcounter := [[true] whileTrue: [count := count + 1. "
        "Processor yield]]\n"
        "\t\t\tforkAt: Processor userSchedulingPriority.\n"
        "\t(Delay forMilliseconds: 200) wait.\n"
        "\tr nextPutAll: how; space; nextPutAll: (count > 0 "
        "ifTrue: ['runs'] ifFalse: ['starved']); space.\n"
        "\tmenu terminate. counter terminate]]\n"
        "\tensure: [ScheduledControllers instVarAt: i put: nil.\n"
        "\t\tcls removeFromSystem.\n"
        "\t\tdone signal]]\n"
        "\t\tforkAt: Processor userInterruptPriority.\n"
        "done wait.\n"
        "^'SIDE-107 yields ', r contents\n",
        1, "==> 'SIDE-107 yields startUp runs head runs at runs "
        "startUpHeld runs headHeld runs '",
        "Bugs10 SIDE-107 a menu's loops yield to a process beside it");
}

/*
 *  Bugs10 SIDE-109 and SIDE-110: with no desktop -- here a -serve worker
 *  and an -eval -- opening a window came to ControlManager>>
 *  scheduleActive:, whose last act is `Processor terminateActive', and
 *  the window went to nobody and the process that opened it ended with
 *  no answer and no error: under -eval `every process is blocked'.  An
 *  open that frames its window asked the person first, Sensor
 *  waitNoButton raising, and -eval, which answers nil to a failed send
 *  and carries on, then waited in getFrame's loop until its 200,000,000
 *  bytecodes ran out; and the two opens that do not terminate scheduled
 *  the window for a desktop that never asks it anything.  Each open, and
 *  scheduleActive: and scheduleActiveNoTerminate:, raises now, before it
 *  draws or schedules anything (lib/Graphics-Fixes,
 *  StandardSystemController's comment).  Each open is tried in a process
 *  of its own given a second, its Error's text up to the colon taken,
 *  then one unhandled, then the windows left scheduled counted, then two
 *  Errors' whole sentences.  Before: `SIDE-109 ended no display no
 *  display opened ended ended 4 / no display: waitNoButton would wait
 *  forever for a mouse button nothing can release Message not
 *  understood: display (sent to a UndefinedObject) '; and the two
 *  -evals `every process is blocked' and `did not finish in 200000000
 *  bytecodes', the second after sixteen seconds, with getFrame never
 *  reached.
 */
static void
bugs10_side109(void)
{
    static char out[65536];
    char        command[2048];
    int         status;

    bugs7_probe("bugs10-side109.st",
        "| r try mk short |\n"
        "r := WriteStream on: String new.\n"
        "try := [:block | | p res |\n"
        "\tres := nil.\n"
        "\tp := [res := block value] fork.\n"
        "\t1 to: 50 do: [:k | res isNil ifTrue: "
        "[(Delay forMilliseconds: 20) wait]].\n"
        "\tres isNil ifTrue: [\n"
        "\t\tres := p suspendedContext isNil ifTrue: ['ended'] "
        "ifFalse: ['spin'].\n"
        "\t\tp terminate].\n"
        "\tr nextPutAll: res; space].\n"
        "mk := [:label | (StandardSystemView new label: label; "
        "minimumSize: 50@50; yourself) controller].\n"
        "short := [:e | e messageText copyUpTo: $:].\n"
        "try value: [[(mk value: 'a') openDisplayAt: 100@100. 'opened']\n"
        "\ton: Error do: short].\n"
        "try value: [[StringHolderView open: StringHolder new label: 'b'. "
        "'opened']\n"
        "\ton: Error do: short].\n"
        "try value: [[(mk value: 'c') openNoTerminate. 'opened']\n"
        "\ton: Error do: short].\n"
        "try value: [[(mk value: 'd') openNoTerminateDisplayAt: 100@100. "
        "'opened']\n"
        "\ton: Error do: short].\n"
        "try value: [[ScheduledControllers scheduleActive: (mk value: 'e'). "
        "'opened']\n"
        "\ton: Error do: short].\n"
        "try value: [(mk value: 'f') openDisplayAt: 100@100. 'went-on'].\n"
        "try value: [(ScheduledControllers scheduledControllers select: "
        "[:c |\n"
        "\t(c view isKindOf: StandardSystemView) and: "
        "[c view label size = 1]]) size printString].\n"
        "r nextPutAll: '/ '.\n"
        "try value: [[(mk value: 'g') open] on: Error do: "
        "[:e | e messageText]].\n"
        "try value: [[ScheduledControllers scheduleActive: Controller new]\n"
        "\ton: Error do: [:e | e messageText]].\n"
        "^'SIDE-109 ', r contents\n",
        4, "==> 'SIDE-109 no desktop no desktop no desktop no desktop "
        "no desktop went-on 0 / no desktop: the window labelled g is not "
        "opened; there is no desktop to open it on no desktop: the window "
        "is not opened; there is no desktop to open it on '",
        "Bugs10 SIDE-109 a window opened with no desktop raises, and the "
        "process that opened it goes on");

    /*
     *  -eval's own process: the window opened from it, unhandled, is
     *  reported, -eval goes on to its next statement and exits 1, as for
     *  any error nobody handled.
     */
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -bootstrap -profile profiles/st2026.profile -eval "
             "\"(StandardSystemView new label: 'x'; minimumSize: 50@50; "
             "yourself) controller openDisplayAt: 100@100. ^'went on'\" "
             "2>&1", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 1) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-109 -eval opening a window exited %d, "
               "want 1\n", status);
    }
    expect(out, "Error: 'no desktop: the window labelled x is not opened; "
                "there is no desktop to open it on'",
           "Bugs10 SIDE-109 -eval opening a window says why");
    expect(out, "went on", "Bugs10 SIDE-109 -eval goes on past the window");
    expect_absent(out, "every process is blocked",
                  "Bugs10 SIDE-109 -eval is not ended by the window");

    /*
     *  And getFrame asked by anything else raises and does not wait.
     */
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -bootstrap -profile profiles/st2026.profile -eval "
             "\"StringHolderView open: StringHolder new label: 'y'. "
             "StandardSystemView new getFrame. ^'went on'\" 2>&1", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 1) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-110 -eval StringHolderView open:label: "
               "exited %d, want 1\n", status);
    }
    expect(out, "Error: 'no desktop: the window labelled y is not opened; "
                "there is no desktop to open it on'",
           "Bugs10 SIDE-110 -eval StringHolderView open:label: says why");
    expect(out, "Error: 'no display: getFrame would wait forever for a "
                "frame nobody can drag out'",
           "Bugs10 SIDE-110 -eval getFrame says why");
    expect(out, "went on",
           "Bugs10 SIDE-110 -eval goes on past StringHolderView open:label:");
    expect_absent(out, "did not finish",
                  "Bugs10 SIDE-110 -eval does not wait in getFrame");
}

/*
 *  Bugs10 SIDE-111: 1983's Form class>>exampleMagnify and exampleShrink
 *  run until the red button goes down, and DisplayText class>>example
 *  until any button does, and with no desktop nothing can press one: each
 *  held its worker for as long as the server ran.  And each loop is a
 *  bare backward jump, so where there is a desktop the example held its
 *  worker from every other process at its priority.  Each raises with no
 *  desktop now, as Sensor waitButton does, and yields each time round
 *  (lib/Graphics-Fixes, Form's and DisplayText's comments).  Each is
 *  tried in a process of its own given a second, its Error's text up to
 *  the colon taken; then, on one worker with a desktop as for SIDE-107's
 *  check (an activeControllerProcess that never runs, and
 *  InputSensor>>canHaveUser answering yes, Bugs10 SIDE-117), each runs
 *  beside a counter at its priority, and the counter has to have run.  Before:
 *  `SIDE-111 spin spin spin' and `SIDE-111 yields magnify starved shrink
 *  starved text starved'.
 *
 *  Bugs10 SIDE-114: 1983's Form class>>exampleSketch follows the pointer
 *  with `[Sensor anyButtonPressed] whileTrue: [...]', the same bare
 *  backward jump, for as long as a button is held, so it held its worker
 *  from every process at its priority while the person drew.  It yields
 *  each time round now, and with no desktop it raises before making its
 *  Pen, naming itself, where waitButton raised for it.  It is tried with
 *  the others, its Error's text whole, and runs beside the counter with
 *  the red button held, CurrentInputState's bitState set for it and put
 *  back.  Before: `no display: waitButton would wait forever for a mouse
 *  button nothing can press' and `sketch starved'.
 */
static void
bugs10_side111(void)
{
    bugs7_probe("bugs10-side111.st",
        "| r try |\n"
        "r := WriteStream on: String new.\n"
        "try := [:block | | p res |\n"
        "\tres := nil.\n"
        "\tp := [res := block value] fork.\n"
        "\t1 to: 50 do: [:k | res isNil ifTrue: "
        "[(Delay forMilliseconds: 20) wait]].\n"
        "\tres isNil ifTrue: [\n"
        "\t\tres := p suspendedContext isNil ifTrue: ['ended'] "
        "ifFalse: ['spin'].\n"
        "\t\tp terminate].\n"
        "\tr nextPutAll: res; space].\n"
        "try value: [[Form exampleMagnify. 'done']\n"
        "\ton: Error do: [:e | e messageText copyUpTo: $:]].\n"
        "try value: [[Form exampleShrink. 'done']\n"
        "\ton: Error do: [:e | e messageText copyUpTo: $:]].\n"
        "try value: [[DisplayText example. 'done']\n"
        "\ton: Error do: [:e | e messageText copyUpTo: $:]].\n"
        "try value: [[Form exampleSketch. 'done']\n"
        "\ton: Error do: [:e | e messageText]].\n"
        "^'SIDE-111 ', r contents\n",
        4, "==> 'SIDE-111 no display no display no display no display: "
        "exampleSketch would wait forever for a mouse button nothing can "
        "press '",
        "Bugs10 SIDE-111 and SIDE-114 the examples raise with no desktop");

    bugs10_on_a_desktop(IMAGE, "bugs10-side111-yields.st",
        "| i b st r ex counter count done |\n"
        "i := ControlManager allInstVarNames indexOf: "
        "'activeControllerProcess'.\n"
        "b := InputState allInstVarNames indexOf: 'bitState'.\n"
        "st := InputSensor classPool at: #CurrentInputState.\n"
        "r := WriteStream on: String new.\n"
        "done := Semaphore new.\n"
        "[[ScheduledControllers instVarAt: i put: [] newProcess.\n"
        " #(#magnify #shrink #text #sketch) do: [:how |\n"
        "\tcount := 0.\n"
        "\thow == #sketch ifTrue: [st instVarAt: b put: 4].\n"
        "\tex := [how == #magnify ifTrue: [Form exampleMagnify].\n"
        "\t\thow == #shrink ifTrue: [Form exampleShrink].\n"
        "\t\thow == #text ifTrue: [DisplayText example].\n"
        "\t\thow == #sketch ifTrue: [Form exampleSketch]]\n"
        "\t\t\tforkAt: Processor userSchedulingPriority.\n"
        "\tcounter := [[true] whileTrue: [count := count + 1. "
        "Processor yield]]\n"
        "\t\t\tforkAt: Processor userSchedulingPriority.\n"
        "\t(Delay forMilliseconds: 200) wait.\n"
        "\tr nextPutAll: how; space; nextPutAll: (count > 0 "
        "ifTrue: ['runs'] ifFalse: ['starved']); space.\n"
        "\tex terminate. counter terminate.\n"
        "\tst instVarAt: b put: 0]]\n"
        "\tensure: [ScheduledControllers instVarAt: i put: nil.\n"
        "\t\tst instVarAt: b put: 0.\n"
        "\t\tdone signal]]\n"
        "\t\tforkAt: Processor userInterruptPriority.\n"
        "done wait.\n"
        "^'SIDE-111 yields ', r contents\n",
        1, "==> 'SIDE-111 yields magnify runs shrink runs text runs "
        "sketch runs '",
        "Bugs10 SIDE-111 and SIDE-114 the examples' loops yield to a "
        "process beside them");
}

/*
 *  Bugs10 SIDE-115: Object>>forkEmergencyEvaluatorAt:, the evaluator
 *  control-shift-C forks at user-interrupt priority, waited for each key
 *  with `[Sensor keyboardPressed] whileFalse.', a bare backward jump
 *  above every user process, so it held a core at full speed while it
 *  waited and nothing below it there ran.  It waits in the keyboard
 *  queue now (Sensor keyboard, SharedQueue>>next), holding nothing, and
 *  is woken as a key comes (lib/Graphics-Fixes, Object's comment).  On
 *  one worker the evaluator is forked beside a process at the user
 *  priority that counts its turns and takes every key it finds in the
 *  queue; after 200 ms the count has to be above nought, and then an
 *  expression and Escape are put in the queue a key at a time, two
 *  milliseconds apart, and the expression has to have been evaluated
 *  with no key taken by the other process and none left.  The driver is
 *  at low-I/O priority, above the evaluator, so that it runs before the
 *  fix too.  Before: `SIDE-115 starved 7 0 0'; an evaluator that looked
 *  every ten milliseconds instead runs beside it, and lost 37 of the 40
 *  keys to it in a probe, `runs nil 37 0'.
 */
static void
bugs10_side115(void)
{
    bugs7_probe("bugs10-side115.st",
        "| q r thief count stolen done |\n"
        "q := (InputSensor classPool at: #CurrentInputState) instVarAt: "
        "(InputState allInstVarNames indexOf: 'keyboardQueue').\n"
        "r := WriteStream on: String new.\n"
        "done := Semaphore new.\n"
        "count := 0. stolen := 0.\n"
        "Smalltalk at: #Bugs10Side115 put: nil.\n"
        "[[thief := [[true] whileTrue: [count := count + 1.\n"
        "\t\tSensor keyboardPressed ifTrue: [q nextOrNil isNil "
        "ifFalse: [stolen := stolen + 1]].\n"
        "\t\tProcessor yield]]\n"
        "\tforkAt: Processor userSchedulingPriority.\n"
        " nil forkEmergencyEvaluatorAt: Processor userInterruptPriority.\n"
        " (Delay forMilliseconds: 200) wait.\n"
        " r nextPutAll: (count > 0 ifTrue: ['runs'] "
        "ifFalse: ['starved']); space.\n"
        " 'Smalltalk at: #Bugs10Side115 put: 3 + 4' do: [:c |\n"
        "\tq nextPut: (KeyboardEvent code: c asciiValue meta: 0).\n"
        "\t(Delay forMilliseconds: 2) wait].\n"
        " q nextPut: (KeyboardEvent code: 27 meta: 0).\n"
        " (Delay forMilliseconds: 200) wait.\n"
        " r print: (Smalltalk at: #Bugs10Side115); space; print: stolen; "
        "space; print: q size]\n"
        "\tensure: [thief terminate.\n"
        "\t\tSmalltalk removeKey: #Bugs10Side115 ifAbsent: [].\n"
        "\t\tdone signal]]\n"
        "\t\tforkAt: Processor lowIOPriority.\n"
        "done wait.\n"
        "^'SIDE-115 ', r contents\n",
        1, "==> 'SIDE-115 runs 7 0 0'",
        "Bugs10 SIDE-115 the emergency evaluator waits for a key without "
        "starving what is below it, and loses none");
}

/*
 *  Bugs10 SIDE-120: the desktop's loop went round with nobody at it under
 *  -serve.  An image saved from a running desktop brings the desktop's
 *  process with it, and a bootstrapped desktop image's start-up is the
 *  desktop's loop; under -serve either is resumed into ControlManager>>
 *  searchForActiveController's loop, or into Controller>>controlLoop's
 *  while a window holds control, and each goes round a pass and a yield
 *  at a time until a person does something, which at a server nobody
 *  can.  SIDE-117 stopped the image taking itself for a desktop there,
 *  but the loop held a worker for as long as the server ran: a desktop
 *  image served alone took 3.99 s of processor in 4 s and served
 *  nothing, and on one worker nothing below the desktop's priority ever
 *  ran.  Each pass suspends the desktop's process now for as long as
 *  InputSensor>>canHaveUser says no (ControlManager>>
 *  suspendWhileNobodyCanBeHere).
 *
 *  On one worker a process at the user-background priority counts while
 *  the desktop's search runs, and then while a window's loop runs, its
 *  controller keeping control for ever and counting its passes, given
 *  the desktop's process by the desktop's own hand-over
 *  (ScheduledControllers activeController:).  Before: `SIDE-120 search
 *  starved loop starved false'.  Then a desktop image whose start-up
 *  forks the same count and then runs the desktop's loop, as the default
 *  start-up does, is served on one worker.  Before: `SIDE-120 startup
 *  starved', and the server went round its loop until it was killed;
 *  after, the count runs, and once it has ended nothing is left to run,
 *  so the server stops on its own, the desktop's process waiting in
 *  suspendWhileNobodyCanBeHere.  test_image's SIDE-120 check has an image
 *  saved while its desktop waited come up as a desktop under -run.
 */
static void
bugs10_side120(void)
{
    static char out[65536];
    const char *image = fixture("bugs10-side120.im");
    const char *startup = fixture("bugs10-side120-startup.st");
    char        command[2048];

    bugs7_probe("bugs10-side120.st",
        "| r count bg desk cls ctl verdict |\n"
        "r := WriteStream on: String new.\n"
        "r nextPutAll: 'SIDE-120'.\n"
        "verdict := [count > 0 ifTrue: [' runs'] ifFalse: [' starved']].\n"
        "count := 0.\n"
        "bg := [[true] whileTrue: [count := count + 1]]\n"
        "\tforkAt: Processor userBackgroundPriority.\n"
        "desk := [ScheduledControllers searchForActiveController]\n"
        "\tforkAt: Processor userSchedulingPriority.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "r nextPutAll: ' search'; nextPutAll: verdict value.\n"
        "desk terminate.\n"
        "ScheduledControllers deactivate.\n"
        "cls := Controller subclass: #Bugs10Side120Ctl\n"
        "\tinstanceVariableNames: 'passes' classVariableNames: ''\n"
        "\tpoolDictionaries: '' category: 'Interface-Framework'.\n"
        "cls compile: 'isControlActive ^true' classified: 'probe'.\n"
        "cls compile: 'controlActivity passes := (passes ifNil: [0]) + 1'"
        " classified: 'probe'.\n"
        "cls compile: 'passes ^passes ifNil: [0]' classified: 'probe'.\n"
        "ctl := cls new.\n"
        "count := 0.\n"
        "ScheduledControllers schedulePassive: ctl; activeController: ctl.\n"
        "(Delay forMilliseconds: 300) wait.\n"
        "r nextPutAll: ' loop'; nextPutAll: verdict value; space;"
        " print: ctl passes = 0.\n"
        "ScheduledControllers activeControllerProcess terminate.\n"
        "ScheduledControllers unschedule: ctl; deactivate.\n"
        "bg terminate.\n"
        "cls removeFromSystem.\n"
        "^r contents\n",
        1, "==> 'SIDE-120 search runs loop runs true'",
        "Bugs10 SIDE-120 the desktop's search and a window's loop wait"
        " with nobody at the run, and what is below them runs");

    ++st_test_checks;
    if (write_file(startup,
            "[| count bg |\n"
            " count := 0.\n"
            " bg := [[true] whileTrue: [count := count + 1]]\n"
            "\tforkAt: Processor userBackgroundPriority.\n"
            " (Delay forMilliseconds: 500) wait.\n"
            " bg terminate.\n"
            " ('SIDE-120 startup ', (count > 0 ifTrue: ['runs']"
            " ifFalse: ['starved'])) displayNl]\n"
            "\tforkAt: Processor userSchedulingPriority.\n"
            "Display beDisplay. ScheduledControllers restore.\n"
            "[true] whileTrue: [ScheduledControllers"
            " searchForActiveController]\n") != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-120: could not write the start-up\n");
        return;
    }
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 300 %s -bootstrap -profile "
             "profiles/st2026.profile -startup \"$(cat %s)\" -o %s 2>&1",
             st2026, startup, image);
    if (run(command, out, sizeof out) != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-120: the desktop image's build failed:"
               "\n%s\n", out);
        return;
    }
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s"
             " -workers 1 2>&1", st2026, image);
    run(command, out, sizeof out);
    expect(out, "\nSIDE-120 startup runs\n",
           "Bugs10 SIDE-120 a desktop image's start-up loop waits under"
           " -serve, and what is below it runs");
    expect(out, "every process is blocked",
           "Bugs10 SIDE-120 a desktop image with nothing else to run"
           " stops on its own under -serve");
    expect(out, "in ControlManager>>suspendWhileNobodyCanBeHere",
           "Bugs10 SIDE-120 the desktop's process waits for a person");
}

/*
 *  Bugs10 SIDE-20: a handler of an error the VM raised inside a section
 *  of one of LibraryLocks' locks ran with that lock held -- a handler runs
 *  on top of the stack the error was raised on, before anything unwinds
 *  -- and a handler that took the same lock again, as anything that
 *  interns a Symbol or writes a global does, was refused by the Mutex as
 *  a re-entry: `Mutex is already held by this process', raised inside the
 *  handler, where its on:do: no longer guards.  The VM puts its own
 *  errors off inside those sections now, as it does inside Delay's
 *  AccessProtect section (SIDE-11): each holding...: method is marked
 *  196, and put_off_frame in src/interp/interp.c answers the frame.
 *
 *  The depth sweep interns a new Symbol, and then writes a global, at the
 *  bottom of a recursion at 91 depths around a ceiling of 2000, the
 *  handler interning another or writing another, inside an `on: Error
 *  do:' that answers a refusal's text; after each trial the lock must be
 *  free.  Before: `((1969->'Mutex is already held by this process'
 *  -1969->... 1970->... -1970->... 1971->... -1971->... -1972->... ) true
 *  true )', the Symbol lock refused at three depths and the globals lock,
 *  the negated ones, at four.  The table sweeps are
 *  SIDE-12's: the table filled to within 600 entries of where a first run
 *  was told, forty trials keeping one entry more each, a loop writing a
 *  global and keeping an Array a turn, then one interning a Symbol a turn
 *  under a name of the trial's own, each handler taking the same lock
 *  again.  Before: `(40 30 (0->'Mutex is already held by this process'
 *  ... ) )' and `(40 31 ...)' in two runs, ten trials of forty and nine,
 *  and `(40 (0->'Mutex is already held by this process' 23->... 24->...
 *  ) )', three.  The names are the trial's own because a
 *  Symbol is kept by the table for good: under names the trials shared,
 *  each trial walked every Symbol the trials before it had made, keeping
 *  nothing new and so not told while it did, and forty trials took 9146
 *  whole-table collections, the last of them 559 (Bugs10 SIDE-21, which
 *  that is).
 */
static void
bugs10_side20(void)
{
    static char out[1048576];   /*  the collector's log of forty trials  */
    const char *probe = fixture("bugs10-side20.st");
    char        batch[1024];
    char        command[2048];
    int         status;

    if (write_file(probe,
        "| rec r bad deep ok sym glob |\n"
        "bad := OrderedCollection new. deep := 0. ok := 0. rec := nil.\n"
        "sym := LibraryLocks classPool at: #Symbols.\n"
        "glob := LibraryLocks classPool at: #Globals.\n"
        "Smalltalk at: #Side20G put: 0. Smalltalk at: #Side20H put: 0.\n"
        "rec := [:i :blk | i = 0 ifTrue: [blk value]\n"
        "  ifFalse: [rec value: i - 1 value: blk]].\n"
        "1920 to: 2010 do: [:d |\n"
        "  r := [[rec value: d value: [('side20x', d printString) asSymbol].\n"
        "     #ok]\n"
        "    on: RecursionDepthExceeded do: [:e |\n"
        "      e return: ('side20h', d printString) asSymbol]]\n"
        "    on: Error do: [:e | e messageText].\n"
        "  r == #ok ifTrue: [ok := ok + 1] ifFalse: [\n"
        "    r isSymbol ifTrue: [deep := deep + 1]\n"
        "      ifFalse: [bad add: d -> r]].\n"
        "  r := [[rec value: d value: [Smalltalk at: #Side20G put: d]. #ok]\n"
        "    on: RecursionDepthExceeded do: [:e |\n"
        "      e return: (Smalltalk at: #Side20H put: d)]]\n"
        "    on: Error do: [:e | e messageText].\n"
        "  (r == #ok or: [r = d]) ifFalse: [bad add: d negated -> r].\n"
        "  (sym isHeld or: [glob isHeld]) ifTrue: [bad add: d]].\n"
        "Smalltalk removeKey: #Side20G. Smalltalk removeKey: #Side20H.\n"
        "^{bad asArray. deep > 0. ok > 0} printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-20: could not write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n3 + 4\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-20: could not write the batch\n");
        unlink(probe);
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_CALL_DEPTH=2000 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 1 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-20: could not run the server\n");
    } else {
        expect(out, "==> '(() true true )'",
               "Bugs10 SIDE-20 RecursionDepthExceeded is not raised inside "
               "the Symbol lock's or the globals lock's section");
        expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-20 the pool carried on");
    }
    unlink(probe);

    status = bugs8_om1_run("bugs10-side20-om.st",
        "| keep extra pads n0 bad told hits lock |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. hits := 0. pads := Array new: 100.\n"
        "lock := LibraryLocks classPool at: #Globals.\n"
        "Smalltalk at: #Side20G put: 0. Smalltalk at: #Side20H put: 0.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad | | r |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  r := [[ | i | i := 0.\n"
        "    [Smalltalk at: #Side20G put: i.\n"
        "     extra at: (i := i + 1) put: (Array new: 1)] repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1.\n"
        "        e return: (Smalltalk at: #Side20H put: pad)]]\n"
        "    on: Error do: [:e | e return: e messageText].\n"
        "  extra := nil.\n"
        "  r = pad ifTrue: [hits := hits + 1].\n"
        "  (r = pad and: [lock isHeld not]) ifFalse: [bad add: pad -> r]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "Smalltalk removeKey: #Side20G. Smalltalk removeKey: #Side20H.\n"
        "^{told. hits. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-20: could not run the globals sweep\n");
        return;
    }
    expect(out, "==> (40 40 () )",
           "Bugs10 SIDE-20 a handler of an OutOfMemory told beside a write "
           "of a global writes another");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-20 the pool carried on after "
           "the globals sweep");

    status = bugs8_om1_run("bugs10-side20-om.st",
        "| keep extra pads n0 bad told lock |\n"
        "keep := Array new: 1100000. n0 := 0. bad := OrderedCollection new.\n"
        "told := 0. pads := Array new: 100.\n"
        "lock := LibraryLocks classPool at: #Symbols.\n"
        "[[keep at: (n0 := n0 + 1) put: (Array new: 1)] repeat]\n"
        "    on: OutOfMemory do: [:e | e return: nil].\n"
        "keep := nil. Smalltalk garbageCollect. Smalltalk garbageCollect.\n"
        "keep := Array new: n0.\n"
        "1 to: n0 - 600 do: [:j | keep at: j put: (Array new: 1)].\n"
        "0 to: 39 do: [:pad | | r |\n"
        "  pads at: pad + 1 put: (Array new: 1).\n"
        "  extra := Array new: 4000.\n"
        "  Smalltalk garbageCollect.\n"
        "  r := [[ | i | i := 0.\n"
        "    [extra at: (i := i + 1) put:\n"
        "       ('side20s', pad printString, '-', i printString) asSymbol]\n"
        "       repeat]\n"
        "      on: OutOfMemory do: [:e | told := told + 1.\n"
        "        e return: ('side20t', pad printString) asSymbol]]\n"
        "    on: Error do: [:e | e return: e messageText].\n"
        "  extra := nil.\n"
        "  (r isSymbol and: [lock isHeld not]) ifFalse: [bad add: pad -> r]].\n"
        "keep := nil. Smalltalk garbageCollect.\n"
        "^{told. bad asArray}\n",
        1, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL Bugs10 SIDE-20: could not run the Symbol sweep\n");
        return;
    }
    expect(out, "==> (40 () )",
           "Bugs10 SIDE-20 a handler of an OutOfMemory told beside an "
           "intern interns another");
    expect(out, "3 + 4 ==> 7", "Bugs10 SIDE-20 the pool carried on after "
           "the Symbol sweep");
}

/*
 *  Bugs09 KERNB-2: lib/Probe's Unwind fixture on eight workers.  Its
 *  class variable Trace was an OrderedCollection every case added to with
 *  no lock, and a caller that read nil stored a fresh one over it: eight
 *  workers each running `Unwind normal' a thousand times all died in
 *  OrderedCollection>>add: with SubscriptOutOfBounds, three of them in
 *  the ensure: blocks their handlers' returns ran, and the pool stopped
 *  with every process blocked.  Trace is read and written under a Mutex
 *  now, and every one of the 24,000 notes is there.
 */
static void
bugs9_kernb2(void)
{
    bugs7_probe("bugs9-kernb2.st",
        "| sems errs |\n"
        "Unwind reset. errs := 0.\n"
        "sems := (1 to: 8) collect: [:k | Semaphore new].\n"
        "1 to: 8 do: [:k | [[1 to: 1000 do: [:i | Unwind normal]]\n"
        "    on: Error do: [:e | errs := errs + 1].\n"
        "  (sems at: k) signal] fork].\n"
        "sems do: [:s | s wait].\n"
        "^'trace ', Unwind trace size printString, ' errors ', "
        "errs printString\n",
        8, "==> 'trace 24000 errors 0'",
        "Bugs09 KERNB-2 Unwind's trace on eight workers");
}

/*
 *  Bugs09 DOCS-2: ST_STOP_GRACE_SECONDS went through strtol and fell back
 *  to thirty seconds in silence for `abc', `1e3', `-5' and 7200, where
 *  Appendix A says a variable set to something that is not a number is
 *  named on standard error and its default used.  It is said now, and a
 *  number in range is still taken.  Asked through the primitive the
 *  image reads it by, Socket class>>stopGraceMilliseconds.
 */
static void
bugs9_docs2(void)
{
    static char out[65536];
    static const char *values[] = { "abc", "7200", "7" };
    static const char *wanted[] = { "==> 30000", "==> 30000", "==> 7000" };
    char        command[1024];
    unsigned    i;

    if (write_file(BATCH, "Socket stopGraceMilliseconds\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL DOCS-2: cannot write the batch\n");
        return;
    }
    for (i = 0; i < 3; ++i) {
        char    said[160];

        snprintf(command, sizeof command,
                 "ST_STOP_GRACE_SECONDS=%s " ST_TEST_TIMEOUT " -k 2 "
                 SERVE_SECONDS " %s -serve %s -workers 1 \"$(cat %s)\" 2>&1",
                 values[i], st2026, IMAGE, BATCH);
        ++st_test_checks;
        if (run(command, out, sizeof out) < 0) {
            ++st_test_failures;
            printf("  FAIL DOCS-2: could not run the server\n");
            continue;
        }
        expect(out, wanted[i], "Bugs09 DOCS-2 the grace the image is told");
        snprintf(said, sizeof said, "ST_STOP_GRACE_SECONDS=%s is not a "
                 "whole number of seconds from 0 to 3600; waiting 30",
                 values[i]);
        ++st_test_checks;
        if ((strstr(out, said) != NULL) != (i < 2)) {
            ++st_test_failures;
            printf("  FAIL Bugs09 DOCS-2: ST_STOP_GRACE_SECONDS=%s %s\n",
                   values[i], i < 2 ? "was not said" : "was said");
        }
    }
}

/*
 *  Bugs08 SCHED-9.  A worker with nothing to run slept a tenth of a
 *  millisecond and looked again, for as long as nothing came: eight idle
 *  workers woke about 9,800 times a second each and spent 12% of a core
 *  on a pool with nothing to do.  They wait on a bell now, rung by
 *  whatever makes work for them, and back off while nothing does.
 *  Counted as the voluntary context switches of the whole server run --
 *  eight workers with every process asleep on a three-second Delay --
 *  from this process's children's usage, which the run adds to when it
 *  is reaped.  Before: about 235,000; now about a thousand.
 */
static void
bugs8_sched9(void)
{
    static char     out[65536];
    struct rusage   before;
    struct rusage   after;
    long            switches;
    int             status;

    getrusage(RUSAGE_CHILDREN, &before);
    status = serve("(Delay forSeconds: 3) wait\n3 + 4\n", 8, out, sizeof out);
    getrusage(RUSAGE_CHILDREN, &after);
    switches = after.ru_nvcsw - before.ru_nvcsw;
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL SCHED-9: could not run the server\n");
        return;
    }
    printf("  SCHED-9: eight idle workers for three seconds made %ld "
           "voluntary switches\n", switches);
    expect(out, "3 + 4 ==> 7", "Bugs08 SCHED-9 the pool answered after "
                               "its idle wait");
    ++st_test_checks;
    if (switches > 30000) {
        ++st_test_failures;
        printf("  FAIL Bugs08 SCHED-9: %ld voluntary switches, want 30,000 "
               "or fewer\n", switches);
    }
}

/*
 *  Bugs08 INTERP-7, a sender that is not a context.  A forked process
 *  whose frame was given a String for its sender returned into it, and
 *  the refusal stopped the run -- under -serve the pool, every process
 *  with it.  The process is ended now, and the rest of the batch runs.
 *  Before: "asked to run an object that is not a context" and no 7.
 */
static void
bugs8_interp7(void)
{
    check_survives("[thisContext instVarAt: 1 put: 'abc'. 3] fork. "
                   "(Delay forMilliseconds: 100) wait. 1\n3 + 4\n",
                   "is not a context; the process is ended",
                   "Bugs08 INTERP-7 a sender that is not a context ends the "
                   "process and not the pool");
}

/*
 *  Bugs08 COMP-24: the audit's restart loop, in miniature.  An image run
 *  with -serve is never saved, and each start's first request for a
 *  service loads its Tonel file and appends its source to the changes
 *  file: the file grew by the back end's size on every start, until it
 *  passed the 4194304 bytes a source position can reach and every service
 *  failed to compile, for good.  Now a start cuts the file back to the
 *  length it had when the image was saved, keeping what it cut as
 *  `<changes>.unsaved'.  Three starts of a private image each serve
 *  Adder through a RestServer and the image's own Socket and find its
 *  source; the changes file is as long after each start as after the
 *  first, and `.unsaved' holds one start's worth.  Before: 731, 1462 and
 *  2193 bytes, and no `.unsaved'.
 */
static void
bugs8l_comp24(void)
{
    static char out[65536];
    const char *image = fixture("bugs8l-c24.im");
    const char *batch = fixture("bugs8l-c24-batch.st");
    char        changes[1024];
    char        unsaved[1100];
    char        command[2048];
    struct stat st;
    long long   built;
    long long   after[3];
    long long   kept;
    int         k;

    snprintf(changes, sizeof changes, "%s.changes", image);
    snprintf(unsaved, sizeof unsaved, "%s.unsaved", changes);
    unlink(changes);
    unlink(unsaved);
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, image);
    run(command, out, sizeof out);
    built = stat(changes, &st) == 0 ? (long long) st.st_size : -1;
    if (write_file(batch,
            "| crlf server sock body buf n reply | "
            "crlf := String with: (Character value: 13) with: (Character value: 10). "
            "server := RestServer new port: 0; bindAddress: '127.0.0.1'; "
            "backendDirectory: 'tests/rest-backend'; requireAuthentication: false; "
            "name: 'comp24'; yourself. server start. "
            "body := '{\"_class\":\"services.Adder\",\"_method\":\"addNumbers\","
            "\"num1\":3,\"num2\":4}'. "
            "sock := Socket connectTo: '127.0.0.1' port: server port. "
            "sock send: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, "
            "'Content-Type: application/json', crlf, 'Content-Length: ', "
            "body size printString, crlf, 'Connection: close', crlf, crlf, body. "
            "buf := String new: 4000. n := sock receiveInto: buf timeout: 20000. "
            "sock close. server stop. "
            "reply := n isNil ifTrue: [''] ifFalse: [buf copyFrom: 1 to: n]. "
            "'served ', ((reply indexOfSubCollection: '\"num3\":7' startingAt: 1)"
            " > 0) printString\n"
            "'source ', ((((Smalltalk at: #Adder) sourceCodeAt: #addNumbers) "
            "asString indexOfSubCollection: 'num1' startingAt: 1) > 0) printString\n")
        != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL COMP-24: cannot write the batch\n");
        return;
    }
    for (k = 0; k < 3; ++k) {
        snprintf(command, sizeof command,
                 ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 2"
                 " \"$(cat %s)\" 2>&1", st2026, image, batch);
        run(command, out, sizeof out);
        expect(out, "==> 'served true'", "COMP-24 the service answers");
        expect(out, "==> 'source true'", "COMP-24 with its source");
        if (k > 0)
            expect(out, "bytes compiled since the image was",
                   "COMP-24 the cut is said");
        after[k] = stat(changes, &st) == 0 ? (long long) st.st_size : -1;
    }
    kept = stat(unsaved, &st) == 0 ? (long long) st.st_size : -1;
    ++st_test_checks;
    if (built < 0 || after[0] <= built || after[1] != after[0]
     || after[2] != after[0] || kept != after[0] - built) {
        ++st_test_failures;
        printf("  FAIL COMP-24: the changes file was %lld bytes built and "
               "%lld, %lld, %lld after three starts, and .unsaved %lld; "
               "want each start's the same and .unsaved one start's\n",
               built, after[0], after[1], after[2], kept);
    }
    unlink(unsaved);
}

/*
 *  Bugs11 COMP-6: the change list on what COMP-24 keeps.  A -serve start
 *  moves the changes file's tail, everything compiled since the save, to
 *  `<changes>.unsaved', byte for byte; and the change list read it
 *  through nextChunk, which makes every line feed a carriage return, as
 *  it reads a file another system wrote -- Bugs08 FILES-16 had made it
 *  read only SourceFiles verbatim.  So a method recovered from the one
 *  record a served run's work has was compiled from another text.  The
 *  first start compiles two methods whose literals hold a line feed and
 *  a carriage return and line feed; the second, which cuts them to
 *  `.unsaved', scans that file, does every change in it, and asks the
 *  methods again.  Before: `(2 3 3 false false )', the CR LF literal one
 *  character short and neither source holding its line feed.
 */
static void
bugs11_comp6(void)
{
    static char out[65536];
    const char *image = fixture("bugs11-comp6.im");
    const char *batch = fixture("bugs11-comp6-batch.st");
    const char *recover = fixture("bugs11-comp6-recover.st");
    char        command[2048];

    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, image);
    if (run(command, out, sizeof out) != 0
     || write_file(batch,
            "| lf cr | lf := String with: (Character value: 10). "
            "cr := String with: (Character value: 13). "
            "Object compile: 'bugs11C6Lf', cr, ' ^''a', lf, 'b'' size' "
            "classified: 'probe' notifying: nil. "
            "Object compile: 'bugs11C6CrLf', cr, ' ^''a', cr, lf, 'b'' size' "
            "classified: 'probe' notifying: nil. "
            "Array with: Object new bugs11C6Lf with: Object new bugs11C6CrLf\n")
        != 0
     || write_file(recover,
            "| cl list lf | lf := Character value: 10. cl := ChangeList new. "
            "cl scanFile: ((FileStream oldFileNamed: (SourceFiles at: 2) name, "
            "'.unsaved') readOnly; yourself). "
            "list := cl instVarAt: (ChangeList allInstVarNames indexOf: 'list'). "
            "1 to: list size do: [:i | cl doThis: i]. "
            "Array with: list size with: Object new bugs11C6Lf "
            "with: Object new bugs11C6CrLf "
            "with: ((Object sourceCodeAt: #bugs11C6Lf) includes: lf) "
            "with: ((Object sourceCodeAt: #bugs11C6CrLf) includes: lf)\n")
        != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL COMP-6: cannot build the image or write the batches\n%s\n",
               out);
        return;
    }
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 1"
             " \"$(cat %s)\" 2>&1", st2026, image, batch);
    run(command, out, sizeof out);
    expect(out, "==> (3 4 )", "COMP-6 the methods as accepted");
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s -serve %s -workers 1"
             " \"$(cat %s)\" 2>&1", st2026, image, recover);
    run(command, out, sizeof out);
    expect(out, "bytes compiled since the image was",
           "COMP-6 the second start cuts the changes to .unsaved");
    expect(out, "==> (2 3 4 true true )",
           "COMP-6 the methods recovered from .unsaved as accepted");
}

/*
 *  Bugs11 OM-1.  The collection OM_image_load makes runs before the
 *  interpreter has installed its root provider, and it marked one slot of
 *  the image header's eight: a display Form or input Semaphore that only
 *  C held when the image was saved was reclaimed by the load, and
 *  ST_interp_init adopted the freed entries.  The startup here makes a
 *  DisplayScreen the screen and a Semaphore the input semaphore, keeps
 *  each in a WeakArray and nowhere else, and saves; the resumed run reads
 *  the WeakArray.  The tree before answered `display UndefinedObject
 *  semaphore UndefinedObject', both taken by the load's collection.
 */
static void
bugs11_om1(void)
{
    static char out[65536];
    const char *snap  = fixture("bugs11-om1");
    const char *probe = fixture("bugs11-om1.st");
    char        saved[1100];
    char        changes[1100];
    char        text[2048];
    char        batch[1024];
    char        command[2048];

    snprintf(saved, sizeof saved, "%s.im", snap);
    snprintf(changes, sizeof changes, "%s.changes", saved);
    unlink(saved);
    unlink(changes);
    snprintf(text, sizeof text,
        "| w |\n"
        "[ | d s | d := DisplayScreen extent: 64@64. d beDisplay. "
        "s := Semaphore new. InputState new primInputSemaphore: s. "
        "Smalltalk at: #Bugs11Om1 put: (WeakArray with: d with: s)] value.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "w := Smalltalk at: #Bugs11Om1.\n"
        "^'display ', (w at: 1) class name, ' semaphore ', "
        "(w at: 2) class name\n", snap);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-1: cannot write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    serve(batch, 2, out, sizeof out);
    expect(out, "wrote ", "OM-1 the image is saved");
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 2>&1", st2026, saved);
    run(command, out, sizeof out);
    expect(out, "==> 'display DisplayScreen semaphore Semaphore'",
           "OM-1 the screen and input semaphore only C held survive the load");
    unlink(saved);
    unlink(changes);
}

/*
 *  Bugs11 OM-2.  A snapshot carried none of the reserve's lifts: a
 *  process saved inside its OutOfMemory handler, the table still at the
 *  ceiling, was resumed holding nothing, told OutOfMemory again inside
 *  its own handler and ended there, and the process waiting for it waited
 *  for good.  A forked process runs out of room under a ceiling of
 *  262,144, signals from its handler and waits; the batch's process saves
 *  the image and quits; the resumed run lets the handler go on to make
 *  2,000 Arrays and answer, and waits for it.  The tree before answered
 *  `ERR OutOfMemory: out of room: no object table entry for a method's
 *  context' in the batch's own process: with no lift held in the resumed
 *  run it is no bystander to a holder's handler, and was told at once
 *  near the ceiling (Bugs09 OM-2), as the holder would have been after.
 */
static void
bugs11_om2(void)
{
    static char out[65536];
    const char *snap  = fixture("bugs11-om2");
    const char *probe = fixture("bugs11-om2.st");
    char        saved[1100];
    char        changes[1100];
    char        text[2048];
    char        batch[1024];
    char        command[2048];

    snprintf(saved, sizeof saved, "%s.im", snap);
    snprintf(changes, sizeof changes, "%s.changes", saved);
    unlink(saved);
    unlink(changes);
    snprintf(text, sizeof text,
        "| a sem done res |\n"
        "sem := Semaphore new. done := Semaphore new.\n"
        "[a := OrderedCollection new.\n"
        " res := [[a add: (Array new: 1)] repeat] on: OutOfMemory do: "
        "[:e | | more |\n"
        "   sem signal. done wait.\n"
        "   more := (1 to: 2000) collect: [:i | Array new: 1].\n"
        "   e return: more size].\n"
        " a := nil. sem signal] fork.\n"
        "sem wait.\n"
        "(Smalltalk snapshotAs: '%s' thenQuit: true) ifTrue: [^'saved'].\n"
        "done signal. sem wait.\n"
        "^'handler answered ', res printString\n", snap);
    if (write_file(probe, text) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-2: cannot write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-2: cannot write the batch\n");
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_OBJECTS=262144 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    run(command, out, sizeof out);
    expect(out, "wrote ", "OM-2 the image is saved inside the handler");
    snprintf(command, sizeof command,
             "ST_MAX_OBJECTS=262144 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 2>&1", st2026, saved);
    run(command, out, sizeof out);
    expect(out, "==> 'handler answered 2000'",
           "OM-2 the resumed handler has the room it had");
    unlink(saved);
    unlink(changes);
}

/*
 *  Bugs11 OM-3, the OutOfMemory half.  A process the reserve cannot lift
 *  again -- told, its rope spent -- and refused inside a library lock's
 *  section was ended there with no unwinding, and the lock stayed owned
 *  by a process that would never run again.  A forked process runs out of
 *  room under a ceiling of 262,144, and its handler goes on filling a
 *  collection a hundred Arrays at a time inside `LibraryLocks
 *  holdingSymbols:', so nearly every refusal past its rope lands inside
 *  the section.  The batch's process waits, without allocating, until it
 *  has been ended, and asks whether it was, whether the Symbols lock is
 *  owned by it and whether the lock is held.  The tree before answered
 *  `(true true true )' in three runs of three.
 */
static void
bugs11_om3_rope(void)
{
    static char out[65536];
    const char *probe = fixture("bugs11-om3.st");
    char        batch[1024];
    char        command[2048];

    if (write_file(probe,
        "| m p |\n"
        "m := LibraryLocks classPool at: #Symbols.\n"
        "p := [| a | a := OrderedCollection new.\n"
        "  [[a add: (Array new: 1)] repeat] on: OutOfMemory do: [:e |\n"
        "    [LibraryLocks holdingSymbols:\n"
        "       [100 timesRepeat: [a add: (Array new: 1)]]] repeat]]"
        " newProcess.\n"
        "p resume.\n"
        "1 to: 10 do: [:i | p suspendedContext isNil ifFalse:"
        " [(Delay forSeconds: 5) wait]].\n"
        "^{p suspendedContext isNil. m owner == p. m isHeld} printString\n")
        != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-3: cannot write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') "
             "contentsOfEntireFile\n", probe);
    if (write_file(BATCH, batch) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-3: cannot write the batch\n");
        return;
    }
    snprintf(command, sizeof command,
             "ST_MAX_OBJECTS=262144 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 2 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    run(command, out, sizeof out);
    expect(out, "==> '(true false false )'",
           "OM-3 a process ended past its rope inside a library lock's "
           "section gives the lock back");
}

/*
 *  Bugs11 SCHED-2.  An idle worker that had drained the timer's signal,
 *  or been handed the process it woke, still counted as idle, and the
 *  wake was nowhere the verdict looked: the timer had fired, no socket
 *  was armed, the queue was empty.  Taken off the core there for ten
 *  milliseconds, it let the other idle workers count a hundred looks of
 *  a still pool and stop the image as `every process is blocked' while a
 *  process was being woken.  ST_IDLE_STALL_MS stands in for the host
 *  (see idle_stall in st_sched.c): every idle worker that has just taken
 *  a signal or a process sleeps 100 ms before going on.  Five 30 ms
 *  Delays on two workers and on four; the tree before ended both at the
 *  first.  And the verdict must still come with the stall when it is
 *  true: a Delay, then a Semaphore nobody signals.
 */
static void
bugs11_sched2(void)
{
    static char out[65536];
    char        command[2048];
    unsigned    workers;

    if (write_file(BATCH,
            "| t | t := Time millisecondClockValue. "
            "5 timesRepeat: [(Delay forMilliseconds: 30) wait]. "
            "'woke after ', (Time millisecondClockValue - t >= 150) "
            "printString\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL SCHED-2: cannot write the batch\n");
        return;
    }
    for (workers = 2; workers <= 4; workers += 2) {
        snprintf(command, sizeof command,
                 "ST_IDLE_STALL_MS=100 " ST_TEST_TIMEOUT " -k 2 "
                 SERVE_SECONDS " %s -serve %s -workers %u \"$(cat %s)\" 2>&1",
                 st2026, IMAGE, workers, BATCH);
        run(command, out, sizeof out);
        expect(out, "==> 'woke after true'",
               "SCHED-2 a stalled idle worker's wake is waited for");
        expect_absent(out, "every process is blocked",
                      "SCHED-2 no verdict with a wake in a worker's hands");
    }
    if (write_file(BATCH,
            "(Delay forMilliseconds: 30) wait. Semaphore new wait. "
            "'not reached'\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL SCHED-2: cannot write the batch\n");
        return;
    }
    snprintf(command, sizeof command,
             "ST_IDLE_STALL_MS=100 " ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS
             " %s -serve %s -workers 4 \"$(cat %s)\" 2>&1",
             st2026, IMAGE, BATCH);
    run(command, out, sizeof out);
    expect(out, "every process is blocked",
           "SCHED-2 the verdict still comes once the wake has landed");
    expect_absent(out, "not reached", "SCHED-2 the wait is not passed");
}

/*
 *  Bugs11 FILES-4.  When primitive 97 could not write the image its
 *  reason went to stderr and nowhere else, and the image's Error said
 *  1983's `a primitive has failed'.  The image is saved here under a name
 *  whose .im is a directory, so the rename that puts the new image in
 *  place is refused; the Error carries the reason now.  Before: `ERR a
 *  primitive has failed'.
 */
static void
bugs11_files4(void)
{
    static char out[65536];
    const char *base = fixture("bugs11-files4");
    char        target[1100];
    char        batch[2048];

    snprintf(target, sizeof target, "%s.im", base);
    rmdir(target);
    if (mkdir(target, 0700) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL FILES-4: cannot make %s\n", target);
        return;
    }
    snprintf(batch, sizeof batch,
             "[Smalltalk snapshotAs: '%s'. 'saved'] on: Error do: "
             "[:e | 'ERR ', e messageText]\n", base);
    serve(batch, 2, out, sizeof out);
    expect(out, "==> 'ERR the image could not be written: cannot replace",
           "FILES-4 a failed save says why");
    expect(out, "Is a directory'", "FILES-4 in the system's words");
    rmdir(target);
}

/*
 *  Bugs11 INTERP-6.  Primitive 248 took any object as its text and wrote
 *  its body as bytes -- `#(1 2 3)' gave 03 00 00, the low bytes of the
 *  tagged SmallInteger 1, and `3 @ 4' 07 00 -- and a SmallInteger failed
 *  into a fallback that printed nothing.  It takes a String now, and what
 *  it refuses is printed as its displayString.  Before: raw bytes for
 *  three of these lines and nothing for 42.
 */
static void
bugs11_interp6(void)
{
    static char out[65536];

    serve("nil reportOnStandardError: 'p248 a String'. "
          "nil reportOnStandardError: #(1 2 3). "
          "nil reportOnStandardError: 3 @ 4. "
          "nil reportOnStandardError: 42. "
          "nil reportOnStandardError: 'p248 a Text' asText. "
          "nil reportOnStandardError: #p248Symbol. "
          "'p248 done'\n", 1, out, sizeof out);
    expect(out, "p248 a String\n(1 2 3 )\n3@4\n42\np248 a Text\np248Symbol\n",
           "INTERP-6 what is not a String is printed, not copied as bytes");
    expect(out, "==> 'p248 done'", "INTERP-6 the batch goes on");
}

/*
 *  Bugs11 FILES-2.  -bootstrap was the one command Bugs10 FILES-3's rule
 *  left out: `-inject ... -bootstrap' and `-wiggle -bootstrap' built the
 *  image, posted and moved nothing and exited 0; and a second
 *  -screenshot, before -bootstrap or after it, silently took the first
 *  one's place, as a second -o did before Bugs08 DOCS-8.  Each is
 *  refused with status 2 and a sentence now, and so is a second -inject
 *  before -run; the last run, one -screenshot with -bootstrap, is the
 *  control.  Before: 0 0 0 and a2.pbm alone, and a run for the -inject.
 */
static void
bugs11_files2(void)
{
    static char out[65536];
    const char *a1 = fixture("bugs11-files2-a1.pbm");
    const char *a2 = fixture("bugs11-files2-a2.pbm");
    char        command[2048];
    int         status;
    unsigned    i;
    static const char *const refused[][3] = {
        { "-inject 'k 1' -bootstrap -profile profiles/bluebook.profile "
          "-eval '3+4'", "-inject goes with -run; -bootstrap reads no input",
          "-inject before -bootstrap" },
        { "-wiggle -bootstrap -profile profiles/bluebook.profile -eval '3+4'",
          "-wiggle goes with -run; -bootstrap moves no pointer",
          "-wiggle before -bootstrap" },
        { "-screenshot %s -bootstrap -profile profiles/bluebook.profile "
          "-screenshot %s -eval '3+4'",
          "-screenshot is given twice, and -bootstrap takes one",
          "-screenshot before and after -bootstrap" },
        { "-screenshot %s -screenshot %s -bootstrap -profile "
          "profiles/bluebook.profile -eval '3+4'",
          "-screenshot is given twice, and a run writes one",
          "two -screenshots before -bootstrap" },
        { "-inject 'w 1' -inject 'w 2' -run no-such.image",
          "-inject is given twice, and a run posts one script",
          "two -injects before -run" }
    };

    for (i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        char    options[1024];
        char    what[256];

        unlink(a1);
        unlink(a2);
        snprintf(options, sizeof options, refused[i][0], a1, a2);
        snprintf(command, sizeof command,
                 "SDL_VIDEODRIVER=dummy " ST_TEST_TIMEOUT " -k 2 120 %s %s 2>&1",
                 st2026, options);
        status = run(command, out, sizeof out);
        snprintf(what, sizeof what, "FILES-2 %s is refused", refused[i][2]);
        ++st_test_checks;
        if (status != 2 || access(a1, F_OK) == 0 || access(a2, F_OK) == 0) {
            ++st_test_failures;
            printf("  FAIL %s: exit %d, want 2, and no screenshot\n", what,
                   status);
        }
        expect(out, refused[i][1], what);
    }
    unlink(a1);
    snprintf(command, sizeof command,
             "SDL_VIDEODRIVER=dummy " ST_TEST_TIMEOUT " -k 2 120 %s -screenshot %s "
             "-bootstrap -profile profiles/bluebook.profile -eval '3+4' 2>&1",
             st2026, a1);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0 || access(a1, F_OK) != 0) {
        ++st_test_failures;
        printf("  FAIL FILES-2: one -screenshot with -bootstrap should write it"
               " (exit %d)\n", status);
    }
    unlink(a1);
    unlink(a2);
}

/*
 *  Bugs11 COMP-7.  -syntax names each kind of failure by an example
 *  method, and cut its `first line' at a line feed where the readers hand
 *  methods over with carriage returns: the example was the whole method
 *  with its CRs, and a terminal wrote its lines over the report's.  It is
 *  the selector now, as the primitive report gives it, and a class-side
 *  method says so.  Before: `Bugs11Sy>>broken: x\r\t| a |\r\ta := 3 +.\r...'.
 */
static void
bugs11_comp7(void)
{
    static char out[65536];
    const char *file = fixture("Bugs11Sy.class.st");
    const char *file2 = fixture("Bugs11Sz.class.st");
    char        command[2048];

    if (write_file(file,
            "Class {\n\t#name : #Bugs11Sy,\n\t#superclass : #Object,\n"
            "\t#category : 'Bugs11Sy'\n}\n\n"
            "{ #category : 'x' }\nBugs11Sy >> broken: x [\n\t| a |\n"
            "\ta := 3 +.\n\t^a\n]\n") != 0
     || write_file(file2,
            "Class {\n\t#name : #Bugs11Sz,\n\t#superclass : #Object,\n"
            "\t#category : 'Bugs11Sy'\n}\n\n"
            "{ #category : 'x' }\nBugs11Sz class >> alsoBroken [\n"
            "\t| a |\n\ta := 3 +.\n\t^a\n]\n") != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL COMP-7: cannot write the classes\n");
        return;
    }
    snprintf(command, sizeof command, "%s -syntax %s 2>&1", st2026, file);
    run(command, out, sizeof out);
    expect(out, "Bugs11Sy>>broken:\n", "COMP-7 the example is the selector");
    expect_absent(out, "\r", "COMP-7 no carriage return in the report");
    snprintf(command, sizeof command, "%s -syntax %s 2>&1", st2026, file2);
    run(command, out, sizeof out);
    expect(out, "Bugs11Sz class>>alsoBroken\n",
           "COMP-7 a class-side example says so");
    unlink(file);
    unlink(file2);
}

/*
 *  Bugs11 KERNA-2.  Under the pharo-collections and pharo-weak profiles
 *  nothing answered asLargerPowerOfTwo, which Pharo's MethodDictionary
 *  class>>sizeFor: sends, so new:, compactWithoutBecome and compact all
 *  raised, and Pharo's MethodDictionary class>>compactAllInstances --
 *  which HashedCollection compactAll sends -- took nil for every
 *  dictionary's compacted copy under -serve and forwarded all 858 of
 *  them to nil: the next send anywhere found no method, and the batch
 *  ended there.  And with the selector supplied, compactAllInstances
 *  wrote a copy whose capacity came out the same over the live
 *  dictionary with copyFrom:, a field at a time here, while lookups on
 *  other workers read it: the shape Bugs10 KERNB-5 took out of the four
 *  methods bugs10_kernb5 checks (which races removeKey: only).
 *  lib/Collections-Compat defines the selector, and compactAllInstances
 *  compacts each dictionary by compact, which ends in become:, under the
 *  method lock.  Twenty-two methods of one class, whose selectors fall in
 *  the six highest buckets of its 32-slot dictionary so that clusters
 *  wrap, are performed by three workers while the main process gives the
 *  dictionary a scrambled layout and compacts every dictionary in the
 *  image, for three seconds (five compactions of every dictionary); then
 *  HashedCollection compactAll, and new:.  Before: `asLargerPowerOfTwo'
 *  not understood for both lines; with only that selector supplied,
 *  `(5 53 16 ...)' and `(5 82 15 ...)' -- wrong methods and refused sends
 *  of selectors that had a method.
 */
static void
bugs11_kerna2(void)
{
    static char out[65536];
    const char *image = fixture("bugs11-kerna2.im");
    const char *setup = fixture("bugs11-kerna2-setup.st");
    const char *race = fixture("bugs11-kerna2-race.st");
    const char *all = fixture("bugs11-kerna2-all.st");
    char        command[2048];
    char        batch[2048];
    char        changes[1024];
    int         status;

    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/pharo-collections.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, image);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL KERNA-2: cannot build the pharo-collections image "
               "(exit %d)\n", status);
        return;
    }
    if (write_file(setup,
            "| c sels meths groups pick |\n"
            "c := Object subclass: #Kerna2Probe instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'Probe'.\n"
            "groups := Dictionary new.\n"
            "1 to: 2000 do: [:i | | s | s := ('k', i printString) asSymbol.\n"
            "  (groups at: s basicIdentityHash \\\\ 32 ifAbsentPut: "
            "[OrderedCollection new]) add: s].\n"
            "pick := OrderedCollection new.\n"
            "(groups keys asSortedCollection asArray last: 6) do: [:b | "
            "pick addAll: ((groups at: b) asArray first: 4)].\n"
            "sels := (pick asArray first: 22).\n"
            "1 to: 22 do: [:i | c compile: (sels at: i), ' ^', i printString "
            "classified: 'x'].\n"
            "c compile: 'doesNotUnderstand: aMessage ^#dnu' classified: 'x'.\n"
            "meths := sels collect: [:s | c compiledMethodAt: s].\n"
            "Smalltalk at: #Kerna2Sels put: sels.\n"
            "Smalltalk at: #Kerna2Scr put: [ | m | m := MethodDictionary new.\n"
            "  sels reverse do: [:s | m at: s put: (meths at: (sels indexOf: s))].\n"
            "  m at: #doesNotUnderstand: put: (c compiledMethodAt: "
            "#doesNotUnderstand:).\n"
            "  m].\n"
            "Smalltalk at: #Kerna2State put: (Array with: false).\n"
            "^c selectors size\n") != 0
     || write_file(race,
            "| c sels scr st done lock wrong dnu d t0 n |\n"
            "c := Kerna2Probe. sels := Kerna2Sels. scr := Kerna2Scr.\n"
            "st := Kerna2State. d := c methodDict.\n"
            "done := Semaphore new. lock := Mutex new. wrong := 0. dnu := 0.\n"
            "1 to: 3 do: [:w | [ | o myW myD |\n"
            "  o := c new. myW := 0. myD := 0.\n"
            "  [st at: 1] whileFalse: [1 to: 22 do: [:i | | res |\n"
            "    res := o perform: (sels at: i).\n"
            "    res = i ifFalse: [res == #dnu\n"
            "      ifTrue: [myD := myD + 1] ifFalse: [myW := myW + 1]]]].\n"
            "  lock critical: [wrong := wrong + myW. dnu := dnu + myD].\n"
            "  done signal] fork].\n"
            "t0 := Time millisecondClockValue. n := 0.\n"
            "[Time millisecondClockValue - t0 < 3000] whileTrue: [\n"
            "  LibraryLocks holdingMethods: [d become: scr value].\n"
            "  MethodDictionary compactAllInstances.\n"
            "  n := n + 1].\n"
            "st at: 1 put: true. 3 timesRepeat: [done wait].\n"
            "^{n > 0. wrong. dnu. c methodDict == d. d capacity. "
            "(1 to: 22) allSatisfy: [:i | (c new perform: (sels at: i)) = i]}\n") != 0
     || write_file(all,
            "HashedCollection compactAll.\n"
            "^{3 printString. Kerna2Probe new perform: (Kerna2Sels at: 5). "
            "(MethodDictionary new: 5) capacity. "
            "(Kerna2Probe methodDict compactWithoutBecome) capacity}\n") != 0) {
        ++st_test_failures;
        printf("  FAIL KERNA-2: cannot write the probe\n");
        return;
    }
    snprintf(batch, sizeof batch,
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n"
             "Compiler evaluate: (FileStream oldFileNamed: '%s') contentsOfEntireFile\n",
             setup, race, all);
    if (write_file(BATCH, batch) != 0)
        return;
    snprintf(command, sizeof command,
             ST_TEST_TIMEOUT " -k 2 " SERVE_SECONDS " %s "
             "-serve %s -workers 4 \"$(cat %s)\" 2>&1", st2026, image, BATCH);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status < 0) {
        ++st_test_failures;
        printf("  FAIL KERNA-2: could not run the server\n");
    } else {
        expect(out, "contentsOfEntireFile ==> 23",
               "KERNA-2 the probe class has its 23 methods");
        expect(out, "==> (true 0 0 true 32 true )",
               "KERNA-2 compactAllInstances under lookups on three workers");
        expect(out, "==> ('3' 5 8 32 )",
               "KERNA-2 HashedCollection compactAll, and new: after it");
    }
    snprintf(changes, sizeof changes, "%s.changes", image);
    unlink(changes);
    unlink(image);
    unlink(setup);
    unlink(race);
    unlink(all);
}

int
main(void)
{
    static char out[65536];
    char        command[2048];
    int         status;

    ST_TEST_BEGIN("serve-faults");

    /*
     *  What runs that did not reach the end left, taken first; and this
     *  run's taken however it ends (Bugs10 TESTS-1; see
     *  fixtures_remove_on_signal).
     */
    {
        int swept = st_test_sweep_dead_runs();

        if (swept)
            printf("  took away %d entr%s left by runs that are not"
                   " running\n", swept, swept == 1 ? "y" : "ies");
    }
    signal(SIGINT, fixtures_remove_on_signal);
    signal(SIGTERM, fixtures_remove_on_signal);
    signal(SIGHUP, fixtures_remove_on_signal);

    st2026 = find_binary();
    if (!st2026) {
        /*  Under make the binary is a prerequisite, so its absence fails.  */
        if (getenv("ST2026_BIN")) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL no st2026 binary at %s\n", st_test_binary());
        } else
            printf("skipped: no st2026 binary to drive\n");
        return ST_TEST_END();
    }
    if (write_file(STARTUP, startup_text) != 0) {
        /*  A failure, not a skip: "ok: 0 checks" passed for nothing.  */
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot write %s\n", STARTUP);
        return ST_TEST_END();
    }
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-startup \"$(cat %s)\" -o %s 2>&1", st2026, STARTUP, IMAGE);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL cannot build the probe image (exit %d):\n%s\n",
               status, out);
        return ST_TEST_END();
    }

    /*  B5: the wrong number of arguments through perform:.  */
    check_survives("3 perform: #+\n3 + 4\n",
                   "ERR Error: perform: + with 0 arguments; it takes 1",
                   "B5 perform: #+");
    check_survives("3 perform: #at:put: with: 1\n3 + 4\n",
                   "ERR Error: perform: at:put: with 1 arguments; it takes 2",
                   "B5 perform:with:");

    /*
     *  B1: an Array that does not fit the frame, twelve and eighteen,
     *  overflowed it and the pool went down.  The pool survives; and since
     *  Bugs08 INTERP-14 a selector nil does not understand is delivered
     *  as doesNotUnderstand: however many arguments it has.
     */
    check_survives("nil perform: #a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12: "
                   "withArguments: (Array new: 12)\n3 + 4\n",
                   "ERR MessageNotUnderstood: Message not understood: "
                   "a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12: ", "B1 twelve");
    check_survives("nil perform: #a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:"
                   "a13:a14:a15:a16:a17:a18: withArguments: (Array new: 18)"
                   "\n3 + 4\n",
                   "ERR MessageNotUnderstood: Message not understood: "
                   "a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:a13:a14:a15:a16:"
                   "a17:a18: ", "B1 eighteen");

    /*  B6: a superclass cycle, refused; and one made by force, bounded.  */
    check_survives("Object subclass: #CA instanceVariableNames: '' "
                   "classVariableNames: '' poolDictionaries: '' "
                   "category: 'x'. Object subclass: #CB "
                   "instanceVariableNames: '' classVariableNames: '' "
                   "poolDictionaries: '' category: 'x'. CA superclass: CB. "
                   "CB superclass: CA. CA new zork\n"
                   "[:ca :cb | ca instVarAt: 1 put: cb. cb instVarAt: 1 "
                   "put: ca. ca new zork] value: (Smalltalk at: #CA) "
                   "value: (Smalltalk at: #CB)\n3 + 4\n",
                   "ERR MessageNotUnderstood: Message not understood: zork",
                   "B6 cycle");

    /*  B7: no doesNotUnderstand: anywhere above the receiver.  */
    check_survives("Behavior new new printString\n3 + 4\n",
                   "ERR MessageNotUnderstood: Message not understood: "
                   "printString", "B7 Behavior new new");
    check_survives("Object removeSelector: #doesNotUnderstand:. 3 zork\n"
                   "3 + 4\n",
                   "ERR MessageNotUnderstood: Message not understood: zork",
                   "B7 without Object>>doesNotUnderstand:");

    /*
     *  B7 with nothing left to send at all: neither doesNotUnderstand:
     *  nor cannotInterpret: anywhere in the image.  The interpreter then
     *  ends the PROCESS, and the check is that it is only the process: a
     *  heartbeat forked beside the faulting one keeps printing, the main
     *  line finishes, and the next expression answers.  The report names
     *  the fault and says the process is ended.
     */
    check_survives("[[true] whileTrue: [(Delay forMilliseconds: 50) wait."
                   " 'hb' displayNl]] fork."
                   " Object removeSelector: #doesNotUnderstand:."
                   " Object removeSelector: #cannotInterpret:."
                   " [3 zork] fork. (Delay forMilliseconds: 400) wait."
                   " 'main done'\n3 + 4\n",
                   "nothing in the image understands doesNotUnderstand: or "
                   "cannotInterpret: either; the process is ended",
                   "B7 no handler anywhere");
    {
        static char out[65536];

        serve("[[true] whileTrue: [(Delay forMilliseconds: 50) wait."
              " 'hb' displayNl]] fork."
              " Object removeSelector: #doesNotUnderstand:."
              " Object removeSelector: #cannotInterpret:."
              " [3 zork] fork. (Delay forMilliseconds: 400) wait."
              " 'main done'\n", 2, out, sizeof out);
        expect(out, "==> 'main done'", "B7 no handler: the main line");
        expect(out, "hb\nhb\n", "B7 no handler: the heartbeat");
    }

    /*  B11: rewritten bytecodes, and a context with a rewritten ip.  */
    check_survives("Object subclass: #CM instanceVariableNames: '' "
                   "classVariableNames: '' poolDictionaries: '' "
                   "category: 'x'. CM compile: 'foo ^3'. [:m | m initialPC "
                   "to: m size do: [:i | m at: i put: 255]] value: "
                   "(CM compiledMethodAt: #foo). CM new foo\n3 + 4\n",
                   "ERR CorruptMethod:", "B11 literal index");
    check_survives("thisContext sender sender instVarAt: 2 put: -1. 3\n"
                   "3 + 4\n",
                   "ERR CorruptMethod:", "B11 instruction pointer");

    /*  B15: the loop that used to reach the depth ceiling answers.  */
    check_survives("1 to: 200000 do: [:i | 1 + 1.0]\n3 + 4\n",
                   "1 to: 200000 do: [:i | 1 + 1.0] ==> 1", "B15");

    /*
     *  B19: eight workers printing 300 lines each, and every line whole.
     *  The program is the audit's, run from a file through Compiler
     *  evaluate:.
     */
    if (write_file(RACE,
            "| done |\n"
            "done := Semaphore new.\n"
            "1 to: 8 do: [:i | Processor forkParallel: [300 timesRepeat: "
            "[('LINE', i printString, ' ', (String new: 60 withAll: "
            "(Character value: 64 + i))) displayNl]. done signal]].\n"
            "8 timesRepeat: [done wait].\n"
            "^'finished'\n") == 0) {
        static char big[262144];
        char        batch[512];
        unsigned    whole = 0;
        const char *scan;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", RACE);
        status = serve(batch, 8, big, sizeof big);
        for (scan = big; (scan = strstr(scan, "LINE")) != NULL; ++scan) {
            unsigned    k;

            if (scan[4] < '1' || scan[4] > '8' || scan[5] != ' ')
                continue;
            for (k = 0; k < 60; ++k)
                if (scan[6 + k] != 'A' + (scan[4] - '1'))
                    break;
            if (k == 60 && scan[66] == '\n')
                ++whole;
        }
        ++st_test_checks;
        if (status < 0 || whole != 2400) {
            ++st_test_failures;
            printf("  FAIL B19: %u of 2400 lines came out whole "
                   "(exit %d)\n", whole, status);
        }
    }

    /*
     *  Bugs4 MEM-1: a fork-and-terminate storm on thirty-two workers.
     *
     *  Ordinary concurrent code -- fork a process, stop it, do it again --
     *  stopped the whole image in about four runs in five.  A process was
     *  taken from the MIDDLE of a ready list, which is the path used only
     *  while some other worker is detaching, and take_first_runnable
     *  unlinked it before it said whose hands it was in; the detacher
     *  looking in that gap answered "it was nowhere", Process>>terminate
     *  wrote nil over the suspendedContext of a process a third worker had
     *  already nominated, and that worker's switch was handed a nil to run.
     *
     *  Neither worker count either side of thirty-two shows it: one and
     *  eight never enter the middle path often enough, and fork with no
     *  terminate never names anything, so the walk is never taken.  Run
     *  three times, because eighty percent per run is not a gate.
     */
    {
        const char *storm =
            "| done | done := Semaphore new. "
            "1 to: 32 do: [:i | [1 to: 8000 do: [:j | | p | "
            "p := [[true] whileTrue: [Processor yield]] newProcess. "
            "p resume. p terminate]. done signal] fork]. "
            "1 to: 32 do: [:i | done wait]. 'storm ok'\n3 + 4\n";
        int         attempt;

        for (attempt = 0; attempt < 3; ++attempt) {
            status = serve(storm, 32, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL MEM-1: could not run the server\n");
                break;
            }
            expect(out, "'storm ok'", "MEM-1 fork/terminate storm");
            expect(out, "3 + 4 ==> 7", "MEM-1 the pool survived");
            expect_absent(out, "is not a context",
                          "MEM-1 nothing ran a nil context");
            expect_absent(out, "suspended context is not a context",
                          "MEM-1 nothing was dropped");
        }
    }

    /*
     *  Bugs5 OM-1: eight workers storing into one shared slot.
     *
     *  OM_store_pointer read the old value, stored the new one and released
     *  the old one as three steps.  Two workers that read the same old
     *  value both released it, so each of the four strings stored round
     *  robin into one Array slot lost a count whenever the race was won,
     *  reached zero while `keep' still held it, and was freed; the churn
     *  after the loop then handed its table entry to something else.  Two
     *  runs in three printed a context where a string had been.  The check
     *  is that all four are still twenty-character strings.  Three runs,
     *  as for MEM-1, because two in three per run is not a gate.
     */
    if (write_file(SHARED,
            "| keep slot done bad |\n"
            "keep := (1 to: 4) collect: [:i | String new: 20 withAll: "
            "(Character value: 96 + i)].\n"
            "slot := Array new: 1. done := Semaphore new.\n"
            "1 to: 8 do: [:w | Processor forkParallel: [1 to: 300000 do: "
            "[:i | slot at: 1 put: (keep at: i \\\\ 4 + 1)]. done signal]].\n"
            "8 timesRepeat: [done wait].\n"
            "1 to: 20000 do: [:i | Array with: i with: i printString].\n"
            "bad := keep reject: [:s | s isString and: [s size = 20]].\n"
            "^bad isEmpty ifTrue: ['shared slot ok'] ifFalse: "
            "[bad printString]\n") == 0) {
        char        batch[512];
        int         attempt;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", SHARED);
        for (attempt = 0; attempt < 3; ++attempt) {
            status = serve(batch, 8, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL OM-1: could not run the server\n");
                break;
            }
            expect(out, "==> 'shared slot ok'", "OM-1 shared slot");
            expect(out, "3 + 4 ==> 7", "OM-1 the pool survived");
        }
    }

    /*
     *  Bugs5 OM-3: eight workers forwarding at once.
     *
     *  OM_forward_identity handed its pair to the safepoint through two
     *  statics, so concurrent becomeForward:s overwrote each other's -- one
     *  safepoint did another's forward, or one worker's `from' with
     *  another's `to', and the clear afterwards turned the loser into a
     *  sweep that found nothing.  Both answered success.  The audit's probe
     *  lost 127 of 240 forwards; the check is that the holder of every `a'
     *  now holds its own `b'.
     */
    if (write_file(FORWARD,
            "| lost done mtx |\n"
            "lost := 0. done := Semaphore new. "
            "mtx := Semaphore forMutualExclusion.\n"
            "1 to: 8 do: [:k | Processor forkParallel: [1 to: 30 do: "
            "[:i | | a b holder |\n"
            "  a := Array with: k with: i. b := Array with: #to with: k "
            "with: i.\n"
            "  holder := Array with: a. a becomeForward: b.\n"
            "  (holder at: 1) == b ifFalse: [mtx critical: "
            "[lost := lost + 1]]].\n"
            "  done signal]].\n"
            "8 timesRepeat: [done wait].\n"
            "^'lost forwards: ', lost printString\n") == 0) {
        char        batch[512];

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", FORWARD);
        status = serve(batch, 8, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-3: could not run the server\n");
        } else {
            expect(out, "==> 'lost forwards: 0'", "OM-3 concurrent forwards");
            expect(out, "3 + 4 ==> 7", "OM-3 the pool survived");
        }
    }

    /*
     *  Bugs5 OM-5: terminate at the wrong instant leaves a Mutex locked.
     *
     *  critical: was `self acquire. ^aBlock ensure: [self release]', so a
     *  process terminated after its wait returned but before ensure: was
     *  entered kept the lock with nothing to give it back; and terminate
     *  skipped an unwind block already running, because runUnwindBlock
     *  disarms the frame first.  Forty processes looping on one Mutex,
     *  one terminated every 5 ms, then one more critical: that must run
     *  -- the old code locked it two runs in three on eight workers and
     *  every run on one.  The loops yield because one worker does not
     *  time-slice equal priorities, and a loop that never blocks would
     *  starve the process doing the terminating.  The second line is the
     *  unwind block: terminated while waiting inside it, the process must
     *  still finish it when the gate opens, and the outer ensure: after.
     *  It waits until the process is in the block: a yield does not get it
     *  there on eight workers, and terminated before it, the block runs on
     *  the terminator -- which then waits on the gate it was to open.
     */
    if (write_file(TERMLOCK,
            "| lock procs x |\n"
            "lock := Mutex new. x := 0.\n"
            "procs := (1 to: 40) collect: [:i | [[true] whileTrue: "
            "[lock critical: [x := x + 1]. Processor yield]] fork].\n"
            "1 to: 40 do: [:i | (Delay forMilliseconds: 5) wait. "
            "(procs at: i) terminate].\n"
            "[lock critical: [x := -1]] fork.\n"
            "(Delay forMilliseconds: 1000) wait.\n"
            "^x = -1 ifTrue: ['terminate lock ok'] ifFalse: "
            "['LOCKED ', lock printString]\n") == 0) {
        char        batch[1024];
        unsigned    workers[] = { 8, 1 };
        int         run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n"
                 "| gate log p | gate := Semaphore new. "
                 "log := OrderedCollection new. "
                 "p := [[[log add: 1] ensure: [log add: 2. gate wait. "
                 "log add: 3]] ensure: [log add: 4]. log add: 5] fork. "
                 "[log size < 2] whileTrue: [Processor yield]. "
                 "(Delay forMilliseconds: 20) wait. "
                 "p terminate. gate signal. "
                 "(Delay forMilliseconds: 100) wait. log asArray\n", TERMLOCK);
        for (run_index = 0; run_index < 4; ++run_index) {
            status = serve(batch, workers[run_index & 1], out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL OM-5: could not run the server\n");
                break;
            }
            expect(out, "==> 'terminate lock ok'", "OM-5 terminate in critical:");
            expect(out, "==> (1 2 3 4 )", "OM-5 terminate in an unwind block");
        }
    }

    /*
     *  signalException: and a handler that resumes.
     *
     *  The frame it spliced in came from newProcess, which wraps the block
     *  in one that ends the process, so resuming the exception ended the
     *  process: `done' stayed nil.  And a return into a context stopped
     *  between two bytecodes pushes one value too many, so a resumption
     *  in the middle of `s + (1 + 2)' would have added the wrong thing.
     *  The sum is exact only if every interruption left the loop as it
     *  found it, and it is the check; the count only has to show that a
     *  handler resumed.  Not every signal reaches it: one sent while the
     *  handler is still running from the last finds it disabled, as a
     *  running handler is, and takes Warning's default action -- under
     *  ThreadSanitizer three of twenty did.
     */
    if (write_file(RESUMED,
            "| p done count i |\n"
            "count := 0. done := nil.\n"
            "p := [[| s | s := 0. [(s := s + (1 + 2)) < 300000] whileTrue: "
            "[Processor yield]. done := s]\n"
            "  on: Warning do: [:e | count := count + 1. e resume: 99]] "
            "fork.\n"
            "i := 0.\n"
            "[i < 20 and: [done isNil]] whileTrue: [(Delay forMilliseconds: "
            "2) wait. p signalException: Warning new. i := i + 1].\n"
            "[done isNil and: [p suspendedContext notNil]] whileTrue: "
            "[(Delay forMilliseconds: 10) wait].\n"
            "^(done = 300000 and: [count > 0]) "
            "ifTrue: ['resumed ok'] ifFalse: [{done. count. i}]\n") == 0) {
        char        batch[512];
        unsigned    workers[] = { 8, 1 };
        int         run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", RESUMED);
        for (run_index = 0; run_index < 2; ++run_index) {
            status = serve(batch, workers[run_index], out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL resumed signal: could not run the server\n");
                break;
            }
            expect(out, "==> 'resumed ok'", "signalException: resumed");
        }
    }

    /*
     *  Bugs5 OM-6: terminating a waiter released its Monitor twice.
     *
     *  waitForChange gives the mutex up and waits; terminated there, the
     *  ensure: of the critical: around it released the mutex again, and
     *  from then on the monitor admitted two processes, then more.  Ten of
     *  twenty consumers blocked in SharedQueue>>next are terminated; the
     *  other ten must each get one of ten items, and afterwards the
     *  queue's own monitor must admit one process at a time.  The old
     *  code let sixty in at once.
     */
    if (write_file(MONITOR,
            "| q procs got inside most m mtx |\n"
            "q := SharedQueue new. got := 0. inside := 0. most := 0. "
            "mtx := Semaphore forMutualExclusion.\n"
            "procs := (1 to: 20) collect: [:i | [q next. mtx critical: "
            "[got := got + 1]] fork].\n"
            "(Delay forMilliseconds: 50) wait.\n"
            "1 to: 20 by: 2 do: [:i | (procs at: i) terminate].\n"
            "1 to: 10 do: [:i | q nextPut: i].\n"
            "(Delay forMilliseconds: 300) wait.\n"
            "m := q instVarAt: 1.\n"
            "(1 to: 8) do: [:k | [1 to: 2000 do: [:j | m critical: "
            "[inside := inside + 1. most := most max: inside. "
            "inside := inside - 1]]] fork].\n"
            "(Delay forMilliseconds: 300) wait.\n"
            "^(got = 10 and: [q size = 0 and: [most = 1]]) "
            "ifTrue: ['monitor ok'] ifFalse: [{got. q size. most}]\n") == 0) {
        char        batch[512];
        unsigned    workers[] = { 8, 1 };
        int         run_index;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", MONITOR);
        for (run_index = 0; run_index < 2; ++run_index) {
            status = serve(batch, workers[run_index], out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL OM-6: could not run the server\n");
                break;
            }
            expect(out, "==> 'monitor ok'", "OM-6 terminated waiter");
        }
    }

    /*
     *  Bugs5 OM-4: a word object's length is in words.  shallowCopy (148),
     *  the first-n copy (168) and class migration all asked
     *  OM_fetch_byte_length of one, got the word count, and copied that
     *  many BYTES -- into a byte object, for the two primitives, which
     *  basicAt:put: then wrote past the end of: two thousand copies of a
     *  thousand-word object, each written in full, ended in `malloc():
     *  corrupted top size'.  Each copy must come back whole, and the
     *  loop must leave a heap that still answers the next line.
     *
     *  The migration half asked the word class's superclass to grow a
     *  named instance variable.  Bugs10 KERNB-10 refuses that, as it
     *  refuses a word class that names one when defined -- a word object
     *  has no room for a named field, and the migration this checked
     *  made one anyway -- so the probe now expects the refusal, and the
     *  objects whole after it: `words whole refused'.
     */
    if (write_file(WORDS,
            "| base cls w c k ok r |\n"
            "base := Object subclass: #Bugs5WordBase instanceVariableNames: "
            "'' classVariableNames: '' poolDictionaries: '' "
            "category: 'Bugs5'.\n"
            "cls := base variableWordSubclass: #Bugs5Words "
            "instanceVariableNames: '' classVariableNames: '' "
            "poolDictionaries: '' category: 'Bugs5'.\n"
            "cls compile: 'keep: n <primitive: 168> ^nil' "
            "classified: 'probe'.\n"
            "w := cls new: 1000.\n"
            "1 to: 1000 do: [:i | w basicAt: i put: i].\n"
            "ok := [:x :n | x basicSize = n and: [(1 to: n) inject: true "
            "into: [:a :i | a and: [(x basicAt: i) = i]]]].\n"
            "c := w shallowCopy. k := w keep: 700.\n"
            "1 to: 2000 do: [:j | | d | d := w shallowCopy. "
            "1 to: 1000 do: [:i | d basicAt: i put: 16r4141]].\n"
            "r := [base addInstVarName: 'zz'. 'migrated'] "
            "on: Error do: [:e | e return: 'refused'].\n"
            "^((ok value: c value: 1000) and: [(ok value: k value: 700) "
            "and: [ok value: w value: 1000]]) "
            "ifTrue: ['words whole ', r] ifFalse: ['halved']\n") == 0) {
        char        batch[512];

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n3 + 4\n", WORDS);
        status = serve(batch, 2, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-4: could not run the server\n");
        } else {
            expect(out, "==> 'words whole refused'", "OM-4 word object copies");
            expect(out, "3 + 4 ==> 7", "OM-4 the heap survived");
        }
    }

    /*
     *  Bugs5 KERN-2: a critical: inside a handler that leaves by return:
     *  released nothing -- the handler's ensure: blocks never ran -- so
     *  the next critical: waited for ever.  The 1983 Semaphore>>critical:
     *  had no ensure: at all and is checked beside Mutex.
     */
    {
        static const char batch[] =
            "| m flag | flag := false. m := Mutex new. [Error signal: 'a'] "
            "on: Error do: [:e | m critical: [e return: 1]]. [m critical: "
            "[flag := true]] fork. (Delay forMilliseconds: 300) wait. "
            "flag ifTrue: ['mutex released'] ifFalse: ['mutex held']\n"
            "| m flag | flag := false. m := Semaphore forMutualExclusion. "
            "[Error signal: 'a'] on: Error do: [:e | m critical: "
            "[e return: 1]]. [m critical: [flag := true]] fork. "
            "(Delay forMilliseconds: 300) wait. (flag and: "
            "[(m instVarAt: 3) = 1]) ifTrue: ['semaphore released'] "
            "ifFalse: ['semaphore held']\n";

        status = serve(batch, 4, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL KERN-2: could not run the server\n");
        } else {
            expect(out, "==> 'mutex released'", "KERN-2 Mutex in a handler");
            expect(out, "==> 'semaphore released'",
                   "KERN-2 Semaphore in a handler");
        }
    }

    /*
     *  Bugs5 OM-8: an image survives a second out-of-memory.
     *
     *  The first releases the 64K reserve and the table grows into it;
     *  re-armed, the ceiling dropped back but the allocator tested only
     *  the table's size, so the next runaway ate the reserve before anyone
     *  noticed and releasing it then gave nothing to signal with.  Two
     *  runaways in one image, each caught, the second with the reserve
     *  re-armed.  Four million objects, the table's starting size; the
     *  smaller ceilings that used to stop before a first OutOfMemory are
     *  checked in bugs5_low_om.  About a minute, so not under a sanitizer.
     */
#if !(defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__) \
   || (defined(__has_feature) && (__has_feature(thread_sanitizer) \
                               || __has_feature(address_sanitizer))))
    if (write_file(BATCH,
            "| a r1 r2 | r1 := [a := OrderedCollection new. [a add: (Array "
            "new: 1)] repeat] on: OutOfMemory do: [:e | e return: a size]. "
            "a := nil. Smalltalk garbageCollect. r2 := [a := OrderedCollection "
            "new. [a add: (Array new: 1)] repeat] on: OutOfMemory do: [:e | e "
            "return: a size]. a := nil. (r1 > 100000 and: [r2 > 100000]) "
            "ifTrue: ['survived twice'] ifFalse: [{r1. r2}]\n") == 0) {
        snprintf(command, sizeof command,
                 "ST_MAX_OBJECTS=4194304 " ST_TEST_TIMEOUT " -k 2 180 %s "
                 "-serve %s -workers 4 \"$(cat %s)\" 2>&1", st2026, IMAGE, BATCH);
        status = run(command, out, sizeof out);
        ++st_test_checks;
        if (status < 0) {
            ++st_test_failures;
            printf("  FAIL OM-8: could not run the server\n");
        } else {
            expect(out, "==> 'survived twice'", "OM-8 second out-of-memory");
        }
    }
#endif

    /*
     *  Bugs5 FILES-2: eight workers compiling at once each get their own
     *  source back.  Every compile moves the one changes-file stream to its
     *  end, writes, and makes it read-only; every sourceCodeAt: moves it
     *  somewhere else and reads.  Unlocked, a run of eight times a hundred
     *  compiles garbled three hundred sources and raised `no writing
     *  allowed'.  LibraryLocks class>>holdingSources: now serializes them.
     */
    if (write_file(SOURCES,
            "| done bad errs n mtx classes |\n"
            "done := Semaphore new. bad := 0. errs := 0. n := 8. "
            "mtx := Semaphore forMutualExclusion.\n"
            "classes := (1 to: n) collect: [:k | Object subclass: ('ZZPar', "
            "k printString) asSymbol instanceVariableNames: '' "
            "classVariableNames: '' poolDictionaries: '' category: 'ZZPar'].\n"
            "1 to: n do: [:k | | cls | cls := classes at: k.\n"
            "  Processor forkParallel: [1 to: 100 do: [:i | | src sel |\n"
            "    sel := ('m', i printString) asSymbol.\n"
            "    src := 'm', i printString, ' ^', (k * 1000 + i) printString.\n"
            "    [cls compile: src classified: 'x'.\n"
            "     (cls sourceCodeAt: sel) = src ifFalse: [mtx critical: "
            "[bad := bad + 1]]]\n"
            "      on: Error do: [:e | mtx critical: [errs := errs + 1]]].\n"
            "    done signal]].\n"
            "n timesRepeat: [done wait].\n"
            "^'bad=', bad printString, ' errs=', errs printString\n") == 0) {
        char        batch[512];
        int         attempt;

        snprintf(batch, sizeof batch,
                 "Compiler evaluate: (FileStream oldFileNamed: '%s') "
                 "contentsOfEntireFile\n", SOURCES);
        for (attempt = 0; attempt < 2; ++attempt) {
            status = serve(batch, 8, out, sizeof out);
            ++st_test_checks;
            if (status < 0) {
                ++st_test_failures;
                printf("  FAIL FILES-2: could not run the server\n");
                break;
            }
            expect(out, "==> 'bad=0 errs=0'", "FILES-2 parallel compiles");
        }
    }

    /*  B58: a startup that does not compile writes no image, exit 1.  */
    unlink(BADIMAGE);
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-startup '3 +' -o %s 2>&1", st2026, BADIMAGE);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status == 0 || access(BADIMAGE, F_OK) == 0) {
        ++st_test_failures;
        printf("  FAIL B58 -startup that does not compile: exit %d, "
               "image %s\n", status,
               access(BADIMAGE, F_OK) == 0 ? "written" : "not written");
        unlink(BADIMAGE);
    }
    expect(out, "cannot compile the startup", "B58 bad startup");

    /*  B58: -eval exits 1 after an unhandled error, 0 after a handled one.  */
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-eval '3 zork' 2>&1", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 1) {
        ++st_test_failures;
        printf("  FAIL B58 -eval '3 zork' exited %d, want 1\n", status);
    }
    expect(out, "went unhandled", "B58 -eval unhandled");
    snprintf(command, sizeof command,
             "%s -bootstrap -profile profiles/st2026.profile "
             "-eval '[3 zork] on: Error do: [:e | 5]' 2>&1", st2026);
    status = run(command, out, sizeof out);
    ++st_test_checks;
    if (status != 0) {
        ++st_test_failures;
        printf("  FAIL B58 -eval with a handled error exited %d, want 0\n",
               status);
    }
    expect(out, "\n5\n", "B58 -eval handled");

    bugs5_low_om();
    bugs5_low_sched();
    bugs5_low_kern();
    bugs5_low_comp();
    bugs5_low_net();
    bugs5_low_files();
    bugs5_low_docs();
    bugs6_critical();
    bugs6_high_om();
    bugs6_high_sched();
    bugs6_high_comp();
    bugs6_high_netgui();
    bugs6_high_files();
    bugs6_high_kern();
    bugs6_medium_om();
    bugs6_medium_kern();
    bugs6_medium_files();
    bugs6_medium_eval();
    bugs6_low_vm();
    bugs6_low_chron();
    bugs6_low_kernb();
    bugs7_vm();
    bugs7_lib();
    bugs7_sched();
    bugs7b_sched();
    bugs7b_vm();
    bugs7c_gui();
    bugs7c_net();
    bugs7c_sched();
    bugs7c_vm();
    bugs7c_om();
    bugs7e_vm();
    bugs7e_net();
    bugs7e_files();
    bugs7e_sched();
    bugs7e_kern();
    bugs7f_kernb();
    bugs7f_comp();
    bugs7f_files();
    bugs7f_sched();
    bugs7f_om();
    bugs7f_kern();
    bugs8_fixes4();
    bugs8_net1();
    bugs8_sched_snapshots();
    bugs8_sched10();
    bugs8_sched14();
    bugs8_om13();
    bugs8_om1();
    bugs8_om16();
    bugs9_om2();
    bugs10_kernb5();
    bugs10_net12();
    bugs10_kernb4();
    bugs10_kernb11();
    bugs10_kernb12();
    bugs10_net13();
    bugs10_files8();
    bugs10_files10();
    bugs10_files11();
    bugs10_kernb12_cvar();
    bugs10_kerna19();
    bugs10_om3();
    bugs10_om5();
    bugs10_om6();
    bugs10_om7();
    bugs10_sched1();
    bugs10_sched2();
    bugs10_files2();
    bugs10_files4();
    bugs10_files9();
    bugs10_sched5();
    bugs10_sched7();
    bugs11_sched1();
    bugs11_files1();
    bugs11_net3();
    bugs10_sched11();
    bugs10_interp6();
    bugs10_sched10();
    bugs10_files2_sockets();
    bugs10_interp4();
    bugs10_tests1();
    bugs10_tests2();
    bugs10_om1();
    bugs10_symbols_lock();
    bugs10_side6();
    bugs10_side4();
    bugs10_side5();
    bugs10_side10();
    bugs10_side11();
    bugs10_side11_refusal();
    bugs10_side8_pool();
    bugs10_side8_serve();
    bugs10_side12();
    bugs10_side38();
    bugs10_side16();
    bugs10_side17();
    bugs10_side13();
    bugs10_side40();
    bugs10_side47();
    bugs10_side15();
    bugs10_side57();
    bugs10_side30();
    bugs10_side31();
    bugs10_side27();
    bugs10_side20();
    bugs10_side22();
    bugs10_side74();
    bugs10_side107();
    bugs10_side109();
    bugs10_side111();
    bugs10_side115();
    bugs10_side120();
    bugs9_kernb2();
    bugs9_docs2();
    bugs8_sched9();
    bugs8_interp7();
    bugs8l_comp24();
    bugs11_comp6();
    bugs11_om1();
    bugs11_om2();
    bugs11_om3_rope();
    bugs11_sched2();
    bugs11_files4();
    bugs11_interp6();
    bugs11_files2();
    bugs11_comp7();
    bugs11_kerna2();

    unlink(IMAGE);
    unlink(BATCH);
    unlink(STARTUP);
    unlink(RACE);
    unlink(SHARED);
    bugs11_side2();                     /*  last: it fills the fixture table  */
    fixtures_remove();
    fixtures_left();
    return ST_TEST_END();
}

#else   /*  not ST_OM_MT  */

int
main(void)
{
    printf("skipped: the bootstrap targets the 64-bit object memory\n");
    return 0;
}

#endif
