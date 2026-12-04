/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  What this VM does with a primitive number, and the report built on it.
 *
 *  The port's central question -- will a body of Smalltalk source run here --
 *  is unbounded when asked as a question and finite when asked as a list:
 *  source names primitives by number, the numbers are enumerable, and what
 *  is left after the ones this VM answers is the work.  "st2026 -primitives"
 *  produces that list; this checks it says true things.
 *
 *  Two of the checks below are worth more than the others.  ST_PRIM_TAG
 *  pins 198 and 199 as things that MUST keep failing: they are labels read
 *  by a walk up the sender chain, and a well-meaning future implementation
 *  of either would break ensure: and on:do: in a way no test of the
 *  exception system would obviously point at.  And ST_PRIM_ACCEPTED marks
 *  the four that succeed and do nothing -- which is not the same as
 *  implemented, because the method's Smalltalk fallback never runs.
 */

#include "st_test.h"

#include "prim.h"
#include "survey.h"
#include "compiler.h"
#include "om.h"
#include "interp.h"
#include "st_sched.h"

#include <stdio.h>
#include <string.h>

/*  ----------  The table  ----------  */

static void
test_the_four_answers(void)
{
    const char *name;

    /*  Implemented, and it can say what it is.  */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(1, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "SmallInteger") != NULL);

    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(60, &name), ST_PRIM_PRESENT);
    /*  This system's own: the database and the network, one number each.  */
    CHECK_EQ_INT(ST_primitive_status_of(129, NULL), ST_PRIM_PRESENT);
    CHECK_EQ_INT(ST_primitive_status_of(208, NULL), ST_PRIM_PRESENT);
    CHECK(name != NULL);

    /*
     *  Succeeds and does nothing.  Distinguished from implemented because
     *  the image's fallback code never runs: a method relying on the effect
     *  fails silently rather than loudly.
     */
    CHECK_EQ_INT(ST_primitive_status_of(89, NULL), ST_PRIM_ACCEPTED);
    CHECK_EQ_INT(ST_primitive_status_of(92, NULL), ST_PRIM_ACCEPTED);
    CHECK_EQ_INT(ST_primitive_status_of(94, NULL), ST_PRIM_ACCEPTED);
    CHECK_EQ_INT(ST_primitive_status_of(116, NULL), ST_PRIM_ACCEPTED);

    /*
     *  91 moves the pointer -- a menu onto its marker, a cursor onto its
     *  hot spot, a gesture's corner onto its grid -- and was checked here
     *  as accepted and inert, which the table said and the dispatch had
     *  not done for a long time, so `st2026 -primitives' listed it among
     *  the primitives that do nothing (Bugs10 SIDE-73).  Its neighbours
     *  for the pointer: 90 reads it, 215 answers where the last location
     *  words put it, 216 moves it by a difference and 217 puts it on a
     *  grid, all four implemented.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(91, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "primCursorLocPut:") != NULL);
    CHECK_EQ_INT(ST_primitive_arity(91), 1);
    CHECK_EQ_INT(ST_primitive_status_of(90, NULL), ST_PRIM_PRESENT);

    /*
     *  Must fail.  198 and 199 are marks a sender-chain walk reads --
     *  ContextPart>>findNextUnwindUpTo: and findNextHandlerContext look for
     *  exactly these numbers.  If either ever starts succeeding, ensure:
     *  and on:do: stop working and nothing here would say why.
     */
    CHECK_EQ_INT(ST_primitive_status_of(198, NULL), ST_PRIM_TAG);
    CHECK_EQ_INT(ST_primitive_status_of(199, NULL), ST_PRIM_TAG);
    /*
     *  And 196, Delay's timer-queue section (Bugs10 SIDE-11) and
     *  LibraryLocks' sections (Bugs10 SIDE-20), which put_off_frame in
     *  src/interp/interp.c reads to put off the VM's own errors there:
     *  answered, the section would no longer say so.
     */
    CHECK_EQ_INT(ST_primitive_status_of(196, NULL), ST_PRIM_TAG);

    /*  Absent, and honest about it: no name to offer.  */
    name = (const char *) "not cleared";
    CHECK_EQ_INT(ST_primitive_status_of(21, &name), ST_PRIM_ABSENT);
    CHECK(name == NULL);
    CHECK_EQ_INT(ST_primitive_status_of(0, NULL), ST_PRIM_ABSENT);
    CHECK_EQ_INT(ST_primitive_status_of(134, NULL), ST_PRIM_ABSENT);

    /*
     *  254 stood here as the absent one until it became the host's line
     *  ending, which is what a file out is written in -- lib/Files-Fixes
     *  asks for it by number and gets a line feed or a carriage return and
     *  line feed depending on the machine.  A silent absence would put the
     *  Alto's carriage returns back in every filed-out class, so the number
     *  is checked present and named rather than left to the floor count.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(254, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL);

    /*
     *  223 is String>>hash over every byte, this system's own number.
     *  Silently absent it would fail nothing: the method's Smalltalk body
     *  computes the same function, so every test would pass and every
     *  Dictionary lookup would hash its key with a loop in bytecodes.  A
     *  slowdown with no failure is the absence a floor count is blind to,
     *  so the number is checked present and named.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(223, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "hash") != NULL);

    /*
     *  188 runs a CompiledMethod that is installed nowhere, and 167 yields
     *  without forking a helper.  Both have Smalltalk fallbacks that work
     *  on one worker and race on many -- the compiler's #DoIt slot, the
     *  helper's shared block context -- so, as with 223, a silent absence
     *  would pass every single-threaded test and fail only where it costs
     *  the most to find.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(188, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "executeMethod") != NULL);
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(167, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "yield") != NULL);

    /*
     *  215 answers the whole coordinates of the last location words the
     *  image took, which a word carries only up to 4095 (Bugs10 SIDE-51).
     *  Its fallback is `^x @ y', the twelve-bit place, and that is right
     *  on every display narrower and shorter than 4096 -- so, as with 223,
     *  a silent absence would pass everything but a click at the far side
     *  of a larger desktop, which test_image's SIDE-51 check makes.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(215, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "LocationTaken") != NULL);
    CHECK_EQ_INT(ST_primitive_arity(215), 0);

    /*
     *  216 moves the pointer by a Point from where it is, the read and the
     *  warp in one step, which InputSensor>>currentCursor: sends when a
     *  cursor of another offset is shown (Bugs10 SIDE-71).  Its fallback is
     *  the read and the warp in two steps, which is right but for a move
     *  made between them, and so, as with 215, a silent absence would pass
     *  everything but test_image's SIDE-71 check.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(216, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "primCursorLocMoveBy:") != NULL);
    CHECK_EQ_INT(ST_primitive_arity(216), 1);

    /*
     *  217 puts the pointer on its grid from where it is, the read and the
     *  warp in one step, which Cursor>>showGridded: sends (Bugs10
     *  SIDE-72).  Its fallback is the read and the warp in two steps, and
     *  so, as with 216, a silent absence would pass everything but
     *  test_image's SIDE-72 check.
     */
    name = NULL;
    CHECK_EQ_INT(ST_primitive_status_of(217, &name), ST_PRIM_PRESENT);
    CHECK(name != NULL && strstr(name, "primCursorLocGrid:offset:") != NULL);
    CHECK_EQ_INT(ST_primitive_arity(217), 2);

    /*
     *  Every number the table claims is one the compiler will accept, so a
     *  typo'd entry cannot sit there describing a primitive no source could
     *  ever ask for.
     */
    {
        unsigned    i;
        unsigned    claimed = 0;

        for (i = 0; i <= 300; ++i) {
            if (ST_primitive_status_of(i, NULL) == ST_PRIM_ABSENT)
                continue;
            ++claimed;
            CHECK(i >= 1 && i <= 255);
        }
        /*  A floor, not an exact count: adding primitives is the point.  */
        CHECK(claimed >= 90);
    }
}

