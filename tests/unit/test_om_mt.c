/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The Phase 4 gate: the 64-bit object memory.
 *
 *  There is no 1983 image to check this one against -- the Xerox snapshot is
 *  a 16-bit format and belongs to the other build.  So the tests here build
 *  an object graph by hand and exercise the properties the threaded system
 *  will depend on: exact SmallInteger tagging at 63 bits, the three object
 *  formats, reference counting, cycle collection, atomic identity exchange,
 *  and a snapshot round trip.
 */

#include "st_test.h"

#ifdef ST_OM_MT

#include "om.h"
#include "census.h"
#include "finalize.h"
#include "st_port.h"
#include "st_sched.h"
#include "worker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
/*  For the file-size limit that stands in for a full disk, below.  */
#include <signal.h>
#include <sys/resource.h>
#endif

/*
 *  A minimal world.  The guaranteed object pointers are fixed values, so
 *  they have to be created in order: index 1 is nil at pointer 2, index 2 is
 *  false at 4, and so on up to the last pointer the interpreter names.
 */
static void
build_fixed_objects(void)
{
    st_oop      p;
    int         i;

    /*
     *  Everything up to ST_SELECTOR_CANNOT_INTERPRET must exist so that the
     *  collector's root walk and the interpreter's constants both land on
     *  real objects.  Their classes are filled in afterwards.
     */
    /*
     *  SpecialSelectors and CharacterTable at their real sizes, since the
     *  loader refuses an image whose two are smaller than the interpreter
     *  reads them (Bugs09 OM-1); their contents are filled in below.
     */
    for (i = 1; i <= ST_SELECTOR_CANNOT_INTERPRET / 2; ++i) {
        p = OM_instantiate_pointers(ST_NIL,
                (st_oop) i * 2 == ST_SPECIAL_SELECTORS ? 64
              : (st_oop) i * 2 == ST_CHARACTER_TABLE ? 256 : 0);
        CHECK_EQ_INT(p, (st_oop) i * 2);
        /*
         *  Pin them.  The guaranteed pointers are permanent by definition --
         *  the collector already treats them as roots -- so reference
         *  counting has to agree, or the first time a class loses its last
         *  instance the class itself is reclaimed and its index is handed
         *  out again.  A real image pins them the same way.
         */
        OM_increase_ref(p);
    }
    for (i = 0; i < 32; ++i)
        OM_store_pointer((uint32_t) (i * 2 + 1), ST_SPECIAL_SELECTORS,
                         OM_int_oop(0));
    for (i = 0; i < 256; ++i) {
        p = OM_instantiate_pointers(ST_CLASS_CHARACTER, 1);
        OM_store_pointer(0, p, OM_int_oop(i));
        OM_store_pointer((uint32_t) i, ST_CHARACTER_TABLE, p);
    }
}

static void
test_small_integers(void)
{
    CHECK(OM_is_int(OM_int_oop(0)));
    CHECK(!OM_is_int(2));

    CHECK_EQ_INT(OM_int_value(OM_int_oop(0)), 0);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(-1)), -1);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(1)), 1);
    CHECK_EQ_INT(OM_int_oop(-1), UINT64_MAX);

    /*  Where the 16-bit memory stopped at 16383, this reaches 2^62 - 1.  */
    CHECK(OM_int_fits(ST_INT_MAX));
    CHECK(!OM_int_fits(ST_INT_MAX + 1));
    CHECK(OM_int_fits(ST_INT_MIN));
    CHECK_EQ_INT(OM_int_value(OM_int_oop(ST_INT_MAX)), ST_INT_MAX);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(ST_INT_MIN)), ST_INT_MIN);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(1000000000)), 1000000000);

    CHECK_EQ_INT(OM_fetch_class(OM_int_oop(42)), ST_CLASS_SMALL_INTEGER);
}

static void
test_formats(void)
{
    st_oop      pointers;
    st_oop      words;
    st_oop      bytes;
    uint32_t    i;

    pointers = OM_instantiate_pointers(ST_CLASS_ARRAY, 5);
    CHECK(OM_is_object(pointers));
    CHECK_EQ_INT(OM_fetch_word_length(pointers), 5);
    CHECK_EQ_INT(OM_pointer_bit(pointers), 1);
    for (i = 0; i < 5; ++i)
        CHECK_EQ_INT(OM_fetch_pointer(i, pointers), ST_NIL);

    words = OM_instantiate_words(ST_CLASS_DISPLAY_BITMAP, 8);
    CHECK(OM_is_object(words));
    CHECK_EQ_INT(OM_pointer_bit(words), 0);
    for (i = 0; i < 8; ++i)
        OM_store_word(i, words, (uint16_t) (i * 1111));
    for (i = 0; i < 8; ++i)
        CHECK_EQ_INT(OM_fetch_word(i, words), (uint16_t) (i * 1111));

    bytes = OM_instantiate_bytes(ST_CLASS_STRING, 5);
    CHECK(OM_is_object(bytes));
    CHECK_EQ_INT(OM_fetch_byte_length(bytes), 5);
    for (i = 0; i < 5; ++i)
        OM_store_byte(i, bytes, (uint8_t) "hello"[i]);
    {
        char    text[32];

        OM_string_of(bytes, text, sizeof text);
        CHECK_EQ_STR(text, "hello");
    }

    /*  Distinct objects must not share a body.  */
    CHECK(OM_body(pointers) != OM_body(words));
    CHECK(OM_body(words) != OM_body(bytes));

    OM_deallocate(pointers);
    OM_deallocate(words);
    OM_deallocate(bytes);
}

static void
test_reference_counting(void)
{
    st_oop  holder = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    st_oop  held   = OM_instantiate_bytes(ST_CLASS_STRING, 4);

    OM_increase_ref(holder);
    CHECK_EQ_INT(OM_count_bits(held), 0);
    OM_store_pointer(0, holder, held);
    CHECK_EQ_INT(OM_count_bits(held), 1);
    OM_store_pointer(1, holder, held);
    CHECK_EQ_INT(OM_count_bits(held), 2);

    OM_store_pointer(0, holder, ST_NIL);
    CHECK_EQ_INT(OM_count_bits(held), 1);
    CHECK(OM_is_object(held));

    /*  Losing the last reference reclaims it.  */
    OM_store_pointer(1, holder, ST_NIL);
    CHECK(!OM_is_object(held));

    OM_decrease_ref(holder);
    CHECK(!OM_is_object(holder));
}

/*
 *  The case reference counting cannot handle, and the reason the Blue Book
 *  specifies a marking collector as well: two objects that refer only to
 *  each other.  This is exactly the shape that retains contexts -- a block
 *  points at its caller, and the caller's stack holds the block.
 */
static st_oop   root_object;

static void
provide_root(om_visit_fn visit)
{
    visit(root_object);
}

static void
test_collects_cycles(void)
{
    st_oop      a;
    st_oop      b;
    uint32_t    reclaimed;

    root_object = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(root_object);
    OM_set_root_provider(provide_root);

    a = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    b = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, a, b);
    OM_store_pointer(0, b, a);
    CHECK_EQ_INT(OM_count_bits(a), 1);
    CHECK_EQ_INT(OM_count_bits(b), 1);

    /*  Neither count can ever fall to zero, yet neither is reachable.  */
    reclaimed = OM_collect();
    printf("  collection reclaimed %u objects\n", reclaimed);
    CHECK(!OM_is_object(a));
    CHECK(!OM_is_object(b));
    CHECK(OM_is_object(root_object));

    /*  A cycle that IS reachable must survive.  */
    a = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    b = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, a, b);
    OM_store_pointer(0, b, a);
    OM_store_pointer(0, root_object, a);
    OM_collect();
    CHECK(OM_is_object(a));
    CHECK(OM_is_object(b));

    OM_set_root_provider(NULL);
}

/*
 *  A count taken by a thread the safepoint does not park, between the
 *  collector zeroing the counts and its walk reaching the object.
 *
 *  The network's I/O thread and the delay timer are not workers: they
 *  post signals while a collection runs, and posting counts the Semaphore
 *  queued.  The walk used to take a count of 0 as "not reached yet", so a
 *  Semaphore counted by the I/O thread first was counted by the walk and
 *  never walked, and the Process waiting on it -- which only the Semaphore
 *  names, the two referring to each other as myList and firstLink -- was
 *  swept while it waited.  test_parallel_net hung about one run in ten on
 *  it (Bugs5 SCHED-lost-wakeup).  The root walk runs after the zeroing, so
 *  a root provider that counts before it visits is that thread, landing
 *  in exactly that window, every time.
 */
static st_oop   foreign_semaphore;
static int      foreign_count_owed;

static void
provide_root_counted_elsewhere_first(om_visit_fn visit)
{
    if (foreign_count_owed) {
        foreign_count_owed = 0;
        OM_increase_ref(foreign_semaphore);
    }
    visit(foreign_semaphore);
}

static void
test_a_count_from_another_thread_does_not_hide_a_waiter(void)
{
    st_oop  semaphore = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    st_oop  waiter    = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);

    /*  Each names the other and nothing else names either.  */
    OM_store_pointer(0, semaphore, waiter);
    OM_store_pointer(0, waiter, semaphore);
    foreign_semaphore  = semaphore;
    foreign_count_owed = 1;
    OM_set_root_provider(provide_root_counted_elsewhere_first);

    OM_collect();
    CHECK(OM_is_object(semaphore));
    CHECK(OM_is_object(waiter));
    if (OM_is_object(waiter))
        CHECK_EQ_INT(OM_fetch_pointer(0, semaphore), waiter);

    /*  The other thread's count is released, as the drain releases it.  */
    OM_decrease_ref(semaphore);
    OM_set_root_provider(NULL);
    OM_collect();
    CHECK(!OM_is_object(semaphore));
    CHECK(!OM_is_object(waiter));
}

/*
 *  Ephemerons.
 *
 *  The rule is one sentence and every part of it has to be tested: an
 *  ephemeron's fields -- including its key, which is field 0 -- are strong
 *  exactly when the key is reachable some other way.  So there are three
 *  cases, and the third is the one that says why the collector loops.
 */
