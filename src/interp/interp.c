/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The bytecode interpreter, following Blue Book Chapters 27 and 28.
 *
 *  The Blue Book keeps four values in registers -- method, receiver,
 *  instruction pointer and stack pointer -- and writes them back into the
 *  active context only when control moves.  We do the same, because the
 *  alternative is an object-table indirection on every stack push.
 *
 *  Two representation details that are easy to get wrong, both because the
 *  image stores them one-relative while the registers are zero-relative:
 *
 *      instructionPointer  stored as a byte index one past where it points
 *      stackPointer        stored as a count of occupied slots, register is
 *                          the absolute field index of the top of stack
 */

#include "interp.h"
#include "prim.h"
#include "compiler.h"
#include "census.h"
#include "st_sched.h"
#include "gfx.h"
#include "worker.h"
#include "st_atomic.h"
#include "finalize.h"

#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "st_socket.h"

_Thread_local st_interp     st_vm;

static int  name_method(st_oop receiver, st_oop method, char *out, size_t len);

/*
 *  Every running interpreter, so the collector can walk them all.  Written
 *  when a thread joins or leaves and read only at a safepoint, where by
 *  construction nothing is joining or leaving.
 */
#define MAX_INTERPRETERS    ST_MAX_INTERPRETERS

/*
 *  Lock-free on purpose.  The collector reads this table while every mutator
 *  is parked, but a thread on its way out of the pool is not parked -- it has
 *  stopped polling and is unregistering.  Guarding the table with a mutex
 *  would let the collector hold that mutex while waiting for a thread that
 *  is blocked on it, which is a deadlock.  Atomic slots avoid the question.
 */
static st_atomic_ptr    interpreters[MAX_INTERPRETERS];

void
ST_interp_register(void)
{
    unsigned    i;

    /*
     *  Once a thread.  The -eval driver registers before each expression
     *  and never unregisters, so every expression after the first took
     *  another slot naming the same st_vm: the root walk visited that
     *  thread's registers once a slot, and a run of many expressions --
     *  the doctests are one -- filled the table (Bugs08 OM-18).
     */
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        if (ST_load_acquire(&interpreters[i]) == (uintptr_t) &st_vm) {
            if (st_vm.hands_slot == 0)
                SCHED_hands_register(i);
            return;
        }
    }
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        uintptr_t   empty = 0;

        if (ST_cas_strong(&interpreters[i], &empty, (uintptr_t) &st_vm)) {
            /*  The row this slot maps to, cleared of whatever the last
             *  thread to hold the slot left in it.  */
            SCHED_hands_register(i);
            return;
        }
    }
}

void
ST_interp_unregister(void)
{
    unsigned    i;

    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        uintptr_t   mine = (uintptr_t) &st_vm;

        if (ST_cas_strong(&interpreters[i], &mine, 0)) {
            /*
             *  After the table no longer names this thread, and before
             *  its thread-locals can be freed: the row is static storage,
             *  so a scanner that read it a moment ago reads nil, never a
             *  dangling thread-local.
             */
            SCHED_hands_unregister();
            return;
        }
    }
}

/*  ----------  Small helpers  ----------  */

static st_oop
fetch_integer(uint32_t field, st_oop object)
{
    st_oop  value = OM_fetch_pointer(field, object);

    return OM_is_int(value) ? value : ST_NIL;
}

st_oop
ST_stack_value(uint32_t from_top)
{
    return OM_fetch_pointer(st_vm.stack_pointer - from_top,
                            st_vm.active_context);
}

void
ST_stack_put(uint32_t from_top, st_oop value)
{
    OM_store_pointer(st_vm.stack_pointer - from_top, st_vm.active_context,
                     value);
}

st_oop
ST_stack_top(void)
{
    return OM_fetch_pointer(st_vm.stack_pointer, st_vm.active_context);
}

void
ST_push(st_oop value)
{
    /*
     *  Never outside the context, whatever the compiler estimated.
     *
     *  The frame size is computed from `temporaries + max_stack_depth', and
     *  max_stack_depth is not always an upper bound: Pharo's
     *  DateAndTimeLeapTest overflows a context sized exactly to it.  Sizing
     *  contexts to that estimate is still right and fixed the common case,
     *  but the interpreter cannot be the thing that trusts it.  A push past
     *  the end writes into the next object's header and glibc reports
     *  `corrupted size vs. prev_size' thousands of bytecodes later, in
     *  whatever unrelated code next touches the heap -- a fault with no
     *  path back to its cause.
     *
     *  One comparison, to turn that into a report.  It has to be against a
     *  CACHED length: reading it from the context per push is an
     *  object-table dereference in the hottest path in the system and cost
     *  8-12% on every kernel --
     *
     *      arithmetic 20.0 -> 23.2 ms, mandelbrot 50.0 -> 54.9,
     *      intervals 47.0 -> 49.6, collections 46.0 -> 51.2
     *
     *  -- while against st_vm.stack_limit, loaded once per context switch,
     *  it is 18.8, 44.9, 45.1 and 48.7.  Which is to say: free, and the
     *  first version was not.
     */
    uint32_t    next = st_vm.stack_pointer + 1;

    if (next >= st_vm.stack_limit) {
        char    name[200];

        /*  Named whether or not errors are being reported: the method is
         *  the whole of the diagnosis.  */
        if (!name_method(st_vm.receiver, st_vm.method, name, sizeof name))
            snprintf(name, sizeof name, "?");
        fprintf(stderr, "st2026: a method overflowed its frame at %u slots "
                        "(the context holds %u); its declared frame is too "
                        "small: %s\n",
                next, (unsigned) st_vm.stack_limit, name);
        /*
         *  And delivered as a CorruptMethod, not by stopping the run (Bugs5
         *  INTERP-5).  This used to clear st_vm.running: no handler could
         *  see it, -eval exited 0 answering nil, and under -serve the worker
         *  left the pool.  The commonest way here is not a compiler
         *  estimate at all but a context whose stack pointer was written
         *  through instVarAt:put: to the last slot -- which
         *  fetch_context_registers rightly accepts, since a process can be
         *  preempted with its stack exactly full -- and then returned to,
         *  when the answer has nowhere to go.  The push is dropped and the
         *  fault noted the way a pop past the floor is: a push happens in
         *  the middle of a bytecode, so the top of the dispatch loop
         *  abandons the activation and the sender sees #corruptMethod.
         */
        if (!st_vm.corrupt_reason)
            st_vm.corrupt_reason = "a push past the end of the context";
        st_vm.instruction_pointer = st_vm.method_end;
        return;
    }
    st_vm.stack_pointer = next;
    OM_store_pointer(st_vm.stack_pointer, st_vm.active_context, value);
}

/*
 *  The floor of a frame's stack, and what happens when a bytecode reaches
 *  it.
 *
 *  Field ST_CTX_TEMP_FRAME_START is where a context with no temporaries
 *  begins its stack, so an empty stack leaves the pointer one below it --
 *  that is what fetch_context_registers computes from a stored sp of zero.
 *  The pointer is unsigned, so a pop past the floor does not quietly read a
 *  temporary: it wraps to four billion and the next stack access
 *  dereferences a field that far past the context.  No compiler writes a
 *  method that takes off what it did not put on; a method whose bytes were
 *  rewritten does, and the random-bytecode fuzz written for Bugs4 PRIM-3
 *  wrote a great many.
 *
 *  So the pointer is clamped instead of wrapping, and the reason is written
 *  down for the top of the dispatch loop to deliver as a CorruptMethod.
 *  That is next_byte's arrangement, and it is here for next_byte's reason:
 *  a pop happens in the middle of a bytecode, where nothing can be raised
 *  and the interpreter's registers are not yet consistent.
 *
 *  The cost is one comparison against a compile-time constant on a register
 *  the caller has just used -- the same shape as ST_push's frame check
 *  above, which measured at nothing; it is reading a bound OUT OF THE
 *  OBJECT per access that was expensive there, and this reads none.
 */
#define ST_STACK_FLOOR      ((uint32_t) (ST_CTX_TEMP_FRAME_START - 1))

static void
note_stack_underflow(void)
{
    if (!st_vm.corrupt_reason)
        st_vm.corrupt_reason = "a bytecode that took a value off an empty "
                               "stack";
    st_vm.instruction_pointer = st_vm.method_end;
}

st_oop
ST_pop(void)
{
    st_oop  value;

    if (st_vm.stack_pointer <= ST_STACK_FLOOR) {
        note_stack_underflow();
        return ST_NIL;
    }
    value = OM_fetch_pointer(st_vm.stack_pointer, st_vm.active_context);
    --st_vm.stack_pointer;
    return value;
}

void
ST_pop_n(uint32_t n)
{
    if (st_vm.stack_pointer - ST_STACK_FLOOR < n) {
        note_stack_underflow();
        st_vm.stack_pointer = ST_STACK_FLOOR;
        return;
    }
    st_vm.stack_pointer -= n;
}

void
ST_unpop(uint32_t n)
{
    st_vm.stack_pointer += n;
}

uint32_t
ST_stack_room(void)
{
    /*
     *  ST_push refuses when stack_pointer + 1 reaches stack_limit, so the
     *  last slot it will fill is stack_limit - 1 and the room is the gap
     *  between there and where the pointer stands.  A pointer already at or
     *  past the limit -- possible only in a context somebody has been
     *  writing to by hand -- has no room at all rather than a wrapped
     *  four billion.
     */
    if (st_vm.stack_pointer + 1 >= st_vm.stack_limit)
        return 0;
    return st_vm.stack_limit - 1 - st_vm.stack_pointer;
}

/*  ----------  Method access  ----------  */

static st_oop
method_header(st_oop method)
{
    return OM_fetch_pointer(ST_METHOD_HEADER_INDEX, method);
}

static st_oop
method_literal(uint32_t index, st_oop method)
{
    return OM_fetch_pointer(ST_METHOD_LITERAL_START + index, method);
}

/*
 *  Is this something a send can run (Bugs5 INTERP-4)?
 *
 *  A method dictionary is an ordinary object and `Behavior>>addSelector:
 *  withMethod:' stores whatever it is handed, so `Object addSelector:
 *  #zork withMethod: ''abc'' copy' put a String where a method belongs and
 *  the next `nil zork' read a header out of three bytes of text.  What the
 *  send path reads before any bytecode runs is the header word, the
 *  literal frame the header describes (the extension literal of a flag-7
 *  method is in it), and nothing more -- the bytecodes themselves are
 *  bounded later, by fetch_context_registers.  So the test is the class
 *  and enough bytes for exactly those, and `CompiledMethod new: 0' fails
 *  it as surely as a String does.
 */
int
ST_method_shaped(st_oop method)
{
    uint32_t    bytes;

    if (!OM_is_object(method)
     || OM_fetch_class(method) != ST_CLASS_COMPILED_METHOD)
        return 0;
    bytes = OM_fetch_byte_length(method);
    if (bytes < (uint32_t) sizeof(st_oop))
        return 0;
    return bytes / (uint32_t) sizeof(st_oop)
        >= ST_header_literal_count(method_header(method))
           + ST_METHOD_LITERAL_START;
}

/*
 *  Is this a context the interpreter can take registers from?  Either kind,
 *  with at least the six fixed fields every context has.  The closure
 *  paths and fetch_context_registers read those fields from whatever a
 *  BlockClosure's outerContext or a BlockContext's home holds, and both
 *  are instance variables `instVarAt:put:' writes (Bugs5 INTERP-4).
 */
static int
context_shaped(st_oop ctx)
{
    st_oop  cls;

    if (!OM_is_object(ctx) || !OM_pointer_bit(ctx))
        return 0;
    cls = OM_fetch_class(ctx);
    return (cls == ST_CLASS_METHOD_CONTEXT || cls == ST_CLASS_BLOCK_CONTEXT)
        && OM_fetch_word_length(ctx) >= ST_CTX_TEMP_FRAME_START;
}

static uint32_t
method_initial_ip(st_oop method)
{
    /*
     *  Bytecodes begin after the header word and the literal frame.
     *
     *  The stride is the object memory's pointer size, not two.  A hardcoded
     *  two is right for the Blue Book's 16-bit words and silently wrong for
     *  the 64-bit memory, where it starts execution four words early --
     *  inside the literal frame, interpreting object pointers as bytecodes.
     *  Every expression that reached a real method lookup crashed; the ones
     *  answered by a primitive or an inlined conditional worked, which is
     *  what made it look like a problem with sends.
     */
    return (ST_header_literal_count(method_header(method))
            + ST_METHOD_LITERAL_START) * (uint32_t) sizeof(st_oop);
}

/*
 *  A method's primitive index, or 0.
 *
 *  Exported because two things outside the dispatch path need it: the trace
 *  test, which asks the 1983 image whether it uses 198 or 199 for anything
 *  (they are about to mean "unwind" and "handler"), and the non-local
 *  return, which finds an unwind-protected frame by exactly that number.
 */
unsigned
ST_method_primitive_index(st_oop method)
{
    st_oop      header = method_header(method);
    unsigned    literals;

    if (ST_header_flag_value(header) != 7)
        return 0;
    literals = ST_header_literal_count(header);
    if (literals < 2)
        return 0;
    /*  The extension is the next-to-last literal.  */
    return ST_extension_primitive_index(method_literal(literals - 2, method));
}

static unsigned
method_argument_count(st_oop method)
{
    st_oop      header = method_header(method);
    unsigned    flag   = ST_header_flag_value(header);
    unsigned    literals;

    if (flag <= 4)
        return flag;
    if (flag != 7)
        return 0;                       /*  quick returns take no arguments  */
    literals = ST_header_literal_count(header);
    if (literals < 2)
        return 0;
    return ST_extension_argument_count(method_literal(literals - 2, method));
}

static unsigned
method_temporary_count(st_oop method)
{
    return ST_header_temporary_count(method_header(method));
}

/*  ----------  Instruction fetch  ----------  */

static void corrupt_method(const char *reason);

/*
 *  The next byte of the running method, or 0 with the fault recorded.
 *
 *  Bounded by st_vm.method_end (Bugs3 B11).  This is called for opcodes
 *  from the top of the dispatch loop, which checks the bound itself before
 *  calling and delivers the fault there; and for OPERANDS from inside a
 *  handler, where nothing can be delivered because the handler is half way
 *  through a bytecode.  So an operand fetch past the end answers 0, leaves
 *  the pointer where it is, and writes the reason down: the pointer is now
 *  at the end, and the top of the loop finds it there before the next
 *  bytecode is fetched.  One bytecode runs with a zero operand first, which
 *  is a push of the first field or a jump of zero, and then the activation
 *  is abandoned.
 */
static uint8_t
next_byte(void)
{
    uint8_t b;

    if (st_vm.instruction_pointer >= st_vm.method_end) {
        if (!st_vm.corrupt_reason)
            st_vm.corrupt_reason = "an instruction pointer past the end of "
                                   "the method";
        return 0;
    }
    b = OM_fetch_byte(st_vm.instruction_pointer, st_vm.method);
    ++st_vm.instruction_pointer;
    return b;
}

/*
 *  A literal of the running method, by index from a bytecode.
 *
 *  ST_OOP_INVALID, with the activation already abandoned, when the index
 *  is past the method's literal frame -- every caller must test for that
 *  and touch nothing afterwards, because the context it was executing in
 *  is no longer the active one.  The Blue Book fetches the literal
 *  unchecked, which is right for bytecodes a compiler wrote and was the
 *  segfault in Bugs3 B11 for bytecodes anything else wrote: 255 is `send
 *  literal 15 with two arguments', and a method with one literal has its
 *  first bytecode where literal 15 would be.  The comparison is against a
 *  register cached with the method, so it costs what the stack-limit
 *  comparison in ST_push costs, which was measured at nothing.
 */
static st_oop
literal_at(uint32_t index)
{
    st_oop  lit;

    if (index >= st_vm.literal_limit) {
        corrupt_method("a literal index past the method's literal frame");
        return ST_OOP_INVALID;
    }
    lit = OM_fetch_pointer(ST_METHOD_LITERAL_START + index, st_vm.method);
    /*
     *  A word of zeros is ST_OOP_INVALID itself, which every caller reads
     *  as `already abandoned' -- so it was skipped, with the activation
     *  still running: a push that pushed nothing, a send that was never
     *  made, and the bytecodes after it on a stack one short.  A method
     *  made by `CompiledMethod new: n' has a frame of zeros, and so does
     *  one whose frame was written as bytes (Bugs07 X-10).  Abandoned here,
     *  so the callers' reading is true.  One comparison with zero.
     */
    if (lit == ST_OOP_INVALID)
        corrupt_method("a literal frame word of zeros, which is no object");
    return lit;
}

/*
 *  A literal a bytecode PUSHES: 32-63, and 128's literal-constant kind.
 *
 *  Bugs07 X-10.  The bytecodes that dereference a literal check it
 *  (literal_field_ok, selector_literal_at) and these pushed whatever word
 *  the frame held.  The frame is the front of a byte object, so at:put:,
 *  String at:put: and replaceFrom:to:with:startingAt: write it as bytes
 *  like the rest of the method -- they cannot refuse to, because 1983's
 *  shallowCopy of a method copies it a byte at a time through a frame
 *  that is no object until the last byte of each word is in -- and a word
 *  left that way was pushed as an oop and dereferenced by the next thing
 *  to touch it: `aMethod at: 9 put: 254' a few times, run the method, and
 *  the VM died with SIGSEGV.  A SmallInteger or a live object is pushed;
 *  anything else abandons the activation as a CorruptMethod, the same way
 *  a bad index is.  A SmallInteger costs the tag test; an object costs
 *  OM_is_object, which every send already pays for its selector.
 */
static st_oop
constant_literal_at(uint32_t index)
{
    st_oop  lit = literal_at(index);

    if (lit == ST_OOP_INVALID || OM_is_int(lit) || OM_is_object(lit))
        return lit;
    corrupt_method("a literal constant that is not an object");
    return ST_OOP_INVALID;
}

/*
 *  A literal a bytecode DEREFERENCES rather than merely pushes.
 *
 *  Bugs3 B11 bounded the literal INDEX and left the literal's TYPE trusted,
 *  which is only half of the same fault.  push-literal-variable,
 *  store-into-literal-variable and the two super sends all read field
 *  ST_ASSOCIATION_VALUE of whatever the frame holds at the index, and the
 *  frame is writable from the image: CompiledMethod>>literalAt:put: is
 *  primitive 69, the reflective write the 1983 compiler itself needs and so
 *  one that cannot be taken away.  Put a SmallInteger where the Association
 *  behind `^Smalltalk' was and running the method segfaulted the VM, from C,
 *  where no `on: Error do:' can see it; put a String there and the push
 *  answered an oop fabricated out of the string's own characters -- silent
 *  type confusion when it did not crash -- while the STORE wrote a pointer
 *  over those characters and released a reference count on the fabrication
 *  (Bugs4 PRIM-3; a 600-round random-bytecode fuzz reached it, most rounds
 *  landing on the B11 index guard and this being what got past).
 *
 *  The test cannot ask for the class Association: 1983's pool variables are
 *  Associations, a bootstrap global is an Association, and a later dialect
 *  may bind a variable with something else again.  What the bytecode needs
 *  is exactly what is checked -- a pointer object with the field it is about
 *  to name.  Everything else is abandoned as a CorruptMethod, the same way
 *  a bad index is, because the same thing is true of it: the bytes that come
 *  next are the bytes that were wrong, and there is nothing to continue
 *  into.
 */
static int
literal_field_ok(st_oop lit, uint32_t field, const char *reason)
{
    if (!OM_is_object(lit) || !OM_pointer_bit(lit)
     || OM_fetch_word_length(lit) <= field) {
        corrupt_method(reason);
        return 0;
    }
    return 1;
}

static int
literal_variable_ok(st_oop lit)
{
    return literal_field_ok(lit, ST_ASSOCIATION_VALUE,
                            "a literal variable that is not a binding");
}

/*
 *  The selector of a send, which is a literal too and was trusted the same
 *  way.  Method lookup hashes the selector -- OM_identity_hash reads the
 *  object header -- so a literal replaced by a SmallInteger dereferenced a
 *  tagged integer inside lookup_method and took the VM down before the
 *  lookup could fail.  The random-bytecode fuzz found it as a SEGV in
 *  OM_head from interp.c's send path.
 *
 *  Being an object is the whole test.  A selector that is an object but not
 *  a Symbol simply is not in any method dictionary, so it arrives at
 *  doesNotUnderstand: like any other unknown selector, which is a fair
 *  answer for a method whose literal frame somebody rewrote.
 */
static st_oop
selector_literal_at(uint32_t index)
{
    st_oop  lit = literal_at(index);

    if (lit == ST_OOP_INVALID)
        return ST_OOP_INVALID;
    if (!OM_is_object(lit)) {
        corrupt_method("a send whose selector literal is not an object");
        return ST_OOP_INVALID;
    }
    return lit;
}

/*
 *  A super send goes one step further than the others: it reads the class
 *  literal's value AND that value's superclass field, then hands the answer
 *  to lookup_method, which walks it as a class.  So both hops are checked,
 *  and the second asks for enough fields to be a Behavior -- superclass,
 *  method dictionary, format -- because lookup_method reads the method
 *  dictionary out of the very first class it is given.
 */
static int
super_class_ok(st_oop cls)
{
    return literal_field_ok(cls, ST_CLASS_FORMAT,
                            "a super send whose class literal is not a class");
}

/*
 *  The same two questions for the other two things a bytecode indexes by
 *  a number it carries: an instance variable of the receiver, and a
 *  temporary of the home context.  Both bounds are cached registers
 *  (st_vm.receiver_limit, st_vm.home_limit), so each is the one comparison
 *  literal_at makes.  A bytecode the compiler wrote can never fail them;
 *  one written through CompiledMethod>>at:put: can, and did -- ASAN caught
 *  `push instance variable 0' on an instance with no instance variables
 *  reading the word after the object.  The activation is abandoned with
 *  a CorruptMethod, as for a bad literal.
 */
static uint32_t receiver_field_count(st_oop receiver);

/*  Whether the running method's receiver is a context: a store into its
 *  sender is an edit of some stack's chain (Bugs09 INTERP-7).  */
static int
receiver_is_context(void)
{
    st_oop  cls = OM_fetch_class(st_vm.receiver);

    return cls == ST_CLASS_METHOD_CONTEXT || cls == ST_CLASS_BLOCK_CONTEXT;
}

static int
receiver_variable_ok(uint32_t index)
{
    if (index >= st_vm.receiver_limit) {
        corrupt_method(index < receiver_field_count(st_vm.receiver)
                       ? "an instance variable whose offset changed when "
                         "the receiver's class was reshaped under this "
                         "method"
                       : "an instance-variable index past the receiver's "
                         "fields");
        return 0;
    }
    return 1;
}

static int
temporary_ok(uint32_t index)
{
    if (ST_CTX_TEMP_FRAME_START + index >= st_vm.home_limit) {
        corrupt_method("a temporary index past the home context");
        return 0;
    }
    return 1;
}

/*
 *  Does the frame really hold the values a bytecode is about to take off
 *  its stack?
 *
 *  ST_push has guarded the top of the stack since a Pharo test overflowed a
 *  frame sized to its own estimate; nothing guarded the BOTTOM.  The stack
 *  pointer is unsigned and the slot it names is a field index, so a
 *  bytecode that consumes more than was pushed does not read a temporary by
 *  mistake -- it wraps, and ST_stack_value dereferences field 4294967000-odd
 *  of the context.  Two bytecodes carry a count big enough to do it from a
 *  single rewritten byte: `push a new Array' (138) takes up to 127 values,
 *  and the double extended send (132) takes an argument count of up to 255.
 *  Both were found by the random-bytecode fuzz written to confirm the Bugs4
 *  PRIM-3 fix -- 138 as a SEGV in ST_stack_value on the sanitizer build, and
 *  a core dump on the shipping one.
 *
 *  The floor is ST_CTX_TEMP_FRAME_START, where a context with no
 *  temporaries starts its stack, so a frame WITH temporaries can still have
 *  one read as though it were a stack value.  That is a wrong answer inside
 *  the object rather than a read outside it, and pinning the true floor
 *  would mean carrying the temporary count in a register for a case that
 *  only a rewritten method reaches.
 */
static int
stack_depth_ok(uint32_t n)
{
    if (st_vm.stack_pointer + 1 < ST_CTX_TEMP_FRAME_START + n) {
        corrupt_method("a bytecode that takes more values off the stack "
                       "than its frame holds");
        return 0;
    }
    return 1;
}

/*
 *  The Array a closures-dialect method keeps a shared temporary in, by the
 *  slot within it and the home-context temporary that holds it.
 *
 *  Both operands were trusted, which made 140/141/142 the last unguarded
 *  operands in the dispatch loop after Bugs3 B11 and Bugs4 PRIM-3 had been
 *  through it: the temporary index went straight into the home context with
 *  no bound, and whatever came back was indexed as an Array with no shape
 *  check at all.  A 600-round random-bytecode fuzz written to confirm the
 *  PRIM-3 fix found this one instead -- ASAN caught `store into vector
 *  temporary' reading 1024 bytes past a 168-byte context, and the shipping
 *  binary dumped core.  The vector bytecodes are unreachable in the Blue
 *  Book dialect and every closures method the compiler writes gets both
 *  operands right; what gets them wrong is a method whose bytes were
 *  rewritten afterwards, which is exactly what B11 was about.
 */
static int
temp_vector_ok(uint32_t vector, uint32_t index, st_oop *found)
{
    st_oop  vec;

    if (!temporary_ok(vector))
        return 0;
    vec = OM_fetch_pointer(ST_CTX_TEMP_FRAME_START + vector,
                           st_vm.home_context);
    if (!OM_is_object(vec) || !OM_pointer_bit(vec)
     || OM_fetch_word_length(vec) <= index) {
        corrupt_method("an index past the shared-temporary vector");
        return 0;
    }
    *found = vec;
    return 1;
}

/*  The receiver's pointer-field count, or zero when it has no fields a
 *  bytecode may name: a SmallInteger, or a byte or word object.  */
static uint32_t
receiver_field_count(st_oop receiver)
{
    if (!OM_is_object(receiver))
        return 0;
#if defined(ST_OM_MT)
    if (!(OM_head(receiver)->flags & ST_FMT_POINTERS))
        return 0;
#else
    if (!OM_pointer_bit(receiver))
        return 0;
#endif
    return OM_fetch_word_length(receiver);
}

/*
 *  How many of the receiver's fields the running method may name: the
 *  receiver's field count, narrowed for an activation whose class was
 *  reshaped under it.
 *
 *  Bugs07 KERNB-4.  The bound is cached (see receiver_variable_ok), and a
 *  receiver can change shape while a method runs on it -- `self become:'
 *  a smaller object in the method's own frame, or another worker's
 *  become:, becomeForward: or class reshape (primitive 234) at a safepoint
 *  this worker parked for.  The cache was refilled only at a context
 *  switch, so after any of those the next instance-variable bytecode was
 *  checked against the OLD count and read or wrote past the new, smaller
 *  body: other objects' fields answered, and a write that killed the
 *  image.  So the bound is recomputed wherever a shape can have changed
 *  without a switch -- ST_refresh_receiver_limit, below.
 *
 *  The narrowing is the other half.  A reshape that moves a field leaves
 *  the methods compiled for the old shape indexing by the old offsets, and
 *  an activation of one that is running at that moment carries on with
 *  them against the migrated body: `d := d + 1' wrote into what is now
 *  `c', twenty-eight million times, with nothing raised.  Primitive 234
 *  marks every such activation, inside its safepoint, with how many
 *  leading fields kept their offsets (see migrate.c); this lets the method
 *  go on using those and refuses the rest as a CorruptMethod.  A method
 *  inherited from an unchanged superclass names only fields below the
 *  mark, so it carries on untouched.  The Blue Book memory has no such
 *  mark and no second worker to reshape a class under a running method.
 */
static uint32_t
receiver_limit_for(st_oop home, st_oop receiver)
{
    uint32_t    n = receiver_field_count(receiver);

#if defined(ST_OM_MT)
    if (OM_is_object(home)) {
        uint32_t    kept = OM_kept_fields(home);

        if (kept < n)
            n = kept;
    }
#else
    (void) home;
#endif
    return n;
}

void
ST_refresh_receiver_limit(void)
{
    st_vm.receiver_limit = receiver_limit_for(st_vm.home_context,
                                              st_vm.receiver);
}

/*  ----------  Context registers  ----------  */

static void
fetch_context_registers(void)
{
    st_oop      ctx = st_vm.active_context;
    const char *home_fault = NULL;

    if (OM_fetch_class(ctx) == ST_CLASS_BLOCK_CONTEXT)
        st_vm.home_context = OM_fetch_pointer(ST_CTX_HOME, ctx);
    else
        st_vm.home_context = ctx;

    /*
     *  A BlockContext's home is an instance variable like any other, and
     *  `BlockContext new: 10' with `instVarAt: 6 put: Object new' handed
     *  the receiver and method fetches below an object with no fields
     *  (Bugs5 INTERP-4).  A home that is not a MethodContext with the
     *  fixed fields is not used: the block becomes its own home, so every
     *  later temporary access stays inside an object that has the slots,
     *  the method register is the arg count -- not a CompiledMethod -- and
     *  the activation is abandoned below like any other bad register.
     */
    if (st_vm.home_context != ctx
     && (!context_shaped(st_vm.home_context)
      || OM_fetch_class(st_vm.home_context) != ST_CLASS_METHOD_CONTEXT)) {
        st_vm.home_context = ctx;
        home_fault = "a block context whose home is not a method context";
    }

    st_vm.receiver = home_fault ? ST_NIL
                   : OM_fetch_pointer(ST_CTX_RECEIVER, st_vm.home_context);
    st_vm.method   = home_fault ? ST_NIL
                   : OM_fetch_pointer(ST_CTX_METHOD, st_vm.home_context);
    /*
     *  The last slot this context has, cached here rather than read from
     *  the object on every push.  Fetching it per push cost 8-12% across
     *  every benchmark kernel -- it is an object-table dereference in the
     *  hottest path in the system.  Loaded once per context switch it is
     *  a comparison against a field already in cache.
     */
    st_vm.stack_limit = OM_fetch_word_length(ctx);
    /*  And the two an indexing bytecode is checked against; see
     *  receiver_variable_ok and temporary_ok.  */
    st_vm.receiver_limit = receiver_limit_for(st_vm.home_context,
                                              st_vm.receiver);
    st_vm.home_limit     = OM_fetch_word_length(st_vm.home_context);

    /*
     *  Nothing below is believed until it has been looked at (Bugs3 B11).
     *
     *  A context's ip and sp are ordinary instance variables, and
     *  `thisContext sender sender instVarAt: 2 put: -1' is an ordinary
     *  statement; when that context was returned to, the registers came
     *  from it as they stood and the next push wrote over the context's own
     *  header.  The checks are two comparisons per context switch, against
     *  values this function has just fetched anyway.
     *
     *  This cannot raise -- it runs inside do_return and inside a process
     *  switch, with no bytecode in flight -- so a bad register is CLAMPED
     *  to something harmless, the reason is written down, and the
     *  instruction pointer is put at the end of the method, where the top
     *  of the dispatch loop finds it before fetching anything and abandons
     *  the activation with #corruptMethod.
     */
    {
        st_oop      ip_field = fetch_integer(ST_CTX_IP, ctx);
        st_oop      sp_field = fetch_integer(ST_CTX_SP, ctx);
        st_int      ip = OM_is_int(ip_field) ? OM_int_value(ip_field) : -1;
        st_int      sp = OM_is_int(sp_field) ? OM_int_value(sp_field) : -1;
        const char *fault = home_fault;

        if (fault) {
            st_vm.literal_limit = 0;
            st_vm.method_end    = 0;
        }  else if (!OM_is_object(st_vm.method)
         || OM_fetch_class(st_vm.method) != ST_CLASS_COMPILED_METHOD) {
            st_vm.literal_limit = 0;
            st_vm.method_end    = 0;
            fault = "a context whose method is not a CompiledMethod";
        }  else  {
            st_vm.literal_limit =
                ST_header_literal_count(method_header(st_vm.method));
            st_vm.method_end = OM_fetch_byte_length(st_vm.method);
            /*
             *  One-relative, and never inside the header and literals.
             *  Both fields are compared as the whole SmallInteger the
             *  image stored and narrowed only once they are in range: a
             *  context whose ip was 2^32 + k ran from byte k - 1, and one
             *  whose sp was 2^32 + 3 ran with three slots on its stack
             *  (Bugs08 INTERP-1, the same narrowing as the primitives').
             */
            if (ip < 1 || (uint64_t) (ip - 1) > st_vm.method_end
             || (uint64_t) (ip - 1) < method_initial_ip(st_vm.method))
                fault = "a context whose instruction pointer is outside "
                        "its method's bytecodes";
        }
        /*  Zero is an empty stack; the top must stay inside the object.  */
        if (!fault && (sp < 0
         || (uint64_t) sp + ST_CTX_TEMP_FRAME_START - 1 >= st_vm.stack_limit))
            fault = "a context whose stack pointer is outside the context";

        if (fault) {
            if (!st_vm.corrupt_reason)
                st_vm.corrupt_reason = fault;
            st_vm.instruction_pointer = st_vm.method_end;
            st_vm.stack_pointer       = ST_CTX_TEMP_FRAME_START - 1;
            return;
        }
        st_vm.instruction_pointer = (uint32_t) ip - 1;
        st_vm.stack_pointer = (uint32_t) sp + ST_CTX_TEMP_FRAME_START - 1;
    }
}