/*  ----------  The report  ----------  */

static int
survey_text(st_survey *s, const char *name, const char *text)
{
    char    path[512];
    FILE   *f;

    snprintf(path, sizeof path, "%s/%ld-prim-%s",
             st_test_dir(), st_test_pid(), name);
    f = fopen(path, "wb");
    if (!f) {
        printf("  cannot write %s\n", path);
        return 0;
    }
    fwrite(text, 1, strlen(text), f);
    fclose(f);

    SURVEY_init(s);
    SURVEY_file(s, path);
    remove(path);
    return 1;
}

static const st_survey_primitive *
row(const st_survey *s, unsigned number, const char *name)
{
    unsigned    i;

    for (i = 0; i < s->primitive_count; ++i) {
        if (s->primitives[i].number == number
         && strcmp(s->primitives[i].name, name) == 0)
            return &s->primitives[i];
    }
    return NULL;
}

static void
test_the_report_counts_what_source_asks_for(void)
{
    st_survey                   s;
    const st_survey_primitive  *r;

    if (!survey_text(&s, "numbered.class.st",
        "Class { #name : 'P', #superclass : 'Object' }\n"
        "P >> one [ <primitive: 60> ^nil ]\n"
        "P >> two [ <primitive: 60> ^nil ]\n"
        "P >> three [ <primitive: 21> ^nil ]\n"
        "P >> none [ ^7 ]\n"))
        return;

    CHECK_EQ_INT((int) s.methods, 4);
    CHECK_EQ_INT((int) s.failed, 0);
    /*  A method with no primitive contributes no row.  */
    CHECK_EQ_INT((int) s.primitive_count, 2);

    r = row(&s, 60, "");
    CHECK(r != NULL);
    if (r) {
        CHECK_EQ_INT((int) r->methods, 2);
        /*  The example is the FIRST method that asked, by its selector --
            not its first source line, which in the 1983 files carries the
            whole method comment.  */
        CHECK_EQ_STR(r->example, "P>>one");
    }
    r = row(&s, 21, "");
    CHECK(r != NULL);
    if (r)
        CHECK_EQ_STR(r->example, "P>>three");
    SURVEY_free(&s);
}

