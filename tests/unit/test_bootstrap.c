/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The Phase 5 gate: build an image from source text and run it.
 *
 *  Every Smalltalk-80 image in existence descends by mutation from the one
 *  Xerox shipped in 1983.  This one does not: it is built here, from the
 *  kernel sources in kernel/, by the compiler in src/compiler.  Nothing of
 *  Xerox's is in it.
 *
 *  The check that matters is not that the bootstrap completes -- it is that
 *  the image it produces computes.  So these evaluate expressions in it and
 *  compare answers.  A wrong field layout, a mis-encoded bytecode or a
 *  broken method dictionary all show up as an arithmetic error.
 */

#include "st_test.h"

#ifdef ST_OM_MT

#include "om.h"
#include "interp.h"
#include "compiler.h"
#include "bootstrap.h"
#include "st_sched.h"

#include <stdio.h>
#include <string.h>

#define KERNEL  "kernel/Kernel.st"

static int  built;

/*
 *  Bugs08 KERNB-17: five Tonel classes built with the kernel, for
 *  test_weak_shape_is_inherited -- a weak class and an ephemeron class,
 *  a subclass of each with no #type, and a subclass of the weak one that
 *  declares a strong variable shape of its own.
 */
static const struct { const char *file; const char *text; } shapes[] = {
    { "KbW.class.st",
      "Class { #name : 'KbW', #superclass : 'Object', #type : 'weak' }\n" },
    { "KbWS.class.st",
      "Class { #name : 'KbWS', #superclass : 'KbW' }\n" },
    { "KbWV.class.st",
      "Class { #name : 'KbWV', #superclass : 'KbW', #type : 'variable' }\n" },
    { "KbE.class.st",
      "Class { #name : 'KbE', #superclass : 'Object', #instVars : [ 'key' ],"
      " #type : 'ephemeron' }\n" },
    { "KbES.class.st",
      "Class { #name : 'KbES', #superclass : 'KbE' }\n" }
};
#define SHAPES  (sizeof shapes / sizeof shapes[0])

static int
build_once(void)
{
    static const char  *paths[1 + SHAPES] = { KERNEL };
    st_bootstrap_result res;
    unsigned            count = 1;
    unsigned            i;

    for (i = 0; i < SHAPES; ++i) {
        const char *path = st_test_path(shapes[i].file);
        FILE       *f = fopen(path, "w");

        if (f) {
            fputs(shapes[i].text, f);
            fclose(f);
            paths[count++] = path;
        }
    }
    if (BOOT_build(paths, count, &res) != 0) {
        printf("  bootstrap failed: %s\n", res.error);
        /*  A failed suite under make, which sets ST2026_BIN (Bugs6 DOCS-8).  */
        if (getenv("ST2026_BIN")) {
            ++st_test_checks;
            ++st_test_failures;
        }
        return 0;
    }
    printf("  %u classes, %u methods, %u symbols\n", res.classes_created,
           res.methods_compiled, res.symbols_interned);
    CHECK(res.classes_created >= 30);
    CHECK(res.methods_compiled >= 50);
    built = 1;
    return 1;
}

/*
 *  Evaluate an expression the way the driver does: compile it as a method
 *  body, stand up a context whose sender is nil, and run.  A return with no
 *  sender keeps its answer in st_vm.return_value.
 */