static void
test_ephemerons(void)
{
    st_oop      eph;
    st_oop      key;
    st_oop      value;
    st_oop      second;
    st_oop      second_key;

    root_object = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    OM_increase_ref(root_object);
    OM_set_root_provider(provide_root);

    /*
     *  One: the key is held only by the ephemeron.  The ephemeron is queued
     *  to be mourned, and IS NOT emptied: the key and the value it names
     *  live one more cycle, held by the queue and by nothing else.
     *
     *  This used to nil the key here and reclaim both in the same sweep,
     *  which is the reachability answer and no use to anybody.  What has to
     *  take a WeakKeyAssociation out of its dictionary is the association,
     *  in Smalltalk, sending `container removeKey: key' -- and it needs the
     *  key to say which entry (Bugs4 MEM-2).  So the collector hands it
     *  over intact and the finalization process sends #mourn.
     */
    eph   = OM_instantiate_ephemeron(ST_CLASS_ARRAY, 2);
    key   = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    value = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, eph, key);
    OM_store_pointer(1, eph, value);
    OM_store_pointer(0, root_object, eph);
    OM_collect();
    CHECK(OM_is_object(eph));           /*  the ephemeron itself is rooted  */
    CHECK_EQ_INT((int) OM_mourn_pending(), 1);
    CHECK(OM_is_object(key));
    CHECK(OM_is_object(value));
    CHECK_EQ_INT((int) (OM_fetch_pointer(0, eph) == key), 1);

    /*
     *  A second collection with the queue still holding it changes nothing
     *  -- the queue is a root, and it must not queue the same ephemeron
     *  twice, or the image would be told about one death two, three, four
     *  times over.
     */
    OM_collect();
    CHECK_EQ_INT((int) OM_mourn_pending(), 1);
    CHECK(OM_is_object(key));

    /*  The finalization process takes it; that is the whole protocol.
     *  With the queue's count, which the taker gives up (Bugs6 OM-6).  */
    {
        st_oop  taken = OM_take_mourned();

        CHECK_EQ_INT((int) (taken == eph), 1);
        OM_decrease_ref(taken);
    }
    CHECK_EQ_INT((int) OM_mourn_pending(), 0);
    CHECK_EQ_INT((int) (OM_take_mourned() == ST_NIL), 1);

    /*
     *  A fired ephemeron is an ordinary object.  It still holds its key --
     *  the collector cleared the bit rather than the field -- so with the
     *  root still on it, everything survives.  That is what stops the same
     *  death being reported at every collection from here to the end of
     *  the run; the pending count above, unchanged by a second collection,
     *  is the same fact from the other side.
     */
    OM_collect();
    CHECK(OM_is_object(eph));
    CHECK(OM_is_object(key));
    CHECK(OM_is_object(value));
    CHECK_EQ_INT((int) OM_mourn_pending(), 0);

    /*  Drop the root and all three go.  */
    OM_store_pointer(0, root_object, ST_NIL);
    OM_collect();
    CHECK(!OM_is_object(eph));
    CHECK(!OM_is_object(key));
    CHECK(!OM_is_object(value));
    CHECK_EQ_INT((int) OM_mourn_pending(), 0);

    /*
     *  An ephemeron nothing reaches at all is not queued: there is nobody
     *  left to hear the message.  It is swept with its key.
     */
    eph   = OM_instantiate_ephemeron(ST_CLASS_ARRAY, 2);
    key   = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, eph, key);
    OM_collect();
    CHECK(!OM_is_object(eph));
    CHECK(!OM_is_object(key));
    CHECK_EQ_INT((int) OM_mourn_pending(), 0);

    /*
     *  Two: the key is held elsewhere.  Now the whole ephemeron is strong,
     *  and the value it names survives with it.
     */
    eph   = OM_instantiate_ephemeron(ST_CLASS_ARRAY, 2);
    key   = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    value = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, eph, key);
    OM_store_pointer(1, eph, value);
    OM_store_pointer(0, root_object, eph);
    OM_store_pointer(1, root_object, key);
    OM_collect();
    CHECK(OM_is_object(key));
    CHECK(OM_is_object(value));
    CHECK_EQ_INT((int) (OM_fetch_pointer(1, eph) == value), 1);

    /*
     *  Three: a chain.  The second ephemeron's key is reachable ONLY through
     *  the first ephemeron's value, so a single pass would decide the second
     *  one was dead -- the first has not been walked yet when the second is
     *  looked at.  Both must survive, and only a walk that runs again after
     *  each ephemeron is opened can say so.  This is the case that makes the
     *  loop in ephemerons_reached load bearing rather than tidy.
     */
    OM_store_pointer(0, root_object, ST_NIL);
    OM_store_pointer(1, root_object, ST_NIL);
    OM_store_pointer(2, root_object, ST_NIL);
    OM_collect();

    second_key = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    second     = OM_instantiate_ephemeron(ST_CLASS_ARRAY, 2);
    value      = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, second, second_key);
    OM_store_pointer(1, second, value);

    key = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    eph = OM_instantiate_ephemeron(ST_CLASS_ARRAY, 2);
    OM_store_pointer(0, eph, key);
    OM_store_pointer(1, eph, second_key);   /*  reaches the other's key  */

    OM_store_pointer(0, root_object, eph);
    OM_store_pointer(1, root_object, key);      /*  the first key is held  */
    OM_store_pointer(2, root_object, second);   /*  the second is rooted   */
    OM_collect();
    CHECK(OM_is_object(second_key));
    CHECK(OM_is_object(value));
    CHECK_EQ_INT((int) (OM_fetch_pointer(0, second) == second_key), 1);

    OM_store_pointer(0, root_object, ST_NIL);
    OM_store_pointer(1, root_object, ST_NIL);
    OM_store_pointer(2, root_object, ST_NIL);
    OM_collect();
    /*
     *  Everything made above is unreachable now, so every ephemeron among
     *  it has been mourned or swept and the queue is drained here rather
     *  than left for whatever test runs next.
     */
    {
        st_oop  taken;

        while ((taken = OM_take_mourned()) != ST_NIL)
            OM_decrease_ref(taken);     /*  the queue's count, given up  */
    }
    OM_set_root_provider(NULL);
}

/*
 *  become: swaps two identities. With an object table nothing in the heap
 *  moves and no reference is rewritten, which is what makes it a candidate
 *  for a single atomic operation once threads arrive.
 */
static void
test_become(void)
{
    st_oop  holder = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    st_oop  a      = OM_instantiate_bytes(ST_CLASS_STRING, 3);
    st_oop  b      = OM_instantiate_bytes(ST_CLASS_STRING, 3);
    char    text[16];

    OM_increase_ref(holder);
    memcpy(OM_body(a), "aaa", 3);
    memcpy(OM_body(b), "bbb", 3);
    OM_store_pointer(0, holder, a);
    OM_store_pointer(1, holder, b);

    OM_swap_identities(a, b);

    /*  The holder's fields are untouched, but they now name the other body. */
    CHECK_EQ_INT(OM_fetch_pointer(0, holder), a);
    OM_string_of(OM_fetch_pointer(0, holder), text, sizeof text);
    CHECK_EQ_STR(text, "bbb");
    OM_string_of(OM_fetch_pointer(1, holder), text, sizeof text);
    CHECK_EQ_STR(text, "aaa");

    /*  Counts belong to the identity, so they must not have moved.  */
    CHECK_EQ_INT(OM_count_bits(a), 1);
    CHECK_EQ_INT(OM_count_bits(b), 1);
}

static void
test_image_round_trip(void)
{
    const char *path = st_test_path("test-round-trip.image");
    st_oop      array;
    st_oop      text;
    char        err[256];
    char        buf[32];

    array = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    text  = OM_instantiate_bytes(ST_CLASS_STRING, 5);
    memcpy(OM_body(text), "world", 5);
    OM_store_pointer(0, array, text);
    OM_store_pointer(1, array, OM_int_oop(123456789));
    OM_store_pointer(2, array, ST_TRUE);

    /*  Reachable from a root, or the collector on load would discard it.  */
    root_object = array;
    OM_set_root_provider(provide_root);

    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
    if (err[0])
        printf("  save said: %s\n", err);

    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load said: %s\n", err);

    /*  Object pointers are table indices, so they survive verbatim.  */
    CHECK(OM_is_object(array));
    CHECK_EQ_INT(OM_fetch_pointer(1, array), OM_int_oop(123456789));
    CHECK_EQ_INT(OM_fetch_pointer(2, array), ST_TRUE);
    OM_string_of(OM_fetch_pointer(0, array), buf, sizeof buf);
    CHECK_EQ_STR(buf, "world");

    /*
     *  And the live totals mean something afterwards.
     *
     *  They are kept by the allocator and by the sweep, and the loader is
     *  neither: it fills the object table directly.  OM_init had set both to
     *  zero, so the collection at the end of the load decremented from zero
     *  and every count for the rest of the run was near 2^32 -- the GC log
     *  said "4294967182 live objects" and Smalltalk core, which is
     *  live_bytes over two, answered nonsense with it (Bugs4 MEM-4).  A
     *  loaded image has more than nothing in it and less than four billion
     *  words, which is all this has to say to catch that.
     */
    CHECK(OM_core_left() > 0);
    CHECK(OM_core_left() < 0x40000000u);

    OM_set_root_provider(NULL);
    remove(path);
}

/*
 *  The VM's own connections to the image, across a save and a reload.
 *
 *  Two of them are held in C rather than in any instance variable -- the
 *  semaphore primitive 93 installed for input and the Form primitive 102
 *  made the display -- so a format that stored only objects dropped both,
 *  and a reloaded image came back up with nothing to signal when a key or a
 *  mouse button arrived.  The events were queued and went nowhere.
 */
static void
test_vm_state_round_trip(void)
{
    const char *path = st_test_path("test-vm-state.image");
    st_oop      semaphore;
    st_oop      form;
    char        err[256];

    semaphore = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    form      = OM_instantiate_pointers(ST_CLASS_ARRAY, 4);
    st_om_vm_state[ST_VM_INPUT_SEMAPHORE] = semaphore;
    st_om_vm_state[ST_VM_DISPLAY]         = form;

    /*
     *  Reachable from a root, so the collector keeps what the slots point
     *  at.  The form used to be "held" with OM_increase_ref alone, and that
     *  holds nothing across a save: the writer collects first, and the
     *  collector rebuilds every count from the roots, so the form was
     *  swept and written as a hole -- and the slot, restored verbatim,
     *  named a free entry.  The old loader let that through and this test
     *  passed on it; the loader that checks every stored pointer (Bugs3
     *  B58) refuses it, which is the right answer for a file whose display
     *  is a hole.  In the VM the slots are roots themselves; here the
     *  semaphore is the root and carries the form.
     */
    root_object = semaphore;
    OM_set_root_provider(provide_root);
    OM_store_pointer(0, semaphore, form);

    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);

    /*  Cleared, so the values below can only have come from the file.  */
    st_om_vm_state[ST_VM_INPUT_SEMAPHORE] = ST_NIL;
    st_om_vm_state[ST_VM_DISPLAY]         = ST_NIL;

    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load said: %s\n", err);

    CHECK_EQ_INT(st_om_vm_state[ST_VM_INPUT_SEMAPHORE], semaphore);
    CHECK_EQ_INT(st_om_vm_state[ST_VM_DISPLAY], form);

    st_om_vm_state[ST_VM_INPUT_SEMAPHORE] = ST_NIL;
    st_om_vm_state[ST_VM_DISPLAY]         = ST_NIL;
    OM_set_root_provider(NULL);
    remove(path);
}

