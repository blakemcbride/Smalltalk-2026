/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Minimal test scaffolding.  No framework, no dependencies: a check macro,
 *  a failure counter, and an exit status.  Same shape as the ViewFS unit
 *  tests.
 *
 *  Usage:
 *
 *      #include "st_test.h"
 *
 *      int main(void)
 *      {
 *          ST_TEST_BEGIN("port layer");
 *          CHECK(1 + 1 == 2);
 *          CHECK_EQ_INT(ST_cpu_count() >= 1, 1);
 *          return ST_TEST_END();
 *      }
 */

#ifndef ST_TEST_H
#define ST_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

/*
 *  A suite that applies to only one object memory compiles to a skip stub
 *  under the other, leaving these unused.
 */
#if defined(__GNUC__) || defined(__clang__)
#define ST_TEST_UNUSED      __attribute__((unused))
#else
#define ST_TEST_UNUSED
#endif

static int      st_test_checks    ST_TEST_UNUSED;
static int      st_test_failures  ST_TEST_UNUSED;

/*
 *  snprintf that says when it cuts (Bugs10 SIDE-23).
 *
 *  The suites build the text they test in fixed buffers -- a doIt, a
 *  command line with an -eval in it, a batch for a server, a path -- and
 *  snprintf cuts what does not fit without a word.  A cut check is not a
 *  check that fails: test_image's evaluate() copied every doIt into 2048
 *  bytes, and a doIt cut at a statement's end compiles and runs as the
 *  fragment before the cut, so a check could pass while testing less than
 *  it says, and nothing anywhere would ever say so.  Every snprintf in a
 *  file that includes this one comes here, and a cut is a failure that
 *  names the line and the size it needed, so a buffer that has become too
 *  small is a red run rather than a quieter test.  Measuring with a size of
 *  0 is not a cut.  A caller that cuts on purpose writes `(snprintf)(...)',
 *  which the macro does not reach.  The format is still checked: the
 *  wrapper carries printf's format attribute.
 */
#include <stdarg.h>

#if defined(__GNUC__) || defined(__clang__)
#define ST_TEST_PRINTF_LIKE(f, a)   __attribute__((format(printf, f, a)))
#else
#define ST_TEST_PRINTF_LIKE(f, a)
#endif

ST_TEST_UNUSED ST_TEST_PRINTF_LIKE(5, 6) static int
st_test_snprintf_(const char *file, int line, char *buf, size_t size,
                  const char *format, ...)
{
    va_list ap;
    int     n;

    va_start(ap, format);
    n = vsnprintf(buf, size, format, ap);
    va_end(ap);
    if (size > 0 && (n < 0 || (size_t) n >= size)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL %s:%d: snprintf needed %d bytes and its buffer has"
               " %lu, so the text it made was cut; make the buffer larger"
               " (Bugs10 SIDE-23)\n",
               file, line, n + 1, (unsigned long) size);
    }
    return n;
}

#define snprintf(...)   st_test_snprintf_(__FILE__, __LINE__, __VA_ARGS__)

/*
 *  strdup is POSIX rather than C, and MSVC spells it with an underscore
 *  while warning about the plain name.  Tests use this instead.
 */
ST_TEST_UNUSED static char *
st_test_strdup(const char *s)
{
    size_t  n = strlen(s) + 1;
    char   *copy = (char *) malloc(n);

    if (copy)
        memcpy(copy, s, n);
    return copy;
}

/*
 *  The st2026 binary and the scratch directory of THIS build, for a test
 *  that runs the binary or writes fixtures.  The Makefile exports both to
 *  every unit test; run by hand, the default build's are assumed.
 *
 *  Tests named build/mt/st2026 and ./st2026 themselves, so a TSAN or ASAN
 *  run tested the uninstrumented binary, a HEADLESS tree skipped and said
 *  ok, and after `make OM=bb' test_image ran a Blue Book ./st2026 (Bugs5
 *  DOCS-4).
 */
ST_TEST_UNUSED static const char *
st_test_binary(void)
{
    const char *bin = getenv("ST2026_BIN");

    return (bin && *bin) ? bin : "build/mt/st2026";
}

ST_TEST_UNUSED static const char *
st_test_dir(void)
{
    const char *dir = getenv("ST_TEST_DIR");

    return (dir && *dir) ? dir : "build/mt/tests";
}