static void
store_context_registers(void)
{
    st_oop  ctx = st_vm.active_context;

    if (!OM_is_object(ctx))
        return;
    OM_store_pointer(ST_CTX_IP, ctx,
                     OM_int_oop((st_int) st_vm.instruction_pointer + 1));
    OM_store_pointer(ST_CTX_SP, ctx,
                     OM_int_oop((st_int) st_vm.stack_pointer
                                - ST_CTX_TEMP_FRAME_START + 1));
}

static void
set_active_context(st_oop ctx)
{
    /*
     *  Named before it is fetched from: a Process whose suspendedContext is
     *  not a context, or a sender that is not one, used to be read as if it
     *  were, and the registers filled from a String's bytes ran until
     *  next_byte dereferenced them.  The report is the diagnosis -- the
     *  chain that made the switch, and every parked process -- and the run
     *  stops on the context it still has.
     */
    if (!OM_is_object(ctx)
     || (OM_fetch_class(ctx) != ST_CLASS_METHOD_CONTEXT
      && OM_fetch_class(ctx) != ST_CLASS_BLOCK_CONTEXT)) {
        char    name[200];

        if (!name_method(st_vm.receiver, st_vm.method, name, sizeof name))
            snprintf(name, sizeof name, "?");
        fprintf(stderr, "st2026: asked to run %s (oop %#llx) as a context, "
                        "from %s\n",
                OM_is_int(ctx) ? "a SmallInteger"
                : !OM_is_object(ctx) ? "something that is not an object"
                : "an object that is not a context",
                (unsigned long long) ctx, name);
        if (OM_is_object(st_vm.active_process)) {
            char    cname[100];

            if (!OM_class_name_of(OM_fetch_class(st_vm.active_process),
                                  cname, sizeof cname))
                snprintf(cname, sizeof cname, "?");
            fprintf(stderr, "       the active process oop %#llx is now %s "
                            "with count %u\n",
                    (unsigned long long) st_vm.active_process, cname,
                    OM_count_bits(st_vm.active_process));
        }
        ST_set_error_reporting(1);
        ST_report_backtrace();
        ST_store_active_context();
        ST_interp_dump_workers();
        st_vm.running = 0;
        return;
    }
    /*
     *  The new context is referenced by the interpreter itself, so it must
     *  be counted before the old one is released or a self-transition could
     *  free the context we are switching to.
     */
    OM_increase_ref(ctx);
    OM_decrease_ref(st_vm.active_context);
    st_vm.active_context = ctx;
    fetch_context_registers();
}

/*
 *  Roots the object memory cannot see.
 *
 *  This set must mirror the references the VM actually COUNTS, not merely
 *  the ones it can reach.  The collector rebuilds every count from the walk,
 *  so a root visited here that the interpreter never counted leaves the
 *  object one too high afterwards -- and an object whose count can no longer
 *  fall to zero is never freed again.  Visiting the whole register file that
 *  way inflated every context by up to five per collection and leaked them
 *  wholesale.
 *
 *  The interpreter counts exactly one reference: the active context, taken
 *  in set_active_context.  home_context, method and receiver are uncounted
 *  registers, all reachable through it -- a block context points at its
 *  home, a context at its method and receiver -- so reachability is covered
 *  without touching their counts.  new_method and message_selector are
 *  NOT covered by the method dictionary that yielded them, though this
 *  said so: on several workers another can replace the entry while a send
 *  is between its lookup and its context (Bugs10 OM-6), and perform:
 *  sends selectors that are in no dictionary at all (Bugs10 OM-7).
 *  Neither is visited here -- each is left naming whatever it last named,
 *  which may since have been freed -- so the code that needs one across an
 *  allocation holds it (ST_hold): activate_method_from and
 *  run_method_found the method, send_does_not_understand the selector.
 *
 *  The display form and the input semaphore are genuinely held by C, and
 *  their setters count them, so they belong here.
 */
static om_root_provider extra_roots;

/*  How far back a chain is printed, here and by ST_report_backtrace.  */
#define BACKTRACE_LIMIT     24

void
ST_interp_dump_workers(void)
{
    unsigned    i;

    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);
        st_oop      p, l;
        long        priority = -1;
        char        list[64] = "no list";

        if (!vm)
            continue;
        p = vm->active_process;
        l = OM_is_present(p) ? OM_fetch_pointer(ST_PROCESS_MY_LIST, p) : ST_NIL;
        if (OM_is_present(p) && OM_is_int(OM_fetch_pointer(ST_PROCESS_PRIORITY, p)))
            priority = (long) OM_int_value(OM_fetch_pointer(ST_PROCESS_PRIORITY, p));
        if (OM_is_present(l))
            ST_print_object(l, list, sizeof list);
        fprintf(stderr, "       interpreter %u: running %d, parked %d, nominated %d, "
                        "idling %d, active process at priority %ld waiting on %s\n",
                i, vm->running, vm->disowned, vm->new_process_waiting,
                vm->idling, priority, list);
        if (vm->idling)
            fprintf(stderr, "           idle for %lld ms\n",
                    (long long) ((ST_time_monotonic_ns() - vm->idle_since_ns) / 1000000));
        /*
         *  And where that process is.  A verdict that names a semaphore
         *  and not the method waiting on it leaves the reader to guess
         *  which of the image's locks was taken twice; the chain names it
         *  in one line.  From the process's parked context, because the
         *  registers of an idle worker are stale by construction.
         */
        if (OM_is_present(p)) {
            st_oop      ctx = OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT, p);
            unsigned    depth = 0;

            while (OM_is_present(ctx) && depth < BACKTRACE_LIMIT) {
                st_oop  method   = OM_fetch_pointer(ST_CTX_METHOD, ctx);
                st_oop  receiver = OM_fetch_pointer(ST_CTX_RECEIVER, ctx);
                char    name[200];

                if (!OM_is_present(method)
                 || !name_method(receiver, method, name, sizeof name))
                    snprintf(name, sizeof name, "?");
                fprintf(stderr, "           %s %s\n", depth ? "from" : "in", name);
                ctx = OM_fetch_pointer(ST_CTX_SENDER, ctx);
                ++depth;
            }
        }
    }
}

/*
 *  Every Process in the image, and where it is waiting.
 *
 *  The verdict above says "every process is blocked" and then shows the
 *  WORKERS, which between them name one process each -- and the process
 *  that matters when nothing can run is by definition not the one a worker
 *  is holding.  It is one of the others, on a Semaphore nobody is going to
 *  signal, and until now nothing said which or where: the ready lists are
 *  empty by the time the verdict fires, and a blocked process is reachable
 *  only from the semaphore it waits on, which is reachable only from it.
 *  So the object table is walked instead.
 *
 *  A walk of the whole heap, on the way out of a run that has already
 *  stopped, on the thread that is stopping it.  It costs a millisecond and
 *  it is the difference between a day's hunt and one look; the cost is
 *  paid once, and only by an image that is about to exit anyway.
 *
 *  Processes are found by class rather than by shape, and the class is
 *  taken from a Process this system already has in its hand rather than
 *  from a name lookup, so this works in a bootstrap that has no globals
 *  yet.  A subclass of Process would be missed, and there are none.
 */
void
ST_interp_dump_processes(void)
{
    st_oop      process_class;
    st_oop      p;
    unsigned    shown = 0;

    process_class = SCHED_active_process();
    if (!OM_is_object(process_class))
        return;
    process_class = OM_fetch_class(process_class);
    if (!OM_is_object(process_class))
        return;

    for (p = OM_first_object();
         p != ST_OOP_INVALID && shown < 4096;
         p = OM_next_object(p)) {
        st_oop      list;
        st_oop      ctx;
        long        priority = -1;
        unsigned    depth = 0;
        char        where[64] = "no list";

        if (!OM_is_object(p) || OM_fetch_class(p) != process_class)
            continue;
        if (OM_fetch_word_length(p) <= ST_PROCESS_MY_LIST)
            continue;
        ++shown;
        list = OM_fetch_pointer(ST_PROCESS_MY_LIST, p);
        ctx  = OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT, p);
        if (OM_is_int(OM_fetch_pointer(ST_PROCESS_PRIORITY, p)))
            priority = (long) OM_int_value(OM_fetch_pointer(ST_PROCESS_PRIORITY, p));
        if (OM_is_present(list)) {
            /*
             *  A Semaphore's excess count is the other half of the answer:
             *  a waiter on a semaphore that already owes it a signal is a
             *  different fault from a waiter on one that owes nothing.
             */
            if (OM_fetch_class(list) == ST_CLASS_SEMAPHORE
             && OM_fetch_word_length(list) > ST_SEMAPHORE_EXCESS_SIGNALS
             && OM_is_int(OM_fetch_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, list)))
                snprintf(where, sizeof where,
                         "Semaphore %#llx, excess %lld",
                         (unsigned long long) list,
                         (long long) OM_int_value(
                             OM_fetch_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, list)));
            else
                ST_print_object(list, where, sizeof where);
        }
        fprintf(stderr, "       process %#llx at priority %ld waiting on %s%s\n",
                (unsigned long long) p, priority, where,
                OM_is_present(ctx) ? "" : " (terminated: no context)");
        while (OM_is_present(ctx) && depth < BACKTRACE_LIMIT) {
            st_oop  method   = OM_fetch_pointer(ST_CTX_METHOD, ctx);
            st_oop  receiver = OM_fetch_pointer(ST_CTX_RECEIVER, ctx);
            char    name[200];

            if (!OM_is_present(method)
             || !name_method(receiver, method, name, sizeof name))
                snprintf(name, sizeof name, "?");
            fprintf(stderr, "           %s %s\n", depth ? "from" : "in", name);
            ctx = OM_fetch_pointer(ST_CTX_SENDER, ctx);
            ++depth;
        }
    }
}

/*
 *  A token is an oop the network layer carries without knowing what it is;
 *  its visitor takes a user pointer and ours does not, so the visitor of
 *  the moment sits in a static.  The root walk runs on one thread, at a
 *  safepoint, so a static is exactly enough.
 */
static om_visit_fn  token_visitor;

static void
visit_token(uintptr_t token, void *user)
{
    (void) user;
    token_visitor((st_oop) token);
}

/*
 *  ----------  Objects C holds across an allocation  ----------
 *
 *  See ST_hold in interp.h for why; this is the how.  A frame is linked
 *  onto this thread's chain on entry and off it on the way out, and the
 *  walk below reads every variable every frame names.  Bugs07 OM-5.
 */
void
ST_hold_enter(st_held *held)
{
    held->count = 0;
    held->outer = st_vm.held;
    st_vm.held  = held;
}

void
ST_hold_n(st_held *held, st_oop *first, unsigned n)
{
    /*
     *  A frame with no room left is a programming error at one call site,
     *  found the first time it runs; quietly not holding the variable is
     *  the fault this exists to close.
     */
    if (held->count >= ST_HELD_RANGES) {
        fprintf(stderr, "st2026: more than %u variables held in one C frame; "
                        "give the frame more room\n", (unsigned) ST_HELD_RANGES);
        abort();
    }
    held->range[held->count].first = first;
    held->range[held->count].n     = n;
    ++held->count;
}

void
ST_hold(st_held *held, st_oop *variable)
{
    ST_hold_n(held, variable, 1);
}

void
ST_hold_leave(st_held *held)
{
    /*
     *  Out of order means an inner frame was not left -- a return that
     *  skipped its ST_hold_leave -- and the chain now names a C frame that
     *  has returned, whose slots the next collection would read as
     *  variables.  Stopping here names the fault; carrying on would turn it
     *  into a heap corruption somewhere else.
     */
    if (st_vm.held != held) {
        fprintf(stderr, "st2026: a held C frame was left out of order; an "
                        "inner frame returned without ST_hold_leave\n");
        abort();
    }
    st_vm.held = held->outer;
}

static void
visit_held(const st_held *chain, om_visit_fn visit)
{
    for (; chain; chain = chain->outer) {
        unsigned    r;
        unsigned    k;

        for (r = 0; r < chain->count && r < ST_HELD_RANGES; ++r) {
            for (k = 0; k < chain->range[r].n; ++k)
                visit(chain->range[r].first[k]);
        }
    }
}

static void
forward_held(st_held *chain, om_forward_fn target, const void *forward)
{
    for (; chain; chain = chain->outer) {
        unsigned    r;
        unsigned    k;

        for (r = 0; r < chain->count && r < ST_HELD_RANGES; ++r) {
            for (k = 0; k < chain->range[r].n; ++k) {
                st_oop  was = chain->range[r].first[k];
                st_oop  now = target(was, forward);

                if (now != was)
                    chain->range[r].first[k] = now;
            }
        }
    }
}

void
ST_interp_forget_registers(void)
{
    st_held                    *held    = st_vm.held;
    struct st_compile_roots    *compile = st_vm.compile_roots;
    unsigned                    hands   = st_vm.hands_slot;

    memset(&st_vm, 0, sizeof st_vm);
    st_vm.held          = held;
    st_vm.compile_roots = compile;
    /*
     *  And the scheduler's row, which belongs to the thread's registration
     *  and not to its registers.  The -eval driver registers and then
     *  clears, and the clear left a registered thread with no row: nothing
     *  could ask it to look at the ready lists (SCHED-10), so a process the
     *  image had ready above the expression's priority -- the finalization
     *  process, at 5 -- did not run until the expression waited, and C did
     *  not know the Semaphore that process waits on (Bugs08 OM-18).
     */
    st_vm.hands_slot    = hands;
}

/*
 *  The same between two runs in one heap, letting go of the counts the
 *  registers hold (Bugs11 SIDE-13).
 *
 *  Three registers hold a count for as long as they name something: the
 *  active context (ST_set_active_context), the active process (the switch
 *  in SCHED_check_process_switch lets go of the one it leaves) and the
 *  nominated process (SCHED_transfer_to).  Every run of the interpreter
 *  that empties one releases what it held -- do_return, the switch,
 *  ST_interp_drop_context -- and the collector counts all three as roots.
 *  The bootstrap's run_method_with and -eval's driver cleared them with
 *  the memset above between runs, which gave none of the counts back: the
 *  last run's context, and everything only it held, stayed allocated and
 *  counted until the next collection found it unreachable -- at every one
 *  of the bootstrap's runs, ten thousand classify:under: sends among
 *  them, and at every doctest -- a state no run of the interpreter makes,
 *  and one that would hide a count lost elsewhere for as long as it
 *  lasted (SIDE-7, which test_image's harness had for the same reason).
 *
 *  Less the answer.  The last run's answer is st_vm.return_value, which
 *  do_return sets with no count of its own -- a root, like the variables
 *  C holds with ST_hold, which the collector counts and nothing releases
 *  -- and the context it was answered from is very often the only
 *  object counting it (the slot it was popped from).  The callers read
 *  it into a C variable and go on running sends before they store it:
 *  the bootstrap's workspace and organization, -eval's answer asked for
 *  its printString, a test's value.  Released with that context, it
 *  would be freed under them, since with no workers a count that reaches
 *  zero frees at once.  So it is given the count the collector's root
 *  visit gives it, first: it stays allocated until a collection, which
 *  sees whatever C still holds, settles it -- one count too high where
 *  nothing reads it any more, the state a collection leaves every root C
 *  holds in, and never one too low.  Giving the register a count of its
 *  own instead would have to be given back when the register is emptied,
 *  at the start of the next run, which is where the callers are still
 *  reading the answer.
 *
 *  Not for a heap that has just been made or loaded: there the registers
 *  name entries of the heap that was, and releasing them would take a
 *  count from whatever the new heap keeps at those entries -- test_trace
 *  loads the Xerox image twice in one process, test_bootstrap builds
 *  twice.  ST_interp_init and BOOT_build forget them instead.
 */
void
ST_interp_clear_registers(void)
{
    st_oop  context = st_vm.active_context;
    st_oop  process = st_vm.active_process;
    st_oop  nominee = st_vm.new_process;
    st_oop  answer  = st_vm.return_value;

    ST_interp_forget_registers();
    OM_increase_ref(answer);
    OM_decrease_ref(context);
    OM_decrease_ref(process);
    OM_decrease_ref(nominee);
}

/*
 *  The run's own process (Bugs10 INTERP-6): the one process whose return
 *  off the bottom of its stack is the end of the run rather than of a
 *  process.  See do_return.  Named by the driver that made or adopted it,
 *  and counted while named, so that its oop cannot be some later
 *  process's.  Written by one thread before the others run anything, or
 *  with none running; read by every worker on a return off a bottom.
 *  Declared here, above provide_roots, which visits it (Bugs11 SIDE-13).
 */
static st_atomic_ptr    own_process;

static void
provide_roots(om_visit_fn visit)
{
    unsigned    i;
    int         registered = 0;

    /*
     *  Every thread's active context, not just this one's.  A collection
     *  runs with all of them parked, so reading the table here is safe --
     *  and missing an entry would free another thread's entire stack.
     */
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

        if (vm) {
            visit(vm->active_context);
            /*  And the processes only this worker's scheduler holds.  */
            visit(vm->active_process);
            visit(vm->new_process);
            /*  And the literals of a compile it is in the middle of.  */
            COMPILE_visit_roots(vm->compile_roots, visit);
            /*  And whatever its C is holding across an allocation.  */
            visit_held(vm->held, visit);
            if (vm == &st_vm)
                registered = 1;
        }
    }
    /*
     *  And this thread's, when it is not registered.
     *
     *  Registration happens in ST_interp_init, which the -run path calls
     *  and the -eval path does not -- so a collection during a doIt walked
     *  a table with nothing in it and freed the doIt's own context and
     *  method, and the interpreter carried on reading bytecodes out of
     *  memory that had been handed back.  It stayed hidden because nothing
     *  could ASK for a collection from Smalltalk until weak references
     *  needed one, and an automatic collection only happens when the table
     *  fills.
     *
     *  Registering in the right places is the other half and is done; this
     *  is the half that cannot be forgotten by a future caller, because the
     *  thread doing the collecting is always the thread that is running.
     *
     *  Only when the loop above has not visited them already (Bugs11
     *  SIDE-16).  Every visit is a count -- mark_visit adds one, and the
     *  collector rebuilds every count from nothing but these visits and
     *  the heap's own references -- so a register visited twice comes out
     *  of the collection counted twice for the one count it holds.  These
     *  three were visited here whether or not the loop had visited them,
     *  and the thread that collects is nearly always registered: every
     *  worker under -serve, the desktop's thread under -run.  So after
     *  each collection that thread's active context was counted one above
     *  its holders (3 for the register and one Array, in test_bootstrap's
     *  test_bugs11_side16), and the return that let go of it took it to
     *  one and not to nothing: the context, and through its sender field
     *  every context below it, the whole stack the collection ran on,
     *  stayed allocated after it had returned, until the next collection
     *  found it unreachable.  Held variables and compile roots hold no
     *  count of their own, and one visit gives each the one count any root
     *  C holds is given; two gave two.  One visit for each register is
     *  never fewer than the counts its slot holds, which is one, so no
     *  count comes out lower than its holders for this.
     */
    if (!registered) {
        visit(st_vm.active_context);
        COMPILE_visit_roots(st_vm.compile_roots, visit);
        visit_held(st_vm.held, visit);
    }
    /*
     *  And this thread's active process, when the loop above has not
     *  visited it already.  The register holds a count -- the switch in
     *  SCHED_check_process_switch lets go of it when another process
     *  becomes active (`OM_decrease_ref(was)') -- and a collection
     *  rebuilds every count from this walk, so a count the walk does not
     *  give back is one the switch takes away from what the process's
     *  other holders own.  An unregistered thread is test_image's doIt
     *  and the bootstrap's class initializers (BOOT_run_initializers'
     *  run_method_with); there a collection left the running process one
     *  count short, the next switch away left it with one fewer count than
     *  references, and with no workers a count that reaches zero frees at
     *  once: the process was freed while it waited on a Semaphore or a
     *  ready list, and the removal that woke it wrote into the freed
     *  header.  test_image aborted in `double free or corruption (!prev)'
     *  inside Bugs10 SIDE-66's check, which makes a 1 ms Delay loop at
     *  priority 5 contend with the doIt for a Semaphore 300 times -- in
     *  three full runs out of four on the tree of Bugs11 SCHED-1, and in
     *  the first or second of ten repetitions of the check on the tree
     *  before it (found alongside Bugs11 SCHED-1).  Visited once and not
     *  twice: a registered thread's register was counted by the loop.
     *  And its nominee likewise, which SCHED_transfer_to counts: an
     *  unregistered thread's is visited only here.
     */
    if (!registered) {
        visit(st_vm.active_process);
        visit(st_vm.new_process);
    }
    /*
     *  And what the last run answered.  A run that returned off the bottom
     *  of its stack leaves its answer here and nowhere else the walk can
     *  see -- the context it was popped from is no longer the active one
     *  -- and the bootstrap reads it after the run and goes on allocating
     *  (Bugs07 OM-5).  A caller that keeps it past the next run holds it
     *  in a variable of its own, because the next run clears this.
     */
    visit(st_vm.return_value);
    /*
     *  And the run's own process, whose count ST_interp_set_own_process
     *  takes and gives back (Bugs11 SIDE-13).  It was not visited, so
     *  every collection while a process was named dropped that count, and
     *  naming another -- or none, as -eval's driver does after the run --
     *  then gave back one the process no longer had: after `Smalltalk
     *  garbageCollect' in an -eval the expression's own Process was
     *  counted 2 for its three holders, and was freed when the driver
     *  put the image's active process back, while the active-process
     *  register still named it; the next evaluation's compiled method
     *  took its entry, and the register clear that lets go of the
     *  process's count (see ST_interp_clear_registers) freed the method
     *  in the middle of the answer's printString.  The count it said
     *  kept the oop from being some later process's kept it only until
     *  the first collection.
     */
    visit((st_oop) ST_load_acquire(&own_process));
    visit(GFX_display_form());
    visit(SCHED_input_semaphore());
    visit(SCHED_timer_semaphore());
    /*
     *  The Semaphores the network layer will signal, and the ones already
     *  queued for delivery.  Held in C -- a socket table and the async
     *  queue -- and reachable from nowhere in the image once the Socket
     *  that owned them is dropped; visited here directly, beside the timer
     *  semaphore, rather than through extra_roots, which a -run has none
     *  of and a socket can be opened from any mode.
     */
    token_visitor = visit;
    NET_visit_tokens(visit_token, NULL);
    SCHED_visit_async_roots(visit);
    /*
     *  This thread's nominee, SCHED_pending_process, was visited here as
     *  well as by the loop, and came out of every collection on a
     *  registered thread counted once more than the one count its
     *  register holds (Bugs11 SIDE-16): it is st_vm.new_process, visited
     *  once, above, either way.
     */
    /*
     *  And every VM-state slot, each once (Bugs08 OM-11).  These were named
     *  one by one, and the list stopped at slot 5: #corruptMethod, slot 6,
     *  added with image version 6 and counted by the bootstrap like the
     *  others, was never visited.  The collector zeroes every count and
     *  rebuilds it from what the roots reach, so the VM's reference to the
     *  Symbol went uncounted at every collection; once the method, the
     *  organization and the Symbol table let go of it the Symbol was
     *  reclaimed under the slot, corrupt_method sent whatever took its
     *  entry, and an image saved after that would not load (`VM state
     *  slot 6 holds 0x709e, which is not an object').  A loop, so that the
     *  next slot cannot be left out the same way.  All but the held
     *  processes, which the threaded collector visits itself, before any
     *  root provider is installed (Bugs08 SCHED-6): visited here too it
     *  would be counted twice, and its Array never freed.
     */
    {
        unsigned    slot;

        for (slot = 0; slot < ST_VM_STATE_SLOTS; ++slot)
            if (slot != ST_VM_HELD_PROCESSES)
                visit(st_om_vm_state[slot]);
    }
    if (extra_roots)
        extra_roots(visit);
}

/*
 *  ----------  The other side of a one-way become  ----------
 *
 *  OM_forward_identity rewrites every reference in the heap.  These two
 *  answer for the references that are NOT in the heap: the interpreter's
 *  registers, and the handful of objects C holds in variables of its own.
 *
 *  They are split into `can this be forwarded at all' and `forward it',
 *  asked in that order, because a refusal has to be a refusal -- the
 *  primitive fails and nothing has moved.  Doing it the other way would
 *  mean discovering half way through the sweep that the answer was no.
 */
/*
 *  Thread-local, because this predicate is asked outside a safepoint.
 *
 *  ST_interp_forward_forbidden runs on whichever worker is asking, and
 *  primitive 249 asks it once per element of a bulk forward with every other
 *  worker still running.  Two workers asking at once through one pair of
 *  globals answer each other's question: the first stores its oop, the
 *  second overwrites it, and the first reads a `found' that belongs to a
 *  search it did not make.  That is a wrong answer, not merely a race the
 *  sanitizer would name -- a legitimate become: refused, or worse, a
 *  forbidden one allowed.
 */
static _Thread_local st_oop   probe_for;
static _Thread_local int      probe_found;

static void
probe_visit(st_oop p)
{
    if (p == probe_for)
        probe_found = 1;
}

int
ST_interp_swap_forbidden(st_oop p)
{
    unsigned    i;

    if (!OM_is_object(p))
        return 1;
    /*
     *  A context or a method that some worker is executing IN.  The
     *  interpreter caches an instruction pointer into the method's
     *  bytecodes and a stack limit from the context's length, and both stop
     *  meaning anything the moment the object underneath them changes.
     *  Nothing sensible forwards either; refusing says so rather than
     *  leaving a worker reading freed memory.
     *
     *  And the PROCESS a worker is running, for a reason of the same shape
     *  one step out.  A worker holds its process as an oop and writes to
     *  its body without looking again -- suspendedContext when it parks it,
     *  myList when it files it -- so a swap under a running process lands
     *  those writes in the OTHER process's body, and the two then take each
     *  other's places at whatever moment each next touches the scheduler.
     *  Nothing crashes: the process simply stops being the one it was, some
     *  way into a method, with no diagnostic and no way back (Bugs4 MEM-5).
     *  A process this worker has already published as pending was refused
     *  below from the start; the one it is actually EXECUTING was not.
     */
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

        if (vm && (p == vm->active_context || p == vm->home_context
                || p == vm->method || p == vm->active_process))
            return 1;
    }
    if (p == st_vm.active_context || p == st_vm.home_context
     || p == st_vm.method || p == st_vm.active_process)
        return 1;
    /*
     *  Any context at all, and any process the scheduler holds (Bugs6
     *  OM-3).  The pins above cover the context a worker is executing
     *  NOW; every context below it in the sender chain, the home a block
     *  returns to, and the suspendedContext of a process waiting on a
     *  Semaphore or a Delay were all accepted, and `thisContext
     *  becomeForward: x' is always the chain case, because becomeForward:
     *  is itself an activation whose sender is the block's context.  The
     *  sweep rewrote the sender slot to the Object, and on return
     *  set_active_context was handed something that is not a context and
     *  stopped the image.  A context's identity is its place in a chain
     *  that the interpreter walks by oop, so none of them may change
     *  identity -- Pharo refuses the same -- and a process on a
     *  Semaphore or ready list, in a worker's hands or named by a detach
     *  is linked THROUGH its own body (nextLink), which a forward does not
     *  move: the list went on naming an Object, and the timer resumed it.
     *  A process on no list and in nobody's hands is held by Smalltalk
     *  alone and is an ordinary object here.
     */
    if (OM_fetch_class(p) == ST_CLASS_METHOD_CONTEXT
     || OM_fetch_class(p) == ST_CLASS_BLOCK_CONTEXT)
        return 1;
    if (SCHED_holds_process(p))
        return 1;
    /*
     *  Held by C in variables with no setter this can reach.  Each one has
     *  a single owner elsewhere in the system, and a forward would leave
     *  that owner holding a freed object.
     */
    if (p == GFX_display_form() || p == SCHED_input_semaphore()
     || p == SCHED_timer_semaphore() || p == SCHED_pending_process())
        return 1;
    /*
     *  The ProcessorScheduler, and the Semaphore the finalization process
     *  waits on (Bugs08 OM-9).  Only the scheduler's association is a
     *  guaranteed pointer, and C reads the scheduler's quiescentProcessLists
     *  and activeProcess through it at every switch: `Processor
     *  becomeForward: Object new' was accepted and the next fork stopped
     *  the image (`activePriority' not understood by an Object, then every
     *  process blocked), and a swap with `ProcessorScheduler basicNew' the
     *  same way, with `priority too high'.  The mourn Semaphore is held by
     *  C (finalize.c) like the input and timer Semaphores above: swapped
     *  or forwarded, the body the finalization process waits on moved to
     *  an object nobody signals and finalization was over for the run.
     */
    if (p == SCHED_scheduler() || p == OM_mourn_semaphore())
        return 1;
    /*  A Semaphore the socket table names: the I/O thread will signal it.  */
    if (NET_holds_token((uintptr_t) p))
        return 1;
    return 0;
}

/*
 *  And the same question for a FORWARD, which is the swap's question plus
 *  one more.
 *
 *  The extra one is everything the bootstrap holds -- its symbol table and
 *  its class table, C arrays of oops with no setter this can reach.
 *  Forwarding rewrites references, and it cannot rewrite those, so an object
 *  in either would be left named by a table pointing at a dead entry.
 *
 *  A SWAP does not ask this, and that distinction is the difference between
 *  a working image and fifty-five thousand refusals.  Swapping exchanges
 *  BODIES and leaves every object pointer naming a live object, so a C array
 *  of oops is as valid afterwards as before -- and Smalltalk itself is in
 *  that array, while SystemDictionary>>grow is a become:, so every global
 *  defined at run time goes through one.  What a swap must still refuse is
 *  an object whose BODY some C register has cached a raw pointer into,
 *  which is what the test above covers.
 */
int
ST_interp_forward_forbidden(st_oop p)
{
    if (ST_interp_swap_forbidden(p))
        return 1;
    if (extra_roots) {
        probe_for   = p;
        probe_found = 0;
        extra_roots(probe_visit);
        probe_for = ST_OOP_INVALID;
        if (probe_found)
            return 1;
    }
    return 0;
}

/*
 *  Each register is looked up once, in the whole forward, and written only
 *  when it changes.  A forward is one mapping applied at once (Bugs07
 *  OM-4): asked pair by pair, a register holding `a' in `{a. b}' forwarded
 *  to `{b. c}' became `b' at the first pair and `c' at the second.
 */
static void
forward_register(st_oop *reg, om_forward_fn target, const void *forward)
{
    st_oop  now = target(*reg, forward);

    if (now != *reg)
        *reg = now;
}