static void
test_a_named_primitive_is_not_just_117(void)
{
    st_survey                   s;
    const st_survey_primitive  *r;

    /*
     *  Primitive 117 is a doorway, not a primitive.  Pharo's kernel reaches
     *  a plugin through it hundreds of times, and a report that folded all
     *  of those into one row saying "117" would answer nothing at all.
     */
    if (!survey_text(&s, "named.class.st",
        "Class { #name : 'N', #superclass : 'Object' }\n"
        "N >> a [ <primitive: 'primFoo' module: 'FooPlugin'> ^nil ]\n"
        "N >> b [ <primitive: 'primBar' module: 'FooPlugin'> ^nil ]\n"
        "N >> c [ <primitive: 'primFoo' module: 'FooPlugin'> ^nil ]\n"))
        return;

    CHECK_EQ_INT((int) s.failed, 0);
    CHECK_EQ_INT((int) s.primitive_count, 2);

    r = row(&s, 117, "'primFoo' module: 'FooPlugin'");
    CHECK(r != NULL);
    if (r) {
        CHECK_EQ_INT((int) r->methods, 2);
        CHECK_EQ_STR(r->example, "N>>a");
    }
    r = row(&s, 117, "'primBar' module: 'FooPlugin'");
    CHECK(r != NULL);
    if (r)
        CHECK_EQ_INT((int) r->methods, 1);
    SURVEY_free(&s);
}

static void
test_class_side_methods_are_labelled(void)
{
    st_survey                   s;
    const st_survey_primitive  *r;

    if (!survey_text(&s, "side.class.st",
        "Class { #name : 'S', #superclass : 'Object' }\n"
        "S class >> make [ <primitive: 70> ^nil ]\n"))
        return;

    r = row(&s, 70, "");
    CHECK(r != NULL);
    if (r)
        CHECK_EQ_STR(r->example, "S class>>make");
    SURVEY_free(&s);
}

/*
 *  The 1983 library, which is the one corpus whose answer is known: it uses
 *  no 198 and no 199, because it has no exception system -- that fact is
 *  what made repurposing those two numbers safe in the first place.
 */
static void
test_the_1983_library(void)
{
    st_survey   s;
    FILE       *manifest = fopen("sources/MANIFEST", "r");
    char        line[512];
    unsigned    read = 0;

    if (!manifest) {
        printf("  skipped: run from the top of the tree\n");
        return;
    }
    SURVEY_init(&s);
    while (fgets(line, sizeof line, manifest)) {
        size_t  n = strlen(line);

        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        if (n) {
            SURVEY_file(&s, line);
            ++read;
        }
    }
    fclose(manifest);

    CHECK(read > 200);
    CHECK_EQ_INT((int) s.unreadable, 0);
    CHECK(s.primitive_count > 100);
    CHECK(row(&s, 198, "") == NULL);
    CHECK(row(&s, 199, "") == NULL);
    /*  And it does ask for the ones the trace oracle depends on.  */
    CHECK(row(&s, 1, "") != NULL);
    CHECK(row(&s, 60, "") != NULL);
    CHECK(row(&s, 96, "") != NULL);   /*  BitBlt copyBits  */
    /*  Nothing overflowed the table, so the totals mean what they say.  */
    CHECK_EQ_INT((int) s.primitives_overflowed, 0);
    SURVEY_free(&s);
}

/*
 *  ----------  How many arguments each one takes (Bugs07 INTERP-6)  ----------
 *
 *  The interpreter refuses a primitive whose method's argument count is not
 *  the one prim.c's table lists, so a number the switch dispatches and the
 *  table leaves out is a primitive nobody holds to its count.  The status
 *  table is the list this file can walk: every number it says the VM
 *  answers must have a count, and the three marks must have none.
 */
static void
test_bugs7e_vm(void)
{
    unsigned    i;

    for (i = 1; i <= 255; ++i) {
        st_primitive_status status = ST_primitive_status_of(i, NULL);

        if (status == ST_PRIM_PRESENT || status == ST_PRIM_ACCEPTED) {
            if (ST_primitive_arity(i) == ST_PRIM_ARITY_UNKNOWN) {
                ++st_test_failures;
                printf("  FAIL primitive %u is answered and has no count\n", i);
            }
            ++st_test_checks;
        }
    }
    CHECK_EQ_INT(ST_primitive_arity(198), ST_PRIM_ARITY_UNKNOWN);
    CHECK_EQ_INT(ST_primitive_arity(199), ST_PRIM_ARITY_UNKNOWN);
    CHECK_EQ_INT(ST_primitive_arity(196), ST_PRIM_ARITY_UNKNOWN);
    CHECK_EQ_INT(ST_primitive_arity(21), ST_PRIM_ARITY_UNKNOWN);
    CHECK_EQ_INT(ST_primitive_arity(300), ST_PRIM_ARITY_UNKNOWN);

    /*  The ones the finding was about, and some neighbours.  */
    CHECK_EQ_INT(ST_primitive_arity(1), 1);
    CHECK_EQ_INT(ST_primitive_arity(62), 0);
    CHECK_EQ_INT(ST_primitive_arity(92), 1);
    CHECK_EQ_INT(ST_primitive_arity(94), 1);
    CHECK_EQ_INT(ST_primitive_arity(131), 3);
    CHECK_EQ_INT(ST_primitive_arity(135), 0);
    CHECK_EQ_INT(ST_primitive_arity(242), 0);
    CHECK_EQ_INT(ST_primitive_arity(ST_PRIMITIVE_STRING_HASH), 0);
    CHECK_EQ_INT(ST_primitive_arity(81), ST_PRIM_ARITY_VARIES);
    CHECK_EQ_INT(ST_primitive_arity(83), ST_PRIM_ARITY_VARIES);
    CHECK_EQ_INT(ST_primitive_arity(132), ST_PRIM_ARITY_VARIES);
    /*
     *  228 is a compile in the closures dialect with five arguments and in
     *  the one a sixth names (Bugs08 GUI-9), and reads its count itself.
     */
    CHECK_EQ_INT(ST_primitive_arity(228), ST_PRIM_ARITY_VARIES);
    CHECK(ST_primitive_fits(228, 5));
    CHECK(ST_primitive_fits(228, 6));

    CHECK(ST_primitive_fits(1, 1));
    CHECK(!ST_primitive_fits(1, 0));
    CHECK(!ST_primitive_fits(1, 2));
    CHECK(!ST_primitive_fits(135, 2));      /*  1983's AltoFile  */
    CHECK(!ST_primitive_fits(242, 2));      /*  Pharo's 242  */
    CHECK(ST_primitive_fits(83, 1));
    CHECK(ST_primitive_fits(83, 4));
    CHECK(ST_primitive_fits(21, 7));        /*  absent: it fails anyway  */
    CHECK(ST_primitive_fits(300, 0));
}