/*
 *  Running out of object table entries is a reason to collect.
 *
 *  There are two ways to run out and only one of them used to be handled: a
 *  failed calloc collected and retried, a full object table gave up.  So a
 *  long run died with every table entry in use and hundreds of millions of
 *  words of heap still free -- the desktop loop allocates a context per
 *  iteration and asks for nothing else, which is exactly the shape of
 *  program that exhausts the table first and the heap never.
 *
 *  The 16-bit memory, written from Chapter 30, had always handled both.
 *
 *  This allocates past the table's size without keeping any of it, so every
 *  entry is garbage by the time the table fills.  A collection has to happen
 *  and allocation has to carry on.
 */
static void
test_full_table_collects(void)
{
    uint32_t    before = st_om_collections;
    uint32_t    i;
    uint32_t    failures = 0;
    uint32_t    total = ST_OM_MAX_OBJECTS + (ST_OM_MAX_OBJECTS / 4);

    for (i = 0; i < total; ++i) {
        st_oop  p = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);

        if (!OM_is_object(p)) {
            ++failures;
            break;
        }
    }
    CHECK_EQ_INT(failures, 0);
    /*  And it got there by collecting, not by the table being large.  */
    CHECK(st_om_collections > before);
}

/*
 *  Bugs11 SIDE-17: a count that came to 2^32 wrapped to zero, and the
 *  release after the next increment freed an object four billion slots
 *  still named.  Four billion slots are 32 GiB, more than a test may take, so
 *  the count they would make is written into the count, and the
 *  increments and releases after it are the real ones.  The numbers are
 *  written out rather than taken from om_mt.h so that the same test runs
 *  against a memory with no ceiling: 0xC0000000 is OM_COUNT_CEILING,
 *  0x80000000 OM_COUNT_RELEASES_STOP.
 */
static st_oop   side17_root;

static void
side17_provide_root(om_visit_fn visit)
{
    visit(side17_root);
}

static void
test_bugs11_side17(void)
{
    st_oop      held = OM_instantiate_bytes(ST_CLASS_STRING, 4);
    int         alive;

    /*
     *  Two short of 2^32, then three slots more and one let go: the
     *  count wrapped to 0 at the second and stood at 1 after the third,
     *  so the release freed it.
     */
    ST_store_relaxed(OM_refcount_of(held), 0xFFFFFFFEu);
    OM_increase_ref(held);
    OM_increase_ref(held);
    OM_increase_ref(held);
    OM_decrease_ref(held);
    alive = OM_is_object(held);
    CHECK(alive);
    if (alive) {
        CHECK(OM_count_bits(held) >= 0x80000000u);
        ST_store_relaxed(OM_refcount_of(held), 1);
        OM_decrease_ref(held);
    }

    /*  Two below the ceiling: two increments count, the rest do not.  */
    held = OM_instantiate_bytes(ST_CLASS_STRING, 4);
    ST_store_relaxed(OM_refcount_of(held), 0xBFFFFFFEu);
    OM_increase_ref(held);
    OM_increase_ref(held);
    OM_increase_ref(held);
    OM_increase_ref(held);
    CHECK_EQ_INT(OM_count_bits(held), 0xC0000000u);
    OM_decrease_ref(held);
    OM_decrease_ref(held);
    OM_decrease_ref(held);
    OM_decrease_ref(held);
    CHECK_EQ_INT(OM_count_bits(held), 0xC0000000u);

    /*  Releases stop counting at the lower threshold, increments not.  */
    ST_store_relaxed(OM_refcount_of(held), 0x80000001u);
    OM_decrease_ref(held);
    CHECK_EQ_INT(OM_count_bits(held), 0x80000001u);
    OM_increase_ref(held);
    CHECK_EQ_INT(OM_count_bits(held), 0x80000002u);

    /*
     *  Only a collection makes a stuck count exact again: held from one
     *  slot of a root, it is counted 1 after one and freed by the store
     *  that lets go of it.
     */
    side17_root = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(side17_root);
    OM_store_pointer(0, side17_root, held);
    ST_store_relaxed(OM_refcount_of(held), 0xC0000000u);
    OM_set_root_provider(side17_provide_root);
    OM_collect();
    OM_set_root_provider(NULL);
    CHECK_EQ_INT(OM_count_bits(held), 1);
    OM_store_pointer(0, side17_root, ST_NIL);
    CHECK(!OM_is_object(held));
    OM_decrease_ref(side17_root);
}

/*
 *  Bugs3 B8: dropping a long chain of objects must not recurse.
 *
 *  Releasing an object released its fields, and a field that reached zero
 *  was released from inside that release -- one C frame pair per link, so
 *  a linked list of 400,000 Arrays dropped in a method took every
 *  no-worker mode down with SIGSEGV on the C stack.  The marker was
 *  already iterative, so the chain survived a collection and died on
 *  being let go.  Three million links here, ten times what killed it,
 *  built with the head held from a root so that a collection during the
 *  build keeps it, then dropped in one store.
 */
static void
test_long_chain_frees_iteratively(void)
{
    const uint32_t  links = 3000000u;
    st_oop          holder;
    st_oop          head;
    st_oop          tail;
    uint32_t        i;
    uint32_t        failures = 0;

    holder = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(holder);
    root_object = holder;
    OM_set_root_provider(provide_root);

    tail = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(0, holder, tail);
    head = tail;
    for (i = 1; i < links; ++i) {
        st_oop  link = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);

        if (!OM_is_object(link)) {
            ++failures;
            break;
        }
        OM_store_pointer(0, link, head);
        OM_store_pointer(0, holder, link);
        head = link;
    }
    CHECK_EQ_INT(failures, 0);
    CHECK(OM_is_object(head));
    CHECK(OM_is_object(tail));
    CHECK_EQ_INT(OM_count_bits(head), 1);

    /*  The drop.  Recursion would go three million frames deep here.  */
    OM_store_pointer(0, holder, ST_NIL);
    CHECK(!OM_is_object(head));
    CHECK(!OM_is_object(tail));

    OM_decrease_ref(holder);
    root_object = ST_NIL;
    OM_set_root_provider(NULL);
}

/*
 *  Read a whole file into memory, or answer NULL.
 */
static unsigned char *
slurp(const char *path, size_t *len)
{
    FILE           *f = fopen(path, "rb");
    unsigned char  *data;
    long            size;

    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    data = (unsigned char *) malloc((size_t) size + 1);
    if (!data || fread(data, 1, (size_t) size, f) != (size_t) size) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len = (size_t) size;
    return data;
}

static int
spit(const char *path, const unsigned char *data, size_t len)
{
    FILE   *f = fopen(path, "wb");
    int     ok;

    if (!f)
        return -1;
    ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok ? 0 : -1;
}

static int
file_exists(const char *path)
{
    FILE   *f = fopen(path, "rb");

    if (!f)
        return 0;
    fclose(f);
    return 1;
}

/*
 *  Bugs3 B10: a snapshot that fails leaves the previous image untouched.
 *
 *  The writer opened the target with "wb", which truncates it before the
 *  first byte of the new image is written, so a write stopped part way --
 *  here by a file-size limit, in the audit by `ulimit -f 1000', in life by
 *  a full disk or a SIGINT -- left the only copy cut off and refused at
 *  the next start.  Now it writes `<path>.tmp' and renames over the target
 *  once the whole file is on disk.  So: save a good image, make the next
 *  save fail, and the file must be byte for byte what it was, with no
 *  temporary left beside it, and must still load.
 *
 *  The image is padded with a large String so that it is comfortably
 *  bigger than the limit, and the limit is comfortably bigger than the
 *  header, so the failure is a short write in the middle rather than a
 *  refused open.  RLIMIT_FSIZE is POSIX; on Windows only the unwritable
 *  directory half of the test runs.
 */
static void
test_snapshot_never_destroys_the_old_image(void)
{
    const char     *path = st_test_path("test-atomic-save.image");
    const char     *tmp  = st_test_path("test-atomic-save.image.tmp");
    st_oop          array;
    st_oop          text;
    unsigned char  *good;
    size_t          good_len = 0;
    char            err[256];
    uint32_t        i;

    array = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    text  = OM_instantiate_bytes(ST_CLASS_STRING, 300000);
    for (i = 0; i < 300000; ++i)
        OM_store_byte(i, text, (uint8_t) ('a' + i % 26));
    OM_store_pointer(0, array, text);
    OM_store_pointer(1, array, OM_int_oop(4242));
    root_object = array;
    OM_set_root_provider(provide_root);

    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
    good = slurp(path, &good_len);
    CHECK(good != NULL);
    CHECK(good_len > 300000);
    CHECK(!file_exists(tmp));

    /*  A directory that is not there: refused, and nothing appears.  */
    CHECK_EQ_INT(OM_image_save("build/no-such-dir/x.image", err, sizeof err),
                 -1);
    CHECK(err[0] != '\0');
    printf("  save into a missing directory said: %s\n", err);
    CHECK(!file_exists("build/no-such-dir/x.image"));
    CHECK(!file_exists("build/no-such-dir/x.image.tmp"));

#ifndef _WIN32
    {
        struct rlimit   was;
        struct rlimit   small;
        int             saved;
        unsigned char  *after;
        size_t          after_len = 0;

        /*
         *  Past the limit a write fails with EFBIG -- but only if SIGXFSZ
         *  is ignored, since its default action is to kill the process,
         *  which is exactly the interruption the audit stood the limit in
         *  for and not what a test wants.
         */
        CHECK_EQ_INT(getrlimit(RLIMIT_FSIZE, &was), 0);
        signal(SIGXFSZ, SIG_IGN);
        small = was;
        small.rlim_cur = 65536;
        CHECK_EQ_INT(setrlimit(RLIMIT_FSIZE, &small), 0);
        saved = OM_image_save(path, err, sizeof err);
        CHECK_EQ_INT(setrlimit(RLIMIT_FSIZE, &was), 0);
        signal(SIGXFSZ, SIG_DFL);

        CHECK_EQ_INT(saved, -1);
        CHECK(err[0] != '\0');
        printf("  save under a 64 KB file-size limit said: %s\n", err);
        CHECK(!file_exists(tmp));
        after = slurp(path, &after_len);
        CHECK(after != NULL);
        CHECK_EQ_INT(after_len, good_len);
        CHECK(after && good && after_len == good_len
              && memcmp(after, good, good_len) == 0);
        free(after);
    }
#endif

    /*  And the untouched image still loads, with the String intact.  */
    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load said: %s\n", err);
    CHECK(OM_is_object(array));
    CHECK_EQ_INT(OM_fetch_pointer(1, array), OM_int_oop(4242));
    text = OM_fetch_pointer(0, array);
    CHECK(OM_is_object(text));
    CHECK_EQ_INT(OM_fetch_byte_length(text), 300000);
    CHECK_EQ_INT(OM_fetch_byte(299999, text), (uint8_t) ('a' + 299999 % 26));

    free(good);
    OM_set_root_provider(NULL);
    remove(path);
}