void
ST_interp_forward_roots(om_forward_fn target, const void *forward)
{
    unsigned    i;

    /*
     *  Every worker's registers, not just this one's -- they are all parked
     *  at a safepoint, which is the only moment another thread's register
     *  file may be written.
     *
     *  active_context, home_context and method are not here: they are the
     *  set ST_interp_forward_forbidden refuses, so by the time this runs
     *  none of them can be a source.
     */
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

        if (!vm)
            continue;
        forward_register(&vm->receiver, target, forward);
        forward_register(&vm->message_selector, target, forward);
        forward_register(&vm->new_method, target, forward);
        forward_register(&vm->return_value, target, forward);
        forward_register(&vm->active_process, target, forward);
        forward_register(&vm->new_process, target, forward);
        forward_held(vm->held, target, forward);
    }
    /*
     *  And this thread's, registered or not: the -eval path never registers
     *  and is exactly where a doIt sends becomeForward:.
     */
    forward_register(&st_vm.receiver, target, forward);
    forward_register(&st_vm.message_selector, target, forward);
    forward_register(&st_vm.new_method, target, forward);
    forward_register(&st_vm.return_value, target, forward);
    forward_register(&st_vm.active_process, target, forward);
    forward_register(&st_vm.new_process, target, forward);
    forward_held(st_vm.held, target, forward);
}

#ifdef ST_OM_MT
/*
 *  Whether `context' is on the chain that starts at `top'.  Bounded, and
 *  shape-checked at each step, because the chain is read from fields the
 *  image can write (a Process's suspendedContext is an instance variable).
 */
static int
context_on_chain(st_oop top, st_oop context)
{
    uint32_t    hops = (uint32_t) ST_load_relaxed(&st_om_table_limit);

    while (hops-- > 0 && OM_is_present(top) && OM_pointer_bit(top)
           && OM_fetch_word_length(top) > ST_CTX_SENDER) {
        if (top == context)
            return 1;
        top = OM_fetch_pointer(ST_CTX_SENDER, top);
    }
    return 0;
}

/*
 *  Whether a process still holds the emergency reserve it was given in
 *  `context' -- the frame whose send could not be made, where #outOfMemory
 *  was sent and its answer goes -- which is whether that frame is still on
 *  the process's stack (Bugs07 OM-2; om_mt.c says why the list asks).
 *
 *  Asked by the collector at its safepoint, with every worker parked, so
 *  the registers in each interpreter's struct are the truth.  A process a
 *  worker is running has its stack there and not in its suspendedContext,
 *  which is only written when it is parked; one that no worker runs has it
 *  in its suspendedContext, and nil there is a process that has ended.  A
 *  worker that has never switched runs the image's own activeProcess with
 *  a nil active_process, so for that process those workers' stacks are
 *  searched too -- a frame is on one stack only, so finding it there is
 *  finding it on this process's.
 */
static int
reserve_still_spent(st_oop process, st_oop context)
{
    st_oop      image_active = SCHED_image_active_process();
    unsigned    i;

    if (st_vm.active_process == process)
        return context_on_chain(st_vm.active_context, context);
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

        if (vm && vm->active_process == process)
            return context_on_chain(vm->active_context, context);
    }
    if (process == image_active) {
        if (!OM_is_present(st_vm.active_process)
         && context_on_chain(st_vm.active_context, context))
            return 1;
        for (i = 0; i < MAX_INTERPRETERS; ++i) {
            st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

            if (vm && !OM_is_present(vm->active_process)
             && context_on_chain(vm->active_context, context))
                return 1;
        }
    }
    return context_on_chain(OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT,
                                             process), context);
}

/*
 *  Each frame on the chain that starts at `top', the innermost first,
 *  until `visit' answers zero; bounded and shape-checked as
 *  context_on_chain is.
 */
ST_COLD static void
visit_chain(st_oop top, om_frame_visitor visit, void *arg)
{
    uint32_t    hops = (uint32_t) ST_load_relaxed(&st_om_table_limit);

    while (hops-- > 0 && OM_is_present(top) && OM_pointer_bit(top)
           && OM_fetch_word_length(top) > ST_CTX_SENDER) {
        if (!visit(top, arg))
            return;
        top = OM_fetch_pointer(ST_CTX_SENDER, top);
    }
}

/*
 *  The frames of `process''s stack, for the object memory's question of
 *  what a process keeps (the stack hook, om_mt.c's kept_held; Bugs10
 *  OM-1, the bystander told by position).  Found where
 *  reserve_still_spent looks, and at the same safepoint: the worker
 *  running it, or for the image's own activeProcess every worker that has
 *  never switched as well, and its suspendedContext.  A frame is on one
 *  stack only, so a chain walked that is not this process's names no
 *  frame of it.  Cold, as kept_unheld_rounds is, so that adding it does
 *  not move the interpreter's loop (st_port.h); and reserve_still_spent's
 *  search repeated, not rewritten as a walk of this, which would move
 *  that function's code in the ordinary text, beside the loop.
 */
ST_COLD static void
process_frames(st_oop process, om_frame_visitor visit, void *arg)
{
    st_oop      image_active = SCHED_image_active_process();
    unsigned    i;

    if (st_vm.active_process == process) {
        visit_chain(st_vm.active_context, visit, arg);
        return;
    }
    for (i = 0; i < MAX_INTERPRETERS; ++i) {
        st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

        if (vm && vm->active_process == process) {
            visit_chain(vm->active_context, visit, arg);
            return;
        }
    }
    if (process == image_active) {
        if (!OM_is_present(st_vm.active_process))
            visit_chain(st_vm.active_context, visit, arg);
        for (i = 0; i < MAX_INTERPRETERS; ++i) {
            st_interp  *vm = (st_interp *) ST_load_acquire(&interpreters[i]);

            if (vm && !OM_is_present(vm->active_process))
                visit_chain(vm->active_context, visit, arg);
        }
    }
    visit_chain(OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT, process),
                visit, arg);
}
#endif

/*
 *  The innermost frame of the running stack that is running an unwind
 *  block or a section of a library lock, or nil: the one question the
 *  VM asks before it raises one of its own errors in place of a send --
 *  OutOfMemory at an allocation (cleanup_lift_locked in src/om/om_mt.c)
 *  and RecursionDepthExceeded at an activation (depth_stops_activation)
 *  -- because an unwind block is disarmed before it runs and an error
 *  raised inside it abandons it for good.  Found beside Bugs10 OM-2: a loop interning Symbols, told
 *  OutOfMemory in runUnwindBlock's first send after the disarm of
 *  Mutex>>release's frame, left the Symbols lock with no owner and its
 *  semaphore unsignalled, and the next asSymbol waited for ever (the
 *  Symbols lock left held by an OutOfMemory).
 *
 *  Every unwind block runs inside ContextPart>>runUnwindBlock --
 *  ensure:'s own normal path, Exception>>unwindTo:, return:, resume:,
 *  aboutToReturn:through: and a terminate's unwind all send it -- and it
 *  is sent to the frame whose block it runs, an ensure: or ifCurtailed:
 *  frame, marked 198.  So a method activation whose RECEIVER is a frame
 *  marked 198 is runUnwindBlock, or hasReturnedFromCurtailedReceiver
 *  that it sends to the same frame, and everything above it is the block
 *  being run; Process>>unwindBlockInProgressFrom: asks the same question
 *  of a stopped process by the method's identity.  The receiver and not
 *  a mark of runUnwindBlock's own, because a mark is a failing primitive
 *  tried at every send of it, twice in every Mutex>>critical:, and this
 *  costs nothing until an error is about to be raised.  What else is ever
 *  sent to such a frame -- tempAt:, a debugger printing it -- is a few
 *  sends long, and an error put off while one runs is raised at the next
 *  refusal instead.
 *
 *  And one frame before that: an ensure: frame sending runUnwindBlock to
 *  itself, which is ensure:'s normal path once its block has returned --
 *  `result := self value.  thisContext runUnwindBlock.  ^result' -- and
 *  which no frame above it yet says (Bugs10 SIDE-6).  An error raised in
 *  place of that send leaves the frame armed, so the block does run, but
 *  only when the error unwinds past it, and a handler runs before that:
 *  Mutex>>release, `[owner := nil] ensure: [semaphore signal]', sent
 *  outside any unwind block -- Monitor>>waitForChange's, or a program's
 *  own acquire and release -- was told OutOfMemory there in 12 of 46
 *  trials of a sweep near the table's ceiling, with owner nil and the
 *  semaphore not yet signalled, and a handler that took the same Mutex
 *  waited for a signal only its own unwind would send: for good, and
 *  nothing said why, since an owner of nil is a free Mutex to the
 *  re-entry check.  The send is told apart by what it is sent to: the
 *  running frame is marked 198 and the top of its stack is the frame
 *  itself, pushed by `thisContext', which is the receiver of a unary
 *  send in flight; the other send ensure: makes, `self value', has the
 *  block on top.  The depth ceiling cannot reach it -- `self value' is
 *  made at the same depth and would have been refused first -- but an
 *  allocation can, and the frame answered is the ensure: frame, which
 *  returns as soon as the block has run.
 *
 *  And a frame marked 196: Delay class>>holdingAccessProtect: or
 *  holdingAccessProtectForSnapshot:thenGiveBack:, inside which the
 *  process holds the timer queue's lock, AccessProtect, or is on its way
 *  to it or from it (Bugs10 SIDE-11, the owner's decision of 2026-11-28).
 *  An error raised there reached a handler with the lock held, and a
 *  handler that waited on a Delay -- a retry's pause, a timeout -- waited
 *  for the lock it held, a Semaphore nobody takes twice: for good, and
 *  every Delay in the image behind it.  A recursion that waited on a
 *  Delay at its bottom under `on: RecursionDepthExceeded do:', the
 *  handler pausing a millisecond, stopped with `every process is
 *  blocked', told at the depth ceiling in SmallInteger>>digitLength
 *  inside armTimer inside activate inside the section, at four depths of
 *  91 around a ceiling of 2000; and told OutOfMemory, a Delay wait in a
 *  loop that kept an object a turn, the table filled to within 600
 *  entries of its ceiling, reached its handler holding the lock at 9 to
 *  16 trials of 40.  Put off, the section is finished on the reserve or
 *  within half the allowance, and the error is raised at the first
 *  refusal or activation over the ceiling after the frame has returned,
 *  with the lock given back.  A mark, unlike runUnwindBlock's receiver,
 *  is a failing primitive tried at every send, and these are sent once
 *  for a wait, once more for a wait cut short, and once for a tick of the
 *  timing process, which takes the lock through holdingAccessProtect:
 *  for this.  The sections raise no error of their own: a refusal is
 *  decided inside and raised once the lock is given back (Delay>>
 *  scheduleMarking:), so nothing but what is put off here could reach a
 *  handler with the lock held.
 *
 *  And the same mark on LibraryLocks' nine holding...: methods (Bugs10
 *  SIDE-20), inside which the process holds the lock on the Symbol
 *  table, Smalltalk's entries, the method dictionaries, the Transcript,
 *  the dependents table, the open directories, the source files, what a
 *  class definition writes, or the weak dictionaries.  These are the
 *  locks code takes without asking for one -- asSymbol, Smalltalk
 *  at:put:, Transcript show: -- and a handler is code of that kind: told
 *  inside the section, a handler that interned a Symbol or wrote a global
 *  took the same Mutex again and was refused as a re-entry, `Mutex is
 *  already held by this process' raised inside the handler, where its
 *  on:do: no longer guards (3 or 4 depths of 91 around a ceiling of 2000
 *  for the Symbol lock and 2 to 4 for the globals lock; 3 and 9 or 10
 *  trials of 40 of sweeps near the table's ceiling); the three that are
 *  Monitors let it in instead, into a section half done.  Put off, the
 *  section finishes in the same bounded room and the error is raised once
 *  the lock is given back.  No lock that belongs to an object the program
 *  holds is marked -- a SharedQueue's, a Promise's, a Mutex of its own --
 *  so a runaway inside the program's own critical: is told where it is.
 *
 *  Bounded, as every walk down a chain is (Bugs08 INTERP-2); and bounded
 *  further when asked -- put_off_frame_below's `hops' -- for a frame near
 *  the top of the stack (put_off_frame_within, Bugs11 OM-3).
 *
 *  `*above', when asked for, is how many frames lie above the one
 *  answered -- its depth is st_vm.call_depth less that -- so that the
 *  depth ceiling can keep what it found (put_off_frame_cached, Bugs11
 *  INTERP-3).
 */
static int
ensure_unwinding_itself(void)
{
    st_oop  ctx = st_vm.active_context;

    return ST_context_primitive(ctx) == 198
        && st_vm.stack_pointer >= ST_CTX_TEMP_FRAME_START
        && st_vm.stack_pointer < OM_fetch_word_length(ctx)
        && OM_fetch_pointer(st_vm.stack_pointer, ctx) == ctx;
}

static st_oop
put_off_frame_below(int *above, uint32_t hops)
{
    st_oop      ctx = st_vm.active_context;
    int         n   = 0;

    if (above)
        *above = 0;
    if (ensure_unwinding_itself())
        return ctx;
    while (OM_is_present(ctx) && hops-- > 0) {
        if (OM_fetch_class(ctx) == ST_CLASS_METHOD_CONTEXT
         && ((OM_fetch_word_length(ctx) > ST_CTX_RECEIVER
              && ST_context_primitive(OM_fetch_pointer(ST_CTX_RECEIVER, ctx))
                    == 198)
             || ST_context_primitive(ctx) == 196)) {
            if (above)
                *above = n;
            return ctx;
        }
        ctx = ST_sender_of(ctx);
        ++n;
    }
    return ST_NIL;
}

#ifdef ST_OM_MT
/*
 *  The whole walk, for the OutOfMemory cleanup hook (OM_set_cleanup_hooks,
 *  the 64-bit memory's alone); the depth ceiling keeps what it finds
 *  (put_off_frame_cached).
 */
static st_oop
put_off_frame(void)
{
    return put_off_frame_below(NULL, ST_sender_walk_limit());
}
#endif

#ifdef ST_OM_MT
/*  Whether `context' is on the running stack: a silent lift's question.  */
static int
on_running_stack(st_oop context)
{
    return context_on_chain(st_vm.active_context, context);
}
#endif

void
ST_interp_install_roots(om_root_provider extra)
{
    extra_roots = extra;
    OM_set_root_provider(provide_roots);
#ifdef ST_OM_MT
    OM_set_reserve_hooks(reserve_still_spent, SCHED_active_process);
    OM_set_cleanup_hooks(put_off_frame, on_running_stack);
    OM_set_stack_hook(process_frames);
#endif
    OM_set_root_forwarder(ST_interp_forward_roots, ST_interp_forward_forbidden);
    OM_set_swap_guard(ST_interp_swap_forbidden);
}

/*
 *  Write this worker's registers into its active context -- unless the
 *  worker has parked that process and handed it on.  Then the context is
 *  one another worker may be executing, and the registers here are stale
 *  by exactly as much as that worker has since done.  The safepoint poll
 *  calls this on every worker before a collection, idle workers included,
 *  and an idle worker is precisely one whose last process was parked and
 *  taken: every collection wrote a parked process's old registers over a
 *  running one's, and it looked like anything -- a SortedCollection whose
 *  compare answered nil, Smalltalk reading as nil, a frame overflowed.
 *  The scheduler's own switch already skipped the store for a disowned
 *  process; this makes every caller skip it.
 */
void
ST_store_active_context(void)
{
    if (st_vm.disowned)
        return;
    store_context_registers();
}

static int max_call_depth(void);

/*
 *  The depth of a parked process's stack, kept from its switch out to its
 *  switch in (Bugs09 INTERP-7).
 *
 *  A switch set the arriving stack's depth by walking it to the bottom,
 *  through the object table, about 15 ns a frame: 2.2 ms for a
 *  150,000-frame stack on every resumption.  A process that is deep for
 *  good reason and shares its worker with anything that wakes often -- the
 *  Delay timer, a ticker, an I/O-signalled process -- paid it every time
 *  it came back: 3,000,000 iterations at the bottom of 150,000 frames took
 *  1,875 ms beside a 2 ms ticker against 893 ms without, and once the walk
 *  is longer than the time between preemptions the process makes almost
 *  no progress at all.
 *
 *  A context's depth is a fact about the context object: one more than
 *  its sender's, which stays what it was for as long as nothing writes a
 *  sender in the chain below it.  So whatever parks a process writes
 *  down the context it parks, with its depth -- the switch, and
 *  store_active_for_suspension in src/sched/st_sched.c, which parks a
 *  process before a wait or a preemption publishes it and is the way
 *  most switches begin -- and the switch in takes the depth from there
 *  when the context arriving is the one written down -- the same oop
 *  with the same identity hash, so that an entry freed and given to
 *  another object does not pass for it -- and no sender anywhere has been
 *  written since, by a primitive or a bytecode that can write one into a
 *  context it is not running (ST_chain_edited: instVarAt:put:, a
 *  receiver-variable store whose receiver is a context, become: with a
 *  context on either side).  Those are the Debugger's, the simulator's
 *  and a terminate from outside, and each costs the next switch of every
 *  process one walk; a become: of anything else is not one, which
 *  matters, because Set>>grow and its kind become their larger copies
 *  some two hundred times a second in ordinary work.  Anything else
 *  -- no entry, other processes' in its slot, a context this process
 *  never parked -- walks, as every switch did.  The memo is a cache and a
 *  miss is only the old cost: the told flag, which the walk cannot always
 *  read from the stack, is kept by process as well (keep_told, Bugs11
 *  INTERP-1).
 *
 *  The walk was also where a chain that loops was found at a switch
 *  (ST_stack_depth); a loop is made only by writing a sender, which
 *  walks.
 *
 *  Two records to a slot (Bugs11 SIDE-12).  A slot is chosen by the low
 *  ten bits of the process's oop, and it held one record, so two
 *  processes that alternated and shared a slot -- a deep process and the
 *  waiter it wakes, the pair Bugs09 INTERP-7 was about -- each wrote over
 *  the other's record at every park, and both walked at every switch:
 *  test_image's INTERP-7 check, two hundred switches back to 20,000
 *  frames, walked 4,001,604 frames where it walks 2 when they do not
 *  share, and about one fresh process in six hundred landed in its
 *  waker's slot.  Which one did was fixed by everything allocated
 *  before, so a change anywhere in the library could put the check's
 *  waiter there.  A slot keeps two records now: a park writes over its
 *  own process's record, else a free one -- the switch in frees the one
 *  it reads -- else the one written less recently, so the pair keep
 *  both and only a third process parking into the same slot between
 *  them costs a walk.
 */
#ifdef ST_OM_MT
#define DEPTH_SLOTS     1024u   /*  a power of two  */
#define DEPTH_WAYS      2u      /*  records to a slot: see depth_way_for_park  */

typedef struct {
    st_oop          process;        /*  0 or ST_NIL: free  */
    st_oop          context;
    uint32_t        hash;
    unsigned        epoch;
    int             depth;
    int             told;
    st_oop          put_off_ctx;    /*  st_vm's, see put_off_frame_cached  */
    uint32_t        put_off_hash;
    int             put_off_depth;
    unsigned        put_off_epoch;
} depth_memo;

typedef struct {
    st_atomic_int   busy;
    unsigned        newer;          /*  the way written last  */
    depth_memo      way[DEPTH_WAYS];
} depth_slot;

static depth_slot   depth_slots[DEPTH_SLOTS];
#endif
static st_atomic_uint   chain_epoch;

static long long    depth_allowance(int limit);
static st_oop       put_off_frame_cached(void);

void
ST_chain_edited(void)
{
    ST_fetch_add_relaxed(&chain_epoch, 1u);
}

#ifdef ST_OM_MT
static depth_slot *
take_depth_slot(st_oop process)
{
    depth_slot *d = &depth_slots[(uint32_t) (process >> 1) & (DEPTH_SLOTS - 1)];
    int         expected;

    for (;;) {
        expected = 0;
        if (ST_cas_weak(&d->busy, &expected, 1))
            return d;
        ST_spin_hint();
    }
}

static void
give_depth_slot(depth_slot *d)
{
    ST_store_release(&d->busy, 0);
}

/*  Under the slot's lock: the record of `process', or NULL.  */
static depth_memo *
depth_way_of(depth_slot *d, st_oop process)
{
    unsigned    i;

    for (i = 0; i < DEPTH_WAYS; ++i)
        if (d->way[i].process == process)
            return &d->way[i];
    return NULL;
}

/*
 *  Under the slot's lock: the record a park of `process' writes -- its
 *  own, else a free one, else the one written less recently (Bugs11
 *  SIDE-12; the comment above).  A record nobody takes, a process
 *  dropped while parked, is given up first as it ages.
 */
static depth_memo *
depth_way_for_park(depth_slot *d, st_oop process)
{
    depth_memo *m = depth_way_of(d, process);
    unsigned    i;

    if (m)
        return m;
    for (i = 0; i < DEPTH_WAYS; ++i)
        if (d->way[i].process == 0 || d->way[i].process == ST_NIL)
            return &d->way[i];
    return &d->way[(d->newer + 1u) % DEPTH_WAYS];
}
#endif

/*
 *  Whether a process parked over the depth ceiling had been told it was
 *  over it, kept for its switch in whatever the depth memo did meanwhile
 *  (Bugs11 INTERP-1).
 *
 *  The memo is a cache, and a miss was once only the old cost: the walk
 *  that counts the arriving stack, whose depth said everything a switch
 *  needed -- over limit + 1, told (depth_told_on_arrival).  Since the
 *  put-off (Bugs10, the side find of OM-2, SIDE-11 and SIDE-20) a stack
 *  inside an unwind block or a section marked 196 goes on untold up to
 *  half the allowance past the ceiling, and the depth alone reads such a
 *  stack as told.  The memo kept the flag, but the memo misses whenever
 *  another process whose oop agrees in its low ten bits parks after this
 *  one -- 1,024 slots for every process in the image; two others, since
 *  a slot keeps two records (Bugs11 SIDE-12) -- whenever a
 *  sender is written anywhere (the Debugger, the simulator, a terminate
 *  that splices a frame) and whenever the park itself recorded nothing.
 *  Then the walk read the untold stack as told, depth_stops_activation
 *  let it climb to the end of the allowance and ended it with nothing
 *  raised: a recursion inside `m critical: [[nil] ensure: [...]]', switched
 *  out at depth 4,000 under a ceiling of 2,000 while 3,000 other
 *  processes parked, was ended with `RecursionDepthExceeded was raised
 *  and not handled' -- it never was -- its handler not run, the inner
 *  ensure: block not run and the Mutex held for good by a process that
 *  no longer existed.
 *
 *  So the flag of a stack parked over the ceiling is written down here by
 *  the process, not by its slot: a record is overwritten only by the same
 *  process parking again, taken by its switch in, and asked for by the
 *  switch whether the memo held or not.  Only stacks over the ceiling are
 *  written, and they are few -- each holds the ceiling's frames, tens of
 *  megabytes at the default -- so a small table searched in full does;
 *  the identity hash beside the oop keeps a record of a process that was
 *  freed and its entry given to another from passing for the new one's.
 *  A record nobody takes -- a process dropped while parked -- is the
 *  oldest when the table is full and is given up first; a stack whose
 *  record was given up is read by the old rule, with the put-off asked
 *  too (told_on_arrival).
 */
#ifdef ST_OM_MT
#define TOLD_RECORDS    64u

typedef struct {
    st_oop      process;            /*  ST_OOP_INVALID: free  */
    uint32_t    hash;
    int         told;
    unsigned    age;
} told_record;

static told_record      told_records[TOLD_RECORDS];
static st_atomic_int    told_busy;
static st_atomic_uint   told_in_use;    /*  records held: 0 skips the lock  */
static unsigned         told_clock;

static void
take_told_records(void)
{
    int expected;

    for (;;) {
        expected = 0;
        if (ST_cas_weak(&told_busy, &expected, 1))
            return;
        ST_spin_hint();
    }
}

static void
give_told_records(void)
{
    ST_store_release(&told_busy, 0);
}

/*  Under the lock: the record of `process', or NULL.  */
static told_record *
find_told(st_oop process, uint32_t hash)
{
    unsigned    i;

    for (i = 0; i < TOLD_RECORDS; ++i)
        if (told_records[i].process == process
         && told_records[i].hash == hash)
            return &told_records[i];
    return NULL;
}

/*
 *  The park: `process' leaves with st_vm's stack.  Nothing is written for
 *  a stack at or under the ceiling, whose flag the switch in clears
 *  whatever was written.
 */
static void
keep_told(st_oop process)
{
    int             limit = max_call_depth();
    uint32_t        hash;
    told_record    *r;
    unsigned        i;

    if (limit <= 0 || st_vm.call_depth <= limit)
        return;
    hash = OM_head(process)->hash;
    take_told_records();
    r = find_told(process, hash);
    if (!r) {
        told_record    *oldest = &told_records[0];

        for (i = 0; i < TOLD_RECORDS; ++i) {
            if (told_records[i].process == ST_OOP_INVALID) {
                r = &told_records[i];
                ST_fetch_add_relaxed(&told_in_use, 1u);
                break;
            }
            if (told_clock - told_records[i].age > told_clock - oldest->age)
                oldest = &told_records[i];
        }
        if (!r)
            r = oldest;             /*  full: the oldest is given up  */
    }
    r->process = process;
    r->hash    = hash;
    r->told    = st_vm.depth_signalled;
    r->age     = ++told_clock;
    give_told_records();
}

/*
 *  The switch in: whether `process' left over the ceiling told (1) or
 *  untold (0), or -1 when no record says; the record is taken, as it
 *  describes a park now over.
 */
static int
take_told(st_oop process)
{
    told_record    *r;
    int             told = -1;

    if (ST_load_relaxed(&told_in_use) == 0)
        return -1;
    take_told_records();
    r = find_told(process, OM_head(process)->hash);
    if (r) {
        told       = r->told;
        r->process = ST_OOP_INVALID;
        r->hash    = 0;
        ST_fetch_add_relaxed(&told_in_use, (unsigned) -1);
    }
    give_told_records();
    return told;
}
#endif

/*
 *  The switch out: `process' is parking with the active context on top.
 */
void
ST_remember_depth(st_oop process)
{
#ifdef ST_OM_MT
    depth_slot *d;
    depth_memo *m;

    if (!OM_is_object(process) || !OM_is_object(st_vm.active_context))
        return;
    keep_told(process);             /*  before the epoch: Bugs11 INTERP-1  */
    /*
     *  No memo when a sender has been written anywhere since this process's
     *  depth was last counted (Bugs10 INTERP-4).  The memo trusts
     *  st_vm.call_depth at the park, and a process that writes a sender
     *  into its OWN chain -- `thisContext swapSender: c', `thisContext
     *  instVarAt: 1 put: c' -- moves the epoch without recounting: its
     *  counter goes on from the depth before the cut.  Before the memo
     *  that drift lasted until the next switch, which walked (the remedy
     *  ST_restart_at's comment names); with it, the stale count was
     *  stamped with the epoch the edit itself had produced and taken back
     *  at every switch in, until some other process wrote a sender
     *  somewhere -- a stack cut from 2,000 frames to 6 was told
     *  RecursionDepthExceeded recursing 1,500 under a ceiling of 3,000.
     *  Any edit since the count, by this process or another, may have
     *  been to this chain; the switch in walks, as every switch did.
     */
    if (st_vm.depth_epoch != (unsigned) ST_load_relaxed(&chain_epoch))
        return;
    d = take_depth_slot(process);
    m = depth_way_for_park(d, process);
    d->newer   = (unsigned) (m - d->way);
    m->process = process;
    m->context = st_vm.active_context;
    m->hash    = OM_head(st_vm.active_context)->hash;
    m->epoch   = (unsigned) ST_load_relaxed(&chain_epoch);
    m->depth   = st_vm.call_depth;
    m->told    = st_vm.depth_signalled;     /*  see ST_switch_to_context  */
    m->put_off_ctx   = st_vm.put_off_ctx;   /*  Bugs11 INTERP-3  */
    m->put_off_hash  = st_vm.put_off_hash;
    m->put_off_depth = st_vm.put_off_depth;
    m->put_off_epoch = st_vm.put_off_epoch;
    give_depth_slot(d);
#else
    (void) process;
#endif
}

/*
 *  Whether a stack arriving at st_vm.call_depth has been told it is over
 *  the ceiling (Bugs09 INTERP-4): over it by two frames or more, for the
 *  stack's own depth is all a switch has to go on.
 *
 *  Two, and not one (Bugs10 INTERP-3).  depth_stops_activation decides
 *  before the activation, so it lets one through at `limit' itself and
 *  the stack is at limit + 1 with the flag clear; the telling comes at
 *  the next activation.  Taken as told there, a process switched out in
 *  that frame -- `Processor yield', a Semaphore wait or signal from the
 *  recursing method, a preemption that landed there -- came back marked
 *  told, ran on through the allowance and was ended by
 *  abandon_active_process with no RecursionDepthExceeded raised, no
 *  handler and no ensure: block run, and one line on stderr saying it
 *  had been raised and not handled.  A told stack can be at limit + 1
 *  too -- the refused frame, once the telling has returned into it --
 *  and switched in there it is told a second time at its next
 *  activation; the error is delivered twice, where the other reading
 *  delivered it never.  Every frame of a telling in progress is at
 *  limit + 2 or above and is still taken as told, which is what INTERP-4
 *  needs: a handler that waits is not told again from inside itself.
 */
static int
depth_told_on_arrival(int limit)
{
    return limit > 0 && (long long) st_vm.call_depth > (long long) limit + 1;
}

/*
 *  The flag for a stack that has just arrived at st_vm.call_depth, with
 *  st_vm.active_context its top: `known' is what the arriving process's
 *  told record or depth memo says (1 told, 0 untold), or -1 when neither
 *  says anything (Bugs11 INTERP-1).
 *
 *  At or under the ceiling a stack is untold, whatever was kept.  Over it
 *  what was kept is the answer -- the flag is a fact about the process
 *  that its stack cannot always show.  With nothing kept, the depth, as
 *  depth_told_on_arrival reads it, and the put-off: a stack no deeper
 *  than an untold one can get inside an unwind block or a section marked
 *  196 (half the allowance past the ceiling, and the one frame the check
 *  before an activation lets through) with such a frame on it is read as
 *  untold, which is what it is unless a handler running there was told
 *  -- then it is told a second time, where the depth alone ended an
 *  untold stack with nothing raised.  Only a stack whose record was given
 *  up for room, or a run's first context, is read this way.
 */
static int
told_on_arrival(int known)
{
    int limit = max_call_depth();

    if (limit <= 0 || st_vm.call_depth <= limit)
        return 0;
    if (known >= 0)
        return known;
    if (!depth_told_on_arrival(limit))
        return 0;
    if ((long long) st_vm.call_depth
            <= (long long) limit + depth_allowance(limit) / 2 + 1
     && OM_is_present(put_off_frame_cached()))
        return 0;
    return 1;
}

/*
 *  ST_set_active_context's walk, for a process whose record or memo said
 *  `known' (told_on_arrival).
 */
static void
arrive_walking(st_oop ctx, int known)
{
    set_active_context(ctx);
    /*
     *  A process switch replaces the whole stack, so the depth of the one
     *  that just left says nothing about the one arriving.  See
     *  ST_return_to.
     *
     *  Nor does the flag that says the stack has been told it is over the
     *  ceiling (Bugs09 INTERP-4).  It is a register of the worker, and was
     *  cleared on every switch -- including the switch BACK to the process
     *  it belonged to, after a preemption or a wait.  A stack that arrives
     *  over the ceiling has been told already, since nothing gets there
     *  with the flag clear; cleared, its next activation was refused and
     *  RecursionDepthExceeded sent again from inside whatever was running.
     *  A handler for it that waited -- a Delay, a contended Mutex -- had
     *  its next send replaced by a second one nobody handled, its process
     *  was ended without its answer, and whoever waited for that answer
     *  waited for ever; and a runaway that a higher priority preempted
     *  every few milliseconds was told again on every resumption, inside
     *  the previous telling, and never finished being told or ended: its
     *  stack grew a thousand frames a second without limit.  So the flag
     *  was what the arriving stack's depth says it is -- which is not
     *  quite "over the ceiling": one frame over it a stack has not been
     *  told yet (Bugs10 INTERP-3; see depth_told_on_arrival).  And since
     *  the put-off, not even that: a stack inside an unwind block or a
     *  section marked 196 goes on untold past limit + 1, and read from its
     *  depth it was ended with nothing raised (Bugs11 INTERP-1).  So the
     *  flag is what the process left with, kept by process and not by a
     *  slot another can take (keep_told), and read from the stack only
     *  when nothing was kept (told_on_arrival).
     *
     *  The epoch is read before the walk, so that a sender written while
     *  it walks leaves the count stamped as older than that write (Bugs10
     *  INTERP-4; see ST_remember_depth).
     */
    st_vm.put_off_ctx     = ST_NIL;     /*  another stack's: Bugs11 INTERP-3 */
    st_vm.depth_epoch     = (unsigned) ST_load_relaxed(&chain_epoch);
    st_vm.call_depth      = ST_stack_depth();
    st_vm.depth_signalled = told_on_arrival(known);
}