/*
 *  ----------  The other direction (Bugs07 X-13)  ----------
 *
 *  test_bugs7e_vm holds every number the status table names to a count.
 *  This holds every number with a count -- which is every number the
 *  dispatch switch answers -- to a row in the status table, because that
 *  table is what `st2026 -primitives' reads: twelve dispatched numbers had
 *  no row, and the report called the snapshot, the file and directory
 *  commands, the scheduler's own primitives and Crypto `not implemented
 *  here -- this is the work'.  The three marks have no count and no answer,
 *  so the walk passes them by.
 */
static void
test_bugs7f_vm(void)
{
    static const unsigned   named[] = {
        97, 128, 130, 131, 133, 207, 209, 220, 231, 232, 235, 237
    };
    unsigned                i;

    for (i = 1; i <= 255; ++i) {
        st_primitive_status status = ST_primitive_status_of(i, NULL);

        if (ST_primitive_arity(i) != ST_PRIM_ARITY_UNKNOWN) {
            if (status != ST_PRIM_PRESENT && status != ST_PRIM_ACCEPTED) {
                ++st_test_failures;
                printf("  FAIL primitive %u is dispatched and the status "
                       "table has no row for it\n", i);
            }
            ++st_test_checks;
        }
    }
    for (i = 0; i < sizeof named / sizeof named[0]; ++i)
        CHECK_EQ_INT((int) ST_primitive_status_of(named[i], NULL),
                     (int) ST_PRIM_PRESENT);
}

/*
 *  Bugs07 X-21: primitive 238, Integer class>>magnitudeOfDigits:radix:,
 *  is answered.  It takes two arguments, or three to go on from a piece
 *  before (Bugs08 FIXES-1), and reads its count itself: any other count
 *  it refuses.
 */
static void
test_bugs7f_kern(void)
{
    CHECK_EQ_INT(ST_primitive_status_of(238, NULL), ST_PRIM_PRESENT);
    CHECK_EQ_INT(ST_primitive_arity(238), ST_PRIM_ARITY_VARIES);
    CHECK(ST_primitive_fits(238, 2));
    CHECK(ST_primitive_fits(238, 3));
}

/*
 *  Bugs07 KERNA-11, Blake's call of 2026-11-11: primitive 211,
 *  Integer>>raisedTo:modulo:, is answered.  It takes two arguments, or
 *  three to go on from a power made so far (Bugs08 FIXES-1), and reads
 *  its count itself: any other count it refuses.
 */
static void
test_bugs7g_kern(void)
{
    CHECK_EQ_INT(ST_primitive_status_of(211, NULL), ST_PRIM_PRESENT);
    CHECK_EQ_INT(ST_primitive_arity(211), ST_PRIM_ARITY_VARIES);
    CHECK(ST_primitive_fits(211, 2));
    CHECK(ST_primitive_fits(211, 3));
}

#ifdef ST_OM_MT
/*
 *  ----------  Indices compared whole (Bugs08 INTERP-1)  ----------
 *
 *  Every primitive that converted its index by hand tested `index < 1' on
 *  the 62-bit SmallInteger and the upper bound on `(uint32_t) index', so an
 *  index whose low 32 bits were in range named that field instead of
 *  failing -- `(3@4) instVarAt: 4294967297' answered 3 -- and a multiple of
 *  2^32 narrowed to 0 and reached field 0 - 1, a segmentation fault.  These
 *  run the primitives themselves on objects built by hand, as the image
 *  would reach them, so each refusal below is the C answering and not a
 *  Smalltalk fallback.  The ones that crashed before come last.
 */
#define BUGS8_2_32      ((st_int) INT64_C(4294967296))

static uint32_t bugs8_base;

static st_oop
bugs8_int(st_int v)
{
    return OM_int_oop(v);
}

/*  Run primitive `number' on receiver and arguments; 1 and *answer if it
 *  succeeded.  The stack is put back either way.  */