/*
 *  This process's id, for naming a fixture no other run will choose.
 */
#ifdef _WIN32
#include <process.h>
#define st_test_getpid_()   _getpid()
#else
#include <unistd.h>
#define st_test_getpid_()   getpid()
#endif

ST_TEST_UNUSED static long
st_test_pid(void)
{
    return (long) st_test_getpid_();
}

/*
 *  A scratch file of this RUN: "<st_test_dir>/<pid>-<name>".
 *
 *  Fixtures had fixed names -- build/test-round-trip.image, /tmp/st2026-
 *  prim-<name>, the serve-faults batch file -- so two runs from one tree at
 *  once wrote each other's files: one test's image was another's half-
 *  written one, and the batch a server read was the other run's batch
 *  (Bugs5 DOCS-6).  The /tmp ones were also opened for writing at a name
 *  anyone on the machine could have put a symbolic link at first.  The pid
 *  separates runs; the build's own test directory, which is not shared with
 *  other users and not with the other variants, keeps them out of /tmp.
 *  The caller removes the file, as before.  The answer lasts the run: it
 *  is kept in a table here, one entry per name, so that the address
 *  sanitizer sees it reachable rather than leaked -- a bare malloc that
 *  was never freed failed every ASAN run of the suites that use this.
 *  The table keeps its own copy of each name: test_serve_faults' table
 *  of the same shape kept the caller's pointer, and the first caller to
 *  format a name on its stack left entries whose names became whatever
 *  that stack held next (Bugs10 SIDE-46).  Every caller here passes
 *  static storage, but nothing would say so the day one did not.
 *
 *  A table that cannot hold another name fails the run and says so, as
 *  test_serve_faults' fixture() does, and the path it
 *  answers still carries the directory and the pid (Bugs11 TESTS-1).  It
 *  answered the bare name, silently, once its 64 entries were full or a
 *  malloc failed: the fixture was written into the working directory --
 *  the tree's root under `make test' -- with no pid, shared by two runs
 *  and out of the sweep's reach.  test_image was at 49 names.  The spill
 *  buffer is one, so a run that reaches it has two fixtures at one path;
 *  it has already failed, and the line says how to mend it.
 */
#ifndef ST_TEST_PATHS_MAX
#define ST_TEST_PATHS_MAX   256
#endif

ST_TEST_UNUSED static const char *
st_test_path(const char *name)
{
    static struct { char *name; char *path; } made[ST_TEST_PATHS_MAX];
    static char spill[4096];
    size_t  i;
    size_t  n = 0;
    size_t  len = strlen(name);

    for (i = 0; i < sizeof made / sizeof made[0] && made[i].name; ++i)
        if (strcmp(made[i].name, name) == 0)
            return made[i].path;
    if (i < sizeof made / sizeof made[0]) {
        n = strlen(st_test_dir()) + len + 32;
        made[i].path = (char *) malloc(n);
        made[i].name = (char *) malloc(len + 1);
    }
    if (i == sizeof made / sizeof made[0]
     || !made[i].path || !made[i].name) {
        if (i < sizeof made / sizeof made[0]) {
            free(made[i].path);
            free(made[i].name);
            made[i].path = NULL;
            made[i].name = NULL;
        }
        ++st_test_checks;
        ++st_test_failures;
        if (i == sizeof made / sizeof made[0])
            printf("  FAIL st_test_path: the table of %d names is full at "
                   "`%s'; raise ST_TEST_PATHS_MAX\n", ST_TEST_PATHS_MAX,
                   name);
        else
            printf("  FAIL st_test_path: no memory for `%s'\n", name);
        snprintf(spill, sizeof spill, "%s/%ld-%s", st_test_dir(),
                 st_test_pid(), name);
        return spill;
    }
    snprintf(made[i].path, n, "%s/%ld-%s", st_test_dir(), st_test_pid(), name);
    memcpy(made[i].name, name, len + 1);
    return made[i].path;
}