/*
 *  The switch in: st_vm.active_process is the process arriving and `ctx'
 *  its context.  ST_set_active_context, with the depth from the memo when
 *  it holds.
 */
void
ST_switch_to_context(st_oop ctx)
{
#ifdef ST_OM_MT
    depth_slot *d;
    depth_memo *m;
    int         depth = -1;
    int         known;
    unsigned    epoch = 0;

    if (!OM_is_object(st_vm.active_process) || !OM_is_object(ctx)) {
        ST_set_active_context(ctx);
        return;
    }
    /*
     *  The record first, taken whether the memo holds or not: it describes
     *  a park now over (Bugs11 INTERP-1; see keep_told).
     */
    known = take_told(st_vm.active_process);
    d = take_depth_slot(st_vm.active_process);
    m = depth_way_of(d, st_vm.active_process);
    if (m) {
        if (m->context == ctx && m->hash == OM_head(ctx)->hash
         && m->epoch == (unsigned) ST_load_relaxed(&chain_epoch)) {
            depth = m->depth;
            epoch = m->epoch;
            if (known < 0)
                known = m->told;
            st_vm.put_off_ctx   = m->put_off_ctx;
            st_vm.put_off_hash  = m->put_off_hash;
            st_vm.put_off_depth = m->put_off_depth;
            st_vm.put_off_epoch = m->put_off_epoch;
        }
        m->process = ST_NIL;        /*  used: it describes a park now over  */
    }
    give_depth_slot(d);
    if (depth < 0) {
        arrive_walking(ctx, known);
        return;
    }
    set_active_context(ctx);
    st_vm.call_depth      = depth;
    st_vm.depth_epoch     = epoch;
    /*
     *  And the flag as it was at the park, which the record and the memo
     *  both keep: the depth alone cannot say it once an untold stack can
     *  be deeper than limit + 1, which it is inside an unwind block
     *  (depth_stops_activation; the side find of Bugs10 OM-2).  Read from
     *  the depth, such a stack switched out in the block -- the Mutex it
     *  gives back wakes a waiter of higher priority -- came back as told
     *  and went on untold to the end of the allowance once the block was
     *  done, where it was ended with nothing raised: Bugs10 INTERP-3's
     *  fault, one frame further up.  A switch that walks asks the record
     *  too (Bugs11 INTERP-1; see arrive_walking).  The put-off frame the
     *  stack had found comes back with the memo: the stack is the one
     *  that parked, so it is still there (Bugs11 INTERP-3).
     */
    st_vm.depth_signalled = told_on_arrival(known);
#else
    ST_set_active_context(ctx);
#endif
}

void
ST_set_active_context(st_oop ctx)
{
    arrive_walking(ctx, -1);
}

/*
 *  Let go of the context of a process this worker has parked or ended and
 *  is not going to run again: the scheduler's idle wait (Bugs07 X-2).
 *
 *  The active context is the one reference the interpreter counts, and it
 *  was given up only by the next switch -- so a worker that had ended a
 *  runaway kept the runaway's whole stack, and everything its frames
 *  held, alive until it ran something else.  A parked process has its
 *  stack in its suspendedContext already, which is the same object; an
 *  ended one has nil there, and this was its stack's last holder.
 *
 *  Only for a disowned process, whose registers are stale by definition
 *  and are never written back.  They are reset as well as the context,
 *  since the context was what kept the method and the receiver they name
 *  alive: the stack bound becomes zero, so a push before the next switch
 *  is refused and reported rather than written into nil, and every path
 *  out of the idle wait reaches the switch at the top of the dispatch
 *  loop -- which fetches all of them again -- before it runs a bytecode.
 */
void
ST_interp_drop_context(void)
{
    st_oop  ctx = st_vm.active_context;

    if (!st_vm.disowned || !OM_is_present(ctx))
        return;
    st_vm.active_context      = ST_NIL;
    st_vm.home_context        = ST_NIL;
    st_vm.method              = ST_NIL;
    st_vm.receiver            = ST_NIL;
    st_vm.stack_pointer       = ST_STACK_FLOOR;
    st_vm.stack_limit         = 0;
    st_vm.instruction_pointer = 0;
    st_vm.method_end          = 0;
    OM_decrease_ref(ctx);
}

/*  ----------  Method lookup  ----------  */

/*
 *  Walk the superclass chain looking for the selector.  The method
 *  dictionary layout was validated against Xerox's method.oops dump before
 *  the interpreter was written, so this traverses known-good structure.
 */
/*
 *  How long a superclass chain may be before it is taken for a cycle.
 *
 *  `CA superclass: CB. CB superclass: CA. CA new zork' spun this worker in
 *  C for ever (Bugs3 B6): the walk below has no safepoint in it, so SIGTERM
 *  could not stop the process and the next collection parked every other
 *  worker behind the one that never arrived.  The deepest chain in any
 *  image this system builds is under twenty classes; a walk that has taken
 *  this many steps is going round, and answering `not found' turns the spin
 *  into a doesNotUnderstand -- delivered through the same bounded walk, and
 *  caught by the root-class fallback in send_does_not_understand when the
 *  cycle hides Object as well.  Behavior>>superclass: in lib/ refuses to
 *  make a cycle in the first place; this is for the ones made without
 *  asking, through instVarAt:put: or an image built by hand.
 */
#define MAX_SUPERCLASS_CHAIN    4096

static st_oop
lookup_method(st_oop selector, st_oop start_class, st_oop *found_class)
{
    st_oop      cls = start_class;
    unsigned    hops = 0;

    /*  A nil superclass is the top of the chain, so the walk stops there.  */
    while (OM_is_present(cls)) {
        st_oop      dict;
        uint32_t    capacity;
        uint32_t    slot;

        if (++hops > MAX_SUPERCLASS_CHAIN)
            break;                      /*  a cycle: see the constant  */
        /*
         *  Everything on the chain after the first class came out of a
         *  superclass field, and `instVarAt: 1 put: Object new' writes one
         *  that `superclass:' would have refused; the next fetch then read
         *  a method dictionary out of an object with no fields (Bugs5
         *  INTERP-4).  The receiver's class gets the same test for free.
         *  Something without a superclass and a method dictionary is the
         *  end of the chain, as nil is, and the send goes to
         *  doesNotUnderstand:.
         */
        if (!OM_is_object(cls) || !OM_pointer_bit(cls)
         || OM_fetch_word_length(cls) <= ST_CLASS_METHOD_DICT)
            break;
        dict     = OM_fetch_pointer(ST_CLASS_METHOD_DICT, cls);
        capacity = OM_method_dict_capacity(dict);

        /*
         *  Probe from the selector's hash, the way the dictionary was
         *  filled, and stop at the first empty slot.
         *
         *  This used to scan every slot of every dictionary in the chain,
         *  which is correct and is why it was never noticed: it finds the
         *  method wherever it is.  It also made OM_method_dict_key alone
         *  18-33% of every profile taken of this system, because a send
         *  costs one comparison per SLOT per class rather than one per
         *  class.
         *
         *  Stopping at nil is safe because method_dictionary_at_put keeps
         *  the load factor under three quarters precisely so that a
         *  dictionary always has a nil on any probe path -- its comment
         *  says so, having been written when the image's own
         *  includesSelector: was finding three selectors in five.  This is
         *  now the same algorithm the image uses, which is the point:
         *  interpreter and image agree by construction rather than by both
         *  happening to find the same answer.
         */
        if (capacity) {
            uint32_t    start = (uint32_t)
                            (OM_identity_hash(selector) % capacity);
            uint32_t    probe;

            for (probe = 0; probe < capacity; ++probe) {
                st_oop  key;

                slot = (start + probe) % capacity;
                key  = OM_method_dict_key(dict, slot);
                if (key == selector) {
                    st_oop  method = OM_method_dict_value(dict, slot);

                    /*
                     *  And a value that is not a method is not one
                     *  (Bugs5 INTERP-4): `Object addSelector: #zork
                     *  withMethod: ''abc'' copy' used to send `nil zork'
                     *  into run_method_found with a String for the
                     *  CompiledMethod.  Treating the entry as absent
                     *  makes every caller safe at once -- the sends, the
                     *  perform: argument check, the VM's own lookups of
                     *  #doesNotUnderstand: and the rest.  The walk goes
                     *  on to the superclass, as for any selector not in
                     *  this dictionary.
                     */
                    if (!ST_method_shaped(method))
                        break;
                    if (found_class)
                        *found_class = cls;
                    return method;
                }
                if (key == ST_NIL)
                    break;      /*  a nil ends the probe: not in here  */
            }
        }
        cls = OM_fetch_pointer(ST_CLASS_SUPERCLASS, cls);
    }
    if (found_class)
        *found_class = ST_NIL;
    return ST_NIL;
}

/*
 *  Name a method, by finding it again in the class that holds it.
 *
 *  A CompiledMethod does not know its own selector: the selector is the KEY
 *  the method dictionary filed it under, and nothing points back.  So the
 *  only way to name one is to look for it, which is what this does -- up the
 *  chain from the receiver's class, because the method that is running may
 *  well be inherited.
 *
 *  It is a linear scan of every dictionary on the way up, which would be
 *  indefensible anywhere but here.  This runs once, when something has
 *  already gone wrong and the run is over.
 */
static int
name_method(st_oop receiver, st_oop method, char *out, size_t len)
{
    st_oop      cls = OM_fetch_class(receiver);
    unsigned    hops = 0;

    /*  Bounded as lookup_method is: this runs to REPORT a cycle, too.  */
    while (OM_is_present(cls) && ++hops <= MAX_SUPERCLASS_CHAIN) {
        st_oop      dict = OM_fetch_pointer(ST_CLASS_METHOD_DICT, cls);
        uint32_t    capacity = OM_method_dict_capacity(dict);
        uint32_t    slot;

        for (slot = 0; slot < capacity; ++slot) {
            if (OM_method_dict_value(dict, slot) == method) {
                char        cname[64];
                char        sel[128];
                st_oop      key = OM_method_dict_key(dict, slot);
                uint32_t    n = OM_is_present(key)
                                    ? OM_fetch_byte_length(key) : 0;
                uint32_t    k;

                if (n > sizeof sel - 1)
                    n = sizeof sel - 1;
                for (k = 0; k < n; ++k)
                    sel[k] = (char) OM_fetch_byte(k, key);
                sel[n] = '\0';
                if (!OM_class_name_of(cls, cname, sizeof cname))
                    snprintf(cname, sizeof cname, "?");
                snprintf(out, len, "%s>>%s", cname, n ? sel : "?");
                return 1;
            }
        }
        cls = OM_fetch_pointer(ST_CLASS_SUPERCLASS, cls);
    }
    return 0;
}

/*
 *  Where the failing send came from, as far back as it goes.
 *
 *  One line naming the running method\'s class was what this used to print,
 *  and it was not enough to act on: half the errors raised during a
 *  bootstrap are raised by the error REPORTING path -- Object>>error: draws
 *  its message at Sensor cursorPoint, and asks a nil Sensor -- so the class
 *  named was the reporter rather than anything to do with the fault.  The
 *  chain distinguishes the two immediately.  BACKTRACE_LIMIT is defined
 *  beside ST_interp_dump_workers, which prints the same chain for a parked
 *  process.
 */

int         ST_quit_requested;

static int  errors_reported = 1;

void
ST_set_error_reporting(int on)
{
    errors_reported = on;
}

int
ST_errors_reported(void)
{
    return errors_reported;
}

void
ST_report_backtrace(void)
{
    st_oop      ctx = st_vm.active_context;
    unsigned    depth = 0;

    if (!errors_reported)
        return;
    while (OM_is_present(ctx) && depth < BACKTRACE_LIMIT) {
        st_oop  method = OM_fetch_pointer(ST_CTX_METHOD, ctx);
        st_oop  receiver = OM_fetch_pointer(ST_CTX_RECEIVER, ctx);
        char    name[200];

        /*
         *  A block context holds its home in the method field, so it is
         *  named by the method the block was written in.
         */
        if (!OM_is_present(method) || !name_method(receiver, method,
                                                  name, sizeof name)) {
            char    cname[64];

            if (!OM_class_name_of(OM_fetch_class(receiver), cname,
                                  sizeof cname))
                snprintf(cname, sizeof cname, "?");
            snprintf(name, sizeof name, "a method of %s", cname);
        }
        fprintf(stderr, "       %s %s\n", depth ? "from" : "sent from", name);
        ctx = OM_fetch_pointer(ST_CTX_SENDER, ctx);
        ++depth;
    }
    if (OM_is_present(ctx))
        fprintf(stderr, "       ... and further\n");
}

/*  ----------  Activation and return  ----------  */

/*
 *  Tell the image it has run out of room, and answer whether that was
 *  possible.
 *
 *  Three things have to be true, and each of them is a reason to stop rather
 *  than send if it is not: an emergency reserve that has not already been
 *  spent, a selector the bootstrap bound, and a method to find under it.
 *  The last matters for the Blue Book profile, which loads sources/ alone:
 *  1983's Object has no outOfMemory, so that build stops exactly as it did
 *  before rather than sending into a doesNotUnderstand with no room to
 *  build the Message.
 *
 *  The arguments of the failed send come off first, leaving its receiver on
 *  top, which is what a zero-argument send wants.
 */
/*
 *  How deep a stack an out-of-room error can be raised on.
 *
 *  It was 16,384, and the number was measured: an Error raised 10,000
 *  frames down and caught at the top was instant, and the same thing
 *  100,000 frames down had not finished after five minutes.  Raising an
 *  error nothing can deliver turns a process that dies in two minutes with
 *  a message into one that hangs, and a hang is the failure Bugs1.md calls
 *  the most expensive to diagnose in the field -- so anything deeper than
 *  that was left to stop the way it always had.
 *
 *  The measurement was right and the diagnosis was wrong, which is why the
 *  number has moved rather than been defended.  Exception delivery is not
 *  quadratic: context_is_live in prim.c gave up walking after exactly
 *  100,000 hops and answered `that context has already returned', so the
 *  handler's return signalled a fresh error from the same depth, which did
 *  the same thing, for ever.  A loop with no output at all, and the cliff
 *  was between 99,000 frames and 100,000 rather than anywhere a cost curve
 *  would put one.  With that guard gone, an Error a MILLION frames down is
 *  caught in 350 milliseconds and the cost is linear.
 *
 *  So the cap is now high enough that no stack this VM will allow -- see
 *  ST_MAX_CALL_DEPTH below, which stops one long before here -- is refused
 *  an out-of-room error it could have caught.  It stays as a backstop
 *  rather than being deleted, because raising on a stack nothing can walk
 *  would still be a hang, and a hang is worse than a message.
 */
#define ST_OOM_MAX_UNWIND_DEPTH  (16 * 1024 * 1024)

/*
 *  How deep a stack may get before the image is told it has a runaway.
 *
 *  A method that does not stop calling itself reached about five million
 *  frames here: 4.4 GB resident after five seconds, 12.3 GB after fifteen,
 *  and then `out of memory activating a method' and exit -- taking every
 *  other worker, every open connection and every request in flight with it.
 *  Nothing was signalled on the way, so nothing could be caught.
 *
 *  Two hundred thousand frames is about fifty megabytes of contexts and is
 *  reached in a tenth of a second, which is the point: the error arrives
 *  while the machine is still healthy.  It is far above anything a program
 *  that means to recurse will use -- a balanced tree of a billion nodes is
 *  thirty frames deep -- and far below where the table runs out.
 *
 *  ST_MAX_CALL_DEPTH in the environment moves it; 0 turns it off, which
 *  restores the old behaviour exactly for anyone who wants it.
 */
#define ST_DEFAULT_MAX_CALL_DEPTH   200000

/*
 *  And the lowest it may be moved to.
 *
 *  Telling the image is itself a stack: the error is raised, its handler
 *  searched for and run, and an unhandled one reported, all from frames
 *  the ceiling counts -- and so is everything a process does before its
 *  program starts, a -serve startup's evaluate: or the bootstrap's own
 *  class initializers.  A ceiling below that is not a tighter guard but a
 *  broken system, and the environment let anyone set one: `=1e5' was read
 *  as 1 (Bugs08 DOCS-4).  Measured with the documented runaway,
 *  `[[:b | b value: b] value: [:b | b value: b]] on: RecursionDepthExceeded
 *  do: [...]', on 2026-11-17: under -serve it is caught at 30 frames and
 *  above, at 25 it is raised again inside its own handling, and at 5 the
 *  process raised it for a minute without end; under -bootstrap -eval a
 *  ceiling of 25 or less stops the library being organised at all.  A
 *  hundred is that thirty with room, and nothing that means to recurse
 *  is anywhere near it.
 */
#define ST_MIN_MAX_CALL_DEPTH       100

/*
 *  Read once, from any worker, and atomic because `any worker' means every
 *  worker may be the one that reads it.  -1 is `not yet'; the value each of
 *  them would compute is the same, so a race is harmless in fact and is
 *  still a race, which ThreadSanitizer is right to say so about.
 */
static st_atomic_int    st_max_call_depth = -1;

/*
 *  What the environment asks for, said once when it is not what is used.
 *
 *  strtol with no end pointer read `abc', `off' and `unlimited' as 0,
 *  which is the documented way to turn the check OFF, and `1e5' as a
 *  ceiling of 1 -- the one guard against a runaway taking the process,
 *  gone or broken by a value written the way people write limits, and
 *  nothing said (Bugs08 DOCS-4).  A value that is not a whole number of
 *  frames is now refused with a line naming it and the default is used;
 *  one under ST_MIN_MAX_CALL_DEPTH is that floor, also said.  0 is still
 *  off.
 *
 *  Any worker may be the first to ask, so the value is published with a
 *  compare-and-swap and only the worker that publishes it speaks: two
 *  first readers compute the same answer and one line is printed.
 */
static int
max_call_depth(void)
{
    int known = ST_load_relaxed(&st_max_call_depth);

    if (known < 0) {
        unsigned long long  wanted = 0;
        int                 kind;
        int                 unset = -1;
        const char         *say = NULL;

        kind  = ST_env_number("ST_MAX_CALL_DEPTH", INT_MAX, &wanted);
        known = ST_DEFAULT_MAX_CALL_DEPTH;
        if (kind < 0) {
            say = "is not a whole number of frames";
        } else if (kind > 0 && wanted > 0 && wanted < ST_MIN_MAX_CALL_DEPTH) {
            known = ST_MIN_MAX_CALL_DEPTH;
            say = "is below the fewest frames the system needs to raise"
                  " RecursionDepthExceeded";
        } else if (kind > 0) {
            known = (int) wanted;
        }
        if (ST_cas_strong(&st_max_call_depth, &unset, known) && say)
            fprintf(stderr, "st2026: ST_MAX_CALL_DEPTH=%s %s; using %d\n",
                    getenv("ST_MAX_CALL_DEPTH"), say, known);
        known = ST_load_relaxed(&st_max_call_depth);
    }
    return known;
}

/*
 *  The ceiling, moved from C, answering what it was.
 *
 *  ST_MAX_CALL_DEPTH is read from the environment once and cached, which is
 *  right for a process that runs one image and wrong for the test binary,
 *  which runs hundreds of expressions in one process and needs the ceiling
 *  low for exactly one of them.  The Bugs4 PROC-1 check is that one: a
 *  retry loop that leaks about seven frames a turn onto the counter is only
 *  visible below a ceiling those frames can reach, and under the default
 *  two hundred thousand the leak is absorbed by the recounts the unwind
 *  path makes anyway and three hundred thousand retries complete even
 *  unfixed.  The caller puts the old value back.
 */
int
ST_interp_set_max_call_depth(int depth)
{
    int was = max_call_depth();

    ST_store_relaxed(&st_max_call_depth, depth < 0 ? 0 : depth);
    return was;
}

/*
 *  The run's own process: own_process, declared above provide_roots,
 *  which counts it as a root (Bugs11 SIDE-13).
 */
void
ST_interp_set_own_process(st_oop process)
{
    st_oop  was;

    if (OM_is_present(process))
        OM_increase_ref(process);
    else
        process = ST_OOP_INVALID;
    was = (st_oop) ST_exchange_acq_rel(&own_process, (uintptr_t) process);
    if (OM_is_object(was))
        OM_decrease_ref(was);
}

/*
 *  ----------  Walking a sender chain  ----------
 *
 *  A context's sender is an instance variable like any other.
 *  `thisContext instVarAt: 1 put: thisContext', debugger code that swaps
 *  senders, a simulator bug: any of them makes a chain that loops, and
 *  every walk down a chain in C was `while there is a link, take its
 *  sender' -- the depth recount every handled exception makes, the
 *  handler and unwind searches, the live test of return: and resume:.
 *  The first handled exception in a process whose chain looped never
 *  came back from C (Bugs08 INTERP-2).  The worker was inside a
 *  primitive, so it never reached its safepoint poll: the next
 *  collection or become: on any other worker waited for it for ever,
 *  the whole image with it, and SIGTERM was ignored.  The same loop
 *  walked by Smalltalk code can be interrupted and the process
 *  terminated; this could not.
 *
 *  So every walk is bounded, by the number of objects there are: an
 *  acyclic chain cannot hold more distinct contexts than the object
 *  table has entries in use, so the bound never cuts a real chain short
 *  however deep it is -- the reason context_is_live was once given no
 *  limit at all, a guard short of a real stack's depth having cost a
 *  hang of its own -- and a loop is walked once round the table and
 *  given up.  Each walk says what giving up means for it: not found, for
 *  the searches; for the depth, a stack that is not one.  And a link
 *  with no sender field to read -- a SmallInteger, a String, an empty
 *  object stored there -- ends the walk, where it was read past.
 */
uint32_t
ST_sender_walk_limit(void)
{
#ifdef ST_OM_MT
    return (uint32_t) ST_load_relaxed(&st_om_table_limit);
#else
    /*  Every oop the Blue Book's sixteen-bit memory has.  */
    return UINT32_C(1) << 16;
#endif
}

st_oop
ST_sender_of(st_oop ctx)
{
    if (!OM_is_object(ctx) || !OM_pointer_bit(ctx)
     || OM_fetch_word_length(ctx) <= ST_CTX_SENDER)
        return ST_NIL;
    return OM_fetch_pointer(ST_CTX_SENDER, ctx);
}

/*
 *  What corrupt_method is handed for a chain that loops: told apart by
 *  identity, since a stack that is not a stack has no sender to return
 *  an error to, and the process is ended instead.
 */
static const char   chain_loops[] =
    "a sender chain that loops back on itself";

/*
 *  The true depth of the running stack, by walking it.
 *
 *  st_vm.call_depth is a counter, and a counter cannot see a handler that
 *  returns past a million frames in one jump.  Every non-local move calls
 *  this to put the counter right; see the field's comment in interp.h.
 *
 *  A chain that does not end within ST_sender_walk_limit loops (see
 *  above).  Its process cannot go on: every return walks it round, and
 *  every handler search and unwind finds nothing in it.  So the
 *  activation is marked as corrupt_method marks one -- the instruction
 *  pointer put at the end of the method, where the top of the dispatch
 *  loop looks before it fetches -- with chain_loops for the reason, and
 *  corrupt_method ends the process there.  This runs inside returns,
 *  jumps and process switches, none of which can end a process
 *  themselves.
 */
static st_atomic_uint   frames_walked;

unsigned
ST_frames_walked(void)
{
    return (unsigned) ST_load_relaxed(&frames_walked);
}

int
ST_stack_depth(void)
{
    st_oop      scan  = st_vm.active_context;
    uint32_t    hops  = ST_sender_walk_limit();
    int         depth = 0;

    while (OM_is_present(scan)) {
        if (hops-- == 0) {
            st_vm.corrupt_reason      = chain_loops;
            st_vm.instruction_pointer = st_vm.method_end;
            break;
        }
        ++depth;
        scan = ST_sender_of(scan);
    }
    ST_fetch_add_relaxed(&frames_walked, (unsigned) depth);
    return depth;
}

/*
 *  Tell the image its stack is too deep, and answer whether that was
 *  possible.
 *
 *  Same shape as send_out_of_memory below, and for the same reasons: a
 *  selector the bootstrap bound, a method to find under it, and the
 *  arguments of the failed send taken off so the receiver is on top.  The
 *  send REPLACES the one that was about to be made, so what it answers is
 *  what that send answers -- which for an unhandled Error is nil, and for a
 *  handled one is whatever the handler decided.
 */
static int
send_depth_exceeded(uint32_t argc)
{
    st_oop  selector = st_om_vm_state[ST_VM_SELECTOR_DEPTH_EXCEEDED];
    st_oop  receiver;
    st_oop  found = ST_NIL;

    if (!OM_is_present(selector))
        return 0;
    receiver = ST_stack_value(argc);
    if (!OM_is_present(lookup_method(selector, OM_fetch_class(receiver),
                                     &found)))
        return 0;
    ST_pop_n(argc);
    st_vm.argument_count  = 0;
    st_vm.depth_signalled = 1;
    ST_send_selector(selector, 0);
    return 1;
}

/*
 *  Re-arm the ceiling, if it was spent, once the stack is under it again.
 *
 *  The flag is what keeps the error deliverable: raising it, finding a
 *  handler and running one are all sends from a stack that is by
 *  definition over the ceiling.  So it stays set while the stack is over,
 *  and is cleared by whichever move brings the stack back under -- a
 *  handler's jump, a ^ from a block, and an ordinary return (Bugs08
 *  INTERP-12; see do_return).
 */
static void
rearm_depth_ceiling(void)
{
    if (st_vm.depth_signalled) {
        int limit = max_call_depth();

        if (limit <= 0 || st_vm.call_depth <= limit)
            st_vm.depth_signalled = 0;
    }
}

/*
 *  How much deeper a stack that has been told may go before it is ended.
 *
 *  The telling needs room -- the handler search, a handler, an unhandled
 *  error's report and backtrace are all frames above the ceiling -- and
 *  that room was unbounded (Bugs08 INTERP-12).  An unhandled error answers
 *  nil, headless, and the process carries on from the frame that was
 *  refused: a runaway like `self foo. self foo' was told once at two
 *  hundred thousand frames and then went on with no ceiling at all, four
 *  and a half million frames and 1.8 GB two seconds later, and the
 *  kernel killed the whole -serve image at its 2 GB cap -- the end the
 *  ceiling was put in to prevent.  A quarter of the ceiling again is far
 *  more than any report or handler needs, and keeps the most a runaway
 *  can hold to about sixty megabytes of contexts; ten thousand frames at
 *  least, so that a ceiling set low for a test still leaves the report
 *  its room.
 */
static long long
depth_allowance(int limit)
{
    long long quarter = limit / 4;

    return quarter > 10000 ? quarter : 10000;
}

/*  Ends the running process alone; defined with the other ends, below.  */
static void abandon_active_process(const char *why);

/*
 *  Whether the frame the cache names is still on the running stack: the
 *  same object (its identity hash: an entry freed and given to another
 *  context does not pass), not returned from (a return or a jump that
 *  leaves a frame nils its pc, see do_return and leave_for), no sender
 *  written anywhere since it was found (the chain epoch), and the stack
 *  no shallower than the frame -- a jump past it below, which nils
 *  nothing in it, is caught by the jumps themselves (forget_put_off).
 */
static int
put_off_cache_holds(void)
{
    st_oop  ctx = st_vm.put_off_ctx;

    if (!OM_is_present(ctx)
     || st_vm.put_off_epoch != (unsigned) ST_load_relaxed(&chain_epoch)
     || st_vm.call_depth < st_vm.put_off_depth)
        return 0;
#ifdef ST_OM_MT
    if (OM_head(ctx)->hash != st_vm.put_off_hash)
        return 0;
#else
    /*  The Blue Book memory's hash is the oop: no cache there.  */
    return 0;
#endif
    return OM_fetch_class(ctx) == ST_CLASS_METHOD_CONTEXT
        && OM_fetch_pointer(ST_CTX_IP, ctx) != ST_NIL;
}

/*
 *  A jump left the stack at st_vm.call_depth: the frame the cache names is
 *  gone if the stack is now shallower than it was.
 */
static void
forget_put_off(void)
{
    if (st_vm.call_depth < st_vm.put_off_depth)
        st_vm.put_off_ctx = ST_NIL;
}

/*
 *  Walk at most `hops' frames down for the put-off frame, and keep what
 *  is found.
 */
static st_oop
find_put_off(uint32_t hops)
{
    unsigned    epoch = (unsigned) ST_load_relaxed(&chain_epoch);
    int         above = 0;
    st_oop      found = put_off_frame_below(&above, hops);

    if (OM_is_present(found)
     && OM_fetch_class(found) == ST_CLASS_METHOD_CONTEXT) {
        st_vm.put_off_ctx   = found;
#ifdef ST_OM_MT
        st_vm.put_off_hash  = OM_head(found)->hash;
#endif
        st_vm.put_off_depth = st_vm.call_depth - above;
        st_vm.put_off_epoch = epoch;
    }
    return found;
}

/*
 *  put_off_frame for the depth ceiling: a frame running an unwind block or
 *  a section marked 196, or nil, found once and kept (Bugs11 INTERP-3).
 *
 *  The put-off asked the chain at every activation from the ceiling to
 *  half the allowance past it, and the frame it looks for is below the
 *  whole runaway -- the ensure: or the section the runaway started in --
 *  so each of those 25,000 activations at the default ceiling walked
 *  some 200,000 frames: a runaway told in 283 ms outside took 60.8 s
 *  inside `[nil] ensure: [...]', and one inside removeDependent: held the
 *  dependents lock that whole minute while an unrelated addDependent: on
 *  another worker waited 60.5 s.  Frames above the one found are only
 *  pushed and popped while the same process runs, so it is still on the
 *  stack until it returns, a jump goes below it, a sender is written or
 *  the process is switched out (put_off_cache_holds); the memo carries it
 *  across a switch that finds the same stack (ST_switch_to_context).  The
 *  one place no frame below says it -- an ensure: frame sending
 *  runUnwindBlock to itself -- is the top frame, asked for first at no
 *  cost.  A walk that finds nothing tells the stack, after which nothing
 *  is asked until the stack is back under the ceiling.
 *
 *  The frame kept is the innermost when it was found, and one entered
 *  above it later is not looked for: either says the error is to be put
 *  off, so the answer is the same.  The OutOfMemory hook still walks
 *  (put_off_frame): the frame it is given is the one its silent lift is
 *  held for, and an allocation refused is rarer than an activation.
 */
static st_oop
put_off_frame_cached(void)
{
    if (ensure_unwinding_itself())
        return st_vm.active_context;
    if (put_off_cache_holds())
        return st_vm.put_off_ctx;
    return find_put_off(ST_sender_walk_limit());
}

/*
 *  A frame running an unwind block or a section marked 196 within `room'
 *  frames of the top of the stack, or nil (Bugs11 OM-3; see
 *  depth_stops_activation).  The kept frame when it is near enough;
 *  otherwise a walk of at most `room' frames, which keeps what it finds:
 *  one found near the top is asked about again at every activation of the
 *  section it runs, and a walk that finds nothing ends the process.
 */
static st_oop
put_off_frame_within(long long room)
{
    if (ensure_unwinding_itself())
        return st_vm.active_context;
    if (put_off_cache_holds()
     && (long long) st_vm.call_depth - st_vm.put_off_depth <= room)
        return st_vm.put_off_ctx;
    return find_put_off(room < 0 ? 0u : (uint32_t) room + 1u);
}