static int
bugs8_call(unsigned number, st_oop receiver, unsigned argc,
           const st_oop *args, st_oop *answer)
{
    unsigned    i;
    int         ok;

    st_vm.stack_pointer = bugs8_base;
    ST_push(receiver);
    for (i = 0; i < argc; ++i)
        ST_push(args[i]);
    st_vm.argument_count = argc;
    st_vm.success = 1;
    ok = ST_primitive_dispatch(number);
    if (ok && answer)
        *answer = ST_stack_top();
    st_vm.stack_pointer = bugs8_base;
    return ok;
}

static void
bugs8_world(void)
{
    st_oop      context;
    st_oop      lists;
    st_oop      scheduler;
    int         i;

    /*  The guaranteed pointers, in order, pinned (see test_om_mt.c).  */
    for (i = 1; i <= ST_SELECTOR_CANNOT_INTERPRET / 2; ++i)
        OM_increase_ref(OM_instantiate_pointers(ST_NIL, 0));
    ST_interp_register();
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      ST_LARGE_CONTEXT_SLOTS);
    OM_increase_ref(context);
    st_vm.active_context = ST_NIL;
    ST_set_active_context(context);
    st_vm.corrupt_reason = NULL;        /*  it has no method; it is a frame  */
    bugs8_base = ST_CTX_TEMP_FRAME_START;
    /*  A Processor with eight ready lists, where SCHED_scheduler finds it.  */
    lists = OM_instantiate_pointers(ST_NIL, 8);
    OM_increase_ref(lists);
    for (i = 0; i < 8; ++i)
        OM_store_pointer((uint32_t) i, lists, OM_instantiate_pointers(ST_NIL, 2));
    scheduler = OM_instantiate_pointers(ST_NIL, 2);
    OM_increase_ref(scheduler);
    OM_store_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler, lists);
    OM_store_pointer(ST_ASSOCIATION_VALUE, ST_SCHEDULER_ASSOCIATION, scheduler);
}

static st_oop
bugs8_process(st_int priority)
{
    st_oop  p = OM_instantiate_pointers(ST_NIL, 4);

    OM_increase_ref(p);
    OM_store_pointer(ST_LINK_NEXT, p, ST_NIL);
    OM_store_pointer(ST_PROCESS_PRIORITY, p, bugs8_int(priority));
    OM_store_pointer(ST_PROCESS_MY_LIST, p, ST_NIL);
    return p;
}

static void
test_bugs8_vm(void)
{
    st_oop      point;
    st_oop      method;
    st_oop      text;
    st_oop      answer = ST_NIL;
    st_oop      args[3];
    st_oop      header = ST_NIL;
    st_oop      queued;
    st_oop      stray;
    st_oop      context;
    st_int      v;

    printf("  Bugs08 INTERP-1: an index is compared before it is narrowed\n");
    if (OM_init() != 0) {
        CHECK(0);
        return;
    }
    bugs8_world();

    /*  73, 74, 245 on a two-field object holding 3 and 4.  */
    point = OM_instantiate_pointers(ST_NIL, 2);
    OM_increase_ref(point);
    OM_store_pointer(0, point, bugs8_int(3));
    OM_store_pointer(1, point, bugs8_int(4));
    args[0] = bugs8_int(1);
    CHECK(bugs8_call(73, point, 1, args, &answer) && answer == bugs8_int(3));
    args[0] = bugs8_int(BUGS8_2_32 + 1);
    CHECK(!bugs8_call(73, point, 1, args, NULL));
    args[0] = bugs8_int(BUGS8_2_32 + 2);
    args[1] = bugs8_int(99);
    CHECK(!bugs8_call(74, point, 2, args, NULL));
    CHECK(OM_fetch_pointer(1, point) == bugs8_int(4));
    args[0] = bugs8_int(BUGS8_2_32 + 1);
    args[1] = bugs8_int(3);
    args[2] = bugs8_int(77);
    CHECK(!bugs8_call(245, point, 3, args, NULL));
    CHECK(OM_fetch_pointer(0, point) == bugs8_int(3));

    /*  68 and 69 on a method with two literals, 10 and 20.  */
    for (v = 0; v < 256; ++v)
        if (ST_header_literal_count(bugs8_int(v)) == 2
         && ST_header_temporary_count(bugs8_int(v)) == 0) {
            header = bugs8_int(v);
            break;
        }
    method = OM_instantiate_bytes(ST_CLASS_COMPILED_METHOD,
                                  3 * (uint32_t) sizeof(st_oop) + 4);
    OM_increase_ref(method);
    OM_store_pointer(0, method, header);
    OM_store_pointer(1, method, bugs8_int(10));
    OM_store_pointer(2, method, bugs8_int(20));
    args[0] = bugs8_int(2);
    CHECK(bugs8_call(68, method, 1, args, &answer) && answer == bugs8_int(10));
    args[0] = bugs8_int(BUGS8_2_32 + 2);
    CHECK(!bugs8_call(68, method, 1, args, NULL));
    args[0] = bugs8_int(BUGS8_2_32 + 3);
    args[1] = bugs8_int(5);
    CHECK(!bugs8_call(69, method, 2, args, NULL));
    CHECK(OM_fetch_pointer(2, method) == bugs8_int(20));

    /*  168 on 'hello': a count of 2^32 + 2 is not a count of 2.  */
    text = OM_instantiate_bytes(ST_CLASS_STRING, 5);
    OM_increase_ref(text);
    args[0] = bugs8_int(BUGS8_2_32 + 2);
    CHECK(!bugs8_call(168, text, 1, args, NULL));

    /*  The ready lists: priority 2^32 + 1 is not priority 1.  */
    queued = bugs8_process(1);
    SCHED_sleep(queued);
    CHECK(SCHED_first_ready_process_at(1) == queued);
    CHECK(SCHED_first_ready_process_at(BUGS8_2_32 + 1) == ST_NIL);
    stray = bugs8_process(BUGS8_2_32 + 2);
    SCHED_sleep(stray);
    CHECK(OM_fetch_pointer(ST_PROCESS_MY_LIST, stray) == ST_NIL);
    args[0] = bugs8_int(BUGS8_2_32 + 5);
    CHECK(!bugs8_call(237, queued, 1, args, NULL));
    CHECK(OM_fetch_pointer(ST_PROCESS_PRIORITY, queued) == bugs8_int(1));

    /*
     *  A context's own registers, which the image can write with
     *  instVarAt:put:: an ip of 2^32 + k is not byte k - 1, and an sp of
     *  2^32 is not an empty stack.  The method has no literals and one
     *  return-self bytecode at one-relative 9.
     */
    method = OM_instantiate_bytes(ST_CLASS_COMPILED_METHOD,
                                  (uint32_t) sizeof(st_oop) + 1);
    OM_increase_ref(method);
    OM_store_pointer(0, method, bugs8_int(0));
    CHECK_EQ_INT(ST_header_literal_count(bugs8_int(0)), 0);
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      ST_LARGE_CONTEXT_SLOTS);
    OM_increase_ref(context);
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, method);
    OM_store_pointer(ST_CTX_RECEIVER, context, ST_NIL);
    OM_store_pointer(ST_CTX_SP, context, bugs8_int(0));
    OM_store_pointer(ST_CTX_IP, context, bugs8_int(9));
    st_vm.corrupt_reason = NULL;
    ST_set_active_context(context);
    CHECK(st_vm.corrupt_reason == NULL);            /*  the honest one  */
    OM_store_pointer(ST_CTX_IP, context, bugs8_int(BUGS8_2_32 + 9));
    st_vm.corrupt_reason = NULL;
    ST_set_active_context(context);
    CHECK(st_vm.corrupt_reason != NULL);
    OM_store_pointer(ST_CTX_IP, context, bugs8_int(9));
    OM_store_pointer(ST_CTX_SP, context, bugs8_int(BUGS8_2_32));
    st_vm.corrupt_reason = NULL;
    ST_set_active_context(context);
    CHECK(st_vm.corrupt_reason != NULL);
    st_vm.corrupt_reason = NULL;

    /*  The two that were a segmentation fault: multiples of 2^32.  */
    args[0] = bugs8_int(BUGS8_2_32);
    CHECK(!bugs8_call(73, point, 1, args, NULL));
    CHECK(SCHED_first_ready_process_at(BUGS8_2_32) == ST_NIL);
}