/*
 *  The two clock words (the millisecond clock and the wall clock) that
 *  follow the VM-state slots in an image of format 8 (Bugs10 SCHED-10;
 *  see image_mt.c).
 */
#define IMAGE_CLOCK_BYTES   16

/*
 *  Where object `want' begins in an image file, walking the format the
 *  writer uses: the header, then per index a present byte and, when set,
 *  class (8), size (4), flags (4), hash (4) and the body.  Answers the
 *  offset of the class word, and puts the offset of the body in *body.
 *  -1 if the index is not present.
 */
static long
find_object(const unsigned char *img, size_t len, uint32_t want, long *body)
{
    size_t      off = 8 + 4;
    uint32_t    limit;
    uint32_t    index;

    if (len < 16)
        return -1;
    limit = (uint32_t) img[off] | ((uint32_t) img[off + 1] << 8)
          | ((uint32_t) img[off + 2] << 16) | ((uint32_t) img[off + 3] << 24);
    off += 4 + ST_VM_STATE_SLOTS * 8 + IMAGE_CLOCK_BYTES;
    for (index = 1; index < limit && off < len; ++index) {
        unsigned char   present = img[off++];
        uint32_t        size;
        uint32_t        flags;
        size_t          bytes;

        if (!present)
            continue;
        if (off + 20 > len)
            return -1;
        size  = (uint32_t) img[off + 8] | ((uint32_t) img[off + 9] << 8)
              | ((uint32_t) img[off + 10] << 16)
              | ((uint32_t) img[off + 11] << 24);
        flags = (uint32_t) img[off + 12] | ((uint32_t) img[off + 13] << 8)
              | ((uint32_t) img[off + 14] << 16)
              | ((uint32_t) img[off + 15] << 24);
        bytes = (flags & ST_FMT_POINTERS) ? (size_t) size * 8
              : (flags & ST_FMT_WORDS) ? (size_t) size * 2 : size;
        if (index == want) {
            *body = (long) (off + 20);
            return (long) off;
        }
        off += 20 + bytes;
    }
    return -1;
}

static void
put_u64(unsigned char *at, uint64_t v)
{
    int     i;

    for (i = 0; i < 8; ++i)
        at[i] = (unsigned char) (v >> (8 * i));
}

/*
 *  Load a corrupted copy of a good image and say what happened.  Refused
 *  is right; loading is allowed when the damage lands somewhere harmless;
 *  a signal is the failure, and it fails the whole run rather than a
 *  check, which is the point.
 */
static int
load_copy(const char *path, const unsigned char *img, size_t len, char *err,
          size_t errlen)
{
    if (spit(path, img, len) != 0)
        return -2;
    return OM_image_load(path, err, errlen);
}

/*
 *  Bugs3 B58: a corrupt image is refused, never followed.
 *
 *  The loader took the file's word for every object pointer, and the first
 *  thing to look at one was the collector's mark: a byte flipped in the
 *  high half of a pointer field passed OM_is_object -- which narrowed the
 *  oop to 32 bits before comparing it with the table limit while OM_head
 *  indexed with all 64 -- and segfaulted in mark_visit.  A field or a class
 *  aimed at a hole in the table, or past its end, loaded and ran.
 *
 *  So, on a saved image with a known hole in it: the guard at full width;
 *  every shape of bad pointer the audit found, each refused with a message
 *  that names the object; and a few hundred random single-byte flips,
 *  which must each be refused or run and never signal.
 */
static void
test_corrupt_image_is_refused(void)
{
    const char     *path = st_test_path("test-corrupt-source.image");
    const char     *bad  = st_test_path("test-corrupt-copy.image");
    st_oop          junk;
    st_oop          array;
    st_oop          text;
    uint32_t        hole;
    uint32_t        hash_before;
    unsigned char  *good;
    unsigned char  *copy;
    size_t          len = 0;
    long            at;
    long            body = 0;
    char            err[256];
    unsigned        refused = 0;
    unsigned        loaded  = 0;
    unsigned        k;
    uint32_t        seed = 20260827u;

    /*
     *  An entry that will be a hole: allocated before the array, so its
     *  index is below the array's and survives the sweep's trimming of the
     *  table's top, and released before the save so the file records it as
     *  absent.
     */
    junk  = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    array = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    text  = OM_instantiate_bytes(ST_CLASS_STRING, 5);
    memcpy(OM_body(text), "hello", 5);
    OM_store_pointer(0, array, text);
    OM_store_pointer(1, array, OM_int_oop(77));
    OM_store_pointer(2, array, ST_TRUE);
    hole = (uint32_t) (junk >> 1);
    OM_deallocate(junk);
    CHECK(!OM_is_object(junk));
    root_object = array;
    OM_set_root_provider(provide_root);
    hash_before = OM_identity_hash(array);

    /*  The guard, at full width: the audit's exact oop.  */
    CHECK(OM_is_object(array));
    CHECK(!OM_is_object(array | ((st_oop) 1 << 40)));
    CHECK(!OM_is_object(array | ((st_oop) 1 << 33)));
    CHECK(!OM_is_object((st_oop) 1 << 63));

    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
    good = slurp(path, &len);
    CHECK(good != NULL);
    if (!good) {
        OM_set_root_provider(NULL);
        return;
    }
    copy = (unsigned char *) malloc(len);
    CHECK(copy != NULL);
    if (!copy) {
        free(good);
        OM_set_root_provider(NULL);
        return;
    }
    at = find_object(good, len, (uint32_t) (array >> 1), &body);
    CHECK(at >= 0);
    CHECK_EQ_INT(find_object(good, len, hole, &body), -1);
    body = 0;
    at = find_object(good, len, (uint32_t) (array >> 1), &body);

    /*  A field with its upper bits set: the segfault in mark_visit.  */
    memcpy(copy, good, len);
    put_u64(copy + body, text | ((st_oop) 1 << 40));
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "object") != NULL);
    printf("  upper bits set: %s\n", err);

    /*  A field aimed at the hole.  */
    memcpy(copy, good, len);
    put_u64(copy + body, (st_oop) hole << 1);
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "object") != NULL);
    printf("  field at a hole: %s\n", err);

    /*  A field aimed past the table.  */
    memcpy(copy, good, len);
    put_u64(copy + body, (st_oop) (st_om_table_limit + 5) << 1);
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "object") != NULL);

    /*  A field of zero, which is no oop at all.  */
    memcpy(copy, good, len);
    put_u64(copy + body, 0);
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "object") != NULL);

    /*  A class pointer aimed at the hole, and one with its upper bits set. */
    memcpy(copy, good, len);
    put_u64(copy + at, (st_oop) hole << 1);
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "class") != NULL);
    printf("  class at a hole: %s\n", err);
    memcpy(copy, good, len);
    put_u64(copy + at, ST_CLASS_ARRAY | ((st_oop) 1 << 45));
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "class") != NULL);

    /*  A VM-state slot with its upper bits set.  */
    memcpy(copy, good, len);
    put_u64(copy + 16 + 8 * ST_VM_DISPLAY, array | ((st_oop) 1 << 40));
    CHECK_EQ_INT(load_copy(bad, copy, len, err, sizeof err), -1);
    CHECK(strstr(err, "slot") != NULL);

    /*
     *  nil made absent: the first record is index 1, whose present byte is
     *  right after the header, and a nil has no fields to cut.
     */
    memcpy(copy, good, len);
    {
        size_t  first = 16 + 8 * ST_VM_STATE_SLOTS + IMAGE_CLOCK_BYTES;

        copy[first] = 0;
        memmove(copy + first + 1, copy + first + 21, len - first - 21);
        CHECK_EQ_INT(load_copy(bad, copy, len - 20, err, sizeof err), -1);
        CHECK(strstr(err, "guaranteed") != NULL);
        printf("  nil absent: %s\n", err);
    }

    /*  And the random flips: every outcome but a signal is allowed.  */
    for (k = 0; k < 300; ++k) {
        size_t  where;
        int     r;

        seed = seed * 1103515245u + 12345u;
        where = (size_t) (seed >> 8) % len;
        seed = seed * 1103515245u + 12345u;
        memcpy(copy, good, len);
        copy[where] ^= (unsigned char) (1u << ((seed >> 8) % 8));
        r = load_copy(bad, copy, len, err, sizeof err);
        if (r == 0)
            ++loaded;
        else
            ++refused;
    }
    printf("  300 single-byte flips: %u refused, %u loaded, no signal\n",
           refused, loaded);
    CHECK_EQ_INT(refused + loaded, 300);

    /*  The good image again, so what follows runs on a sane memory.  */
    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load said: %s\n", err);
    CHECK(OM_is_object(array));
    CHECK_EQ_INT(OM_fetch_pointer(1, array), OM_int_oop(77));
    /*
     *  Bugs3 B33: the identity hash is thirty bits wide and survives the
     *  round trip -- the audit checked that a save keeps it, and widening
     *  it must not have changed that.
     */
    CHECK_EQ_INT(OM_identity_hash(array), hash_before);
    CHECK(OM_identity_hash(array) < (1u << 30));

    free(copy);
    free(good);
    OM_set_root_provider(NULL);
    remove(path);
    remove(bad);
}

/*
 *  Bugs3 B33: the identity hash belongs to the identity, so a two-way
 *  become: -- which exchanges the bodies and leaves every reference where
 *  it was -- must leave each oop's hash where it was.  Fourteen bits hid
 *  this behind ordinary collisions; at thirty a Set that grew would have
 *  changed its own hash.
 */
static void
test_become_keeps_identity_hashes(void)
{
    st_oop      a = OM_instantiate_bytes(ST_CLASS_STRING, 1);
    st_oop      b = OM_instantiate_bytes(ST_CLASS_STRING, 1);
    uint32_t    ha = OM_identity_hash(a);
    uint32_t    hb = OM_identity_hash(b);

    CHECK(ha != hb);
    CHECK_EQ_INT(OM_swap_identities(a, b), 1);
    CHECK_EQ_INT(OM_identity_hash(a), ha);
    CHECK_EQ_INT(OM_identity_hash(b), hb);
    OM_deallocate(a);
    OM_deallocate(b);
}