static st_oop
evaluate(const char *expression)
{
    st_compile_context  ctx;
    st_compile_result   res;
    char                source[1024];
    st_oop              context;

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

    /*
     *  An expression with a caret in it is already a method body, temporary
     *  declarations and all, so it is used as written.  Anything else is a
     *  single expression whose value is wanted.
     */
    if (strchr(expression, '^'))
        snprintf(source, sizeof source, "doIt %s", expression);
    else
        snprintf(source, sizeof source, "doIt ^%s", expression);
    if (COMPILE_method(source, &ctx, &res) != 0) {
        printf("  cannot compile \"%s\": %s\n", expression, res.error);
        return ST_OOP_INVALID;
    }
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT, 32);
    if (!OM_is_object(context))
        return ST_OOP_INVALID;
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, res.method);
    OM_store_pointer(ST_CTX_RECEIVER, context, ST_NIL);
    OM_store_pointer(ST_CTX_IP, context,
                     OM_int_oop((st_int)
                        (BOOT_method_initial_ip(res.method) + 1)));
    /*
     *  The stack begins ABOVE the temporaries.  A stack pointer of zero puts
     *  the first push on top of temporary zero, so a method that declares
     *  any variables overwrites them with its own working stack -- which
     *  looks exactly like a compiler bug and is not one.
     */
    OM_store_pointer(ST_CTX_SP, context,
                     OM_int_oop((st_int) ST_header_temporary_count(
                                    OM_fetch_pointer(0, res.method))));

    /*
     *  Cleared as the bootstrap clears them between its runs, letting go of
     *  what the registers counted, and not by a memset of st_vm, which left
     *  the last doIt's context counted by nothing that would ever give the
     *  count back (Bugs11 SIDE-13, as SIDE-7 was in test_image).
     */
    ST_interp_clear_registers();
    st_vm.active_context = ST_NIL;
    ST_set_active_context(context);
    st_vm.running      = 1;
    st_vm.return_value = ST_NIL;
    ST_interp_run(1000000);
    if (st_vm.running) {
        printf("  \"%s\" did not finish\n", expression);
        return ST_OOP_INVALID;
    }
    return st_vm.return_value;
}

static void
check_integer(const char *expression, st_int want)
{
    st_oop  value = evaluate(expression);

    ++st_test_checks;
    if (!OM_is_int(value) || OM_int_value(value) != want) {
        char    text[128];

        ++st_test_failures;
        ST_print_object(value, text, sizeof text);
        printf("  FAIL %s: got %s, want %lld\n", expression, text,
               (long long) want);
    }
}

static void
check_oop(const char *expression, st_oop want, const char *label)
{
    st_oop  value = evaluate(expression);

    ++st_test_checks;
    if (value != want) {
        char    text[128];

        ++st_test_failures;
        ST_print_object(value, text, sizeof text);
        printf("  FAIL %s: got %s, want %s\n", expression, text, label);
    }
}

static void
test_arithmetic(void)
{
    check_integer("3 + 4", 7);
    check_integer("100 - 58", 42);
    check_integer("6 * 7", 42);
    check_integer("100 // 7", 14);
    check_integer("100 \\\\ 7", 2);
    check_integer("100 quo: 7", 14);
    check_integer("-5 + 2", -3);

    /*  Precedence: unary binds tightest, then binary, then keyword.  */
    check_integer("(2 + 3) * (4 + 4)", 40);
    check_integer("2 + 3 * 4", 20);         /*  left to right, not BODMAS  */
}

static void
test_booleans(void)
{
    check_oop("3 < 4",  ST_TRUE,  "true");
    check_oop("4 < 3",  ST_FALSE, "false");
    check_oop("3 = 3",  ST_TRUE,  "true");
    check_oop("3 ~= 3", ST_FALSE, "false");
    check_oop("true & false", ST_FALSE, "false");
    check_oop("false | true", ST_TRUE,  "true");
    check_oop("true not", ST_FALSE, "false");
    check_oop("false not", ST_TRUE, "true");

    /*  Polymorphism: isNil is answered differently by nil and by 3.  */
    check_oop("nil isNil", ST_TRUE,  "true");
    check_oop("3 isNil",   ST_FALSE, "false");
    check_oop("nil notNil", ST_FALSE, "false");

    /*  A conditional compiles to a jump, so this exercises the branch.  */
    check_integer("true ifTrue: [42]", 42);
}