/*
 *  Bugs11 SIDE-14.  The scheduler's quiescentProcessLists is an instance
 *  variable like any other, and `Processor instVarAt: 1 put: (ByteArray
 *  new: 8)' is plain Smalltalk; every reader of the ready lists but
 *  is_ready_list took whatever the field held for an Array of lists, and
 *  read its fields as oops up to its length -- a ByteArray's count of
 *  bytes, eight words where its body has one.  Here, in bugs8_world's
 *  scheduler, the ByteArray's eight bytes are the oop of a list with a
 *  process on it, so the readers that start at priority 1 read inside
 *  the body and say what they found: the look answered that process and
 *  the sleep queued another behind it, at 1.  The scans from the top,
 *  the wake's and the yield's, read past the body, and are not run here.
 *  Then an Array whose first list is an object of one field, holding the
 *  process there: the look read it as the firstLink (past the body of
 *  nil, or of an object of no fields, in the same place), and the sleep
 *  answered 1 for a process SCHED_add_last_link had refused to queue.
 *  After: nil and 0 for both, the process put to sleep on no list.
 */
static void
test_bugs11_side14(void)
{
    st_oop      scheduler = SCHED_scheduler();
    st_oop      lists;
    st_oop      list;
    st_oop      waiting;
    st_oop      sleeper;
    st_oop      bytes;
    st_oop      stub;
    st_oop      one;
    st_oop      looked;
    int         at;

    printf("  Bugs11 SIDE-14: the ready lists are read only from an Array "
           "of lists\n");
    if (!OM_is_present(scheduler)) {
        CHECK(0);
        return;
    }
    lists = OM_fetch_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler);
    OM_increase_ref(lists);             /*  kept across the stores below  */
    list = OM_instantiate_pointers(ST_NIL, 2);
    OM_increase_ref(list);
    waiting = bugs8_process(1);
    SCHED_add_last_link(waiting, list);
    CHECK(OM_fetch_pointer(ST_PROCESS_MY_LIST, waiting) == list);

    /*  A ByteArray whose bytes name the list, whatever the byte order.  */
    bytes = OM_instantiate_bytes(ST_CLASS_STRING, (uint32_t) sizeof(st_oop));
    OM_increase_ref(bytes);
    memcpy(OM_body(bytes), &list, sizeof list);
    OM_store_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler, bytes);
    looked  = SCHED_first_ready_process_at(1);
    sleeper = bugs8_process(1);
    at      = SCHED_sleep(sleeper);
    ++st_test_checks;
    if (looked != ST_NIL || at != 0
     || OM_fetch_pointer(ST_PROCESS_MY_LIST, sleeper) != ST_NIL) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SIDE-14: a ByteArray as the ready lists was "
               "read as lists: the look at 1 answered %s, the sleep queued "
               "at %d (want nil, 0)\n",
               looked == waiting ? "the process its bytes name"
                                 : looked == ST_NIL ? "nil" : "something",
               at);
    }

    /*  An Array of lists whose first is an object of one field.  */
    stub = OM_instantiate_pointers(ST_NIL, 1);
    OM_store_pointer(0, stub, waiting);
    one = OM_instantiate_pointers(ST_NIL, 1);
    OM_store_pointer(0, one, stub);
    OM_store_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler, one);
    looked  = SCHED_first_ready_process_at(1);
    sleeper = bugs8_process(1);
    at      = SCHED_sleep(sleeper);
    ++st_test_checks;
    if (looked != ST_NIL || at != 0) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SIDE-14: a one-field object as a ready list "
               "was read as one: the look at 1 answered %s, the sleep "
               "answered %d for a process on no list (want nil, 0)\n",
               looked == waiting ? "the process in its field"
                                 : looked == ST_NIL ? "nil" : "something",
               at);
    }
    CHECK(OM_fetch_pointer(ST_PROCESS_MY_LIST, sleeper) == ST_NIL);

    /*  The world as it was, for whatever runs after.  */
    OM_store_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler, lists);
    OM_decrease_ref(lists);
}
#endif