/*
 *  Bugs07 OM-6: a flag bit the object's format does not define is refused
 *  at load, before the loader's own collection acts on it.
 *
 *  The loader checked the three format bits and kept every other bit the
 *  file had, and the collector's weak pass picks its objects by the WEAK
 *  bit alone and walks head->size eight-byte slots: a byte object a
 *  damaged file flagged weak was read and written past its body (a
 *  segfault on a 3 MB String in the audit's probe; here, a load that
 *  succeeded).  Each bad combination below on an object of a saved image,
 *  refused with a message naming it; and the good image, with a real weak
 *  object in it, still loads with its weakness intact.
 */
static uint32_t
get_u32(const unsigned char *at)
{
    return (uint32_t) at[0] | ((uint32_t) at[1] << 8)
         | ((uint32_t) at[2] << 16) | ((uint32_t) at[3] << 24);
}

static void
put_u32(unsigned char *at, uint32_t v)
{
    int     i;

    for (i = 0; i < 4; ++i)
        at[i] = (unsigned char) (v >> (8 * i));
}

/*  Load `good' with `object''s flags changed, and expect a refusal.  */
static void
refused_with_flags(const char *bad, const unsigned char *good,
                   unsigned char *copy, size_t len, st_oop object,
                   uint32_t (*change)(uint32_t), const char *what,
                   const char *says)
{
    long    body = 0;
    long    at   = find_object(good, len, (uint32_t) (object >> 1), &body);
    char    err[256];
    int     r;

    CHECK(at >= 0);
    if (at < 0)
        return;
    memcpy(copy, good, len);
    put_u32(copy + at + 12, change(get_u32(copy + at + 12)));
    err[0] = '\0';
    r = load_copy(bad, copy, len, err, sizeof err);
    if (r != -1 || !strstr(err, says))
        printf("  FAIL OM-6 %s: load answered %d, said \"%s\"\n", what, r,
               err);
    CHECK_EQ_INT(r, -1);
    CHECK(strstr(err, says) != NULL);
}

static uint32_t set_weak(uint32_t f)      { return f | ST_FMT_WEAK; }
static uint32_t set_ephemeron(uint32_t f) { return f | ST_FMT_EPHEMERON; }
static uint32_t set_undefined(uint32_t f) { return f | 0x1000u; }
static uint32_t set_marked(uint32_t f)    { return f | ST_FMT_MARKED; }
static uint32_t set_kept(uint32_t f)      { return f | (3u << ST_FMT_KEPT_SHIFT); }
static uint32_t set_fixed_two(uint32_t f)
{
    return f | (2u << ST_FMT_WEAK_FIXED_SHIFT);
}
static uint32_t set_fixed_nine(uint32_t f)
{
    return (f & ~ST_FMT_WEAK_FIXED_MASK) | (9u << ST_FMT_WEAK_FIXED_SHIFT);
}

static void
test_bugs7f_om(void)
{
    const char     *path = st_test_path("test-bugs7f-om-source.image");
    const char     *bad  = st_test_path("test-bugs7f-om-copy.image");
    st_oop          array;
    st_oop          text;
    st_oop          plain;
    st_oop          weak;
    st_oop          named;
    st_oop          held;
    unsigned char  *good;
    unsigned char  *copy;
    size_t          len = 0;
    char            err[256];

    printf("  Bugs07 OM-6: flag bits a format does not define\n");
    array = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    text  = OM_instantiate_bytes(ST_CLASS_STRING, 64);
    memset(OM_body(text), 'x', 64);
    plain = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    /*  Four fields, one named: a strong one and three weak ones.  */
    weak  = OM_instantiate_weak(ST_CLASS_ARRAY, 4, 1);
    named = OM_instantiate_bytes(ST_CLASS_STRING, 1);
    held  = OM_instantiate_bytes(ST_CLASS_STRING, 1);
    OM_store_pointer(0, weak, named);
    OM_store_pointer(1, weak, held);
    OM_store_pointer(0, plain, held);
    OM_store_pointer(0, array, text);
    OM_store_pointer(1, array, plain);
    OM_store_pointer(2, array, weak);
    root_object = array;
    OM_set_root_provider(provide_root);

    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
    good = slurp(path, &len);
    CHECK(good != NULL);
    copy = good ? (unsigned char *) malloc(len) : NULL;
    CHECK(copy != NULL);
    if (!good || !copy) {
        free(good);
        OM_set_root_provider(NULL);
        return;
    }

    /*  A byte object flagged weak: the audit's segfault.  */
    refused_with_flags(bad, good, copy, len, text, set_weak,
                       "weak bytes", "flag bits");
    refused_with_flags(bad, good, copy, len, text, set_ephemeron,
                       "ephemeron bytes", "flag bits");
    refused_with_flags(bad, good, copy, len, text, set_kept,
                       "reshape mark on bytes", "flag bits");
    /*  Bits no format defines, on a pointer object.  */
    refused_with_flags(bad, good, copy, len, plain, set_undefined,
                       "undefined bit", "flag bits");
    refused_with_flags(bad, good, copy, len, plain, set_marked,
                       "mark bit", "flag bits");
    /*  A fixed-field count on an object that is not weak.  */
    refused_with_flags(bad, good, copy, len, plain, set_fixed_two,
                       "fixed count without weak", "not weak");
    /*  A weak object counting more fixed fields than it has.  */
    refused_with_flags(bad, good, copy, len, weak, set_fixed_nine,
                       "fixed count past the size", "fixed fields");
    /*  Both kinds at once, which nothing allocates.  */
    refused_with_flags(bad, good, copy, len, weak, set_ephemeron,
                       "weak and ephemeron", "both weak");
    /*  The reshape mark on something that is not a context.  */
    refused_with_flags(bad, good, copy, len, plain, set_kept,
                       "reshape mark on an Array", "not a context");

    /*
     *  The good image loads, and the weak object is still weak with one
     *  named field: `named' is held by nothing else and survives the
     *  load's collection, `held' is held by `plain' and stays, and a third
     *  object stored only in a weak slot is gone after the next one.
     */
    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load said: %s\n", err);
    CHECK(OM_weak_bit(weak));
    CHECK_EQ_INT(OM_fetch_pointer(0, weak), named);
    CHECK_EQ_INT(OM_fetch_pointer(1, weak), held);
    {
        st_oop  loose = OM_instantiate_bytes(ST_CLASS_STRING, 1);

        OM_store_pointer(2, weak, loose);
        OM_collect();
        CHECK_EQ_INT(OM_fetch_pointer(2, weak), ST_NIL);
        CHECK_EQ_INT(OM_fetch_pointer(0, weak), named);
        CHECK_EQ_INT(OM_fetch_pointer(1, weak), held);
    }

    free(copy);
    free(good);

    /*
     *  Bugs07 OM-7: a weak object with 64 named fields keeps all 64
     *  strong.  The count was kept in six bits and 64 wrapped to 0, so
     *  every named field was weak and the collection below nilled both of
     *  them.  It survives a save and a load too: 64 needs bit 22, which
     *  the loader must take as part of the count (OM-6's check).
     */
    printf("  Bugs07 OM-7: 64 named fields ahead of the weak part\n");
    {
        st_oop  w64   = OM_instantiate_weak(ST_CLASS_ARRAY, 65, 64);
        st_oop  first = OM_instantiate_bytes(ST_CLASS_STRING, 1);
        st_oop  last  = OM_instantiate_bytes(ST_CLASS_STRING, 1);
        st_oop  loose = OM_instantiate_bytes(ST_CLASS_STRING, 1);
        st_oop  w255;

        CHECK(OM_is_object(w64));
        OM_store_pointer(0, w64, first);
        OM_store_pointer(63, w64, last);
        OM_store_pointer(64, w64, loose);
        OM_store_pointer(2, array, w64);
        OM_collect();
        CHECK_EQ_INT(OM_fetch_pointer(0, w64), first);
        CHECK_EQ_INT(OM_fetch_pointer(63, w64), last);
        CHECK_EQ_INT(OM_fetch_pointer(64, w64), ST_NIL);

        CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
        CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
        if (err[0])
            printf("  load said: %s\n", err);
        CHECK_EQ_INT(OM_fetch_pointer(2, array), w64);
        loose = OM_instantiate_bytes(ST_CLASS_STRING, 1);
        OM_store_pointer(64, w64, loose);
        OM_collect();
        CHECK_EQ_INT(OM_fetch_pointer(0, w64), first);
        CHECK_EQ_INT(OM_fetch_pointer(63, w64), last);
        CHECK_EQ_INT(OM_fetch_pointer(64, w64), ST_NIL);

        /*  The most the field holds, and one more, which is refused.  */
        w255 = OM_instantiate_weak(ST_CLASS_ARRAY, 256, 255);
        CHECK(OM_is_object(w255));
        if (OM_is_object(w255)) {
            st_oop  kept = OM_instantiate_bytes(ST_CLASS_STRING, 1);

            OM_store_pointer(254, w255, kept);
            OM_store_pointer(2, array, w255);
            OM_collect();
            CHECK_EQ_INT(OM_fetch_pointer(254, w255), kept);
        }
        CHECK_EQ_INT(OM_instantiate_weak(ST_CLASS_ARRAY, 300, 256),
                     ST_OOP_INVALID);
        OM_store_pointer(2, array, ST_NIL);
    }

    OM_set_root_provider(NULL);
    remove(path);
    remove(bad);
}

/*
 *  Bugs09 OM-1: SpecialSelectors and CharacterTable smaller than the
 *  interpreter reads them are refused at load.
 *
 *  The loader asked only that the two were present, so a file whose
 *  SpecialSelectors had two slots loaded and every special send read the
 *  heap past it as selectors (1,774,898 `cannot run' lines in five
 *  seconds in the audit's probe); a ten-slot CharacterTable, or a
 *  Character in it with no fields, was the same read through String>>at:
 *  and primitive 171.  Each shape below is cut out of a saved image with
 *  the rest of the file left well formed, and each is refused with a
 *  sentence naming the object; the good image still loads.
 */
static size_t
shrink_object(const unsigned char *img, size_t len, uint32_t index,
              uint32_t keep, unsigned char *out)
{
    long    body = 0;
    long    at   = find_object(img, len, index, &body);
    size_t  old;

    if (at < 0)
        return 0;
    old = (size_t) get_u32(img + at + 8) * 8;   /*  pointer slots  */
    if (keep * (size_t) 8 > old)
        return 0;
    memcpy(out, img, (size_t) body);
    put_u32(out + at + 8, keep);
    memcpy(out + body, img + body, keep * (size_t) 8);
    memcpy(out + body + keep * (size_t) 8, img + body + old,
           len - (size_t) body - old);
    return len - (old - keep * (size_t) 8);
}