static void
test_objects(void)
{
    st_oop  value;

    /*  Instantiation through primitive 70, on a bootstrapped class.  */
    value = evaluate("Object new");
    CHECK(OM_is_present(value));
    CHECK_EQ_INT(OM_fetch_class(value), BOOT_global("Object"));

    /*  Identity, and the class of a class.  */
    check_oop("3 class", BOOT_global("SmallInteger"), "SmallInteger");
    check_oop("nil class", BOOT_global("UndefinedObject"), "UndefinedObject");
    check_oop("true class", BOOT_global("True"), "True");
    check_oop("false class", BOOT_global("False"), "False");

    /*  Characters are unique per code point, which is what makes == work.  */
    check_integer("$A value", 65);
    check_integer("$A asInteger", 65);
    check_oop("$A == $A", ST_TRUE, "true");

    /*  A Point, built by primitive 18 out of a bootstrapped class.  */
    value = evaluate("3 @ 4");
    CHECK(OM_is_present(value));
    CHECK_EQ_INT(OM_fetch_class(value), BOOT_global("Point"));
    check_integer("(3 @ 4) x", 3);
    check_integer("(3 @ 4) y", 4);

    /*  Keyword messages on the class side, and instance variables.  */
    check_integer("(Point x: 8 y: 9) x", 8);
    check_integer("(Point x: 8 y: 9) y", 9);
}

/*
 *  The classes the interpreter names by fixed pointer must be the real
 *  classes, not the placeholders that reserved those pointers.  If this
 *  fails, arithmetic still works but anything reaching a class through a
 *  guaranteed pointer finds an empty object.
 */
static void
test_fixed_pointers(void)
{
    static const struct { st_oop oop; const char *name; } expect[] = {
        { ST_CLASS_SMALL_INTEGER, "SmallInteger" },
        { ST_CLASS_STRING,        "String" },
        { ST_CLASS_ARRAY,         "Array" },
        { ST_CLASS_FLOAT,         "Float" },
        { ST_CLASS_POINT,         "Point" },
        { ST_CLASS_CHARACTER,     "Character" },
        { ST_CLASS_SEMAPHORE,     "Semaphore" },
        { ST_CLASS_COMPILED_METHOD, "CompiledMethod" },
        { ST_CLASS_METHOD_CONTEXT,  "MethodContext" },
        { ST_CLASS_BLOCK_CONTEXT,   "BlockContext" }
    };
    unsigned    i;

    for (i = 0; i < sizeof expect / sizeof expect[0]; ++i)
        CHECK_EQ_INT(expect[i].oop, BOOT_global(expect[i].name));

    /*  And the singletons are instances of the right classes.  */
    CHECK_EQ_INT(OM_fetch_class(ST_NIL),   BOOT_global("UndefinedObject"));
    CHECK_EQ_INT(OM_fetch_class(ST_TRUE),  BOOT_global("True"));
    CHECK_EQ_INT(OM_fetch_class(ST_FALSE), BOOT_global("False"));
}

/*
 *  Bugs11 SIDE-5.  This build makes no Processor -- that is the class
 *  initializers' and BOOT_install_scheduler's -- so the scheduler
 *  association holds nil, as it does in -bootstrap until the initializers
 *  run, and SCHED_active_process, which every return off the bottom of a
 *  doIt here asks through do_return, read its activeProcess field from
 *  nil: one word past nil's body, which valgrind reported as an invalid
 *  read, answered as the active process.  It answers nil until there is
 *  a scheduler with the field.  Before: 94, the word past nil's body read
 *  as an oop.
 */
static void
test_no_scheduler_yet(void)
{
    st_oop  scheduler = OM_fetch_pointer(ST_ASSOCIATION_VALUE,
                                         ST_SCHEDULER_ASSOCIATION);

    CHECK_EQ_INT(scheduler, ST_NIL);
    CHECK_EQ_INT(SCHED_active_process(), ST_NIL);
}