/*
 *  Whether the activation about to be made is refused, its send replaced:
 *  answers 1 when it is, and the caller makes no activation.
 *
 *  Costs one comparison on the ordinary path.  Over the ceiling with the
 *  flag clear, the image is told: #recursionDepthExceeded is sent in place
 *  of the send, and the flag is set so that the telling can run.  Over
 *  the ceiling with the flag set, the activation is allowed up to the
 *  allowance above, and past that the stack is still climbing after it
 *  was told -- nobody handled the error and the program carried on -- so
 *  the PROCESS is ended, as a runaway that cannot be told again; never
 *  the pool.
 *
 *  The test is made before the activation it decides on, so the deepest
 *  an untold stack gets is limit + 1, and the telling's own frames are
 *  at limit + 2 and above; the refused frame, at limit + 1, keeps the
 *  flag once the telling returns into it, until a return takes the
 *  stack back to `limit' (rearm_depth_ceiling).  So limit + 1 is the one
 *  depth at which a stack can be either, and a process switched in
 *  there takes the flag as untold (depth_told_on_arrival, Bugs10
 *  INTERP-3).
 *
 *  Except inside an unwind block, which is not told: it goes on untold
 *  up to half the allowance, and is told past that, with the other half
 *  left for the telling (the side find of Bugs10 OM-2; see
 *  put_off_frame).  An unwind block is disarmed before it runs, so
 *  an error raised in it is never followed by the block: a recursion
 *  that reached the ceiling inside a Mutex>>critical: -- a parser
 *  interning a Symbol at every level of a nested document is one --
 *  was told in the critical:'s unwind block, and under a ceiling of 300
 *  the handler's return left the Mutex held by its own process at five
 *  depths and with no owner and its semaphore unsignalled at three: the
 *  next critical: raised `already held', or waited for ever.  So an
 *  untold stack is deeper than limit + 1 only inside one, and the flag a
 *  switch takes from what the process left with -- its told record and
 *  its depth memo (keep_told, ST_remember_depth) -- says so; the depth
 *  alone reads such a stack as told, and was all a switch that walked
 *  went on until it ended an untold stack with nothing raised (Bugs11
 *  INTERP-1).  The frame is looked for only over the ceiling, untold,
 *  and once (put_off_frame_cached, Bugs11 INTERP-3).  And
 *  inside a section of the timer queue, for the same reason and in the
 *  same way: told there, a handler that waited on a Delay waited for the
 *  lock its own process held (Bugs10 SIDE-11; see put_off_frame); and
 *  inside a section of one of LibraryLocks' locks, where a handler that
 *  interned a Symbol was refused by the Symbol lock as a re-entry (Bugs10
 *  SIDE-20).
 */
static int
depth_stops_activation(uint32_t argc)
{
    int         limit = max_call_depth();
    long long   allowance;
    long long   half;

    if (limit <= 0 || st_vm.call_depth <= limit)
        return 0;
    allowance = depth_allowance(limit);
    half      = allowance / 2;
    if (!st_vm.depth_signalled) {
        if ((long long) st_vm.call_depth <= (long long) limit + half
         && OM_is_present(put_off_frame_cached()))
            return 0;
        return send_depth_exceeded(argc);
    }
    if ((long long) st_vm.call_depth <= (long long) limit + allowance)
        return 0;
    /*
     *  Past the allowance, told, and still climbing -- but not ended while
     *  it runs an unwind block or a section marked 196 begun within half
     *  the allowance of the top, so long as the stack is within half the
     *  allowance again past the end of it (Bugs11 OM-3).  Ended there, the
     *  process left the lock of the section held by a process that would
     *  never run again, or the unwind block that gives one back unrun:
     *  nothing here can run Smalltalk (abandon_active_process).  A
     *  recursion that interns a new Symbol at every level is deepest
     *  inside basicIntern:, inside holdingSymbols:'s critical:, so the
     *  first activation past the allowance was made there at every trial
     *  -- ended at level 10,988 under a ceiling of 1,000 and 249,986 at the
     *  default, the Symbols lock owned by the ended process, and every
     *  later intern of a new name in the image waited for good.  The
     *  telling was put off out of such a frame already; the ending is put
     *  off the same way, and the process is ended at its first activation
     *  past the allowance once the frame has returned.  A frame begun
     *  further down is the runaway's own -- the recursion is inside the
     *  section, not the section at the top of the recursion -- and was
     *  told inside it at half the allowance; it is ended as before, and
     *  the bound past the allowance keeps a runaway that enters a section
     *  at every level from going on for ever.
     */
    if ((long long) st_vm.call_depth <= (long long) limit + allowance + half
     && OM_is_present(put_off_frame_within(half)))
        return 0;
    st_vm.argument_count = argc;
    abandon_active_process("the call stack went on past its ceiling after "
                           "RecursionDepthExceeded was raised and not "
                           "handled");
    return 1;
}

static int
send_out_of_memory(void)
{
#ifdef ST_OM_MT
    st_oop  selector = st_om_vm_state[ST_VM_SELECTOR_OUT_OF_MEMORY];
    st_oop  receiver;
    st_oop  found = ST_NIL;

    if (!OM_is_present(selector))
        return 0;
    if (st_vm.call_depth > ST_OOM_MAX_UNWIND_DEPTH)
        return 0;
    receiver = ST_stack_value(st_vm.argument_count);
    if (!OM_is_present(lookup_method(selector, OM_fetch_class(receiver),
                                     &found)))
        return 0;
    /*  The reserve is this process's: a second process out of room gets
     *  one of its own, and this one allocating on does not (Bugs6 OM-5)
     *  -- for as long as this frame, where it is told, is on its stack
     *  (Bugs07 OM-2).  */
    if (!OM_release_table_reserve(SCHED_active_process(), st_vm.active_context))
        return 0;
    ST_pop_n(st_vm.argument_count);
    st_vm.argument_count = 0;
    ST_send_selector(selector, 0);
    return 1;
#else
    /*  Chapter 27's table is a fixed 16-bit one and has no reserve to give. */
    return 0;
#endif
}

/*
 *  Activate st_vm.new_method on the receiver of the send on the stack.
 *
 *  `spread' is ST_OOP_INVALID for an ordinary send, whose arguments are
 *  the st_vm.argument_count slots above the receiver.  Otherwise it is the
 *  Array of perform:withArguments: or withArgs:executeMethod:, and the
 *  arguments are its elements, copied straight into the new frame
 *  (Bugs08 INTERP-14): the stack keeps the shape of that send --
 *  st_vm.argument_count is ITS count, the selector or method and the
 *  Array -- and everything below that reads the stack, the depth check,
 *  the out-of-memory send and the pop, reads it as that send's.
 */
#define ST_SPREAD_ARGS_MAX  31      /*  a method's argument count is 5 bits  */

static void
activate_method_from(st_oop spread)
{
    st_oop      method = st_vm.new_method;
    st_oop      header = method_header(method);
    uint32_t    slots  = ST_context_slots_for(header);
    st_oop      ctx;
    uint32_t    temps  = method_temporary_count(method);
    uint32_t    argc   = spread == ST_OOP_INVALID
                       ? st_vm.argument_count
                       : OM_fetch_word_length(spread);
    st_oop      spread_args[ST_SPREAD_ARGS_MAX];
    st_held     held;
    uint32_t    i;

    /*
     *  Too deep before out of room: a runaway recursion is a bug in a
     *  program and not a program that needs more room, and stopping it here
     *  costs a tenth of a second where letting it run to the table's end
     *  cost twenty seconds, twelve gigabytes and the whole process.  See
     *  ST_MAX_CALL_DEPTH.
     */
    if (depth_stops_activation(st_vm.argument_count))
        return;

    /*
     *  The Array's elements are taken now, before the context is
     *  allocated, and held across it (Bugs10 OM-5).  An allocation is a
     *  safepoint -- it may collect, or park for another worker's safepoint
     *  first -- and what another worker runs there runs in the middle of
     *  this activation: a two-way become: of the Array, which nothing
     *  refuses, gave it another body between the length read above and the
     *  loop below.  `shared become: other' against a 12-argument
     *  perform:withArguments: of `shared' handed the method an Association
     *  and a Character read from past the end of an empty Array, each
     *  stored as an argument and counted, in 6 sends of 69.  Taken now,
     *  the send is made with the elements the Array had when the
     *  primitive checked its length, as if the become: came after it.
     *  There are at most 31 of them: spread_activable has matched the
     *  length to the method's own argument count, which is five bits.
     *
     *  And the method is held too (Bugs10 OM-6).  The send has just found
     *  it in a method dictionary, and the root set took that dictionary to
     *  hold it, which is true on one thread: on two, another worker can
     *  put a new method in its place -- addSelector:withMethod:, any
     *  recompile, a Browser accept against a serving image -- and from
     *  then on the one being activated was named by st_vm.new_method
     *  alone, which the walk does not read.  A collection in this
     *  allocation swept it, and the context was made round a freed entry:
     *  its initial ip read from whatever was left there, and
     *  fetch_context_registers abandoning the activation with
     *  CorruptMethod, `a context whose method is not a CompiledMethod' --
     *  13 sends of 7,795, with another worker re-installing a copy of the
     *  method as fast as it could -- or, had the entry been taken again,
     *  running whatever had taken it in a frame sized for this one.
     *  Held, the send runs the method it found, which a send made a
     *  moment earlier would have run in any case.
     */
    ST_hold_enter(&held);
    ST_hold(&held, &method);
    if (spread != ST_OOP_INVALID) {
        if (argc > ST_SPREAD_ARGS_MAX)
            argc = ST_SPREAD_ARGS_MAX;
        for (i = 0; i < argc; ++i)
            spread_args[i] = OM_fetch_pointer(i, spread);
        ST_hold_n(&held, spread_args, argc);
    }
    ctx = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT, slots);
    if (!OM_is_object(ctx)) {
        ST_hold_leave(&held);
        /*
         *  Out of room, which used to be the end of the image.
         *
         *  The object table stopped at a fixed four million entries and this
         *  was where a program died -- with, in the case that found it, 282
         *  million words of heap still free.  It grows now, up to
         *  st_om_table_max, so reaching here means that ceiling or a real
         *  refusal from the allocator.
         *
         *  Where the stack is shallow enough to unwind, the image is TOLD
         *  before it is stopped.  Signalling costs objects at the moment
         *  there are none, so the ceiling is lifted by an emergency reserve
         *  first and #outOfMemory is then sent to the receiver of the send
         *  that could not be made.  A handler unwinds and the program
         *  carries on; an unhandled Error reports, resumes, allocates again,
         *  and arrives here with the reserve already spent, which is where
         *  the process stops -- a top-level evaluator, that is: a forked
         *  process ends at the report, its unwind blocks run, since a nil
         *  from a send that was never made is nothing to go on with (Bugs10
         *  SIDE-16, OutOfMemory>>carriesOnWhenUnhandled).  See
         *  send_out_of_memory for what `shallow enough' means and why there
         *  is a limit at all.
         *
         *  The send replaces the one that failed, so its answer is what that
         *  send answers.  Nothing else could be true: the method is exactly
         *  the one there was no room to enter.
         *
         *  And `the process stops' means the PROCESS (Bugs07 INTERP-3b).
         *  Where the image could not be told, this cleared st_vm.running,
         *  which ends the worker and with it the pool -- the end Bugs07
         *  INTERP-3 took away from the two allocating bytecodes, left here:
         *  one process handling its OutOfMemory and then allocating on in
         *  its handler, under -serve, took every other process, request and
         *  connection with it and the server exited `the image stopped on
         *  its own'.  abandon_active_process ends this process alone, as
         *  `Processor terminateActive' would, and the worker goes on to the
         *  next; what the runaway held is garbage once nothing refers to
         *  its stack, and the next collection takes it back.  With no pool
         *  -- -eval, -run -- the scheduler finds nothing else to run and
         *  the run ends as before, with the exit status of an unhandled
         *  error.  The line below is kept: which process it was and how
         *  full the table is are worth saying either way.
         */
        if (send_out_of_memory())
            return;
#ifdef ST_OM_MT
        fprintf(stderr, "st2026: out of memory activating a method: "
                        "%u words and %u object table entries free "
                        "(the table holds %u of at most %u; ST_MAX_OBJECTS "
                        "raises the ceiling)\n",
                OM_core_left(), OM_oops_left(),
                st_om_table_size, st_om_table_max);
#else
        /*  The Blue Book memory's table is Chapter 27's and does not grow. */
        fprintf(stderr, "st2026: out of memory activating a method: "
                        "%u words and %u object table entries free\n",
                OM_core_left(), OM_oops_left());
#endif
        abandon_active_process("out of memory activating a method");
        return;
    }
    OM_store_pointer(ST_CTX_SENDER, ctx, st_vm.active_context);
    OM_store_pointer(ST_CTX_IP, ctx,
                     OM_int_oop((st_int) method_initial_ip(method) + 1));
    OM_store_pointer(ST_CTX_SP, ctx, OM_int_oop((st_int) temps));
    OM_store_pointer(ST_CTX_METHOD, ctx, method);

    /*
     *  Arguments sit above the receiver on the sender's stack, or in the
     *  Array that does.  Move them into the new context's temporary
     *  frame, receiver first.
     */
    for (i = 0; i < argc; ++i) {
        st_oop  arg = spread == ST_OOP_INVALID
                    ? ST_stack_value(st_vm.argument_count - 1 - i)
                    : spread_args[i];

        OM_store_pointer(ST_CTX_TEMP_FRAME_START + i, ctx, arg);
    }
    ST_hold_leave(&held);
    OM_store_pointer(ST_CTX_RECEIVER, ctx,
                     ST_stack_value(st_vm.argument_count));
    ST_pop_n(st_vm.argument_count + 1);

    store_context_registers();
    ++st_vm.call_depth;
    /*
     *  Instantiation hands back a count of zero; making the context active
     *  is what gives it its one reference.  Nothing else refers to it -- the
     *  sender link points outward, not in -- so there is no second reference
     *  to release here.
     */
    set_active_context(ctx);
}

static void
activate_new_method(void)
{
    activate_method_from(ST_OOP_INVALID);
}

/*
 *  Activating a block context.  Lives here rather than in prim.c because it
 *  is a context switch and the registers are here.
 */
static int
activate_block(st_oop block, uint32_t argc, st_oop spread)
{
    st_oop      initial_ip;
    uint32_t    above = spread == ST_OOP_INVALID ? argc : 1;
    uint32_t    i;

    /*
     *  The arguments go in fields six onward, and the record is a copy of
     *  the block as somebody made it -- `BlockContext new: 0' has the six
     *  fixed fields and nothing for `value: 3' to land in, and the store
     *  wrote past the object (Bugs5 INTERP-4).  The primitive fails
     *  instead.  The same bound keeps the stack pointer, which starts at
     *  argc, inside the object for fetch_context_registers.
     */
    if (OM_fetch_word_length(block) < ST_CTX_TEMP_FRAME_START + argc)
        return 0;

    /*  See activate_new_method: a block can run away just as a method can. */
    if (depth_stops_activation(above))
        return 1;

    for (i = 0; i < argc; ++i)
        OM_store_pointer(ST_CTX_TEMP_FRAME_START + i, block,
                         spread == ST_OOP_INVALID
                         ? ST_stack_value(argc - 1 - i)
                         : OM_fetch_pointer(i, spread));
    ST_pop_n(above + 1);

    initial_ip = OM_fetch_pointer(ST_CTX_INITIAL_IP, block);
    OM_store_pointer(ST_CTX_IP, block, initial_ip);
    OM_store_pointer(ST_CTX_SP, block, OM_int_oop((st_int) argc));
    OM_store_pointer(ST_CTX_CALLER, block, st_vm.active_context);

    store_context_registers();
    ++st_vm.call_depth;
    set_active_context(block);
    return 1;
}

int
ST_activate_block(st_oop block, uint32_t argc)
{
    return activate_block(block, argc, ST_OOP_INVALID);
}

/*
 *  The same with the arguments in an Array, the one on top of the stack
 *  above the block that valueWithArguments: was sent to: they go from
 *  the Array into the frame, and the block and the Array are popped
 *  (Bugs08 INTERP-14; see primitive_value_with_arguments).
 */
int
ST_activate_block_spread(st_oop block, st_oop arguments)
{
    return activate_block(block, OM_fetch_word_length(arguments), arguments);
}

/*
 *  Is this a BlockClosure?
 *
 *  Through the VM-state slot rather than a guaranteed pointer, so that a
 *  build with no BlockClosure loaded -- the Blue Book one, and the bb build
 *  reading the 1983 image -- answers no to everything and never reaches any
 *  of the code below.  That is the whole of how the two block mechanisms
 *  coexist.
 */
int
ST_is_block_closure(st_oop p)
{
    st_oop  closure_class = st_om_vm_state[ST_VM_CLASS_BLOCK_CLOSURE];

    return OM_is_present(closure_class) && OM_is_object(p)
        && OM_fetch_class(p) == closure_class;
}

/*
 *  Activating a closure.  Beside ST_activate_block for the same reason: it
 *  is a context switch and the registers live here.
 *
 *  The difference from a BlockContext is the whole point.  A BlockContext IS
 *  the frame, so activating one writes into the object somebody is holding,
 *  and its variables live in the home method's temporaries.  A closure is
 *  only a description; each activation builds a MethodContext of its own,
 *  whose field 4 names the closure it is running, and whose temporary frame
 *  holds the arguments and the copied values.  fetch_context_registers
 *  needs no change for that: it already takes anything that is not a
 *  BlockContext as its own home, so the temporary bytecodes address this
 *  frame rather than an enclosing one.
 */

/*
 *  A block activated from a context marked by a reshape (receiver_limit_for)
 *  runs the same old method on the same migrated receiver, so it carries
 *  the same mark (Bugs07 KERNB-4).  A closure made before the reshape and
 *  first run after it -- the body of a loop the reshape interrupted -- is
 *  a new context each time, and without this every iteration started
 *  clean and indexed the migrated body by the old offsets.
 */
static void
inherit_kept_fields(st_oop ctx, st_oop outer)
{
#if defined(ST_OM_MT)
    if (OM_is_object(outer))
        OM_narrow_kept_fields(ctx, OM_kept_fields(outer));
#else
    (void) ctx;
    (void) outer;
#endif
}

/*
 *  Whether a closure, or the Array of a valueWithArguments:, is no longer
 *  what an activation read before allocating its context (Bugs10 OM-5).
 *
 *  An allocation is a safepoint: it may collect, and a worker that asks
 *  for a collection while another worker's safepoint is pending parks for
 *  that one first (WORKER_request_safepoint), so whatever another worker
 *  does at a safepoint can happen in the middle of an activation.  A
 *  collection is harmless here -- the closure and the Array are on the
 *  stack -- but a two-way become: is not: it is refused only for
 *  contexts, running methods and processes (ST_interp_swap_forbidden), so
 *  the closure can take another body, with another count of copied values
 *  and another outer context, and the Array another length, between the
 *  reads before the allocation and the copying after it.  The copying
 *  then read past the new body and stored what it found there as object
 *  pointers, each counted, and the method and receiver read from the old
 *  outer context were held by nothing.  Bugs07 KERNB-4 fixed the same
 *  thing for the receiver bound a bytecode caches; a length a primitive
 *  holds in a C local across an allocation was not looked at.  An oop
 *  survives an allocation; a length does not.
 *
 *  The outer context, and the method and receiver read from it, are
 *  compared as well as the lengths: a context that is not running can be
 *  swapped too, and the method and receiver are held through it alone.
 *  Found where they were, they are still held, by the closure's outer
 *  context, so they are still the objects that were read.
 */
static int
closure_moved(st_oop closure, uint32_t copied, st_oop outer, st_oop method,
              st_oop receiver, st_oop spread, uint32_t argc)
{
    return OM_fetch_word_length(closure) != ST_CLOSURE_FIRST_COPIED + copied
        || OM_fetch_pointer(ST_CLOSURE_OUTER_CONTEXT, closure) != outer
        || !context_shaped(outer)
        || OM_fetch_pointer(ST_CTX_METHOD, outer) != method
        || OM_fetch_pointer(ST_CTX_RECEIVER, outer) != receiver
        || (spread != ST_OOP_INVALID && OM_fetch_word_length(spread) != argc);
}

/*
 *  Build a closure's activation context WITHOUT entering it.
 *
 *  Forking needs this and nothing else does.  Process>>forContext: wants a
 *  context it can resume, and in 1983 that was easy because a BlockContext
 *  IS one -- `[...] newProcess' handed the block straight over.  A
 *  BlockClosure is not a context: it has three fields where a context has
 *  six, so passing one where 1983 passed a block reads off the end of the
 *  object.  ASAN caught it inside fetch_context_registers the first time
 *  anything forked.
 *
 *  So the closure is activated here the way ST_activate_closure activates
 *  it, with two differences: the sender is nil, because this frame is the
 *  bottom of a new process rather than a call from the current one, and
 *  the result is answered rather than entered.  Zero arguments, because a
 *  process starts a block that takes none.
 */
st_oop
ST_closure_as_context(st_oop closure)
{
    st_oop      outer;
    st_oop      method;
    st_oop      receiver;
    st_oop      ctx;
    uint32_t    copied;
    uint32_t    slots;
    uint32_t    i;

    /*
     *  Primitive 207 is reachable with any receiver -- `Object new withArgs:
     *  #() executeMethod: (BlockClosure compiledMethodAt: #asContext)' --
     *  and outerContext is an instance variable (Bugs5 INTERP-4): both are
     *  checked before anything is read through them.
     */
retry:
    if (!ST_is_block_closure(closure))
        return ST_OOP_INVALID;
    copied = OM_fetch_word_length(closure);
    if (copied < ST_CLOSURE_FIRST_COPIED)
        return ST_OOP_INVALID;
    copied -= ST_CLOSURE_FIRST_COPIED;

    outer = OM_fetch_pointer(ST_CLOSURE_OUTER_CONTEXT, closure);
    if (!context_shaped(outer))
        return ST_OOP_INVALID;
    method   = OM_fetch_pointer(ST_CTX_METHOD, outer);
    receiver = OM_fetch_pointer(ST_CTX_RECEIVER, outer);
    if (!ST_method_shaped(method))
        return ST_OOP_INVALID;

    slots = ST_context_slots_for(method_header(method));
    if (copied + ST_CTX_TEMP_FRAME_START > slots)
        return ST_OOP_INVALID;

    ctx = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT, slots);
    if (!OM_is_object(ctx))
        return ST_OOP_INVALID;
    /*  As in activate_closure (Bugs10 OM-5).  */
    if (closure_moved(closure, copied, outer, method, receiver,
                      ST_OOP_INVALID, 0))
        goto retry;

    for (i = 0; i < copied; ++i)
        OM_store_pointer(ST_CTX_TEMP_FRAME_START + i, ctx,
                         OM_fetch_pointer(ST_CLOSURE_FIRST_COPIED + i,
                                          closure));

    OM_store_pointer(ST_CTX_SENDER,   ctx, ST_NIL);
    OM_store_pointer(ST_CTX_IP,       ctx,
                     OM_fetch_pointer(ST_CLOSURE_STARTPC, closure));
    OM_store_pointer(ST_CTX_SP,       ctx, OM_int_oop((st_int) copied));
    OM_store_pointer(ST_CTX_METHOD,   ctx, method);
    OM_store_pointer(ST_CTX_CLOSURE,  ctx, closure);
    OM_store_pointer(ST_CTX_RECEIVER, ctx, receiver);
    inherit_kept_fields(ctx, outer);
    return ctx;
}

static int
activate_closure(st_oop closure, uint32_t argc, st_oop spread)
{
    st_oop      outer;
    st_oop      method;
    st_oop      receiver;
    st_oop      ctx;
    uint32_t    copied;
    uint32_t    slots;
    uint32_t    above = spread == ST_OOP_INVALID ? argc : 1;
    uint32_t    i;
    int         again = 0;

retry:
    /*
     *  Taken again after an allocation that found the closure or the Array
     *  changed (see closure_moved below), and checked again against the
     *  arguments the primitive was sent with, which it checked once
     *  already: a closure that has taken another's body may want another
     *  count, and an Array another length.  The primitive then fails, as
     *  it would have had the become: come first.
     */
    if (again) {
        st_oop  want = OM_fetch_pointer(ST_CLOSURE_NUM_ARGS, closure);

        if (spread != ST_OOP_INVALID)
            argc = OM_fetch_word_length(spread);
        if (!OM_is_int(want) || OM_int_value(want) != (st_int) argc)
            return 0;
    }
    copied = OM_fetch_word_length(closure);
    if (copied < ST_CLOSURE_FIRST_COPIED)
        return 0;
    copied -= ST_CLOSURE_FIRST_COPIED;

    /*
     *  The method and receiver come from the closure's birthplace, and a
     *  closure activation carries both, so this reads correctly however
     *  deeply closures are nested.  Note do_return nils a returning
     *  context's sender and ip but leaves its method and receiver intact --
     *  which is exactly what lets a closure outlive its creator.
     *
     *  outerContext is an instance variable, so `[3] instVarAt: 1 put:
     *  Object new' made the two fetches read an object with no fields,
     *  and a method that was not one was then sized by its `header'
     *  (Bugs5 INTERP-4).  Both are checked; the primitive fails.
     */
    outer = OM_fetch_pointer(ST_CLOSURE_OUTER_CONTEXT, closure);
    if (!context_shaped(outer))
        return 0;
    method   = OM_fetch_pointer(ST_CTX_METHOD, outer);
    receiver = OM_fetch_pointer(ST_CTX_RECEIVER, outer);
    if (!ST_method_shaped(method))
        return 0;

    slots = ST_context_slots_for(method_header(method));
    if (argc + copied + ST_CTX_TEMP_FRAME_START > slots)
        return 0;                   /*  the frame cannot hold them  */

    /*
     *  See activate_new_method.  This is the path a runaway BLOCK takes --
     *  `b := [:x | b value: x + 1]. b value: 0' never activates a method at
     *  all, because value: is a primitive -- so guarding methods alone
     *  would have left the shortest runaway in Smalltalk unguarded.
     */
    if (depth_stops_activation(above))
        return 1;

    ctx = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT, slots);
    if (!OM_is_object(ctx))
        return 0;
    /*
     *  What was read before the allocation is read again after it (Bugs10
     *  OM-5): see closure_moved.  The context made for the old body is
     *  left to the collector -- nothing refers to it -- and the activation
     *  starts over from the closure as it is now.
     */
    if (closure_moved(closure, copied, outer, method, receiver, spread,
                      argc)) {
        again = 1;
        goto retry;
    }

    /*
     *  The frame is [arguments][copied values][the block's own temporaries
     *  and working stack], which is what the operand indices of the remote
     *  temporary bytecodes are counted against.  The arguments come from
     *  the stack, or from the Array valueWithArguments: was given.
     */
    for (i = 0; i < argc; ++i)
        OM_store_pointer(ST_CTX_TEMP_FRAME_START + i, ctx,
                         spread == ST_OOP_INVALID
                         ? ST_stack_value(argc - 1 - i)
                         : OM_fetch_pointer(i, spread));
    for (i = 0; i < copied; ++i)
        OM_store_pointer(ST_CTX_TEMP_FRAME_START + argc + i, ctx,
                         OM_fetch_pointer(ST_CLOSURE_FIRST_COPIED + i,
                                          closure));
    ST_pop_n(above + 1);

    OM_store_pointer(ST_CTX_SENDER,   ctx, st_vm.active_context);
    OM_store_pointer(ST_CTX_IP,       ctx,
                     OM_fetch_pointer(ST_CLOSURE_STARTPC, closure));
    OM_store_pointer(ST_CTX_SP,       ctx,
                     OM_int_oop((st_int) (argc + copied)));
    OM_store_pointer(ST_CTX_METHOD,   ctx, method);
    OM_store_pointer(ST_CTX_CLOSURE,  ctx, closure);
    OM_store_pointer(ST_CTX_RECEIVER, ctx, receiver);
    inherit_kept_fields(ctx, outer);

    store_context_registers();
    ++st_vm.call_depth;
    set_active_context(ctx);
    return 1;
}

int
ST_activate_closure(st_oop closure, uint32_t argc)
{
    return activate_closure(closure, argc, ST_OOP_INVALID);
}

/*
 *  The same with the arguments in an Array, the one on top of the stack
 *  above the closure valueWithArguments: was sent to: they go from the
 *  Array into the new frame, and the closure and the Array are popped
 *  (Bugs08 INTERP-14; see primitive_value_with_arguments).
 */
int
ST_activate_closure_spread(st_oop closure, st_oop arguments)
{
    return activate_closure(closure, OM_fetch_word_length(arguments),
                            arguments);
}

#ifdef ST_OM_MT
/*
 *  Whether the stack a return is leaving ends in a closure activation: the
 *  context newProcess puts at the bottom of a forked process (see
 *  do_return).  The context being returned from is the active one or one
 *  below it -- ST_return_to unwinds to a frame -- so the bottom is found
 *  by walking down from the active context, bounded like
 *  context_on_chain.
 */
static int
bottom_is_a_process_block(void)
{
    st_oop      ctx  = st_vm.active_context;
    uint32_t    hops = (uint32_t) ST_load_relaxed(&st_om_table_limit);

    while (hops-- > 0 && context_shaped(ctx)) {
        st_oop  sender = OM_fetch_pointer(ST_CTX_SENDER, ctx);

        if (sender == ST_NIL || !OM_is_object(sender))
            return OM_fetch_class(ctx) == ST_CLASS_METHOD_CONTEXT
                && ST_is_block_closure(OM_fetch_pointer(ST_CTX_CLOSURE,
                                                        ctx));
        ctx = sender;
    }
    return 0;
}

/*
 *  Whether the process returning off the bottom of its stack is some
 *  process other than the run's own (Bugs10 INTERP-6; see do_return).
 *  With no own process named, none is.
 */
static int
bottom_is_not_the_runs_own(void)
{
    st_oop  own    = (st_oop) ST_load_acquire(&own_process);
    st_oop  active = SCHED_active_process();

    return own != ST_OOP_INVALID && OM_is_present(active) && active != own;
}
#endif