static void
refused_shrunk(const char *bad, const unsigned char *good, size_t len,
               unsigned char *copy, st_oop object, uint32_t keep,
               const char *what, const char *says)
{
    size_t  n = shrink_object(good, len, (uint32_t) (object >> 1), keep, copy);
    char    err[256];
    int     r;

    CHECK(n > 0);
    if (n == 0)
        return;
    err[0] = '\0';
    r = load_copy(bad, copy, n, err, sizeof err);
    if (r != -1 || !strstr(err, says))
        printf("  FAIL OM-1 %s: load answered %d, said \"%s\"\n", what, r,
               err);
    CHECK_EQ_INT(r, -1);
    CHECK(strstr(err, says) != NULL);
}

static void
test_bugs9_om1(void)
{
    const char     *path = st_test_path("test-bugs9-om1-source.image");
    const char     *bad  = st_test_path("test-bugs9-om1-copy.image");
    st_oop          letter = OM_fetch_pointer(65, ST_CHARACTER_TABLE);
    unsigned char  *good;
    unsigned char  *copy;
    size_t          len = 0;
    char            err[256];

    printf("  Bugs09 OM-1: SpecialSelectors and CharacterTable too small\n");
    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
    good = slurp(path, &len);
    copy = good ? (unsigned char *) malloc(len) : NULL;
    CHECK(good != NULL && copy != NULL);
    if (!good || !copy) {
        free(good);
        return;
    }
    refused_shrunk(bad, good, len, copy, ST_SPECIAL_SELECTORS, 2,
                   "two special selectors", "SpecialSelectors (object 24) "
                   "has 2 slots");
    refused_shrunk(bad, good, len, copy, ST_SPECIAL_SELECTORS, 63,
                   "63 special selectors", "has 63 slots");
    refused_shrunk(bad, good, len, copy, ST_CHARACTER_TABLE, 10,
                   "ten characters", "CharacterTable (object 25) has 10");
    refused_shrunk(bad, good, len, copy, letter, 0,
                   "a Character with no fields", "entry 65 is not a "
                   "Character");
    /*  An argument count that is not a SmallInteger.  */
    {
        long    body = 0;
        long    at   = find_object(good, len,
                                   (uint32_t) (ST_SPECIAL_SELECTORS >> 1),
                                   &body);
        int     r;

        CHECK(at >= 0);
        memcpy(copy, good, len);
        if (at >= 0) {
            put_u32(copy + body + 8 * 5, (uint32_t) ST_NIL);
            put_u32(copy + body + 8 * 5 + 4, 0);
        }
        err[0] = '\0';
        r = load_copy(bad, copy, len, err, sizeof err);
        CHECK_EQ_INT(r, -1);
        CHECK(strstr(err, "slot 5 is not a SmallInteger") != NULL);
    }
    err[0] = '\0';
    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load said: %s\n", err);
    CHECK_EQ_INT(OM_fetch_word_length(ST_SPECIAL_SELECTORS), 64);
    CHECK_EQ_INT(OM_fetch_word_length(ST_CHARACTER_TABLE), 256);
    free(copy);
    free(good);
    remove(path);
    remove(bad);
}

/*
 *  Bugs07 OM-8: growing the table leaves both arrays where they are, while
 *  a thread that is not a worker counts through them.
 *
 *  Growth was a realloc of st_om_refcounts and st_om_table at a safepoint,
 *  and a safepoint parks workers only: the delay timer and the network
 *  thread count Semaphores on every delivery without being parked, so an
 *  add that loaded the old pointer before the realloc wrote into a freed
 *  block, or was lost while the block was copied.  Here a second thread
 *  does what the timer does -- one up and one down on an object's count,
 *  over and over -- while this one grows the table to four times its
 *  size.  Afterwards the arrays are at the same addresses, every add and
 *  every subtract has landed (the count is back where it started), and
 *  the new top of the table reads as empty.
 */
static st_oop           counted;
static st_atomic_int    counting_stop;
static st_atomic_int    counting_rounds;

static void
count_like_the_timer(void *arg)
{
    (void) arg;
    while (!ST_load_acquire(&counting_stop)) {
        OM_increase_ref(counted);
        OM_decrease_ref(counted);
        ST_fetch_add_relaxed(&counting_rounds, 1);
    }
}

static void
test_bugs7f_om8(void)
{
    st_atomic_ptr  *table  = st_om_table;
    st_atomic_uint *counts = st_om_refcounts;
    uint32_t        size   = st_om_table_size;
    uint32_t        before;
    st_thread       thread;
    int             started;

    printf("  Bugs07 OM-8: the table grows in place\n");
    counted = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(counted);
    OM_increase_ref(counted);
    before = OM_count_bits(counted);
    ST_store_seq(&counting_stop, 0);
    ST_store_seq(&counting_rounds, 0);
    started = ST_thread_create(&thread, count_like_the_timer, NULL) == 0;
    CHECK(started);
    while (started && ST_load_relaxed(&counting_rounds) < 1000)
        ST_thread_yield();
    CHECK(OM_grow_table_to(size * 2));
    CHECK(OM_grow_table_to(size * 4));
    if (started) {
        int     at_growth = ST_load_relaxed(&counting_rounds);

        while (ST_load_relaxed(&counting_rounds) < at_growth + 1000)
            ST_thread_yield();
        ST_store_seq(&counting_stop, 1);
        ST_thread_join(thread);
    }
    CHECK(st_om_table == table);
    CHECK(st_om_refcounts == counts);
    CHECK(st_om_table_size >= size * 4);
    CHECK_EQ_INT(OM_count_bits(counted), before);
    CHECK(OM_table_get(st_om_table_size - 1) == NULL);
    CHECK_EQ_INT(ST_load_relaxed(&st_om_refcounts[st_om_table_size - 1]), 0);
    printf("  grown from %u to %u entries, %d rounds counted alongside\n",
           size, st_om_table_size, ST_load_relaxed(&counting_rounds));
    OM_decrease_ref(counted);
    OM_decrease_ref(counted);
}

/*
 *  Bugs07 X-1, the half this memory can see: the delay timer hands the
 *  count it delivers with to the async queue, so with the queue full it
 *  has nowhere to put it and waits, instead of giving the count back and
 *  dropping the signal -- a dropped TimingSemaphore signal is every Delay
 *  in the image asleep for ever.  (The other half, that the timer thread
 *  changes no count at all, is test_om_bb's: it is the Blue Book memory
 *  whose counts are not atomic.)  Here: the queue filled, the timer fired
 *  at a Semaphore-shaped object, and thirty milliseconds later the timer
 *  is still delivering and the object still has the timer's count; then a
 *  stop gives that count back.  Before, the signal was dropped at once:
 *  nothing pending and the count already returned.
 */
static void
test_bugs7f_om_timer(void)
{
    st_oop      filler = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    st_oop      timed  = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    unsigned    before;
    int         i;
    int         queued = 0;

    printf("  Bugs07 X-1: a full queue does not drop the timer's signal\n");
    OM_increase_ref(filler);
    OM_increase_ref(timed);
    SCHED_reset();
    for (i = 0; i < 1024; ++i)
        queued += SCHED_asynchronous_signal(filler);
    CHECK_EQ_INT(queued, 1024);
    CHECK_EQ_INT(SCHED_asynchronous_signal(filler), 0);
    before = OM_count_bits(timed);
    SCHED_signal_at_ms(timed, ST_time_ms_clock());
    ST_sleep_ns(INT64_C(30000000));
    CHECK(SCHED_timer_pending());
    CHECK_EQ_INT(OM_count_bits(timed), before + 1);
    SCHED_timer_stop();
    CHECK(!SCHED_timer_pending());
    CHECK_EQ_INT(OM_count_bits(timed), before);
    SCHED_reset();
    CHECK_EQ_INT(OM_count_bits(filler), 1);
    OM_decrease_ref(filler);
    OM_decrease_ref(timed);
}

/*
 *  Bugs08 KERNA-14: a collection when the bytes left for the collector pass
 *  a bound, not only when the object table must grow.
 *
 *  Objects here are made into a cycle by naming themselves in their first
 *  slot, which no count ever frees, or dropped by their count the moment
 *  they are made.  256 cycles of a megabyte are 256 MB of garbage in 256
 *  table entries: the table's bound is 131,072 entries, so nothing
 *  collected, and a program whose garbage was large objects grew until it
 *  was killed.  The same 256 MB dropped by count, in 4,096 objects of 64
 *  KB, is the steady state, which must still never collect.  Each is run
 *  on this thread, which has no magazine and counts its bytes under the
 *  table lock, and on two workers, which count them per worker.
 *
 *  The steady objects are 64 KB rather than a megabyte because of the
 *  workers: there a count that reaches zero retires the object and the
 *  epoch frees it a few dozen retirements later, and a few dozen
 *  megabytes a worker waiting for their epoch are memory held, which the
 *  byte bound rightly collects.
 */
#define KERNA14_BIG     (1u << 17)          /*  slots: a megabyte  */
#define KERNA14_SMALL   (1u << 13)          /*  slots: 64 KB  */

static uint32_t kerna14_count;
static uint32_t kerna14_slots;
static int      kerna14_cycles;

static void
kerna14_allocate(void)
{
    uint32_t    i;

    for (i = 0; i < kerna14_count; ++i) {
        st_oop  p;

        /*  What the interpreter does between two sends.  */
        WORKER_poll();
        OM_epoch_step();
        p = OM_instantiate_pointers(ST_CLASS_ARRAY, kerna14_slots);
        if (!OM_is_object(p))
            continue;
        if (kerna14_cycles)
            OM_store_pointer(0, p, p);
        else {
            OM_increase_ref(p);
            OM_decrease_ref(p);
        }
    }
}

static void
kerna14_worker(st_worker *self, void *user)
{
    (void) self;
    (void) user;
    kerna14_allocate();
}

/*  How many collections 256 MB of one kind or the other brought.  */
static uint32_t
kerna14_collections(int cycles, int on_workers)
{
    uint32_t    before;

    kerna14_cycles = cycles;
    kerna14_slots  = cycles ? KERNA14_BIG : KERNA14_SMALL;
    kerna14_count  = (256u << 20) / (kerna14_slots * (uint32_t) sizeof(st_oop))
                   / (on_workers ? 2u : 1u);
    (void) OM_collect();                /*  from a known start  */
    before = st_om_collections;
    if (on_workers) {
        CHECK_EQ_INT(WORKER_start(2, kerna14_worker, NULL), 0);
        WORKER_stop();
    } else
        kerna14_allocate();
    return st_om_collections - before;
}