/*
 *  Bugs11 SIDE-13.  The registers were cleared between runs -- here by a
 *  memset of st_vm, in the bootstrap's run_method_with and -eval's
 *  driver by ST_interp_clear_registers -- without letting go of the
 *  count the active context register holds, so each run's context was
 *  left counted by nothing that would give the count back: allocated,
 *  with everything it held, until a collection found it unreachable, a
 *  state no run of the interpreter makes.  evaluate() clears through
 *  ST_interp_clear_registers, which lets go of it.  Here a doIt's
 *  context, which nothing refers to once the doIt has answered, is
 *  looked at after the next doIt, which allocates nothing once its
 *  registers are cleared.  Before: still a MethodContext, counted 1.
 */
static void
test_bugs11_side13(void)
{
    st_oop  context;

    (void) evaluate("| t | t := 3 @ 4. ^nil");
    context = st_vm.active_context;
    (void) evaluate("nil");
    ++st_test_checks;
    if (context != st_vm.active_context && OM_is_object(context)
     && OM_fetch_class(context) == ST_CLASS_METHOD_CONTEXT) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SIDE-13: the doIt before still has its context,"
               " counted %u, which nothing refers to\n",
               OM_count_bits(context));
    }
}

/*
 *  Found with SIDE-13.  ST_interp_set_own_process counts the process it
 *  names, and the collector did not visit the name, so a collection while
 *  one was named dropped the count and naming another -- or none -- gave
 *  back a count the process no longer had: it was freed while what held
 *  it still did.  -eval's expression process went that way after a
 *  `Smalltalk garbageCollect' (see provide_roots).  Here an Array held by
 *  another stands for the process.  Before: freed when it stopped being
 *  the own process, still held.
 */
static void
test_bugs11_side13_own_process(void)
{
    st_oop      holder = ST_NIL;
    st_oop      own;
    st_held     held;

    /*  The holder a root, the own one held by the holder and its name.  */
    ST_hold_enter(&held);
    ST_hold(&held, &holder);
    holder = OM_instantiate_pointers(ST_CLASS_ARRAY, 1);
    own    = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    OM_store_pointer(0, holder, own);
    ST_interp_set_own_process(own);
    OM_collect();
    ST_interp_set_own_process(ST_OOP_INVALID);
    ++st_test_checks;
    if (!OM_is_object(own) || OM_fetch_class(own) != ST_CLASS_ARRAY) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SIDE-13: the run's own process was freed when "
               "it was named no longer, after a collection, while an Array "
               "still held it\n");
    }
    ST_hold_leave(&held);
}

/*
 *  Bugs11 SIDE-16.  provide_roots visits every registered thread's
 *  registers in its walk of the table, and then visited the collecting
 *  thread's active context, compile roots and held variables again,
 *  registered or not, and its nominee again as SCHED_pending_process;
 *  every visit is a count.  So on a registered thread -- every worker,
 *  the desktop's thread -- the active context and the nominee came out
 *  of each collection one count above their holders.  This thread is
 *  registered for the check, with the last doIt's context in the
 *  active-context register and an Array standing for a process in the
 *  nominee register, each held besides by an Array that C holds: two
 *  holders each.  Before: 3 and 3 after a collection.
 */
