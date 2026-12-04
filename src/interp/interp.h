/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The bytecode interpreter: Blue Book Chapters 27 and 28.
 *
 *  This file is written once and compiled against whichever object memory
 *  the build selected.  The 16-bit Blue Book memory lets it be checked
 *  against Xerox's own execution traces; the 64-bit threaded memory is what
 *  ships.  Nothing here may assume a pointer width or an allocation policy.
 */

#ifndef ST_INTERP_H
#define ST_INTERP_H

#include "om.h"
#include "st_atomic.h"

#ifdef __cplusplus
extern "C" {
#endif

/*  ----------  Context layout (Blue Book Chapter 27)  ----------
 *
 *  MethodContext           BlockContext
 *      0   sender              0   caller
 *      1   instructionPointer  1   instructionPointer
 *      2   stackPointer        2   stackPointer
 *      3   method              3   blockArgumentCount
 *      4   unused              4   initialIP
 *      5   receiver            5   home
 *      6.. temporaries, stack  6.. temporaries, stack
 *
 *  The instruction pointer and stack pointer are stored as SmallIntegers and
 *  are one-relative in the image, which is why they are adjusted on the way
 *  in and out.
 */
#define ST_CTX_SENDER               0
#define ST_CTX_CALLER               0
#define ST_CTX_IP                   1
#define ST_CTX_SP                   2
#define ST_CTX_METHOD               3
#define ST_CTX_BLOCK_ARG_COUNT      3
#define ST_CTX_INITIAL_IP           4
/*
 *  For a MethodContext, field 4 is the closure being run, or nil.
 *
 *  This is the slot Xerox called receiverMap and never used --
 *  MethodContext's own comment says "unused (we expect to use it later for
 *  multiple inheritance)" -- so Squeak's layout of
 *  "sender pc stackp method closureOrNil receiver" drops onto the Blue
 *  Book's with nothing moved and ST_CTX_TEMP_FRAME_START still 6.  That it
 *  really is unused is measured against the shipped 1983 image by
 *  tests/unit/test_trace.c and not merely believed.
 *
 *  A BlockContext keeps calling field 4 its startpc.  The two never meet:
 *  they are different classes and the interpreter dispatches on that.
 */
#define ST_CTX_CLOSURE              4
#define ST_CTX_HOME                 5
#define ST_CTX_RECEIVER             5
#define ST_CTX_TEMP_FRAME_START     6

/*
 *  The collector reads these two itself -- a context's stack above its
 *  stack pointer is dead and must not be marked -- and om_mt.h has to name
 *  them without including this file.  These say the two spellings agree, so
 *  moving a field here is a compile error there rather than a collector that
 *  quietly marks the wrong slots.
 */
#ifdef ST_OM_MT
_Static_assert(OM_CTX_SP_FIELD == ST_CTX_SP,
               "om_mt.h's OM_CTX_SP_FIELD must be ST_CTX_SP");
_Static_assert(OM_CTX_TEMP_FRAME_START == ST_CTX_TEMP_FRAME_START,
               "om_mt.h's OM_CTX_TEMP_FRAME_START must match");
#endif

/*
 *  ----------  BlockClosure  ----------
 *
 *  Three named fields and then one indexed slot per captured value.  The
 *  layout is Squeak's because the primitive numbers that go with it are the
 *  ones Pharo source declares.
 */
#define ST_CLOSURE_OUTER_CONTEXT    0
#define ST_CLOSURE_STARTPC          1
#define ST_CLOSURE_NUM_ARGS         2
#define ST_CLOSURE_FIRST_COPIED     3

/*  The large-context flag in a method header picks between these.  */
#define ST_SMALL_CONTEXT_SLOTS      (ST_CTX_TEMP_FRAME_START + 12)
#define ST_LARGE_CONTEXT_SLOTS      (ST_CTX_TEMP_FRAME_START + 32)

/*  ----------  Class layout used by the interpreter  ----------  */

#define ST_CLASS_SUPERCLASS         0
#define ST_CLASS_METHOD_DICT        1
#define ST_CLASS_FORMAT             2

/*  Association, as used for global variables in literal frames.  */
#define ST_ASSOCIATION_KEY          0
#define ST_ASSOCIATION_VALUE        1

/*  Message, built when a send is not understood.  */
#define ST_MESSAGE_SELECTOR         0
#define ST_MESSAGE_ARGUMENTS        1

/*  Point, for primitive 18.  */
#define ST_POINT_X                  0
#define ST_POINT_Y                  1

/*  ----------  CompiledMethod  ----------
 *
 *  Word 0 is the header, a SmallInteger.  The Blue Book extracts its fields
 *  with bit 0 as the MOST significant bit of the 16-bit object pointer, and
 *  because a SmallInteger pointer carries its value shifted left one with a
 *  tag in the low bit, the shifts below operate on the raw pointer.
 *
 *      flag value      bits 0..2   ->  (p >> 13) & 7
 *      temp count      bits 3..7   ->  (p >>  8) & 31
 *      large context   bit  8      ->  (p >>  7) & 1
 *      literal count   bits 9..14  ->  (p >>  1) & 63
 *
 *  Flag values 0..4 mean "no primitive, this many arguments"; 5 means
 *  "return self"; 6 means "return an instance variable", whose index is in
 *  the temporary-count field; 7 means a header extension is present in the
 *  next-to-last literal, carrying the argument count and primitive index.
 */
#define ST_METHOD_HEADER_INDEX      0
#define ST_METHOD_LITERAL_START     1

static inline unsigned
ST_header_flag_value(st_oop header)
{
    return (header >> 13) & 7;
}

static inline unsigned
ST_header_temporary_count(st_oop header)
{
    return (header >> 8) & 31;
}

static inline unsigned
ST_header_large_context(st_oop header)
{
    return (header >> 7) & 1;
}

/*
 *  The frame this method actually needs, or zero if it does not say.
 *
 *  The Blue Book header is sixteen bits and every one of them is spoken
 *  for, which is why the frame size was one BIT: small (12 slots) or large
 *  (32).  A method needing more than 32 overflowed its context at run time
 *  -- ST_push writing past the end of the object and into the next one's
 *  header, reported by glibc as "corrupted size vs. prev_size" thousands of
 *  bytecodes later in unrelated code.  Pharo's DateAndTimeLeapTest is the
 *  first method this system was asked to compile that is genuinely that
 *  big.
 *
 *  Our oops are 63-bit SmallIntegers, so bits 16 and up are free and the
 *  OM=mt image format is ours.  The compiler now writes the exact frame
 *  size there.  A Blue Book image leaves those bits zero, which reads as
 *  "not stated" and falls back to the small/large bit -- so the Xerox image
 *  and trace2 are untouched.
 *
 *  Eight bits, so 255 slots.  The compiler refuses anything larger, which
 *  is the error doc/PLAN.md asked for and can now be raised at a ceiling
 *  no real method reaches rather than at one that 47 methods of the 1983
 *  library already exceed.
 */
#define ST_HEADER_FRAME_SHIFT   16
#define ST_HEADER_FRAME_MAX     255

/*
 *  How many literals a method may have.
 *
 *  Six bits, and it is not ours to widen: the field is the Blue Book's, at
 *  bits 9..14 of the header, and ST_header_literal_count below reads it as
 *  `(header >> 1) & 63'.  The interpreter finds the first bytecode by
 *  counting past that many words, so a method that claims the wrong number
 *  of literals executes its own literal frame as instructions.
 *
 *  The compiler used to allow 256 and let build_header mask the count down,
 *  which is exactly that failure and was silent: 65 literals became 1, the
 *  method started 64 words early, and the resulting garbage surfaced as a
 *  jump on a non-boolean, an unused bytecode, a frame overflow, or a
 *  segfault -- never as anything that named the method.  The 1983 compiler
 *  refuses instead, in Encoder>>litIndex:, and so do we.
 *
 *  Its bound is one out, which is worth recording rather than copying: it
 *  tests `position = 64' BEFORE writing, so it permits a sixty-fourth
 *  literal that the six-bit field cannot state.  Nothing ever reached it,
 *  and 63 is the number the format actually holds.
 */
#define ST_HEADER_LITERAL_MAX   63

static inline unsigned
ST_header_frame_size(st_oop header)
{
    /*
     *  Widened before the shift, and the cast is not decoration.
     *
     *  Under OM=bb an st_oop is sixteen bits and this field starts at bit
     *  16, so the answer there is always zero -- which is the design stated
     *  above ("not stated", fall back to the Blue Book's small/large bit)
     *  and not an accident.  Shifting the narrow type says exactly that to
     *  the machine, because the integer promotion to int makes it defined,
     *  and something alarming to the reader: MSVC answers C4333, "right
     *  shift by too large amount, data loss", once for every translation
     *  unit that includes this header.  It is right about the data and
     *  wrong about the loss.
     *
     *  Saying the widening out loud costs nothing -- both compilers fold
     *  the whole expression to 0 under bb -- and it keeps the warning off
     *  without anyone reaching for /wd4333, which would also hide the next
     *  shift that really is a mistake.
     */
    return (unsigned) (((uint64_t) header >> ST_HEADER_FRAME_SHIFT) & 0xFF);
}

/*
 *  How many slots a context for this method must have.
 */
static inline uint32_t
ST_context_slots_for(st_oop header)
{
    unsigned    stated = ST_header_frame_size(header);

    /*
     *  Never SMALLER than a small context, only ever larger.
     *
     *  Allocating exactly what the compiler computed shrank the frame for
     *  ordinary methods and corrupted the heap immediately -- so something
     *  pushes past `temporaries + max_stack_depth', and the twelve-slot
     *  floor has been quietly covering for it.  Finding out what is worth
     *  doing; guessing at it while removing the floor is not.  The floor
     *  stays and this only lifts the ceiling, which is the bug at hand.
     *
     *  And one slot more than the compiler states, for the one push the
     *  VM makes that no bytecode accounts for (Bugs07 FIXES-1): a unary
     *  send that is not understood leaves its receiver AND the Message on
     *  the stack where the bytecode left only the receiver, so a method
     *  whose deepest point is such a send -- eleven temporaries and `^nil
     *  zork' -- has no room for the Message in a frame sized exactly.  The
     *  push was refused, and the not-understood send went to the method's
     *  last temporary with the receiver for its argument.  A send with
     *  arguments needs nothing extra: the Message takes the place of the
     *  arguments (see send_does_not_understand).  Below the floor the floor
     *  already leaves the slot, so this costs one slot in the contexts of
     *  the few methods whose frame is larger than a small context.
     *
     *  And two more than that, three in all, for the largest push the VM
     *  makes on its own account (Bugs08 INTERP-13): a `^' from a block
     *  with an ensure: or ifCurtailed: between it and its home becomes
     *  `aBlockContext aboutToReturn: value through: unwindContext', and
     *  send_about_to_return pushes all three where the bytecode counted
     *  none -- `^x' popped the one it pushed, `^self' and `^nil' never
     *  pushed one.  A block that stands at its frame's deepest point when
     *  it returns -- ten temporaries and `^t1' -- had one slot of the three
     *  it needed: the last push was refused, and the send went out anyway
     *  with the slot below for its receiver, a nil temporary, so the method
     *  raised MessageNotUnderstood about nil instead of returning.  With a
     *  dead home the same `^self' is cannotReturn: with two pushes.  Below
     *  the floor this is free; above it, sixteen bytes more per context of
     *  the methods larger than a small context.
     */
    if (stated) {
        uint32_t    want = (uint32_t) (ST_CTX_TEMP_FRAME_START + stated + 3);

        return want > ST_SMALL_CONTEXT_SLOTS ? want : ST_SMALL_CONTEXT_SLOTS;
    }
    return ST_header_large_context(header)
            ? ST_LARGE_CONTEXT_SLOTS : ST_SMALL_CONTEXT_SLOTS;
}

static inline unsigned
ST_header_literal_count(st_oop header)
{
    return (header >> 1) & 63;
}

/*  Header extension: argument count in bits 2..6, primitive in bits 7..14.  */
static inline unsigned
ST_extension_argument_count(st_oop ext)
{
    return (ext >> 9) & 31;
}

static inline unsigned
ST_extension_primitive_index(st_oop ext)
{
    return (ext >> 1) & 255;
}

/*  ----------  Interpreter state  ----------  */

struct st_held;                 /*  see ST_hold, below  */

typedef struct {
    st_oop      active_context;
    st_oop      home_context;
    st_oop      method;
    st_oop      receiver;
    uint32_t    instruction_pointer;    /*  byte index into the method  */
    uint32_t    stack_pointer;          /*  field index within context  */
    uint32_t    stack_limit;            /*  one past the last usable slot  */
    /*
     *  The two bounds of the running method, cached beside stack_limit and
     *  for the same reason: they are compared against on the hottest path
     *  in the system and must not be re-read from the object per bytecode.
     *
     *  literal_limit is the literal count from the method's header, and
     *  method_end its length in bytes.  Neither was checked before (Bugs3
     *  B11): a bytecode's literal index was added to the literal frame's
     *  base and fetched, so a CompiledMethod whose bytes had been rewritten
     *  through at:put: -- which is how the 1983 compiler writes a method,
     *  so it cannot be refused -- sent a selector read from past the end of
     *  the frame and died in lookup_method; and a context whose ip or sp
     *  had been written through instVarAt:put: was resumed with them as
     *  they stood.  Both are checked against these at the moment they are
     *  used, and a violation abandons the activation with #corruptMethod
     *  rather than a signal from the kernel.
     */
    uint32_t    literal_limit;
    uint32_t    method_end;
    /*
     *  And the two objects a bytecode indexes into by a number it carries:
     *  receiver_limit is the receiver's pointer-field count (zero for a
     *  SmallInteger or a byte object), home_limit the home context's
     *  length, which bounds a temporary's slot.  Cached with the others
     *  at every context switch.  ASAN found what trusting the index did:
     *  bytecode 0 on an instance of a class with no instance variables --
     *  a method rewritten through at:put:, the B11 case -- read the word
     *  after the object and answered whatever the heap held there.
     */
    uint32_t    receiver_limit;
    uint32_t    home_limit;
    /*
     *  Why the running context's registers could not be trusted, or NULL.
     *
     *  fetch_context_registers cannot raise -- it runs inside a return or a
     *  process switch, with no bytecode in flight -- so it records the
     *  reason here, sets the instruction pointer to the end of the method
     *  and lets the dispatch loop's end-of-method check deliver it before
     *  the next bytecode is fetched.  Likewise an operand fetch that runs
     *  off the end: next_byte answers 0 and leaves the reason here.
     */
    const char *corrupt_reason;
    /*
     *  How many Errors went unhandled on this worker's stack: raised, found
     *  no handler, and were reported as unhandled (Bugs3 B58).  The image
     *  tells the VM through primitive 239 from the methods that report one
     *  -- listed at primitive_note_unhandled_error in prim.c (Bugs07
     *  X-15) -- so a handled error is never counted and neither is a
     *  Warning.  -eval reads it to decide its exit code: the answer to
     *  `3 zork' was nil and the exit was 0, which a build script cannot
     *  tell from an expression that answered nil on purpose.
     */
    unsigned    unhandled_errors;
    /*
     *  Set when the scheduler found every process blocked and stopped the
     *  run.  -eval printed the verdict, then nil, and exited 0 -- a hung
     *  evaluation read as success to any script that asked (Bugs6
     *  SCHED-5); -serve already counted it as the image stopping on its
     *  own.  -eval and -run turn this into an exit status of 1.
     */
    unsigned    blocked_verdict;

    st_oop      message_selector;
    uint32_t    argument_count;
    st_oop      new_method;
    unsigned    primitive_index;
    int         success;                /*  primitive succeeded  */

    uint64_t    cycle;                  /*  bytecodes executed  */
    int         running;
    /*
     *  How many frames deep the running stack is.
     *
     *  Kept accurate rather than approximately: activation adds one, an
     *  ordinary return takes one away, and every NON-LOCAL move -- a
     *  handler returning past a million frames in a single jump, a resume,
     *  a `^' out of a block -- takes away the frames it leaves, counted on
     *  the walk that finds its target, and a process switch takes the
     *  depth the process parked with or walks its stack.  A jump made after
     *  a sender was written anywhere recounts the whole stack (Bugs11
     *  INTERP-7; see settle_depth_after_jump).  It used to drift upward for
     *  ever after the first caught exception, which mattered only to a
     *  trace's indentation and now decides whether ST_MAX_CALL_DEPTH has
     *  been reached.
     */
    int         call_depth;
    /*
     *  The chain epoch (ST_chain_edited) at which call_depth was last
     *  counted or taken from a memo: a park under a later epoch writes no
     *  memo, so the next switch in walks (Bugs10 INTERP-4; see
     *  ST_remember_depth).
     */
    unsigned    depth_epoch;
    /*
     *  Whether #recursionDepthExceeded has already been sent on this stack
     *  and not yet unwound.
     *
     *  Raising the error is itself a send, and so are the handler search
     *  and everything the handler does, all of them from a stack that is by
     *  definition over the ceiling.  Without this, the first frame of the
     *  error would trip the ceiling again, for ever.  Cleared once the
     *  stack is back under the ceiling, by a jump, a process switch or an
     *  ordinary return; while it is set the stack may go a quarter of the
     *  ceiling deeper, and past that the process is ended (Bugs08
     *  INTERP-12).
     */
    int         depth_signalled;
    /*
     *  The frame that last justified putting the depth error off -- one
     *  running an unwind block or a section marked 196 (put_off_frame in
     *  interp.c) -- with its identity hash, its depth on this stack and
     *  the chain epoch it was found under; nil when none is known.  A
     *  cache, so that the put-off asks the chain once and not at every
     *  activation past the ceiling (Bugs11 INTERP-3; see
     *  put_off_frame_cached).
     */
    st_oop      put_off_ctx;
    uint32_t    put_off_hash;
    int         put_off_depth;
    unsigned    put_off_epoch;

    /*
     *  What the outermost method answered.  A return whose sender is nil has
     *  nowhere to push its result, so it is kept here and the interpreter
     *  stops -- which is how an expression evaluated from C gets its value
     *  back.
     */
    st_oop      return_value;

    /*
     *  ----------  The scheduler, per worker  ----------
     *
     *  A green process belongs to the worker running it, so the three
     *  things that used to be file statics in st_sched.c live here: this
     *  thread's active process, and the process it has nominated to run
     *  next.  They are in the INTERPRETER's per-thread struct rather than
     *  in st_worker because this struct is already registered in a table
     *  the collector walks -- so a process that only a nomination holds
     *  cannot be freed, and that comes for free rather than by remembering
     *  to add another root.
     *
     *  active_process is nil until this worker first switches, and then
     *  SCHED_active_process answers it in preference to the image's
     *  Processor>>activeProcess.  That instance variable stays the
     *  fallback, so a snapshot and the image's own reflection still see a
     *  sensible answer, and the single-threaded path behaves exactly as it
     *  did.
     */
    st_oop      active_process;
    st_oop      new_process;
    int         new_process_waiting;
    /*
     *  The compiles this thread has in flight, innermost first, or NULL.
     *  The compiler links each one on for as long as it holds literals in
     *  C alone, and provide_roots visits them (COMPILE_visit_roots), so a
     *  collection in the middle of a compile -- another worker's, or this
     *  one's own next allocation -- frees nothing the method is being built
     *  from.  Written only by this thread; read with it parked.  Bugs6
     *  COMP-2.
     */
    struct st_compile_roots *compile_roots;
    /*
     *  The C variables this thread holds objects in across an allocation,
     *  innermost frame first, or NULL: the same arrangement as
     *  compile_roots, for everything that is not a compile.  See ST_hold
     *  below.  Bugs07 OM-5.
     */
    struct st_held          *held;
    /*
     *  Set once this worker has parked its active process -- registers
     *  into the context, context into the process -- and so no longer
     *  owns it: another worker may take it from wherever it waits, and
     *  this one must not write to it again.  Per worker like the rest of
     *  the scheduler's state.
     */
    int         disowned;
    /*
     *  Set while this worker sits in the scheduler's idle loop with
     *  nothing to run, with the time it went in: what the deadlock
     *  verdict's dump needs to say which workers were really idle, since
     *  the count it is decided by is one number for the pool.
     */
    int         idling;
    int64_t     idle_since_ns;
    /*
     *  Which row of the scheduler's `hands' table is this worker's: the
     *  registry slot plus one, so that zero -- what memset leaves, and
     *  what a thread that never registered has -- means no row.  The
     *  row is where this worker publishes what it holds for OTHER workers
     *  to read; see the block above SCHED_hands_register in st_sched.c
     *  for why that lives in a static table and not in this struct.
     */
    unsigned    hands_slot;
} st_interp;

#define ST_MAX_INTERPRETERS     64

/*
 *  One interpreter per thread.
 *
 *  The registers -- active context, method, receiver, instruction and stack
 *  pointers -- are private to whoever is executing; only the objects they
 *  point at are shared.  Making this thread-local is what lets several
 *  Smalltalk processes run bytecodes at the same time on the same object
 *  memory, which is the whole point of the project.
 *
 *  A thread that will execute bytecodes must call ST_interp_register first,
 *  so the collector can find its context as a root.  Miss that and its
 *  entire stack looks like garbage at the next collection.
 */
extern _Thread_local st_interp  st_vm;

void        ST_interp_register(void);
void        ST_interp_unregister(void);

/*
 *  Install the collector's root provider: every registered interpreter's
 *  active context, plus whatever `extra` adds.
 *
 *  Anything C holds must be visited here.  A marking collection rebuilds
 *  every reference count from the walk, so counting a reference from C does
 *  not protect it -- the next collection simply recounts and finds nothing.
 *  Pass NULL if C holds nothing.
 */
void        ST_interp_install_roots(om_root_provider extra);

/*
 *  The two halves of a one-way become that live outside the object memory:
 *  whether an object may be forwarded at all, and the rewrite of every
 *  reference C holds in a register rather than in the heap.  Installed
 *  together with the root provider above; see OM_forward_identity.
 */
int         ST_interp_forward_forbidden(st_oop p);
/*
 *  The narrower half: what a two-way become: may not touch.  See the
 *  definition for why a swap asks less than a forward does.
 */
int         ST_interp_swap_forbidden(st_oop p);
void        ST_interp_forward_roots(om_forward_fn target, const void *forward);

/*
 *  ----------  Objects C holds across an allocation  ----------
 *
 *  Any allocation can run a collection, and a collection frees whatever its
 *  walk does not reach -- the counts are rebuilt from the walk, so a count
 *  C took protects nothing (doc/CONCURRENCY.md, "Roots are the walk, not
 *  the count").  C code that makes an object and then makes another before
 *  the first is stored somewhere the walk can see has a window in which the
 *  first can be freed; the store that follows then writes a dead entry into
 *  the image, and the next allocation is handed that entry.
 *
 *  The bootstrap, -startup and -eval had at least fifteen such windows
 *  (Bugs07 OM-5, found independently as COMP-3): a class's first
 *  class-side method freed by the collection its MethodDictionary ran and
 *  the dictionary then mapping the selector to itself, a DisplayScreen
 *  freed for its own origin Point, a Processor whose lists were freed, the
 *  -eval method freed under its context.  And the image's own compile
 *  primitive had one inside BOOT_intern_symbol, where a fresh Symbol was
 *  held while its symbol-table bucket was copied one longer: `Object
 *  compile:' of a new selector answered a random object as the selector.
 *  The windows were found by forcing collections: at every allocation of
 *  one class (ST_GC_AT_CLASS, om_mt.c), and, in a build made to find
 *  them, at every allocation C made.  Reordering each to make the
 *  object reachable before the next allocation is possible in some of
 *  them and not in others -- a value the image answered, kept across the
 *  next send, has nowhere to go -- and a rule that has to be re-derived at
 *  every site is the rule that was broken at fifteen of them.
 *
 *  So C says which of its variables hold objects, and the walk reads them:
 *
 *      st_held     held;
 *      st_oop      dict = ST_NIL;
 *
 *      ST_hold_enter(&held);
 *      ST_hold(&held, &dict);
 *      dict = ...;                 any number of allocations
 *      ST_hold_leave(&held);       on EVERY way out
 *
 *  The ADDRESS is held, not the value, so whatever the variable holds when
 *  a collection runs is what is kept, and a later assignment needs nothing
 *  more.  A variable must hold an oop -- nil, an object, a SmallInteger or
 *  ST_OOP_INVALID -- from the moment it is held: the walk ignores anything
 *  that is not an object, but it does read the variable.  ST_hold_n holds n
 *  consecutive slots of a C array the same way.
 *
 *  Frames nest and are left in the reverse order: the chain is this
 *  thread's (st_vm.held), written by this thread alone and read by the
 *  collector with the thread parked, exactly as compile_roots is, so it
 *  works for a worker in a primitive as for the bootstrap.  A frame left
 *  out of order is fatal, because the chain would then name a C frame
 *  that has returned.  A one-way become rewrites held variables as it
 *  does the registers, so a held variable never names a forwarded object.
 *
 *  What the walk finds counts once, like every root, and nothing takes
 *  that count back: an object stored and then dropped after a collection
 *  is reclaimed by the next collection rather than at once, which is the
 *  trade compile_roots already makes.
 */
#define ST_HELD_RANGES  8

typedef struct st_held {
    struct st_held     *outer;
    unsigned            count;
    struct {
        st_oop         *first;
        unsigned        n;
    }                   range[ST_HELD_RANGES];
} st_held;

void        ST_hold_enter(st_held *held);
void        ST_hold(st_held *held, st_oop *variable);
void        ST_hold_n(st_held *held, st_oop *first, unsigned n);
void        ST_hold_leave(st_held *held);

/*
 *  Clear this thread's interpreter state for a fresh run -- every register
 *  -- but not the chains of objects C holds (held, compile_roots).  Those
 *  belong to C frames that are still running: run_method_with is called
 *  from the middle of a function holding what the method is to be sent
 *  to, and a memset of st_vm there unlinked them.
 *
 *  ST_interp_clear_registers is for another run in the same heap: it lets
 *  go of the counts the active context, active process and nominated
 *  process hold, and keeps the last answer (return_value) allocated until
 *  a collection (Bugs11 SIDE-13).  ST_interp_forget_registers is for a
 *  heap just made or loaded, whose entries the registers do not name.
 */
void        ST_interp_clear_registers(void);
void        ST_interp_forget_registers(void);

/*  ----------  API  ----------  */

/*
 *  Bring the interpreter up on a freshly loaded image: find the active
 *  process from the scheduler association and install its context.
 */
int         ST_interp_init(char *errbuf, size_t errlen);

/*  Execute at most `limit` bytecodes, or until halted.  Returns cycles run. */
uint64_t    ST_interp_run(uint64_t limit);

/*
 *  Write the interpreter's registers back into the active context, and make
 *  another context active.  The scheduler needs both to park one process and
 *  resume another; they are only valid at a bytecode boundary.
 */
void        ST_store_active_context(void);
void        ST_set_active_context(st_oop ctx);
/*  The scheduler's switch out and in, which keep a parked process's stack
 *  depth instead of walking the stack again (Bugs09 INTERP-7), and what
 *  makes them walk: a sender written into a context.  */
void        ST_remember_depth(st_oop process);
void        ST_switch_to_context(st_oop ctx);
void        ST_chain_edited(void);
/*  An idle worker lets go of a disowned process's context (Bugs07 X-2).  */
void        ST_interp_drop_context(void);

/*
 *  Recompute the bound the running method's instance-variable bytecodes
 *  are checked against, from the receiver's body as it is now (Bugs07
 *  KERNB-4).  For wherever a receiver can have changed shape with no
 *  context switch: after a become:, becomeForward: or reshape on this
 *  worker, and after every safepoint or native region this worker was
 *  parked through, since another worker's may have moved it.
 */
void        ST_refresh_receiver_limit(void);

/*
 *  How many frames the running stack really has, counted by walking it.
 *  st_vm.call_depth is the cheap running total; this is the truth, and is
 *  what puts the total right after a non-local move.  A chain that loops
 *  back on itself is not a stack: the walk gives up, and the process is
 *  ended at the next bytecode (Bugs08 INTERP-2).
 */
int         ST_stack_depth(void);

/*
 *  How many frames ST_stack_depth has walked since the VM started, over
 *  every worker: what tests/unit/test_image.c counts to see that a switch
 *  back to a deep process does not walk it (Bugs09 INTERP-7).  It wraps.
 */
unsigned    ST_frames_walked(void);

/*
 *  Walking a sender chain from C (Bugs08 INTERP-2).  The most links any
 *  walk takes -- more than an acyclic chain can have -- and the next link
 *  down from a context, or nil where there is no sender field to read.
 */
uint32_t    ST_sender_walk_limit(void);
st_oop      ST_sender_of(st_oop ctx);

/*
 *  Move the runaway-recursion ceiling from C, answering what it was.
 *  ST_MAX_CALL_DEPTH in the environment is the ordinary way to set it and
 *  is read once per process; this exists for the unit tests, which run
 *  hundreds of expressions in one process and need it low for one of them.
 *  See the definition in interp.c.
 */
int         ST_interp_set_max_call_depth(int depth);

/*
 *  The process whose return off the bottom of its stack ends the run --
 *  -eval's expression, -startup's, the desktop's or -serve's startup
 *  process -- counted while it is named.  ST_OOP_INVALID names none, and
 *  a run that names none ends at any process's bottom that is not a
 *  forked block's, as a bootstrap and a test harness do (Bugs10
 *  INTERP-6; see do_return).
 */
void        ST_interp_set_own_process(st_oop process);

/*
 *  How many more values the active context can take before ST_push would
 *  overflow it.  A primitive that spreads a run-time Array onto the stack
 *  -- perform:withArguments:, valueWithArguments:, withArgs:executeMethod:
 *  -- must ask this first and fail when the Array does not fit (Bugs3 B1):
 *  the sender's frame was sized by the compiler for the sender's own
 *  pushes, which cannot know how long an Array will be.
 */
uint32_t    ST_stack_room(void);

/*
 *  Whether sending `selector' to `receiver' with `argc' arguments would
 *  activate a method that takes exactly that many.  A selector nobody
 *  implements answers yes -- doesNotUnderstand: takes the arguments as a
 *  Message, however many there are.  This is the Blue Book's
 *  primitivePerform check, done by the perform primitives before they
 *  shuffle the stack (Bugs3 B5).
 */
int         ST_argument_count_matches(st_oop receiver, st_oop selector,
                                      uint32_t argc);

/*  ----------  Tracing  ----------
 *
 *  Reproduces the format of the Xerox reference traces exactly, because the
 *  whole point is to diff against them.  See src/interp/trace.c.
 */
typedef enum {
    ST_TRACE_OFF = 0,
    ST_TRACE_BYTECODES,     /*  every bytecode, sends, returns: trace2  */
    ST_TRACE_SENDS          /*  sends and returns, indented: trace3     */
} st_trace_mode;

void    ST_trace_set(st_trace_mode mode, void *stream);

/*  Emitted by the interpreter at the points the Xerox tracer emitted them. */
void    ST_trace_bytecode(uint8_t code, st_oop method, uint32_t ip);
/*
 *  A send's line shows at most ST_TRACE_MAX_ARGS arguments, and `args' need
 *  hold only that many however large `argc' is: the rest are elided as
 *  " ...".  The interpreter gathers them into a fixed array on its own
 *  stack, and a send with nine arguments used to be printed by reading a
 *  ninth slot past the end of it (Bugs5 INTERP-11).
 */
#define ST_TRACE_MAX_ARGS   8

void    ST_trace_send(st_oop receiver, st_oop selector, uint32_t argc,
                      const st_oop *args);
void    ST_trace_return(st_oop value, int from_block);
void    ST_trace_primitive(unsigned index);

/*  Render an object the way the Xerox tracer did.  */
void    ST_print_object(st_oop p, char *buf, size_t buflen);

#ifdef __cplusplus
}
#endif