/*
 *  Bugs08 INTERP-1, the collector's half.  The mark walks a context's slots
 *  only as far as its stack pointer, and narrowed the pointer to 32 bits to
 *  do it: an sp of 2^32 became 0 and the walk stopped at the temporaries,
 *  so an object held only in a slot above them -- one the image can still
 *  read with instVarAt: -- was reclaimed while the slot still named it.
 *  An sp past the context's end means every slot, as one of 2^32 - 1 did.
 */
static void
test_bugs8_om(void)
{
    st_oop      held;

    printf("  Bugs08 INTERP-1: an sp of 2^32 does not hide a context's slots\n");
    root_object = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                          OM_CTX_TEMP_FRAME_START + 8);
    OM_increase_ref(root_object);
    OM_set_root_provider(provide_root);
    OM_store_pointer(OM_CTX_SP_FIELD, root_object,
                     OM_int_oop((st_int) INT64_C(4294967296)));
    held = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_store_pointer(OM_CTX_TEMP_FRAME_START + 4, root_object, held);
    OM_collect();
    CHECK(OM_is_object(held));
    CHECK(OM_fetch_pointer(OM_CTX_TEMP_FRAME_START + 4, root_object) == held);
    OM_set_root_provider(NULL);
    OM_decrease_ref(root_object);

    printf("  Bugs08 KERNA-14: large garbage brings a collection, and only that\n");
    {
        uint32_t    steady  = kerna14_collections(0, 0);
        uint32_t    cycles  = kerna14_collections(1, 0);
        uint32_t    wsteady = kerna14_collections(0, 1);
        uint32_t    wcycles = kerna14_collections(1, 1);

        printf("    256 MB through: %u and %u collections dropped by count,"
               " %u and %u left in cycles\n", steady, wsteady, cycles,
               wcycles);
        CHECK_EQ_INT(steady, 0);
        CHECK_EQ_INT(wsteady, 0);
        CHECK(cycles >= 2);
        CHECK(wcycles >= 2);
    }
}

/*
 *  Bugs08 OM-4.  The next collection was set at twice the table's limit,
 *  a high-water mark that comes down only past trailing free entries, and
 *  not at twice what survived.  A program that keeps only the newest of
 *  the cycles it makes has that one object at the top of the table at
 *  every collection, so the limit stayed where the garbage had pushed it
 *  and the bound doubled each time: collections at 128K, 256K, 512K and
 *  1M entries, four in two million allocations, and the table's limit a
 *  million entries up to hold one live object.  From what survived, the
 *  bound stays at the floor and the free entries below the limit are used
 *  before any fresh one: a collection each time they run out, 15 of them,
 *  and the limit at the floor.
 */
static void
test_bugs8_om4(void)
{
    uint32_t    before;
    uint32_t    collections;
    uint32_t    i;

    printf("  Bugs08 OM-4: one survivor at the top does not double the bound\n");
    root_object = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(root_object);
    OM_set_root_provider(provide_root);
    (void) OM_collect();                /*  from a known start  */
    before = st_om_collections;
    for (i = 0; i < 2000000u; ++i) {
        st_oop  p = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);

        if (!OM_is_object(p))
            break;
        OM_store_pointer(0, p, p);      /*  a cycle: only a collection  */
        OM_store_pointer(0, root_object, p);    /*  the newest is kept  */
    }
    collections = st_om_collections - before;
    printf("    2,000,000 cycles, the newest kept: %u collections, the table's"
           " limit %u\n", collections, (unsigned) st_om_table_limit);
    CHECK_EQ_INT(i, 2000000u);
    CHECK(collections >= 10);
    CHECK(st_om_table_limit < 3u * 131072u);
    OM_set_root_provider(NULL);
    OM_decrease_ref(root_object);
    (void) OM_collect();
}

#if defined(__linux__) && !(defined(__SANITIZE_THREAD__) \
 || defined(__SANITIZE_ADDRESS__) || (defined(__has_feature) \
 && (__has_feature(thread_sanitizer) || __has_feature(address_sanitizer))))
#define OM3_ADDRESS_SPACE_TEST  1
#include <unistd.h>

/*  The process's address space in bytes, what RLIMIT_AS is held to.  */
static size_t
address_space_in_use(void)
{
    FILE           *f = fopen("/proc/self/statm", "r");
    unsigned long   pages = 0;

    if (!f)
        return 0;
    if (fscanf(f, "%lu", &pages) != 1)
        pages = 0;
    fclose(f);
    return (size_t) pages * (size_t) sysconf(_SC_PAGESIZE);
}

/*
 *  Bugs08 OM-3.  Address space held 64 MB over what the process has, the
 *  table's limit above 300,000 so that the collector's arrays are megabytes
 *  (they were malloc'd at every collection), and filled with 1 MB bodies
 *  each held by a three-slot Array that names itself, until an allocation
 *  is refused.  Then dropped: cyclic garbage, which only a collection
 *  frees.  The collection could not have its arrays, answered 0, and the
 *  next 1 MB allocation was refused with sixty of them dead.  Kept from
 *  the collection before, the arrays need nothing, the cycles are freed,
 *  and the allocation is served.
 */
static void
om3_collects_with_the_heap_full(void)
{
    struct rlimit   was;
    struct rlimit   tight;
    st_oop          big;
    st_oop          top = ST_NIL;
    st_oop          body;
    uint32_t        held = 0;
    uint32_t        before;
    uint32_t        i;
    size_t          used;

    printf("  Bugs08 OM-3: a collection runs with the C heap full\n");
    root_object = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    OM_increase_ref(root_object);
    OM_set_root_provider(provide_root);
    big = OM_instantiate_pointers(ST_CLASS_ARRAY, 300000);
    OM_store_pointer(0, root_object, big);
    for (i = 0; i < 300000u; ++i) {
        top = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
        OM_store_pointer(i, big, top);
    }
    OM_store_pointer(1, root_object, top);      /*  the limit stays up  */
    OM_store_pointer(0, root_object, ST_NIL);
    (void) OM_collect();
    CHECK(st_om_table_limit > 300000u);

    used = address_space_in_use();
    CHECK(used > 0);
    CHECK_EQ_INT(getrlimit(RLIMIT_AS, &was), 0);
    tight = was;
    tight.rlim_cur = (rlim_t) (used + ((size_t) 64 << 20));
    if (used == 0 || (was.rlim_cur != RLIM_INFINITY
                       && was.rlim_cur < tight.rlim_cur)
     || setrlimit(RLIMIT_AS, &tight) != 0) {
        printf("    (no address-space limit to work under; skipped)\n");
    } else {
        for (;;) {
            st_oop  holder = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);

            if (!OM_is_object(holder))
                break;
            OM_store_pointer(0, holder, holder);
            OM_store_pointer(1, holder, OM_fetch_pointer(0, root_object));
            OM_store_pointer(0, root_object, holder);
            body = OM_instantiate_bytes(ST_CLASS_STRING, 1u << 20);
            if (!OM_is_object(body))
                break;
            OM_store_pointer(2, holder, body);
            ++held;
        }
        OM_store_pointer(0, root_object, ST_NIL);   /*  all cycles now  */
        before = st_om_collections;
        (void) OM_collect();
        body = OM_instantiate_bytes(ST_CLASS_STRING, 1u << 20);
        CHECK_EQ_INT(setrlimit(RLIMIT_AS, &was), 0);
        printf("    %u bodies of 1 MB filled the address space; dropped,"
               " %u collection(s) ran, and one more 1 MB body was %s\n",
               held, st_om_collections - before,
               OM_is_object(body) ? "served" : "refused");
        CHECK(held >= 8);
        CHECK(st_om_collections > before);
        CHECK(OM_is_object(body));
    }
    OM_set_root_provider(NULL);
    OM_store_pointer(0, root_object, ST_NIL);
    OM_store_pointer(1, root_object, ST_NIL);
    OM_decrease_ref(root_object);
    (void) OM_collect();
}
#endif

/*
 *  Bugs08 OM-5.  Eight workers making one-object cycles find the free
 *  chain dry at the threshold within microseconds of each other, and each
 *  asked for a whole collection of its own: the first freed the 128K
 *  entries and the rest, served one after another, walked the table to
 *  free the few made since.  A collection that finds another finished
 *  since its caller was refused is not made, so every collection frees
 *  about a threshold's worth.
 */
#define OM5_WORKERS     8u
#define OM5_EACH        400000u

static void
om5_worker(st_worker *self, void *user)
{
    uint32_t    i;

    (void) self;
    (void) user;
    for (i = 0; i < OM5_EACH; ++i) {
        st_oop  p;

        WORKER_poll();
        OM_epoch_step();
        p = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
        if (OM_is_object(p))
            OM_store_pointer(0, p, p);
    }
}

static void
om5_one_collection_per_crossing(void)
{
    uint32_t    collections;
    uint32_t    freed;

    printf("  Bugs08 OM-5: a herd of refused workers collects once\n");
    (void) OM_collect();                /*  from a known start  */
    collections = st_om_collections;
    freed       = st_om_reclaimed;
    CHECK_EQ_INT(WORKER_start(OM5_WORKERS, om5_worker, NULL), 0);
    WORKER_stop();
    collections = st_om_collections - collections;
    freed       = st_om_reclaimed - freed;
    printf("    %u workers, %u cycles: %u collections freeing %u, %u a"
           " collection\n", OM5_WORKERS, OM5_WORKERS * OM5_EACH, collections,
           freed, collections ? freed / collections : 0);
    CHECK(collections > 0);
    /*
     *  A threshold's worth is 128K entries less what is alive (a few
     *  thousand here); one collection in two for nothing halves it.
     */
    CHECK(collections > 0 && freed / collections > 100000u);
    (void) OM_collect();
}

/*  OM-10: one instance made and dropped on a worker, so retired.  */
static st_oop   om10_class;

static void
om10_worker(st_worker *self, void *user)
{
    st_oop  p;

    (void) self;
    (void) user;
    p = OM_instantiate_pointers(om10_class, 0);
    OM_increase_ref(p);
    OM_decrease_ref(p);
}

/*
 *  OM-14: four 4 MB Strings made and dropped on a worker, which then runs
 *  its epoch a few times, as its interpreter would every 1,024 bytecodes;
 *  how many of the four are free afterwards, before any collection.
 */
#define OM14_BIG    4u
static unsigned om14_freed;

static void
om14_worker(st_worker *self, void *user)
{
    st_oop      big[OM14_BIG];
    unsigned    i;

    (void) self;
    (void) user;
    for (i = 0; i < OM14_BIG; ++i) {
        big[i] = OM_instantiate_bytes(ST_CLASS_STRING, 4u << 20);
        OM_increase_ref(big[i]);
    }
    for (i = 0; i < OM14_BIG; ++i)
        OM_decrease_ref(big[i]);            /*  retired  */
    for (i = 0; i < 8; ++i)
        OM_epoch_step();
    om14_freed = 0;
    for (i = 0; i < OM14_BIG; ++i)
        if (!OM_is_object(big[i]))
            ++om14_freed;
}