static void
test_bugs11_side16(void)
{
    st_oop      holder  = ST_NIL;
    st_oop      context;
    st_oop      nominee;
    unsigned    context_count;
    unsigned    nominee_count;
    st_held     held;

    (void) evaluate("| t | t := 3 @ 4. ^nil");
    context = st_vm.active_context;
    ++st_test_checks;
    if (!OM_is_object(context)
     || OM_fetch_class(context) != ST_CLASS_METHOD_CONTEXT) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SIDE-16: no doIt context in the register\n");
        return;
    }
    ST_hold_enter(&held);
    ST_hold(&held, &holder);
    holder  = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);
    nominee = OM_instantiate_pointers(ST_CLASS_ARRAY, 4);
    OM_store_pointer(0, holder, context);
    OM_store_pointer(1, holder, nominee);
    /*  The count SCHED_transfer_to takes for the register, and no more of
     *  what it does: nothing is to be switched to.  */
    OM_increase_ref(nominee);
    st_vm.new_process = nominee;

    ST_interp_register();
    OM_collect();
    context_count = OM_count_bits(context);
    nominee_count = OM_count_bits(nominee);
    /*  Each register lets go of its count, and the thread is as it was.  */
    ST_interp_clear_registers();
    ST_interp_unregister();
    ST_hold_leave(&held);

    ++st_test_checks;
    if (context_count != 2 || nominee_count != 2) {
        ++st_test_failures;
        printf("  FAIL Bugs11 SIDE-16: after a collection on a registered "
               "thread its active context was counted %u and its nominee "
               "%u, each held by its register and one Array (want 2, 2)\n",
               context_count, nominee_count);
    }
}

/*
 *  The metaclass graph closes on itself, which is what the three-pass
 *  bootstrap exists to arrange.  Walking it is the cheapest way to prove it
 *  really closed.
 */
static void
test_metaclass_graph(void)
{
    st_oop  object_class = BOOT_global("Object");
    st_oop  metaclass    = BOOT_global("Metaclass");
    st_oop  object_meta;

    CHECK(OM_is_present(object_class));
    CHECK(OM_is_present(metaclass));

    object_meta = OM_fetch_class(object_class);
    CHECK(OM_is_present(object_meta));

    /*  The class of a metaclass is Metaclass.  */
    CHECK_EQ_INT(OM_fetch_class(object_meta), metaclass);

    /*  And the class of Metaclass is its own metaclass, whose class is
     *  Metaclass again -- the loop that has no valid build order.  */
    CHECK_EQ_INT(OM_fetch_class(OM_fetch_class(metaclass)), metaclass);
}

/*
 *  Bugs08 KERNB-17: a subclass with no #type of its own takes its
 *  superclass's weak or ephemeron bit with the rest of its shape -- bit 12
 *  of the format word is weak, bit 16 ephemeron (make_format) -- and one
 *  that declares a shape has that shape and no bit.  Only the indexed
 *  words were inherited: KbWS was a strong variable class and KbES an
 *  ordinary object, so a subclass of WeakArray held on to everything.
 */
static void
test_weak_shape_is_inherited(void)
{
    static const struct { const char *name; int weak; int ephemeron; }
        want[] = {
            { "KbW", 1, 0 }, { "KbWS", 1, 0 }, { "KbWV", 0, 0 },
            { "KbE", 0, 1 }, { "KbES", 0, 1 }
        };
    unsigned    i;

    for (i = 0; i < sizeof want / sizeof want[0]; ++i) {
        st_oop      class_oop = BOOT_global(want[i].name);
        uint64_t    format;

        CHECK(OM_is_present(class_oop));
        if (!OM_is_present(class_oop))
            continue;
        format = (uint64_t) OM_fetch_pointer(2, class_oop);
        if (((format >> 12) & 1) != (uint64_t) want[i].weak
         || ((format >> 16) & 1) != (uint64_t) want[i].ephemeron) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL KERNB-17 %s: weak %d, ephemeron %d; want %d, %d\n",
                   want[i].name, (int) ((format >> 12) & 1),
                   (int) ((format >> 16) & 1), want[i].weak,
                   want[i].ephemeron);
        }  else
            ++st_test_checks;
        CHECK(((format >> 13) & 1) == (want[i].ephemeron ? 0u : 1u));
    }
    for (i = 0; i < SHAPES; ++i)
        remove(st_test_path(shapes[i].file));
}