/*  Where the running send came from, innermost first.  Diagnostics only.  */
unsigned    ST_method_primitive_index(st_oop method);
/*  The arguments a CompiledMethod's header says it takes.  */
unsigned    ST_method_argument_count(st_oop method);
/*  A CompiledMethod with its header and literal frame (Bugs5 INTERP-4).  */
int         ST_method_shaped(st_oop method);
/*
 *  Run `method' on the receiver and `argc' arguments on the stack, as a
 *  send would after lookup.  Primitive 188 -- withArgs:executeMethod:.
 */
void        ST_execute_method(st_oop method, uint32_t argc);
/*
 *  perform:withArguments: (84) and withArgs:executeMethod: (188) with
 *  [receiver, selector or method, Array] on the stack: activate the method
 *  with the Array's elements copied straight into its frame, not spread
 *  onto the sender's stack.  0, nothing changed, for a method with a
 *  primitive, a count that is not the method's, or (84) a selector not
 *  understood -- the caller spreads or fails as before.  Bugs08 INTERP-14.
 */
int         ST_send_spread(st_oop selector, st_oop arguments);
int         ST_execute_method_spread(st_oop method, st_oop arguments);
/*  Every registered interpreter's scheduling state, on standard error.  */
void        ST_interp_dump_workers(void);
/*
 *  And every Process in the image with it: the one that matters when
 *  nothing can run is the one no worker is holding.  Walks the object
 *  table, so it belongs on a path that is already ending.
 */