static void
do_return(st_oop result, st_oop to_context, int from_block)
{
    st_oop  sender = to_context;

    ST_trace_return(result, from_block);

    /*
     *  nil is a live object, so testing reachability alone would let a
     *  return off the bottom of the stack dereference it.  An empty slot in
     *  Smalltalk holds nil, and that is what has to be checked for.
     *
     *  nil alone (Bugs10 INTERP-6).  A sender that is no object at all --
     *  `thisContext sender instVarAt: 1 put: 3', a swapSender: handed a
     *  count -- was taken for the bottom of the world with nil, and is
     *  as much not a context as a String is: it goes to the arm below,
     *  which diagnoses it and ends the process.
     */
    if (sender == ST_NIL) {
        /*  The bottom of the world: keep the answer and stop.  */
        if (ST_env_switch("ST_BOTTOM_LOG")) {
            fprintf(stderr, "st2026: returned off the bottom at cycle %llu\n",
                    (unsigned long long) st_vm.cycle);
            ST_report_backtrace();
        }
#ifdef ST_OM_MT
        /*
         *  Unless it is the bottom of a forked process, which is not the
         *  world (Bugs08 OM-1).  Stopping the run here ends this worker,
         *  and under -serve one worker leaving ends the pool: every
         *  request, connection and process went with it, exactly the end
         *  Bugs07 INTERP-3b took away from a process the interpreter could
         *  not tell.  A forked process's bottom is the block newProcess
         *  made -- `[self value. Processor terminateActive]', as a closure
         *  activation with a nil sender -- and that block never returns:
         *  terminateActive does not answer.  Except when it could not be
         *  entered.  A process that ends while another's OutOfMemory
         *  handler holds the object table full is refused the context for
         *  terminateActive like any other send, is told, has no handler
         *  of its own out there below its block, and the report answers
         *  nil -- and the block returned off the bottom and took the
         *  server with it.  So a return off a closure activation at the
         *  bottom of a process ends that process, as abandon_active_process
         *  does; the worker goes on to the next.  A doIt's bottom, a
         *  method activation -- -eval's expression, -serve's startup, the
         *  bootstrap's initializers, a test harness's bare context -- is
         *  the run's own and ends the run as it always has.
         */
        if (bottom_is_a_process_block() && SCHED_end_active()) {
            if (errors_reported)
                fprintf(stderr, "st2026: a process returned off the bottom "
                                "of its stack; the process is ended\n");
            return;
        }
        /*
         *  And a method activation at the bottom of any process but the
         *  run's own is a chain somebody cut (Bugs10 INTERP-6):
         *  `thisContext sender instVarAt: 1 put: nil' in a forked process,
         *  or a blank context spliced under a parked one, whose
         *  abandonment as a CorruptMethod returns to the blank frame's nil
         *  sender.  Taken for a doIt's bottom, either cleared
         *  st_vm.running, and under -serve that worker's run ending ended
         *  the pool -- `the image stopped on its own', exit 1, nothing on
         *  standard error to say why.  The run's own is the process its
         *  driver named (ST_interp_set_own_process); a run that names
         *  none -- the bootstrap's initializers, a test harness's bare
         *  context -- ends here as it always has.
         */
        if (bottom_is_not_the_runs_own()) {
            char    name[200];

            if (!name_method(st_vm.receiver, st_vm.method, name, sizeof name))
                snprintf(name, sizeof name, "?");
            fprintf(stderr, "st2026: cannot return from %s: its sender is "
                            "nil and it is not the bottom of a process; the "
                            "process is ended\n", name);
            ST_report_backtrace();
            ++st_vm.unhandled_errors;
            if (!SCHED_end_active())
                SCHED_suspend_active();
            return;
        }
#endif
        st_vm.return_value = result;
        st_vm.running      = 0;
        return;
    }
    /*
     *  A sender that is an object but not a context -- `thisContext
     *  instVarAt: 1 put: 'abc'', a swapSender: gone wrong -- has nothing to
     *  return to (Bugs08 INTERP-7).  set_active_context refused it, as it
     *  must, and then cleared st_vm.running: under -serve one such return
     *  in any forked process stopped the pool, every request and process
     *  with it, where a damaged pc, stack pointer or method in the same
     *  context is a CorruptMethod for that one process.  So the PROCESS is
     *  ended, as abandon_active_process and a chain that loops end one
     *  (see corrupt_method), after the diagnosis set_active_context gave;
     *  a run with no process of its own to end parks as they do, and the
     *  scheduler then finds what else there is to run, or says there is
     *  nothing.  A sender that is no object -- a SmallInteger -- is one
     *  more (Bugs10 INTERP-6).
     */
    if (!OM_is_object(sender)
     || (OM_fetch_class(sender) != ST_CLASS_METHOD_CONTEXT
      && OM_fetch_class(sender) != ST_CLASS_BLOCK_CONTEXT)) {
        char    name[200];

        if (!name_method(st_vm.receiver, st_vm.method, name, sizeof name))
            snprintf(name, sizeof name, "?");
        fprintf(stderr, "st2026: cannot return from %s: its sender (oop "
                        "%#llx) is not a context; the process is ended\n",
                name, (unsigned long long) sender);
        ST_report_backtrace();
        ++st_vm.unhandled_errors;
        if (!SCHED_end_active())
            SCHED_suspend_active();
        return;
    }
    if (st_vm.call_depth > 0)
        --st_vm.call_depth;
    /*
     *  And the ceiling re-armed once this return brings the stack back
     *  under it (Bugs08 INTERP-12).  Only the jumps and a process switch
     *  cleared the flag, and the ordinary end of an unhandled depth error
     *  is neither: its report answers nil to the frame that was refused,
     *  and the program returns from there in the ordinary way -- so a
     *  stack that had been told once was never told again until the
     *  worker next switched process.  One test of the flag on the return
     *  path, which is clear but for the moments after a depth error.
     */
    if (st_vm.depth_signalled)
        rearm_depth_ceiling();

    /*
     *  Break the outgoing context's links before dropping it -- the Blue
     *  Book's nilContextFields.  Without this the sender chain stays whole
     *  whenever anything else still refers to the context, and every frame
     *  below it is retained: thisContext having been pushed, a BlockContext
     *  holding its home, a debugger looking on.  Contexts then pile up until
     *  the object table is gone, and the marking collector cannot help,
     *  because they really are still reachable.
     *
     *  The result and the destination are both counted across the switch so
     *  that neither can be the thing this release frees.
     */
    OM_increase_ref(sender);
    OM_increase_ref(result);
    OM_store_pointer(ST_CTX_SENDER, st_vm.active_context, ST_NIL);
    OM_store_pointer(ST_CTX_IP, st_vm.active_context, ST_NIL);
    set_active_context(sender);
    ST_push(result);
    OM_decrease_ref(result);
    OM_decrease_ref(sender);
}

/*
 *  ----------  Jumping to a context  ----------
 *
 *  Two operations the exception library cannot express in Smalltalk, both
 *  of them do_return's machinery under a different name.
 *
 *  ST_return_to abandons the running context and everything it called, and
 *  completes the send that created `ctx` with `value` -- which is how a
 *  handler makes its on:do: answer.  ST_resume_at goes the other way: it
 *  makes a suspended context current again with `value` pushed as the
 *  result of the send it stopped at, which is what a resumable exception
 *  needs.
 *
 *  Neither stores the outgoing registers, for the same reason do_return
 *  does not: the context they are leaving is not coming back.
 */
static int frames_through(st_oop from, st_oop home);

/*
 *  How many frames a jump to `ctx' takes off the top of the stack, `ctx'
 *  itself counted, or -1 when the count cannot be had from here: a sender
 *  written anywhere since st_vm.call_depth was last counted (the chain
 *  epoch, as the depth memo trusts it; Bugs10 INTERP-4), or `ctx' not
 *  found on the chain.  Asked before the jump, which nils the sender of
 *  the frame it leaves.
 */
static int
frames_to_jump(st_oop ctx)
{
    if (st_vm.depth_epoch != (unsigned) ST_load_relaxed(&chain_epoch))
        return -1;
    return frames_through(st_vm.active_context, ctx);
}

/*
 *  The depth after a jump that landed on `landed' having taken `gone'
 *  frames off the counter's value (frames_to_jump less what do_return took
 *  itself), or -1 for a count to be made again; and the ceiling's flag.
 *
 *  One jump, however many frames it skipped, and nobody counted them:
 *  the counter drifted upward for ever after the first caught exception,
 *  and the depth ceiling fired on a stack three frames deep (Bugs4
 *  PROC-1).  So every jump recounted, walking the whole stack to its
 *  bottom -- which made a jump cost the depth of the stack under it and
 *  not the frames it left (Bugs11 INTERP-7).  A jump is not rare: a `^'
 *  out of a critical:, an ensure: or an ifCurtailed: is one (through
 *  aboutToReturn:through: and return:), and so is every exception handled
 *  by return: or by falling off its handler.  A recursion that left a
 *  critical: or an ensure: by `^' at every level was quadratic -- 20,000
 *  levels took 8.6 s against 59 ms for the same recursion answering
 *  through the block's value -- and 2,000 handled exceptions 50,000 frames
 *  down took 631 ms against 85 at the top.  The jumps already know the
 *  frames they leave, a walk from the top that stops at the target, so
 *  those are taken off; the whole stack is walked again only when a
 *  sender has been written since the count, as the depth memo trusts it
 *  (Bugs09 INTERP-7), or when the jump did not land where it was going --
 *  a return off the bottom that ended the process, a sender that is no
 *  context.
 *
 *  And the flag cleared only once the stack is back at the ceiling or
 *  under it, as an ordinary return clears it (rearm_depth_ceiling; Bugs11
 *  INTERP-2).  The jumps cleared it whatever the count said, and a jump
 *  made by a RecursionDepthExceeded handler's own code -- an inner
 *  on:do: handling a ZeroDivide by return:, a Warning resumed, a retry --
 *  lands well over the ceiling: the stack was over it, untold, and the
 *  handler's very next send was refused and a second RecursionDepthExceeded
 *  sent in its place, which nobody handled (its handler is the one
 *  running), was reported, and answered nil -- `12 printString' in the
 *  handler answered nil.  A handler's own return: lands at its on:do:,
 *  under the ceiling, and still re-arms it.
 */
static void
settle_depth_after_jump(int gone, st_oop landed)
{
    if (gone < 0 || st_vm.active_context != landed) {
        st_vm.depth_epoch = (unsigned) ST_load_relaxed(&chain_epoch);
        st_vm.call_depth  = ST_stack_depth();
    } else {
        st_vm.call_depth -= gone;
        if (st_vm.call_depth < 0)
            st_vm.call_depth = 0;
    }
    rearm_depth_ceiling();
    forget_put_off();
}

void
ST_return_to(st_oop value, st_oop ctx)
{
    st_oop  sender;
    int     frames;

    if (!OM_is_object(ctx))
        return;
    frames = frames_to_jump(ctx);
    sender = OM_fetch_pointer(ST_CTX_SENDER, ctx);
    do_return(value, sender, 0);
    /*  do_return took one; `ctx' and everything above it are gone.  */
    settle_depth_after_jump(frames < 0 ? -1 : frames - 1, sender);
}

/*
 *  Make `ctx' the running context for a jump to it: the context being
 *  LEFT has its sender and pc nilled, the Blue Book's nilContextFields,
 *  and the registers are fetched from `ctx'.
 *
 *  Unless `ctx' is the active context itself (Bugs08 INTERP-10).
 *  `thisContext resume: 3' and `thisContext restartAndJump' -- a retry
 *  helper handed the frame it runs in, the ported `thisContext restart'
 *  -- jump to the frame they run in, and the nilling landed on the very
 *  frame they were asked to continue: its pc nil, so it was abandoned as
 *  a CorruptMethod, and its sender nil, so that abandoning it returned
 *  off the bottom of the world.  Every frame below was lost with no
 *  handler or ensure: block run, and under -serve the worker's run
 *  ended and the pool with it.  There is nothing to leave when the jump
 *  stays where it is: resume: answers its value to the frame that sent
 *  it, from the registers it is running with, and a restart fetches
 *  them again from the pc and stack pointer it has just stored -- which
 *  the nil used to overwrite.
 */
static void
leave_for(st_oop ctx)
{
    if (ctx == st_vm.active_context)
        return;
    OM_store_pointer(ST_CTX_SENDER, st_vm.active_context, ST_NIL);
    OM_store_pointer(ST_CTX_IP, st_vm.active_context, ST_NIL);
    set_active_context(ctx);
}

/*
 *  Begin an activation again from its first bytecode.
 *
 *  This is what retry needs.  Re-sending on:do: from inside the handler
 *  would work once and grow the stack every time, so a retry that keeps
 *  failing runs out of memory rather than looping -- which is how an
 *  infinite retry crashed instead of hanging.  Restarting reuses the frame,
 *  and the arguments are already in it.
 *
 *  The reset happens here rather than through the 1983
 *  MethodContext>>restart, which resets a frame for the Debugger to resume
 *  later and sets its stack pointer to "numArgs + numTemps".  The header's
 *  temporary count already counts the arguments -- it is what
 *  activate_new_method uses for the stack pointer directly -- so that sum
 *  is the arguments twice, and the frame would come back with two junk
 *  slots below its stack.  Whether that was ever right for Xerox's own
 *  encoding is a question for the Debugger and not for this.
 */
/*
 *  The same for a closure's frame, which is a MethodContext with the
 *  closure in its fifth field: it begins again at the BLOCK's first
 *  bytecode, with the block's arguments where they are, its copied values
 *  put back from the closure, and its stack pointer just above them, as
 *  activate_closure first made it -- and as MethodContext>>restart has
 *  reset such a frame since Bugs07 GUI-6.
 *
 *  ST_restart_at used to treat it as its method's frame (Bugs08
 *  INTERP-11): pc at the method's first bytecode, stack pointer at the
 *  method's temporary count, the method's temporaries past its arguments
 *  nilled -- in the block's frame, over the block's arguments, copied
 *  values and temporary vector -- so the block's frame ran the whole
 *  method again from the top, making a fresh closure and evaluating it,
 *  and a ^ in the method's text ran in the block's frame.  A block that
 *  restarted itself twice answered (40 (methodStart 3)) where 1983's
 *  restart answers (40 (methodStart 1 2 3)).  The primitive's refusal of a
 *  "block frame" refused only a BlockContext, which no closure makes.
 *
 *  Answers 0, with nothing changed, for a closure whose count or start is
 *  not a SmallInteger or whose arguments and copied values the frame
 *  cannot hold -- a frame or closure put together by hand.
 */
static int
restart_closure_frame(st_oop ctx, st_oop closure)
{
    st_oop      nargs  = OM_fetch_pointer(ST_CLOSURE_NUM_ARGS, closure);
    st_oop      start  = OM_fetch_pointer(ST_CLOSURE_STARTPC, closure);
    uint32_t    length = OM_fetch_word_length(closure);
    st_int      argc;
    uint32_t    copied;
    uint32_t    i;

    if (!OM_is_int(nargs) || !OM_is_int(start)
     || length < ST_CLOSURE_FIRST_COPIED)
        return 0;
    copied = length - ST_CLOSURE_FIRST_COPIED;
    argc   = OM_int_value(nargs);
    if (argc < 0
     || argc + (st_int) copied + ST_CTX_TEMP_FRAME_START
        > (st_int) OM_fetch_word_length(ctx))
        return 0;
    for (i = 0; i < copied; ++i)
        OM_store_pointer(ST_CTX_TEMP_FRAME_START + (uint32_t) argc + i, ctx,
                         OM_fetch_pointer(ST_CLOSURE_FIRST_COPIED + i,
                                          closure));
    OM_store_pointer(ST_CTX_IP, ctx, start);
    OM_store_pointer(ST_CTX_SP, ctx, OM_int_oop(argc + (st_int) copied));
    return 1;
}

int
ST_restart_at(st_oop ctx)
{
    st_oop  method;
    st_oop  closure;
    int     frames;

    if (!OM_is_object(ctx))
        return 0;
    method = OM_fetch_pointer(ST_CTX_METHOD, ctx);
    if (!OM_is_object(method))
        return 0;
    closure = OM_fetch_pointer(ST_CTX_CLOSURE, ctx);
    if (ST_is_block_closure(closure)) {
        if (!restart_closure_frame(ctx, closure))
            return 0;
        goto restarted;
    }
    /*
     *  A frame too small for its method's temporaries is one made by hand;
     *  the nilling below would write past it.
     */
    if (method_temporary_count(method) + ST_CTX_TEMP_FRAME_START
        > OM_fetch_word_length(ctx))
        return 0;
    OM_store_pointer(ST_CTX_IP, ctx,
                     OM_int_oop((st_int) method_initial_ip(method) + 1));
    OM_store_pointer(ST_CTX_SP, ctx,
                     OM_int_oop((st_int) method_temporary_count(method)));
    /*
     *  And the temporaries nil again, as a new activation has them.  The
     *  arguments are kept -- they are the pattern being redone -- but
     *  everything the first run left in a temporary was still there when
     *  the second began, so a method that tests a temporary for nil before
     *  setting it saw the first run's value and the restart was not a
     *  restart.  Pharo's privRefresh nils them, and MethodContext>>restart,
     *  the Debugger's, now does the same (Bugs07 X-27).
     */
    {
        unsigned    temps = method_temporary_count(method);
        unsigned    i;

        for (i = method_argument_count(method); i < temps; ++i)
            OM_store_pointer(ST_CTX_TEMP_FRAME_START + i, ctx, ST_NIL);
    }
  restarted:
    frames = frames_to_jump(ctx);
    if (ctx == st_vm.active_context)
        fetch_context_registers();      /*  see leave_for  */
    else
        leave_for(ctx);
    /*
     *  And the depth counter, exactly as the two jumps either side of this
     *  one do.  A retry discards everything between the handler block and
     *  the frame being restarted -- the signal, the handler search, the
     *  handler activation, the retry itself, about seven frames -- and
     *  nothing was taking them off st_vm.call_depth, which counts sends and
     *  is decremented by returns that here do not happen.  So the counter
     *  climbed by seven per retry while the real stack stood still, and a
     *  perfectly shallow retry loop was told its "call stack went too deep"
     *  after about twenty-eight thousand turns, catchable only as
     *  RecursionDepthExceeded and impossible to explain from the stack it
     *  was raised on (Bugs4 PROC-1; measured with ST_MAX_CALL_DEPTH=2000,
     *  where it fired at retry 283 -- 2000/283 = 7.07).
     *
     *  A bare retry loop was fine, which is why it hid: with no outer
     *  handler and no ensure:, the counter is put right by the process
     *  switches that happen anyway.  Nesting the loop inside any other
     *  on:do: or ensure: is what makes it reproducible.
     *
     *  The frames above `ctx' are what it leaves; `ctx' stays (Bugs11
     *  INTERP-7, and the flag as INTERP-2 says; see
     *  settle_depth_after_jump).
     */
    settle_depth_after_jump(frames < 0 ? -1 : frames - 1, ctx);
    return 1;
}

void
ST_resume_at(st_oop value, st_oop ctx)
{
    int     frames;

    if (!OM_is_object(ctx))
        return;
    frames = frames_to_jump(ctx);
    leave_for(ctx);
    ST_push(value);
    /*  `ctx' stays; the frames above it are gone (Bugs11 INTERP-7).  */
    settle_depth_after_jump(frames < 0 ? -1 : frames - 1, ctx);
}

/*
 *  The first unwind-protected context strictly between `from` and `home`,
 *  or nil; *home_found says whether home was reached at all.
 *
 *  "Unwind-protected" is a method whose primitive index is 198 -- not a
 *  primitive at all but a MARK, which is why nothing in prim.c implements
 *  it: an unknown primitive already fails, so ensure: and ifCurtailed: run
 *  their Smalltalk bodies and the number is left as a label a walk can see.
 *  199 is the same trick for a handler.  Squeak does exactly this, and the
 *  1983 image was asked whether it uses either number for anything real:
 *  its highest primitive is 135.
 */
/*
 *  The primitive number a frame's method declares, or 0.
 *
 *  The class check is not defensive tidiness.  A BlockContext's field 3 is
 *  its ARGUMENT COUNT, not a method -- the two layouts share the slot --
 *  so reading it as a method on the way past a Blue Book block would take
 *  the body of a SmallInteger.  One image holds both kinds now, sources/
 *  being Blue Book and lib/ closures, so such a frame is not a hypothesis.
 */
unsigned
ST_context_primitive(st_oop ctx)
{
    st_oop  method;

    if (!OM_is_object(ctx)
     || OM_fetch_class(ctx) != ST_CLASS_METHOD_CONTEXT)
        return 0;
    method = OM_fetch_pointer(ST_CTX_METHOD, ctx);
    if (!OM_is_object(method))
        return 0;
    return ST_method_primitive_index(method);
}

/*
 *  Bounded like every walk down a chain (Bugs08 INTERP-2): a chain that
 *  loops finds no unwind block and no home, which is what is in it.
 */
static st_oop
find_unwind_between(st_oop from, st_oop home, int *home_found, int *frames)
{
    st_oop      ctx  = ST_sender_of(from);
    uint32_t    hops = ST_sender_walk_limit();

    *home_found = 0;
    *frames     = 1;                    /*  `from' itself  */
    while (OM_is_present(ctx) && hops-- > 0) {
        ++*frames;
        if (ctx == home) {
            *home_found = 1;
            return ST_NIL;
        }
        if (ST_context_primitive(ctx) == 198)
            return ctx;
        ctx = ST_sender_of(ctx);
    }
    return ST_NIL;
}

/*
 *  How many contexts a non-local return from `from' discards: `from'
 *  itself, every caller between it and `home', and `home'.  -1 when home
 *  is not on the chain at all -- nor within ST_sender_walk_limit links of
 *  `from', for a chain that loops (Bugs08 INTERP-2).  The Blue Book
 *  block's chain is its caller links, which share the field with a method
 *  context's sender.
 */
static int
frames_through(st_oop from, st_oop home)
{
    st_oop      ctx  = from;
    uint32_t    hops = ST_sender_walk_limit();
    int         n = 1;

    while (ctx != home) {
        ctx = ST_sender_of(ctx);
        if (!OM_is_present(ctx) || hops-- == 0)
            return -1;
        ++n;
    }
    return n;
}

/*
 *  Put the depth counter right after a non-local return (Bugs3 B15).
 *
 *  do_return takes one off the counter, which is right for the ordinary
 *  return it was written for and wrong for a `^' inside a block, which
 *  discards the block's context, every frame between it and its home, and
 *  the home itself in one jump.  The leak was one frame per non-local
 *  return, and the library returns out of blocks constantly -- includes:,
 *  detect:, at:ifAbsent:, inheritsFrom: and so isKindOf: and so every
 *  mixed-type arithmetic -- so `1 to: 200000 do: [:i | 1 + 1.0]' raised
 *  RecursionDepthExceeded on a stack three frames deep, and the count
 *  carried across evaluations in one Process because nothing ever reset
 *  it.  A recount by walking the whole stack would make deep recursion
 *  with a non-local return at every level quadratic here, so the frames
 *  are counted during the walk the return already makes and subtracted,
 *  and the whole-stack walk is kept only for the case where the home was
 *  not found on the chain.  The jumps do the same now (Bugs11 INTERP-7;
 *  see settle_depth_after_jump).
 *
 *  The ceiling's flag is re-armed only when the stack is genuinely under
 *  the ceiling again.  Re-arming it unconditionally, as the jumps once
 *  did (Bugs11 INTERP-2), would let a non-local return inside the
 *  reporting of a depth error -- which runs, by definition, from over the
 *  ceiling -- signal a second depth error from inside the first, and so
 *  on until the table was gone.
 */
static void
settle_depth_after_unwind(int discarded)
{
    if (discarded < 0)
        st_vm.call_depth = ST_stack_depth();
    else {
        st_vm.call_depth -= discarded - 1;      /*  do_return took one  */
        if (st_vm.call_depth < 0)
            st_vm.call_depth = 0;
    }
    rearm_depth_ceiling();
    forget_put_off();               /*  Bugs11 INTERP-3  */
}

/*
 *  Room for a send the VM makes in place of a `^' (Bugs08 INTERP-13).
 *
 *  cannotReturn: and aboutToReturn:through: push two and three objects
 *  that no bytecode counted, into the frame of the block that is
 *  returning.  ST_context_slots_for leaves every compiled method's
 *  contexts three slots for exactly this, but a context made by hand --
 *  `MethodContext new: 12', a header with no frame size in it -- can
 *  still be short, and ST_push only notes a refused push and returns: the
 *  send then went out with whatever lay under the pushes that did land as
 *  its receiver.  So the room is asked for first, and a frame that has
 *  none is abandoned as a CorruptMethod, which is what it is, rather than
 *  sent to a temporary.
 */
static int
vm_send_has_room(uint32_t pushes, const char *why)
{
    if (ST_stack_room() >= pushes)
        return 1;
    if (!st_vm.corrupt_reason)
        st_vm.corrupt_reason = why;
    st_vm.instruction_pointer = st_vm.method_end;
    return 0;
}

/*
 *  A non-local return whose home method has already returned.
 *
 *  cannotReturn: is sent whether or not the context's class has one.  The
 *  1983 library does not implement it -- SystemTracer names it as a
 *  special oop and nothing else -- and this used to look it up first and,
 *  finding nothing, stop the run and keep the block's value as its
 *  answer, which is a return off the bottom by another name: -eval
 *  printed the value as the answer of the whole doIt and -serve stopped
 *  every process (Bugs08 BB-2).  The Blue Book sends it regardless (ch.
 *  28), and so does this now: in 1983 the send is not understood and
 *  doesNotUnderstand: opens a notifier naming cannotReturn:, which is an
 *  error the user sees, and which -eval ends as an unhandled error (Bugs07
 *  COMP-8); a receiver with no doesNotUnderstand: either gets what
 *  send_does_not_understand gives every such send, as mustBeBoolean does
 *  (Bugs08 INTERP-6).  The st2026 library implements it, and raises.
 */
/*
 *  The value is counted across the pushes, as in send_about_to_return
 *  below and for the same fault (Bugs10 OM-9): the return bytecode popped
 *  it, so the slot ctx is pushed into is the one that held it, and that
 *  store released the only count a freshly made value had.  cannotReturn:
 *  was handed its own activation as the value.
 */
static void
send_cannot_return(st_oop ctx, st_oop result)
{
    if (!vm_send_has_room(2, "a cannotReturn: with no room in its frame "
                             "for the context and the value"))
        return;
    OM_increase_ref(result);
    ST_push(ctx);
    ST_push(result);
    OM_decrease_ref(result);
    ST_send_selector(ST_SELECTOR_CANNOT_RETURN, 1);
}

/*
 *  A conditional jump whose value is neither true nor false.
 *
 *  This used to stop the VM: ST_must_be_boolean printed a line, dumped a
 *  backtrace and set st_vm.running = 0.  There was no send, so there was
 *  nothing for `on: Error do:' to catch -- the process was simply gone,
 *  and with it every other worker's work, on a system whose whole claim is
 *  that it is a server on every core.  It was reachable from the library:
 *  `FileDirectory new printString' halted the image, because printOn:
 *  tests an instance variable that new never set, which is the single most
 *  common consequence of an uninitialised variable and the reason every
 *  other Smalltalk makes this an ordinary error.
 *
 *  So the Blue Book's own answer: put the value back and send it
 *  #mustBeBoolean, which Object implements and lib/Kernel-Exceptions
 *  overrides to signal a catchable NonBooleanReceiver.
 *
 *  The instruction pointer is REWOUND to the jump first, so what
 *  mustBeBoolean answers is retested by the same bytecode rather than
 *  landing on the stack beside a branch that was silently not taken.  That
 *  is what makes the 1983 comment -- "proceed for truth" -- true here: the
 *  method answers true, the jump runs again and takes the true arm, and
 *  the stack is the depth the compiler computed.  It also means a handler
 *  can answer false and pick the other arm.  Retesting could loop if
 *  mustBeBoolean answered a non-Boolean, which is why the override in
 *  lib/ answers one of exactly two objects whatever a handler does.
 *
 *  And it is sent whether or not the receiver's chain has one (Bugs08
 *  INTERP-6).  A chain with no mustBeBoolean was taken to mean the
 *  bootstrap, before Object has any methods, and the image was stopped:
 *  ST_must_be_boolean printed the line and cleared st_vm.running, and
 *  under -serve one worker leaving ends the pool.  But every class whose
 *  superclass is nil has such a chain -- it is how a forwarding proxy is
 *  written, `superclass: nil' and a doesNotUnderstand: -- and ordinary
 *  sends to one worked while the first `ifTrue:' on it took every other
 *  process with it, through no `on: Error do:'.  So the send is an
 *  ordinary send, and a receiver that does not understand it gets what
 *  any not-understood send gets from send_does_not_understand: its own
 *  doesNotUnderstand: (a proxy forwards mustBeBoolean, its target answers
 *  -- Boolean>>mustBeBoolean answers itself -- and the retested jump
 *  takes the target's arm), then cannotInterpret:, then nil's class's
 *  doesNotUnderstand:, a MessageNotUnderstood the process can catch; and
 *  only where the image has none of those, the end of this process and
 *  not of the pool.  A doesNotUnderstand: that answers another object
 *  with no mustBeBoolean is asked again by the retest, as a mustBeBoolean
 *  answering a non-Boolean would be: that loop is the receiver's to end.
 */
static void
send_must_be_boolean(st_oop value, uint32_t ip_at_start)
{
    st_vm.instruction_pointer = ip_at_start;
    ST_push(value);
    ST_send_selector(ST_SELECTOR_MUST_BE_BOOLEAN, 0);
}

/*
 *  Find `selector' up the receiver's chain, or failing that up nil's.
 *
 *  For the selectors the VM sends on its own account -- the errors it
 *  raises in place of something it could not do.  A receiver whose class
 *  chain does not reach Object, which `Behavior new new' is, has none of
 *  them; nil's class does reach Object, and Object's implementations of
 *  these send nothing to the receiver that it might not understand.  The
 *  send is still to the original receiver, which is what a handler wants
 *  to see.
 */
static st_oop
lookup_for_vm(st_oop selector, st_oop receiver)
{
    st_oop  found = ST_NIL;
    st_oop  method = lookup_method(selector, OM_fetch_class(receiver), &found);

    if (!OM_is_present(method))
        method = lookup_method(selector, OM_fetch_class(ST_NIL), &found);
    return method;
}

/*
 *  End the process this worker is running, and only that process.
 *
 *  Where the interpreter has nothing left to send and nobody to tell:
 *  a receiver nothing in the image can deliver a doesNotUnderstand: to,
 *  today; a compiler-emitted send that is not a send, before.  Those
 *  cleared st_vm.running, which is the right end for a single-process run
 *  and the wrong one for a pool (Bugs3 B5, B7): a worker whose run ends
 *  takes the pool with it, because `every worker idle' can never again be
 *  true for the rest.
 *
 *  So this does what `Processor terminateActive' does, from C: the
 *  process is ended -- a nil suspendedContext, as primitive 232 leaves
 *  -- and the worker looks for something else to run.  It used to be
 *  parked as if it had suspended itself, with its whole stack in its
 *  suspendedContext: resumable by anything that held it, and the
 *  image's activeProcess field, which names whatever a worker switched
 *  to last, held it -- so a runaway ended for want of memory kept every
 *  object it had made (Bugs07 X-2).  Unwind blocks are not run, as they
 *  never were: nothing here can run Smalltalk.
 *  Under -serve that is the next request; with one process and no pool
 *  the scheduler finds nothing, says so, and the run ends as it would
 *  have -- with the report first, and the exit code of an unhandled
 *  error rather than of an answer.
 */
static void
abandon_active_process(const char *why)
{
    if (errors_reported)
        fprintf(stderr, "st2026: %s; the process is ended\n", why);
    ST_report_backtrace();
    ST_pop_n(st_vm.argument_count + 1);
    ST_push(ST_NIL);
    st_vm.argument_count = 0;
    ++st_vm.unhandled_errors;
    /*  With no process of its own to end, the old park.  */
    if (!SCHED_end_active())
        SCHED_suspend_active();
}

/*
 *  An allocating bytecode found the object table at its ceiling.
 *
 *  Bugs07 INTERP-3.  138 (push a new Array: every `{a. b}' and every
 *  shared-temporary vector) and 143 (push a closure: every `[...]' that is
 *  not inlined) answered a refused allocation by clearing st_vm.running,
 *  which ends the worker and, under -serve, the pool: every other process
 *  stopped with the runaway, its `on: Error do:' never ran, and the server
 *  exited with `the image stopped on its own'.  The same runaway
 *  allocating through a send or a primitive was told, with an OutOfMemory
 *  it could handle (Bugs5 OM-8, Bugs6 OM-5).  So the bytecodes are told
 *  the same way: the operands are consumed by the caller, the receiver of
 *  the running method takes the place of the Array or closure that could
 *  not be made, and #outOfMemory is sent to it -- what that answers, a
 *  handler's value or nil after an unhandled report, is the value of the
 *  brace or block expression.  Where the image cannot be told (no
 *  reserve left for this process, a stack too deep to unwind, no
 *  #outOfMemory bound) it is this PROCESS that ends, never the run.
 */
static void
bytecode_out_of_memory(const char *why)
{
    ST_push(st_vm.receiver);
    st_vm.argument_count = 0;
    if (send_out_of_memory())
        return;
    abandon_active_process(why);
}

/*
 *  The same for the two objects a doesNotUnderstand: is delivered in
 *  (Bugs07 INTERP-3).  Neither allocation was checked: at the ceiling the
 *  Message was ST_OOP_INVALID, was pushed, and had the selector stored
 *  through it -- a write through the object table's entry 0.  The send
 *  that was not understood is replaced by #outOfMemory to its receiver,
 *  its arguments discarded, as activate_new_method replaces a send there
 *  was no room to enter.
 */
static void
dnu_out_of_memory(void)
{
    if (send_out_of_memory())
        return;
    abandon_active_process("out of memory delivering a message not "
                           "understood");
}

/*
 *  Abandon the running activation: its method cannot be executed (Bugs3
 *  B11).
 *
 *  The reasons are literal_at's, next_byte's and fetch_context_registers':
 *  a literal index past the frame, an instruction pointer past the end, a
 *  stack pointer outside the context, a method that is not one.  All of
 *  them used to be trusted and all of them segfaulted; none of them is a
 *  fault a handler could have seen coming, and none can be continued from,
 *  because the bytes that come next are the bytes that were wrong.
 *
 *  So the context is returned from, with nil, and the nil is then
 *  replaced by what #corruptMethod answers when sent to the receiver --
 *  the shape of send_depth_exceeded and send_out_of_memory: the error is
 *  raised in the image, from the sender's frame, where `on: Error do:'
 *  around the call can catch it, and unhandled it reports and answers nil
 *  to the sender, which carries on.  The line on stderr is kept
 *  regardless, because a method whose bytes have been rewritten is worth
 *  a line even when the image handles the error: nothing else says which
 *  method it was.
 *
 *  A profile that binds no #corruptMethod -- the Blue Book one -- gets
 *  the return with nil and the line, which is still not a segfault.
 */