static void
test_snapshot_round_trip(void)
{
    const char *path = st_test_path("test-bootstrap.image");
    char        err[256];
    st_oop      before;

    before = evaluate("3 + 4");
    CHECK(OM_is_int(before));

    /*
     *  A snapshot carries the reachable image and not the garbage beside it.
     *
     *  The writer takes every table entry that is not marked free, and the
     *  collector runs only at a safepoint, so between two of them the table
     *  holds every context ever activated.  Blake's desktop, a few minutes
     *  old, snapshotted to 423 MB: 3,032,732 objects written, 2,348,775 of
     *  them contexts, and 1,957,320 of THOSE with a non-integer instruction
     *  pointer or a method field pointing nowhere -- dead frames, written
     *  out in full.  OM_image_load collects on the way in and says in its
     *  own comment that it is reclaiming what the writer left, which is how
     *  this went unseen from inside.
     *
     *  So: allocate a great deal of garbage, snapshot, and require the file
     *  not to have grown by it.  Twenty thousand throwaway arrays is far
     *  more than the few hundred a bootstrap leaves lying about, and if the
     *  snapshot carries them the size moves by megabytes rather than by the
     *  odd word.
     */
    {
        long        lean, fat;
        FILE       *fp;
        int         i;

        CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
        fp = fopen(path, "rb");
        fseek(fp, 0, SEEK_END); lean = ftell(fp); fclose(fp);

        for (i = 0; i < 20000; ++i)
            (void) OM_instantiate_pointers(BOOT_global("Array"), 4);

        CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
        fp = fopen(path, "rb");
        fseek(fp, 0, SEEK_END); fat = ftell(fp); fclose(fp);

        ++st_test_checks;
        if (fat > lean + lean / 20) {
            ++st_test_failures;
            printf("  FAIL 20000 dead arrays grew the snapshot from %ld to "
                   "%ld bytes; it is writing the garbage\n", lean, fat);
        }
    }

    CHECK_EQ_INT(OM_image_save(path, err, sizeof err), 0);
    if (err[0])
        printf("  save: %s\n", err);
    CHECK_EQ_INT(OM_image_load(path, err, sizeof err), 0);
    if (err[0])
        printf("  load: %s\n", err);

    /*
     *  The reloaded image must still be a Smalltalk.  Object pointers are
     *  table indices, so they survive the round trip verbatim -- which is
     *  why the fixed pointers still name the same classes.
     */
    CHECK_EQ_INT(OM_fetch_class(ST_TRUE), BOOT_global("True"));
    CHECK(OM_is_present(BOOT_global("SmallInteger")));
    remove(path);
}

/*
 *  ----------  The literal ceiling, end to end  ----------
 *
 *  test_compiler checks that the compiler refuses a 64th literal.  This
 *  checks the thing that refusal is FOR: that the count the header states
 *  is the count the method has.  The field is six bits, and when the
 *  compiler let a bigger number through, build_header masked it -- 65
 *  became 1, the interpreter looked for the first bytecode 64 words early,
 *  and ran the literal frame as instructions.
 *
 *  It needs a real method rather than the stub context, because the failure
 *  was in the object the compiler builds and not in the bytecodes it emits.
 */