/*
 *  Take away what runs that are no longer running left in st_test_dir:
 *  every entry named `<pid>-...' whose pid is not a process, files and
 *  whole directories alike.  Answers how many entries went.
 *
 *  A run removes its own fixtures as it ends -- when it reaches the end.
 *  One ended by a signal never did, and nothing else ever came for them:
 *  a Ctrl-C, the Makefile's thirty-minute limit and the SIGKILL that
 *  follows it, a harness that stops the suite after the check it wanted.
 *  test_serve_faults left a 6 MB image, its changes and its scripts each
 *  time, and one day of a fix's iterations left 85 sets of them, 491 MB,
 *  in build/mt/tests (Bugs10 TESTS-1).  Swept at the start of the next
 *  run, which is the one moment that covers SIGKILL too.  A pid that is
 *  running -- another run from this tree, or a process that has been
 *  given a dead run's number -- keeps its entries: kill(pid, 0) answers
 *  ESRCH only for a pid nobody has.  The remover never follows a
 *  symbolic link, so nothing outside the directory can be reached
 *  through one.  Nothing on Windows, whose suites do not make these.
 */
#ifndef _WIN32
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>

ST_TEST_UNUSED static int
st_test_remove_tree_(const char *path)
{
    struct stat st;

    if (lstat(path, &st) != 0)
        return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR            *d = opendir(path);
        struct dirent  *e;

        if (d) {
            while ((e = readdir(d)) != NULL) {
                size_t  n;
                char   *child;

                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                    continue;
                n = strlen(path) + strlen(e->d_name) + 2;
                child = (char *) malloc(n);
                if (!child)
                    continue;
                snprintf(child, n, "%s/%s", path, e->d_name);
                (void) st_test_remove_tree_(child);
                free(child);
            }
            closedir(d);
        }
        return rmdir(path);
    }
    return unlink(path);
}

/*
 *  The same in any directory, for the entries named `<prefix><pid>-...':
 *  test_image's scratch directories in /tmp are `st2026-<pid>-...'
 *  (Bugs10 SIDE-44; see bugs_tmp_dir there).  /tmp is everybody's, so an
 *  entry is taken only when it is this user's.
 */
ST_TEST_UNUSED static int
st_test_sweep_dead_runs_in(const char *dir, const char *prefix)
{
    DIR            *d = opendir(dir);
    struct dirent  *e;
    size_t          plen = strlen(prefix);
    int             swept = 0;

    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        const char *p = e->d_name;
        long        pid = 0;
        size_t      n;
        char       *path;
        struct stat st;

        if (strncmp(p, prefix, plen) != 0)
            continue;
        p += plen;
        if (*p < '1' || *p > '9')
            continue;
        while (*p >= '0' && *p <= '9' && pid < 100000000L)
            pid = pid * 10 + (*p++ - '0');
        if (*p != '-' || pid <= 1 || pid == st_test_pid())
            continue;
        if (kill((pid_t) pid, 0) == 0 || errno != ESRCH)
            continue;
        n = strlen(dir) + strlen(e->d_name) + 2;
        path = (char *) malloc(n);
        if (!path)
            continue;
        snprintf(path, n, "%s/%s", dir, e->d_name);
        if (lstat(path, &st) == 0 && st.st_uid == getuid()
         && st_test_remove_tree_(path) == 0)
            ++swept;
        free(path);
    }
    closedir(d);
    return swept;
}

ST_TEST_UNUSED static int
st_test_sweep_dead_runs(void)
{
    return st_test_sweep_dead_runs_in(st_test_dir(), "");
}
#else
ST_TEST_UNUSED static int
st_test_sweep_dead_runs_in(const char *dir, const char *prefix)
{
    (void) dir;
    (void) prefix;
    return 0;
}

ST_TEST_UNUSED static int
st_test_sweep_dead_runs(void)
{
    return 0;
}
#endif

/*
 *  The portable `timeout', for a test that shells out to a command it must
 *  be able to kill.  Stock macOS has no timeout(1) (Bugs5 DOCS-8); the
 *  script uses timeout or gtimeout when there is one and a watchdog of its
 *  own when there is not.  Paste it where `timeout' went: the arguments are
 *  the same, -k included.  Relative, like every fixture path here: the
 *  suites run from the top of the tree.
 */
#define ST_TEST_TIMEOUT     "sh tools/timeout.sh"