#ifdef ST_OM_BB
/*
 *  ----------  Counts past a 15-bit SmallInteger (Bugs08 BB-9)  ----------
 *
 *  The Blue Book memory's SmallIntegers end at 16,383.  Primitive 250's
 *  count of reclaimed objects and the file primitive's size of a file
 *  were pushed as SmallIntegers unchecked, so a collection that reclaimed
 *  more and a file longer than 16 KB came back wrapped; each answers a
 *  LargePositiveInteger now, as primitive 95 and coreLeft do.
 *
 *  The 1983 image cannot reclaim that many -- its table holds 32,767
 *  objects and more than 18,000 are live -- so this world is built by
 *  hand: the guaranteed pointers as empty objects at the bottom of
 *  segment 0, every other entry free, the lists swept from that, as the
 *  loader sweeps them.
 */
static uint32_t bb9_base;

static void
bb9_world(void)
{
    uint32_t    entry;
    uint16_t    location = 2;
    st_oop      context;

    st_om_ot_limit = ST_OT_WORDS;
    for (entry = 0; entry + 1 < ST_OT_WORDS; entry += 2)
        OM_set_free_bit((st_oop) entry, 1);
    for (entry = 2; entry <= ST_SELECTOR_CANNOT_INTERPRET; entry += 2) {
        OM_set_free_bit((st_oop) entry, 0);
        OM_set_segment_bits((st_oop) entry, 0);
        OM_set_location((st_oop) entry, location);
        OM_set_count_bits((st_oop) entry, ST_HUGE_SIZE);
        st_om_words[location]     = ST_HEADER_SIZE;
        st_om_words[location + 1] = ST_NIL;
        location += ST_HEADER_SIZE;
    }
    CHECK_EQ_INT(OM_rebuild_free_lists(), 0);
    ST_interp_register();
    ST_interp_install_roots(NULL);
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      ST_LARGE_CONTEXT_SLOTS);
    OM_increase_ref(context);
    st_vm.active_context = ST_NIL;
    ST_set_active_context(context);
    st_vm.corrupt_reason = NULL;        /*  it has no method; it is a frame  */
    bb9_base = ST_CTX_TEMP_FRAME_START;
}

/*  Primitive `number' on a receiver and arguments; its answer, or 0.  */
static st_oop
bb9_call(unsigned number, st_oop receiver, unsigned argc, const st_oop *args)
{
    unsigned    i;
    st_oop      answer = ST_OOP_INVALID;

    st_vm.stack_pointer = bb9_base;
    ST_push(receiver);
    for (i = 0; i < argc; ++i)
        ST_push(args[i]);
    st_vm.argument_count = argc;
    st_vm.success = 1;
    if (ST_primitive_dispatch(number))
        answer = ST_stack_top();
    st_vm.stack_pointer = bb9_base;
    return answer;
}

/*  A LargePositiveInteger's value, or -1 for anything else.  */
static long
bb9_large(st_oop p)
{
    long        v = 0;
    uint32_t    n;

    if (!OM_is_object(p) || OM_fetch_class(p) != ST_CLASS_LARGE_POSITIVE_INTEGER)
        return -1;
    for (n = OM_fetch_byte_length(p); n > 0; --n)
        v = v * 256 + OM_fetch_byte(n - 1, p);
    return v;
}