static void
test_literal_ceiling_in_a_real_method(void)
{
    st_compile_context  ctx;
    st_compile_result   res;
    char                source[8192];
    unsigned            i;
    int                 n;

    printf("---- the literal ceiling ----\n");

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
    ctx.method_class_association = BOOT_lookup_global("Object", NULL);

    /*
     *  Sixty-two distinct string literals plus the #printString: symbol is
     *  63, exactly what the header can state.
     */
    n = snprintf(source, sizeof source, "doIt");
    for (i = 0; i < 62; ++i)
        n += snprintf(source + n, sizeof source - (size_t) n,
                      " self printString: 'l%u'.", i);
    snprintf(source + n, sizeof source - (size_t) n, " ^self");

    if (COMPILE_method(source, &ctx, &res) != 0) {
        printf("  62 literals should compile: %s\n", res.error);
        CHECK(0);
    }  else  {
        st_compiled_code    code;
        st_oop              header = OM_fetch_pointer(0, res.method);
        unsigned            stated = ST_header_literal_count(header);

        /*
         *  What the header says has to be what the compiler counted.  This
         *  is the whole check: a masked count reads as a small number, and
         *  the interpreter then starts reading bytecodes from the middle of
         *  the literal frame.
         */
        CHECK(stated <= 63);
        if (COMPILE_to_bytecodes(source, &ctx, &code) == 0)
            CHECK_EQ_INT((int) stated, (int) code.literal_count);
        else
            CHECK(0);
        /*  And the first bytecode sits exactly past that many words.  */
        CHECK_EQ_INT((int) BOOT_method_initial_ip(res.method),
                     (int) ((stated + 1) * sizeof(st_oop)));
    }

    /*  One literal past it is refused, not wrapped.  */
    n = snprintf(source, sizeof source, "doIt");
    for (i = 0; i < 70; ++i)
        n += snprintf(source + n, sizeof source - (size_t) n,
                      " self printString: 'l%u'.", i);
    snprintf(source + n, sizeof source - (size_t) n, " ^self");
    CHECK(COMPILE_method(source, &ctx, &res) != 0);
    CHECK(strstr(res.error, "literals") != NULL);
}

/*
 *  Bugs08 COMP-35.  A second build in one process starts afresh: it does
 *  not list the first build's undeclared names, and it works.  The first
 *  build here adds a class whose method reads a name nothing defines;
 *  the second is the kernel alone.  Before: the second listed
 *  ZqNeverDefined as its own, and took the first build's symbol table
 *  for ready and its SystemDictionary for installed.
 */
static void
test_a_second_build_starts_afresh(void)
{
    static const char  *paths[2] = { KERNEL };
    st_bootstrap_result res;
    const char         *names[64];
    unsigned            n;
    unsigned            i;
    int                 listed;
    const char         *path = st_test_path("Zq35.class.st");
    FILE               *f = fopen(path, "w");

    if (!f) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL COMP-35: cannot write %s\n", path);
        return;
    }
    fputs("Class { #name : 'Zq35', #superclass : 'Object' }\n"
          "\n{ #category : 'x' }\nZq35 >> zq [ ^ZqNeverDefined ]\n", f);
    fclose(f);
    paths[1] = path;

    OM_shutdown();
    CHECK(BOOT_build(paths, 2, &res) == 0);
    n = BOOT_undeclared(names, 64);
    listed = 0;
    for (i = 0; i < n && i < 64; ++i)
        listed |= strcmp(names[i], "ZqNeverDefined") == 0;
    CHECK(listed);

    OM_shutdown();
    CHECK(BOOT_build(paths, 1, &res) == 0);
    n = BOOT_undeclared(names, 64);
    listed = 0;
    for (i = 0; i < n && i < 64; ++i)
        listed |= strcmp(names[i], "ZqNeverDefined") == 0;
    CHECK(!listed);
    if (listed)
        printf("  COMP-35: the second build listed the first one's "
               "ZqNeverDefined\n");
    test_arithmetic();
    test_objects();
    check_oop("#zq35 == #zq35", ST_TRUE, "true");
    remove(path);
}

int
main(void)
{
    ST_TEST_BEGIN("bootstrap");

    if (!build_once())
        return ST_TEST_END();

    test_fixed_pointers();
    test_no_scheduler_yet();
    test_bugs11_side13();
    test_bugs11_side13_own_process();
    test_bugs11_side16();
    test_metaclass_graph();
    test_arithmetic();
    test_booleans();
    test_objects();
    test_snapshot_round_trip();
    test_literal_ceiling_in_a_real_method();
    test_weak_shape_is_inherited();
    test_a_second_build_starts_afresh();

    OM_shutdown();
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