static void
corrupt_method(const char *reason)
{
    st_oop      ctx = st_vm.active_context;
    st_oop      receiver = st_vm.receiver;
    st_oop      selector = st_om_vm_state[ST_VM_SELECTOR_CORRUPT_METHOD];
    st_oop      caller;
    char        name[200];

    st_vm.corrupt_reason = NULL;
    if (!name_method(receiver, st_vm.method, name, sizeof name))
        snprintf(name, sizeof name, "?");
    /*
     *  A chain that loops, found by ST_stack_depth (Bugs08 INTERP-2), has
     *  no caller to answer to that is not this context again, and nothing
     *  on it can handle an error: the PROCESS is ended, as
     *  abandon_active_process ends one -- without its pop, since this is
     *  between bytecodes with nothing of a send on the stack, and the
     *  stack goes with the process.
     */
    if (reason == chain_loops) {
        if (errors_reported)
            fprintf(stderr, "st2026: cannot run %s: %s; the process is "
                            "ended\n", name, reason);
        ST_report_backtrace();
        ++st_vm.unhandled_errors;
        if (!SCHED_end_active())
            SCHED_suspend_active();
        return;
    }
    if (errors_reported)
        fprintf(stderr, "st2026: cannot run %s: %s; the activation is "
                        "abandoned\n", name, reason);
    if (!OM_is_object(ctx)) {
        st_vm.running = 0;
        return;
    }
    caller = OM_fetch_pointer(ST_CTX_CALLER, ctx);
    /*
     *  Held across the return.  The abandoned context may be the only
     *  thing that refers to its receiver -- `Bugs3CM new foo' makes an
     *  instance whose one reference is the frame's receiver slot -- and
     *  do_return frees the frame.  Without this the send below went to
     *  whatever the object table next handed out under that number, which
     *  in the first run was an Array.
     */
    OM_increase_ref(receiver);
    do_return(ST_NIL, caller, 0);
    /*
     *  Not at the bottom of the world, and only where the image has a
     *  #corruptMethod to send; otherwise nil stands as the answer.
     *
     *  And only where the return reached the caller (Bugs10 INTERP-6).  A
     *  caller that is not a context, or nil under a process that is not
     *  the run's own, ends the PROCESS in do_return and leaves the run
     *  going -- and this went on to pop the stack it found and send
     *  #corruptMethod there: the ended process's own abandoned frame, or
     *  whichever the switch had made active.  A blank context spliced
     *  under a parked process did that every other run: the send ran on
     *  in the dead frame, was abandoned in its turn, and seven hundred
     *  rounds later the server died of a segmentation fault.  Not nil
     *  either, which an idle worker's registers hold once the process is
     *  gone: pushed on, it is a frame of no slots.
     */
    if (st_vm.running && caller != ST_NIL && st_vm.active_context == caller
     && OM_is_present(selector)
     && OM_is_present(lookup_for_vm(selector, receiver))) {
        ST_pop_n(1);
        ST_push(receiver);
        ST_send_selector(selector, 0);
    }
    OM_decrease_ref(receiver);
}

int
ST_argument_count_matches(st_oop receiver, st_oop selector, uint32_t argc)
{
    st_oop  found = ST_NIL;
    st_oop  method = lookup_method(selector, OM_fetch_class(receiver), &found);

    if (!OM_is_present(method))
        return 1;                       /*  doesNotUnderstand: takes any  */
    return method_argument_count(method) == argc;
}

static void
send_about_to_return(st_oop ctx, st_oop result, st_oop unwind, st_oop home)
{
    st_oop  selector = st_om_vm_state[ST_VM_SELECTOR_ABOUT_TO_RETURN];
    st_oop  found = ST_NIL;

    if (!OM_is_present(selector)
     || !OM_is_present(lookup_method(selector, OM_fetch_class(ctx), &found))) {
        /*
         *  No ensure: machinery in this image.  Returning without running
         *  the unwind blocks is what the system did before there were any.
         *  To the home's sender, which the caller found: a Blue Book
         *  block's field 4 is not a closure (Bugs10 INTERP-5).
         */
        do_return(result, OM_fetch_pointer(ST_CTX_SENDER, home), 0);
        return;
    }
    if (!vm_send_has_room(3, "an aboutToReturn:through: with no room in "
                             "its frame for the context, the value and the "
                             "unwind context"))
        return;
    /*
     *  The value is counted across the pushes (Bugs10 OM-9).  The return
     *  bytecode popped it, which leaves its reference in the slot just
     *  above the stack pointer -- for a value the return expression made
     *  (`^ws contents', `^Array with: 42 with: 43') the only reference
     *  there is -- and the first push below is a counted store into that
     *  very slot.  With no workers (-eval, -bootstrap, the desktop) a count
     *  that reaches zero frees on the spot, the second push put the freed
     *  oop back, the send's own context took its table entry, and the `^'
     *  out of every ensure:, ifCurtailed: and critical: answered the
     *  aboutToReturn:through: activation instead of its value, with no
     *  error.  do_return counts the same value across the same kind of
     *  switch, and for the same reason.
     */
    OM_increase_ref(result);
    ST_push(ctx);
    ST_push(result);
    ST_push(unwind);
    OM_decrease_ref(result);
    ST_send_selector(selector, 2);
}

/*
 *  Returning from a method, which is also how a block returns out of one.
 *
 *  The BlockContext arm below is the three lines this function used to be,
 *  with the depth accounting of Bugs3 B15 around them and the walk Bugs10
 *  INTERP-5 added, and is meant to stay that way: it is on the trace2
 *  path, which runs blockCopy: twice, and the value of that oracle depends
 *  on this code being untouched rather than carefully preserved.  The
 *  accounting and the walk read the caller chain and adjust a counter --
 *  no send, no bytecode, no object touched, for a home on the chain with
 *  no unwind frame before it, which is every return the 1983 image makes
 *  -- so the trace it produces is the trace it produced.
 *  Everything closures need is in the other arm, and do_return itself is
 *  not modified at all -- its nil-sender stop is what -eval depends on to
 *  get an answer back.
 */
static void
return_value(st_oop result)
{
    st_oop  ctx = st_vm.active_context;
    st_oop  home;
    st_oop  sender;

    if (OM_fetch_class(ctx) == ST_CLASS_BLOCK_CONTEXT) {
        int     discarded;

        home   = st_vm.home_context;
        sender = OM_fetch_pointer(ST_CTX_SENDER, home);
        /*
         *  A home that has returned, or whose sender has: the Blue Book's
         *  returnValue:to: sends cannotReturn: when the context it would
         *  return to has a nil pc (ch. 28), and a context that returns has
         *  its sender and pc made nil by do_return, as nilContextFields
         *  does.  This arm went straight to do_return, which read the
         *  dead home's nil sender as the bottom of the world: it kept the
         *  block's value as the run's answer and stopped, so `Object new
         *  zz04b value. ^#fellThrough' answered the 7 of `zz04b ^[^7]'
         *  under -eval, and under -serve the whole image stopped (Bugs08
         *  BB-2).  A home whose sender has returned is the other way the
         *  return has nowhere to go: the home was abandoned by a `^' that
         *  unwound through it, and its pc was left as it was.
         *
         *  A LIVE home with a nil sender is still the bottom of the world
         *  and still returns there -- -eval's doIt is one, `#(5 6) do: [:x
         *  | ^x * 1234567]' answers from it -- and a sender that is not a
         *  context is do_return's to diagnose (INTERP-7).  The two reads
         *  are all this adds to a block that returns to a live home, which
         *  trace2's two do, so the trace is the trace it was.
         */
        if (OM_fetch_pointer(ST_CTX_IP, home) == ST_NIL
         || (OM_is_object(sender)
          && (OM_fetch_class(sender) == ST_CLASS_METHOD_CONTEXT
           || OM_fetch_class(sender) == ST_CLASS_BLOCK_CONTEXT)
          && OM_fetch_pointer(ST_CTX_IP, sender) == ST_NIL)) {
            send_cannot_return(ctx, result);
            return;
        }
        /*
         *  And the closure arm's walk (Bugs10 INTERP-5).  The two reads
         *  above decide that the home is dead by a nil pc, which do_return
         *  writes into the frame it leaves and into nothing that frame
         *  called; so a live-looking home was taken on trust, and the `^'
         *  jumped to its sender without asking whether the home was on
         *  this chain or what lay between.  Three faults followed, all
         *  driven:
         *
         *  - an ensure: or ifCurtailed: between the block and its home --
         *    and so every Mutex>>critical:, Semaphore>>critical: and
         *    Monitor>>critical: -- was jumped over and its block never ran.
         *    The 1983 library is compiled in this dialect, and some
         *    twenty-eight of its methods return from inside a do: block
         *    (includes:, detect:ifNone:, keyAtValue:, indexOf:...), which
         *    every collection a user writes inherits: a collection whose
         *    do: holds a Mutex, as doc/CONCURRENCY.md asks for, kept that
         *    Mutex for ever after the first includes: that found its
         *    element, and every later add: waited on it;
         *  - a home that an exception's return: had jumped over, which
         *    ST_return_to leaves un-nilled, was taken as live, and the `^'
         *    resumed the abandoned frames -- a statement the program never
         *    reached ran, and its answer arrived at another on:do:;
         *  - a home live in ANOTHER process was returned into: the process
         *    valuing the block ran the other's frames as its own, and when
         *    the other was resumed its frame had been returned from under
         *    it.  On two workers at once, two threads would run one frame.
         *
         *  The walk looks for the home on the running chain, through the
         *  caller links a Blue Book block shares with a method's sender,
         *  and for the first unwind frame on the way: cannotReturn: when
         *  the home is not there, aboutToReturn:through: when an unwind
         *  frame lies before it, exactly as for a closure.  The 1983 image
         *  has no unwind frames and returns to live homes on the chain, so
         *  trace2 sees the bytecodes it saw; the walk is the one
         *  frames_through made, with a read of each frame's primitive.
         */
        {
            int     found = 0;
            st_oop  unwind = find_unwind_between(ctx, home, &found,
                                                 &discarded);

            if (OM_is_present(unwind) && frames_through(unwind, home) < 0) {
                send_cannot_return(ctx, result);
                return;
            }
            if (OM_is_present(unwind)) {
                send_about_to_return(ctx, result, unwind, home);
                return;
            }
            if (!found) {
                send_cannot_return(ctx, result);
                return;
            }
        }
        do_return(result, sender, 0);
        settle_depth_after_unwind(discarded);
        return;
    }

    /*
     *  A MethodContext.  Field 4 is nil for an ordinary method -- measured
     *  true of every context in the 1983 image -- so the loop below exits
     *  at once and this is the old behaviour with one extra read.
     */
    home = ctx;
    for (;;) {
        st_oop  closure = OM_fetch_pointer(ST_CTX_CLOSURE, home);
        st_oop  outer;

        if (!OM_is_present(closure))
            break;
        outer = OM_fetch_pointer(ST_CLOSURE_OUTER_CONTEXT, closure);
        if (!OM_is_object(outer)
         || OM_fetch_class(outer) != ST_CLASS_METHOD_CONTEXT) {
            send_cannot_return(ctx, result);
            return;
        }
        home = outer;
    }

    if (home == ctx) {
        sender = OM_fetch_pointer(ST_CTX_SENDER, home);
        do_return(result, sender, 0);
        return;
    }
    {
        int     found = 0;
        int     discarded = 0;
        st_oop  unwind = find_unwind_between(ctx, home, &found, &discarded);

        /*
         *  An unwind frame is used only when the home is beyond it (Bugs5
         *  INTERP-6).  aboutToReturn:through: runs every ensure block from
         *  here down to the home -- and when the home had already returned
         *  that was every ensure block to the bottom of the stack, the
         *  callers' included, before `home return:' failed with "a
         *  primitive has failed".  The search stopped at the first unwind
         *  frame without asking whether the home lay past it, so the walk
         *  is finished from there; it covers only the frames the search did
         *  not, and a dead home gets cannotReturn: with nothing run early.
         */
        if (OM_is_present(unwind) && frames_through(unwind, home) < 0) {
            send_cannot_return(ctx, result);
            return;
        }
        if (OM_is_present(unwind)) {
            send_about_to_return(ctx, result, unwind, home);
            return;
        }
        if (!found) {
            /*  The home method returned before this block ran.  */
            send_cannot_return(ctx, result);
            return;
        }
        sender = OM_fetch_pointer(ST_CTX_SENDER, home);
        do_return(result, sender, 0);
        settle_depth_after_unwind(discarded);
    }
}

/*  ----------  Sending  ----------  */

static void
send_does_not_understand_held(st_oop receiver, const st_oop *held,
                              st_oop lookup_class);

/*
 *  The selector is held while the Message is made (Bugs10 OM-7).  A
 *  selector perform: was given need be in no Symbol table and no method,
 *  and by the time the send fails its slot on the stack is gone -- the
 *  arguments moved down over it -- so whatever names it here may be all
 *  that does: primitives 83 and 84 keep a count on it, which stops a count
 *  falling to zero from freeing it, but the two allocations below can
 *  collect, and a collection rebuilds every count from what the walk
 *  reaches.  Under workers, with a collection in the window, 200
 *  Messages of 200 were built round a freed entry and named a String the
 *  image made later in it; the Message stored the stale oop, counted, and
 *  its death later took that count from whatever lived there.
 */
static void
send_does_not_understand(st_oop receiver, st_oop selector, st_oop lookup_class)
{
    st_held     held;

    ST_hold_enter(&held);
    ST_hold(&held, &selector);
    send_does_not_understand_held(receiver, &selector, lookup_class);
    ST_hold_leave(&held);
}

static void
send_does_not_understand_held(st_oop receiver, const st_oop *held,
                              st_oop lookup_class)
{
    st_oop  selector = *held;
    st_oop  args;
    st_oop  message;
    st_oop  method;
    st_oop  found;
    uint32_t i;

    /*
     *  Whichever of the two is made first is rooted on the stack before
     *  the second is allocated (Bugs6 OM-1).  It used to be the Array
     *  built and filled, then the Message allocated, and between the
     *  two the Array was held in a C local and nowhere else: count zero,
     *  on no stack, in no root.  Any allocation can run a collection,
     *  and the walk rebuilds counts from the roots, so a collection
     *  landing inside the Message's allocation swept the Array, and the
     *  Message was then built round a freed entry.  The handler's
     *  `e message arguments' read whatever next took that entry, or a
     *  NULL slot at the top of the table and a segmentation fault; and
     *  when the Message died, its release stole a count from the live
     *  object that had the entry by then.  Every unhandled send goes
     *  through here, so a server reached it by itself in minutes.
     *
     *  With the first of them in a slot of the context's stack -- marked
     *  up to the stack pointer -- the second can be allocated, the Array
     *  is stored into the Message before anything else is, and the walk
     *  reaches both.  This is the order doc/CONCURRENCY.md asks for under "Roots are the
     *  walk, not the count", and the order primitive_compile_method
     *  already keeps.
     *
     *  But never by growing the sender's stack (Bugs07 FIXES-1).  A
     *  context is sized to the compiler's `temporaries + max_stack_depth',
     *  and the deepest point of a method is usually a send with its
     *  arguments pushed, so when that send is the one not understood the
     *  frame is already full: the push of the Message was refused (setting
     *  corrupt_reason and moving the instruction pointer to the end), and
     *  this carried on as if it had happened -- the arguments were read
     *  one slot too deep, the pop took the receiver's slot too, and
     *  doesNotUnderstand: went to the method's last temporary with the
     *  receiver as its first argument; a handler that resumed came back to
     *  an activation already condemned, and got a CorruptMethod.
     *
     *  So the Message goes where the stack already has a slot.  With
     *  arguments, the Array is made first, while nothing unrooted is held,
     *  filled, and stored over the first argument's slot -- the stack
     *  roots it there and the first argument is safe inside it -- and only
     *  then is the Message made; the arguments are popped and the Message
     *  pushed into the first argument's place.  Without arguments the
     *  Message has to be pushed above the receiver, which is the one slot
     *  the bytecode did not count, and ST_context_slots_for gives every
     *  compiled method that slot; a context that still has no room -- one
     *  sized by hand, or from a header with no frame size in it -- is
     *  abandoned as a CorruptMethod rather than sent to a temporary.
     */
    if (st_vm.argument_count == 0) {
        if (ST_stack_room() == 0) {
            if (!st_vm.corrupt_reason)
                st_vm.corrupt_reason = "a unary send not understood with no "
                                       "slot in its frame for the Message";
            st_vm.instruction_pointer = st_vm.method_end;
            return;
        }
        message = OM_instantiate_pointers(ST_CLASS_MESSAGE, 2);
        if (!OM_is_object(message)) {
            dnu_out_of_memory();
            return;
        }
        ST_push(message);
        args = OM_instantiate_pointers(ST_CLASS_ARRAY, 0);
        if (!OM_is_object(args)) {
            ST_pop_n(1);
            dnu_out_of_memory();
            return;
        }
        OM_store_pointer(ST_MESSAGE_SELECTOR, message, *held);
        OM_store_pointer(ST_MESSAGE_ARGUMENTS, message, args);
    }  else  {
        args = OM_instantiate_pointers(ST_CLASS_ARRAY, st_vm.argument_count);
        if (!OM_is_object(args)) {
            dnu_out_of_memory();
            return;
        }
        for (i = 0; i < st_vm.argument_count; ++i)
            OM_store_pointer(i, args,
                             ST_stack_value(st_vm.argument_count - 1 - i));
        ST_stack_put(st_vm.argument_count - 1, args);
        message = OM_instantiate_pointers(ST_CLASS_MESSAGE, 2);
        if (!OM_is_object(message)) {
            /*  The Array in the first argument's slot goes with the rest. */
            dnu_out_of_memory();
            return;
        }
        /*
         *  Into the Message BEFORE the push: the push overwrites the slot
         *  that holds the Array's one count, and with no workers a count
         *  that reaches zero frees on the spot.
         */
        OM_store_pointer(ST_MESSAGE_SELECTOR, message, *held);
        OM_store_pointer(ST_MESSAGE_ARGUMENTS, message, args);
        ST_pop_n(st_vm.argument_count);
        ST_push(message);
    }
    st_vm.argument_count = 1;

    method = lookup_method(ST_SELECTOR_DOES_NOT_UNDERSTAND, lookup_class, &found);

    /*
     *  Nobody up the receiver's chain implements doesNotUnderstand: (Bugs3
     *  B7).  `Behavior new new' is such a receiver -- its class has no
     *  superclass and no methods -- and so is everything, once somebody
     *  has sent `Object removeSelector: #doesNotUnderstand:'.  This used
     *  to print a line and clear st_vm.running, which under -serve ends
     *  the worker and with it the pool: one reflective expression in one
     *  request took every other request down.
     *
     *  Three fallbacks, each an ordinary send the image can catch, before
     *  anything drastic:
     *
     *  cannotInterpret: first, looked up the receiver's chain.  The Blue
     *  Book reserves the selector for a class whose method dictionary is
     *  nil, and Squeak sends it with the Message; here it is what a class
     *  chain with no doesNotUnderstand: gets, which is the same idea one
     *  step further out, and it lets an image say what such a receiver
     *  should do.  lib/Kernel-Exceptions gives Object one that raises the
     *  MessageNotUnderstood doesNotUnderstand: would have.
     *
     *  Then doesNotUnderstand: again, from the class of nil: every image
     *  has nil, its class has Object above it, and Object's handler builds
     *  a MessageNotUnderstood from the Message and the receiver without
     *  sending the receiver anything it might not understand -- its
     *  description guards `receiver class name' with a handler for exactly
     *  this case.  A receiver whose chain does not reach Object thereby
     *  gets the error every other object gets.
     *
     *  Only when the image has no handler at all -- during the bootstrap,
     *  before Object has methods, or after both have been removed -- is
     *  the process ended, and then it is THIS process, not the pool.
     */
    if (!OM_is_present(method)) {
        st_oop  cannot = lookup_method(ST_SELECTOR_CANNOT_INTERPRET,
                                       lookup_class, &found);

        if (OM_is_present(cannot)
         && method_argument_count(cannot) == 1) {
            st_vm.message_selector = ST_SELECTOR_CANNOT_INTERPRET;
            method = cannot;
        }
    }
    if (!OM_is_present(method))
        method = lookup_method(ST_SELECTOR_DOES_NOT_UNDERSTAND,
                               OM_fetch_class(ST_NIL), &found);
    if (!OM_is_present(method)) {
        char        buf[256];
        char        name[256];
        char        why[600];
        uint32_t    n;
        uint32_t    k;

        /*
         *  Name the selector.  Reporting only that "something" was not
         *  understood leaves the reader to guess which of the dozen sends in
         *  a line it was, and the guess is usually wrong.  The selector is a
         *  Symbol, so its bytes are its text.
         */
        ST_print_object(receiver, buf, sizeof buf);
        n = OM_is_present(selector) ? OM_fetch_byte_length(selector) : 0;
        if (n > sizeof name - 1)
            n = sizeof name - 1;
        for (k = 0; k < n; ++k)
            name[k] = (char) OM_fetch_byte(k, selector);
        name[n] = '\0';

        snprintf(why, sizeof why, "%s does not understand #%s, and nothing "
                                  "in the image understands doesNotUnderstand: "
                                  "or cannotInterpret: either",
                 buf, n ? name : "(not a symbol)");
        if (ST_env_switch("ST_LOOKUP_LOG")) {
            st_oop      cls = OM_fetch_class(receiver);
            char        cname[64];
            unsigned    hops = 0;

            while (OM_is_present(cls) && ++hops <= MAX_SUPERCLASS_CHAIN) {
                st_oop  d = OM_fetch_pointer(ST_CLASS_METHOD_DICT, cls);

                OM_class_name_of(cls, cname, sizeof cname);
                {
                    uint32_t cap = OM_method_dict_capacity(d);
                    uint32_t s2;
                    uint32_t used = 0;
                    int      here = 0;

                    for (s2 = 0; s2 < cap; ++s2) {
                        st_oop k = OM_method_dict_key(d, s2);

                        if (k != ST_NIL && OM_is_object(k))
                            ++used;
                        if (k == selector)
                            here = 1;
                    }
                    fprintf(stderr, "    in %s: capacity %u, %u used,"
                                    " selector %s\n",
                            cname[0] ? cname : "?", cap, used,
                            here ? "PRESENT" : "absent");
                }
                cls = OM_fetch_pointer(ST_CLASS_SUPERCLASS, cls);
            }
        }
        abandon_active_process(why);
        return;
    }
    st_vm.new_method      = method;
    st_vm.primitive_index = 0;
    activate_new_method();
}

static void execute_new_method(st_oop receiver, st_oop selector,
                               st_oop lookup_class, int traced);

void
ST_send_selector(st_oop selector, uint32_t argc)
{
    st_oop  receiver;
    st_oop  cls;

    /*  Receiver and arguments both: a send reads argc + 1 slots.  */
    if (!stack_depth_ok(argc + 1))
        return;
    st_vm.message_selector = selector;
    st_vm.argument_count   = argc;
    receiver = ST_stack_value(argc);
    cls      = OM_fetch_class(receiver);
    execute_new_method(receiver, selector, cls, 1);
}

static void
send_to_class(st_oop selector, uint32_t argc, st_oop lookup_class)
{
    st_oop  receiver;

    if (!stack_depth_ok(argc + 1))
        return;
    st_vm.message_selector = selector;
    st_vm.argument_count   = argc;
    receiver = ST_stack_value(argc);
    /*
     *  Super sends are untraced.  The Xerox tracer reports sends from the
     *  ordinary send path only, so the one super send in trace2 -- at cycle
     *  181 -- produces no line even though it activates a method and
     *  execution continues inside it at cycle 182.
     */
    execute_new_method(receiver, selector, lookup_class, 0);
}

/*
 *  A send to super (bytecodes 133 and 134), looked up from the superclass
 *  of `bound', the class the method's last literal names.
 *
 *  From an activation a reshape has marked, the lookup can start in the
 *  wrong hierarchy (Bugs08 KERNB-2).  The mark (receiver_limit_for) lets
 *  an old method run on with the fields that kept their offsets and
 *  refuses the rest; but when the old method sends to super, its literal
 *  -- the global association for its class -- still names the OLD class
 *  from the moment the receiver is migrated until the redefinition reaches
 *  `environ at: #B put: newB', which is after every subclass has been
 *  recompiled.  So the lookup went through the old superclass and found
 *  the old method, compiled for the old offsets, and activated it in a
 *  NEW context, which no reshape had marked: `a := a + 1' in the inherited
 *  method wrote into what was now `b', 1,163,305 times in one run, with
 *  nothing raised -- for as long as the subclasses took to recompile.
 *
 *  So the context such a send makes carries the sender's mark, as a block
 *  activation does (inherit_kept_fields), and an inherited method that
 *  names only kept fields runs; one that names a moved field is refused
 *  there as a CorruptMethod.  Only when the class the literal names is no
 *  longer in the receiver's own chain: a super send that finds the
 *  receiver's current superclass finds the current method, compiled for
 *  the current offsets, and marking it would refuse fields it has right.
 *  A quick return of a moved field makes no context to mark, and is
 *  refused as the moved field it names.  The Blue Book memory has no
 *  marks and no second worker to reshape under a running method.
 */
#if defined(ST_OM_MT)
static int
class_in_chain(st_oop cls, st_oop from)
{
    unsigned    steps;

    for (steps = 0; steps < 65536 && OM_is_object(from); ++steps) {
        if (from == cls)
            return 1;
        from = OM_fetch_pointer(ST_CLASS_SUPERCLASS, from);
    }
    return 0;
}
#endif

static void
send_super(st_oop selector, uint32_t argc, st_oop bound)
{
    st_oop      lookup_class = OM_fetch_pointer(ST_CLASS_SUPERCLASS, bound);
#if defined(ST_OM_MT)
    uint32_t    kept = OM_is_object(st_vm.home_context)
                     ? OM_kept_fields(st_vm.home_context) : UINT32_MAX;

    if (kept != UINT32_MAX && st_vm.stack_pointer + 1
                              >= ST_CTX_TEMP_FRAME_START + argc + 1
     && !class_in_chain(bound, OM_fetch_class(ST_stack_value(argc)))) {
        st_oop      found = ST_NIL;
        st_oop      stale = lookup_method(selector, lookup_class, &found);
        st_oop      caller = st_vm.active_context;
        st_oop      ctx;

        if (OM_is_present(stale)) {
            st_oop  header = method_header(stale);

            if (ST_header_flag_value(header) == 6
             && ST_header_temporary_count(header) >= kept) {
                corrupt_method("a super send to a method that answers an "
                               "instance variable whose offset changed when "
                               "the receiver's class was reshaped under "
                               "this method");
                return;
            }
        }
        send_to_class(selector, argc, lookup_class);
        ctx = st_vm.active_context;
        if (OM_is_present(stale) && ctx != caller && OM_is_object(ctx)
         && OM_fetch_pointer(ST_CTX_METHOD, ctx) == stale
         && OM_fetch_pointer(ST_CTX_SENDER, ctx) == caller) {
            OM_narrow_kept_fields(ctx, kept);
            ST_refresh_receiver_limit();
        }
        return;
    }
#endif
    send_to_class(selector, argc, lookup_class);
}


/*
 *  Run `method' on the receiver and st_vm.argument_count arguments that
 *  are on the stack, exactly as a send does once lookup has found it: the
 *  quick returns, the argument-count check, the primitive, the activation.
 *  Shared by the send path and by primitive 188, withArgs:executeMethod:,
 *  which runs a CompiledMethod that is installed nowhere.
 */
static void
run_method_found(st_oop receiver, st_oop method)
{
    st_oop      header;
    unsigned    flag;
    st_held     held;
    int         answered;

    st_vm.new_method = method;
    header = method_header(method);
    flag   = ST_header_flag_value(header);

    /*
     *  Flags 5 and 6 are the quick returns: no context is built and no
     *  primitive runs, which is why a method that merely answers an
     *  instance variable costs almost nothing.  They are still ordinary
     *  sends as far as the trace is concerned -- "aPoint x" appears in
     *  trace2 and Point>>x is a flag-6 method.
     */
    if (flag == 5) {
        ST_pop_n(st_vm.argument_count);
        /*  receiver is now on top; leave it as the result  */
        return;
    }
    /*
     *  The field a flag-6 method answers is named by its header, and a
     *  header is whatever `newMethod:header:' was given: 28544 run on 3
     *  read through a SmallInteger, and on `Object new' answered whatever
     *  lay past the object (Bugs5 INTERP-4).  A field the receiver does not
     *  have is not a quick return; the method is activated instead, where
     *  its bytecodes meet receiver_variable_ok or the end of the method and
     *  the activation is abandoned with #corruptMethod -- a catchable error
     *  in place of a stray read.
     */
    if (flag == 6
     && ST_header_temporary_count(header) < receiver_field_count(receiver)) {
        uint32_t    index = ST_header_temporary_count(header);
        st_oop      value = OM_fetch_pointer(index, receiver);

        ST_pop_n(st_vm.argument_count + 1);
        ST_push(value);
        return;
    }

    /*
     *  The method's own argument count must agree with what the send
     *  supplied, or the stack frame we are about to build would be
     *  misaligned.
     *
     *  For EVERY method that gets this far, not only one with a header
     *  extension (Bugs08 INTERP-9).  The test was written for flag 7, whose
     *  count is in the extension, and the methods that carry the count AS
     *  their flag -- no primitive and at most four arguments, the commonest
     *  kind there is -- were activated whatever the send held.
     *  activate_new_method copies every argument the send pushed into the
     *  new frame from slot six on, and a small context has twelve slots
     *  past the six fixed ones: a 13-argument selector installed over
     *  `zero ^7' (addSelector:withMethod:, `methodDict at:put:', an alias
     *  table, a code generator that got one arity wrong) wrote the
     *  thirteenth argument one slot past the context's body, and
     *  OM_store_pointer released the `old value' it read there as if it
     *  were an object.  The heap was corrupt and the whole server aborted
     *  in malloc a few collections later; with fewer arguments it was
     *  silent -- the extra ones landed in the method's temporaries, and a
     *  method of more arguments than were sent saw nil for the rest.  The
     *  compiler cannot make such a send, and the perform primitives and
     *  188 refuse one before they get here, so this is a dictionary entry
     *  whose selector's arity is not the method's.
     *
     *  What is left past the quick returns is flags 0-4, 7, and a flag 6
     *  whose field the receiver does not have (activated below so that it
     *  meets the CorruptMethod check); method_argument_count answers the
     *  flag, the extension's count, and 0 for those.  Flags 5 and 6 that
     *  did return quickly read no argument and pop what was sent, so they
     *  need no test.
     */
    if (method_argument_count(method) != st_vm.argument_count) {
        /*
         *  Name the selector and show the stack.  The count alone says a
         *  frame would have been misaligned and nothing about where -- and
         *  the answer to "where" is the only thing anybody wants next.  I
         *  have hit this message twice while porting Pharo protocol, both
         *  times spent a run adding a print to find out which method it
         *  meant, and both times the answer was one send.
         *
         *  Reported, and then delivered as a doesNotUnderstand: rather
         *  than by clearing st_vm.running (Bugs3 B5).  `3 perform: #+'
         *  arrived here with no arguments for a method that takes one, and
         *  the halt ended the worker, and one worker leaving ends the pool
         *  -- a heartbeat process forked beside it stopped too.  The
         *  perform primitives now fail on the mismatch before the stack is
         *  shuffled, as the Blue Book's primitivePerform does, so what
         *  still reaches here is a compiler that emitted a send with the
         *  wrong count, or a method installed under a selector of another
         *  arity.  That is a bug worth a line on stderr, and it is
         *  still one process's bug: the receiver did not understand the
         *  message as it was sent, which is what doesNotUnderstand: means,
         *  and the Message it is handed carries the arguments as they
         *  came.  The error is catchable, reported by the image, and
         *  resumable with nil; the pool never hears of it.
         */
        char    selector[128];

        OM_string_of(st_vm.message_selector, selector, sizeof selector);
        fprintf(stderr, "st2026: %u arguments sent to #%s, which expects %u, "
                        "at cycle %llu\n",
                st_vm.argument_count, selector,
                method_argument_count(method),
                (unsigned long long) st_vm.cycle);
        ST_report_backtrace();
        send_does_not_understand(receiver, st_vm.message_selector,
                                 OM_fetch_class(receiver));
        return;
    }
    st_vm.primitive_index = ST_method_primitive_index(method);
    if (st_vm.primitive_index > 0) {
        ST_trace_primitive(st_vm.primitive_index);
        st_vm.success = 1;
        /*
         *  Only when this method supplies the arguments the primitive
         *  takes (Bugs07 INTERP-6).  Each handler pops the count of the
         *  method it was written for, and nothing held it to the method
         *  actually running: a primitive declared on a method of fewer
         *  arguments read the caller's temporary below the receiver as an
         *  operand and popped it, one declared on a method of more left an
         *  argument behind, and either way the sender's stack was a slot
         *  off from there on.  The count is right here -- the header check
         *  above has just matched it to the send -- so a mismatch is
         *  refused as any failing primitive is, and the body runs.  The
         *  trace above still shows the attempt, as it does for a failure.
         */
        if (!ST_primitive_fits(st_vm.primitive_index, st_vm.argument_count)) {
            activate_new_method();
            return;
        }
#ifdef ST_OM_MT
        (void) OM_take_table_refused();
#endif
        /*
         *  The method is held while its primitive runs (Bugs10 OM-6; see
         *  activate_method_from): a primitive that fails goes on to the
         *  method's body, and a primitive may allocate, or park the worker
         *  for seconds in a native region -- a database call, a connect --
         *  while another worker replaces the method and collects.  And the
         *  register is set again from it: a primitive that sent something
         *  before failing set it to the method that send found.
         */
        ST_hold_enter(&held);
        ST_hold(&held, &method);
        answered = ST_primitive_dispatch(st_vm.primitive_index);
        ST_hold_leave(&held);
        if (answered)
            return;                     /*  the primitive answered  */
        st_vm.new_method = method;
#ifdef ST_OM_MT
        /*
         *  Failed because the object table is at its ceiling: that is an
         *  OutOfMemory, delivered exactly as activate_new_method delivers
         *  one -- the reserve released and #outOfMemory sent in place of
         *  this send.  Running the fallback body instead raised `a
         *  primitive has failed' from a full table, and handling THAT
         *  error needs objects too: each attempt collected, found nothing,
         *  failed again, and the image spent its time in collections that
         *  reclaimed nothing instead of telling the program.  Only a
         *  runaway whose contexts were being recycled showed it -- with
         *  every context fresh, activation ran out first and took the
         *  path below (Bugs5 OM-8, found alongside, once OM-10 let the
         *  epoch recycle contexts with idle workers in the pool).
         */
        if (OM_take_table_refused() && send_out_of_memory())
            return;
#endif
        /*  Otherwise fall through and run the method's Smalltalk body.  */
    }
    activate_new_method();
}