/*
 *  ST_TEST_ONLY: run some of a suite's tests rather than all of them.
 *
 *  test_image is one binary of about 2,460 checks that runs for tens of
 *  minutes, so seeing one check fail before a fix and pass after it meant
 *  running the whole of it, or writing a harness of its own for the one
 *  check.  A suite that calls its test functions through ST_TEST_RUN runs
 *  only those whose name contains one of the comma-separated words in
 *  ST_TEST_ONLY:
 *
 *      ST_TEST_ONLY=bugs11_side13,test_bugs10_side41 build/mt/tests/test_image
 *
 *  With it unset or empty every test runs, as under `make test'.  The
 *  setup a suite does before its list still runs; a test chosen alone runs
 *  on the image that setup left, so one that passes only after another
 *  ran first fails alone, which is a fault of its own (Bugs09 TESTS-2).  A
 *  run that chose no test fails, so a mistyped name is not a quiet green
 *  run, and ST_TEST_END says how many of the suite's tests ran, so a
 *  partial run is never taken for a whole one.  A suite whose tests do
 *  not go through ST_TEST_RUN ignores the variable.
 */
static int      st_test_offered_  ST_TEST_UNUSED;
static int      st_test_chosen_   ST_TEST_UNUSED;

ST_TEST_UNUSED static const char *
st_test_only_(void)
{
    const char *only = getenv("ST_TEST_ONLY");

    return (only && *only) ? only : NULL;
}

ST_TEST_UNUSED static int
st_test_selected(const char *name)
{
    const char *only = st_test_only_();
    const char *word;
    size_t      len = strlen(name);

    ++st_test_offered_;
    if (!only) {
        ++st_test_chosen_;
        return 1;
    }
    for (word = only; *word; ) {
        const char *comma = strchr(word, ',');
        size_t      n = comma ? (size_t) (comma - word) : strlen(word);
        size_t      i;

        for (i = 0; n > 0 && i + n <= len; ++i)
            if (strncmp(name + i, word, n) == 0) {
                ++st_test_chosen_;
                return 1;
            }
        if (!comma)
            break;
        word = comma + 1;
    }
    return 0;
}

#define ST_TEST_RUN(fn)                                                 \
    do {                                                                \
        if (st_test_selected(#fn))                                      \
            fn();                                                       \
    } while (0)

ST_TEST_UNUSED static int
st_test_end_(void)
{
    const char *only = st_test_only_();

    if (only && st_test_offered_ > 0) {
        if (st_test_chosen_ == 0) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL ST_TEST_ONLY=%s chose none of this suite's %d"
                   " tests\n", only, st_test_offered_);
        }
        printf("  a partial run: ST_TEST_ONLY=%s ran %d of %d tests\n",
               only, st_test_chosen_, st_test_offered_);
    }
    printf("%s: %d checks, %d failure%s\n",
           st_test_failures ? "FAIL" : "ok",
           st_test_checks, st_test_failures,
           st_test_failures == 1 ? "" : "s");
    return st_test_failures ? 1 : 0;
}

#define ST_TEST_BEGIN(name)                                             \
    do {                                                                \
        st_test_checks   = 0;                                           \
        st_test_failures = 0;                                           \
        printf("---- %s ----\n", (name));                               \
    } while (0)

#define ST_TEST_END()   st_test_end_()

#define CHECK(cond)                                                     \
    do {                                                                \
        ++st_test_checks;                                               \
        if (!(cond)) {                                                  \
            ++st_test_failures;                                         \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                               \
    } while (0)

#define CHECK_EQ_INT(got, want)                                         \
    do {                                                                \
        long long g_ = (long long) (got);                               \
        long long w_ = (long long) (want);                              \
                                                                        \
        ++st_test_checks;                                               \
        if (g_ != w_) {                                                 \
            ++st_test_failures;                                         \
            printf("  FAIL %s:%d: %s == %s (got %lld, want %lld)\n",    \
                   __FILE__, __LINE__, #got, #want, g_, w_);            \
        }                                                               \
    } while (0)

#define CHECK_EQ_STR(got, want)                                         \
    do {                                                                \
        const char *g_ = (got);                                         \
        const char *w_ = (want);                                        \
                                                                        \
        ++st_test_checks;                                               \
        if (!g_ || !w_ || strcmp(g_, w_) != 0) {                        \
            ++st_test_failures;                                         \
            printf("  FAIL %s:%d: %s == %s (got \"%s\", want \"%s\")\n",\
                   __FILE__, __LINE__, #got, #want,                     \
                   g_ ? g_ : "(null)", w_ ? w_ : "(null)");             \
        }                                                               \
    } while (0)

#endif  /*  ST_TEST_H  */