/*
 *  OM-17: an object dropped, stored again and dropped again on a worker,
 *  one epoch apart, so retired into two buckets.  What the release of the
 *  first bucket leaves, and whether an object made after it survives the
 *  release of the second.
 */
static int  om17_kept_after_first;
static int  om17_new_survives;
static int  om17_freed_after_last;

/*
 *  A worker moves the epoch on only once it has retired enough to be worth
 *  it (ADVANCE_SCAN_MIN in om_mt.c), so each step here is given that many
 *  small objects to retire first, and then moves it by exactly one.
 */
static void
om17_step(void)
{
    unsigned    i;

    for (i = 0; i < 64; ++i) {
        st_oop  filler = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);

        OM_increase_ref(filler);
        OM_decrease_ref(filler);
    }
    OM_epoch_step();
}

static void
om17_worker(st_worker *self, void *user)
{
    st_oop      holder;
    st_oop      p;
    st_oop      q;
    unsigned    i;

    (void) self;
    (void) user;
    holder = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(holder);
    p = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    /*
     *  Settled: after a step this worker has published the epoch before
     *  the current one, G, so the next step enters G and moves it to G + 1.
     */
    for (i = 0; i < 3; ++i)
        om17_step();
    OM_store_pointer(0, holder, p);
    OM_store_pointer(0, holder, ST_NIL);        /*  retired, at G  */
    om17_step();                                /*  G + 1  */
    OM_store_pointer(0, holder, p);             /*  stored again  */
    OM_store_pointer(0, holder, ST_NIL);        /*  retired, at G + 1  */
    om17_step();                                /*  G + 2  */
    om17_step();                                /*  the bucket of G  */
    om17_kept_after_first = OM_is_object(p);
    q = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    om17_step();                                /*  the bucket of G + 1  */
    om17_new_survives = OM_is_object(q)
                     && OM_fetch_class(q) == ST_CLASS_ARRAY;
    om17_freed_after_last = q != p && !OM_is_object(p);
    OM_store_pointer(0, holder, q);
    OM_decrease_ref(holder);
}

/*  Set, or with NULL remove, an environment variable OM_init reads.  */
static void
set_env(const char *name, const char *value)
{
#ifdef _WIN32
    (void) _putenv_s(name, value ? value : "");
#else
    if (value)
        (void) setenv(name, value, 1);
    else
        (void) unsetenv(name);
#endif
}

/*
 *  Bugs08, the object memory's lows (group 1a).
 *
 *  OM-2.  A handled OutOfMemory leaves what its handler kept above the
 *  ceiling, and the limit with it, which is an ordinary resting state;
 *  the snapshot wrote that limit and the loader grew the table only as
 *  far as the ceiling, so the VM refused the image it had just written:
 *  `cannot grow the object table to 1048667' under ST_MAX_OBJECTS=1048576.
 *  Here the limit is pushed past 300,000 with one object kept at the top,
 *  saved, and loaded under a ceiling of 262,144: it loads, the survivor
 *  is there, and the ceiling is still 262,144.  A limit past even the
 *  reservation (the ceiling and its sixteen lifts) is refused with a
 *  message naming ST_MAX_OBJECTS.
 */
static void
test_bugs8l_om(void)
{
    const char     *path = st_test_path("test-bugs8l-om2.image");
    const char     *bad  = st_test_path("test-bugs8l-om2-bad.image");
    st_oop          big;
    st_oop          top = ST_NIL;
    st_oop          fresh;
    unsigned char  *img;
    size_t          len = 0;
    char            err[256];
    uint32_t        i;
    int             r;

    printf("  Bugs08 OM-2: an image whose limit is above the ceiling loads\n");
    root_object = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    OM_increase_ref(root_object);
    OM_set_root_provider(provide_root);
    big = OM_instantiate_pointers(ST_CLASS_ARRAY, 300000);
    OM_store_pointer(0, root_object, big);
    for (i = 0; i < 300000u; ++i) {
        top = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
        OM_store_pointer(i, big, top);
    }
    OM_store_pointer(0, top, OM_int_oop(4242));
    OM_store_pointer(0, root_object, top);      /*  the rest let go  */
    (void) OM_collect();
    CHECK(st_om_table_limit > 300000u);
    err[0] = '\0';
    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);

    set_env("ST_MAX_OBJECTS", "262144");
    err[0] = '\0';
    r = OM_image_load(path, err, sizeof err);
    if (r != 0)
        printf("  FAIL OM-2: under a ceiling of 262144 the load said \"%s\"\n",
               err);
    CHECK_EQ_INT(r, 0);
    if (r == 0) {
        CHECK_EQ_INT(st_om_table_max, 262144u);
        CHECK(st_om_table_limit > st_om_table_max);
        CHECK(OM_is_object(top));
        CHECK(OM_fetch_pointer(0, root_object) == top);
        CHECK_EQ_INT(OM_fetch_pointer(0, top), OM_int_oop(4242));
        /*  The free entries below the limit are handed out as ever.  */
        fresh = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
        CHECK(OM_is_object(fresh));
        if (OM_is_object(fresh))
            OM_decrease_ref(fresh);
    }

    /*  Past the reservation: refused, and the message says what to set.  */
    img = slurp(path, &len);
    CHECK(img != NULL && len > 16);
    if (img && len > 16) {
        put_u32(img + 12, 2000000u);
        err[0] = '\0';
        r = load_copy(bad, img, len, err, sizeof err);
        CHECK_EQ_INT(r, -1);
        CHECK(strstr(err, "ST_MAX_OBJECTS") != NULL);
        if (!strstr(err, "ST_MAX_OBJECTS"))
            printf("  FAIL OM-2: a limit of 2000000 under 262144 said \"%s\"\n",
                   err);
        free(img);
    }
    remove(bad);

    /*  Back to the default ceiling for what follows.  */
    set_env("ST_MAX_OBJECTS", NULL);
    err[0] = '\0';
    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    CHECK_EQ_INT(st_om_table_max, ST_OM_MAX_OBJECTS_CEILING);
    remove(path);
    OM_set_root_provider(NULL);
    OM_store_pointer(0, root_object, ST_NIL);
    OM_decrease_ref(root_object);
    (void) OM_collect();

#ifdef OM3_ADDRESS_SPACE_TEST
    om3_collects_with_the_heap_full();
#endif
    om5_one_collection_per_crossing();

    /*
     *  OM-10.  someInstance and nextInstance answered an object the table
     *  walk found and counted it only when the primitive pushed it, after
     *  the safepoint had let the other workers go: an instance retired
     *  with a zero count could be freed by its worker's epoch in between
     *  and the entry handed to some other object.  The count is taken
     *  where the object is found now, and the caller owns it.  Here the
     *  instance has one count of its own and comes back with two (before:
     *  one); one made and dropped on a worker -- retired, its count zero --
     *  comes back resurrected, with one (before: zero).
     */
    printf("  Bugs08 OM-10: an instance is counted where the walk finds it\n");
    {
        st_oop  cls  = OM_instantiate_pointers(ST_CLASS_ARRAY, 0);
        st_oop  one;
        st_oop  found;

        OM_increase_ref(cls);
        one = OM_instantiate_pointers(cls, 0);
        OM_increase_ref(one);
        found = OM_next_instance_after(ST_OOP_INVALID, cls);
        CHECK(found == one);
        CHECK_EQ_INT(OM_count_bits(one), 2);
        if (found == one)
            OM_decrease_ref(found);
        CHECK(OM_next_instance_after(one, cls) == ST_OOP_INVALID);
        CHECK_EQ_INT(OM_count_bits(one), 1);
        OM_decrease_ref(one);
        om10_class = cls;
        CHECK_EQ_INT(WORKER_start(1, om10_worker, NULL), 0);
        WORKER_stop();
        found = OM_next_instance_after(ST_OOP_INVALID, cls);
        CHECK(OM_is_object(found));
        if (OM_is_object(found)) {
            CHECK_EQ_INT(OM_count_bits(found), 1);
            OM_decrease_ref(found);
        }
        OM_decrease_ref(cls);
        (void) OM_collect();
    }

    /*
     *  OM-14.  A worker's retired objects were released only once the
     *  epoch moved, and a worker tried to move it only once it had retired
     *  32 objects: four dropped 4 MB Strings were four objects, and their
     *  16 MB waited for more drops or the next collection.  The bytes count
     *  now beside the objects.  Before: none of the four free.
     */
    printf("  Bugs08 OM-14: a few large retired objects are released\n");
    om14_freed = 0;
    CHECK_EQ_INT(WORKER_start(1, om14_worker, NULL), 0);
    WORKER_stop();
    CHECK_EQ_INT(om14_freed, OM14_BIG);
    (void) OM_collect();

    /*
     *  OM-17.  An object retired twice, into the buckets of two epochs,
     *  was freed by the first of them on its count, zero again by then,
     *  while the second retirement's epochs had not passed; and the second
     *  then freed the object made since in the same entry.  Freed now by
     *  the release of its last retirement only.  Before: freed after the
     *  first bucket, and the new object freed under the worker holding it.
     */
    printf("  Bugs08 OM-17: an object retired twice is freed by its last "
           "retirement only\n");
    CHECK_EQ_INT(WORKER_start(1, om17_worker, NULL), 0);
    WORKER_stop();
    CHECK(om17_kept_after_first);
    CHECK(om17_new_survives);
    CHECK(om17_freed_after_last);
    (void) OM_collect();
}

int
main(void)
{
    int status;

    ST_TEST_BEGIN("64-bit object memory");

    test_small_integers();

    CHECK_EQ_INT(OM_init(), 0);
    build_fixed_objects();
    test_formats();
    test_reference_counting();
    test_collects_cycles();
    test_a_count_from_another_thread_does_not_hide_a_waiter();
    test_ephemerons();
    test_become();
    test_become_keeps_identity_hashes();
    test_image_round_trip();
    test_vm_state_round_trip();
    test_long_chain_frees_iteratively();
    test_snapshot_never_destroys_the_old_image();
    test_corrupt_image_is_refused();
    test_bugs7f_om();
    test_bugs9_om1();
    test_bugs7f_om8();
    test_bugs7f_om_timer();
    test_bugs8_om();
    test_bugs8_om4();
    test_bugs8l_om();
    test_full_table_collects();
    test_bugs11_side17();

    printf("  table holds %u entries, %u free\n", st_om_table_limit,
           OM_oops_left());
    status = ST_TEST_END();
    OM_shutdown();
    return status;
}

#else   /*  not ST_OM_MT  */

int
main(void)
{
    printf("skipped: this suite validates the 64-bit object memory\n");
    return 0;
}

#endif