void
ST_execute_method(st_oop method, uint32_t argc)
{
    st_vm.argument_count = argc;
    run_method_found(ST_stack_value(argc), method);
}

/*
 *  perform:withArguments: and withArgs:executeMethod: when the Array's
 *  elements do not fit the sender's frame (Bugs08 INTERP-14).
 *
 *  Both primitives spread the elements onto the sender's stack and then
 *  send, or run the method, as a bytecode would -- which is what a method
 *  with a primitive needs, since its primitive reads its arguments there.
 *  But the compiler sized the sender's frame for the sender's own pushes,
 *  and above the small-context floor what is spare at the send is the
 *  three slots ST_context_slots_for leaves: `^self perform: sel
 *  withArguments: args' with six arguments, from a method of seven
 *  temporaries, was refused with "the calling method's frame has no room
 *  for them", and whether it was came and went as temporaries were added
 *  to or taken from the CALLING method.  An activation copies its
 *  arguments out of the sender's stack into its own frame anyway, so
 *  where the method has no primitive they are copied from the Array
 *  instead and nothing is pushed.  The stack holds [receiver, selector or
 *  method, Array], the shape of the perform itself, and the activation
 *  pops all three.
 *
 *  Answers 0 with nothing changed where that cannot be done, and the
 *  primitive fails as before: a method with a primitive (none in the
 *  library takes more than five arguments, and the three slots plus the
 *  two the selector and the Array free always hold five), a quick return
 *  (which takes no arguments, so never gets here), a count that is not
 *  the method's, and -- for a send -- a selector the receiver does not
 *  understand, which the Smalltalk fallback delivers.
 */
static int
spread_activable(st_oop method, st_oop arguments)
{
    unsigned    flag = ST_header_flag_value(method_header(method));

    return flag != 5 && flag != 6 && ST_method_primitive_index(method) == 0
        && method_argument_count(method) == OM_fetch_word_length(arguments);
}

static void
activate_spread(st_oop method, st_oop arguments)
{
    st_vm.argument_count  = 2;
    st_vm.new_method      = method;
    st_vm.primitive_index = 0;
    activate_method_from(arguments);
}

int
ST_send_spread(st_oop selector, st_oop arguments)
{
    st_oop      receiver = ST_stack_value(2);
    st_oop      found = ST_NIL;
    st_oop      method;
    st_oop      args[ST_TRACE_MAX_ARGS];
    uint32_t    count = OM_fetch_word_length(arguments);
    uint32_t    i;

    method = lookup_method(selector, OM_fetch_class(receiver), &found);
    if (!OM_is_present(method) || !spread_activable(method, arguments))
        return 0;
    /*  Traced as the send it stands for, as ST_send_selector would.  */
    for (i = 0; i < count && i < ST_TRACE_MAX_ARGS; ++i)
        args[i] = OM_fetch_pointer(i, arguments);
    ST_trace_send(receiver, selector, count, args);
    st_vm.message_selector = selector;
    activate_spread(method, arguments);
    return 1;
}

int
ST_execute_method_spread(st_oop method, st_oop arguments)
{
    if (!spread_activable(method, arguments))
        return 0;
    activate_spread(method, arguments);
    return 1;
}

unsigned
ST_method_argument_count(st_oop method)
{
    return method_argument_count(method);
}

static void
execute_new_method(st_oop receiver, st_oop selector, st_oop lookup_class,
                   int traced)
{
    st_oop      found;
    st_oop      method;
    st_oop      args[ST_TRACE_MAX_ARGS];
    uint32_t    i;

    method = lookup_method(selector, lookup_class, &found);

    /*  Only what the trace will print; it reads no further (INTERP-11).  */
    for (i = 0; i < st_vm.argument_count && i < ST_TRACE_MAX_ARGS; ++i)
        args[i] = ST_stack_value(st_vm.argument_count - 1 - i);

    if (traced)
        ST_trace_send(receiver, selector, st_vm.argument_count, args);

    if (!OM_is_present(method)) {
        send_does_not_understand(receiver, selector, lookup_class);
        return;
    }
    run_method_found(receiver, method);
}

/*  ----------  Special selector sends  ----------  */

static void
send_special_selector(uint8_t code)
{
    uint32_t    index = (uint32_t) (code - 176) * 2;
    st_oop      selector;
    uint32_t    argc;

    st_vm.success = 1;
    if (ST_special_selector_primitive(code))
        return;

    selector = OM_fetch_pointer(index, ST_SPECIAL_SELECTORS);
    argc     = (uint32_t) OM_int_value(
                    OM_fetch_pointer(index + 1, ST_SPECIAL_SELECTORS));
    ST_send_selector(selector, argc);
}

/*  ----------  Startup  ----------  */

int
ST_interp_init(char *errbuf, size_t errlen)
{
    st_oop  scheduler;
    st_oop  process;
    st_oop  context;

    /*
     *  Forgotten and not released: the image was loaded since they were
     *  set, if they were, and what they named is not in it (Bugs11
     *  SIDE-13; see ST_interp_clear_registers).
     */
    ST_interp_forget_registers();

    /*
     *  A scheduler with the two fields the VM reads, and not only an object
     *  (Bugs11 SIDE-14): activeProcess, below, is read out of it, and a
     *  file whose association held something else had it read out of a
     *  String's bytes or past a one-field object's body.
     */
    scheduler = OM_fetch_pointer(ST_ASSOCIATION_VALUE, ST_SCHEDULER_ASSOCIATION);
    if (!OM_is_present(scheduler) || !OM_pointer_bit(scheduler)
     || OM_fetch_word_length(scheduler) <= ST_SCHEDULER_ACTIVE_PROCESS) {
        if (errbuf)
            snprintf(errbuf, errlen, "scheduler association holds no scheduler");
        return -1;
    }
    /*
     *  Reconnect the VM to the image it was saved from.
     *
     *  Only if nothing is connected yet: a bootstrap has already made these
     *  connections for real, and the slots hold what it made.  A reload has
     *  the slots and nothing else, which is the case this exists for.
     *
     *  And only an object that is there (Bugs11 OM-1).  The loader's
     *  collection reclaimed a display Form or input Semaphore that only C
     *  held when the image was saved, and this adopted the freed entry:
     *  the next object made in it was the screen, or was signalled for
     *  every input event, and the next beDisplay let go of a count C had
     *  never had.  The collection keeps them now (collect_at_safepoint in
     *  src/om/om_mt.c); a slot that names nothing all the same -- an
     *  image file written otherwise -- is cleared, and the image runs
     *  with no screen or input semaphore until it makes one, as one saved
     *  without them does.
     */
    if (st_om_vm_state[ST_VM_DISPLAY] != ST_NIL
     && !OM_is_present(st_om_vm_state[ST_VM_DISPLAY]))
        st_om_vm_state[ST_VM_DISPLAY] = ST_NIL;
    if (st_om_vm_state[ST_VM_INPUT_SEMAPHORE] != ST_NIL
     && !OM_is_present(st_om_vm_state[ST_VM_INPUT_SEMAPHORE]))
        st_om_vm_state[ST_VM_INPUT_SEMAPHORE] = ST_NIL;
    if (st_om_vm_state[ST_VM_DISPLAY] != ST_NIL
     && GFX_display_form() == ST_NIL)
        GFX_set_display(st_om_vm_state[ST_VM_DISPLAY]);
    if (st_om_vm_state[ST_VM_INPUT_SEMAPHORE] != ST_NIL
     && SCHED_input_semaphore() == ST_NIL)
        SCHED_set_input_semaphore(st_om_vm_state[ST_VM_INPUT_SEMAPHORE]);

    /*  ProcessorScheduler: activeProcess is its second instance variable.  */
    process = OM_fetch_pointer(ST_SCHEDULER_ACTIVE_PROCESS, scheduler);
    if (!OM_is_present(process)) {
        if (errbuf)
            snprintf(errbuf, errlen, "no active process in the scheduler");
        return -1;
    }
    /*  Process: suspendedContext is its first instance variable.  */
    context = OM_fetch_pointer(1, process);
    if (!OM_is_present(context)) {
        if (errbuf)
            snprintf(errbuf, errlen, "active process has no suspended context");
        return -1;
    }
    /*
     *  Refuse a context that does not point at a bytecode.
     *
     *  A method's bytes begin with its header and literal frame, so a
     *  resumable instruction pointer is at least (literals + 1) words in.
     *  An image whose active process was saved without its registers being
     *  written back points somewhere inside that frame instead, and the
     *  interpreter then executes literals: Blake's snapshot resumed at
     *  IP 2 of a method whose bytecodes start at byte 40, reached the low
     *  byte of literal 0 -- 0xF6, "send literal 6 with two arguments", in a
     *  method with four literals -- and died in lookup_method on a selector
     *  read from past the end of the frame.
     *
     *  The writer no longer produces such an image.  This is here because a
     *  segfault is the worst possible way to be told, and every image
     *  written before the fix is still on somebody's disk.
     */
    {
        st_oop      ip_field = OM_fetch_pointer(ST_CTX_IP, context);
        st_oop      method   = OM_fetch_pointer(ST_CTX_METHOD, context);
        uint32_t    first;

        if (!OM_is_int(ip_field) || !OM_is_present(method)) {
            if (errbuf)
                snprintf(errbuf, errlen,
                         "the saved process resumes at no bytecode: its "
                         "context has no instruction pointer or no method");
            return -1;
        }
        first = method_initial_ip(method);
        if (OM_int_value(ip_field) <= (st_int) first) {
            if (errbuf)
                snprintf(errbuf, errlen,
                         "the saved process resumes inside its method's "
                         "literal frame, at %ld where the bytecodes start "
                         "at %u -- the image was written by a snapshot that "
                         "did not store the interpreter's registers",
                         (long) OM_int_value(ip_field), first);
            return -1;
        }
    }
    ST_interp_install_roots(extra_roots);
    ST_interp_register();
    st_vm.active_context = ST_NIL;
    set_active_context(context);
    st_vm.running = 1;
    st_vm.cycle   = 0;
    return 0;
}

/*  ----------  The dispatch loop  ----------  */

uint64_t
ST_interp_run(uint64_t limit)
{
    uint64_t    executed = 0;

    while (st_vm.running && (limit == 0 || executed < limit)) {
        uint8_t     code;
        uint32_t    ip_at_start;

        /*
         *  Once per bytecode, at a point where the registers are consistent:
         *  deliver queued interrupt signals and switch processes if one is
         *  pending.  Phase 7 puts the safepoint poll here too.
         */
        /*
         *  The safepoint poll.  A relaxed load in the common case; it parks
         *  only when a collection is asking, and at that moment this
         *  thread's registers are consistent and its roots are known.
         */
        WORKER_poll();
#ifdef ST_OM_MT
        /*
         *  The other half of the poll: tell the object memory this thread
         *  has reached a bytecode boundary, so that what it retired a
         *  couple of epochs ago can be reclaimed without stopping anyone.
         */
        if ((st_vm.cycle & 1023u) == 0)
            OM_epoch_step();
#endif
        SCHED_check_process_switch();
        if (!st_vm.running)
            break;
        /*
         *  Nothing is fetched from past the end of the method (Bugs3
         *  B11).  One comparison against a register loaded with the
         *  method; it is also where a fault that fetch_context_registers
         *  or an operand fetch could only write down is delivered, since
         *  both leave the pointer here.  A method that simply runs off its
         *  end without a return -- which a compiler never writes and a
         *  rewritten one may -- arrives here too.
         */
        if (st_vm.instruction_pointer >= st_vm.method_end) {
            corrupt_method(st_vm.corrupt_reason
                           ? st_vm.corrupt_reason
                           : "an instruction pointer past the end of the "
                             "method");
            continue;
        }
        ip_at_start = st_vm.instruction_pointer;
        code = next_byte();
        ++st_vm.cycle;
        ++executed;
        ST_trace_bytecode(code, st_vm.method, ip_at_start);

        switch (code) {
        /*  0-15: push receiver instance variable  */
        case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7:
        case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15:
            if (receiver_variable_ok(code))
                ST_push(OM_fetch_pointer(code, st_vm.receiver));
            break;

        /*  16-31: push temporary  */
        case 16: case 17: case 18: case 19: case 20: case 21: case 22:
        case 23: case 24: case 25: case 26: case 27: case 28: case 29:
        case 30: case 31:
            if (temporary_ok(code - 16))
                ST_push(OM_fetch_pointer(ST_CTX_TEMP_FRAME_START + (code - 16),
                                         st_vm.home_context));
            break;

        /*  32-63: push literal constant  */
        case 32: case 33: case 34: case 35: case 36: case 37: case 38:
        case 39: case 40: case 41: case 42: case 43: case 44: case 45:
        case 46: case 47: case 48: case 49: case 50: case 51: case 52:
        case 53: case 54: case 55: case 56: case 57: case 58: case 59:
        case 60: case 61: case 62: case 63: {
            st_oop  lit = constant_literal_at(code - 32);

            if (lit != ST_OOP_INVALID)
                ST_push(lit);
            break;
        }

        /*  64-95: push the value of a literal variable (an Association)  */
        case 64: case 65: case 66: case 67: case 68: case 69: case 70:
        case 71: case 72: case 73: case 74: case 75: case 76: case 77:
        case 78: case 79: case 80: case 81: case 82: case 83: case 84:
        case 85: case 86: case 87: case 88: case 89: case 90: case 91:
        case 92: case 93: case 94: case 95: {
            st_oop  lit = literal_at(code - 64);

            if (lit != ST_OOP_INVALID && literal_variable_ok(lit))
                ST_push(OM_fetch_pointer(ST_ASSOCIATION_VALUE, lit));
            break;
        }

        /*  96-103: pop and store receiver instance variable  */
        case 96: case 97: case 98: case 99:
        case 100: case 101: case 102: case 103: {
            st_oop  value = ST_pop();

            if (receiver_variable_ok(code - 96)) {
                OM_store_pointer(code - 96, st_vm.receiver, value);
                if (code == 96 + ST_CTX_SENDER && receiver_is_context())
                    ST_chain_edited();      /*  see ST_switch_to_context  */
            }
            break;
        }

        /*  104-111: pop and store temporary  */
        case 104: case 105: case 106: case 107:
        case 108: case 109: case 110: case 111: {
            st_oop  value = ST_pop();

            if (temporary_ok(code - 104))
                OM_store_pointer(ST_CTX_TEMP_FRAME_START + (code - 104),
                                 st_vm.home_context, value);
            break;
        }

        case 112: ST_push(st_vm.receiver); break;
        case 113: ST_push(ST_TRUE);  break;
        case 114: ST_push(ST_FALSE); break;
        case 115: ST_push(ST_NIL);   break;
        case 116: ST_push(OM_int_oop(-1)); break;
        case 117: ST_push(OM_int_oop(0));  break;
        case 118: ST_push(OM_int_oop(1));  break;
        case 119: ST_push(OM_int_oop(2));  break;

        case 120: return_value(st_vm.receiver); break;
        case 121: return_value(ST_TRUE);  break;
        case 122: return_value(ST_FALSE); break;
        case 123: return_value(ST_NIL);   break;
        case 124: return_value(ST_pop()); break;
        case 125: {
            /*  Return from a block: the caller, not the home's sender.  */
            st_oop  value  = ST_pop();
            st_oop  caller = OM_fetch_pointer(ST_CTX_CALLER,
                                              st_vm.active_context);

            do_return(value, caller, 1);
            break;
        }

        case 128: {         /*  extended push  */
            uint8_t     desc  = next_byte();
            uint32_t    kind  = desc >> 6;
            uint32_t    index = desc & 63;

            if (kind == 0) {
                if (receiver_variable_ok(index))
                    ST_push(OM_fetch_pointer(index, st_vm.receiver));
            } else if (kind == 1) {
                if (temporary_ok(index))
                    ST_push(OM_fetch_pointer(ST_CTX_TEMP_FRAME_START + index,
                                             st_vm.home_context));
            } else {
                st_oop  lit = kind == 2 ? constant_literal_at(index)
                                        : literal_at(index);

                if (lit == ST_OOP_INVALID)
                    break;
                if (kind == 2)
                    ST_push(lit);
                else if (literal_variable_ok(lit))
                    ST_push(OM_fetch_pointer(ST_ASSOCIATION_VALUE, lit));
            }
            break;
        }
        case 129:           /*  extended store  */
        case 130: {         /*  extended pop and store  */
            uint8_t     desc  = next_byte();
            uint32_t    kind  = desc >> 6;
            uint32_t    index = desc & 63;
            st_oop      value = (code == 130) ? ST_pop() : ST_stack_top();

            if (kind == 0) {
                if (receiver_variable_ok(index)) {
                    OM_store_pointer(index, st_vm.receiver, value);
                    if (index == ST_CTX_SENDER && receiver_is_context())
                        ST_chain_edited();  /*  see ST_switch_to_context  */
                }
            } else if (kind == 1) {
                if (temporary_ok(index))
                    OM_store_pointer(ST_CTX_TEMP_FRAME_START + index,
                                     st_vm.home_context, value);
            } else if (kind == 3) {
                st_oop  lit = literal_at(index);

                if (lit != ST_OOP_INVALID && literal_variable_ok(lit))
                    OM_store_pointer(ST_ASSOCIATION_VALUE, lit, value);
            }
            break;
        }

        case 131: {         /*  single extended send  */
            uint8_t     desc = next_byte();
            st_oop      sel  = selector_literal_at(desc & 31);

            if (sel != ST_OOP_INVALID)
                ST_send_selector(sel, (uint32_t) (desc >> 5));
            break;
        }
        case 132: {         /*  double extended send  */
            uint8_t     argc = next_byte();
            uint8_t     lit  = next_byte();
            st_oop      sel  = selector_literal_at(lit);

            if (sel != ST_OOP_INVALID)
                ST_send_selector(sel, argc);
            break;
        }
        /*
         *  The super sends read the method's LAST literal for the class
         *  the method was compiled in.  A method with no literals has no
         *  last one, and the index wraps; literal_at refuses it.
         */
        case 133: {         /*  single extended send to super  */
            uint8_t     desc = next_byte();
            st_oop      sel  = selector_literal_at(desc & 31);
            st_oop      cls;
            st_oop      bound;

            if (sel == ST_OOP_INVALID)
                break;
            cls = literal_at(st_vm.literal_limit - 1);
            if (cls == ST_OOP_INVALID || !literal_variable_ok(cls))
                break;
            bound = OM_fetch_pointer(ST_ASSOCIATION_VALUE, cls);
            if (!super_class_ok(bound))
                break;
            send_super(sel, (uint32_t) (desc >> 5), bound);
            break;
        }
        case 134: {         /*  double extended send to super  */
            uint8_t     argc = next_byte();
            uint8_t     lit  = next_byte();
            st_oop      sel  = selector_literal_at(lit);
            st_oop      cls;
            st_oop      bound;

            if (sel == ST_OOP_INVALID)
                break;
            cls = literal_at(st_vm.literal_limit - 1);
            if (cls == ST_OOP_INVALID || !literal_variable_ok(cls))
                break;
            bound = OM_fetch_pointer(ST_ASSOCIATION_VALUE, cls);
            if (!super_class_ok(bound))
                break;
            send_super(sel, argc, bound);
            break;
        }

        case 135: ST_pop_n(1); break;
        case 136: ST_push(ST_stack_top()); break;
        case 137: ST_push(st_vm.active_context); break;

        /*
         *  ----------  138, 140-143: the closure set  ----------
         *
         *  Squeak's V3PlusClosures assignment, which occupies exactly the
         *  codes the Blue Book leaves unassigned.  None of these is emitted
         *  when compiling in the Blue Book dialect, and none is reachable at
         *  all in a build with no BlockClosure, so the 1983 image never
         *  meets one.
         */

        /*
         *  138: push a new Array.  The top bit of the operand says the
         *  elements come off the stack, deepest first, which is how a
         *  dynamic array { a. b } is built; without it the array arrives
         *  full of nil, which is how a shared temporary vector starts.
         */
        case 138: {
            uint8_t     descriptor = next_byte();
            uint32_t    size = descriptor & 127;
            st_oop      array = OM_instantiate_pointers(ST_CLASS_ARRAY, size);

            if (!OM_is_object(array)) {
                if (descriptor & 128) {
                    if (!stack_depth_ok(size))
                        break;
                    ST_pop_n(size);
                }
                bytecode_out_of_memory("out of memory building an Array");
                break;
            }
            if (descriptor & 128) {
                uint32_t    i;

                if (!stack_depth_ok(size))
                    break;
                for (i = 0; i < size; ++i)
                    OM_store_pointer(i, array, ST_stack_value(size - 1 - i));
                ST_pop_n(size);
            }
            ST_push(array);
            break;
        }

        /*
         *  140-142: a temporary shared with a block that outlives its
         *  frame.  It lives in an Array held by a frame slot -- the vector
         *  -- so that copying the vector into a closure shares the variable
         *  rather than its value.  The operands are the slot within the
         *  vector and then the frame temporary holding the vector.
         */
        case 140: {
            uint32_t    index = next_byte();
            uint32_t    vector = next_byte();
            st_oop      vec;

            if (temp_vector_ok(vector, index, &vec))
                ST_push(OM_fetch_pointer(index, vec));
            break;
        }
        case 141: {
            uint32_t    index = next_byte();
            uint32_t    vector = next_byte();
            st_oop      vec;

            if (temp_vector_ok(vector, index, &vec))
                OM_store_pointer(index, vec, ST_stack_top());
            break;
        }
        case 142: {
            uint32_t    index = next_byte();
            uint32_t    vector = next_byte();
            st_oop      vec;

            /*
             *  The pop happens whether or not the store does: the value is
             *  this activation's to drop, and leaving it on a stack that is
             *  about to be abandoned would only mean a deeper stack in the
             *  frame nobody will run again.
             */
            st_oop      value = ST_pop();

            if (temp_vector_ok(vector, index, &vec))
                OM_store_pointer(index, vec, value);
            break;
        }

        /*
         *  143: make a closure and skip its body.
         *
         *  The body is inline in the enclosing method, so the closure needs
         *  only where it starts; the jump past it is part of this bytecode
         *  rather than a separate one, which is where it differs from the
         *  Blue Book's blockCopy: followed by a jump.
         */
        case 143: {
            uint8_t     counts = next_byte();
            uint32_t    high = next_byte();
            uint32_t    low = next_byte();
            uint32_t    block_size = high * 256 + low;
            uint32_t    argc = counts & 15;
            uint32_t    copied = (uint32_t) counts >> 4;
            st_oop      closure_class =
                            st_om_vm_state[ST_VM_CLASS_BLOCK_CLOSURE];
            st_oop      closure;
            uint32_t    i;

            if (!OM_is_present(closure_class)) {
                fprintf(stderr, "st2026: a closure was built with no "
                                "BlockClosure loaded\n");
                st_vm.running = 0;
                break;
            }
            /*
             *  Before the allocation, because the values it copies have to
             *  be there: `copied' is four bits of one rewritten byte and
             *  the copy loop reads that many slots below the top.
             */
            if (!stack_depth_ok(copied))
                break;
            closure = OM_instantiate_pointers(closure_class,
                                              ST_CLOSURE_FIRST_COPIED + copied);
            if (!OM_is_object(closure)) {
                /*  Past the body first: the answer of #outOfMemory comes
                 *  back to the bytecode after it, as the closure would. */
                ST_pop_n(copied);
                st_vm.instruction_pointer += block_size;
                bytecode_out_of_memory("out of memory building a closure");
                break;
            }
            OM_store_pointer(ST_CLOSURE_OUTER_CONTEXT, closure,
                             st_vm.active_context);
            /*  One-relative, like every instruction pointer in a context.  */
            OM_store_pointer(ST_CLOSURE_STARTPC, closure,
                             OM_int_oop((st_int) st_vm.instruction_pointer + 1));
            OM_store_pointer(ST_CLOSURE_NUM_ARGS, closure,
                             OM_int_oop((st_int) argc));
            for (i = 0; i < copied; ++i)
                OM_store_pointer(ST_CLOSURE_FIRST_COPIED + i, closure,
                                 ST_stack_value(copied - 1 - i));
            ST_pop_n(copied);
            ST_push(closure);
            st_vm.instruction_pointer += block_size;
            break;
        }

        /*  144-151: unconditional short jump  */
        case 144: case 145: case 146: case 147:
        case 148: case 149: case 150: case 151:
            st_vm.instruction_pointer += (uint32_t) (code - 143);
            break;

        /*  152-159: pop and jump on false, short  */
        case 152: case 153: case 154: case 155:
        case 156: case 157: case 158: case 159: {
            st_oop  value = ST_pop();

            if (value == ST_FALSE)
                st_vm.instruction_pointer += (uint32_t) (code - 151);
            else if (value != ST_TRUE)
                send_must_be_boolean(value, ip_at_start);
            break;
        }

        /*  160-167: unconditional long jump  */
        case 160: case 161: case 162: case 163:
        case 164: case 165: case 166: case 167: {
            int32_t offset = ((int32_t) (code - 164) * 256) + next_byte();

            st_vm.instruction_pointer =
                (uint32_t) ((int32_t) st_vm.instruction_pointer + offset);
            break;
        }

        /*  168-171: pop and jump on true, long  */
        case 168: case 169: case 170: case 171: {
            int32_t offset = ((int32_t) (code - 168) * 256) + next_byte();
            st_oop  value  = ST_pop();

            if (value == ST_TRUE)
                st_vm.instruction_pointer =
                    (uint32_t) ((int32_t) st_vm.instruction_pointer + offset);
            else if (value != ST_FALSE)
                send_must_be_boolean(value, ip_at_start);
            break;
        }

        /*  172-175: pop and jump on false, long  */
        case 172: case 173: case 174: case 175: {
            int32_t offset = ((int32_t) (code - 172) * 256) + next_byte();
            st_oop  value  = ST_pop();

            if (value == ST_FALSE)
                st_vm.instruction_pointer =
                    (uint32_t) ((int32_t) st_vm.instruction_pointer + offset);
            else if (value != ST_TRUE)
                send_must_be_boolean(value, ip_at_start);
            break;
        }

        /*  176-207: arithmetic and special selector sends  */
        case 176: case 177: case 178: case 179: case 180: case 181:
        case 182: case 183: case 184: case 185: case 186: case 187:
        case 188: case 189: case 190: case 191:
        case 192: case 193: case 194: case 195: case 196: case 197:
        case 198: case 199: case 200: case 201: case 202: case 203:
        case 204: case 205: case 206: case 207:
            send_special_selector(code);
            break;

        default:
            if (code >= 208) {
                uint32_t    argc = (uint32_t) (code - 208) / 16;
                uint32_t    lit  = (uint32_t) (code - 208) % 16;
                st_oop      sel  = selector_literal_at(lit);

                if (sel != ST_OOP_INVALID)
                    ST_send_selector(sel, argc);
            }  else  {
                /*
                 *  One of the codes the Blue Book leaves unassigned and the
                 *  closure set does not claim.  No compiler emits one, so
                 *  meeting one means the method's bytes were rewritten --
                 *  the Bugs3 B11 situation exactly, and it gets B11's
                 *  answer: abandon the activation, name the method on
                 *  stderr, raise #corruptMethod where `on: Error do:' can
                 *  see it.  It used to stop the interpreter outright, which
                 *  meant one bad byte in one method took the whole image
                 *  and every other worker's process with it; the
                 *  random-bytecode fuzz for PRIM-3 hit it on round 510268
                 *  of the cycle count and the run ended there.
                 */
                char    reason[64];

                snprintf(reason, sizeof reason,
                         "unused bytecode %u", (unsigned) code);
                corrupt_method(reason);
            }
            break;
        }
    }
    /*
     *  Two ways out of the loop, and a pending nomination means something
     *  different on each.
     *
     *  The run has ENDED -- its process returned off the bottom, or a stop
     *  was asked for: the nominee this worker was about to run now never
     *  will be, and goes back on its ready list for whoever is still
     *  running.  See SCHED_check_process_switch.
     *
     *  The run has only reached its LIMIT -- which is every slice of the
     *  desktop, where do_run calls this 20,000 bytecodes at a time between
     *  pumps of the window: the switch the slice's last bytecode asked for
     *  is completed here, as the check at the top of the loop would have
     *  completed it before the next bytecode.  Handing the nominee back
     *  instead, as this used to do on both paths, left the process that
     *  bytecode had parked -- on a ready list after `Processor yield', on a
     *  Semaphore after `wait' -- with its registers still loaded and no
     *  nomination to replace them, so the next slice went on running it
     *  while it was queued.  Its next yield queued it a second time, the
     *  other process later resumed its stale suspendedContext and ran its
     *  frames twice, and a process parked by `wait' ran on past the wait
     *  unsignalled: any background process beside the UI process corrupted
     *  both within seconds (Bugs08 GUI-2).  -serve and -eval run without a
     *  limit, which is why only the desktop saw it.
     *
     *  Completed rather than left pending for the next call, because not
     *  every caller makes one: -eval, the bootstrap's initializers and the
     *  trace mode stop at their budget and go on to other work, and a
     *  nomination left over would be switched to by whatever context the
     *  next run of the interpreter was given.  Completed, the state on the
     *  way out is the one every other limit leaves -- the active process's
     *  registers loaded and the process on no list -- whoever the caller.
     *  The check can still end the run (a stop asked for meanwhile), and
     *  then it is the first case after all.
     */
    if (st_vm.running && st_vm.new_process_waiting)
        SCHED_check_process_switch();
    if (!st_vm.running)
        SCHED_release_nomination();
    return executed;
}