void        ST_interp_dump_processes(void);
/*  The primitive a frame's method declares, or 0.  Safe on a BlockContext. */
unsigned    ST_context_primitive(st_oop ctx);
int         ST_activate_closure(st_oop closure, uint32_t argc);
/*  The same with the arguments in the Array on top of the stack.  */
int         ST_activate_closure_spread(st_oop closure, st_oop arguments);

/*
 *  A closure's activation context, with a nil sender and not entered.
 *  Forking needs it; see the note in interp.c.
 */
st_oop  ST_closure_as_context(st_oop closure);
/*  Complete the send that made `ctx`, with `value`.  Primitive 246.  */
void        ST_return_to(st_oop value, st_oop ctx);
/*  Make `ctx` current again, `value` being what it was waiting for.  247.  */
void        ST_resume_at(st_oop value, st_oop ctx);
/*
 *  Begin `ctx` again from its first bytecode -- a closure's frame from its
 *  block's.  Primitive 251.  Answers 0, with nothing changed, for a frame
 *  that cannot hold what its method or block puts in it.
 */
int         ST_restart_at(st_oop ctx);
/*  Is this a BlockClosure?  False in a build with no BlockClosure at all.  */
int         ST_is_block_closure(st_oop p);
void        ST_report_backtrace(void);

/*
 *  Whether a failed send says so.
 *
 *  On by default.  The bootstrap turns it off while it runs a pass it
 *  expects to fail -- the class initializers need two passes, because some
 *  of them want a text style that a later one builds -- so that only
 *  failures which survive the last pass are ever printed.
 */
/*  Set by primitive 113, so the driver knows the image meant to leave.  */
extern int  ST_quit_requested;

void        ST_set_error_reporting(int on);

/*  Reading a method: its bytecode names and how wide each one is.  */
void        ST_bytecode_name(uint8_t code, char *buf, size_t buflen);
unsigned    ST_bytecode_operand_bytes(uint8_t code);
int         ST_errors_reported(void);

#endif  /*  ST_INTERP_H  */