static void
test_bugs8l_bb9(void)
{
    char        path[64];
    char        block[1000];
    st_oop      args[3];
    st_oop      answer;
    st_oop      file;
    st_oop      name;
    uint32_t    i;
    int         fd;
    FILE       *f;

    printf("  Bugs08 BB-9: counts past 16,383 answer LargePositiveIntegers\n");
    if (OM_init() != 0) {
        CHECK(0);
        return;
    }
    bb9_world();

    /*  20,000 objects nothing refers to, and one collection.  */
    for (i = 0; i < 20000; ++i)
        if (!OM_is_object(OM_instantiate_pointers(ST_CLASS_ARRAY, 0)))
            break;
    CHECK_EQ_INT(i, 20000);
    answer = bb9_call(250, ST_SMALLTALK, 0, NULL);
    CHECK_EQ_INT(bb9_large(answer), 20000);

    /*  A file of 20,000 bytes, asked its size (command 3), then closed.  */
    memset(block, 'x', sizeof block);
    /*  With the pid, for the sweep of dead runs (Bugs11 TESTS-2).  */
    snprintf(path, sizeof path, "/tmp/st2026-%ld-bb9-XXXXXX", st_test_pid());
    fd = mkstemp(path);
    f = fd >= 0 ? fdopen(fd, "wb") : NULL;
    CHECK(f != NULL);
    if (!f)
        return;
    for (i = 0; i < 20; ++i)
        fwrite(block, 1, sizeof block, f);
    fclose(f);
    name = OM_instantiate_bytes(ST_CLASS_STRING, (uint32_t) strlen(path));
    OM_increase_ref(name);
    for (i = 0; i < strlen(path); ++i)
        OM_store_byte(i, name, (uint8_t) path[i]);
    file = OM_instantiate_pointers(ST_CLASS_ARRAY, 9);
    OM_increase_ref(file);
    OM_store_pointer(1, file, name);
    args[0] = OM_int_oop(3);
    args[1] = name;
    args[2] = ST_NIL;
    answer = bb9_call(130, file, 3, args);
    CHECK_EQ_INT(bb9_large(answer), 20000);
    args[0] = OM_int_oop(5);
    (void) bb9_call(130, file, 3, args);
    remove(path);
    OM_shutdown();
}
#endif

/*
 *  Bugs10 COMP-11.  The compiler merges literals of one class with equal
 *  contents (Bugs08 KERNB-3), and the survey -- st2026 -syntax -- went on
 *  counting each String, Float, LargeInteger, Array and ByteArray as a
 *  new literal, so a method naming one of them seventy times, which the
 *  bootstrap compiles to two literals, was reported `more than 63
 *  literals referenced'.  Five such methods compile now, and two that
 *  really do hold 64 different literals -- one of Strings that are each
 *  some other String's text as a Symbol, one of Integers and their Floats
 *  -- are still refused, because a String is not its Symbol and 3 is not
 *  3.0.  Before: `0 compiled, 7 failed'.
 */
static void
test_bugs10_comp11(void)
{
    st_survey   s;
    char        text[16384];
    size_t      n;
    unsigned    i;
    static const char *const repeated[] = {
        "'same'", "2.5", "123456789012345678901234567890", "#(1 $a 'b' #(2.5))",
        "#[1 2 3]"
    };

    n = (size_t) snprintf(text, sizeof text,
                          "Class { #name : 'SvA', #superclass : 'Object' }\n");
    for (i = 0; i < sizeof repeated / sizeof repeated[0]; ++i) {
        unsigned    k;

        n += (size_t) snprintf(text + n, sizeof text - n,
                               "SvA >> many%u [ ^{", i);
        for (k = 0; k < 70; ++k)
            n += (size_t) snprintf(text + n, sizeof text - n, "%s. ",
                                   repeated[i]);
        n += (size_t) snprintf(text + n, sizeof text - n, "nil} ]\n");
    }
    n += (size_t) snprintf(text + n, sizeof text - n, "SvA >> mixed [ ^{");
    for (i = 0; i < 32; ++i)
        n += (size_t) snprintf(text + n, sizeof text - n, "'s%u'. #s%u. ",
                               i, i);
    n += (size_t) snprintf(text + n, sizeof text - n, "nil} ]\n");
    n += (size_t) snprintf(text + n, sizeof text - n, "SvA >> numbers [ ^{");
    for (i = 0; i < 32; ++i)
        n += (size_t) snprintf(text + n, sizeof text - n, "%u. %u.0. ",
                               i + 10, i + 10);
    snprintf(text + n, sizeof text - n, "nil} ]\n");

    if (!survey_text(&s, "comp11.class.st", text))
        return;
    CHECK_EQ_INT((int) s.methods, 7);
    CHECK_EQ_INT((int) s.failed, 2);
    SURVEY_free(&s);
}

int
main(void)
{
    ST_TEST_BEGIN("primitives");

    test_the_four_answers();
    test_bugs7e_vm();
    test_bugs7f_vm();
    test_bugs7f_kern();
    test_bugs7g_kern();
#ifdef ST_OM_MT
    test_bugs8_vm();
    test_bugs11_side14();               /*  in bugs8_world's scheduler  */
#endif
#ifdef ST_OM_BB
    test_bugs8l_bb9();
#endif
    test_the_report_counts_what_source_asks_for();
    test_a_named_primitive_is_not_just_117();
    test_class_side_methods_are_labelled();
    test_the_1983_library();
    test_bugs10_comp11();

    return ST_TEST_END();
}
