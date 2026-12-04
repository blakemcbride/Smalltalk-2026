/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Primitive methods.  See prim.h for the success and failure contract.
 */

#include "interp.h"
#include "prim.h"
#include "gfx.h"
#include "st_sched.h"
#include "worker.h"
#include "st_port.h"
#include "st_atomic.h"
#include "st_odbc.h"
#include "st_socket.h"
#include "st_crypto.h"
#include "image_compile.h"
#include "migrate.h"
#include "bootstrap.h"
#include "finalize.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <math.h>
#include <float.h>
/*  time.h for primitive 219: localtime_r and the host's zone database.  */
#include <time.h>

/*
 *  <dirent.h> and <unistd.h> are POSIX and Windows has neither.  Everything
 *  this file wants from them is behind the shim further down -- see
 *  "The file system, on two systems" -- and these are the headers each side
 *  needs to build it.
 */
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <dirent.h>
#include <unistd.h>
#include <sys/file.h>
#endif

/*  ----------  Argument helpers  ----------  */

static int
integer_arg(uint32_t from_top, st_int *out)
{
    st_oop  p = ST_stack_value(from_top);

    if (!OM_is_int(p))
        return 0;
    *out = OM_int_value(p);
    return 1;
}

/*
 *  A one-relative field index, checked against `length' and answered
 *  zero-relative, for the primitives that name a field by number.
 *
 *  Compared as the whole 62-bit SmallInteger and only then narrowed.  These
 *  used to test `index < 1' on the st_int and the upper bound on
 *  `(uint32_t) index', so any index whose low 32 bits were in range passed
 *  and named that field instead: `(3@4) instVarAt: 4294967297' answered 3,
 *  `instVarAt: 4294967298 put: 99' wrote y, and an index that is a multiple
 *  of 2^32 narrowed to 0, passed `0 > length' as in range, and was used as
 *  field 0 - 1 -- a read or write 32 GB past the body, and a segmentation
 *  fault (Bugs08 INTERP-1).  Bugs01 B4 repaired the same truncation in
 *  positive_16bit_value for at:, at:put: and new:; the primitives that
 *  converted their index by hand kept it, and they all come here now.
 */
static int
field_index_arg(uint32_t from_top, uint32_t length, uint32_t *field)
{
    st_int  index;

    if (!integer_arg(from_top, &index))
        return 0;
    if (index < 1 || (uint64_t) index > (uint64_t) length)
        return 0;
    *field = (uint32_t) (index - 1);
    return 1;
}

/*
 *  A SmallInteger that fits in a C int, for the primitives that hand one to
 *  the host -- an event mask, a socket option, an address index, an ODBC
 *  column, an errno.  `(int)' alone made 2^32 + 1 into 1 and chose a
 *  different option or column instead of failing (Bugs08 INTERP-1).
 *  Widened before the comparison so that the Blue Book memory, whose
 *  st_int is already 32 bits, compares without a warning.
 */
static int
int_value_ok(st_oop p, int *out)
{
    int64_t v;

    if (!OM_is_int(p))
        return 0;
    v = (int64_t) OM_int_value(p);
    if (v < INT32_MIN || v > INT32_MAX)
        return 0;
    *out = (int) v;
    return 1;
}

/*  The same, clamped into an int instead of refused: a coordinate.  */
static int
clamped_int_value(st_oop p)
{
    int64_t v = (int64_t) OM_int_value(p);

    return v < INT32_MIN ? INT32_MIN : v > INT32_MAX ? INT32_MAX : (int) v;
}

/*
 *  Sizes and indices routinely exceed the 15-bit SmallInteger range -- a
 *  640x480 bitmap is 19200 words -- so the Blue Book carries values up to
 *  65535 as either a SmallInteger or a two-byte LargePositiveInteger.  Every
 *  primitive that takes a length or an index has to accept both.
 *
 *  Digits are stored least significant first.
 */
static int
positive_16bit_value(st_oop p, uint32_t *out)
{
    if (OM_is_int(p)) {
        st_int  v = OM_int_value(p);

        /*
         *  The upper test is not decoration.  A 64-bit SmallInteger carries
         *  values this uint32_t cannot, and truncating them here does not
         *  fail safely -- it produces a DIFFERENT, in-range index that the
         *  bounds check downstream then approves.  `#(11 22 33) at: 4294967297'
         *  answered 11 rather than raising, and `Array new: 4294967296'
         *  answered an empty Array.  Nothing read out of bounds, so no
         *  sanitizer had anything to say; it was simply the wrong answer.
         */
        if (v < 0)
            return 0;
        /*
         *  Widened rather than cast, and that is not fussiness.  st_int is
         *  int64_t in this memory and INT32_T in the Blue Book one, where
         *  `(st_int) UINT32_MAX' is -1 -- so `v > (st_int) UINT32_MAX' was
         *  true for every non-negative value and every `new:' in the OM=bb
         *  build failed its primitive.  The 1983 traces said so at cycle
         *  125, four hundred and thirty-two lines out.
         */
        if ((uint64_t) v > (uint64_t) UINT32_MAX)
            return 0;
        *out = (uint32_t) v;
        return 1;
    }
    if (!OM_is_object(p))
        return 0;
    if (OM_fetch_class(p) != ST_CLASS_LARGE_POSITIVE_INTEGER)
        return 0;
    if (OM_fetch_byte_length(p) != 2)
        return 0;
    *out = (uint32_t) OM_fetch_byte(0, p)
         | ((uint32_t) OM_fetch_byte(1, p) << 8);
    return 1;
}

static st_oop
positive_16bit_integer_for(uint32_t value)
{
    st_oop  big;

    if (value <= (uint32_t) ST_INT_MAX)
        return OM_int_oop((st_int) value);
    if (value > 65535)
        return ST_OOP_INVALID;
    big = OM_instantiate_bytes(ST_CLASS_LARGE_POSITIVE_INTEGER, 2);
    if (!OM_is_object(big))
        return ST_OOP_INVALID;
    OM_store_byte(0, big, (uint8_t) (value & 0xFF));
    OM_store_byte(1, big, (uint8_t) (value >> 8));
    return big;
}

/*  Answer a value that may need to become a LargePositiveInteger.  */
static int
answer_positive_16bit(uint32_t value, uint32_t pop)
{
    st_oop  result = positive_16bit_integer_for(value);

    if (result == ST_OOP_INVALID)
        return 0;
    ST_pop_n(pop);
    ST_push(result);
    return 1;
}

/*
 *  Answer any non-negative value, promoting to a LargePositiveInteger when
 *  it will not fit a SmallInteger.  coreLeft reports hundreds of thousands
 *  of words, which is far outside the 15-bit range the Blue Book memory
 *  gives a SmallInteger, so answering one is not optional.
 *
 *  Digits are stored least significant first, as elsewhere.
 */
static int
answer_positive(uint64_t value, uint32_t pop)
{
    st_oop      big;
    unsigned    bytes = 0;
    uint64_t    scan  = value;
    unsigned    i;

    if (value <= (uint64_t) ST_INT_MAX) {
        ST_pop_n(pop);
        ST_push(OM_int_oop((st_int) value));
        return 1;
    }
    while (scan) {
        ++bytes;
        scan >>= 8;
    }
    big = OM_instantiate_bytes(ST_CLASS_LARGE_POSITIVE_INTEGER, bytes);
    if (!OM_is_present(big))
        return 0;
    for (i = 0; i < bytes; ++i)
        OM_store_byte(i, big, (uint8_t) ((value >> (i * 8)) & 0xFF));
    ST_pop_n(pop);
    ST_push(big);
    return 1;
}

/*  Answer a SmallInteger result, failing if the value will not fit.  */
static int
answer_integer(st_int value, uint32_t pop)
{
    if (!OM_int_fits(value))
        return 0;
    ST_pop_n(pop);
    ST_push(OM_int_oop(value));
    return 1;
}

static int
answer_boolean(int value, uint32_t pop)
{
    ST_pop_n(pop);
    ST_push(value ? ST_TRUE : ST_FALSE);
    return 1;
}

/*  ----------  Arithmetic, primitives 1 to 17  ----------  */

/*
 *  Every one of these fails rather than truncating when the result leaves
 *  SmallInteger range.  That failure is what sends control into the
 *  Smalltalk body, which promotes to LargePositiveInteger -- so an
 *  "overflow" here is ordinary arithmetic, not an error.
 *
 *  answer_integer is what enforces that, and for + and - it is enough,
 *  because the SUM of two SmallIntegers always fits st_int and can be
 *  tested exactly:
 *
 *      bb   st_int is int32_t and the range is +/-16384, so two of them
 *           cannot come within three orders of magnitude of overflowing.
 *      mt   st_int is int64_t and the range is +/-2^62, so the widest
 *           possible sum is 2*(2^62-1) = 2^63-2 and the widest difference
 *           is 2^63-1 -- INT64_MAX exactly, and the low end lands on
 *           INT64_MIN exactly.  Both are representable, so a + b is the
 *           true value and answer_integer sees it.
 *
 *  MULTIPLICATION is different and this is where the bug was.  21 factorial
 *  is 20 factorial times 21, whose true value needs 66 bits; a * b wrapped,
 *  the wrapped value was -4249290049419214848, that is comfortably inside
 *  +/-2^62, so answer_integer was handed something that fit and the
 *  primitive SUCCEEDED with an answer off by 2^64.  The Smalltalk body that
 *  would have promoted it never ran.
 *
 *  It is the shape this system keeps producing: the VM being more forgiving
 *  than the image expects.  A primitive that quietly succeeds where it was
 *  required to fail is invisible, because failing is the normal path and
 *  nothing reports not taking it.  So the overflow has to be detected
 *  BEFORE the product is formed, which is what multiply_fits does.
 */

/*
 *  a * b, answered through *out, or 0 if it leaves SmallInteger range.
 *
 *  Checked by division rather than by computing and looking, because
 *  computing is the thing that must not happen: signed overflow is
 *  undefined behaviour, so a wrapped product is not merely a wrong number
 *  the compiler is entitled to assume cannot occur.  Division truncates
 *  toward zero in C99, which is what makes each comparison exact.
 *
 *  There is no ST_INT_MIN / -1 trap here: ST_INT_MIN is -2^62, not
 *  INT64_MIN, so its negation is representable.
 */
static int
multiply_fits(st_int a, st_int b, st_int *out)
{
    if (a == 0 || b == 0) {
        *out = 0;
        return 1;
    }
    if (a > 0) {
        if (b > 0) {
            if (a > ST_INT_MAX / b)
                return 0;
        } else if (b < ST_INT_MIN / a) {
            return 0;
        }
    } else {
        if (b > 0) {
            if (a < ST_INT_MIN / b)
                return 0;
        } else if (a < ST_INT_MAX / b) {
            return 0;
        }
    }
    *out = a * b;
    return 1;
}

static int
arithmetic_primitive(unsigned index)
{
    st_int  a;
    st_int  b;

    if (!integer_arg(1, &a) || !integer_arg(0, &b))
        return 0;

    switch (index) {
    case 1:  return answer_integer(a + b, 2);
    case 2:  return answer_integer(a - b, 2);
    case 3:  return answer_boolean(a <  b, 2);
    case 4:  return answer_boolean(a >  b, 2);
    case 5:  return answer_boolean(a <= b, 2);
    case 6:  return answer_boolean(a >= b, 2);
    case 7:  return answer_boolean(a == b, 2);
    case 8:  return answer_boolean(a != b, 2);
    case 9: {                       /*  *  */
        st_int  product;

        if (!multiply_fits(a, b, &product))
            return 0;               /*  the Smalltalk body promotes it  */
        return answer_integer(product, 2);
    }
    case 10:
        if (b == 0 || a % b != 0)
            return 0;               /*  inexact division is not a SmallInteger */
        return answer_integer(a / b, 2);
    case 11: {                      /*  \\  floored modulo  */
        st_int  r;

        if (b == 0)
            return 0;
        r = a % b;
        if (r != 0 && ((r < 0) != (b < 0)))
            r += b;
        return answer_integer(r, 2);
    }
    case 12: {                      /*  //  floored division  */
        st_int  q;

        if (b == 0)
            return 0;
        q = a / b;
        if ((a % b) != 0 && ((a < 0) != (b < 0)))
            --q;
        return answer_integer(q, 2);
    }
    case 13:                        /*  quo:  truncated division  */
        if (b == 0)
            return 0;
        return answer_integer(a / b, 2);
    case 14: return answer_integer(a & b, 2);
    case 15: return answer_integer(a | b, 2);
    case 16: return answer_integer(a ^ b, 2);
    case 17: {                      /*  bitShift:  */
        /*
         *  How far a shift can go before it stops being defined at all.
         *  Two below the width leaves room for the sign bit and for the
         *  one bit a shift by exactly that amount would need.
         */
        enum { SHIFT_LIMIT = (int) (sizeof(st_int) * 8) - 2 };

        if (b >= 0) {
            st_int  shifted;

            if (b >= SHIFT_LIMIT)
                return 0;
            /*
             *  A left shift by multiplication, deliberately.
             *
             *  "a << b" is undefined for negative a, and undefined again if
             *  the result overflows -- so the old "shift, then check that
             *  shifting back agrees" could not detect what it was testing
             *  for: the compiler is entitled to assume the overflow never
             *  happened and fold the check away.  Multiplying by 2^b is the
             *  same value with none of that, and it reuses the one place
             *  overflow is decided.
             *
             *  The old bound of 31 was inherited from the 16-bit memory and
             *  refused shifts this memory can represent perfectly well:
             *  1 bitShift: 40 fell back to the Smalltalk body for no reason.
             */
            if (!multiply_fits(a, (st_int) 1 << b, &shifted))
                return 0;
            return answer_integer(shifted, 2);
        }
        /*  A right shift is arithmetic: it cannot leave the range.  */
        if (-b >= SHIFT_LIMIT)
            return answer_integer(a < 0 ? -1 : 0, 2);
        return answer_integer(a >> (-b), 2);
    }
    default:
        return 0;
    }
}

/*  ----------  Primitive 18: Number @  ----------  */

static int
primitive_make_point(void)
{
    st_oop  x = ST_stack_value(1);
    st_oop  y = ST_stack_value(0);
    st_oop  point;

    if (!OM_is_int(x) || !OM_is_int(y))
        return 0;
    point = OM_instantiate_pointers(ST_CLASS_POINT, 2);
    if (!OM_is_object(point))
        return 0;
    OM_store_pointer(ST_POINT_X, point, x);
    OM_store_pointer(ST_POINT_Y, point, y);
    ST_pop_n(2);
    ST_push(point);
    return 1;
}

/*  ----------  Object shape  ----------
 *
 *  A class's format word says how its instances are laid out.  The layout
 *  below was derived from the image itself rather than from the book, by
 *  reading the format of classes whose shape is known:
 *
 *      Point        16rC005   pointers, not indexable, 2 fixed fields
 *      Semaphore    16rC007   pointers, not indexable, 3 fixed fields
 *      MethodContext 16rE00D  pointers, indexable,     6 fixed fields
 *      Array        16rE001   pointers, indexable,     0 fixed fields
 *      Float        16r6001   words,    indexable,     0 fixed fields
 *      DisplayBitmap 16r6001  words,    indexable,     0 fixed fields
 *      String       16r2001   bytes,    indexable,     0 fixed fields
 *
 *  giving, on the raw SmallInteger pointer:
 *
 *      bit 15  instances hold pointers
 *      bit 14  instances hold words or pointers rather than bytes
 *      bit 13  instances are indexable
 *      bits 1..11  count of named instance variables
 *
 *  The shifts apply to the object POINTER, not to its integer value; the
 *  pointer carries the value shifted left one with a tag in the low bit, and
 *  that shift is already accounted for here.
 */

typedef struct {
    int         pointers;
    int         words;          /*  word-indexable, as opposed to bytes  */
    int         indexable;
    int         weak;
    int         ephemeron;
    uint32_t    fixed;
} om_shape;

/*
 *  Whether `cls' can be read as a class at all: a pointer object holding
 *  at least the three fields every Behavior begins with -- superclass,
 *  method dictionary, format.
 *
 *  Bugs07 INTERP-5.  shape_of_class read field 2 of whatever it was
 *  given.  Its callers pass an object's class, which is a class, except
 *  that the instantiation primitives pass their RECEIVER, and any method
 *  can be run on any receiver (withArgs:executeMethod:, or a method that
 *  declares <primitive: 70> itself): `Object new' has no field 2 and a
 *  three-byte String has three bytes, so the format came from the memory
 *  after the object.  The same test super_class_ok makes in interp.c.
 */
static int
class_fields_ok(st_oop cls)
{
    return OM_is_object(cls) && OM_pointer_bit(cls)
        && OM_fetch_word_length(cls) > ST_CLASS_FORMAT;
}

static om_shape
shape_of_class(st_oop cls)
{
    om_shape    shape;
    st_oop      format;

    memset(&shape, 0, sizeof shape);
    if (!class_fields_ok(cls))
        return shape;
    format = OM_fetch_pointer(ST_CLASS_FORMAT, cls);
    if (!OM_is_int(format))
        return shape;
    shape.pointers  = (format >> 15) & 1;
    shape.words     = !shape.pointers && ((format >> 14) & 1);
    shape.indexable = (format >> 13) & 1;
    /*  Bit 12: the collector does not follow this class's indexed fields. */
    shape.weak      = (format >> 12) & 1;
    /*
     *  Bit 16: an ephemeron.  Above the Blue Book's fields rather than
     *  beside them, because 1983 uses bits 13, 14 and 15 and leaves only
     *  bit 12 between them and the instance size -- and weak has that one.
     *
     *  Only in a NON-NEGATIVE format word.  "Nothing in a 1983 image sets
     *  bit 16" was the requirement and it was not met: 1983's
     *  Behavior>>format:variable:words:pointers: writes the pointers flag
     *  as -16384, the sign bit of a 15-bit SmallInteger, and on this
     *  63-bit one the sign extends through every bit above -- so every
     *  class defined at run time, in the Browser or by TonelReader, had a
     *  format that read here as an ephemeron, and every instance of one
     *  was allocated with OM_instantiate_ephemeron and set aside by the
     *  collector for the fixed-point pass, its first field a key.  Found
     *  when Behavior>>isEphemeron read the same bit and answered true for
     *  a test's sample class (Bugs3 B61, beside the weak bit).  The
     *  bootstrap's make_format writes +16384 and never a negative word,
     *  and nothing of 1983's makes an ephemeron, so the sign decides:
     *  a negative word is the Blue Book's and is never an ephemeron.
     *  Behavior>>beEphemeron normalises a negative word before it sets
     *  the bit, for the same reason.
     */
    shape.ephemeron = OM_int_value(format) >= 0 && ((format >> 16) & 1);
    shape.fixed     = (uint32_t) ((format >> 1) & 0x7FF);
    return shape;
}

/*
 *  The shape an indexing primitive uses for `object': its class's format
 *  for the named-field count, and the object's OWN header for whether its
 *  body holds pointers, 16-bit words or bytes.
 *
 *  Bugs07 INTERP-2.  60 to 64 and 223 took the storage kind from the class
 *  alone, and nothing keeps a class's format in step with instances that
 *  already exist: `ByteArray instVarAt: 3 put: (Array instVarAt: 3)', or a
 *  become: between two classes, which leaves every instance of one naming
 *  the other's format.  A 3-byte instance was then indexed as three
 *  POINTERS, and `at: 3 put:' wrote eight bytes at offset 16 of a 3-byte
 *  body; a byte object under a word class was read and written to twice
 *  its length.  The header is what the memory allocated, so it is what
 *  the stride must come from; the class's format still says how many of
 *  a pointer object's fields are named rather than indexed, and a wrong
 *  count there can only move the boundary inside the body, never past it
 *  (indexable_length subtracts it from the body's own length).
 *
 *  The Blue Book header has a pointer bit but no word bit: a word object
 *  of n words and a byte object of 2n bytes are the same chunk, so there
 *  words-or-bytes still comes from the class, and either reading stays
 *  inside the chunk.
 */
static om_shape
shape_of_object(st_oop object)
{
    om_shape    shape = shape_of_class(OM_fetch_class(object));

    shape.pointers = OM_pointer_bit(object) != 0;
#if defined(ST_OM_MT)
    shape.words    = !shape.pointers && OM_words_bit(object);
#else
    shape.words    = !shape.pointers && shape.words;
#endif
    if (!shape.pointers)
        shape.fixed = 0;        /*  named fields are pointers, always  */
    return shape;
}

/*  ----------  Indexed access, primitives 60 to 62  ----------  */

/*
 *  The indexable fields start after the named instance variables, so an
 *  index is only valid within what is left.
 */
/*
 *  Unsigned, and compared unsigned.  It answered int and the callers
 *  tested `(int) index > length': an index of 2^31 or more -- which
 *  positive_16bit_value accepts up to 2^32 - 1 -- cast to a negative int,
 *  passed, and `#(1 2 3) at: 2147483648' read eight gigabytes past the
 *  array; and an object of 2^31 elements or more had a negative length,
 *  so even `at: 1' failed (Bugs5 INTERP-1).
 */
static uint32_t
indexable_length(st_oop object, const om_shape *shape)
{
    if (shape->pointers) {
        uint32_t    length = OM_fetch_word_length(object);

        return (length < shape->fixed) ? 0 : length - shape->fixed;
    }
    if (shape->words)
        return OM_fetch_word_length(object);
    return OM_fetch_byte_length(object);
}

static int
primitive_at(void)
{
    st_oop      object = ST_stack_value(1);
    uint32_t    index;
    om_shape    shape;
    uint32_t    length;

    if (!OM_is_object(object)
     || !positive_16bit_value(ST_stack_value(0), &index))
        return 0;
    shape  = shape_of_object(object);
    length = indexable_length(object, &shape);
    if (index < 1 || index > length)
        return 0;
    if (shape.pointers) {
        st_oop  value = OM_fetch_pointer(shape.fixed + index - 1, object);

        ST_pop_n(2);
        ST_push(value);
        return 1;
    }
    if (shape.words)
        return answer_positive_16bit(OM_fetch_word(index - 1, object), 2);
    return answer_integer(OM_fetch_byte(index - 1, object), 2);
}

/*  A Symbol already interned; defined with primitive 72 (Bugs5 INTERP-7).  */
static int  symbol_is_sealed(st_oop p);

static int
primitive_at_put(void)
{
    st_oop      object = ST_stack_value(2);
    st_oop      value  = ST_stack_value(0);
    uint32_t    index;
    om_shape    shape;
    uint32_t    length;

    if (!OM_is_object(object)
     || !positive_16bit_value(ST_stack_value(1), &index))
        return 0;
    shape  = shape_of_object(object);
    length = indexable_length(object, &shape);
    if (index < 1 || index > length)
        return 0;
    if (!shape.pointers && symbol_is_sealed(object))
        return 0;               /*  Bugs5 INTERP-7: see symbol_is_sealed  */
    if (shape.pointers) {
        OM_store_pointer(shape.fixed + index - 1, object, value);
        ST_pop_n(3);
        ST_push(value);
        return 1;
    }
    if (shape.words) {
        uint32_t    v;

        if (!positive_16bit_value(value, &v) || v > 65535)
            return 0;
        OM_store_word(index - 1, object, (uint16_t) v);
    }  else  {
        if (!OM_is_int(value))
            return 0;
        if (OM_int_value(value) < 0 || OM_int_value(value) > 255)
            return 0;
        OM_store_byte(index - 1, object, (uint8_t) OM_int_value(value));
    }
    ST_pop_n(3);
    ST_push(value);
    return 1;
}

/*
 *  63 and 64: String at: and at:put:.
 *
 *  The same access as 60 and 61 but in Characters rather than in the byte
 *  values, which is why the Blue Book gives them numbers of their own.  A
 *  String's elements ARE Characters as far as Smalltalk is concerned; only
 *  the storage is bytes.
 *
 *  Symbol class>>intern: cannot run without 64: it builds a new Symbol with
 *  "super at: j put: (aString at: j)", so an image whose VM lacks it can
 *  intern nothing, and a library that cannot intern cannot print, because
 *  printString goes looking for a Symbol before it gets anywhere.
 */
static int
primitive_string_at(void)
{
    st_oop      object = ST_stack_value(1);
    uint32_t    index;
    om_shape    shape;
    uint32_t    length;

    if (!OM_is_object(object)
     || !positive_16bit_value(ST_stack_value(0), &index))
        return 0;
    shape  = shape_of_object(object);
    length = indexable_length(object, &shape);
    if (shape.pointers || shape.words || index < 1 || index > length)
        return 0;
    {
        uint8_t     byte = OM_fetch_byte(index - 1, object);
        st_oop      ch = OM_fetch_pointer(byte, ST_CHARACTER_TABLE);

        if (!OM_is_object(ch))
            return 0;
        ST_pop_n(2);
        ST_push(ch);
    }
    return 1;
}

static int
primitive_string_at_put(void)
{
    st_oop      object = ST_stack_value(2);
    st_oop      value  = ST_stack_value(0);
    uint32_t    index;
    om_shape    shape;
    uint32_t    length;
    st_oop      code;

    if (!OM_is_object(object)
     || !positive_16bit_value(ST_stack_value(1), &index))
        return 0;
    shape  = shape_of_object(object);
    length = indexable_length(object, &shape);
    if (shape.pointers || shape.words || index < 1 || index > length)
        return 0;
    /*  The argument must be a Character; its value is its only field.  */
    if (!OM_is_object(value) || OM_fetch_class(value) != ST_CLASS_CHARACTER)
        return 0;
    code = OM_fetch_pointer(0, value);
    if (!OM_is_int(code) || OM_int_value(code) < 0 || OM_int_value(code) > 255)
        return 0;
    if (symbol_is_sealed(object))
        return 0;               /*  Bugs5 INTERP-7: see symbol_is_sealed  */
    OM_store_byte(index - 1, object, (uint8_t) OM_int_value(code));
    ST_pop_n(3);
    ST_push(value);
    return 1;
}

static int
primitive_size(void)
{
    st_oop      object = ST_stack_value(0);
    om_shape    shape;

    if (!OM_is_object(object))
        return 0;
    shape = shape_of_object(object);
    return answer_positive_16bit(indexable_length(object, &shape), 1);
}

/*  ----------  Instantiation, primitives 70 and 71  ----------  */

/*
 *  Whether the receiver of an instantiation primitive is a Behavior: a
 *  class, a metaclass, or an instance of Behavior or of anything under it
 *  (`Behavior new new' is a test of its own).
 *
 *  Bugs07 INTERP-5.  70 and 71 asked only that the receiver be an object,
 *  on the premise that only Behavior>>new and new: send them.  Any method
 *  runs on any receiver, though, and with a non-class one they made an
 *  instance whose CLASS was that object -- `Object new' and `'abc' copy'
 *  each became the class of something, laid out by a format word read
 *  out of whatever lay where field 2 would be.
 *
 *  The interpreter knows no Behavior and no Metaclass by number, so they
 *  are found from Array, which it does know: Array's class's class is
 *  Metaclass, and an object is a class exactly when its class's class is
 *  Metaclass, which is the test nearly every instantiation passes, in two
 *  reads.  Metaclass itself answers there too, and a metaclass (whose
 *  class IS Metaclass) in one.  What is left -- an anonymous Behavior or a
 *  ClassDescription made with new, and every non-class -- walks its
 *  class's chain looking for one of the classes Metaclass inherits from
 *  and Array does not: Metaclass, ClassDescription and Behavior, the
 *  classes whose instances are classes.  A memory whose metaclasses are
 *  not built yet (the bootstrap, before it makes them) is given the
 *  structural test alone.
 */
#define BEHAVIOR_CHAIN_MAX  64

static uint32_t
superclass_chain(st_oop cls, st_oop *out, uint32_t max)
{
    uint32_t    n = 0;

    while (n < max && class_fields_ok(cls)) {
        out[n++] = cls;
        cls = OM_fetch_pointer(ST_CLASS_SUPERCLASS, cls);
    }
    return n;
}

static int
is_behavior(st_oop cls)
{
    st_oop      metas[BEHAVIOR_CHAIN_MAX];
    st_oop      plain[BEHAVIOR_CHAIN_MAX];
    st_oop      meta;
    st_oop      kind;
    uint32_t    n_metas;
    uint32_t    n_plain;
    uint32_t    n_behaviors;
    uint32_t    i;
    uint32_t    hops;

    if (!class_fields_ok(cls))
        return 0;
    kind = OM_fetch_class(cls);
    meta = OM_fetch_class(OM_fetch_class(ST_CLASS_ARRAY));
    if (!class_fields_ok(meta))
        return 1;               /*  no metaclasses yet: the bootstrap  */
    if (kind == meta || OM_fetch_class(kind) == meta)
        return 1;               /*  a metaclass, or a class  */
    n_metas = superclass_chain(meta, metas, BEHAVIOR_CHAIN_MAX);
    n_plain = superclass_chain(ST_CLASS_ARRAY, plain, BEHAVIOR_CHAIN_MAX);
    for (n_behaviors = 0; n_behaviors < n_metas; ++n_behaviors) {
        for (i = 0; i < n_plain; ++i)
            if (plain[i] == metas[n_behaviors])
                break;
        if (i < n_plain)
            break;              /*  Object: everything inherits from it  */
    }
    for (hops = 0; hops < 4096 && class_fields_ok(kind); ++hops) {
        for (i = 0; i < n_behaviors; ++i)
            if (metas[i] == kind)
                return 1;
        kind = OM_fetch_pointer(ST_CLASS_SUPERCLASS, kind);
    }
    return 0;
}

static int
primitive_new(void)
{
    st_oop      cls = ST_stack_value(0);
    st_oop      instance;
    om_shape    shape;

    if (!is_behavior(cls))
        return 0;
    shape = shape_of_class(cls);
    if (shape.indexable)
        return 0;               /*  an indexable class needs new:  */
    /*
     *  An ephemeron with no indexed part -- which is every ephemeron worth
     *  having, since what makes one is its first NAMED field.  This read
     *  the format word for the ephemeron bit and then allocated an ordinary
     *  object anyway; new: honoured the bit and new did not.  Pharo's
     *  WeakKeyAssociation has three named fields and nothing indexed, so
     *  every association a WeakKeyDictionary made was a plain object, its
     *  key traced strongly, and the dictionary kept every entry it was ever
     *  given.  The class said `#type : 'ephemeron'', Behavior>>isEphemeron
     *  agreed, and the instances were not (Bugs4 MEM-2).
     */
    instance = shape.ephemeron
                 ? OM_instantiate_ephemeron(cls, shape.fixed)
                 : OM_instantiate_pointers(cls, shape.fixed);
    if (!OM_is_object(instance))
        return 0;
    ST_pop_n(1);
    ST_push(instance);
    return 1;
}

/*
 *  The format word says whether instances hold pointers, words or bytes, so
 *  new: has to consult it rather than guess.
 */
static int
primitive_new_with_arg(void)
{
    st_oop      cls = ST_stack_value(1);
    uint32_t    count;
    st_oop      instance;
    om_shape    shape;

    if (!is_behavior(cls) || !positive_16bit_value(ST_stack_value(0), &count))
        return 0;               /*  Bugs07 INTERP-5: see is_behavior  */
    shape = shape_of_class(cls);
    if (!shape.indexable)
        return 0;
    /*
     *  A variableSubclass: has named instance variables ahead of its indexed
     *  ones, and the sum is what gets allocated.  Both halves are uint32_t,
     *  so a count near the top of the range wraps: a class with three named
     *  variables asked for `new: 4294967294' answered an object of basicSize
     *  0.  Fail the primitive instead and let new: raise.
     */
    if (count > UINT32_MAX - shape.fixed)
        return 0;
    if (shape.pointers && shape.ephemeron)
        instance = OM_instantiate_ephemeron(cls, shape.fixed + count);
    else if (shape.pointers && shape.weak)
        instance = OM_instantiate_weak(cls, shape.fixed + count, shape.fixed);
    else if (shape.pointers)
        instance = OM_instantiate_pointers(cls, shape.fixed + count);
    else if (shape.words)
        instance = OM_instantiate_words(cls, count);
    else
        instance = OM_instantiate_bytes(cls, count);
    if (!OM_is_object(instance))
        return 0;
    ST_pop_n(2);
    ST_push(instance);
    return 1;
}

/*  ----------  Primitive 72: become:  ----------
 *
 *  Two-way identity exchange.  With an object table this is a swap of two
 *  table entries and nothing else in the heap moves or is rewritten -- which
 *  is the argument for keeping the table once threads arrive, where the
 *  alternative is a stop-the-world heap scan.
 *
 *  OM_is_object on both sides is NOT the whole test, and taking it for the
 *  whole test cost an image: nil is OOP 2 and passes it, so
 *  `nil become: Object new' answered normally and every subsequent
 *  `nil printString' said 'an Object'.  The one-way path already refused
 *  exactly this; the memory now asks the same question for a swap, and a
 *  refusal fails the primitive so Object>>become:'s fallback raises.
 */
/*
 *  Is this a Symbol?  The class is not a guaranteed pointer, but a
 *  guaranteed SELECTOR is an instance of it -- in this bootstrap and in
 *  the Xerox image the bb build reads -- so the class of one names it.
 */
static int
is_a_symbol(st_oop p)
{
    return OM_is_object(p)
        && OM_fetch_class(p) == OM_fetch_class(ST_SELECTOR_DOES_NOT_UNDERSTAND);
}

int
ST_is_symbol(st_oop p)
{
    return is_a_symbol(p);
}

/*
 *  May this Symbol's bytes still be written (Bugs5 INTERP-7)?
 *
 *  B21 refused become: and nothing else, so `#zork basicAt: 1 put: $y'
 *  and primReplaceFrom:to:with:startingAt: rewrote the one object the
 *  symbol table holds under `zork' -- it printed `york', `'zork' asSymbol'
 *  then made a second Symbol, and every method dictionary keyed by the
 *  first was keyed by a name nobody could spell.
 *
 *  The writes cannot simply be refused for every Symbol, because interning
 *  makes one with them: 1983's Symbol class>>intern: is `(Symbol new:
 *  aString size) string: aString', and string: is `super at: j put:' --
 *  primitive 64 -- once per character, on an object nobody else has seen
 *  yet.  That method is 1983's, in sources/, in the Blue Book profile and
 *  in the Xerox image the bb build reads, so the VM has to tell the two
 *  apart by looking.  What it can see is that `new:' fills with zero
 *  bytes and string: fills them in order, so a Symbol still being built
 *  has a zero byte -- its last, until the last write -- and a finished one
 *  has none.  A Symbol with no zero byte is sealed.  The one Symbol it
 *  cannot protect is one that was interned with a NUL in its spelling.
 *
 *  The scan runs from the END, because the end is where a Symbol being
 *  built keeps its zero: every write string: makes finds it at the first
 *  byte looked at.  It ran from the start, and while the j-th character
 *  was being written the first zero was the j-th byte, so building a
 *  Symbol of n characters scanned n squared over two bytes: interning a
 *  new 100,000-character name took 1.2 seconds and 200,000 five, where
 *  the String it came from was copied in milliseconds (Bugs08 KERNA-13).
 *  A sealed Symbol is still scanned whole, which is a write that is about
 *  to be refused.
 */
static int
symbol_is_sealed(st_oop p)
{
    uint32_t    n;

    if (!is_a_symbol(p))
        return 0;
    n = OM_fetch_byte_length(p);
    while (n > 0)
        if (OM_fetch_byte(--n, p) == 0)
            return 0;
    return 1;
}

static int is_a_context(st_oop p);

/*
 *  Whether any element of an Array is a context: a bulk become that
 *  moves one may have changed some stack's chain (Bugs09 INTERP-7).
 */
static int
holds_a_context(st_oop array)
{
    uint32_t    i;

    if (!OM_is_object(array) || !OM_pointer_bit(array))
        return 0;
    for (i = 0; i < OM_fetch_word_length(array); ++i)
        if (is_a_context(OM_fetch_pointer(i, array)))
            return 1;
    return 0;
}

static int
primitive_become(void)
{
    st_oop  a = ST_stack_value(1);
    st_oop  b = ST_stack_value(0);
    int     edits;

    /*
     *  Not a Symbol, on either side (Bugs3 B21).  A Symbol's identity IS
     *  its meaning: the compiler interns `#zzE' to the one object the
     *  symbol table holds under that spelling, and every method dictionary
     *  is keyed by those objects.  `#zzE become: #zzF' left the table
     *  entry for zzE naming the object that now spells zzF, so `'zzE'
     *  asSymbol' answered one object and the literal `#zzE' another, and
     *  two Symbols spelled zzE existed for the rest of the image's life.
     *  Nothing raised, nothing printed: only a lookup that found the wrong
     *  method, later.  Refused like nil and the Booleans, and for the same
     *  reason -- the object names itself for the whole image's life.
     */
    if (is_a_symbol(a) || is_a_symbol(b))
        return 0;
    /*
     *  Nor a Character, for the same reason: CharacterTable holds one
     *  object per code point and every String answers its elements from
     *  it, so `$a become: $b' made 'abc' print 'bac' for the rest of the
     *  image's life (Bugs5 INTERP-8).  The mt memory refuses it in
     *  OM_can_swap_identities as well, which is what reaches 234 and 249;
     *  this is the Blue Book memory's guard.
     */
    if ((OM_is_object(a) && OM_fetch_class(a) == ST_CLASS_CHARACTER)
     || (OM_is_object(b) && OM_fetch_class(b) == ST_CLASS_CHARACTER))
        return 0;
    /*
     *  A context that changes body may change some stack's chain, which
     *  the depth a parked process keeps cannot see (ST_switch_to_context).
     *  Asked of the two here, before they swap: become: is how Set>>grow
     *  and its kind replace themselves, two hundred times in a second of
     *  ordinary work, and every one used to throw away every parked
     *  process's depth (Bugs09 INTERP-7).
     */
    edits = is_a_context(a) || is_a_context(b);
    if (!OM_swap_identities(a, b))
        return 0;
    if (edits)
        ST_chain_edited();
    ST_pop_n(1);
    /*
     *  `self become: smaller' returns to the frame that sent it, with no
     *  context switch to refetch the receiver's field count: the method's
     *  next instance-variable bytecode was checked against the old body
     *  and read or wrote past the new one (Bugs07 KERNB-4).
     */
    ST_refresh_receiver_limit();
    return 1;
}

/*  ----------  Primitive 249: elementsForwardIdentityTo:  ----------
 *
 *  One-way become, in bulk: element i of the receiver is forwarded to
 *  element i of the argument, so every reference to the first becomes a
 *  reference to the second and references to the second are untouched.
 *
 *  249 because that is the number Pharo names for it, and this block of the
 *  primitive table is otherwise this system's own -- taking Pharo's number
 *  for Pharo's operation is what lets ported source say
 *  `<primitive: 249>' and mean it.  Object>>becomeForward: in lib/ is the
 *  one-element case, and MethodDictionary>>grow is why any of this exists:
 *  a method dictionary doubles by building a new one and forwarding.
 *
 *  Fails, changing nothing, if the two are not Arrays of equal size or if
 *  any element cannot be forwarded -- see OM_forward_identity.  A failure
 *  here means the Smalltalk fallback runs, which is what a primitive
 *  failure is for.
 */
static int
primitive_elements_forward_identity(void)
{
    st_oop      from_array = ST_stack_value(1);
    st_oop      to_array   = ST_stack_value(0);
    int         edits;

    if (!OM_is_object(from_array) || !OM_is_object(to_array))
        return 0;
    if (OM_fetch_class(from_array) != OM_fetch_class(to_array))
        return 0;
    /*
     *  Every pair is read, checked and forwarded at ONE safepoint, all or
     *  none (see OM_forward_elements), and it is the only way that holds.
     *  This used to check every pair here and then forward them one
     *  safepoint at a time: whether an object is pinned changes between
     *  safepoints, so the third forward could be refused after the first
     *  two had moved -- the half-done bulk become the check was meant to
     *  prevent.  The single sweep per pair stays: the caller that matters
     *  passes one pair.
     */
    edits = holds_a_context(from_array) || holds_a_context(to_array);
    if (!OM_forward_elements(from_array, to_array))
        return 0;
    if (edits)
        ST_chain_edited();      /*  see primitive_become  */
    ST_pop_n(1);
    /*  The receiver register may now name the target; see primitive 72.  */
    ST_refresh_receiver_limit();
    return 1;
}

/*  ----------  Instance variable access, primitives 73 and 74  ----------
 *
 *  These name a FIELD of the receiver, and a field holds an object pointer.
 *  A String, Symbol, ByteArray, Float, LargeInteger or CompiledMethod holds
 *  bytes and a Bitmap holds sixteen-bit words; none of them has a field, and
 *  OM_fetch_pointer/OM_store_pointer stride by sizeof(st_oop) whatever the
 *  payload underneath happens to be.
 *
 *  The bound was OM_fetch_word_length, which in the mt memory is the header
 *  size word -- the BYTE count for a byte object.  So `'str' instVarAt: 1
 *  put: Object new' passed a bound of 3 and then wrote eight bytes into a
 *  three-byte payload, past the end of the malloc block: one line of
 *  ordinary Smalltalk corrupting the C heap, silently on the shipping
 *  binary and with no exception a handler could see (Bugs4 PRIM-1, found by
 *  ASAN).  The read side was as wrong without the overflow -- `1.5
 *  instVarAt: 4' handed the image an oop fabricated out of the float's
 *  mantissa, and `'abcdefgh' instVarAt: 1' answered the string's own bytes
 *  read as a tagged word -- and the write side additionally released a
 *  reference count on that fabrication, which is a double free waiting for
 *  the object table to hand the number out again.
 *
 *  Refusing a byte or word receiver IS the fix, because the fallback is
 *  already right: Object>>instVarAt: answers `self basicAt: index - self
 *  class instSize', which reaches the indexed fields with the stride their
 *  shape says and raises an ordinary index error when the receiver has
 *  none.  It is also what the Blue Book says the message means -- "a fixed
 *  variable" -- and a byte object has no fixed variables to name.
 */

static int
inst_var_receiver_ok(st_oop object)
{
    return OM_is_object(object) && OM_pointer_bit(object);
}

static int
primitive_inst_var_at(void)
{
    st_oop      object = ST_stack_value(1);
    uint32_t    field;

    if (!inst_var_receiver_ok(object)
     || !field_index_arg(0, OM_fetch_word_length(object), &field))
        return 0;
    ST_pop_n(2);
    ST_push(OM_fetch_pointer(field, object));
    return 1;
}

static int
primitive_inst_var_at_put(void)
{
    st_oop      object = ST_stack_value(2);
    st_oop      value  = ST_stack_value(0);
    uint32_t    field;

    if (!inst_var_receiver_ok(object)
     || !field_index_arg(1, OM_fetch_word_length(object), &field))
        return 0;
    OM_store_pointer(field, object, value);
    /*  A sender written into a context: see ST_switch_to_context.  */
    if (field == ST_CTX_SENDER && is_a_context(object))
        ST_chain_edited();
    ST_pop_n(3);
    ST_push(value);
    return 1;
}

/*  ----------  Blocks, primitives 80 and 81  ----------  */

static int
primitive_block_copy(void)
{
    st_oop      context = ST_stack_value(1);
    st_int      argc;
    st_oop      cls;
    st_oop      home;
    st_oop      block;
    uint32_t    size;
    st_oop      initial_ip;

    if (!integer_arg(0, &argc) || !OM_is_object(context))
        return 0;
    cls = OM_fetch_class(context);
    /*
     *  Only a context can be a block's home.  The primitive read the
     *  receiver's class to decide whether to take its home field or to use
     *  it as the home itself, and the "or use it" branch had no floor under
     *  it: any receiver at all became the home, was measured with
     *  OM_fetch_word_length, and then had five context fields written into
     *  it.  `nil blockCopy: 1' -- reachable from ordinary code the moment a
     *  method declares <primitive: 80> -- sized the new block to nil's zero
     *  fields and wrote initial ip, ip, sp, argument count and home past the
     *  end of nil itself (Bugs4 PRIM-2; on the shipping binary a corrupt
     *  fields report and a core dump, taking every worker with it).
     *
     *  The compiler emits blockCopy: with `thisContext' as the receiver and
     *  nothing else ever legitimately sends it, so refusing anything that is
     *  not a MethodContext or a BlockContext takes nothing away.  The
     *  fallback ContextPart>>blockCopy: builds the BlockContext in the
     *  image, and on a non-context receiver that raises rather than writes.
     */
    if (cls != ST_CLASS_BLOCK_CONTEXT && cls != ST_CLASS_METHOD_CONTEXT)
        return 0;
    if (cls == ST_CLASS_BLOCK_CONTEXT)
        home = OM_fetch_pointer(ST_CTX_HOME, context);
    else
        home = context;
    /*
     *  A BlockContext's home field is written by this primitive and by
     *  nothing else, but it is reachable through instVarAt:put: on a
     *  pointer object, so the home taken out of one is not trusted either:
     *  it must itself be a context, or the block being built is sized from
     *  an object that is not one.
     */
    if (!OM_is_object(home) || !OM_pointer_bit(home)
     || OM_fetch_word_length(home) <= ST_CTX_HOME)
        return 0;
    size  = OM_fetch_word_length(home);
    block = OM_instantiate_pointers(ST_CLASS_BLOCK_CONTEXT, size);
    if (!OM_is_object(block))
        return 0;

    /*
     *  The block's code begins after the blockCopy: send and the jump the
     *  compiler emits to skip over the block body: two bytes, plus one for
     *  the image's one-relative instruction pointers.
     */
    initial_ip = OM_int_oop((st_int) st_vm.instruction_pointer + 3);
    OM_store_pointer(ST_CTX_INITIAL_IP, block, initial_ip);
    OM_store_pointer(ST_CTX_IP, block, initial_ip);
    OM_store_pointer(ST_CTX_SP, block, OM_int_oop(0));
    OM_store_pointer(ST_CTX_BLOCK_ARG_COUNT, block, OM_int_oop(argc));
    OM_store_pointer(ST_CTX_HOME, block, home);

    ST_pop_n(2);
    ST_push(block);
    return 1;
}

/*
 *  Activating a block is a context switch, so it is implemented in the
 *  interpreter where the registers live.
 */
int         ST_activate_block(st_oop block, uint32_t argc);
int         ST_activate_block_spread(st_oop block, st_oop arguments);

/*
 *  A fresh activation record for a block, copying what makes it that block.
 *
 *  A Blue Book BlockContext is two things at once: the closure, which
 *  blockCopy: made and which somebody holds, AND the frame an activation
 *  runs in.  ST_activate_block writes the instruction pointer, the stack
 *  pointer, the caller and the arguments into it -- so evaluating a block
 *  while an evaluation of the SAME block object is already in progress
 *  overwrites the state of the one still running.  Three consequences, and
 *  only the first is a 1983 behaviour worth preserving anywhere:
 *
 *      A recursive block corrupts its own frame.  fib and factorial written
 *      as blocks answer nil.  Xerox's blocks did this too.
 *
 *      Two workers cannot evaluate one block object at the same time.  That
 *      is not a compatibility question, it is a correctness bug in a system
 *      whose point is parallelism, and forkParallel: would meet it the
 *      moment it handed one block to N workers.
 *
 *      A block cannot outlive its home.  This does NOT fix that; real
 *      closures do, and they are Phase D.
 *
 *  So each activation gets its own record and the original stays the
 *  pristine closure.  Its identity is what nobody may share; the home it
 *  points at is shared deliberately, because that is what closing over an
 *  enclosing frame means -- and under threads a race there is the program's
 *  business, exactly as doc/CONCURRENCY.md already says of every field.
 *
 *  The copy is held only in C until ST_activate_block makes it the active
 *  context, which counts it.  That is safe here for the reason it is safe
 *  in primitive_block_copy above: nothing between the two allocates, and a
 *  collection cannot run where nothing allocates.
 */
static st_oop
copy_block_for_activation(st_oop block)
{
    uint32_t    size = OM_fetch_word_length(block);
    st_oop      copy = OM_instantiate_pointers(ST_CLASS_BLOCK_CONTEXT, size);

    if (!OM_is_object(copy))
        return ST_OOP_INVALID;
    OM_store_pointer(ST_CTX_INITIAL_IP, copy,
                     OM_fetch_pointer(ST_CTX_INITIAL_IP, block));
    OM_store_pointer(ST_CTX_BLOCK_ARG_COUNT, copy,
                     OM_fetch_pointer(ST_CTX_BLOCK_ARG_COUNT, block));
    OM_store_pointer(ST_CTX_HOME, copy,
                     OM_fetch_pointer(ST_CTX_HOME, block));
    return copy;
}

/*
 *  Activating a BlockClosure.  Squeak's numbers, because ported Pharo
 *  source declares exactly these and has to keep working unedited:
 *  201 to 205 are value through value:value:value:value:, 206 is
 *  valueWithArguments:, and 221/222 are the valueNoContextSwitch pair --
 *  aliases here, since a process switch is decided once per bytecode rather
 *  than at a send, so there is nothing to suppress.
 */
/*
 *  250: a full collection, on request.
 *
 *  The 1983 library has no way to ask for one -- there is no
 *  garbageCollect anywhere in it -- which among other things means a weak
 *  reference can never be OBSERVED to let go from inside the image, and so
 *  cannot be tested there either.
 *
 *  Squeak's number for this is 130 and it is not available: PosixFile
 *  declares 130 and PosixFileDirectory declares 131 in this very library,
 *  and both are this system's file commands (primitive_file_command and
 *  primitive_directory_command); taking the number would make a file
 *  method quietly collect garbage instead, which is the kind of silent
 *  difference this system spends most of its comments avoiding.  250 was
 *  free.  (No block of numbers is set aside for this system's own
 *  primitives: 240-255 hold a clock, the mouse wheel, a bulk become: and
 *  Float printString as well as the parallel operations -- Bugs07 X-16.)
 */
static int
primitive_full_collect(void)
{
    /*
     *  Answers the count, as SystemDictionary>>garbageCollect has promised
     *  since it was written (Bugs3 B58): `Smalltalk garbageCollect class'
     *  was SystemDictionary because this answered the receiver, and the
     *  number OM_collect already computes was thrown away.
     */
    /*
     *  Through answer_positive, which makes a LargePositiveInteger of a
     *  count a SmallInteger cannot hold: the Blue Book memory's hold 15
     *  bits, and its collector can reclaim more than 16,383 objects in one
     *  pass, which the plain push wrapped (Bugs08 BB-9).
     */
    return answer_positive(OM_collect(), 1);
}

/*
 *  248: Object>>primitiveReportOnStandardError: aString
 *
 *  A headless image has no way to say anything.  Transcript is a
 *  TextCollector: it draws, and drawing is exactly what is unavailable when
 *  there is no screen -- so an unhandled error could only be seen by the
 *  one means that was not there.  One line to stderr costs nothing and
 *  makes every headless diagnostic possible, this one first.
 */
/*
 *  A String, or one of its subclasses' instances, with a body of bytes:
 *  the only thing whose bytes are text (Bugs11 INTERP-6).  The primitive
 *  asked only whether its argument was an object and wrote that many
 *  bytes of its body as they were: `#(1 2 3)' put the bytes 03 00 00 on
 *  stderr, the low bytes of the tagged SmallInteger 1, `3 @ 4' put 07 00,
 *  a Text its slot count of an oop -- and a SmallInteger failed into a
 *  fallback that answered self and printed nothing.  Anything else fails
 *  now, and Object>>reportOnStandardError: prints its displayString
 *  instead.  The walk up the superclasses is bounded, as a class built by
 *  hand need not end in nil.
 */
static int
is_string_of_bytes(st_oop text)
{
    om_shape    shape;
    st_oop      cls;
    unsigned    depth;

    if (!OM_is_object(text))
        return 0;
    shape = shape_of_object(text);
    if (shape.pointers || shape.words)
        return 0;
    cls = OM_fetch_class(text);
    for (depth = 0; depth < 64 && OM_is_present(cls); ++depth) {
        if (cls == ST_CLASS_STRING)
            return 1;
        if (!OM_pointer_bit(cls)
         || OM_fetch_word_length(cls) <= ST_CLASS_SUPERCLASS)
            return 0;
        cls = OM_fetch_pointer(ST_CLASS_SUPERCLASS, cls);
    }
    return 0;
}

static int
primitive_report_on_standard_error(void)
{
    st_oop      text = ST_stack_value(0);
    uint32_t    n;
    uint32_t    i;

    if (!is_string_of_bytes(text))
        return 0;
    /*
     *  Silent when the VM's own reporting is off.  The bootstrap turns it
     *  off deliberately for the first pass of the class initializers, which
     *  is expected to fail partway; a report that ignored that would print
     *  the same handful of failures on every build and teach nobody
     *  anything.
     */
    if (ST_errors_reported()) {
        /*
         *  One line, one write (Bugs3 B19).
         *
         *  This was an fputc per character to stderr, which is unbuffered,
         *  so every character was its own write(2) and eight workers'
         *  displayNl lines came out shuffled together: 33 whole lines of
         *  2,400.  displayNl and printNl are the documented way to print
         *  from a headless image, and the Transcript's promise of whole
         *  entries held only because TextCollector locks around this very
         *  primitive.  A line is assembled in full and handed to the kernel
         *  in one call, which POSIX delivers whole to a terminal or a pipe
         *  and in practice to a file; a partial write, or EINTR, is
         *  resumed from where it stopped.  The buffer is on the stack for
         *  the line-sized common case and from the heap for a long one;
         *  no heap means the old character-at-a-time path, which is slow
         *  and interleaves rather than silent.
         */
        char        local[4096];
        char       *buf = local;
        size_t      len;

        n = OM_fetch_byte_length(text);
        len = (size_t) n + 1;
        if (len > sizeof local)
            buf = malloc(len);
        fflush(stderr);
        if (buf) {
            size_t  done = 0;

            for (i = 0; i < n; ++i)
                buf[i] = (char) OM_fetch_byte(i, text);
            buf[n] = '\n';
            while (done < len) {
                size_t  chunk = len - done;
                long    wrote;

                if (chunk > 0x10000000u)
                    chunk = 0x10000000u;
#if defined(_WIN32)
                wrote = _write(2, buf + done, (unsigned) chunk);
#else
                wrote = (long) write(2, buf + done, chunk);
#endif
                if (wrote < 0) {
                    if (errno == EINTR)
                        continue;
                    break;
                }
                done += (size_t) wrote;
            }
            if (buf != local)
                free(buf);
        }  else  {
            for (i = 0; i < n; ++i)
                fputc(OM_fetch_byte(i, text), stderr);
            fputc('\n', stderr);
        }
        /*
         *  And where it came from, when asked.
         *
         *  The message alone is nearly useless for anything the library
         *  raises from a shared place: `unable to grow this collection'
         *  names neither the collection nor the sender, and the same line
         *  can come from a dozen callers.  Off by default because an
         *  expected failure -- the first pass of the class initializers is
         *  full of them -- should not print a page each.
         */
        if (ST_env_switch("ST_ERROR_BACKTRACE"))
            ST_report_backtrace();
        fflush(stderr);
    }
    ST_pop_n(1);                    /*  answers the receiver  */
    return 1;
}

/*
 *  239: Error>>noteUnhandled -- an Error found no handler on this stack.
 *
 *  Sent from the three places an Error is reported because nobody caught
 *  it, and from nowhere else: Error>>unhandledErrorDefaultAction (where
 *  Error>>defaultAction goes when no UnhandledError handler takes it),
 *  UnhandledError>>defaultAction (an UnhandledError nobody took, Bugs07
 *  KERNB-7), and Process>>runUnwindBlockOf: (an Error raised in a cleanup
 *  block of a process being ended, which there is no one left to hand
 *  to).  So what is counted is exactly the errors nobody caught: a handled
 *  Error never gets there and a Warning has its own defaultAction.  (This
 *  said `Error>>defaultAction and nowhere else' after the sends had moved
 *  -- Bugs07 X-15.)  The count is this worker's, kept in its registers,
 *  and -eval reads it to decide its exit code (Bugs3 B58).  Nothing else
 *  reads it yet; a server that wanted to count its unhandled errors per
 *  request would read the same field.
 */
static int
primitive_note_unhandled_error(void)
{
    ++st_vm.unhandled_errors;
    return 1;                       /*  answers the receiver  */
}

/*  Is this object a context of either kind?  */
static int
is_a_context(st_oop p)
{
    st_oop  cls;

    if (!OM_is_object(p))
        return 0;
    cls = OM_fetch_class(p);
    return cls == ST_CLASS_METHOD_CONTEXT || cls == ST_CLASS_BLOCK_CONTEXT;
}

/*
 *  Is `ctx` still on the stack -- that is, reachable from here by senders?
 *
 *  Both of the jumps below need this and neither can do without it.  A
 *  context that has already returned still looks perfectly well formed: it
 *  has a method, a receiver and a program counter, because do_return nils
 *  the fields of the frame it leaves and not of everything that frame
 *  called.  Jumping into one would carry on inside an activation nothing
 *  refers to any more, over a stack that has been reused.  That happens the
 *  moment an exception outlives its handler -- stored in a variable and
 *  resumed later -- which is a mistake worth a message rather than a crash.
 */
/*
 *  The walk has no step limit short of a real stack, and taking one out is
 *  what this comment is about.
 *
 *  It used to give up after 100,000 hops and answer `not live'.  That is a
 *  wrong answer rather than a cheap one, and the shape of what it caused is
 *  worth writing down: an exception raised 100,000 frames down found its
 *  handler, called ContextPart>>return:, had this primitive fail, fell back
 *  on the Smalltalk body -- which signals `return from a method that has
 *  already returned' -- and that new Error searched from the same depth,
 *  found the same handler, and failed here again.  A loop, not a stack
 *  overflow, so nothing grew and nothing reported: the process spun in
 *  silence for ever.  At 99,000 frames the same expression answered in
 *  seventy milliseconds.
 *
 *  The chain being walked ends at nil and is built by this interpreter one
 *  link at a time; the two other walkers in this file --
 *  primitive_find_next_handler and primitive_find_next_unwind -- have never
 *  had a limit, for the same reason.  A guard here bought nothing that they
 *  do not already do without and cost a hang at a depth a program can
 *  reach.  ST_MAX_CALL_DEPTH is where a stack that is too deep is stopped,
 *  before it can be walked at all.
 */
/*
 *  Except that the chain is NOT always built by this interpreter one link
 *  at a time: a sender is an instance variable, and a chain the image has
 *  made loop walked here for ever, inside the primitive, past every
 *  safepoint (Bugs08 INTERP-2).  So all three walks take at most
 *  ST_sender_walk_limit links -- every object there is, more than any
 *  acyclic chain can hold, so no real stack is cut short -- and a loop is
 *  given up after one trip round the table: not live, no handler, no
 *  unwind block.
 */
static int
context_is_live(st_oop ctx)
{
    st_oop      scan = st_vm.active_context;
    uint32_t    hops = ST_sender_walk_limit();

    while (OM_is_present(scan) && hops-- > 0) {
        if (scan == ctx)
            return 1;
        scan = ST_sender_of(scan);
    }
    return 0;
}

/*
 *  246: ContextPart>>return: value.  Abandon everything up to and including
 *  the receiver, and let the send that created it answer `value`.
 *
 *  A live context with no sender is the bottom of its process -- the body
 *  of -eval or -startup, or a test harness's doIt -- and returning from it
 *  is what do_return does for a plain `^' there: the answer is kept and
 *  the process stops, which is how -eval gets its answer at all.  This
 *  used to refuse such a context as having "nothing to answer to", and the
 *  one path that sends return: to the bottom context is a `^' from a
 *  block with an ensure: or ifCurtailed: between it and its home, which
 *  aboutToReturn:through: finishes with `home return:' after running the
 *  unwind blocks.  So `[[^9] ensure: [1]] value. 5' under -eval printed
 *  `a primitive has failed' and went on to answer 5, where `[^9] value. 5'
 *  answered 9 and the same text in a method answered 9 (Bugs6 FIXES-1).
 *  Being live is the whole condition: a context that has returned is off
 *  the chain and is refused as before.
 */
static int
primitive_context_return(void)
{
    st_oop  ctx   = ST_stack_value(1);
    st_oop  value = ST_stack_value(0);

    if (!is_a_context(ctx))
        return 0;
    if (!context_is_live(ctx))
        return 0;
    ST_pop_n(2);
    ST_return_to(value, ctx);
    return 1;
}

/*
 *  247: ContextPart>>resume: value.  Carry on where the receiver stopped,
 *  as though the send it was waiting on had answered `value`.
 */
static int
primitive_context_resume(void)
{
    st_oop  ctx   = ST_stack_value(1);
    st_oop  value = ST_stack_value(0);

    if (!is_a_context(ctx) || !context_is_live(ctx))
        return 0;
    ST_pop_n(2);
    ST_resume_at(value, ctx);
    return 1;
}

/*
 *  195 and 197: walking the sender chain, in C.
 *
 *  Squeak's numbers, and Squeak's reason for having them: both are pure
 *  OPTIMISATIONS with working Smalltalk bodies behind them, so a build
 *  without them is slower and not different.  Signalling walked the chain
 *  a send at a time, and each step asked a method for its primitive number
 *  through three more sends -- fine at this scale and the obvious thing to
 *  stop doing.
 *
 *  The walk is all they do.  Whether a handler HANDLES this exception is a
 *  Smalltalk question -- it sends #handles: -- and so is whether it is
 *  currently disabled, so the caller loops over these.
 */
static int
primitive_find_next_handler(void)
{
    st_oop      ctx = ST_stack_value(0);
    st_oop      scan;
    uint32_t    hops = ST_sender_walk_limit();     /*  see context_is_live  */

    if (!is_a_context(ctx))
        return 0;
    scan = ST_sender_of(ctx);
    while (OM_is_present(scan) && hops-- > 0) {
        if (ST_context_primitive(scan) == 199) {
            ST_pop_n(1);
            ST_push(scan);
            return 1;
        }
        scan = ST_sender_of(scan);
    }
    ST_pop_n(1);
    ST_push(ST_NIL);
    return 1;
}

static int
primitive_find_next_unwind_up_to(void)
{
    st_oop      ctx   = ST_stack_value(1);
    st_oop      limit = ST_stack_value(0);
    st_oop      scan;
    uint32_t    hops  = ST_sender_walk_limit();    /*  see context_is_live  */

    if (!is_a_context(ctx))
        return 0;
    scan = ST_sender_of(ctx);
    while (OM_is_present(scan) && scan != limit && hops-- > 0) {
        if (ST_context_primitive(scan) == 198) {
            ST_pop_n(2);
            ST_push(scan);
            return 1;
        }
        scan = ST_sender_of(scan);
    }
    ST_pop_n(2);
    ST_push(ST_NIL);
    return 1;
}

/*
 *  251: ContextPart>>restartAndJump.  Run this activation again from the
 *  top, with the arguments it already has.
 *
 *  Not spelled "restart": MethodContext>>restart is a 1983 method that
 *  resets a frame without continuing it, and taking that name would shadow
 *  a Debugger operation with something that does more.
 *
 *  A closure's frame is a MethodContext and restarts at its block's first
 *  bytecode (Bugs08 INTERP-11; see ST_restart_at).  The refusal of a
 *  "block frame" below is of a BlockContext, the Blue Book's block, which
 *  no closure makes.
 */
static int
primitive_context_restart(void)
{
    st_oop  ctx = ST_stack_value(0);

    if (!is_a_context(ctx))
        return 0;
    if (OM_fetch_class(ctx) != ST_CLASS_METHOD_CONTEXT)
        return 0;                   /*  a block frame has no pattern to redo */
    if (!context_is_live(ctx))
        return 0;
    ST_pop_n(1);
    if (!ST_restart_at(ctx)) {
        ST_push(ctx);               /*  the stack as it was: it fails  */
        return 0;
    }
    return 1;
}

static int
primitive_closure_value(uint32_t argc)
{
    st_oop  closure = ST_stack_value(argc);
    st_oop  want;

    if (!ST_is_block_closure(closure))
        return 0;
    want = OM_fetch_pointer(ST_CLOSURE_NUM_ARGS, closure);
    if (!OM_is_int(want) || OM_int_value(want) != (st_int) argc)
        return 0;                   /*  the Smalltalk body reports it  */
    return ST_activate_closure(closure, argc);
}

/*
 *  valueWithArguments:, for both kinds of block.
 *
 *  The arguments arrive in an Array and have to be spread onto the stack
 *  where an activation expects to find them.  Primitive 82 is the Blue Book
 *  number for the BlockContext form -- declared by BlockContext since 1983
 *  and never implemented here, which mattered because its Smalltalk
 *  fallback has the argument-count test inverted and cannot work either.
 */
static int
primitive_value_with_arguments(int closure_form)
{
    st_oop      block = ST_stack_value(1);
    st_oop      args  = ST_stack_value(0);
    st_oop      want;
    uint32_t    argc;

    if (!OM_is_object(args) || OM_fetch_class(args) != ST_CLASS_ARRAY)
        return 0;
    argc = OM_fetch_word_length(args);

    if (closure_form) {
        if (!ST_is_block_closure(block))
            return 0;
        want = OM_fetch_pointer(ST_CLOSURE_NUM_ARGS, block);
    }  else  {
        if (!OM_is_object(block)
         || OM_fetch_class(block) != ST_CLASS_BLOCK_CONTEXT)
            return 0;
        want = OM_fetch_pointer(ST_CTX_BLOCK_ARG_COUNT, block);
    }
    if (!OM_is_int(want) || OM_int_value(want) != (st_int) argc)
        return 0;
    /*
     *  The elements go from the Array straight into the new frame, and the
     *  block and the Array are popped (Bugs08 INTERP-14).  They used to be
     *  spread onto the SENDER'S stack first, as an ordinary send leaves its
     *  arguments, and the activation then copied them from there into the
     *  frame -- so they had to fit a frame the compiler sized for the
     *  sender's own pushes, which it cannot have done for an Array whose
     *  length is decided at run time.  A fifteen-argument block overflowed
     *  it (Bugs3 B1), and the fix for that refused any Array that did not
     *  fit: above the small-context floor a frame has only the three slots
     *  ST_context_slots_for leaves, so `^blk valueWithArguments: args'
     *  failed for five arguments in any method of nine or more arguments
     *  and temporaries -- and worked again when temporaries were taken out
     *  of the CALLING method.  Nothing needs the elements on the
     *  sender's stack, so they are not put there; and a block the
     *  activation then refuses fails the primitive with the stack as it
     *  was, where the spread had already been made.
     */
    if (closure_form)
        return ST_activate_closure_spread(block, args);
    {
        st_oop  activation = copy_block_for_activation(block);

        if (activation == ST_OOP_INVALID)
            return 0;
        return ST_activate_block_spread(activation, args);
    }
}

static int
primitive_value(uint32_t argc)
{
    st_oop  block = ST_stack_value(argc);
    st_oop  activation;

    /*
     *  Bytecodes 201 and 202 come here before any lookup, and a closure is
     *  a perfectly good receiver for them -- so take it rather than failing
     *  into a send that would only arrive back at primitive 201.
     */
    if (ST_is_block_closure(block))
        return primitive_closure_value(argc);
    if (!OM_is_object(block) || OM_fetch_class(block) != ST_CLASS_BLOCK_CONTEXT)
        return 0;
    {
        st_oop  want = OM_fetch_pointer(ST_CTX_BLOCK_ARG_COUNT, block);

        if (!OM_is_int(want) || OM_int_value(want) != (st_int) argc)
            return 0;
    }
    activation = copy_block_for_activation(block);
    if (activation == ST_OOP_INVALID)
        return 0;
    return ST_activate_block(activation, argc);
}

/*
 *  75: the identity hash.
 *
 *  The Blue Book defines it as half the object pointer read as a signed
 *  16-bit quantity, which is a 16-bit memory talking about itself.  What the
 *  callers need is only that it is a SmallInteger, that it never changes for
 *  an object, and that it spreads -- every Set and Dictionary in the library
 *  hashes with it, so without this nothing can be stored in one at all.
 *
 *  The 64-bit memory keeps a hash in the object header for exactly this, and
 *  it survives compaction, which an address-derived hash would not.  The
 *  16-bit memory has no header field to spare, so it answers the pointer
 *  itself, which is what the 1983 machine did.
 */
static int
primitive_object_hash(void)
{
    st_oop      object = ST_stack_value(0);
    uint32_t    hash;

    if (!OM_is_object(object))
        return 0;               /*  a SmallInteger is its own hash  */
    hash = OM_identity_hash(object);
    return answer_positive_16bit(hash, 1);
}

/*
 *  77 and 78: walking every instance of a class.
 *
 *  Symbol class>>rehash uses them, and so does anything that asks the system
 *  what exists.  The walk is over the object table, which is the only place
 *  that knows.
 */
/*
 *  The instance comes back counted, the count taken where it was found
 *  (Bugs08 OM-10; see OM_next_instance_after): pushed, and that count
 *  given back.
 */
static int
primitive_some_instance(void)
{
    st_oop  class_oop = ST_stack_value(0);
    st_oop  found = OM_next_instance_after(ST_OOP_INVALID, class_oop);

    if (!OM_is_present(found))
        return 0;               /*  none: the primitive fails  */
    ST_pop_n(1);
    ST_push(found);
    OM_decrease_ref(found);
    return 1;
}

static int
primitive_next_instance(void)
{
    st_oop  object = ST_stack_value(0);
    st_oop  found;

    if (!OM_is_object(object))
        return 0;
    found = OM_next_instance_after(object, OM_fetch_class(object));
    if (!OM_is_present(found))
        return 0;
    ST_pop_n(1);
    ST_push(found);
    OM_decrease_ref(found);
    return 1;
}

/*  ----------  Primitive 96: copyBits  ----------
 *
 *  The one primitive the Blue Book says the whole graphics system needs.
 */
static int
primitive_copy_bits(void)
{
    st_oop      bitblt = ST_stack_top();
    gfx_blit    blit;

    if (!GFX_blit_from_oop(bitblt, &blit))
        return 0;
    /*  Before it lands: the flash it may be about to undo.  */
    GFX_present_if_undoing(&blit);
    GFX_copy_bits(&blit);
    /*
     *  If that drew on the screen, remember the region so the window is
     *  refreshed.  The clipped rectangle is the one actually touched.
     */
    if (blit.dest.oop == GFX_display_form()) {
        GFX_note_blit(&blit);
        GFX_damage(blit.damage_x, blit.damage_y, blit.damage_w, blit.damage_h);
    }
    return 1;                   /*  answers the receiver  */
}

/*  ----------  Files, primitives 128 and 130 to 133  ----------
 *
 *  sources/Files-Posix declares five primitive numbers and this VM
 *  implemented none of them, so every file operation in the system failed.
 *  The File List showed it best: it opened, drew its three panes, and could
 *  never list anything, because FileDirectory class>>
 *  directoryFromName:setFileName: is one line -- `directory _ Disk' -- and
 *  Disk was nil.  Setting Disk without these made it worse, not better:
 *  fileNames invoked a primitive that did not exist, the method body is
 *  empty so the failure answered self, and PosixFileDirectory>>do: then
 *  recursed into itself.  A notifier became a hang.
 *
 *  Pages are 512 bytes -- FilePage>>dataSize, with no header or trailer --
 *  and numbered from ONE, so page n is the bytes at (n-1)*512.  A page
 *  carries its own byte count, and a short page is how the file says where
 *  it ends.
 *
 *  Field numbers are the instance variables of File and FilePage, which are
 *  frozen sources and so are as good as a struct:
 *
 *      File        fileDirectory fileName pageCache serialNumber
 *                  lastPageNumber binary readWrite error
 *      PosixFile   ... then fd cachedPageSize
 *      FilePage    file page binary
 *      PosixFilePage ... then pageNumber bytesInPage
 */
/*
 *  ----------  The file system, on two systems  ----------
 *
 *  These primitives are the 1983 File and FilePage protocol, and 1983 wrote
 *  it against a descriptor: open, close, size, read a page, write a page,
 *  truncate after a page, and list a directory.  POSIX answers all seven
 *  directly.  Windows answers none of them under those names -- there is no
 *  <dirent.h>, no <unistd.h>, and no pread or pwrite at all.
 *
 *  So the seven live here once each, and the primitive bodies below read the
 *  same on both platforms.  Three of the translations are worth stating,
 *  because each is a bug if it is done the obvious way instead:
 *
 *  _O_BINARY, ALWAYS.  MSVC's _open defaults to TEXT mode, which turns \n
 *  into \r\n on the way out, turns it back on the way in, and stops reading
 *  at the first 0x1A.  These primitives carry image pages -- snapshot.im
 *  goes through them -- so text mode is not a formatting difference, it is
 *  a corrupted image that reads back shorter than it was written.
 *
 *  POSITIONAL READS STAY POSITIONAL.  pread and pwrite take an offset and
 *  do not disturb the file pointer, which is what lets two workers hold the
 *  same file without a lock between them.  Seeking and then reading is two
 *  operations and a race.  Win32 has the same thing without the same name:
 *  ReadFile and WriteFile take the offset in an OVERLAPPED, and on a handle
 *  that was not opened FILE_FLAG_OVERLAPPED they complete synchronously at
 *  that offset.  That is the translation, and _lseeki64 plus _read is not.
 *
 *  SIZE COMES FROM THE DESCRIPTOR, IN 64 BITS.  _filelengthi64 rather than
 *  fstat, which spares us MSVC's struct _stat / struct _stat64 question and
 *  answers past 2 GB on both.
 *
 *  The directory walk is FindFirstFileW, the same one src/boot/profile.c
 *  already carries for #packages.  Two copies, and this is the second; if a
 *  third is ever wanted, that is the moment it belongs in src/port.
 *
 *  EVERY NAME IS UTF-8, AND GOES TO A -W CALL.  CreateFileW,
 *  GetFileAttributesW and the rest, through ST_wide_from_utf8, and listed
 *  names come back through ST_utf8_from_wide.  The narrow calls read a
 *  name in the ANSI code page, and the manifest that makes that UTF-8 is
 *  ignored before Windows 10 1903 (Bugs07 X-24; st_port.h).
 */

#define ST_OPEN_RDONLY      0
#define ST_OPEN_RDWR        1
#define ST_OPEN_RDWR_CREATE 2

#if defined(_WIN32)

typedef struct {
    HANDLE              h;
    WIN32_FIND_DATAW    data;
    int                 pending;    /*  FindFirstFile already fetched one  */
    char               *name;       /*  the last one, as UTF-8; ours  */
} st_dir;

/*
 *  The errno nearest a Win32 error, for the words the image raises with:
 *  Win32 reports through GetLastError and leaves errno alone.
 */
static int
win_errno(DWORD error)
{
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:         return ENOENT;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:       return EACCES;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:      return EEXIST;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:    return ENOSPC;
    case ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
    case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG;
    case ERROR_INVALID_NAME:        return EINVAL;
    case ERROR_DIRECTORY:           return ENOTDIR;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:         return ENOMEM;
    default:                        return EIO;
    }
}

/*
 *  Open with delete sharing (Bugs08 FILES-6).
 *
 *  This was _wopen, and the CRT opens with FILE_SHARE_READ |
 *  FILE_SHARE_WRITE and not FILE_SHARE_DELETE.  Windows renames or
 *  deletes a file only when every handle open on it allows that, so a
 *  file could not be renamed through its own stream -- `aStream file
 *  rename:', the protocol chapter 14 of the manual documents -- nor
 *  through any File of a file this process had open: the File List's
 *  rename opens the file to get its File and failed every time, `cannot
 *  be renamed ...: Permission denied', and `Disk removeKey:' of a file a
 *  stream had open was refused where POSIX unlinks it.  The image is
 *  written to POSIX's rule, that a name is not held by the descriptors
 *  open on it, and CreateFileW with FILE_SHARE_DELETE is that rule here:
 *  the handle goes to the CRT with _open_osfhandle, so everything after
 *  the open is the descriptor it always was.  Not run on Windows; the
 *  sharing rule is Win32's and the half is compiled with zig.
 */
static int
st_file_open(const char *path, int mode)
{
    wchar_t    *wpath = ST_wide_from_utf8(path);
    HANDLE      h;
    DWORD       access = GENERIC_READ | GENERIC_WRITE;
    DWORD       disposition = OPEN_EXISTING;
    DWORD       error;
    int         flags = _O_RDWR | _O_BINARY;
    int         fd;
    int         saved;

    if (!wpath)
        return -1;
    switch (mode) {
    case ST_OPEN_RDONLY:
        access = GENERIC_READ;
        flags  = _O_RDONLY | _O_BINARY;
        break;
    case ST_OPEN_RDWR:
        break;
    default:
        disposition = OPEN_ALWAYS;
        break;
    }
    h = CreateFileW(wpath, access,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    free(wpath);
    if (h == INVALID_HANDLE_VALUE) {
        errno = win_errno(error);
        return -1;
    }
    fd = _open_osfhandle((intptr_t) h, flags);
    if (fd < 0) {
        saved = errno;
        CloseHandle(h);
        errno = saved;
        return -1;
    }
    return fd;
}

/*  The attributes of a UTF-8 name, or INVALID_FILE_ATTRIBUTES.  */
static DWORD
st_path_attributes(const char *path)
{
    wchar_t    *wpath = ST_wide_from_utf8(path);
    DWORD       attr;

    if (!wpath)
        return INVALID_FILE_ATTRIBUTES;
    attr = GetFileAttributesW(wpath);
    free(wpath);
    return attr;
}

/*  0, or -1 with errno: see the POSIX half (Bugs08 FILES-9).  */
static int st_file_close(int fd)     { return _close(fd) == 0 ? 0 : -1; }
static int64_t st_file_size(int fd)  { return (int64_t) _filelengthi64(fd); }

/*  Seconds since the Unix epoch, or -1.  _fstat64 for a 64-bit time.  */
static int64_t
st_file_mtime(int fd)
{
    struct _stat64  st;

    if (_fstat64(fd, &st) != 0)
        return -1;
    return (int64_t) st.st_mtime;
}

static int
st_path_is_directory(const char *path)
{
    DWORD   attr = st_path_attributes(path);

    return attr != INVALID_FILE_ATTRIBUTES
        && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

/*
 *  The real path of a name: absolute, with every `.', `..' and symbolic
 *  link resolved, or 0 if there is no such file.
 *
 *  Added for Bugs3 B57 (lower): the static file handler refused a request
 *  path with `..' in it by looking at the path's own segments, which is a
 *  test of the TEXT, and a symbolic link inside the document root is a way
 *  out of it that no amount of reading the text can see -- `/link' pointing
 *  at /etc/passwd was served.  Comparing the resolved path of the file with
 *  the resolved path of the root is the only test that catches it, and
 *  resolving is something only the file system can do.
 *
 *  GetFullPathNameW canonicalises `.' and `..' and makes the name absolute.
 *  It does NOT follow a junction or a symbolic link the way realpath(3)
 *  does; GetFinalPathNameByHandleW would, at the cost of opening the file,
 *  and Windows is not where this server is deployed.  Both platforms
 *  therefore refuse a path that climbs out by dot segments, and POSIX also
 *  refuses one that climbs out through a link.
 */
static int
st_real_path(const char *path, char *out, size_t size)
{
    wchar_t    *wpath = ST_wide_from_utf8(path);
    wchar_t    *full  = NULL;
    char       *utf8  = NULL;
    DWORD       n;
    int         fits  = 0;

    if (wpath && GetFileAttributesW(wpath) != INVALID_FILE_ATTRIBUTES
     && (n = GetFullPathNameW(wpath, 0, NULL, NULL)) > 0
     && (full = malloc(n * sizeof *full)) != NULL
     && GetFullPathNameW(wpath, n, full, NULL) < n
     && (utf8 = ST_utf8_from_wide(full)) != NULL
     && strlen(utf8) < size) {
        strcpy(out, utf8);
        fits = 1;
    }
    free(utf8);
    free(full);
    free(wpath);
    return fits;
}

/*
 *  Is there anything of that name -- file, directory, link?  See the POSIX
 *  half for why the directory asks this rather than reading its listing.
 */
static int
st_path_exists(const char *path)
{
    return st_path_attributes(path) != INVALID_FILE_ATTRIBUTES;
}

/*
 *  Rename, refusing to replace -- see the POSIX half.  Win32's rename()
 *  already refuses an existing destination with EEXIST or EACCES; the
 *  check in front of it is so that the error is EEXIST either way.
 */
static int
st_rename_noreplace(const char *from, const char *to)
{
    wchar_t    *wfrom;
    wchar_t    *wto;
    int         answer = -1;
    int         saved;

    if (st_path_exists(to)) {
        errno = EEXIST;
        return -1;
    }
    wfrom = ST_wide_from_utf8(from);
    wto   = wfrom ? ST_wide_from_utf8(to) : NULL;
    if (wto)
        answer = _wrename(wfrom, wto);
    saved = errno;
    free(wfrom);
    free(wto);
    errno = saved;
    return answer;
}

/*  Delete a file, and only a file -- see the POSIX half.  */
static int
st_file_unlink(const char *path)
{
    wchar_t    *wpath = ST_wide_from_utf8(path);
    int         answer;
    int         saved;

    if (!wpath)
        return -1;
    answer = _wunlink(wpath);
    saved = errno;
    free(wpath);
    errno = saved;
    return answer;
}

/*
 *  Rename, replacing -- see the POSIX half.  There is no changes-file lock
 *  to carry on Windows: the lock there is on `<changes file>.lock', which a
 *  condense does not move (src/main.c, hold_the_changes_file; Bugs07
 *  FILES-11), so this is the port's replacing rename.
 */
static int
st_replace_carrying_lock(const char *from, const char *to)
{
    return ST_file_replace(from, to);
}

/*
 *  Take this process's changes-file lock on `path' -- see the POSIX half
 *  (Bugs08 FILES-3).  Here the lock is `<path>.lock', taken for the life
 *  of the process by ST_file_lock_for_life, and the lock on the file the
 *  process started with is not let go: Windows keeps it until st2026
 *  ends, so a second st2026 on the image saved FROM is refused while this
 *  one runs, where POSIX admits it.  Not run on Windows; compiled with
 *  zig.
 */
/*
 *  And the locks taken here are remembered (Bugs08 FILES-7), since
 *  ST_file_lock_for_life answers 0 for a lock this process holds as for
 *  one another process holds: saveAs: one name, then another, then the
 *  first again was refused as `another st2026 writing it'.  A few are
 *  enough -- each is a save under a new name -- and past them a name is
 *  not remembered, which costs only that refusal.  Every caller holds the
 *  sources lock or runs before the interpreter starts.
 */
static char     changes_locks_taken[8][4096 + sizeof ".lock"];
static int      changes_locks_count;

static int
st_take_changes_lock(const char *path)
{
    char    lock[4096 + sizeof ".lock"];
    int     taken;
    int     i;
    int     n = snprintf(lock, sizeof lock, "%s.lock", path);

    if (n < 0 || (size_t) n >= sizeof lock) {
        errno = ENAMETOOLONG;
        return -1;
    }
    for (i = 0; i < changes_locks_count; ++i)
        if (strcmp(changes_locks_taken[i], lock) == 0)
            return 0;
    taken = ST_file_lock_for_life(lock);
    if (taken == 1) {
        if (changes_locks_count < 8)
            memcpy(changes_locks_taken[changes_locks_count++], lock,
                   (size_t) n + 1);
        return 0;
    }
    if (taken == 0)
        errno = EBUSY;
    return -1;
}

static int
st_file_truncate(int fd, int64_t end)
{
    /*  _chsize_s answers an errno_t, zero on success, not -1 on failure.  */
    return _chsize_s(fd, end) == 0 ? 0 : -1;
}

/*  The offset goes in the OVERLAPPED; nothing here touches the pointer.  */
static void
win_overlapped(OVERLAPPED *ov, int64_t off)
{
    memset(ov, 0, sizeof *ov);
    ov->Offset     = (DWORD) ((uint64_t) off & 0xFFFFFFFFu);
    ov->OffsetHigh = (DWORD) (((uint64_t) off >> 32) & 0xFFFFFFFFu);
}

static int64_t
st_file_pread(int fd, void *buf, size_t count, int64_t off)
{
    HANDLE      h = (HANDLE) _get_osfhandle(fd);
    OVERLAPPED  ov;
    DWORD       got = 0;

    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    win_overlapped(&ov, off);
    if (!ReadFile(h, buf, (DWORD) count, &got, &ov)) {
        /*  Reading at or past the end is an end, not a fault -- which is
         *  what a POSIX pread answers 0 for.  */
        DWORD   error = GetLastError();

        if (error == ERROR_HANDLE_EOF)
            return 0;
        errno = win_errno(error);
        return -1;
    }
    return (int64_t) got;
}

/*
 *  All of it or -1 with errno, as the POSIX half is (Bugs07 FILES-12), and
 *  with the reason Windows gave (Bugs08 FILES-9, the Windows item).  This
 *  said EIO for every failure of WriteFile and answered a short count
 *  as it came: a full disk or a quota was `write:, Input/output error'
 *  here where POSIX says `No space left on device'.  The rest of a short
 *  write is written, and the write that cannot place a byte fails with
 *  the reason.
 */
static int64_t
st_file_pwrite(int fd, const void *buf, size_t count, int64_t off)
{
    HANDLE      h = (HANDLE) _get_osfhandle(fd);
    const char *at = (const char *) buf;
    size_t      done = 0;

    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    while (done < count) {
        OVERLAPPED  ov;
        DWORD       put = 0;

        win_overlapped(&ov, off + (int64_t) done);
        if (!WriteFile(h, at + done, (DWORD) (count - done), &put, &ov)) {
            errno = win_errno(GetLastError());
            return -1;
        }
        if (put == 0) {
            errno = EIO;
            return -1;
        }
        done += put;
    }
    return (int64_t) done;
}

/*
 *  Append at the end the file has at the instant of the write, and answer
 *  the offset the bytes end at, or -1 (Bugs6 FILES-4).  An OVERLAPPED
 *  whose offset is all ones means "the end of the file" to WriteFile, and
 *  the write is one atomic operation, which is the O_APPEND of this side.
 *  The end is asked afterwards; another writer's append in between makes
 *  it later than ours, which the caller takes as the conservative case.
 */
static int64_t
st_file_append(int fd, const void *buf, size_t count, size_t *placed)
{
    HANDLE          h = (HANDLE) _get_osfhandle(fd);
    OVERLAPPED      ov;
    DWORD           put = 0;
    LARGE_INTEGER   size;
    BOOL            wrote;

    *placed = 0;
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    /*
     *  A short append is finished by a second append, as the POSIX half
     *  finishes one, and a failure says what Windows said (Bugs08
     *  FILES-9): EIO for all of them made a full disk `Input/output
     *  error'.
     */
    while (*placed < count) {
        memset(&ov, 0, sizeof ov);
        ov.Offset     = 0xFFFFFFFFu;
        ov.OffsetHigh = 0xFFFFFFFFu;
        put = 0;
        wrote = WriteFile(h, (const char *) buf + *placed,
                          (DWORD) (count - *placed), &put, &ov);
        *placed += (size_t) put;
        if (!wrote) {
            errno = win_errno(GetLastError());
            return -1;
        }
        if (put == 0) {
            errno = EIO;
            return -1;
        }
    }
    if (!GetFileSizeEx(h, &size)) {
        errno = win_errno(GetLastError());
        return -1;
    }
    return (int64_t) size.QuadPart;
}

/*
 *  The pattern has room for any path the callers allow, 4,096 bytes, and
 *  one longer than that is refused rather than listed as a truncated
 *  pattern -- one wrong directory, or `No such file' (Bugs08 FILES-9, the
 *  Windows item); and a failure says what Windows said, where it was
 *  ENOENT for every one.
 */
static int
st_dir_open(st_dir *d, const char *path)
{
    char        pattern[4096 + sizeof "\\*"];
    wchar_t    *wpattern;
    int         n;

    d->name = NULL;
    d->h = INVALID_HANDLE_VALUE;
    n = snprintf(pattern, sizeof pattern, "%s\\*", path);
    if (n < 0 || (size_t) n >= sizeof pattern) {
        errno = ENAMETOOLONG;
        return 0;
    }
    wpattern = ST_wide_from_utf8(pattern);
    if (!wpattern) {
        errno = ENOMEM;
        return 0;
    }
    d->h = FindFirstFileW(wpattern, &d->data);
    free(wpattern);
    if (d->h == INVALID_HANDLE_VALUE) {
        errno = win_errno(GetLastError());
        return 0;
    }
    d->pending = 1;
    return 1;
}

/*
 *  The next name as UTF-8, good until the next call or st_dir_close; NULL
 *  at the end.  NULL too if the copy cannot be made, which for a name the
 *  system handed back means memory has run out -- the same NULL readdir
 *  answers for an error on the POSIX side.
 */
static const char *
st_dir_next(st_dir *d)
{
    free(d->name);
    d->name = NULL;
    if (d->pending)
        d->pending = 0;
    else if (!FindNextFileW(d->h, &d->data))
        return NULL;
    d->name = ST_utf8_from_wide(d->data.cFileName);
    return d->name;
}

static void
st_dir_close(st_dir *d)
{
    free(d->name);
    d->name = NULL;
    if (d->h != INVALID_HANDLE_VALUE)
        FindClose(d->h);
}

#else   /*  POSIX  */

typedef struct { DIR *d; } st_dir;

/*
 *  The file layer's calls into the kernel are made outside the object
 *  memory, as the database driver's and the socket layer's are (Bugs10
 *  FILES-4; worker.h, "Blocking outside the object memory").  An open, a
 *  read or a write that waits -- a hung NFS mount, a FUSE file system, a
 *  disk that has stopped answering -- otherwise holds its worker out of
 *  every safepoint, and the first collection any other worker asks for
 *  waits for it, and every worker with it; and the stop handler only
 *  sets a flag that parked workers never read, so SIGTERM did nothing
 *  either.  Every caller passes a path or bytes it has copied into C, and
 *  builds its answer after.  errno is the call's, kept across the leave,
 *  which takes a mutex and may wait on a condition.
 */
static void
file_enter_native(void)
{
    WORKER_enter_native();
}

static void
file_leave_native(void)
{
    int     saved = errno;

    WORKER_leave_native();
    errno = saved;
}

static int
st_file_open(const char *path, int mode)
{
    int         fd;
    struct stat st;

    /*
     *  Never waiting (Bugs10 FILES-4).  An open of a FIFO for reading
     *  waits until something opens it for writing, which may be never:
     *  the read-and-write open below does not wait on Linux, but a FIFO
     *  this user may read and not write refuses it with EACCES, and the
     *  read-only fallback then blocked the worker inside open(2) -- a
     *  collection asked for meanwhile took 9,991 ms, exactly as long as
     *  the open waited, and SIGTERM could not end the server.  So the
     *  open does not wait, and what it opened is looked at before it is
     *  kept.  O_CLOEXEC because nothing this image starts should inherit
     *  its files.
     */
    file_enter_native();
    switch (mode) {
    case ST_OPEN_RDONLY:
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        break;
    case ST_OPEN_RDWR:
        fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        break;
    default:
        fd = open(path, O_RDWR | O_CREAT | O_NONBLOCK | O_CLOEXEC, 0666);
        break;
    }
    if (fd >= 0 && fstat(fd, &st) != 0) {
        int     saved = errno;

        close(fd);
        errno = saved;
        fd = -1;
    }
    file_leave_native();
    if (fd < 0)
        return -1;
    /*
     *  A FIFO or a socket is refused at once with the sentence its first
     *  read would have given, `Illegal seek': every read and write here is
     *  positioned, and neither has positions.  It used to be opened and
     *  refused a page later -- after the wait, for the FIFO above.  A
     *  device stays as it was, and keeps the waiting reads and writes the
     *  descriptor had before.
     */
    if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)) {
        close(fd);
        errno = ESPIPE;
        return -1;
    }
    {
        int     flags = fcntl(fd, F_GETFL);

        if (flags >= 0)
            (void) fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    }
    /*
     *  A directory is not a file, and POSIX will not say so until later.
     *
     *  open(2) on a directory SUCCEEDS read-only -- it is how one gets a
     *  descriptor to fstat or fdopendir -- so the image was handed a live
     *  descriptor for `doc' and did not find out until pread answered
     *  EISDIR, four frames further on:
     *
     *      PosixFile(Object)>>error:  ...  PosixFile>>read:
     *      doc read:, Is a directory
     *
     *  Windows never had the fault, because _open refuses a directory
     *  outright -- so the two platforms disagreed about where the same
     *  click failed.  Refusing here is what makes them agree, and it is the
     *  honest answer to the question this function was asked: there is no
     *  file of that name to open.  (The fstat is the one made above.)
     */
    if (S_ISDIR(st.st_mode)) {
        close(fd);
        errno = EISDIR;
        return -1;
    }
    return fd;
}

/*
 *  0, or -1 with errno (Bugs08 FILES-9, the close item).  This ignored
 *  what close answered, and close is where NFS reports a write it
 *  deferred -- a quota met, a server gone -- so a stream whose bytes
 *  never reached the server closed as if they had.  EINTR is not a
 *  failure: Linux has released the descriptor by the time close says
 *  it, and POSIX leaves its state unspecified, so retrying could close
 *  a descriptor another thread has just been given.
 */
static int
st_file_close(int fd)
{
    if (close(fd) == 0 || errno == EINTR)
        return 0;
    return -1;
}

static int
st_path_is_directory(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/*
 *  The real path of a name -- see the Windows half above for why this
 *  exists at all.  realpath(3) with a NULL second argument allocates the
 *  answer, which is the form that has no PATH_MAX in it; the result is
 *  copied into the caller's buffer and freed here, and a name that will not
 *  fit is a failure rather than a truncation, because a truncated path is a
 *  DIFFERENT path and answering one would be worse than answering none.
 */
static int
st_real_path(const char *path, char *out, size_t size)
{
    char   *resolved = realpath(path, NULL);
    size_t  n;

    if (!resolved)
        return 0;
    n = strlen(resolved);
    if (n + 1 > size) {
        free(resolved);
        return 0;
    }
    memcpy(out, resolved, n + 1);
    free(resolved);
    return 1;
}

/*
 *  Is there anything of that name?  lstat, so that a symbolic link whose
 *  target is gone still counts: readdir lists it, and a name the listing
 *  shows must not be a name this says is absent.
 *
 *  Added for Bugs5 FILES-7.  PosixFileDirectory>>find:ifAbsentDo: answered
 *  `is it there' by reading the whole listing and comparing names, and the
 *  listing leaves out dot files and, until the same fix, stopped at 4,096
 *  names -- so `Disk includesKey: ''.env''' was false for a file that
 *  `fileNamed:' then opened, and in a big directory the static file
 *  handler answered 404 for files that were there.  The file system knows;
 *  asking it is one call where the listing was a walk of every name.
 */
static int
st_path_exists(const char *path)
{
    struct stat st;

    return lstat(path, &st) == 0;
}

/*
 *  Rename `from' to `to', refusing to replace a file already called `to'
 *  (Bugs5 FILES-8).
 *
 *  FileDirectory>>rename:newName: says `Create an error if a file by the
 *  name, newName, already exists', and the Alto directory does exactly
 *  that; rename(2) replaces the destination without a word, so renaming
 *  onto a name that was taken destroyed that file.  renameat2 with
 *  RENAME_NOREPLACE makes the test and the rename one step where the
 *  kernel and the file system support it (Linux 3.15 and glibc 2.28 on);
 *  elsewhere, and on a file system that answers EINVAL to the flag, the
 *  name is looked for first.  The second way has a window between the
 *  look and the rename that the first does not, and is the best a POSIX
 *  rename offers -- macOS's renamex_np would close it there too, and is
 *  not used because nothing here has been built on a Mac since.
 */
static int
st_rename_noreplace(const char *from, const char *to)
{
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
        return 0;
    if (errno != EINVAL && errno != ENOSYS)
        return -1;
#endif
    if (st_path_exists(to)) {
        errno = EEXIST;
        return -1;
    }
    return rename(from, to);
}

/*
 *  Delete a file, and only a file (Bugs6 FILES-7).
 *
 *  This was remove(), which is unlink() for a file and rmdir() for a
 *  directory, so FileDirectory>>removeKey: -- a method about files, whose
 *  callers have just asked for one by name -- deleted an empty directory
 *  without a word.  unlink() refuses a directory (EISDIR here, EPERM on
 *  the BSDs, EACCES on Windows), and the refusal reaches the image as any
 *  other failure of command 1 does: PosixFileDirectory>>removeOld: raises
 *  with the system's reason rather than answering as though the file were
 *  gone.
 */
static int
st_file_unlink(const char *path)
{
    return unlink(path);
}

/*
 *  Rename `from' over `to', replacing it in one step, and if `to' is the
 *  changes file this process holds the lock on, hold the lock on `from'
 *  instead before it takes the name (Bugs5 FILES-9).
 *
 *  condenseChanges writes the compacted changes beside the old file and
 *  puts it in the old one's place.  The lock of Bugs4 FILES-B is an flock,
 *  and an flock belongs to the file and not to its name: the old file was
 *  unlinked and the new one renamed over the name, and the lock went on
 *  holding the unlinked file -- so a second -serve of the same image found
 *  an unlocked changes file and was admitted, where without the condense it
 *  is refused.  And unlinking first left a moment with no changes file at
 *  all, in which a second st2026 creates an empty one and locks THAT.
 *
 *  So: the new file is locked first, while it is still only the
 *  .condensing name nobody else opens; then one rename replaces the old
 *  file, so the name always names a file, and at every instant the file it
 *  names is locked by this process; and only then is the old lock let go.
 *  A lock that cannot be taken on the new file -- nothing should hold it --
 *  fails the command before anything has moved.
 */

static int
st_replace_carrying_lock(const char *from, const char *to)
{
    struct stat held;
    struct stat named;
    int         fd = -1;

    if (ST_changes_lock_fd >= 0
     && fstat(ST_changes_lock_fd, &held) == 0
     && stat(to, &named) == 0
     && held.st_dev == named.st_dev && held.st_ino == named.st_ino) {
        fd = open(from, O_RDWR);
        if (fd < 0)
            return -1;
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            int saved = errno;

            close(fd);
            errno = saved;
            return -1;
        }
    }
    /*
     *  The new file takes the permission bits of the regular file it
     *  replaces (Bugs10 FILES-11).  The file list's editor saves by writing
     *  the new text beside the file and renaming it over the old one, so a
     *  save the system refuses part way -- a full disk, a quota, a size
     *  limit -- leaves the old file whole where writing over it in place
     *  left the new text's head on the old text's tail; and a file made
     *  new has the umask's bits, so a script saved from the editor lost
     *  its execute bit and a private file became readable by others.  A
     *  chmod that fails leaves the new file as it was made, which is what
     *  every replace did before.
     */
    if (stat(to, &named) == 0 && S_ISREG(named.st_mode))
        (void)chmod(from, named.st_mode & 07777);
    if (rename(from, to) != 0) {
        int saved = errno;

        if (fd >= 0)
            close(fd);
        errno = saved;
        return -1;
    }
    if (fd >= 0) {
        close(ST_changes_lock_fd);
        ST_changes_lock_fd = fd;
    }
    return 0;
}

/*
 *  Hold this process's changes-file lock (Bugs4 FILES-B) on the file at
 *  `path' from now on, and let go of the one it held (Bugs08 FILES-3).
 *  0, or -1 with errno -- EWOULDBLOCK when another process holds it.
 *
 *  saveAs:thenQuit: -- the desktop's save under any name but `snapshot'
 *  -- copies the changes file to `<name>.changes' and makes the copy the
 *  running image's changes file, and the lock stayed on the file the
 *  process had started with.  From then on it logged every accepted
 *  method into a file it held no lock on: a second st2026 on the saved
 *  image found that file unlocked, took it, and was admitted, the two
 *  losing each other's method source -- the very thing the lock refuses
 *  -- while one on the image saved FROM, whose file nobody writes any
 *  more, was refused.  condenseChanges carries the lock across the file
 *  it replaces (st_replace_carrying_lock); this is the other place the
 *  image changes its changes file, and SystemDictionary>>copyChangesTo:
 *  sends it, through command 8 of primitive 131, before it copies
 *  anything: a file another st2026 holds is refused, and is not written
 *  over.  The file is made if it is not there -- the copy makes it next.
 *  A process that held no lock (a bootstrap, an image whose changes are
 *  kept in memory) takes one now, as the process writing the file.
 */
static int
st_take_changes_lock(const char *path)
{
    struct stat held;
    struct stat named;
    int         fd;

    if (ST_changes_lock_fd >= 0
     && fstat(ST_changes_lock_fd, &held) == 0
     && stat(path, &named) == 0
     && held.st_dev == named.st_dev && held.st_ino == named.st_ino)
        return 0;                       /*  ours already  */
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int saved = errno;

        close(fd);
        errno = saved;
        return -1;
    }
    if (ST_changes_lock_fd >= 0)
        close(ST_changes_lock_fd);
    ST_changes_lock_fd = fd;
    return 0;
}

static int64_t
st_file_size(int fd)
{
    struct stat st;

    if (fstat(fd, &st) != 0)
        return -1;
    return (int64_t) st.st_size;
}

/*  Seconds since the Unix epoch, or -1.  */
static int64_t
st_file_mtime(int fd)
{
    struct stat st;

    if (fstat(fd, &st) != 0)
        return -1;
    return (int64_t) st.st_mtime;
}

static int
st_file_truncate(int fd, int64_t end)
{
    struct stat st;

    if (ftruncate(fd, (off_t) end) == 0)
        return 0;
    /*
     *  A character device -- /dev/null, a terminal -- has no length to
     *  set and says EINVAL; a close that shortens nothing has nothing to
     *  refuse, and `(FileStream oldFileNamed: '/dev/null') nextPutAll:
     *  'abc'; close' died in endFile: (Bugs6 FILES-10).
     */
    if (errno == EINVAL && fstat(fd, &st) == 0 && !S_ISREG(st.st_mode))
        return 0;
    return -1;
}

/*
 *  All of count, or as much as there is before the end, or -1 with errno
 *  (Bugs08 FILES-9, the interrupted-read item).
 *
 *  This was one pread and its answer.  A read interrupted by a signal was
 *  `read:, Interrupted system call' in the image, and a short one in the
 *  middle of a file was taken as that page's whole length: the stream
 *  read the next page after it as if the bytes between were not there,
 *  and `contentsOfEntireFile' of a 5,000-byte file answered 4,744 bytes
 *  with no error.  A local disk does neither; NFS mounted `intr' or
 *  `soft' and FUSE do both.  So an interrupted read is asked again, and a
 *  short one is continued until the end says it is the end -- for a
 *  regular file only: a device or a /proc file that answers what it has
 *  and would block for more is answered with what it had, as before.
 */
static int64_t
st_file_pread_here(int fd, void *buf, size_t count, int64_t off)
{
    char       *at  = (char *) buf;
    size_t      got = 0;
    int         regular = -1;

    while (got < count) {
        ssize_t n = pread(fd, at + got, count - got,
                          (off_t) (off + (int64_t) got));

        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            break;
        got += (size_t) n;
        if (got < count && regular < 0) {
            struct stat st;

            regular = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
        }
        if (!regular)
            break;
    }
    return (int64_t) got;
}

/*
 *  All of it or -1 with errno.  A write to a regular file comes back short
 *  only when it met a limit part of the way -- the file-size limit, a full
 *  disk, a quota -- and the count it answers says nothing about which: the
 *  caller saw a short count and reported whatever errno held from some
 *  earlier call, or "Input/output error" (Bugs07 FILES-12).  So the rest is
 *  written, and the write that cannot place a byte fails with the reason:
 *  EFBIG (SIGXFSZ is ignored, main.c), ENOSPC, EDQUOT.  A write that does
 *  place the rest -- one cut short by a signal -- has done what was asked.
 */
static int64_t
st_file_pwrite_here(int fd, const void *buf, size_t count, int64_t off)
{
    const char *at  = (const char *) buf;
    size_t      put = 0;

    while (put < count) {
        ssize_t n = pwrite(fd, at + put, count - put, (off_t) (off + (int64_t) put));

        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        put += (size_t) n;
    }
    return (int64_t) put;
}

/*
 *  Append at the end the file has at the instant of the write, and answer
 *  the offset the bytes end at, or -1 with errno (Bugs6 FILES-4).  How
 *  many of the bytes did reach the file goes in *placed, all of them or
 *  fewer when it failed part-way: a caller keeping the rest to try again
 *  must not send the first part twice (Bugs08 FILES-1).
 *
 *  O_APPEND is set on the descriptor for the one write and taken off
 *  again.  The flag makes the kernel find the end and write there under
 *  its own lock, which is the only atomic append there is; pwrite at an
 *  offset we measured a moment ago is not one, and on Linux pwrite under
 *  O_APPEND ignores its offset anyway.  Set on OUR descriptor rather than
 *  on a second one opened by name, so that it is this file and not
 *  whatever the name means by now.  The descriptor's own offset, which
 *  nothing else here uses -- every other read and write is positioned --
 *  is left at the end of what was written, and that is the answer.
 */
static int64_t
st_file_append_here(int fd, const void *buf, size_t count, size_t *placed)
{
    int     flags = fcntl(fd, F_GETFL);
    ssize_t put;
    off_t   end = -1;

    *placed = 0;
    if (flags < 0)
        return -1;
    if (fcntl(fd, F_SETFL, flags | O_APPEND) != 0)
        return -1;
    /*
     *  The first write is asked again when a signal interrupts it before
     *  it has placed anything, as the rest below always was (Bugs08
     *  FILES-9): it raised `write:, Interrupted system call' and the
     *  stream kept bytes nothing had refused.
     */
    do
        put = write(fd, buf, count);
    while (put < 0 && errno == EINTR);
    /*
     *  A short append is finished as st_file_pwrite finishes a short write
     *  (Bugs07 FILES-12): the next write either places the rest or fails
     *  with the reason the first one stopped -- EFBIG at the file-size
     *  limit, where this said EIO.  The rest is a second append, and so not
     *  atomic with the first part; but the first part is on the disk
     *  already, and a regular file comes back short only at a limit, where
     *  the second write places nothing.
     */
    while (put >= 0 && (size_t) put < count) {
        ssize_t more = write(fd, (const char *) buf + put, count - (size_t) put);

        if (more < 0 && errno == EINTR)
            continue;
        if (more <= 0) {
            if (more == 0)
                errno = EIO;
            *placed = (size_t) put;
            put = -1;
            break;
        }
        put += more;
    }
    if (put >= 0)
        *placed = (size_t) put;
    if (put >= 0)
        end = lseek(fd, 0, SEEK_CUR);
    {
        int     saved = errno;

        (void) fcntl(fd, F_SETFL, flags);
        errno = saved;
    }
    if (put < 0 || end < 0)
        return -1;
    return (int64_t) end;
}

/*
 *  The three above, each outside the object memory (Bugs10 FILES-4; see
 *  file_enter_native).  The bytes are the caller's C buffer, never an
 *  object's body.
 */
static int64_t
st_file_pread(int fd, void *buf, size_t count, int64_t off)
{
    int64_t     got;

    file_enter_native();
    got = st_file_pread_here(fd, buf, count, off);
    file_leave_native();
    return got;
}

static int64_t
st_file_pwrite(int fd, const void *buf, size_t count, int64_t off)
{
    int64_t     put;

    file_enter_native();
    put = st_file_pwrite_here(fd, buf, count, off);
    file_leave_native();
    return put;
}

static int64_t
st_file_append(int fd, const void *buf, size_t count, size_t *placed)
{
    int64_t     end;

    file_enter_native();
    end = st_file_append_here(fd, buf, count, placed);
    file_leave_native();
    return end;
}

static int
st_dir_open(st_dir *d, const char *path)
{
    d->d = opendir(path);
    return d->d != NULL;
}

static const char *
st_dir_next(st_dir *d)
{
    struct dirent *entry = readdir(d->d);

    return entry ? entry->d_name : NULL;
}

static void
st_dir_close(st_dir *d)
{
    closedir(d->d);
}

#endif  /*  _WIN32  */

#define FILE_NAME_FIELD         1
#define POSIX_FD_FIELD          8
#define PAGE_BUFFER_FIELD       1
#define PAGE_NUMBER_FIELD       3
#define PAGE_BYTES_FIELD        4
#define POSIX_PAGE_SIZE         512
/*
 *  The highest page number a FilePage may carry: the fd_page bookkeeping
 *  below holds it in an int, and a page past that is 1 TB into the file.
 *
 *  The number used to be cast to `long' and then stored as `(int) n', so
 *  page 2^32 + 1 was page 1 to the bookkeeping -- the same narrowing as
 *  Bugs08 INTERP-1's field indices -- and `long' is 32 bits on Windows,
 *  where the cast alone did it.  A page beyond this fails its primitive.
 */
#define POSIX_MAX_PAGE          INT32_MAX

/*
 *  The errno of the last file primitive that failed ON THIS THREAD
 *  (Bugs5 FILES-10).
 *
 *  This was one static for the whole process, written by every worker's
 *  failing primitive and read back by primitive 132 a few bytecodes later
 *  -- PosixFile>>doCommand:name:page:error: fails, then asks lastError.
 *  Under -serve another worker's failure lands in between, and the error
 *  carried that worker's text: a missing file opened while six other
 *  processes opened a directory reported `Is a directory' a hundred times
 *  out of a hundred.  It was also a plain data race.  Per thread is what
 *  the socket layer and the ODBC layer already do, for the same reason:
 *  the failure a caller wants explained is the one its own call just had.
 *
 *  Per thread was not enough, and it is per Process now (Bugs10 FILES-2):
 *  see failure_note below.  A process that is preempted between the
 *  failure and the read -- a timer or a socket's semaphore making a
 *  higher process ready -- goes back on its ready list and is taken by
 *  whichever worker is free, and read that worker's errno: 48 file errors
 *  of 48,000 gave another process's reason beside three 1 ms timers on
 *  three workers.  This thread-local is only where a primitive puts the
 *  errno while it works; set_posix_errno files it under the process.
 */
static _Thread_local int    posix_errno;

/*
 *  ----------  What a failure said, per Process  ----------
 *
 *  The file layer (primitive 132) and the ODBC layer (primitive 129,
 *  commands 1 and 33) each say why a call failed through a SECOND primitive,
 *  sent a few bytecodes after the first answered nil or false.  The words
 *  were kept per worker thread, which is right only while the process
 *  stays on its thread, and it does not: a higher process made ready
 *  between the two -- the Delay timer, a socket's semaphore -- puts the
 *  running one back on its ready list at the next bytecode, and any idle
 *  worker takes it (Bugs08 SCHED-10).  It then asked ANOTHER thread, and
 *  read the words of whichever process last failed there: 129 DbErrors of
 *  15,000 named another process's table, on three workers beside three
 *  1 ms timers, and RestServer puts a DbError's text in its reply, so one
 *  client's data could be another's error (Bugs10 FILES-2).
 *
 *  So the words are filed under the process that failed, keyed by its
 *  oop, and the second primitive reads the entry of the process asking.
 *  An entry lives until that process's next call of the same layer
 *  replaces or clears it.  A process that fails and dies leaves its entry
 *  behind; the table is bounded, and when it is full the oldest-placed
 *  entry is given up, which costs a process that has failed and not yet
 *  asked -- one of 256 at once -- its words and nothing else.  An entry
 *  whose process has died and whose oop is reused could be read by the
 *  new process only if it asked why a call failed before making one.
 *
 *  A spin lock and not a mutex: it is held for a search of the table and
 *  a copy of one entry, it needs no making, and it is never held across
 *  anything that can wait.
 */
enum {
    NOTE_FILE,
    NOTE_ODBC,
    NOTE_SOCKET,                        /*  Bugs10 FILES-2, sockets  */
    NOTE_SNAPSHOT                       /*  Bugs11 FILES-4, primitive 97  */
};

#define NOTES_MAX       256
#define NOTE_TEXT_MAX   1024

typedef struct {
    st_oop  process;                    /*  ST_OOP_INVALID: a free entry  */
    int     kind;
    int     code;
    char    state[6];
    char    text[NOTE_TEXT_MAX];
} failure_note;

static failure_note     notes[NOTES_MAX];
static unsigned         notes_used;     /*  entries ever handed out  */
static unsigned         notes_victim;   /*  the next to give up when full  */
static st_atomic_int    notes_held;     /*  entries with a process  */
static st_atomic_int    notes_spin;

static void
notes_lock(void)
{
    for (;;) {
        int     expected = 0;

        if (ST_cas_strong(&notes_spin, &expected, 1))
            return;
        ST_thread_yield();
    }
}

static void
notes_unlock(void)
{
    ST_store_release(&notes_spin, 0);
}

/*  Under the lock.  */
static failure_note *
note_of(st_oop process, int kind)
{
    unsigned    i;

    for (i = 0; i < notes_used; ++i)
        if (notes[i].process == process && notes[i].kind == kind)
            return &notes[i];
    return NULL;
}

/*
 *  File what the running process's call of the layer `kind' said.  Not
 *  from inside a native region: the process is asked of the scheduler.
 */
static void
note_failure(int kind, int code, const char *text, const char *state)
{
    st_oop          process = SCHED_active_process();
    failure_note   *n;

    notes_lock();
    n = note_of(process, kind);
    if (!n) {
        unsigned    i;

        for (i = 0; i < notes_used && !n; ++i)
            if (notes[i].process == ST_OOP_INVALID)
                n = &notes[i];
        if (!n && notes_used < NOTES_MAX)
            n = &notes[notes_used++];
        if (n)
            ST_fetch_add_acq_rel(&notes_held, 1);
        else
            n = &notes[notes_victim++ % NOTES_MAX];
    }
    n->process = process;
    n->kind    = kind;
    n->code    = code;
    snprintf(n->text, sizeof n->text, "%s", text ? text : "");
    snprintf(n->state, sizeof n->state, "%s", state ? state : "");
    notes_unlock();
}

/*  The running process's call of `kind' succeeded: it has nothing to say. */
static void
note_success(int kind)
{
    st_oop          process;
    failure_note   *n;

    if (ST_load_acquire(&notes_held) == 0)
        return;
    process = SCHED_active_process();
    notes_lock();
    n = note_of(process, kind);
    if (n) {
        n->process = ST_OOP_INVALID;
        ST_fetch_sub_acq_rel(&notes_held, 1);
    }
    notes_unlock();
}

/*
 *  A copy of what the running process's last call of `kind' said, into
 *  `out'; 0 when it said nothing (out is then cleared).
 */
static int
note_recall(int kind, failure_note *out)
{
    st_oop          process = SCHED_active_process();
    failure_note   *n;
    int             found = 0;

    memset(out, 0, sizeof *out);
    notes_lock();
    n = note_of(process, kind);
    if (n) {
        *out  = *n;
        found = 1;
    }
    notes_unlock();
    return found;
}

/*
 *  A file primitive's failure: the errno for this thread's primitive and
 *  for the process's primitive 132 (Bugs10 FILES-2).
 */
static void
set_posix_errno(int code)
{
    posix_errno = code;
    note_failure(NOTE_FILE, code, NULL, NULL);
}

/*  See prim.h, and st_replace_carrying_lock.  Never set on Windows.  */
int ST_changes_lock_fd = -1;

/*  See prim.h.  */
int
ST_replace_changes_file(const char *from, const char *to)
{
    return st_replace_carrying_lock(from, to);
}

/*  See prim.h.  */
int
ST_take_changes_lock(const char *path)
{
    return st_take_changes_lock(path);
}

/*
 *  Which descriptors are OURS, in THIS process.
 *
 *  A File keeps its descriptor in an instance variable, as a SmallInteger,
 *  and an instance variable is part of the object memory -- so a snapshot
 *  writes it out and -run reads it back into a process where that number
 *  means something else entirely.  The changes file came back holding fd 3
 *  and writing to it answered `Illegal seek', which is what you get for
 *  seeking on whatever fd 3 happens to be next time.
 *
 *  So a descriptor is only believed if this process opened it.  A fresh
 *  process has none marked, every descriptor an image carries is therefore
 *  stale, and the file is reopened by name the first time it is used.  This
 *  is the VM's half of what 1983 called external references: the image
 *  cannot be expected to know its file handles died.
 */
/*
 *  Sixty-four thousand descriptors, up from 4,096: the layer vouches for a
 *  descriptor by number, and a server that had four thousand connections
 *  open was handed numbers past the table and told "Too many open files"
 *  for every file it opened, under a limit of half a million (Bugs6
 *  FILES-10).  Six words a descriptor; a megabyte and a half in all.
 */
#define POSIX_MAX_FD    65536
/*  A path buffer: PATH_MAX where the OS says, 4,096 where it does not.  */
#ifdef PATH_MAX
#define ST_PATH_BUFFER  (PATH_MAX > 4096 ? PATH_MAX : 4096)
#else
#define ST_PATH_BUFFER  4096
#endif
/*
 *  Atomic, not because two workers ever own one descriptor -- the kernel
 *  hands each number out once -- but because the number comes back: a
 *  worker closing descriptor 5 clears its byte, the kernel gives 5 to the
 *  next open on another worker, and that worker sets the same byte with
 *  nothing but the kernel's ordering between the two.  ThreadSanitizer
 *  cannot see that ordering and reported it, correctly, as a race; the
 *  atomic says what the ordering already guaranteed.
 */
static st_atomic_int    fd_is_ours[POSIX_MAX_FD];

/*
 *  And WHICH FILE opened each of them (Bugs6 FILES-2).
 *
 *  fd_is_ours says that some File of this process opened descriptor N; it
 *  does not say which, and a number is not an identity.  A File saved with
 *  6 in its fd field -- a `Disk findKey:' File that was asked its size,
 *  which opens on demand and caches the descriptor, and which nothing
 *  registers or closes -- came back from the snapshot still holding 6, and
 *  the moment the new life had opened six files, fd_is_ours[6] was set and
 *  the stale number was believed: every page the old File read came from
 *  whatever file held 6 now, and every page it wrote went there.  The
 *  manual's promise that a resumed image reopens by name was kept only
 *  until the sixth open.
 *
 *  So the mark is the oop of the File that did the opening, and a
 *  descriptor is believed only when the File asking is the File that
 *  opened it.  Oops are stable in both object memories -- each is an index
 *  into an object table, and the collector moves bodies, not entries -- so
 *  the comparison means what it says.  A stale File fails it, its
 *  descriptor is treated as from another life, and posix_fd_for reopens it
 *  by name and records the new descriptor as its own.  The mark cannot be
 *  passed on: a File that dies without closing leaves its descriptor
 *  marked with a dead oop, and an object later made at that oop starts
 *  with nil in its fd field, so nothing can present the number again.
 *  Atomic for the reason fd_is_ours is, and 64 bits because an oop is.
 */
static st_atomic_i64    fd_owner[POSIX_MAX_FD];

/*
 *  Where each of our descriptors' FILE ENDS, as far as the stream on it
 *  knows (Bugs6 FILES-4).
 *
 *  A FileStream is a 512-byte page and a position in it, and 1983 wrote it
 *  for one writer per file: a write puts the whole page back at the page's
 *  offset, and close in the default mode truncates the file at the
 *  stream's position.  Two streams on one file -- two request handlers
 *  logging through streams of their own, or one stream kept open while
 *  anything else appends -- therefore overwrote and cut off each other's
 *  bytes, and nothing was reported: eight workers each opening, setToEnd,
 *  writing one line and closing, fifty times, left eighty of four hundred
 *  lines.  Nothing was shared between them; each did exactly what chapter
 *  14 of the manual shows.
 *
 *  An append has to go where the file ends NOW, in one write, and a close
 *  has to leave another writer's appends alone.  The stream cannot say
 *  which bytes of its page are new, but this table can: for each
 *  descriptor it keeps which page was last read or written through it and
 *  how many bytes of that page were on the disk at the time (fd_page,
 *  fd_page_bytes), and where the file ended by the stream's own account
 *  (fd_believed) -- set from the kernel at open and at every size query
 *  and short read, and advanced by the stream's own writes.  A write that
 *  puts MORE bytes on the page than were there, starting exactly where the
 *  stream believes the file ends, is an append: the bytes that were there
 *  are put back at their offset as before, and the new ones are written at
 *  the kernel's end with O_APPEND (st_file_append), which is atomic, so
 *  they land after everything other writers have put there and are never
 *  put on top of it.  A truncate is refused, silently, when the file is
 *  not the length this stream believes it is, because the difference is
 *  another writer's work; a single writer's file is always the length it
 *  believes, and is shortened as before.
 *
 *  WHEN AN APPEND LANDS PAST WHERE THE STREAM THOUGHT THE END WAS, the
 *  stream's page coordinates are no longer the file's: its page N now has
 *  bytes at two places on the disk.  That is fd_relocated, and while it is
 *  set only the bytes of the page that are still at the page's offset
 *  (fd_relocated_bytes) are ever put back there, further new bytes keep
 *  being appended, a page beyond the stream's own end is answered empty
 *  rather than read -- what is there belongs to someone else -- and
 *  nothing is truncated.  The next read of a page, or the next size query
 *  (which FileStream>>setToEnd makes before it re-reads the last page),
 *  puts the stream back into the file's coordinates and clears it.  What
 *  this guarantees, and what it does not, is written down in the manual's
 *  streams chapter: appends through setToEnd are safe between any number
 *  of writers, each flush or close arriving whole with the pages turned
 *  before it (fd_held, Bugs07 FILES-8); editing one file in place through
 *  two streams is not.
 *
 *  Atomic for the reason fd_is_ours is: the number comes back, and the
 *  worker that reset these for a new open is not the worker that last
 *  wrote them for the old one.
 */
static st_atomic_int    fd_page[POSIX_MAX_FD];
static st_atomic_int    fd_page_bytes[POSIX_MAX_FD];
static st_atomic_i64    fd_believed[POSIX_MAX_FD];
static st_atomic_int    fd_relocated[POSIX_MAX_FD];
static st_atomic_int    fd_relocated_bytes[POSIX_MAX_FD];

/*
 *  Whether the end the stream believes in is one its own write made, and
 *  nothing read or measured since has said otherwise (Bugs08 FILES-10).
 *
 *  A stream whose write ended exactly on a page boundary -- a logger that
 *  flushes each record, one flush in 512 for lines of any length -- turns
 *  to the next page on its next write, and the page it turns to is read.
 *  While the stream had the file to itself that read found nothing, the
 *  page was new, and the write went to the kernel's end.  But by then
 *  another writer may have appended there, and the stream took those bytes
 *  as its page, its position at the page's start: the new text was copied
 *  over them in the buffer, and the flush put back the first of them --
 *  `known' was the other writer's count -- at the page's offset, over the
 *  other writer's bytes, and appended the rest.  The other writer's bytes
 *  were gone and the file short by as many, without a word.  A relocated
 *  stream is answered an empty page there (see fd_relocated), which is why
 *  eight busy workers never showed it: only a stream still in step with
 *  the file did.
 *
 *  So a page at or past an end this stream's own write made is answered
 *  empty, as for a relocated stream: what is there, if anything, is
 *  another writer's, and what this stream writes next is new and is
 *  appended.  A stream that has only read -- one following a log as it
 *  grows -- never sets it, and still reads what was appended; a read or a
 *  size query that moves the believed end clears it, since the end is
 *  then the disk's word and not the stream's.
 */
static st_atomic_int    fd_end_ours[POSIX_MAX_FD];

/*
 *  Which of our descriptors were opened READ-ONLY because the file could
 *  not be opened for writing (Bugs3 B58).
 *
 *  1983 opens every old file for reading and writing; a file this process
 *  may only read -- /etc/hostname, say -- is still worth opening, so the
 *  open falls back to O_RDONLY and the file works for reading.  What was
 *  wrong was that nothing was told: the stream's default mode is
 *  readWriteShorten, close flushes, and the flush was `write:, Bad file
 *  descriptor' on a file nobody had written to.  The fallback is now
 *  recorded here, per descriptor, and command 7 of primitive 130 answers
 *  it, so File>>asFileStream in lib/Files-Fixes can open the stream
 *  read-only from the start: no flush at close, and a write is refused
 *  with `no writing allowed' where it is attempted.  Atomic for the
 *  reason fd_is_ours is.
 */
static st_atomic_int    fd_read_only[POSIX_MAX_FD];

/*
 *  New bytes a stream has turned a page on, kept back to go out with the
 *  rest of what it is writing in ONE append (Bugs07 FILES-8).
 *
 *  An append is atomic only as one write.  The chapter on streams shows
 *  any number of processes logging to one file through streams of their
 *  own -- `log setToEnd; nextPutAll: line; cr; close' -- and each page a
 *  stream writes past the end went to the kernel's end as one O_APPEND
 *  write, which kept every such page whole.  But a line is not a page.  A
 *  line that crosses a 512-byte boundary of its stream's last page went
 *  out as TWO writes: the head when nextPutAll: filled the page and turned
 *  it, the tail at close.  Another worker's whole line landed between
 *  them, so one line in twenty-five to fifty of a busy server's log was
 *  cut in two by somebody else's -- eight workers writing sixty lines each
 *  tore nineteen of the four hundred and eighty -- and the head was parted
 *  from its own carriage return, so grep and every log shipper saw two
 *  broken lines.  Nothing was lost; the bytes were interleaved.
 *
 *  So a page the stream is TURNING -- FileStream>>read: leaving a page for
 *  the one after it, which is what nextPutAll: and nextPut: do when a page
 *  fills, and is command 8 below rather than 1 -- does not send its new
 *  bytes.  They are kept here, and the next write through the descriptor
 *  that is not another such turn (the flush or close that ends the line,
 *  or a page put back somewhere else) sends them in front of its own new
 *  bytes, all in one append.  Any other command on the descriptor -- a
 *  read, a size, a truncate, a close -- sends them first, so nothing this
 *  stream asks of the file afterwards sees the file without them, and so
 *  do the end of the process (posix_release_all_held, by atexit) and a
 *  snapshot (FileStream>>release flushes).  What changes for a writer is
 *  only WHEN a turned page reaches the disk: at the flush or close, which
 *  is what the manual already promises, not a page at a time before it.
 *
 *  At most POSIX_HELD_MAX bytes are kept for a descriptor: a turn that
 *  would keep more sends them all at once, there and then.  A stream
 *  writing a large file therefore writes it in 64K appends rather than
 *  512-byte ones, and a line longer than 64K is the only one that can
 *  still be parted from its neighbours -- it was never one write anyway.
 *
 *  Each slot is owned by whoever has taken it out with an exchange: the
 *  worker running the stream while it adds to the bytes or sends them,
 *  or the exit handler.  A stream is used by one process at a time (the
 *  manual says to share one only under a lock), so the exchange is there
 *  for the exit handler and for the reason fd_is_ours is atomic: the
 *  number comes back, to a stream on another worker.  `page' and
 *  `at_offset' say which page the last kept bytes belong to and how many
 *  of that page's bytes are at its own offset, for fd_relocated when the
 *  kept bytes land somewhere other than where the stream thinks.
 */
#define POSIX_HELD_MAX  (64 * 1024)

typedef struct {
    uint32_t    len;
    uint32_t    room;
    int         page;
    int         at_offset;
    char        bytes[];
} posix_held_bytes;

static st_atomic_ptr    fd_held[POSIX_MAX_FD];
static st_atomic_int    held_exit_handler;

static void posix_release_all_held(void);

/*  The bytes kept for fd, taken out of the table; NULL when there are none.  */
static posix_held_bytes *
posix_take_held(int fd)
{
    if (ST_load_relaxed(&fd_held[fd]) == 0)
        return NULL;
    return (posix_held_bytes *) ST_exchange_acq_rel(&fd_held[fd],
                                                    (uintptr_t) 0);
}

/*  How many bytes are kept for fd.  Only the stream's own worker asks.  */
static uint32_t
posix_held_length(int fd)
{
    posix_held_bytes   *held = (posix_held_bytes *)
                               ST_load_acquire(&fd_held[fd]);

    return held ? held->len : 0;
}

/*
 *  Keep count more bytes for fd, after what is kept already, as bytes of
 *  page `page' of which at_offset are at the page's own offset.  0, or -1
 *  when there is no memory for them (nothing is lost: what was kept stays
 *  kept, and the caller writes these itself).
 */
static int
posix_hold(int fd, const char *bytes, uint32_t count, int page, int at_offset)
{
    posix_held_bytes   *held = posix_take_held(fd);
    uint32_t            len  = held ? held->len : 0;

    if (held == NULL || held->room - len < count) {
        uint32_t            room = held ? held->room : 0;
        posix_held_bytes   *grown;

        while (room < len + count)
            room = room ? room * 2 : 4 * POSIX_PAGE_SIZE;
        grown = (posix_held_bytes *) realloc(held, sizeof *held + room);
        if (grown == NULL) {
            if (held != NULL)
                ST_store_release(&fd_held[fd], (uintptr_t) held);
            return -1;
        }
        held = grown;
        held->len  = len;
        held->room = room;
    }
    memcpy(held->bytes + len, bytes, count);
    held->len       = len + count;
    held->page      = page;
    held->at_offset = at_offset;
    ST_store_release(&fd_held[fd], (uintptr_t) held);
    {
        int     expected = 0;

        if (ST_load_relaxed(&held_exit_handler) == 0
         && ST_cas_strong(&held_exit_handler, &expected, 1))
            atexit(posix_release_all_held);
    }
    return 0;
}

/*
 *  Send fd's kept bytes to the kernel's end in one write.  Answers where
 *  they end, as st_file_append does; 0 when nothing was kept; -1 with
 *  errno when the write failed.  `page' and `at_offset', when given, are
 *  set to what posix_hold was told with the last of the bytes.
 *
 *  A write that failed KEEPS what did not reach the file (Bugs08
 *  FILES-1).  It dropped them, to report the failure once: and then the
 *  stream, which counts kept bytes as written, went on as though they
 *  were on the disk.  Its next close -- the retry after space was freed,
 *  an ensure: after a failed flush, the flush every stream gets at quit
 *  -- sent only its last page, to the kernel's end, where the dropped
 *  bytes should have begun, and answered success over a file short by up
 *  to 64K with its tail at the wrong offset.  Kept, they go out with the
 *  next command on the descriptor, which fails again while the cause
 *  lasts and puts them where they belong once it does not; what was
 *  placed before the write stopped -- the file-size limit or a quota
 *  meets an append part-way -- is not sent a second time.
 */
static int64_t
posix_release_held(int fd, int *page, int *at_offset)
{
    posix_held_bytes   *held = posix_take_held(fd);
    int64_t             landing;
    size_t              placed = 0;
    int                 saved;

    if (held == NULL)
        return 0;
    if (held->len == 0) {
        free(held);
        return 0;
    }
    landing = st_file_append(fd, held->bytes, held->len, &placed);
    saved = errno;
    if (page != NULL)
        *page = held->page;
    if (at_offset != NULL)
        *at_offset = held->at_offset;
    if (landing < 0 && placed < held->len) {
        memmove(held->bytes, held->bytes + placed, held->len - placed);
        held->len -= (uint32_t) placed;
        ST_store_release(&fd_held[fd], (uintptr_t) held);
    } else
        free(held);
    errno = saved;
    return landing;
}

/*  Throw away what is kept for fd: its descriptor is gone.  */
static void
posix_drop_held(int fd)
{
    free(posix_take_held(fd));
}

/*
 *  Send fd's kept bytes before a command that is not a write of the
 *  stream's (Bugs07 FILES-8), and say so to fd_relocated if they landed
 *  past where the stream believes its file ends, exactly as the write
 *  that kept them would have.  0, or -1 with posix_errno.
 */
static int
posix_settle_held(int fd)
{
    int64_t     believed = ST_load_relaxed(&fd_believed[fd]);
    int         page = 0;
    int         at_offset = 0;
    int64_t     landing = posix_release_held(fd, &page, &at_offset);

    if (landing < 0) {
        set_posix_errno(errno);
        return -1;
    }
    if (landing > 0 && landing != believed
     && !ST_load_relaxed(&fd_relocated[fd])) {
        ST_store_relaxed(&fd_relocated[fd], 1);
        ST_store_relaxed(&fd_relocated_bytes[fd],
                         ST_load_relaxed(&fd_page[fd]) == page ? at_offset : 0);
    }
    return 0;
}

/*
 *  At the end of the process, whatever is still kept goes out: a stream
 *  that was never closed has lost only its last page, as it always did,
 *  and not every page it turned.  Registered by the first posix_hold.
 */
static void
posix_release_all_held(void)
{
    int     fd;

    for (fd = 0; fd < POSIX_MAX_FD; ++fd)
        if (ST_load_relaxed(&fd_held[fd]) != 0)
            (void) posix_release_held(fd, NULL, NULL);
}

/*  A Smalltalk String from C, and the reverse.  */
static st_oop
string_from_c(const char *text, size_t n)
{
    st_oop      s = OM_instantiate_bytes(ST_CLASS_STRING, (uint32_t) n);
    size_t      i;

    if (!OM_is_present(s))
        return ST_OOP_INVALID;
    for (i = 0; i < n; ++i)
        OM_store_byte((uint32_t) i, s, (uint8_t) text[i]);
    return s;
}

/*
 *  A Smalltalk byte object as a C string, or refused.
 *
 *  Refused when it contains a NUL, and that is the whole of Bugs4 PRIM-4.
 *  Smalltalk Strings carry a length; C strings end at the first zero byte.
 *  Copying all the bytes and appending a terminator, as this used to do,
 *  hands open(2) or connect(2) or getenv(3) a name that STOPS at the
 *  interior NUL -- so `FileStream fileNamed: (\'AAA\', nulChar asString,
 *  \'BBB\')' answered a stream and wrote a file called AAA, and the caller
 *  was told nothing.  Every argument that reaches the outside world through
 *  a C string has the same shape: a path, a host name, an environment
 *  variable's name, a connection string.  Silently operating on a prefix of
 *  what was asked for is the worst of the three possible answers -- the
 *  other two being the whole name, which C cannot express, and a refusal.
 *
 *  A refusal it is.  Returning zero fails the primitive, and every caller
 *  here already treats that as failure and falls back to the image, where
 *  the file or socket error is raised in Smalltalk and can be handled;
 *  nothing is silently renamed and nothing crashes.
 */
static int
c_from_string(st_oop s, char *out, size_t max)
{
    uint32_t    n;
    uint32_t    i;

    if (!OM_is_object(s) || OM_pointer_bit(s)) {
        set_posix_errno(EINVAL);
        return 0;
    }
    n = OM_fetch_byte_length(s);
    /*
     *  Said as the OS would say it.  The buffers are PATH_MAX now; a name
     *  that does not fit even so is "File name too long", not "Invalid
     *  argument" -- which is what every name between 1,024 and 4,095
     *  bytes got when the buffers were 1,024 (Bugs6 FILES-10).
     */
    if (n >= max) {
        set_posix_errno(ENAMETOOLONG);
        return 0;
    }
    for (i = 0; i < n; ++i) {
        uint8_t     byte = OM_fetch_byte(i, s);

        if (byte == 0) {
            set_posix_errno(EINVAL);
            return 0;
        }
        out[i] = (char) byte;
    }
    out[n] = '\0';
    return 1;
}

/*
 *  The file's descriptor, kept as a SmallInteger in the fd field.  A file
 *  that was never opened has nil there, which is not an error: close sends
 *  here with fd nil and expects to be told so.
 */
static int
posix_fd_of(st_oop file)
{
    st_oop  fd;

    if (!OM_is_object(file) || !OM_pointer_bit(file)
     || OM_fetch_word_length(file) <= POSIX_FD_FIELD)
        return -1;
    fd = OM_fetch_pointer(POSIX_FD_FIELD, file);
    if (!OM_is_int(fd))
        return -1;
    {
        st_int  n = OM_int_value(fd);     /*  not long: 32 bits on Windows  */

        if (n < 0 || n >= POSIX_MAX_FD || !ST_load_relaxed(&fd_is_ours[n]))
            return -1;                  /*  not ours: from another life  */
        if (ST_load_relaxed(&fd_owner[n]) != (int64_t) file)
            return -1;                  /*  ours, but not this File's: the
                                            same, see fd_owner  */
        return (int) n;
    }
}

/*
 *  Forget a descriptor the File holds and the VM does not honour, so that
 *  a close leaves the field nil whether the number was ours or stale.
 */
static void
posix_forget(st_oop file)
{
    if (OM_is_object(file) && OM_pointer_bit(file)
     && OM_fetch_word_length(file) > POSIX_FD_FIELD
     && OM_is_int(OM_fetch_pointer(POSIX_FD_FIELD, file)))
        OM_store_pointer(POSIX_FD_FIELD, file, ST_NIL);
}

/*
 *  Remember, or forget, a descriptor of our own: whose it is, and that the
 *  stream on it has seen none of the file yet beyond its length.
 */
static int
posix_own(int fd, st_oop file)
{
    int64_t     size;

    if (fd < 0)
        return fd;
    if (fd >= POSIX_MAX_FD) {           /*  further than we can vouch for  */
        (void) st_file_close(fd);
        set_posix_errno(EMFILE);
        return -1;
    }
    size = st_file_size(fd);
    ST_store_relaxed(&fd_owner[fd], (int64_t) file);
    ST_store_relaxed(&fd_page[fd], 0);
    ST_store_relaxed(&fd_page_bytes[fd], 0);
    ST_store_relaxed(&fd_believed[fd], size < 0 ? 0 : size);
    ST_store_relaxed(&fd_relocated[fd], 0);
    ST_store_relaxed(&fd_relocated_bytes[fd], 0);
    ST_store_relaxed(&fd_end_ours[fd], 0);
    /*
     *  Nothing kept from a descriptor of this number that went without a
     *  close of ours -- every close of ours sends what was kept (Bugs07
     *  FILES-8) -- belongs to this file, and none is written to it.
     */
    free(posix_take_held(fd));
    ST_store_relaxed(&fd_is_ours[fd], 1);
    ST_store_relaxed(&fd_read_only[fd], 0);     /*  a fresh open: not yet  */
    return fd;
}

/*
 *  Where the file ends by the disk's word: an end other than the one the
 *  stream believes is not its own any more (fd_end_ours, Bugs08 FILES-10).
 */
static void
posix_note_end(int fd, int64_t end)
{
    if (ST_load_relaxed(&fd_believed[fd]) != end)
        ST_store_relaxed(&fd_end_ours[fd], 0);
    ST_store_relaxed(&fd_believed[fd], end);
}

/*
 *  A page was read through fd, or the file's length was asked: the stream
 *  is in the file's coordinates again for that page.  A short read says
 *  exactly where the file ends; a full one says only that it reaches past
 *  this page.  A read that found NO page -- past the end, which is how a
 *  stream looks for its end and how atEnd turns the last page -- says
 *  nothing about the page the stream still holds, and is not noted: a
 *  reader of a 13-byte file that asked for page two and then wrote two
 *  bytes at the front and closed would otherwise have had its truncate
 *  refused, the file being 13 bytes and not the 512 the note would claim.
 */
static void
posix_note_read(int fd, st_int n, uint32_t bytes, int64_t got)
{
    if (got == 0 && n > 1)
        return;
    ST_store_relaxed(&fd_page[fd], (int) n);
    ST_store_relaxed(&fd_page_bytes[fd], (int) bytes);
    ST_store_relaxed(&fd_relocated[fd], 0);
    ST_store_relaxed(&fd_relocated_bytes[fd], 0);
    if (got < POSIX_PAGE_SIZE)
        posix_note_end(fd, (int64_t) (n - 1) * POSIX_PAGE_SIZE + got);
    else if (ST_load_relaxed(&fd_believed[fd]) < (int64_t) n * POSIX_PAGE_SIZE)
        posix_note_end(fd, (int64_t) n * POSIX_PAGE_SIZE);
}

static void
posix_note_size(int fd, int64_t size)
{
    posix_note_end(fd, size);
    ST_store_relaxed(&fd_relocated[fd], 0);
    ST_store_relaxed(&fd_relocated_bytes[fd], 0);
}

static void
posix_disown(int fd)
{
    if (fd >= 0 && fd < POSIX_MAX_FD)
        ST_store_relaxed(&fd_is_ours[fd], 0);
}

/*
 *  A descriptor for this file, opening it if nobody has yet.
 *
 *  1983 does not open before it asks.  Disk findKey: answers a File that has
 *  never been opened, and File>>size then goes straight to
 *  findLastPageNumber, which asks sizeOnDisk and does arithmetic on the
 *  answer.  Answering false there -- "no descriptor" -- means `false + 511',
 *  a doesNotUnderstand whose reporting is far more expensive than the
 *  question, which is why a one-page file took more than two hundred million
 *  bytecodes to fail to measure.
 *
 *  A file's size and contents are properties of its NAME, so the name is
 *  enough to answer with.  Opening on demand and caching the descriptor
 *  keeps every path working whether or not the image opened first.
 */
static int
posix_fd_for(st_oop file, int for_writing)
{
    int     fd = posix_fd_of(file);
    int     read_only = 0;
    char    path[ST_PATH_BUFFER];

    if (fd >= 0)
        return fd;
    if (!OM_is_object(file) || !OM_pointer_bit(file)
     || OM_fetch_word_length(file) <= POSIX_FD_FIELD)
        return -1;
    if (!c_from_string(OM_fetch_pointer(FILE_NAME_FIELD, file),
                       path, sizeof path))
        return -1;
    fd = st_file_open(path, for_writing ? ST_OPEN_RDWR_CREATE : ST_OPEN_RDWR);
    if (fd < 0 && !for_writing) {
        int first = errno;                        /*  see command 4  */

        fd = st_file_open(path, ST_OPEN_RDONLY);  /*  readable is enough  */
        read_only = fd >= 0;                      /*  and is all it is  */
        if (fd < 0 && errno != ESPIPE)          /*  a FIFO: its own reason  */
            errno = first;
    }
    if (fd < 0) {
        set_posix_errno(errno);
        return -1;
    }
    if (posix_own(fd, file) < 0)
        return -1;
    if (read_only)
        ST_store_relaxed(&fd_read_only[fd], 1);
    OM_store_pointer(POSIX_FD_FIELD, file, OM_int_oop((st_int) fd));
    return fd;
}

/*
 *  primitive 130 -- PosixFile>>doPrimCommand:name:page:
 *
 *  The commands are the ones PosixFile sends: 0 read, 1 write, 2 truncate,
 *  3 size, 4 open, 5 close.  Answering false is how a command reports
 *  failure -- doCommand:name:page:error: tests for it and only then raises
 *  an error -- so a read past the end answers false and read: answers nil,
 *  which is exactly how a stream finds the end of a file.
 *
 *  6 is this system's: the time the file was last modified, in seconds on
 *  the Smalltalk epoch so that it compares with what primitive 98 answers.
 *  A server that loads a service from a Tonel file on first use reloads it
 *  when the file changes, and "has it changed" is this number.
 *
 *  8 is this system's too: 1's write, of a page the stream is turning for
 *  the page after it, whose new bytes at the end of the file are kept to
 *  go out with the next write in one append (fd_held, Bugs07 FILES-8).
 */
static int
primitive_file_command(void)
{
    st_oop      page = ST_stack_value(0);
    st_oop      name = ST_stack_value(1);
    st_oop      cmd  = ST_stack_value(2);
    st_oop      file = ST_stack_value(3);
    st_int      command;
    int         fd;
    st_oop      answer = ST_FALSE;

    if (!OM_is_int(cmd))
        return 0;
    command = OM_int_value(cmd);
    fd = (command == 1 || command == 2 || command == 8) ? posix_fd_for(file, 1)
       : (command == 0 || command == 3 || command == 6) ? posix_fd_for(file, 0)
       : posix_fd_of(file);
    /*
     *  Bytes a page turn kept back go to the file before anything else is
     *  done with it (Bugs07 FILES-8): a read, a size or a truncate must
     *  see them, and a close must not leave them behind.  The writes, 1
     *  and 8, send them themselves, with their own new bytes.  A failure
     *  is reported by the command it fell to: a read fails the primitive,
     *  which is how read: raises with errno; the others answer false,
     *  except close, which closes all the same.
     */
    if (fd >= 0 && command != 1 && command != 8 && command != 7
     && posix_settle_held(fd) != 0) {
        if (command == 0)
            return 0;
        if (command == 5) {
            /*
             *  What could not be sent stays kept (Bugs08 FILES-1) -- but
             *  not past the descriptor it was kept for: the number goes
             *  to the next open, and the exit handler would write the
             *  bytes into whatever that is.
             */
            (void) st_file_close(fd);
            posix_drop_held(fd);
            posix_disown(fd);
            posix_forget(file);
        }
        ST_pop_n(4);
        ST_push(ST_FALSE);
        return 1;
    }

    switch (command) {
    case 4: {                                   /*  open  */
        char    path[ST_PATH_BUFFER];

        /*
         *  A name C cannot carry -- longer than the buffer, or holding a
         *  NUL, which c_from_string now refuses rather than truncating
         *  (Bugs4 PRIM-4) -- is answered FALSE rather than failing the
         *  primitive.  False is this primitive's own way of saying a
         *  command did not work, and doCommand:name:page:error: turns it
         *  into `open:' with the last error attached; failing instead ran
         *  off the end of doPrimCommand:, which has no fallback body and so
         *  answered the receiver, and the caller's `ifFalse:' then raised
         *  NonBooleanReceiver naming the path.  The refusal is right; the
         *  way it was reported was not.
         */
        if (!c_from_string(name, path, sizeof path)) {
            answer = ST_FALSE;      /*  posix_errno says why  */
            break;
        }
        /*
         *  CREATING, because by the time the image opens a file it has
         *  already decided the file should exist: FileStream newFileNamed:
         *  and the snapshot writer both reach here through findOrAddKey:,
         *  and a reader has asked includesKey: first.  Refusing to create
         *  meant `snapshot.im open: No such file or directory' -- the file
         *  being made could never be made.
         */
        int     read_only = 0;

        fd = st_file_open(path, ST_OPEN_RDWR_CREATE);
        /*
         *  And a failed fallback reports the first open's reason (Bugs08
         *  FILES-2).  The open that creates fails for the real one --
         *  EACCES in a directory this process cannot write, ENOSPC or
         *  EDQUOT, EROFS -- and the open for reading then fails with
         *  ENOENT, the file never having been made; that errno was the one
         *  kept, so the image said `open:, No such file or directory' for a
         *  name whose directory is there, sending the user after a missing
         *  path when the fault was a permission or a full disk.  For a file
         *  that is there and cannot be opened at all both fail alike.
         *
         *  Except a FIFO or a socket, whose own reason is the true one
         *  (Bugs10 FILES-4): one this user may read and not write fails the
         *  first open with EACCES, and `Permission denied' would send the
         *  user after a mode that is not the problem.
         */
        if (fd < 0) {
            int first = errno;

            fd = st_file_open(path, ST_OPEN_RDONLY);  /*  readable is enough  */
            read_only = fd >= 0;
            if (fd < 0 && errno != ESPIPE)
                errno = first;
        }
        if (fd < 0 || posix_own(fd, file) < 0) {
            if (fd >= 0)
                answer = ST_FALSE;
            else
                set_posix_errno(errno);
            answer = ST_FALSE;
            break;
        }
        /*  Remembered for command 7; see fd_read_only.  */
        if (read_only)
            ST_store_relaxed(&fd_read_only[fd], 1);
        OM_store_pointer(POSIX_FD_FIELD, file, OM_int_oop((st_int) fd));
        answer = ST_TRUE;
        break;
    }
    case 5: {                                   /*  close  */
        int     closed = 0;

        /*
         *  A close that fails has still let the descriptor go, on every
         *  system this runs on, so the bookkeeping is the same either way
         *  and the failure is only reported: false, with errno for the
         *  image's `close:, Input/output error' (Bugs08 FILES-9).
         */
        if (fd >= 0) {
            closed = st_file_close(fd);
            if (closed != 0)
                set_posix_errno(errno);
            posix_disown(fd);
        }
        posix_forget(file);     /*  a stale number too (Bugs6 FILES-2)  */
        answer = closed == 0 ? ST_TRUE : ST_FALSE;
        break;
    }
    /*
     *  7: was this file opened read-only because it could not be opened
     *  for writing?  This system's own, beside 6 (Bugs3 B58).  True only
     *  for a descriptor of ours that took the fallback; a file that has
     *  not been opened, or that opened for writing, answers false -- and
     *  so does a build whose primitive is older than the question, since
     *  a failed primitive falls through to a body that answers false.
     */
    case 7:
        ST_pop_n(4);
        ST_push(fd >= 0 && ST_load_relaxed(&fd_read_only[fd])
                ? ST_TRUE : ST_FALSE);
        return 1;

    case 3: {                                   /*  size on disk  */
        int64_t size = fd < 0 ? -1 : st_file_size(fd);

        if (size < 0) {
            set_posix_errno(errno);
            answer = ST_FALSE;
            break;
        }
        posix_note_size(fd, size);      /*  the stream now knows the end  */
        /*
         *  A file of 16 KB is past the Blue Book memory's SmallIntegers,
         *  and the plain push wrapped its size (Bugs08 BB-9); in the
         *  threaded memory this is the push it was.
         */
        return answer_positive((uint64_t) size, 4);
    }
    case 6: {                                   /*  modification time  */
        int64_t when = fd < 0 ? -1 : st_file_mtime(fd);

        if (when < 0) {
            set_posix_errno(errno);
            answer = ST_FALSE;
            break;
        }
        when += ST_EPOCH_OFFSET_SEC;
#ifndef ST_OM_MT
        /*  Fifteen bits cannot hold a date; the Blue Book memory has none.  */
        answer = ST_FALSE;
        break;
#else
        ST_pop_n(4);
        ST_push(OM_int_oop((st_int) when));
        return 1;
#endif
    }
    case 0: {                                   /*  read a page  */
        st_oop      buffer;
        st_oop      number;
        st_int      n;
        int64_t     got;
        uint32_t    room;
        uint32_t    i;
        char        bytes[POSIX_PAGE_SIZE];

        if (fd < 0 || !OM_is_object(page) || !OM_pointer_bit(page)
         || OM_fetch_word_length(page) <= PAGE_BYTES_FIELD)
            return 0;
        number = OM_fetch_pointer(PAGE_NUMBER_FIELD, page);
        buffer = OM_fetch_pointer(PAGE_BUFFER_FIELD, page);
        if (!OM_is_int(number) || !OM_is_object(buffer)
         || OM_pointer_bit(buffer))
            return 0;
        n = OM_int_value(number);
        if (n < 1)
            n = 1;
        if (n > POSIX_MAX_PAGE)
            return 0;
        /*
         *  A page at or past the stream's own end, while an append of its
         *  has landed beyond that end (Bugs6 FILES-4), or while that end is
         *  one its own write made (Bugs08 FILES-10; fd_end_ours): what the
         *  disk holds there is another writer's, and reading it would make
         *  the stream carry on writing in the middle of it.  Answered empty
         *  without reading -- the end, for any page but the first -- so
         *  that what the stream writes next is new bytes and is appended.
         */
        if ((ST_load_relaxed(&fd_relocated[fd])
             || ST_load_relaxed(&fd_end_ours[fd]))
         && (int64_t) (n - 1) * POSIX_PAGE_SIZE
            >= ST_load_relaxed(&fd_believed[fd])) {
            ST_store_relaxed(&fd_page[fd], (int) n);
            ST_store_relaxed(&fd_page_bytes[fd], 0);
            ST_store_relaxed(&fd_relocated_bytes[fd], 0);
            if (n > 1) {
                answer = ST_FALSE;
                break;
            }
            OM_store_pointer(PAGE_BYTES_FIELD, page, OM_int_oop(0));
            answer = ST_TRUE;
            break;
        }
        got = st_file_pread(fd, bytes, sizeof bytes,
                            (int64_t) (n - 1) * POSIX_PAGE_SIZE);
        /*
         *  A read that FAILED is not a read that found nothing.
         *
         *  This answered false for both, which cost nothing while the image
         *  raised on false anyway -- 1983's PosixFile>>read: passed an error
         *  string and every false became `read:, Success'.  Once false was
         *  given its real meaning (Bugs4 FILES-A: the ordinary end of a file
         *  answers nil), the two outcomes had to be told apart here, because
         *  nothing above can tell them apart afterwards: a file the kernel
         *  lists and will not let you read came back as a file with no bytes
         *  in it.  /proc/self/mem is the everyday one -- open succeeds, stat
         *  says zero, and the first pread is EIO -- and the static file
         *  handler served it as an empty 200 instead of refusing it.
         *
         *  Failing the primitive puts errno in front of the image, which is
         *  where read: takes the words it raises with.
         */
        if (got < 0) {
            set_posix_errno(errno);
            return 0;
        }
        room = OM_fetch_byte_length(buffer);
        if ((uint32_t) got < room)
            room = (uint32_t) got;
        posix_note_read(fd, n, room, got);
        /*
         *  Page one always exists, even in an empty file.
         *
         *  findLastPageNumber answers `... max: 1', so 1983 believes every
         *  file has at least one page, and File>>readOrAdd: reads page one
         *  rather than making it.  Answering false there -- "no such page"
         *  -- gave FileStream>>on: a nil page, and a newly created file
         *  could not be opened to be written to.  Past the last page is a
         *  real end and still answers false.
         */
        if (got == 0 && n > 1) {
            answer = ST_FALSE;                  /*  the end of the file  */
            break;
        }
        for (i = 0; i < room; ++i)
            OM_store_byte(i, buffer, (uint8_t) bytes[i]);
        OM_store_pointer(PAGE_BYTES_FIELD, page, OM_int_oop((st_int) room));
        answer = ST_TRUE;
        break;
    }
    case 1:                                     /*  write a page  */
    case 8: {                                   /*  ... and turn it  */
        st_oop      buffer;
        st_oop      number;
        st_oop      count;
        st_int      n;
        st_int      wanted;
        uint32_t    len;
        uint32_t    i;
        char        bytes[POSIX_PAGE_SIZE];

        if (fd < 0 || !OM_is_object(page) || !OM_pointer_bit(page)
         || OM_fetch_word_length(page) <= PAGE_BYTES_FIELD)
            return 0;
        number = OM_fetch_pointer(PAGE_NUMBER_FIELD, page);
        buffer = OM_fetch_pointer(PAGE_BUFFER_FIELD, page);
        count  = OM_fetch_pointer(PAGE_BYTES_FIELD, page);
        if (!OM_is_int(number) || !OM_is_object(buffer)
         || OM_pointer_bit(buffer))
            return 0;
        n = OM_int_value(number);
        if (n > POSIX_MAX_PAGE)
            return 0;
        /*
         *  The count clamped as a whole SmallInteger, as the truncate
         *  below clamps it, rather than narrowed first: `(uint32_t)' made
         *  2^32 + 5 five bytes and -1 a whole page (Bugs08 INTERP-1).
         */
        wanted = OM_is_int(count) ? OM_int_value(count)
                                  : (st_int) OM_fetch_byte_length(buffer);
        if (wanted < 0)
            wanted = 0;
        len = wanted > (st_int) sizeof bytes ? (uint32_t) sizeof bytes
                                             : (uint32_t) wanted;
        /*
         *  And never more than the buffer holds (Bugs6 FILES-6).  The
         *  count is the page's bytesInPage, which FilePage>>size: sets to
         *  whatever it is told, and the buffer is whatever FilePage>>page:
         *  was given; a count past the buffer's end read on into the
         *  object heap, and up to 504 bytes of other objects' headers
         *  went into the file.  The read, command 0, has always stopped
         *  at the buffer's end; so does this, and so does the truncate
         *  below, which has to agree with what was written.
         */
        if (len > OM_fetch_byte_length(buffer))
            len = OM_fetch_byte_length(buffer);
        for (i = 0; i < len; ++i)
            bytes[i] = (char) OM_fetch_byte(i, buffer);
        if (n < 1)
            n = 1;
        /*
         *  Which of these bytes are NEW, and where the new ones go.  See
         *  fd_believed (Bugs6 FILES-4).  `known' is how many bytes of
         *  this page the disk already had the last time this descriptor
         *  read or wrote it -- none, for a page it has never seen, which
         *  is a page the stream is adding past its end.  `at_offset' is
         *  how many of those are still at the page's own offset: all of
         *  them, unless an append of this stream's has landed elsewhere.
         */
        {
            int64_t     offset    = (int64_t) (n - 1) * POSIX_PAGE_SIZE;
            int64_t     end       = offset + (int64_t) len;
            int64_t     believed  = ST_load_relaxed(&fd_believed[fd]);
            int         relocated = ST_load_relaxed(&fd_relocated[fd]);
            int         same_page = ST_load_relaxed(&fd_page[fd]) == (int) n;
            uint32_t    known     = same_page
                                  ? (uint32_t) ST_load_relaxed(&fd_page_bytes[fd])
                                  : 0;
            uint32_t    at_offset = !same_page ? 0
                                  : relocated
                                  ? (uint32_t) ST_load_relaxed(&fd_relocated_bytes[fd])
                                  : known;
            int         failed    = 0;

            if (!same_page)
                ST_store_relaxed(&fd_relocated_bytes[fd], 0);
            if (at_offset > known)
                at_offset = known;
            if (len > known && offset + (int64_t) known >= believed
             && (relocated || offset + (int64_t) known == believed)) {
                /*
                 *  An append: the stream is adding bytes at what it
                 *  believes is the end of the file.  The bytes the page
                 *  already had go back where they were, in case the
                 *  stream changed them; the new ones go at the END THE
                 *  KERNEL HAS, in one write, which is what makes two
                 *  writers' appends land one after the other instead of
                 *  on top of each other.  Where they landed tells whether
                 *  the stream's view of the file is still the file's.
                 */
                int64_t     landing;
                uint32_t    fresh = len - known;

                if (at_offset > 0
                 && st_file_pwrite(fd, bytes, at_offset, offset)
                    != (int64_t) at_offset)
                    failed = 1;
                /*
                 *  And the new bytes go after whatever earlier pages
                 *  kept back, in the same write -- or, for a page being
                 *  turned, are kept back with them (fd_held, Bugs07
                 *  FILES-8), so that a line written across a page
                 *  boundary reaches the file as one append at its flush
                 *  or close.  Kept, the bytes are counted as written: the
                 *  stream's believed end moves past them, and the next
                 *  page is the next append.  Where they land is settled
                 *  when they are sent, against the same `end'.  With no
                 *  memory to keep them, what was kept goes first and
                 *  these after it, as two writes, which is no worse than
                 *  before.
                 */
                if (!failed) {
                    int     turning = command == 8
                                   && posix_held_length(fd) + fresh
                                      <= POSIX_HELD_MAX;
                    int     kept = posix_hold(fd, bytes + known, fresh,
                                              (int) n, (int) at_offset) == 0;

                    if (kept)
                        landing = turning ? end
                                          : posix_release_held(fd, NULL, NULL);
                    else {
                        size_t  placed;

                        landing = posix_release_held(fd, NULL, NULL);
                        if (landing >= 0)
                            landing = st_file_append(fd, bytes + known, fresh,
                                                     &placed);
                    }
                    /*
                     *  Sent with what was kept and refused, this page's
                     *  new bytes are still kept with them, less whatever
                     *  part of the write did land (Bugs08 FILES-1), and
                     *  they count as written exactly as a turn's do: the
                     *  believed end moves past them and this page is
                     *  noted as known, so that the retry -- which writes
                     *  the same page again -- is not taken for a second
                     *  append of them; it sends what is kept instead, in
                     *  front of anything else, and the relocation is
                     *  settled then against the same end.  The failure is
                     *  this command's to report.
                     */
                    if (landing < 0 && kept) {
                        set_posix_errno(errno);
                        ST_store_relaxed(&fd_believed[fd], end);
                        ST_store_relaxed(&fd_end_ours[fd], 1);
                        ST_store_relaxed(&fd_page[fd], (int) n);
                        ST_store_relaxed(&fd_page_bytes[fd], (int) len);
                        answer = ST_FALSE;
                        break;
                    }
                    if (landing < 0)
                        failed = 1;
                    else {
                        ST_store_relaxed(&fd_believed[fd], end);
                        ST_store_relaxed(&fd_end_ours[fd], 1);
                        if (landing != end && !relocated) {
                            ST_store_relaxed(&fd_relocated[fd], 1);
                            ST_store_relaxed(&fd_relocated_bytes[fd],
                                             (int) known);
                        }
                    }
                }
            } else {
                /*
                 *  A page put back where it was: the ordinary write, and
                 *  the only kind 1983 had.  While relocated, only the
                 *  bytes that are still at this offset are written -- the
                 *  rest of the page is elsewhere on the disk, and what is
                 *  at the offset past them is another writer's.
                 *
                 *  The end the stream believes in moves only as far as
                 *  bytes actually went (Bugs07 FILES-2).  It moved to
                 *  `end' whatever the count, and for an EMPTY page --
                 *  one reached by positioning past the end and flushed,
                 *  or turned away from, before anything was put on it
                 *  -- `end' is the page's own offset, where nothing had
                 *  been written: the page in front of it is often not on
                 *  the disk at all, PosixFile>>write: having glued it on
                 *  in memory and File>>readOrAdd: writing intermediate
                 *  pages only from the one after it.  So a 100-byte file
                 *  positioned to 1024 and flushed ended at 512 on the
                 *  disk and at 1024 by this table, the first real write
                 *  to the page passed the append test above as starting
                 *  at the end, and its bytes went to the kernel's end --
                 *  offset 512, not 1024 -- with everything after them
                 *  following them there.  One stream, no other writer,
                 *  the data at the wrong offset.  A write of nothing says
                 *  nothing about where the file ends, and with no move
                 *  here the page's first bytes are put at its offset by
                 *  this branch, the gap in front of them reading as
                 *  zeros.  (Requiring the kernel's end to equal the
                 *  believed one before an append would also have caught
                 *  it, and would have broken what the append is for: a
                 *  stream that met a full last page has a believed end
                 *  another writer may since have passed, and its next
                 *  page MUST go to the kernel's end.)
                 */
                uint32_t    count = relocated && len > at_offset ? at_offset
                                                                 : len;

                /*
                 *  Anything a turn kept back is sent first (Bugs07
                 *  FILES-8): it was written before this page, and the
                 *  page may be one it covers.
                 */
                if (posix_settle_held(fd) != 0) {
                    answer = ST_FALSE;
                    break;
                }
                relocated = ST_load_relaxed(&fd_relocated[fd]);
                if (relocated && same_page)
                    at_offset = (uint32_t) ST_load_relaxed(&fd_relocated_bytes[fd]);
                count = relocated && len > at_offset ? at_offset : len;
                if (count > 0
                 && st_file_pwrite(fd, bytes, count, offset) != (int64_t) count)
                    failed = 1;
                else if (!relocated && count > 0
                      && believed < offset + (int64_t) count) {
                    ST_store_relaxed(&fd_believed[fd], offset + (int64_t) count);
                    ST_store_relaxed(&fd_end_ours[fd], 1);
                }
            }
            if (failed) {
                set_posix_errno(errno);
                answer = ST_FALSE;
                break;
            }
            ST_store_relaxed(&fd_page[fd], (int) n);
            ST_store_relaxed(&fd_page_bytes[fd], (int) (len > known ? len : known));
        }
        answer = ST_TRUE;
        break;
    }
    case 2: {                                   /*  truncate after a page  */
        /*
         *  TO THE END OF THE DATA, not to the end of the page.
         *
         *  This used to truncate at `pageNumber * POSIX_PAGE_SIZE', which is
         *  where the last page ENDS rather than where its data does, so
         *  every file written through a stream was rounded up to a multiple
         *  of 512 and the difference arrived as trailing zero bytes.  A
         *  filed-out class came off the disk with up to 511 nulls stuck on
         *  the end of it, which an editor shows as ^@^@^@..., git calls a
         *  binary file, and a re-read has to skip past.
         *
         *  The right length is already known and is already used one case
         *  up: FileStream>>shorten sets `page dataEnd: position', which is
         *  PosixFilePage's bytesInPage, and the write above puts exactly
         *  that many bytes at (pageNumber - 1) * POSIX_PAGE_SIZE.  So the
         *  end of the file is where that write finished, and the two
         *  computations now agree by construction.
         *
         *  A nil page still means length zero -- File>>endFile: documents
         *  passing nil as "delete all of the receiver's pages", and that is
         *  what an empty file has to be able to become.
         */
        st_oop  number = OM_is_object(page) && OM_pointer_bit(page)
                       ? OM_fetch_pointer(PAGE_NUMBER_FIELD, page) : ST_NIL;
        st_oop  count  = OM_is_object(page) && OM_pointer_bit(page)
                       && OM_fetch_word_length(page) > PAGE_BYTES_FIELD
                       ? OM_fetch_pointer(PAGE_BYTES_FIELD, page) : ST_NIL;
        int64_t end = 0;

        if (fd < 0)
            return 0;
        if (OM_is_int(number)) {
            st_int  n = OM_int_value(number);
            int64_t len = OM_is_int(count) ? (int64_t) OM_int_value(count)
                                           : POSIX_PAGE_SIZE;

            if (n < 1)
                n = 1;
            if (n > POSIX_MAX_PAGE)
                return 0;
            if (len < 0)
                len = 0;
            if (len > POSIX_PAGE_SIZE)
                len = POSIX_PAGE_SIZE;
            /*  No further than the write above could have put bytes (FILES-6).  */
            if (OM_fetch_word_length(page) > PAGE_BUFFER_FIELD) {
                st_oop  buffer = OM_fetch_pointer(PAGE_BUFFER_FIELD, page);

                if (OM_is_object(buffer) && !OM_pointer_bit(buffer)
                 && len > (int64_t) OM_fetch_byte_length(buffer))
                    len = (int64_t) OM_fetch_byte_length(buffer);
            }
            end = (int64_t) (n - 1) * POSIX_PAGE_SIZE + len;
        }
        /*
         *  NEVER PAST ANOTHER WRITER'S END (Bugs6 FILES-4).  A stream that
         *  closes in the default mode shortens its file to its position,
         *  which for a file it had to itself is the whole of the file --
         *  so far as it has seen, the file IS that long, fd_believed says
         *  so, and the cut is right.  A file that is longer than the
         *  stream believes has been appended to by somebody else since,
         *  and cutting it would throw their lines away; a stream whose
         *  own appends have landed elsewhere (relocated) does not even
         *  know where its position is on the disk.  Either way the file
         *  is left as it is, which loses nothing: every byte this stream
         *  wrote is already on it.
         *
         *  And NOTHING TO CUT means no cut at all.  A stream whose
         *  position is at or past everything it knows the file holds --
         *  every appender, which is what close in the default mode
         *  mostly sees -- would truncate the file at its own end, a cut
         *  of nothing; but the size is measured first and the cut made
         *  second, and an append landing between the two was cut off:
         *  eight workers lost one line of four hundred in two runs of
         *  six.  The cut is for a stream that has made its file SHORTER
         *  than what it knew, and only that stream asks for it.
         */
        {
            int64_t believed = ST_load_relaxed(&fd_believed[fd]);
            int64_t real;

            if (ST_load_relaxed(&fd_relocated[fd]) || end >= believed) {
                answer = ST_TRUE;
                break;
            }
            real = st_file_size(fd);
            if (real >= 0 && real != believed) {
                answer = ST_TRUE;
                break;
            }
        }
        if (st_file_truncate(fd, end) != 0) {
            set_posix_errno(errno);
            answer = ST_FALSE;
            break;
        }
        ST_store_relaxed(&fd_believed[fd], end);
        if (OM_is_int(number)
         && (st_int) ST_load_relaxed(&fd_page[fd]) == OM_int_value(number))
            ST_store_relaxed(&fd_page_bytes[fd],
                             (int) (end - (int64_t) (OM_int_value(number) - 1)
                                          * POSIX_PAGE_SIZE));
        answer = ST_TRUE;
        break;
    }
    default:
        return 0;
    }
    ST_pop_n(4);
    ST_push(answer);
    return 1;
}

/*
 *  primitive 131 -- PosixFileDirectory>>doPrimitive:arg1:arg2:
 *
 *  1 removes a file, 2 renames one, 3 answers the names in a directory,
 *  4 answers whether a name is a directory, 5 answers its real path, and
 *  6 answers whether there is anything of that name at all, 7 renames
 *  replacing, for condenseChanges (Bugs5 FILES-9), 8 moves this
 *  process's changes-file lock onto a file, for copyChangesTo: (Bugs08
 *  FILES-3), and 9 answers why this process's last snapshot (primitive
 *  97) failed, a String, or nil when it said nothing (Bugs11 FILES-4).
 *  2 never replaces: renaming onto a name that is taken fails with EEXIST,
 *  as FileDirectory>>rename:newName: says it must (Bugs5 FILES-8).
 *  3 walks the directory the system was started in unless it is told
 *  otherwise: PosixFileDirectory new sets its directoryName to the empty
 *  string, and the empty string is where a relative name resolves.
 *
 *  4 is not 1983's.  1983's file systems had no directory inside a
 *  directory -- FileDirectory class>>directoryFromName:setFileName: answers
 *  `Disk' whatever it is handed, and means it -- so the protocol has no way
 *  to ask, and the walk in 3 reports a subdirectory as a name like any
 *  other.  A name that cannot be opened is worth listing and is not worth
 *  reading, and this is what lets the image tell the two apart.
 */
static int
primitive_directory_command(void)
{
    st_oop      arg2 = ST_stack_value(0);
    st_oop      arg1 = ST_stack_value(1);
    st_oop      code = ST_stack_value(2);
    st_int      what;
    st_oop      answer = ST_FALSE;
    char        a[ST_PATH_BUFFER];
    char        b[ST_PATH_BUFFER];

    if (!OM_is_int(code))
        return 0;
    what = OM_int_value(code);

    switch (what) {
    case 1:                                     /*  remove a file  */
        if (!c_from_string(arg1, a, sizeof a))
            return 0;
        answer = st_file_unlink(a) == 0 ? ST_TRUE : ST_FALSE;
        if (answer == ST_FALSE)
            set_posix_errno(errno);
        break;

    case 2:                                     /*  rename arg2 to arg1  */
        if (!c_from_string(arg1, b, sizeof b)
         || !OM_is_object(arg2) || !OM_pointer_bit(arg2)
         || OM_fetch_word_length(arg2) <= FILE_NAME_FIELD
         || !c_from_string(OM_fetch_pointer(FILE_NAME_FIELD, arg2),
                           a, sizeof a))
            return 0;
        answer = st_rename_noreplace(a, b) == 0 ? ST_TRUE : ST_FALSE;
        if (answer == ST_FALSE)
            set_posix_errno(errno);
        break;

    case 7:                                     /*  arg2 replaces arg1  */
        /*
         *  Like 2, but taking the place of a file already called arg1,
         *  in one step, and carrying this process's changes-file lock
         *  across if arg1 is the file it locks -- see
         *  st_replace_carrying_lock (Bugs5 FILES-9).  condenseChanges
         *  sends it, and so does PosixFileDirectory>>replaceFileNamed:with:,
         *  which puts a finished file out in the old file's place
         *  (Bugs07 X-20); 2 stays the rename that never replaces.
         */
        if (!c_from_string(arg1, b, sizeof b)
         || !OM_is_object(arg2) || !OM_pointer_bit(arg2)
         || OM_fetch_word_length(arg2) <= FILE_NAME_FIELD
         || !c_from_string(OM_fetch_pointer(FILE_NAME_FIELD, arg2),
                           a, sizeof a))
            return 0;
        answer = st_replace_carrying_lock(a, b) == 0 ? ST_TRUE : ST_FALSE;
        if (answer == ST_FALSE)
            set_posix_errno(errno);
        break;

    case 8:                                     /*  lock arg1 as ours  */
        /*
         *  See st_take_changes_lock.  False, with errno for lastError,
         *  when another process holds the file or it cannot be opened.
         */
        if (!c_from_string(arg1, a, sizeof a))
            return 0;
        answer = st_take_changes_lock(a) == 0 ? ST_TRUE : ST_FALSE;
        if (answer == ST_FALSE)
            set_posix_errno(errno);
        break;

    case 9: {                                   /*  why 97 failed  */
        /*
         *  This process's words, as primitive 132 reads its file errno
         *  (Bugs11 FILES-4; see primitive_snapshot).  The arguments are
         *  not read.
         */
        failure_note    note;

        if (!note_recall(NOTE_SNAPSHOT, &note) || !note.text[0]) {
            answer = ST_NIL;
            break;
        }
        answer = string_from_c(note.text, strlen(note.text));
        if (!OM_is_present(answer))
            return 0;
        break;
    }

    case 3: {                                   /*  the names  */
        st_dir          dir;
        const char     *name;
        char          **names = NULL;
        uint32_t        capacity = 0;
        uint32_t        count = 0;
        uint32_t        i;
        st_oop          array;
        const char     *path = ".";
        int             failed = 0;

        if (OM_is_present(arg1)) {
            if (!c_from_string(arg1, a, sizeof a))
                return 0;
            path = a;
        }
        if (!st_dir_open(&dir, path)) {
            set_posix_errno(errno);
            return 0;
        }
        /*
         *  The names are copied in C first, and become Strings only once
         *  there is an Array on the stack to hold each one the moment it is
         *  made.  The first version made every String first and the Array
         *  last, holding the Strings in a C array with a count of zero; an
         *  allocation can run a full collection, which frees whatever no
         *  root reaches, and a C array is not a root.  The REST server
         *  lists its back-end directory on every request, and on thirty-one
         *  workers with the collector forced along a listing came back with
         *  a name that was no longer an object.
         */
        /*
         *  As many as there are (Bugs5 FILES-7).  This was `char
         *  *names[4096]' and a loop that stopped at 4,096, which in a
         *  bigger directory dropped the rest -- which ones depending on
         *  readdir's order, so nothing about a name said whether it would
         *  be seen -- and answered the shortened list as the whole one.
         *  The array grows instead, and running out of memory fails the
         *  primitive rather than answering part of a directory.
         */
        while ((name = st_dir_next(&dir)) != NULL) {
            size_t  n;

            if (name[0] == '.')                 /*  no dot files, no . or ..  */
                continue;
            if (count == capacity) {
                uint32_t    want = capacity ? capacity * 2 : 256;
                char      **grown = (want > capacity)
                                    ? realloc(names, want * sizeof *names)
                                    : NULL;

                if (!grown) {
                    failed = 1;
                    break;
                }
                names = grown;
                capacity = want;
            }
            n = strlen(name);
            names[count] = malloc(n + 1);
            if (!names[count]) {
                failed = 1;
                break;
            }
            memcpy(names[count], name, n + 1);
            ++count;
        }
        st_dir_close(&dir);
        array = failed ? ST_NIL
                       : OM_instantiate_pointers(ST_CLASS_ARRAY, count);
        if (!failed && !OM_is_present(array))
            failed = 1;
        if (!failed) {
            ST_push(array);
            for (i = 0; i < count; ++i) {
                st_oop  one = string_from_c(names[i], strlen(names[i]));

                if (!OM_is_present(one)) {
                    failed = 1;
                    break;
                }
                OM_store_pointer(i, array, one);
            }
            ST_pop_n(1);
        }
        for (i = 0; i < count; ++i)
            free(names[i]);
        free(names);
        if (failed)
            return 0;
        ST_pop_n(4);                /*  see the end of this function  */
        ST_push(array);
        return 1;
    }
    case 4:                                     /*  is arg1 a directory  */
        if (!c_from_string(arg1, a, sizeof a))
            return 0;
        answer = st_path_is_directory(a) ? ST_TRUE : ST_FALSE;
        break;

    case 6:                                     /*  is there an arg1  */
        /*
         *  Anything of that name, dot file or not, listed or not -- see
         *  st_path_exists (Bugs5 FILES-7).  A name C cannot carry is
         *  answered false: there is no file of a name no file can have.
         */
        if (!c_from_string(arg1, a, sizeof a))
            answer = ST_FALSE;
        else
            answer = st_path_exists(a) ? ST_TRUE : ST_FALSE;
        break;

    case 5:                                     /*  the real path of arg1  */
        /*
         *  Answers the resolved name as a String, or nil when there is no
         *  such file or it will not fit -- nil and not a primitive failure,
         *  because `there is nothing of that name' is news about the file
         *  system rather than a fault in the caller, and the Smalltalk
         *  fallback exists to say that a build without the command answers
         *  the receiver.  See st_real_path.
         */
        if (!c_from_string(arg1, a, sizeof a))
            return 0;
        if (!st_real_path(a, b, sizeof b))
            answer = ST_NIL;
        else {
            answer = string_from_c(b, strlen(b));
            if (!OM_is_present(answer))
                return 0;
        }
        break;

    default:
        return 0;
    }
    /*
     *  The receiver and THREE arguments: doPrimitive:arg1:arg2: is a
     *  three-argument method.  This popped three, so the answer took the
     *  code's slot and the PosixFileDirectory stayed behind it in the
     *  sender's frame -- harmless where the send was a statement or a
     *  return, and a shifted argument everywhere else: `Array with: 1
     *  with: (aDir doPrimitive: 6 arg1: 'x' arg2: nil) with: 3' sent
     *  with:with:with: to 1 (found with Bugs07 INTERP-6).
     */
    ST_pop_n(4);
    ST_push(answer);
    return 1;
}

/*
 *  primitives 128 and 97 -- beSnapshotFile, and the snapshot itself
 *
 *  SystemDictionary>>snapshotAs: marks a file with beSnapshotFile and then
 *  calls snapshotPrimitive, which is 97, and the primitive is expected to
 *  write the whole object memory into the marked file.  So 128 is not the
 *  no-op it looks like: it is how 97 learns where to write, and the two are
 *  one mechanism split across two sends.
 *
 *  The writer is the same OM_image_save the -o option uses, so an image
 *  saved from inside the running system is the same file a bootstrap would
 *  have written, and -run reads it back.
 *
 *  Answering nil is the success report snapshotAs: wants: it tests
 *  `self snapshotPrimitive isNil' to tell "I have just been written" from "I
 *  have just been resumed".  Failing the primitive outright is worse than
 *  useless here -- the fallback is `self primitiveFailed', and reporting
 *  that costs more than the snapshot would have.
 *
 *  snapshot_path is one for the process and NOT per thread, though Bugs5
 *  FILES-10 suggested making it so beside posix_errno.  The two sends that
 *  share it are a Process's, not a thread's: between them snapshotAs:
 *  waits in Delay preSnapshot:, and a process that waits may resume on
 *  any worker, where a thread-local would be empty and the snapshot would
 *  fail as `nobody said where'.  What keeps two snapshots from crossing
 *  here is that snapshotAs: names the file only once it holds Delay's
 *  AccessProtect, which it keeps until the write is over, and the
 *  Semaphore that lock is made of orders the store here before the read.
 */
static char     snapshot_path[ST_PATH_BUFFER];

/*  See prim.h.  */
void          (*ST_before_snapshot)(void) = NULL;

static int
primitive_be_snapshot_file(void)
{
    st_oop  file = ST_stack_top();
    st_oop  name;

    if (!OM_is_object(file) || !OM_pointer_bit(file)
     || OM_fetch_word_length(file) <= FILE_NAME_FIELD)
        return 0;
    name = OM_fetch_pointer(FILE_NAME_FIELD, file);
    if (!c_from_string(name, snapshot_path, sizeof snapshot_path))
        return 0;
    return 1;                           /*  the receiver is the answer  */
}

/*
 *  Every way 97 fails is filed under the process, in the words it prints
 *  (Bugs11 FILES-4; see failure_note), and the image reads them with
 *  primitive 131's command 9: SystemDictionary>>snapshotPrimitive's
 *  fallback raises them.  The reason went to stderr alone, and the Error
 *  the image saw -- the one a Browser's notifier shows and a REST service
 *  that saves on request logs -- was 1983's `a primitive has failed'.
 */
static int
primitive_snapshot(void)
{
#ifndef ST_OM_MT
    /*
     *  The Blue Book memory has no image writer -- OM_image_save is the
     *  64-bit one's -- and it never needs one: it exists to LOAD the 1983
     *  Xerox image and reproduce its traces.  Failing the primitive is the
     *  honest answer, and snapshotPrimitive's own fallback reports it.
     */
    note_failure(NOTE_SNAPSHOT, 0, "this object memory has no image writer",
                 NULL);
    return 0;
#else
    char    err[256];

    if (snapshot_path[0] == '\0') {
        note_failure(NOTE_SNAPSHOT, 0, "no file was named for it "
                     "(beSnapshotFile was not sent)", NULL);
        return 0;                       /*  nobody said where  */
    }
    /*
     *  Two things before a byte is written, and the image is unusable
     *  without either.
     *
     *  THE REGISTERS ARE IN THE INTERPRETER, NOT IN THE CONTEXT.  st_vm
     *  holds the instruction and stack pointers while a process runs, and
     *  the context's own copies are whatever they were when the scheduler
     *  last parked it.  Snapshotting without writing them back saves a
     *  context that says the wrong place, and -run resumes there: it
     *  executes the middle of a bytecode, or the literal frame, and dies in
     *  lookup_method on a selector oop of two hundred million.  Every other
     *  caller that stops a process does this first -- worker.c and
     *  st_sched.c both do -- and this one is a process stopping itself.
     *
     *  And storing them is only half of it: -run resumes from the active
     *  PROCESS's suspendedContext, not from whatever context the VM last
     *  had.  Writing the registers into the context while leaving the
     *  process pointing at the one it was parked in saves a coherent
     *  context that nothing will run and a stale one that will.  Blake's
     *  image resumed at instruction pointer 9 of a method whose bytecodes
     *  begin at byte 40 -- executing its own literal frame, where the low
     *  byte of literal 0 happens to be 0xF6, "send literal 6 with two
     *  arguments", in a method that has four.  That is the whole of the
     *  segfault: a selector read from past the end of the frame.
     *
     *  SCHED_suspend_active does both, in this order, and has since the
     *  race it documents.  A process snapshotting itself is a process
     *  parking itself.
     *
     *  The collection that goes with it is in OM_image_save, so that every
     *  caller gets it and not only this one.
     */
    /*
     *  And on a worker pool, two more, both Bugs3 B9.
     *
     *  THE OTHER WORKERS' PROCESSES ARE PARKED TOO.  Everything above is
     *  about this worker's process; a process running on another worker
     *  at this instant has its registers in THAT interpreter, and its
     *  Process object says whatever it said when it was last parked.
     *  Written like that it comes back as a process on no list with a
     *  context from its past, which nothing ever runs -- and whatever it
     *  held, a Mutex say, is held for ever in the reloaded image.  So the
     *  scheduler is frozen first: every other worker parks what it runs
     *  onto its ready list and idles, and the wait returns once each has.
     *  A worker that will not park -- one inside a native call that does
     *  not return -- makes the snapshot refuse rather than write an image
     *  short a process, and says which.
     *
     *  THE IMAGE'S activeProcess NAMES THIS PROCESS.  A reload resumes
     *  from the scheduler's activeProcess field, and with several workers
     *  that field holds whichever process any worker switched to LAST --
     *  on two workers the InputState process worker 1 had picked up, so
     *  the reloaded image resumed inside InputState>>run with the
     *  snapshotting process's registers and died on `bitShift: sent to an
     *  InputState'.  It resumed only when a real switch had happened to
     *  preceed the snapshot on this worker.  Exchanged, like every other
     *  store to that one slot, so the process it evicts is released once.
     */
#ifdef ST_OM_MT
    if (WORKER_count() > 1) {
        SCHED_freeze();
        if (!SCHED_wait_frozen(INT64_C(10) * 1000000000)) {
            SCHED_thaw();
            fprintf(stderr, "st2026: snapshot to %s refused: a worker did not "
                            "park its process within ten seconds\n",
                    snapshot_path);
            note_failure(NOTE_SNAPSHOT, 0, "a worker did not park its "
                         "process within ten seconds", NULL);
            return 0;
        }
    }
#endif
    ST_store_active_context();
    {
        st_oop  self = SCHED_active_process();

        if (OM_is_object(self)) {
            OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT, self,
                             st_vm.active_context);
            /*  Into a scheduler with the field (Bugs11 SIDE-14).  */
            SCHED_set_image_active_process(self);
        }
    }
    /*
     *  AND THE HOLDS GO WITH IT (Bugs08 SCHED-6).  A process stopping
     *  another holds it, from primitive 231 to primitive 235, in a table
     *  that lives in C; the freeze, or the saver preempting it, or the
     *  saver being the stopper itself, can catch a stopper in between.
     *  Written without the table, the image had the stopper inside
     *  detach:thenDo: and its victim on no list, and a run that resumed
     *  it failed the stopper's release and never resumed the victim.  So
     *  the table is published in the image for the write -- with every
     *  other worker frozen nobody takes or gives up a hold meanwhile --
     *  and SCHED_reset in the run that loads it takes the holds again.
     */
    if (!SCHED_publish_holds()) {
        SCHED_thaw();
        fprintf(stderr, "st2026: snapshot to %s refused: no room to record "
                        "the processes being stopped\n", snapshot_path);
        note_failure(NOTE_SNAPSHOT, 0, "no room to record the processes "
                     "being stopped", NULL);
        return 0;
    }
    /*
     *  And the driver notes what it needs to know of the save, with
     *  nothing running that could append to the changes file in between
     *  (Bugs08 COMP-24; see prim.h).
     */
    if (ST_before_snapshot)
        ST_before_snapshot();
    if (OM_image_save(snapshot_path, err, sizeof err) != 0) {
        SCHED_unpublish_holds();
        SCHED_thaw();
        fprintf(stderr, "st2026: snapshot to %s failed: %s\n",
                snapshot_path, err);
        note_failure(NOTE_SNAPSHOT, 0, err, NULL);
        return 0;
    }
    SCHED_unpublish_holds();
    SCHED_thaw();
    note_success(NOTE_SNAPSHOT);
    fprintf(stderr, "st2026: wrote %s\n", snapshot_path);
    ST_pop_n(1);
    ST_push(ST_NIL);                    /*  "just written", not "resumed"  */
    return 1;
#endif
}

/*
 *  primitives 132 and 133 -- PosixFile>>lastError and >>errorString:
 *
 *  132 is also this VM's instVarsInclude:, which is not a clash that can be
 *  renumbered: sources/ is frozen and the Xerox image already uses 132 for
 *  the other one.  They are told apart by ARITY -- lastError takes no
 *  argument and instVarsInclude: takes one -- which is exact rather than a
 *  guess about the receiver.
 */
static int
primitive_last_error(void)
{
    failure_note    note;

    /*  This process's, wherever it failed (Bugs10 FILES-2).  */
    note_recall(NOTE_FILE, &note);
    ST_pop_n(0);
    ST_pop_n(1);
    ST_push(OM_int_oop((st_int) note.code));
    return 1;
}

static int
primitive_error_string(void)
{
    st_oop      code = ST_stack_value(0);
    const char *text;
    st_oop      s;
    int         number;

    if (!int_value_ok(code, &number))
        return 0;
    text = strerror(number);
    s = string_from_c(text, strlen(text));
    if (!OM_is_present(s))
        return 0;
    ST_pop_n(2);
    ST_push(s);
    return 1;
}

/*
 *  The host's own line ending, primitive 254.
 *
 *  A Smalltalk-80 line ends with Character cr, and that is not a convention
 *  this system is free to change: CompositionScanner stops on carriage
 *  return and on nothing else, so a linefeed inside a String is a character
 *  with no glyph and no line break.  Paragraph, CharacterScanner and
 *  String>>lines all agree with it.  The image keeps carriage returns and
 *  there is no argument about it.
 *
 *  A FILE is another matter.  The Alto wrote carriage returns because the
 *  Alto did, and nothing anybody now runs reads them: a filed-out class
 *  arrives in an editor, in git and in a diff as one line thousands of
 *  characters long.  So the ending is translated at the file's edge -- in on
 *  the way in, out on the way out -- and this is the only part of that which
 *  C has to answer, because the image has no way to ask what it is running
 *  on.
 *
 *  It answers a String rather than a flag, so the caller can write it
 *  without knowing how long it is -- which is the whole of the difference
 *  between the two platforms this builds for.
 */
static int
primitive_native_line_end(void)
{
#if defined(_WIN32)
    static const char   ending[] = "\r\n";
#else
    static const char   ending[] = "\n";
#endif
    st_oop  s = string_from_c(ending, sizeof ending - 1);

    if (!OM_is_present(s))
        return 0;
    ST_pop_n(1);
    ST_push(s);
    return 1;
}

/*  ----------  Input and display, primitives 90 to 95, 101, 102  ----------  */

/*  x@y in place of the receiver, or a failure if there is no room for it.  */
static int
answer_point(int x, int y)
{
    st_oop  point;

    point = OM_instantiate_pointers(ST_CLASS_POINT, 2);
    if (!OM_is_object(point))
        return 0;
    OM_store_pointer(ST_POINT_X, point, OM_int_oop(x));
    OM_store_pointer(ST_POINT_Y, point, OM_int_oop(y));
    ST_pop_n(1);
    ST_push(point);
    return 1;
}

static int
primitive_mouse_point(void)
{
    int     x;
    int     y;

    GFX_mouse_point(&x, &y);
    return answer_point(x, y);
}

/*
 *  primitive 215 -- InputState>>primLocationTaken, this system's own
 *
 *  Where the last location words the image has taken from the input
 *  queue put the pointer, whole: what InputState's x and y would be if a
 *  word could carry a coordinate past 4,095.  EdgeInputState notes it as
 *  it takes a mouse button's edge, so that a menu, a window's frame and
 *  Sensor waitButton act at the place the button changed on a display of
 *  any size (Bugs10 SIDE-51; event_whole in src/gfx/display.c has why the
 *  words themselves cannot say it).  Not primitive 90: that is where the
 *  pointer is now, and the place of an edge is where it was when the
 *  words ahead of the edge were queued.  The method's own body, `^x @
 *  y', is the answer where there is no room for the Point.
 */
static int
primitive_location_taken(void)
{
    int     x;
    int     y;

    GFX_taken_location(&x, &y);
    return answer_point(x, y);
}

/*
 *  The image moves the pointer -- primitive 91, InputState>>primCursorLocPut:.
 *
 *  This used to answer "the host owns the pointer" and do nothing, which is
 *  true of the pointer's SHAPE and false of its position.  1983 warps it
 *  constantly, and each warp is load-bearing:
 *
 *      PopUpMenu>>startUp:            Sensor cursorPoint: marker center
 *      StandardSystemController>>move Sensor cursorPoint: labelDisplayBox origin
 *      StandardSystemView>>getFrame   Sensor cursorPoint: minimumCorner
 *      Rectangle>>fromUser            Sensor cursorPoint: minCorner
 *
 *  The first is the one people notice.  A menu is displayed centred on the
 *  cursor and then puts the cursor ON its current marker, so that tracking
 *  starts from a selected item.  Ignore the warp and the pointer stays
 *  wherever it was -- frequently outside the menu's frame entirely, because
 *  the frame was just translated to fit on the screen -- so manageMarker
 *  tracks from outside, the selection is nothing, and releasing the button
 *  chooses nothing.  From the chair that is "my click did not register",
 *  and it comes right the moment you move the mouse into the menu, which is
 *  exactly the shape of the report.
 *
 *  Answering 0 for a non-integer Point is not a failure to handle: the
 *  image's own fallback is `^self primCursorLocPutAgain: aPoint rounded'.
 */
static int
primitive_cursor_loc_put(void)
{
    st_oop  point = ST_stack_value(0);
    st_oop  x;
    st_oop  y;

    if (!OM_is_object(point) || !OM_pointer_bit(point)
     || OM_fetch_word_length(point) < 2)
        return 0;
    x = OM_fetch_pointer(ST_POINT_X, point);
    y = OM_fetch_pointer(ST_POINT_Y, point);
    if (!OM_is_int(x) || !OM_is_int(y))
        return 0;               /*  let the image round it and come back  */
    GFX_warp_pointer(clamped_int_value(x), clamped_int_value(y));
    ST_pop_n(1);
    return 1;                   /*  receiver remains as the result  */
}

/*
 *  primitive 216 -- InputSensor>>primCursorLocMoveBy:, this system's own
 *
 *  Move the pointer by a Point from wherever it is, the read and the warp
 *  in one step (Bugs10 SIDE-71).  InputSensor>>currentCursor: keeps the
 *  hot spot still when it shows a cursor of another offset by moving the
 *  pointer by the difference, and 1983's read the pointer in one bytecode
 *  and warped it from that reading some twenty later, so a slice that
 *  ended between them put the pointer back over a move made meanwhile;
 *  GFX_move_pointer_by has the fault and the probe.  A number free in the
 *  table, beside 215, the other of this system's own for the pointer.  A
 *  delta that is not two SmallIntegers fails, as 91 does, and the method's
 *  body makes the move in two steps, as 1983's did.  The receiver is the
 *  answer, as for 91: the warp is made by then, and a failure after it
 *  would run the body and move the pointer twice.
 */
static int
primitive_cursor_loc_move_by(void)
{
    st_oop  delta = ST_stack_value(0);
    st_oop  dx;
    st_oop  dy;

    if (!OM_is_object(delta) || !OM_pointer_bit(delta)
     || OM_fetch_word_length(delta) < 2)
        return 0;
    dx = OM_fetch_pointer(ST_POINT_X, delta);
    dy = OM_fetch_pointer(ST_POINT_Y, delta);
    if (!OM_is_int(dx) || !OM_is_int(dy))
        return 0;
    GFX_move_pointer_by(clamped_int_value(dx), clamped_int_value(dy));
    ST_pop_n(1);
    return 1;                   /*  receiver remains as the result  */
}

/*
 *  A Point whose x and y are SmallIntegers that fit in a C int, or 0.
 */
static int
int_point_ok(st_oop point, int *x, int *y)
{
    if (!OM_is_object(point) || !OM_pointer_bit(point)
     || OM_fetch_word_length(point) < 2)
        return 0;
    return int_value_ok(OM_fetch_pointer(ST_POINT_X, point), x)
        && int_value_ok(OM_fetch_pointer(ST_POINT_Y, point), y);
}

/*
 *  primitive 217 -- InputSensor>>primCursorLocGrid:offset:, this system's
 *  own
 *
 *  Put the cursor point, the pointer less the offset, on the grid point
 *  nearest it, from wherever the pointer is: the read and the warp in one
 *  step (Bugs10 SIDE-72).  Cursor>>showGridded: read the pointer in one
 *  bytecode and warped it from that reading hundreds later, after
 *  Point>>grid:'s fractions, so a slice that ended between them put the
 *  pointer on the grid point of the place it had been read at and undid a
 *  move made meanwhile, for any grid coarser than 1@1; GFX_grid_pointer has
 *  the fault and the probe.  The number beside 216, the move by a
 *  difference that does the same for InputSensor>>currentCursor:.  A grid
 *  or an offset that is not two SmallIntegers that fit in an int fails --
 *  a Float grid, a Fraction -- and the method's body grids the pointer in
 *  two steps with Point>>grid:, as 1983's did; nothing a cursor or a
 *  display has comes near the bound, and refusing past it keeps the
 *  primitive's answer the body's.  The receiver is the answer, as for 91.
 */
static int
primitive_cursor_loc_grid(void)
{
    int     gx;
    int     gy;
    int     ox;
    int     oy;

    if (!int_point_ok(ST_stack_value(1), &gx, &gy)
     || !int_point_ok(ST_stack_value(0), &ox, &oy))
        return 0;
    GFX_grid_pointer(gx, gy, ox, oy);
    ST_pop_n(2);
    return 1;                   /*  receiver remains as the result  */
}

/*
 *  93, 100 and 136 hand the VM a semaphore to signal later, from the event
 *  queue or the timer thread, and the 1983 comments on all three say to fail
 *  if the argument is neither a Semaphore nor nil.  Nothing checked, so
 *  `Processor signal: 'abc' copy atMilliseconds: ...' armed the timer with
 *  a String, and when it fired SCHED_synchronous_signal read and wrote the
 *  list and excess-signal fields of an object that has none -- heap
 *  corruption reported long after, as `munmap_chunk(): invalid pointer'.
 *  The test is primitive 85's (Bugs5 INTERP-3): a Semaphore, or since
 *  Bugs6 SCHED-4 an instance of a subclass of one.
 */
static int
semaphore_or_nil(st_oop semaphore)
{
    return semaphore == ST_NIL || SCHED_is_semaphore(semaphore);
}

static int
primitive_input_semaphore(void)
{
    if (!semaphore_or_nil(ST_stack_value(0)))
        return 0;
    SCHED_set_input_semaphore(ST_stack_value(0));
    ST_pop_n(1);
    return 1;                   /*  receiver remains as the result  */
}

/*
 *  The word is a 16-bit quantity, a 4-bit type over a 12-bit value, and is
 *  answered as a positive integer (Bugs08 BB-3).  OM_int_oop does no range
 *  check, and the Blue Book memory's SmallIntegers stop at 16383, so every
 *  word of type 4 and up -- a button or key let go, an absolute or a delta
 *  time -- went to the image negative: a red-button release, 16514, arrived
 *  as -16254, its type as -4, and the 1983 InputState raised `Bad event
 *  type' in the one process that reads input, at the first click.  Past
 *  16383 it is a LargePositiveInteger, as primitive 75's hash is.  That
 *  takes an object, so the word is read first and taken from the queue
 *  only once its answer exists: with no room the primitive fails and the
 *  word is still there.
 */
static int
primitive_input_word(void)
{
    uint16_t    word;
    st_oop      answer;

    if (!GFX_peek_event_word(0, &word))
        return 0;               /*  empty buffer: the primitive fails  */
    answer = positive_16bit_integer_for(word);
    if (answer == ST_OOP_INVALID)
        return 0;
    (void) GFX_next_event_word(&word);
    ST_pop_n(1);
    ST_push(answer);
    return 1;
}

static int
primitive_be_display(void)
{
    GFX_set_display(ST_stack_top());
    return 1;
}

/*
 *  The pointer becomes the Form the image asked for.
 *
 *  This used to answer "the host draws its own pointer" and throw the Form
 *  away, which is defensible right up until you notice what the cursor is
 *  FOR in this interface.  StandardSystemView>>getFrame is the whole of the
 *  case:
 *
 *      Sensor waitNoButton.
 *      Cursor origin showWhile:
 *          [[Sensor redButtonPressed] whileFalse: [Processor yield]].
 *
 *  Choose `browser' from the desktop menu and that is what runs.  It draws
 *  nothing, it prints nothing, and it waits for you -- for ever, if you let
 *  it.  The single signal that the system wants a rectangle framed is the
 *  cursor turning into a top-left corner.  Discard it and there is no signal
 *  at all: the screen is frozen, the menu is gone, and the only honest
 *  reading is that the thing has hung.  It cost two bug reports.
 */
static int
primitive_be_cursor(void)
{
    GFX_set_cursor(ST_stack_top());
    return 1;
}

/*  ----------  Time, primitives 98 to 100  ----------  */

/*
 *  Both clocks answer 32-bit values through a four-byte object, since a
 *  SmallInteger cannot hold them.
 */
static int
store_32_into(st_oop target, uint32_t value)
{
    if (!OM_is_object(target) || OM_fetch_byte_length(target) != 4)
        return 0;
    OM_store_byte(0, target, (uint8_t) (value & 0xFF));
    OM_store_byte(1, target, (uint8_t) ((value >> 8) & 0xFF));
    OM_store_byte(2, target, (uint8_t) ((value >> 16) & 0xFF));
    OM_store_byte(3, target, (uint8_t) ((value >> 24) & 0xFF));
    return 1;
}

static int
primitive_time_words_into(void)
{
    st_oop      target = ST_stack_value(0);
    uint32_t    seconds = (uint32_t) (ST_time_smalltalk_ms() / 1000);

    if (!store_32_into(target, seconds))
        return 0;
    ST_pop_n(1);
    return 1;
}

static int
primitive_tick_words_into(void)
{
    st_oop      target = ST_stack_value(0);
    uint32_t    ticks = ST_time_ms_clock();

    if (!store_32_into(target, ticks))
        return 0;
    ST_pop_n(1);
    return 1;
}

/*  ----------  Floats, primitives 40 to 54  ----------
 *
 *  Smalltalk-80 Floats are IEEE 754 single precision: two 16-bit words, most
 *  significant first.  That was read out of the 1983 image rather than
 *  assumed -- 16r3F80 0000 is 1.0 and 16r3E99 9999 is 0.3.
 *
 *  A bootstrapped image is free to carry double precision instead, so the
 *  accessors below take the width from the object and handle either.
 */

static int
float_value(st_oop p, double *out)
{
    uint32_t    words;

    if (!OM_is_present(p) || OM_fetch_class(p) != ST_CLASS_FLOAT)
        return 0;
    words = OM_fetch_word_length(p);
    if (words == 2) {
        union { float f; uint32_t u; } bits;

        bits.u = ((uint32_t) OM_fetch_word(0, p) << 16) | OM_fetch_word(1, p);
        *out = (double) bits.f;
        return 1;
    }
    if (words == 4) {
        union { double d; uint64_t u; } bits;
        unsigned    i;

        bits.u = 0;
        for (i = 0; i < 4; ++i)
            bits.u = (bits.u << 16) | OM_fetch_word(i, p);
        *out = bits.d;
        return 1;
    }
    return 0;
}

/*
 *  How wide a Float this build makes.
 *
 *  Chapter 30's Float is IEEE single precision, two 16-bit words, and the
 *  Blue Book memory must keep making those: it loads Xerox's own image,
 *  whose Floats are that shape, and answers trace2 byte for byte.
 *
 *  The 64-bit memory builds its own image and is under no such obligation,
 *  and single precision was costing it real answers.  Duration>>asDays is
 *  a chain of divisions, so (Duration weeks: 1) asDays came out as
 *  6.99999952 -- which prints as 7.0, compares unequal to 7, and had eight
 *  Chronology tests reporting "expected 7 but got 7.0".  Twenty-four bits
 *  of mantissa is simply not enough for date arithmetic, and every dialect
 *  since has used doubles.
 *
 *  The reader was already written for both widths (see float_value above),
 *  which is what makes this a two-line change rather than a format
 *  migration.
 */
#ifdef ST_OM_MT
#define FLOAT_WORDS     4
#else
#define FLOAT_WORDS     2
#endif

static st_oop
make_float(double value)
{
    st_oop      p = OM_instantiate_words(ST_CLASS_FLOAT, FLOAT_WORDS);
    int         i;

    if (!OM_is_present(p))
        return ST_OOP_INVALID;
    if (FLOAT_WORDS == 2) {
        union { float f; uint32_t u; } bits;

        bits.f = (float) value;
        OM_store_word(0, p, (uint16_t) (bits.u >> 16));
        OM_store_word(1, p, (uint16_t) (bits.u & 0xFFFF));
        return p;
    }
    {
        union { double d; uint64_t u; } bits;

        bits.d = value;
        /*  Most significant word first, which is how float_value reads.  */
        for (i = 0; i < 4; ++i)
            OM_store_word((uint32_t) i, p,
                          (uint16_t) ((bits.u >> (16 * (3 - i))) & 0xFFFF));
    }
    return p;
}

/*  Either operand may be the receiver, so both are read the same way.  */
static int
float_operands(double *a, double *b)
{
    return float_value(ST_stack_value(1), a) && float_value(ST_stack_value(0), b);
}

static int
answer_float(double value, uint32_t pop)
{
    st_oop  result = make_float(value);

    if (result == ST_OOP_INVALID)
        return 0;
    ST_pop_n(pop);
    ST_push(result);
    return 1;
}

static int
float_primitive(unsigned index)
{
    double  a;
    double  b;

    switch (index) {
    case 40: {                          /*  SmallInteger asFloat  */
        st_int  value;

        if (!integer_arg(0, &value))
            return 0;
        return answer_float((double) value, 1);
    }
    case 51: {                          /*  truncated  */
        if (!float_value(ST_stack_value(0), &a))
            return 0;
        /*
         *  A NaN first: both range comparisons are false for it, so the
         *  guard let it through to a cast that C leaves undefined (Bugs6
         *  INTERP-1).  x86-64 happened to answer INT64_MIN, which the
         *  integer check then refused, so no wrong answer escaped -- by
         *  the hardware's grace, not the code's.
         */
        if (a != a)
            return 0;
        if (a > (double) ST_INT_MAX || a < (double) ST_INT_MIN)
            return 0;                   /*  needs a LargeInteger: fail  */
        return answer_integer((st_int) a, 1);
    }
    case 52:                            /*  fractionPart  */
        /*
         *  trunc, not a cast to long long.  The cast is undefined for any
         *  receiver outside the integer's range -- `1.0e100 fractionPart'
         *  reached it -- and trunc is exact for every double there is,
         *  including the ones with no fractional part left to speak of.
         */
        if (!float_value(ST_stack_value(0), &a))
            return 0;
        return answer_float(a - trunc(a), 1);
    case 53: {                          /*  exponent  */
        int exponent;

        if (!float_value(ST_stack_value(0), &a))
            return 0;
        if (a == 0.0)
            return answer_integer(0, 1);
        frexp(a, &exponent);
        return answer_integer(exponent - 1, 1);
    }
    case 54: {                          /*  timesTwoPower:  */
        st_int  power;

        if (!float_value(ST_stack_value(1), &a) || !integer_arg(0, &power))
            return 0;
        /*
         *  Clamped, not cast.  A SmallInteger is 62 bits and `(int) power'
         *  kept the low 32 of it: `1.0 timesTwoPower: 4294967296' answered
         *  1.0 and `4294967295' answered 0.5 (Bugs5 INTERP-10).  Any power
         *  past about 2,100 either way already overflows or underflows a
         *  double, so 100,000 changes no answer that was right.
         */
        if (power > 100000)
            power = 100000;
        else if (power < -100000)
            power = -100000;
        return answer_float(ldexp(a, (int) power), 2);
    }
    default:
        break;
    }

    if (!float_operands(&a, &b))
        return 0;
    switch (index) {
    case 41: return answer_float(a + b, 2);
    case 42: return answer_float(a - b, 2);
    case 43: return answer_boolean(a <  b, 2);
    case 44: return answer_boolean(a >  b, 2);
    case 45: return answer_boolean(a <= b, 2);
    case 46: return answer_boolean(a >= b, 2);
    case 47: return answer_boolean(a == b, 2);
    case 48: return answer_boolean(a != b, 2);
    case 49: return answer_float(a * b, 2);
    case 50:
        if (b == 0.0)
            return 0;
        return answer_float(a / b, 2);
    default: return 0;
    }
}

/*  ----------  CompiledMethods, primitives 68, 69 and 79  ----------
 *
 *  A method is a byte object whose leading words are the header and the
 *  literal frame, so objectAt: reaches those words while at: reaches the
 *  bytecodes.  The image builds methods at run time -- that is what the
 *  compiler in the image does -- so newMethod:header: is essential.
 */

/*
 *  How many leading words of a method primitives 68 and 69 reach: the
 *  header and the literal frame the header states, and never more than the
 *  body holds.
 *
 *  Bugs07 INTERP-1.  This answered byte_length / 2 whenever the oop count
 *  came out 0 -- the Blue Book memory's 16-bit word count, carried into
 *  the 64-bit memory as a fallback for methods of 1 to 7 bytes.  There a
 *  slot is 8 bytes, so `(CompiledMethod new: 6) objectAt: 3 put: x' wrote
 *  bytes 16..23 of a 6-byte body: into the next malloc chunk's header,
 *  with a count released on whatever oop those bytes had held, and the
 *  image died in malloc a little later.  The division is right for both
 *  memories -- an oop is two bytes in the Blue Book one, so it IS the word
 *  count there -- and a method shorter than one oop has no slot at all.
 *
 *  Bugs07 INTERP-1b.  The bound was every whole oop in the body, so the
 *  two primitives reached the bytecodes as well, and those words refer to
 *  nothing.  The collector walks a method's header and the literal frame
 *  its header states (drain_mark_stack), and nothing past them: an object
 *  stored past the frame was counted by the store and by no collection
 *  after it, so `objectAt: 6 put: aString' on a method with two literals
 *  left the slot naming a String the next collection freed, and reading
 *  the slot back segfaulted -- or, once the entry had been given out
 *  again, answered whatever had been given it.  The Blue Book bounds both
 *  primitives by exactly these slots -- objectPointerCountOf:, the literal
 *  count plus one -- and so does this now, with the collector's own cap
 *  at the end of the body: the slots 68 and 69 touch are the slots the
 *  memory treats as references.
 */
static uint32_t
method_word_slots(st_oop method)
{
    uint32_t    whole = OM_fetch_byte_length(method) / (uint32_t) sizeof(st_oop);
    uint32_t    framed;

    if (whole == 0)
        return 0;
    framed = ST_header_literal_count(OM_fetch_pointer(ST_METHOD_HEADER_INDEX,
                                                      method))
           + ST_METHOD_LITERAL_START;
    return framed < whole ? framed : whole;
}

/*
 *  A CompiledMethod is the one object in the system whose leading BYTES are
 *  read and written as object pointers -- that is what its header and
 *  literal frame are -- so these two are the one place where reading a byte
 *  object with a pointer stride is correct.  It is correct for nothing else.
 *
 *  The receiver was checked only for being present.  `1.5 objectAt: 1'
 *  therefore answered a word of the float's bits read as an oop, and
 *  `aString objectAt: 1 put: anObject' wrote an oop where characters live
 *  AND released a reference count on whatever those characters decoded to --
 *  a free of an object nobody freed, waiting for the object table to hand
 *  the number out again (Bugs4 PRIM-1; the read is bounded by
 *  method_word_slots so it never left the allocation -- for a method of
 *  at least one oop; see method_word_slots for the shorter ones -- which
 *  is why only the write is a memory fault).
 *
 *  CompiledMethod is the only class in the image that declares primitives 68
 *  and 69, and its fallback is `self primitiveFailed', so restricting them
 *  to it costs nothing any sender has: the reflective write the 1983
 *  compiler needs stays, and everything else raises.
 *
 *  Even within the frame, a slot holds whatever word was put there, and
 *  not every word was put there as a reference (Bugs07 INTERP-1b).  The
 *  frame is the front of a byte object, so at:put: and replaceFrom:to:
 *  with:startingAt: write it as bytes like the rest -- 1983's shallowCopy
 *  of a method is copyFrom:to:, which copies the frame that way -- and a
 *  method made by `CompiledMethod new: n' is all zeros.  The two
 *  primitives below are written so that no such word can do harm: 68
 *  answers only a SmallInteger or a live object, and 69 never releases a
 *  count on the word it replaces.
 */
static int
object_at_receiver_ok(st_oop method)
{
    return OM_is_present(method)
        && OM_fetch_class(method) == ST_CLASS_COMPILED_METHOD;
}

/*
 *  Bugs07 INTERP-1b.  The word in the slot was answered whatever it was:
 *  the header slot of `CompiledMethod basicNew: 8' answered oop 0, which
 *  is no object at all -- printed it was garbage, and an Array holding it
 *  segfaulted when it was printed.  A slot holding neither a SmallInteger
 *  nor a live object has nothing in it to answer, so the primitive fails
 *  and the image's fallback raises.
 */
static int
primitive_object_at(void)
{
    st_oop      method = ST_stack_value(1);
    st_oop      word;
    uint32_t    field;

    if (!object_at_receiver_ok(method)
     || !field_index_arg(0, method_word_slots(method), &field))
        return 0;
    word = OM_fetch_pointer(field, method);
    if (!OM_is_int(word) && !OM_is_object(word))
        return 0;
    ST_pop_n(2);
    ST_push(word);
    return 1;
}

/*
 *  Bugs07 INTERP-1b, twice.
 *
 *  The header is the one slot whose value decides which OTHER slots are
 *  references: its literal count is the length of the frame the
 *  collector walks, become: forwards and these two primitives reach.  A
 *  header with a larger count turned bytecodes into literal slots, words
 *  nothing had stored as references; a smaller one left stored references
 *  outside every walk.  So a header written here must be a SmallInteger
 *  -- every reader decodes it as one -- with the literal count the method
 *  already has; the rest of it (the primitive index, the argument and
 *  temporary counts, the frame size) may change as before.
 *  newMethod:header: is how a method with a different frame is made.
 *
 *  And the word replaced is not released.  A store releases one count on
 *  what it overwrites, which is right only if that word was counted when
 *  it went in -- and a frame copied as bytes was not.  `(aMethod
 *  shallowCopy) literalAt: 1 put: nil' released a count the copy never
 *  had, on a literal only the original method held; with no workers
 *  running a count that reaches zero frees on the spot, and the original
 *  method's next run sent its message to whatever had been given the
 *  entry (a BlockClosure, in the test).  Nothing here can tell a counted
 *  word from an uncounted one, so the old word is counted once more
 *  before the store releases it: a count left too high is the safe side
 *  of the error -- every collection rebuilds the counts from its walk,
 *  and the walk decides what lives -- where one too low frees a live
 *  object.  Concurrent stores into one slot keep that property: each
 *  release is of a word some store took out of the slot, after the
 *  increment of the storer that read it.
 */
static int
primitive_object_at_put(void)
{
    st_oop      method = ST_stack_value(2);
    st_oop      value  = ST_stack_value(0);
    uint32_t    field;

    if (!object_at_receiver_ok(method)
     || !field_index_arg(1, method_word_slots(method), &field))
        return 0;
    if (field == ST_METHOD_HEADER_INDEX
     && (!OM_is_int(value)
      || ST_header_literal_count(value)
         != ST_header_literal_count(OM_fetch_pointer(field, method))))
        return 0;
    OM_increase_ref(OM_fetch_pointer(field, method));
    OM_store_pointer(field, method, value);
    ST_pop_n(3);
    ST_push(value);
    return 1;
}

static int
primitive_new_method(void)
{
    st_oop      header = ST_stack_value(0);
    st_oop      cls    = ST_stack_value(2);
    st_int      bytecodes;
    uint32_t    literals;
    uint32_t    i;
    st_oop      method;

    if (!OM_is_int(header) || !integer_arg(1, &bytecodes) || bytecodes < 0)
        return 0;
    /*
     *  CompiledMethod and nothing else (Bugs07 INTERP-5).  The receiver was
     *  checked only for being present, and the result is a byte object
     *  whose leading bytes are written below as an oop: run on Array
     *  through withArgs:executeMethod:, it answered an Array with an
     *  8-byte body that Array's format says holds pointers, and `at: 2
     *  put:' wrote an oop at byte 8 of 8.  A byte subclass of CompiledMethod
     *  would be no better: the collector walks the literal frame only of
     *  an object whose class IS CompiledMethod, and objectAt: (68, 69)
     *  serves only that class, so a subclass's literals would be counted
     *  by nobody.  The only sender is CompiledMethod class itself.
     */
    if (cls != ST_CLASS_COMPILED_METHOD)
        return 0;
    literals = ST_header_literal_count(header);
    /*
     *  The header and the literal frame come first, then the bytecodes.  The
     *  stride is the object memory's pointer size, the same one the
     *  interpreter uses to find a method's first bytecode.
     *
     *  The sum is a uint32_t, so a bytecode count near 2^32 used to wrap
     *  it: `newMethod: 4294967288' asked for 0 bytes, and the header store
     *  below wrote 8 bytes into an object that had none -- a heap overflow
     *  the allocator caught later as `free(): invalid size'.  On the
     *  64-bit object memory the cast also truncated any count above 2^32.
     *  A count that does not fit beside the literal frame is refused
     *  before the sum is formed (Bugs5 INTERP-2).
     */
    if ((uint64_t) bytecodes
            > UINT32_MAX - (uint64_t) (literals + 1) * sizeof(st_oop))
        return 0;
    method = OM_instantiate_bytes(cls,
                (literals + 1) * (uint32_t) sizeof(st_oop)
                    + (uint32_t) bytecodes);
    if (!OM_is_present(method))
        return 0;
    OM_store_pointer(0, method, header);
    /*
     *  The literal frame starts as nils for the compiler to replace, as
     *  Squeak's does (Bugs07 INTERP-1b).  It was left as the allocation's
     *  zeros, and zero is no object: `(CompiledMethod newMethod: 8 header:
     *  2) literals' answered an Array of two of them, and printing it
     *  segfaulted.  objectAt: refuses such a word now, so without the nils
     *  reading a fresh method's literals would raise instead.
     */
    for (i = 1; i <= literals; ++i)
        OM_store_pointer(i, method, ST_NIL);
    ST_pop_n(3);
    ST_push(method);
    return 1;
}

/*  ----------  Bulk copy, primitive 105  ----------  */

static int
primitive_replace_from_to_with_starting_at(void)
{
    st_oop      target = ST_stack_value(4);
    st_oop      source = ST_stack_value(1);
    st_int      start;
    st_int      stop;
    st_int      from;
    uint64_t    count;
    uint64_t    n;
    int         target_bytes;
    int         source_bytes;
    int         downwards;
    om_shape    target_shape;
    om_shape    source_shape;

    if (!OM_is_present(target) || !OM_is_present(source))
        return 0;
    if (!integer_arg(3, &start) || !integer_arg(2, &stop)
     || !integer_arg(0, &from))
        return 0;
    if (start < 1 || stop < start - 1)
        return 0;
    target_bytes = !OM_pointer_bit(target);
    source_bytes = !OM_pointer_bit(source);
    if (target_bytes != source_bytes)
        return 0;               /*  no mixing pointers and bytes  */
    if (target_bytes && symbol_is_sealed(target))
        return 0;               /*  Bugs5 INTERP-7: see symbol_is_sealed  */

    /*
     *  A pointer object's indices start after its named instance
     *  variables, where at: and at:put: start them (Bugs07 KERNA-2).  This
     *  counted from the first field, which was right for the one pointer
     *  class it was ever meant for -- Array, with none -- and would have
     *  written index 1 of an OrderedCollection into its firstIndex, and
     *  index 1 of a Point into its x.  Nothing declared the primitive on
     *  a pointer class until OrderedCollection needed a block move in C:
     *  every insertion into the middle of one, and so every
     *  SortedCollection>>add: of data not already in order, moved the
     *  elements on one side of the slot one basicAt:put: at a time, and
     *  ten thousand random adds took 18 seconds.  Each object is offset by
     *  its OWN class's count, since the replacement need not be of the
     *  receiver's class, and an object with named fields and no indexed
     *  ones has no range at all; a byte object has no named fields.  The
     *  stores are still one counted exchange a slot, as at:put:'s are --
     *  a raw memmove would turn two workers racing on one collection, a
     *  fault in the program, into a reference count gone wrong, a fault
     *  in the memory.
     */
    memset(&target_shape, 0, sizeof target_shape);
    memset(&source_shape, 0, sizeof source_shape);
    if (!target_bytes) {
        target_shape = shape_of_object(target);
        source_shape = shape_of_object(source);
    }

    /*
     *  Both ranges are checked before anything moves, so that a request
     *  outside either object fails with the target as the caller had it.
     *  It used to be checked an element at a time, after the elements
     *  below the bad one had been written.
     *
     *  When the source IS the target and the range moves up -- a gap
     *  opened to insert something, `a replaceFrom: 2 to: 5 with: a
     *  startingAt: 1' -- copying from the bottom overwrites each element
     *  before it is read, and the first one smeared across the range:
     *  (1 1 1 1 1 6) for (1 1 2 3 4 6), on String and ByteArray here and
     *  on everything else in the Smalltalk method this primitive stands
     *  in for (Bugs6 KERNA-3).  That case is copied from the top down,
     *  which is memmove's rule; lib/Collections-Protocol's
     *  SequenceableCollection>>replaceFrom:to:with:startingAt: has the
     *  same test.  Any other overlap, and every copy between two
     *  objects, reads ahead of what it writes and goes from the bottom
     *  as before.
     */
    count = (uint64_t) (stop - start + 1);
    if (count) {
        uint64_t    target_length = target_bytes
                                  ? OM_fetch_byte_length(target)
                                  : indexable_length(target, &target_shape);
        uint64_t    source_length = source_bytes
                                  ? OM_fetch_byte_length(source)
                                  : indexable_length(source, &source_shape);

        if (from < 1 || (uint64_t) (start - 1) + count > target_length
         || (uint64_t) (from - 1) + count > source_length)
            return 0;
    }
    downwards = target == source && from < start;
    for (n = 0; n < count; ++n) {
        uint64_t    i          = downwards ? count - 1 - n : n;
        uint32_t    to_index   = (uint32_t) ((uint64_t) (start - 1) + i);
        uint32_t    from_index = (uint32_t) ((uint64_t) (from - 1) + i);

        if (target_bytes)
            OM_store_byte(to_index, target, OM_fetch_byte(from_index, source));
        else
            OM_store_pointer(target_shape.fixed + to_index, target,
                             OM_fetch_pointer(source_shape.fixed + from_index,
                                              source));
    }
    ST_pop_n(4);
    return 1;                   /*  answers the receiver  */
}

/*  ----------  Reflection, primitives 83 and 84  ----------
 *
 *  perform: is how the image dispatches on a selector it computed rather
 *  than wrote.  The text scanner uses it for every stop condition, so
 *  without these two nothing draws: the scanner fails, the error path tries
 *  to report which method failed, and that walk recurses until the object
 *  table is gone.  Neither has a Smalltalk fallback -- they cannot, since
 *  performing a send is exactly what they are for.
 */

static int
primitive_perform(void)
{
    uint32_t    argc = st_vm.argument_count;
    st_oop      selector;
    uint32_t    i;

    /*  The selector is the first argument, so there is always at least one. */
    if (argc < 1)
        return 0;
    selector = ST_stack_value(argc - 1);
    if (!OM_is_present(selector))
        return 0;
    /*
     *  The Blue Book's primitivePerform fails when the method the selector
     *  names does not take exactly the arguments given, and so does this
     *  (Bugs3 B5).  It used to shuffle and send regardless, and the send
     *  path's frame check then found `3 perform: #+' sending no arguments
     *  to a method that takes one, and stopped the interpreter -- and
     *  under -serve, the pool.  Failing here runs the 1983 fallback,
     *  which reaches perform:withArguments: and the error lib/ raises
     *  there.  The lookup is repeated by the send; perform: is not a path
     *  that cost was ever measured on.
     */
    if (!ST_argument_count_matches(ST_stack_value(argc), selector, argc - 1))
        return 0;

    /*
     *  Shuffle the real arguments down over the selector, leaving the stack
     *  exactly as an ordinary send of that selector would have left it.
     *
     *  Holding a count on the selector from before the shuffle until the
     *  send is made (Bugs10 OM-7).  The shuffle's first store goes over
     *  the selector's slot -- or, with no arguments, the pop leaves it
     *  above the stack pointer for the next push to release -- and from
     *  there it was held in this C local alone.  A Symbol is held by the
     *  Symbol table as well, but anything else ST_argument_count_matches
     *  lets through -- a selector in no method dictionary is accepted,
     *  since doesNotUnderstand: takes any -- had that slot for its only
     *  reference: a String computed from a request or a file, `obj perform:
     *  ('set', key, ':') with: v', the commonest mistake perform: is put
     *  to.  With no workers its count reached zero and it was freed on the
     *  spot, and the next allocation, the doesNotUnderstand's argument
     *  Array, was given its entry: the Message was built with the Array as
     *  its selector, `e message selector' answered `(4 )', and `e
     *  messageText' failed with `Strings only store Characters'.  The
     *  count goes back once the send is made; by then the Message holds
     *  the selector, counted, if one was made.  send_does_not_understand
     *  holds it across its own allocations, which a count does not do.
     */
    OM_increase_ref(selector);
    for (i = 0; i + 1 < argc; ++i)
        ST_stack_put(argc - 1 - i, ST_stack_value(argc - 2 - i));
    ST_pop_n(1);

    ST_send_selector(selector, argc - 1);
    OM_decrease_ref(selector);
    return 1;
}

static int
primitive_perform_with_arguments(void)
{
    st_oop      arguments;
    st_oop      selector;
    uint32_t    count;
    uint32_t    i;

    if (st_vm.argument_count != 2)
        return 0;
    arguments = ST_stack_value(0);
    selector  = ST_stack_value(1);
    if (!OM_is_present(arguments) || !OM_is_present(selector))
        return 0;
    if (OM_fetch_class(arguments) != ST_CLASS_ARRAY)
        return 0;
    count = OM_fetch_word_length(arguments);
    /*
     *  The count must be the method's (Bugs3 B5; see primitive_perform),
     *  and the elements must FIT (Bugs3 B1).  They are spread onto the
     *  sender's stack, which the compiler sized for the sender's own
     *  pushes and not for an Array of a length nobody knew at compile
     *  time: twelve arguments overflowed the frame at 18 slots and ended
     *  the run, eighteen segfaulted.  The selector and the Array are on the
     *  stack and come off first, so two of the slots are already paid for.
     *  Failing runs the fallback in lib/, which names the reason.
     */
    if (!ST_argument_count_matches(ST_stack_value(2), selector, count))
        return 0;
    /*
     *  Where they do not fit, a method with no primitive is activated with
     *  its arguments copied from the Array, which needs no room at all
     *  (Bugs08 INTERP-14; see ST_send_spread).  A method with a primitive
     *  needs them on the stack, as does a selector not understood here;
     *  those fail, and the fallback deals with them.
     */
    if (count > ST_stack_room() + 2)
        return ST_send_spread(selector, arguments);

    /*
     *  Drop the selector and the array, then spread the array out --
     *  holding the array while its elements are read.  A pop leaves the
     *  slot's reference where it was, and the first push into that slot
     *  releases it: when the stack held the Array's only reference, the
     *  second element pushed freed the Array and the third was read out
     *  of memory the collector had already handed on.  ASAN saw it as a
     *  heap-buffer-overflow into the free list's own worklist, on
     *  `nil perform: #a1:a2:a3: withArguments: (Array new: 3)'.  The
     *  same shape is in primitives 82 and 188.
     */
    OM_increase_ref(arguments);
    OM_increase_ref(selector);      /*  as in 83 (Bugs10 OM-7)  */
    ST_pop_n(2);
    for (i = 0; i < count; ++i)
        ST_push(OM_fetch_pointer(i, arguments));
    OM_decrease_ref(arguments);

    ST_send_selector(selector, count);
    OM_decrease_ref(selector);
    return 1;
}

/*
 *  188: withArgs:executeMethod: -- run a CompiledMethod that is installed
 *  nowhere.  Pharo's number and Pharo's name.
 *
 *  1983's Compiler evaluates an expression by compiling it under the
 *  selector #DoIt, installing THAT in the receiver's class, sending it,
 *  and removing it again.  One slot in one method dictionary, for every
 *  evaluation in the image: eight workers evaluating `3 + 4' at once lost
 *  138 of 800 answers, each a worker whose DoIt another worker had already
 *  removed, and a nil from the doesNotUnderstand that followed.  Locking
 *  the three steps would serialize every evaluation behind every other
 *  and fail the moment an evaluated expression evaluated something.
 *  Reorganize instead: with this, the method is run from the compiler's
 *  hand and nothing shared is touched.
 *
 *  Fails, and so falls back to the Smalltalk body, when the arguments are
 *  not an Array, the method is not a CompiledMethod, or the count does
 *  not match what the method's header says -- the interpreter would stop
 *  the image on a mismatch, so it is refused here first.
 */
static int
primitive_execute_method(void)
{
    st_oop      arguments = ST_stack_value(1);
    st_oop      method    = ST_stack_value(0);
    uint32_t    count;
    uint32_t    i;

    if (st_vm.argument_count != 2)
        return 0;
    /*  A CompiledMethod with the header and literals its header claims:
     *  the send path trusts both from here on (Bugs5 INTERP-4).  */
    if (!OM_is_present(arguments) || !ST_method_shaped(method)
     || OM_fetch_class(arguments) != ST_CLASS_ARRAY)
        return 0;
    count = OM_fetch_word_length(arguments);
    if (ST_method_argument_count(method) != count)
        return 0;
    /*  And the elements must fit the sender's frame: Bugs3 B1, as 84 --
     *  or the method must have no primitive, and is then activated from
     *  the Array (Bugs08 INTERP-14).  */
    if (count > ST_stack_room() + 2)
        return ST_execute_method_spread(method, arguments);
    /*
     *  Held across the spread, for the reason given in primitive 84; and
     *  the method from before the spread until it has been run (Bugs10
     *  OM-8), as 83 and 84 hold their selector (OM-7).  The second
     *  element pushed lands in the method's slot and releases it, and a
     *  method the stack alone referred to -- `3 withArgs: #(4 5)
     *  executeMethod: aMethod copy' -- was then freed on the spot with no
     *  workers (-eval, -bootstrap, the desktop), and ST_execute_method
     *  read its header out of the 16-byte block a free entry keeps: the
     *  send was `2 arguments sent to #withArgs:executeMethod:, which
     *  expects 0' and a MessageNotUnderstood, where the same method in a
     *  temporary answered 12.  The activation's context holds the method
     *  once it is made, and a primitive that succeeds is done with it.
     */
    OM_increase_ref(arguments);
    OM_increase_ref(method);
    ST_pop_n(2);
    for (i = 0; i < count; ++i)
        ST_push(OM_fetch_pointer(i, arguments));
    OM_decrease_ref(arguments);
    ST_execute_method(method, count);
    OM_decrease_ref(method);
    return 1;
}

/*  ----------  Identity and class, primitives 110 and 111  ----------  */

static int
primitive_equivalent(void)
{
    return answer_boolean(ST_stack_value(1) == ST_stack_value(0), 2);
}

static int
primitive_class(void)
{
    st_oop  cls = OM_fetch_class(ST_stack_value(0));

    ST_pop_n(1);
    ST_push(cls);
    return 1;
}

/*
 *  ----------  What Pharo's Kernel asks for  ----------
 *
 *  Every one of these was named by "st2026 -primitives" over Pharo's Kernel.
 *  That is what the report is for: it turned an unbounded question into a
 *  list, and a list can be worked down.
 *
 *  What is NOT here is as deliberate, and is in doc/PHARO-INTAKE.md by
 *  number: primitives this memory cannot honour, and primitives that are
 *  optimisations of Smalltalk that already works.
 */

/*
 *  58 and 59: ln and exp.
 *
 *  Not decoration.  Without them the image falls back to the Taylor series
 *  in the 1983 Float>>ln and Float>>exp, which stop at
 *  MathApproximationEpsilon and carry their own error on top of the
 *  representation's.  Pharo's doctest for "2 raisedTo: 1/12" is what
 *  noticed.
 */
static int
primitive_float_ln(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    if (!(value > 0.0))
        return 0;               /*  the image's own code raises for these  */
    return answer_float(log(value), 1);
}

static int
primitive_float_exp(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    return answer_float(exp(value), 1);
}

/*
 *  55, 56 and 57: sqrt, sin and arcTan -- and 223 and 224, cos and tan.
 *
 *  The same argument as 58 and 59 above, and the audit that forced it is
 *  worth stating.  Float class>>initialize in the 1983 source assigns
 *  `Pi _ 3.14159' and five-digit coefficient tables for sin, tan, exp and
 *  ln, which was right for the twenty-four bit mantissa Chapter 30 had.
 *  This memory's Float is a double, so once ln and exp moved onto
 *  primitives the system answered SEVENTEEN correct digits for some
 *  functions and SIX for others, with nothing to say which one a caller
 *  was getting: `1.0 cos' was 0.5403011272718037 where the answer is
 *  0.5403023058681398, and `Float pi' printed 3.14159 in a system whose
 *  printer now shows every digit it has.  Errors from 4e-8 to 4.7e-5, in
 *  a form that looks like precision.
 *
 *  55, 56 and 57 are the Blue Book's own numbers for these three, the same
 *  block 58 and 59 came from, so ported source that says `<primitive: 56>'
 *  means what it says here.
 *
 *  THE BLUE BOOK HAS NO NUMBER FOR COS, TAN, ARCSIN OR ARCCOS, and neither
 *  does Squeak or Pharo: all three derive them from sin and arcTan --
 *  `cos(x) = sin(x + pi/2)', `tan = sin/cos', `arcSin(x) = arcTan(x/sqrt(1
 *  - x*x))', `arcCos = pi/2 - arcSin'.  Those derivations were MEASURED
 *  before they were rejected, and each loses digits somewhere:
 *
 *    cos    at x = 1e6, sin(x + pi/2) answers 0.9367521275136697 where cos
 *           is 0.9367521275331447 -- nine digits instead of sixteen,
 *           because adding a rounded pi/2 spends what the argument's own
 *           exponent has already spent.  Angles accumulate, which is
 *           exactly when x gets large.
 *    tan    sin/cos is an ulp out at x = 1.0: 1.557407724654902 for
 *           1.5574077246549023.
 *    arcSin near the ends of its domain: at x = 0.99999999 the arcTan form
 *           answers 1.570654905438225 for 1.5706549054381862, ten digits.
 *    arcCos at x = 0.5, pi/2 - arcSin answers 1.0471975511965976 for
 *           1.0471975511965979.
 *
 *  So the four get numbers of their own -- 224 to 227, from the stretch
 *  above ST_PRIMITIVE_STRING_HASH that neither the Blue Book nor Squeak
 *  assigns -- chosen so no ported source can already mean something else
 *  by them, which is the rule the collision doc/PHARO-INTAKE.md records
 *  over primitive 249 exists to state.
 *
 *  Each fails for a receiver that is not a Float and, where the function
 *  has no answer, for a receiver outside its domain -- so the image's own
 *  1983 fallback runs and raises the sentence it always raised.
 */
static int
primitive_float_sqrt(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    if (!(value >= 0.0))
        return 0;               /*  negative, or a NaN: the image raises  */
    return answer_float(sqrt(value), 1);
}

static int
primitive_float_sin(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    return answer_float(sin(value), 1);
}

static int
primitive_float_arc_tan(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    return answer_float(atan(value), 1);
}

static int
primitive_float_cos(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    return answer_float(cos(value), 1);
}

/*
 *  233: Float>>log, the base-ten logarithm, through the C library's log10.
 *
 *  1983 derives it as `self ln / 10.0 ln', and the quotient of two
 *  correctly rounded numbers is not itself correctly rounded: `1000.0 log'
 *  answered 2.9999999999999996, and `1000 log' with it (Bugs3 B39) -- in
 *  the one place a base-ten logarithm is asked for, which is to count
 *  digits.  log10 is exact for every power of ten a double can hold.  This
 *  system's own number, beside cos, tan, arcSin and arcCos, which are
 *  primitives for the same reason.  A non-positive receiver is left to the
 *  Smalltalk fallback, which raises in ln exactly as it always did.
 */
static int
primitive_float_log10(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    if (!(value > 0.0))
        return 0;
    return answer_float(log10(value), 1);
}

static int
primitive_float_tan(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    return answer_float(tan(value), 1);
}

static int
primitive_float_arc_sin(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    if (!(value >= -1.0 && value <= 1.0))
        return 0;               /*  out of domain, or a NaN: the image raises  */
    return answer_float(asin(value), 1);
}

static int
primitive_float_arc_cos(void)
{
    double  value;

    if (!float_value(ST_stack_value(0), &value))
        return 0;
    if (!(value >= -1.0 && value <= 1.0))
        return 0;
    return answer_float(acos(value), 1);
}

/*
 *  Float>>raisedTo: a Float, which is C's pow.
 *
 *  1983 computes it as `(exponent * self ln) exp' -- two transcendentals
 *  where one would do -- so `10 raisedTo: 2.0' answered 100.00000000000004
 *  and `2 raisedTo: 0.5' was not `2 sqrt'.  Pharo does the same thing, so
 *  this is not a conformance failure; it is simply less accurate than the
 *  machine can be for free.  pow is correctly rounded for the exact cases
 *  on every libm worth the name, and no worse than the logarithm elsewhere.
 *
 *  It fails for a negative receiver with a fractional exponent, where the
 *  answer is not real, and for a receiver of zero with a negative one --
 *  the two cases where pow answers a NaN or an infinity.  The image's own
 *  1983 body then runs and raises whatever it always raised.
 */
static int
primitive_float_raised_to(void)
{
    double  base;
    double  exponent;
    double  answer;

    if (!float_value(ST_stack_value(1), &base))
        return 0;
    if (!float_value(ST_stack_value(0), &exponent))
        return 0;
    answer = pow(base, exponent);
    if (answer != answer)               /*  a NaN: not a real answer  */
        return 0;
    if (base == 0.0 && exponent < 0.0)
        return 0;
    return answer_float(answer, 2);
}

/*
 *  228: compile source into a CompiledMethod, in the running image.
 *
 *  The image had a second compiler -- 1983's, in Smalltalk -- and it did not
 *  agree with this one: it gives blocks Chapter 27's BlockContext where the
 *  C compiler gives them closures, so the same text meant one thing when it
 *  was compiled INTO the image and another when it was recompiled inside it.
 *  A Tonel service file reloaded on a running server is the case that made
 *  it matter.  This is the door that lets the image reach the code generator
 *  it was built with; see src/compiler/image_compile.c for the whole
 *  argument and for what the compile needs that the bootstrap's context
 *  cannot give it.
 *
 *  Five arguments, and none of them is a convenience:
 *
 *    source       the text, a String
 *    class        the Behavior it is being compiled for, or nil
 *    ivarNames    that class's allInstVarNames, computed by the IMAGE so
 *                 that what is in scope has one definition and not two
 *    association  an Association whose value is the class, for a super
 *                 send, or nil
 *    noPattern    true for a doIt: no pattern line, and the last
 *                 statement's value is the answer
 *
 *  and a sixth when the caller says so:
 *
 *    blueBook     true to compile in the Blue Book dialect -- blocks as
 *                 Chapter 27's blockCopy: and BlockContext -- rather than
 *                 the closures dialect every compile in a running image
 *                 is otherwise made in.  Nothing installs a method made
 *                 this way.  It is for the debugger, which asks this
 *                 compiler where each send of a method came from and
 *                 believes the answer only for a source that compiles to
 *                 the method's own bytes: every profile compiles sources/
 *                 in the Blue Book dialect, so for the 1983 methods that
 *                 hold a block only a Blue Book compile can agree, and with
 *                 five arguments none did -- the Debugger selected nothing
 *                 in any frame of them (Bugs08 GUI-9).  The count tells the
 *                 two forms apart, as it does for 132, so a five-argument
 *                 caller is answered exactly as before.
 *
 *  Answers an Array of six, always, because a compile that fails is an
 *  ordinary outcome and not a primitive failure:
 *
 *    1  the CompiledMethod, or nil
 *    2  its selector as a Symbol, or nil
 *    3  the message, or nil when it succeeded
 *    4  the line the message is about, one-relative
 *    5  the CHARACTER POSITION, one-relative, which is what an editor
 *       needs -- Compiler>>notify:at: selects the text there
 *    6  the name, when the failure was an undeclared variable, so the
 *       caller can declare it and compile again -- which is what the
 *       image's own Encoder does when there is no editor to ask a person
 *
 *  THE CALLER MUST HOLD THE IMAGE'S SYMBOL LOCK.  Interning here goes
 *  through the bootstrap's table, which has no lock of its own, while the
 *  image's Symbol class>>intern: holds LibraryLocks' Symbol mutex; the two
 *  are serialised only if this side takes the same one.  Two workers
 *  interning one new selector make two Symbols, and a Symbol that is not
 *  identical to itself cannot be found as a selector.
 */
static int
primitive_compile_method(void)
{
    uint32_t            argc = st_vm.argument_count;
    uint32_t            extra;
    st_oop              source;
    st_oop              class_oop;
    st_oop              ivar_names;
    st_oop              assoc;
    st_oop              no_pattern;
    int                 dialect = ST_DIALECT_CLOSURES;
    st_compile_result   res;
    st_oop              answer;
    st_oop              text;
    int                 status;

    /*
     *  Five arguments, or six with the dialect last; anything else is not
     *  this primitive's call, and the count is checked before the stack is
     *  read because the table lets every count through to here.
     */
    if (argc != 5 && argc != 6)
        return 0;
    extra = argc - 5;
    source     = ST_stack_value(4 + extra);
    class_oop  = ST_stack_value(3 + extra);
    ivar_names = ST_stack_value(2 + extra);
    assoc      = ST_stack_value(1 + extra);
    no_pattern = ST_stack_value(0 + extra);
    if (extra) {
        st_oop  blue_book = ST_stack_value(0);

        if (blue_book != ST_TRUE && blue_book != ST_FALSE)
            return 0;
        if (blue_book == ST_TRUE)
            dialect = ST_DIALECT_BLUE_BOOK;
    }

    if (!OM_is_object(source) || OM_pointer_bit(source))
        return 0;

    /*
     *  The answer Array is made and pushed BEFORE the compile, because the
     *  method the compile answers is held in C alone until it is stored
     *  here, and an allocation between the two could run a collection.  A
     *  context's stack is marked up to its stack pointer, so a push is all
     *  it takes to make the Array reachable.  The literals made on the way
     *  are the compiler's own roots now (COMPILE_visit_roots); the 256-slot
     *  guard Array that used to be pushed here held the first 256 of them
     *  and left the rest to be freed under a -serve compile by any other
     *  worker's allocation (Bugs6 COMP-2).
     */
    answer = OM_instantiate_pointers(ST_CLASS_ARRAY, 8);
    if (!OM_is_object(answer))
        return 0;
    ST_push(answer);

    status = IMGC_compile(source, class_oop, ivar_names, assoc,
                          no_pattern == ST_TRUE, dialect, &res);
    if (status == 0) {
        OM_store_pointer(0, answer, res.method);
        text = BOOT_intern_symbol(res.selector, NULL);
        OM_store_pointer(1, answer, text);
        /*
         *  Seventh, what each frame of the method holds, slot by slot --
         *  the debugger's names for a context's temporaries, which only
         *  this compiler knows (see describe_frames in compiler.c; Bugs07
         *  X-27).  Made after the method is safe in the Array, as the
         *  selector is.
         */
        text = BOOT_make_string(res.frame_names, NULL);
        OM_store_pointer(6, answer, text);
        /*
         *  Eighth, where each send and each ^ came from in the source --
         *  the debugger's map from a frame's pc to the message it shows
         *  selected, which only the compiler that laid the bytes out can
         *  give (see note_source in compiler.c; Bugs07 X-26).
         */
        text = BOOT_make_string(res.source_map, NULL);
        OM_store_pointer(7, answer, text);
    }  else  {
        text = BOOT_make_string(res.error, NULL);
        OM_store_pointer(2, answer, text);
        OM_store_pointer(3, answer, OM_int_oop((st_int) res.error_line));
        OM_store_pointer(4, answer,
                         OM_int_oop((st_int) res.error_offset + 1));
        if (res.undeclared[0]) {
            text = BOOT_make_string(res.undeclared, NULL);
            OM_store_pointer(5, answer, text);
        }
    }
    /*
     *  The rooting push comes off, then the receiver and its five or six
     *  arguments, and the answer goes where the receiver was -- which is
     *  what every primitive leaves behind.  Popping the arguments and not
     *  the receiver left TWO values where the send expected one, and the
     *  caller's stack was off by one from there on: the first symptom was
     *  addSelector:withMethod: sending #asOop to something that was not a
     *  Symbol.  Nothing is allocated between the pop and the push, so the
     *  answer needs no root across it.
     */
    ST_pop_n(1);                    /*  the answer  */
    ST_pop_n(argc + 1);             /*  the arguments and the receiver  */
    ST_push(answer);
    return 1;
}

/*  132: does this object hold that one in one of its fields?  */
static int
primitive_inst_vars_include(void)
{
    st_oop      receiver = ST_stack_value(1);
    st_oop      wanted = ST_stack_value(0);
    uint32_t    n;
    uint32_t    i;

    if (!OM_is_object(receiver) || !OM_pointer_bit(receiver))
        return answer_boolean(0, 2);
    n = OM_fetch_word_length(receiver);
    for (i = 0; i < n; ++i) {
        if (OM_fetch_pointer(i, receiver) == wanted)
            return answer_boolean(1, 2);
    }
    return answer_boolean(0, 2);
}

/*
 *  Whether an object still has the class, the kind of body and the length
 *  a copy of it was sized from, after the copy was allocated (Bugs10
 *  OM-5).  An allocation is a safepoint -- it may collect, or park for
 *  another worker's safepoint first -- and what another worker runs there
 *  runs in the middle of the primitive: a two-way become: of the
 *  receiver, which nothing refuses for an ordinary object, gives it
 *  another body between the length read and the loop that copies that
 *  many fields, and the loop read past the new one -- for a byte body,
 *  with an oop's stride -- and stored what it found as object pointers,
 *  each counted.  An oop survives an allocation; a length does not.  The
 *  copy made for the old body is left to the collector, since nothing
 *  refers to it, and the primitive starts again from the body there is
 *  now, as if the become: had come first.
 */
static int
body_moved(st_oop p, st_oop cls, int pointers, int words, uint32_t n)
{
    if (OM_fetch_class(p) != cls
     || (OM_pointer_bit(p) != 0) != pointers
     || (OM_words_bit(p) != 0) != words)
        return 1;
    return (pointers || words ? OM_fetch_word_length(p)
                              : OM_fetch_byte_length(p)) != n;
}

/*  148: a shallow copy -- same class, same fields, new identity.  */
static int
primitive_shallow_copy(void)
{
    st_oop      receiver = ST_stack_value(0);
    st_oop      cls;
    st_oop      copy;
    uint32_t    i;

    if (!OM_is_object(receiver))
        return 0;               /*  a SmallInteger is already its own copy */
retry:
    cls = OM_fetch_class(receiver);
    if (OM_pointer_bit(receiver)) {
        uint32_t    n     = OM_fetch_word_length(receiver);
        om_shape    shape = shape_of_class(cls);

        /*
         *  In the shape its class asks for, not always an ordinary object.
         *  A copy used to be allocated with OM_instantiate_pointers
         *  whatever the receiver was, so `aWeakArray copy' answered an
         *  Array that happened to have WeakArray as its class -- strong in
         *  every slot -- and WeakKeyDictionary>>postCopy, which copies
         *  every association, turned a copied weak dictionary into one
         *  that holds its keys for ever.  The whole point of the class was
         *  lost in the one message that is supposed to preserve it
         *  (Bugs4 MEM-2).
         */
        if (shape.ephemeron)
            copy = OM_instantiate_ephemeron(cls, n);
        else if (shape.weak)
            copy = OM_instantiate_weak(cls, n,
                                       shape.fixed < n ? shape.fixed : n);
        else
            copy = OM_instantiate_pointers(cls, n);
        if (!OM_is_object(copy))
            return 0;
        if (body_moved(receiver, cls, 1, 0, n))
            goto retry;
        for (i = 0; i < n; ++i)
            OM_store_pointer(i, copy, OM_fetch_pointer(i, receiver));
    }  else if (OM_words_bit(receiver))  {
        /*
         *  A word object's length is in words.  It was copied as that many
         *  BYTES into a byte object: half the body, a different format,
         *  and basicAt:put: on the copy still indexing the whole length --
         *  past the end of its allocation, until malloc noticed (Bugs5
         *  OM-4).
         */
        uint32_t    n = OM_fetch_word_length(receiver);

        copy = OM_instantiate_words(cls, n);
        if (!OM_is_object(copy))
            return 0;
        if (body_moved(receiver, cls, 0, 1, n))
            goto retry;
        for (i = 0; i < n; ++i)
            OM_store_word(i, copy, OM_fetch_word(i, receiver));
    }  else  {
        uint32_t    n = OM_fetch_byte_length(receiver);

        copy = OM_instantiate_bytes(cls, n);
        if (!OM_is_object(copy))
            return 0;
        if (body_moved(receiver, cls, 0, 0, n))
            goto retry;
        for (i = 0; i < n; ++i)
            OM_store_byte(i, copy, OM_fetch_byte(i, receiver));
    }
    ST_pop_n(1);
    ST_push(copy);
    return 1;
}

/*
 *  159: hashMultiply, the scrambling step the Smalltalk hashes are built
 *  on.  Squeak's exact arithmetic -- 28 bits, times 1664525 -- because
 *  ported code compares hashes against values computed elsewhere.
 */
static int
primitive_hash_multiply(void)
{
    st_oop      receiver = ST_stack_value(0);
    uint32_t    value;

    if (!OM_is_int(receiver))
        return 0;
    value = (uint32_t) (OM_int_value(receiver) & 0x0FFFFFFF);
    value = (value * 1664525u) & 0x0FFFFFFFu;
    return answer_positive(value, 1);
}

/*
 *  223: the hash of a String, over every byte of it.  This system's own.
 *
 *  1983's String>>hash read three bytes -- the first character, the
 *  second-to-last and the length -- chosen so that the answer stayed a
 *  16-bit SmallInteger on the Alto.  On a Dictionary keyed by Strings that
 *  look alike it is not a hash at all: 'key1'..'key200' produce eleven
 *  distinct values, and filling a Dictionary with a thousand such keys took
 *  700ms, quadratically, which is how it was found (doc/JSON.md).
 *
 *  A primitive rather than a loop in bytecodes because a hashed collection
 *  hashes the key on EVERY at:, and a loop over the characters interpreted
 *  would cost more than the probe it exists to shorten.  The method in
 *  lib/Collections-Protocol/String.extension.st keeps the same loop in
 *  Smalltalk as its fallback, and the bootstrap keeps the same function in
 *  C to place symbols in the library's table; tests/unit/test_image.c
 *  holds all three equal, since a copy that is merely believed is a bug
 *  with a long fuse.
 *
 *  The function is FNV-1a over the bytes, 32 bits wide, then the high half
 *  folded into the low half and the top four bits dropped.
 *
 *  FNV-1a because it is short enough to write in Smalltalk EXACTLY: each
 *  step is a 32-bit value times a 24-bit prime, which is a SmallInteger
 *  here, so the fallback needs no LargePositiveInteger to agree with this.
 *  And because multiplying by an odd constant is a bijection modulo 2^32,
 *  two strings that differ only in their last byte never share a hash.
 *
 *  The fold because of where the hash goes.  1983's Set and Dictionary
 *  choose a bucket by `hash \\ basicSize', and basicSize starts at 32 and
 *  doubles -- a power of two, so only the LOW bits of the hash ever choose
 *  a bucket.  A multiply carries information upward and never down: the
 *  low five bits of the product depend on the low five bits of the operand
 *  alone.  Without the fold 'a' and 'A', which differ in bit 5 and nothing
 *  else, would share a bucket in every 32-slot Set, and so would any two
 *  strings whose last characters differ only in case.  Folding the top
 *  sixteen bits down puts every bit of every byte into the bits a bucket
 *  is chosen by.
 *
 *  28 bits, so that this and hashMultiply above agree about how wide a
 *  hash is; ported code combines the two.
 */
uint32_t
ST_string_hash_text(const void *bytes, size_t length)
{
    const uint8_t  *p = (const uint8_t *) bytes;
    uint32_t        h = 2166136261u;
    size_t          i;

    for (i = 0; i < length; ++i)
        h = (h ^ p[i]) * 16777619u;
    return (h ^ (h >> 16)) & 0x0FFFFFFFu;
}

uint32_t
ST_string_hash_object(st_oop string)
{
    uint32_t    length = OM_fetch_byte_length(string);
    uint32_t    h = 2166136261u;
    uint32_t    i;

    for (i = 0; i < length; ++i)
        h = (h ^ OM_fetch_byte(i, string)) * 16777619u;
    return (h ^ (h >> 16)) & 0x0FFFFFFFu;
}

/*
 *  Any byte-indexed receiver, not only a String: a Symbol is one, and
 *  Symbol>>stringhash is `^super hash'.  A pointer or word object fails,
 *  which runs the Smalltalk body, which sends at: and asciiValue and will
 *  say what is wrong in its own words.
 */
static int
primitive_string_hash(void)
{
    st_oop      receiver = ST_stack_value(0);
    om_shape    shape;

    if (!OM_is_object(receiver))
        return 0;
    shape = shape_of_object(receiver);  /*  Bugs07 INTERP-2  */
    if (shape.pointers || shape.words || !shape.indexable)
        return 0;
    return answer_positive(ST_string_hash_object(receiver), 1);
}

/*
 *  220: String>>indexOfSubstring:startingAt:, in C.
 *
 *  The Smalltalk search is quadratic -- every position compared with the
 *  whole pattern -- and was written for selectors and lines of text, where
 *  that is the fastest thing there is.  Then HttpRequest>>parseParts used
 *  it to find a stranger's boundary in a stranger's body, before anything
 *  had been authenticated: a 100 KB body with a 50-character boundary was
 *  2.4 seconds of a worker, a 300 KB body with a 2,000-character one held
 *  the worker past sixty seconds with no reply, and maxConnections of them
 *  would hold every worker (Bugs6 NET-1).  The boundary is capped at RFC
 *  2046's seventy characters where it is read; this is the other half, a
 *  search whose mismatch costs one comparison.
 *
 *  memchr to the next byte that could begin a match and memcmp to confirm
 *  it, over the contiguous bytes the threaded memory keeps.  Not memmem,
 *  which is a GNU extension the Windows build has no declaration for; and
 *  with the pattern bounded at the one caller that takes it from a
 *  stranger, this is linear in the body with a small constant -- a
 *  megabyte of the worst case, every byte a candidate that fails on the
 *  last of seventy, is some ten milliseconds.  The Blue Book memory packs
 *  two bytes to a word, high byte first, so there the bytes are fetched
 *  one at a time; it is the validation build and the shape is what
 *  matters, not the speed.
 *
 *  Strings and Symbols only, on both sides.  Their at: answers Characters,
 *  which are unique, so `=' on two of them is the equality of their bytes
 *  and the C answer is the Smalltalk one.  A ByteArray's at: answers
 *  Integers, which are never = to a Character, so a ByteArray receiver with
 *  a String argument must answer 0, and does, in Smalltalk, because this
 *  fails for it; a subclass of String takes the same road.  The fallback
 *  gives the same answers as this for everything this accepts: an empty
 *  pattern is found at start, a start past the last possible match is 0,
 *  and a start below 1 fails here so that the fallback's at: raises as it
 *  always did.
 */
static int
is_a_string(st_oop p)
{
    return OM_is_object(p) && OM_fetch_class(p) == ST_CLASS_STRING;
}

static int
primitive_index_of_substring(void)
{
    st_oop      receiver = ST_stack_value(2);
    st_oop      pattern  = ST_stack_value(1);
    st_oop      start    = ST_stack_value(0);
    uint32_t    text_size;
    uint32_t    needle_size;
    uint32_t    at;
    uint32_t    last;
    st_int      from;

    if (!(is_a_string(receiver) || is_a_symbol(receiver))
     || !(is_a_string(pattern) || is_a_symbol(pattern))
     || !OM_is_int(start))
        return 0;
    from = OM_int_value(start);
    /*
     *  A start before the beginning means the beginning, as
     *  findString:startingAt: has it (Bugs4 COLL-5): failing the
     *  primitive sent `startingAt: 0' to the Smalltalk fallback, whose
     *  loop raised SubscriptOutOfBounds (Bugs6 KERNA-12).
     */
    if (from < 1)
        from = 1;
    text_size   = OM_fetch_byte_length(receiver);
    needle_size = OM_fetch_byte_length(pattern);
    if (needle_size == 0)
        return answer_integer(from, 3);
    if ((uint64_t) from > (uint64_t) text_size || needle_size > text_size)
        return answer_integer(0, 3);
    at   = (uint32_t) (from - 1);
    last = text_size - needle_size;             /*  the last start, 0-based  */
#if defined(ST_OM_MT)
    {
        const uint8_t  *text   = (const uint8_t *) OM_word_base(receiver);
        const uint8_t  *needle = (const uint8_t *) OM_word_base(pattern);

        while (at <= last) {
            const uint8_t  *hit = memchr(text + at, needle[0], last - at + 1);

            if (!hit)
                break;
            at = (uint32_t) (hit - text);
            if (memcmp(hit, needle, needle_size) == 0)
                return answer_integer((st_int) at + 1, 3);
            ++at;
        }
    }
#else
    for (; at <= last; ++at) {
        uint32_t    j;

        for (j = 0; j < needle_size; ++j)
            if (OM_fetch_byte(at + j, receiver) != OM_fetch_byte(j, pattern))
                break;
        if (j == needle_size)
            return answer_integer((st_int) at + 1, 3);
    }
#endif
    return answer_integer(0, 3);
}


/*
 *  ----------  Integer class>>magnitudeOfDigits:radix:, primitive 238  ----------
 *
 *  The value a run of digit characters spells in a radix from 2 to 36,
 *  as a non-negative Integer: a SmallInteger when it fits one, else a
 *  LargePositiveInteger.  The arithmetic of Integer class>>
 *  valueOfDigits:radix:negated: in lib/Kernel-Protocol, done in C.
 *
 *  That method folds nine decimal digits at a time into an Array of
 *  SmallInteger limbs, which is a pass over every limb so far for each
 *  chunk of digits: quadratic in the length, and interpreted, so a numeral
 *  of sixteen thousand digits took about a second and a hundred thousand
 *  over half a minute -- the cost any caller pays that converts a
 *  stranger's digits without bounding them first (Bugs07 X-21).  The loop
 *  here is the same loop over 32-bit limbs with a 64-bit product, which is
 *  still quadratic but over a thousand times cheaper: a hundred thousand
 *  digits in 24 ms, a million in two and a half seconds.  A
 *  divide-and-conquer conversion is only faster than this with a
 *  multiplication faster than schoolbook, which this system does not
 *  have.
 *
 *  The digits are copied out of the object memory and the work is done in
 *  a WORKER_enter_native region (worker.h), so a long conversion holds up
 *  no collection on another core; the answer is built after leaving it.
 *
 *  The primitive FAILS -- and the Smalltalk method below it runs, which
 *  answers the same -- for anything it was not written for: digits that
 *  are not a String or a Symbol, a character that is not a digit of the
 *  radix (as Character>>digitValue reads them, either case of letter), a
 *  radix outside 2 to 36, or no memory for the limbs.
 *
 *  And for more work than DIGITS_BUDGET (Bugs08 FIXES-1).  Nothing can
 *  stop a primitive: a terminate, a signalException: and a watchdog all
 *  land at a bytecode, and on one thread no other process runs at all,
 *  a higher-priority one included, until it answers.  A million digits
 *  were two and a half seconds of that.  The work is the digits times
 *  the limbs the answer can need, and the budget is about fifty
 *  milliseconds of it -- a hundred thousand decimal digits.  Past it the
 *  method converts in pieces, each piece one call of the THREE-argument
 *  form, which folds its digits into an Integer it is handed: (acc times
 *  radix to the piece's length) plus the piece.  Between the calls the
 *  process runs bytecodes and can be stopped.  The method sizes each piece
 *  by the same arithmetic as the test below, so a piece is never refused
 *  for its size.
 */
#define DIGITS_BUDGET       ((uint64_t) 1 << 31)

static uint32_t    *magnitude_limbs_of(st_oop p, size_t *count, int *negative);

static int
digit_value_of(unsigned c)
{
    if (c >= '0' && c <= '9')
        return (int) (c - '0');
    if (c >= 'A' && c <= 'Z')
        return (int) (c - 'A') + 10;
    if (c >= 'a' && c <= 'z')
        return (int) (c - 'a') + 10;
    return -1;
}

/*
 *  Answer the non-negative Integer whose 32-bit limbs, least significant
 *  first, are limbs[0 .. used - 1] -- a SmallInteger when it fits one,
 *  else a LargePositiveInteger with no zero byte on top -- popping pop.
 *  Fails only for want of memory.  For 238 and 211.
 */
static int
answer_magnitude_limbs(const uint32_t *limbs, size_t used, uint32_t pop)
{
    uint32_t    top, bytes;
    st_oop      big;
    size_t      k;

    while (used > 0 && limbs[used - 1] == 0)
        --used;
    if (used <= 2)
        return answer_positive(used == 0 ? 0
                               : (uint64_t) limbs[0]
                                 | (used == 2 ? (uint64_t) limbs[1] << 32 : 0),
                               pop);
    top = limbs[used - 1];
    bytes = (uint32_t) (used - 1) * 4;
    while (top != 0) {
        ++bytes;
        top >>= 8;
    }
    big = OM_instantiate_bytes(ST_CLASS_LARGE_POSITIVE_INTEGER, bytes);
    if (!OM_is_present(big))
        return 0;
    for (k = 0; k < bytes; ++k)
        OM_store_byte((uint32_t) k, big,
                      (uint8_t) (limbs[k / 4] >> ((k % 4) * 8)));
    ST_pop_n(pop);
    ST_push(big);
    return 1;
}

static int
primitive_magnitude_of_digits(void)
{
    uint32_t        argc = st_vm.argument_count;
    st_oop          digits, base;
    st_int          radix;
    uint32_t        n, i, bits, chunk_digits;
    uint64_t        chunk;
    unsigned char  *text;
    uint32_t       *limbs, *start = NULL;
    size_t          capacity, used = 0, nstart = 0;
    int             bad = 0, negative_start = 0;

    if (argc != 2 && argc != 3)
        return 0;
    digits = ST_stack_value(argc - 1);
    base   = ST_stack_value(argc - 2);
    if (!(is_a_string(digits) || is_a_symbol(digits)) || !OM_is_int(base))
        return 0;
    radix = OM_int_value(base);
    if (radix < 2 || radix > 36)
        return 0;
    n = OM_fetch_byte_length(digits);

    /*  The largest power of the radix below 2^32: a limb times it plus a
     *  carry below it stays under 2^64.  */
    chunk = (uint64_t) radix;
    chunk_digits = 1;
    while (chunk * (uint64_t) radix <= UINT32_MAX) {
        chunk *= (uint64_t) radix;
        ++chunk_digits;
    }
    /*  bits is at least log2(radix), so the limbs cannot run short.  */
    for (bits = 0; (1u << bits) < (uint32_t) radix; ++bits)
        ;
    /*  The Integer the digits are folded into: a SmallInteger of at least
     *  0 or a LargePositiveInteger.  */
    if (argc == 3) {
        start = magnitude_limbs_of(ST_stack_value(0), &nstart,
                                   &negative_start);
        if (start == NULL || negative_start) {
            free(start);
            return 0;
        }
    }
    capacity = nstart + ((size_t) n * bits) / 32 + 2;
    if ((uint64_t) n * (uint64_t) capacity > DIGITS_BUDGET) {
        free(start);
        return 0;
    }

    text  = (unsigned char *) malloc(n ? n : 1);
    limbs = (uint32_t *) malloc(capacity * sizeof *limbs);
    if (text == NULL || limbs == NULL) {
        free(text);
        free(limbs);
        free(start);
        return 0;
    }
    for (i = 0; i < n; ++i)
        text[i] = OM_fetch_byte(i, digits);
    if (nstart > 0)
        memcpy(limbs, start, nstart * sizeof *limbs);
    used = nstart;
    free(start);

    WORKER_enter_native();
    for (i = 0; i < n && !bad; ) {
        uint32_t    take = n - i < chunk_digits ? n - i : chunk_digits;
        uint64_t    value = 0, scale = 1, carry;
        uint32_t    j;
        size_t      k;

        for (j = 0; j < take; ++j) {
            int     d = digit_value_of(text[i + j]);

            if (d < 0 || d >= radix) {
                bad = 1;
                break;
            }
            value = value * (uint64_t) radix + (uint64_t) d;
            scale *= (uint64_t) radix;
        }
        carry = value;
        for (k = 0; k < used; ++k) {
            uint64_t    t = (uint64_t) limbs[k] * scale + carry;

            limbs[k] = (uint32_t) t;
            carry = t >> 32;
        }
        while (carry != 0) {
            limbs[used++] = (uint32_t) carry;
            carry >>= 32;
        }
        i += take;
    }
    WORKER_leave_native();
    free(text);
    if (bad) {
        free(limbs);
        return 0;
    }

    {
        int     ok = answer_magnitude_limbs(limbs, used, argc + 1);

        free(limbs);
        return ok;
    }
}

/*
 *  ----------  Integer>>raisedTo:modulo:, primitive 211  ----------
 *
 *  (receiver raisedTo: exponent) \\ modulus, by square-and-multiply over
 *  32-bit limbs, each product reduced by long division -- Knuth's
 *  Algorithm D -- before the next is made.  The arithmetic of
 *  Integer>>raisedTo:modulo: in lib/Kernel-Protocol, done in C, for
 *  isPrime, which is twenty-five such powers and their squarings.
 *
 *  Interpreted, every product was a LargeInteger reduced by Montgomery
 *  multiplication over 30-bit SmallInteger limbs, and isPrime took 3 s
 *  for a hundred-digit prime and a minute for one of three hundred
 *  digits (Bugs07 KERNA-11).  Here they take 40 ms and 0.2 s, and a
 *  thousand digits 2 s: the cost still grows with the cube of the
 *  modulus's length, from a far smaller start.
 *
 *  The operands are copied out of the object memory and the work is done
 *  in a WORKER_enter_native region (worker.h), as 238's is, so a long
 *  power holds up no collection on another core; the answer is built
 *  after leaving it.
 *
 *  The primitive FAILS -- and the Smalltalk method below it runs, which
 *  answers the same -- for anything it was not written for: a receiver
 *  that is neither a SmallInteger nor a LargePositiveInteger, an exponent
 *  that is not one of those and at least 0, a modulus that is not one of
 *  those and above 0 (the method answers in a negative modulus's sign,
 *  and refuses a negative exponent), or no memory for the limbs.
 *
 *  And for more work than POWER_BUDGET (Bugs08 FIXES-1).  Nothing can
 *  stop a primitive: a terminate, a signalException: and a watchdog all
 *  land at a bytecode, and on one thread no other process runs at all, a
 *  higher-priority one included, until it answers.  An 8,000-digit
 *  modulus was thirty seconds of that, and the process sending terminate
 *  waited the thirty seconds with it.  The work is the exponent's bits
 *  times the square of the modulus's limbs, four times over for the
 *  square, the product and their two reductions; the budget is about
 *  fifty milliseconds of it, a thousand-digit modulus with an exponent as
 *  long.  Past it the method takes the exponent k bits at a time from
 *  the top, each step one call of the THREE-argument form, which goes on
 *  from a power made so far: its third argument is where the loop below
 *  starts instead of 1, and its exponent is the next k bits under a
 *  leading 1 that only marks how many there are -- so that bits that
 *  begin with zeros are still squared for.  The step answers (so far
 *  raised to 2^k) times (receiver raised to the k bits), modulo, which
 *  is the loop below run for k more bits, at no more cost.  Between the
 *  calls the process runs bytecodes and can be stopped.  The method
 *  picks k by the same arithmetic as the test below, so a step is never
 *  refused for its size -- while one bit, the smallest step, fits.
 *
 *  It does not past about 4,096 limbs (Bugs09 INTERP-8).  An exponent of
 *  two bits or fewer -- a squaring and a product, the step of one bit
 *  under its mark -- was taken whatever the modulus, so the budget held
 *  only up to there: one step was 74 ms at 8,000 limbs, 510 ms at 20,000
 *  and 2,155 ms at 40,000, and a terminate waited for it.  So that step
 *  is held to the budget too, counted as two bits, and refused past it;
 *  the method then goes on in Smalltalk -- Montgomery multiplication for
 *  an odd modulus, \\ for any other -- which is slower but is bytecodes,
 *  stopped where a terminate lands.
 */
#define POWER_BUDGET        ((uint64_t) 1 << 27)

/*  The magnitude of a SmallInteger or a LargePositiveInteger as 32-bit
 *  limbs, least significant first, with no zero limb on top: a malloc'd
 *  array the caller frees, its length in *count (0 for zero), and in
 *  *negative whether it was a SmallInteger below 0.  NULL for any other
 *  object, or no memory.  */
static uint32_t *
magnitude_limbs_of(st_oop p, size_t *count, int *negative)
{
    uint32_t   *limbs;
    size_t      n, k;

    *negative = 0;
    if (OM_is_int(p)) {
        st_int      v = OM_int_value(p);
        uint64_t    magnitude;

        if (v < 0) {
            *negative = 1;
            magnitude = (uint64_t) 0 - (uint64_t) v;
        } else
            magnitude = (uint64_t) v;
        limbs = (uint32_t *) malloc(2 * sizeof *limbs);
        if (limbs == NULL)
            return NULL;
        limbs[0] = (uint32_t) magnitude;
        limbs[1] = (uint32_t) (magnitude >> 32);
        n = 2;
    } else {
        uint32_t    bytes;

        if (!OM_is_object(p)
         || OM_fetch_class(p) != ST_CLASS_LARGE_POSITIVE_INTEGER)
            return NULL;
        bytes = OM_fetch_byte_length(p);
        n = ((size_t) bytes + 3) / 4;
        limbs = (uint32_t *) calloc(n ? n : 1, sizeof *limbs);
        if (limbs == NULL)
            return NULL;
        for (k = 0; k < bytes; ++k)
            limbs[k / 4] |= (uint32_t) OM_fetch_byte((uint32_t) k, p)
                            << ((k % 4) * 8);
    }
    while (n > 0 && limbs[n - 1] == 0)
        --n;
    *count = n;
    return limbs;
}

static unsigned
leading_zeros_32(uint32_t x)
{
    unsigned    n = 0;

    while (n < 32 && !(x & 0x80000000u)) {
        x <<= 1;
        ++n;
    }
    return n;
}

/*
 *  r = u mod v by Knuth's Algorithm D (TAOCP 4.3.1; the shape of Hacker's
 *  Delight's divmnu), over 32-bit limbs with 64-bit products: u has m
 *  limbs, v has n, 1 <= n <= m, and v's top limb is not zero; r gets n
 *  limbs.  un (m + 1 limbs) and vn (n) are scratch.  The quotient is
 *  made a limb at a time and thrown away.
 */
static void
limbs_mod(const uint32_t *u, size_t m, const uint32_t *v, size_t n,
          uint32_t *r, uint32_t *un, uint32_t *vn)
{
    const uint64_t  base = (uint64_t) 1 << 32;
    unsigned        s;
    size_t          i, j;

    if (n == 1) {
        uint64_t    rem = 0;

        for (i = m; i-- > 0; )
            rem = ((rem << 32) | u[i]) % v[0];
        r[0] = (uint32_t) rem;
        return;
    }
    /*  Shift both left until v's top bit is set, so that an estimate of
     *  a quotient limb from the top two limbs is at most two too large.  */
    s = leading_zeros_32(v[n - 1]);
    for (i = n - 1; i > 0; --i)
        vn[i] = (v[i] << s) | (s ? v[i - 1] >> (32 - s) : 0);
    vn[0] = v[0] << s;
    un[m] = s ? u[m - 1] >> (32 - s) : 0;
    for (i = m - 1; i > 0; --i)
        un[i] = (u[i] << s) | (s ? u[i - 1] >> (32 - s) : 0);
    un[0] = u[0] << s;

    for (j = m - n + 1; j-- > 0; ) {
        uint64_t    num  = ((uint64_t) un[j + n] << 32) | un[j + n - 1];
        uint64_t    qhat = num / vn[n - 1];
        uint64_t    rhat = num - qhat * vn[n - 1];
        uint64_t    carry = 0, borrow = 0, t;

        /*  Knuth's test, which leaves the estimate at most one too large
         *  and below the base.  */
        while (qhat >= base
            || qhat * vn[n - 2] > ((rhat << 32) | un[j + n - 2])) {
            --qhat;
            rhat += vn[n - 1];
            if (rhat >= base)
                break;
        }
        /*  un[j .. j+n] -= qhat * vn.  */
        for (i = 0; i < n; ++i) {
            uint64_t    p = qhat * vn[i] + carry;

            carry = p >> 32;
            t = (uint64_t) un[i + j] - (uint32_t) p - borrow;
            un[i + j] = (uint32_t) t;
            borrow = (t >> 32) & 1;
        }
        t = (uint64_t) un[j + n] - carry - borrow;
        un[j + n] = (uint32_t) t;
        /*  One too large -- rarely, about two times in 2^32: it went
         *  below zero, and v is added back.  */
        if (t >> 63) {
            carry = 0;
            for (i = 0; i < n; ++i) {
                uint64_t    sum = (uint64_t) un[i + j] + vn[i] + carry;

                un[i + j] = (uint32_t) sum;
                carry = sum >> 32;
            }
            un[j + n] = (uint32_t) (un[j + n] + carry);
        }
    }
    /*  The remainder is un's low n limbs, shifted back.  */
    for (i = 0; i + 1 < n; ++i)
        r[i] = (un[i] >> s) | (s ? un[i + 1] << (32 - s) : 0);
    r[n - 1] = un[n - 1] >> s;
}

/*  p = a * b, schoolbook: a and b have n limbs each, p gets 2n.  */
static void
limbs_multiply(const uint32_t *a, const uint32_t *b, size_t n, uint32_t *p)
{
    size_t  i, j;

    memset(p, 0, 2 * n * sizeof *p);
    for (i = 0; i < n; ++i) {
        uint64_t    carry = 0;

        if (a[i] == 0)
            continue;
        for (j = 0; j < n; ++j) {
            uint64_t    t = (uint64_t) a[i] * b[j] + p[i + j] + carry;

            p[i + j] = (uint32_t) t;
            carry = t >> 32;
        }
        p[i + n] = (uint32_t) carry;
    }
}

static int
primitive_raised_to_modulo(void)
{
    uint32_t    argc = st_vm.argument_count;
    uint32_t   *b, *e, *m, *t = NULL, *work;
    uint32_t   *x, *r, *product, *un, *vn;
    size_t      nb = 0, ne = 0, nm = 0, nt = 0, nun, i, ebits;
    int         negative_b, negative_e, negative_m, negative_t = 0;
    int         started, ok, fits;
    unsigned    bit;

    if (argc != 2 && argc != 3)
        return 0;
    b = magnitude_limbs_of(ST_stack_value(argc), &nb, &negative_b);
    e = magnitude_limbs_of(ST_stack_value(argc - 1), &ne, &negative_e);
    m = magnitude_limbs_of(ST_stack_value(argc - 2), &nm, &negative_m);
    if (argc == 3)
        t = magnitude_limbs_of(ST_stack_value(0), &nt, &negative_t);
    ebits = ne == 0 ? 0 : (ne - 1) * 32 + (32 - leading_zeros_32(e[ne - 1]));
    fits = (double) (ebits < 2 ? 2 : ebits) * (double) nm * (double) nm * 4.0
               <= (double) POWER_BUDGET;
    nun = (nb > 2 * nm ? nb : 2 * nm);
    nun = (nt > nun ? nt : nun) + 1;
    work = b && e && m && nm > 0 && !negative_e && !negative_m && fits
        && (argc == 2 || (t && !negative_t && ne > 0))
         ? (uint32_t *) malloc((nm * 5 + nun) * sizeof *work)
         : NULL;
    if (work == NULL) {
        free(b);
        free(e);
        free(m);
        free(t);
        free(work);
        return 0;
    }
    x       = work;             /*  the base, below m           */
    r       = x + nm;           /*  the answer so far           */
    vn      = r + nm;           /*  limbs_mod's scratch         */
    product = vn + nm;          /*  2 nm                        */
    un      = product + 2 * nm; /*  nun                         */

    WORKER_enter_native();
    if (nb >= nm)
        limbs_mod(b, nb, m, nm, x, un, vn);
    else {
        memset(x, 0, nm * sizeof *x);
        if (nb > 0)
            memcpy(x, b, nb * sizeof *x);
    }
    /*  A negative base: m - (|b| mod m), unless that is 0.  */
    if (negative_b) {
        int     zero = 1;

        for (i = 0; i < nm; ++i)
            zero = zero && x[i] == 0;
        if (!zero) {
            uint64_t    borrow = 0;

            for (i = 0; i < nm; ++i) {
                uint64_t    t = (uint64_t) m[i] - x[i] - borrow;

                x[i] = (uint32_t) t;
                borrow = (t >> 32) & 1;
            }
        }
    }
    /*  r := 1 \\ m, which is 0 for a modulus of 1.  */
    memset(r, 0, nm * sizeof *r);
    r[0] = nm == 1 && m[0] == 1 ? 0 : 1;
    /*  Or the power so far, \\ m, for the three-argument form; then the
     *  loop has started, and the exponent's leading 1 only marks how many
     *  bits follow it.  */
    started = 0;
    if (argc == 3) {
        if (nt >= nm)
            limbs_mod(t, nt, m, nm, r, un, vn);
        else if (nt > 0)
            memcpy(r, t, nt * sizeof *r);
        else
            r[0] = 0;
    }
    /*  Left to right over the exponent's bits: square, and multiply by
     *  the base for a 1.  The first 1 is the base itself -- or, going on
     *  from a power so far, the mark, which is passed over.  */
    for (i = ne; i-- > 0; )
        for (bit = 32; bit-- > 0; ) {
            if (argc == 3 && !started) {
                started = (e[i] >> bit) & 1;
                continue;
            }
            if (started) {
                limbs_multiply(r, r, nm, product);
                limbs_mod(product, 2 * nm, m, nm, r, un, vn);
            }
            if ((e[i] >> bit) & 1) {
                if (started) {
                    limbs_multiply(r, x, nm, product);
                    limbs_mod(product, 2 * nm, m, nm, r, un, vn);
                } else {
                    memcpy(r, x, nm * sizeof *r);
                    started = 1;
                }
            }
        }
    WORKER_leave_native();

    ok = answer_magnitude_limbs(r, nm, argc + 1);
    free(b);
    free(e);
    free(m);
    free(t);
    free(work);
    return ok;
}

/*
 *  163, 164, 183, 184: read-only objects, and pinned ones.
 *
 *  Spur keeps both in the object header.  This memory has neither, and the
 *  honest answer is the one that is TRUE here rather than the one that
 *  makes the caller happy: nothing is read-only and nothing is pinned.  So
 *  asking answers false, and SETTING either to false succeeds, because it
 *  is already so.  Setting one to true fails -- and a primitive that fails
 *  runs the image's own fallback, which is exactly where the decision about
 *  what to do instead belongs.
 */
static int
primitive_answer_false_of_receiver(void)
{
    return answer_boolean(0, 1);
}

static int
primitive_set_flag_false_only(void)
{
    if (ST_stack_value(0) != ST_FALSE)
        return 0;
    /*  Answers the old value, which was false as well.  */
    ST_pop_n(2);
    ST_push(ST_FALSE);
    return 1;
}

/*  168: a copy keeping only the first n indexed fields.  */
static int
primitive_copy_from(void)
{
    st_oop      receiver = ST_stack_value(1);
    st_oop      count = ST_stack_value(0);
    om_shape    shape;
    st_oop      cls;
    st_oop      copy;
    uint32_t    want;
    uint32_t    i;

    if (!OM_is_object(receiver) || !OM_is_int(count) || OM_int_value(count) < 0)
        return 0;
    /*
     *  Bounded before it is narrowed, and so is the sum below (Bugs08
     *  INTERP-1): `#(1 2 3) cf168: 4294967297' kept one element, and a
     *  count of 2^32 - 1 on a Point wrapped `want + shape.fixed' to one
     *  less than the fixed fields and made a Point with none.  No receiver
     *  has 2^32 fields, so a count that does not fit beside them fails.
     */
    if ((uint64_t) OM_int_value(count) > (uint64_t) UINT32_MAX)
        return 0;
    want  = (uint32_t) OM_int_value(count);
retry:
    cls   = OM_fetch_class(receiver);
    shape = shape_of_class(cls);
    if (OM_pointer_bit(receiver)) {
        uint32_t    n = OM_fetch_word_length(receiver);

        if ((uint64_t) want + shape.fixed > n)
            return 0;
        copy = OM_instantiate_pointers(cls, shape.fixed + want);
        if (!OM_is_object(copy))
            return 0;
        /*  See body_moved (Bugs10 OM-5).  */
        if (body_moved(receiver, cls, 1, 0, n))
            goto retry;
        for (i = 0; i < shape.fixed + want; ++i)
            OM_store_pointer(i, copy, OM_fetch_pointer(i, receiver));
    }  else if (OM_words_bit(receiver))  {
        /*  In words, for the reason primitive_shallow_copy gives.  */
        uint32_t    n = OM_fetch_word_length(receiver);

        if (want > n)
            return 0;
        copy = OM_instantiate_words(cls, want);
        if (!OM_is_object(copy))
            return 0;
        if (body_moved(receiver, cls, 0, 1, n))
            goto retry;
        for (i = 0; i < want; ++i)
            OM_store_word(i, copy, OM_fetch_word(i, receiver));
    }  else  {
        uint32_t    n = OM_fetch_byte_length(receiver);

        if (want > n)
            return 0;
        copy = OM_instantiate_bytes(cls, want);
        if (!OM_is_object(copy))
            return 0;
        if (body_moved(receiver, cls, 0, 0, n))
            goto retry;
        for (i = 0; i < want; ++i)
            OM_store_byte(i, copy, OM_fetch_byte(i, receiver));
    }
    ST_pop_n(2);
    ST_push(copy);
    return 1;
}

/*  169: not the same object.  */
static int
primitive_not_equivalent(void)
{
    return answer_boolean(ST_stack_value(1) != ST_stack_value(0), 2);
}

/*
 *  170 and 171: a Character from its code point, and back.
 *
 *  Every Character in this memory is a unique entry in CharacterTable,
 *  which is what makes "$a == $a" true -- so 170 is a table lookup and not
 *  an allocation, and that IS the contract rather than an optimisation of
 *  it.  A code point with no entry fails, and the image raises.
 */
static int
primitive_character_value(void)
{
    st_oop  code = ST_stack_value(0);
    st_int  value;

    if (!OM_is_int(code))
        return 0;
    value = OM_int_value(code);
    if (value < 0 || value > 255)
        return 0;
    ST_pop_n(2);                /*  the class and the code point  */
    ST_push(OM_fetch_pointer((uint32_t) value, ST_CHARACTER_TABLE));
    return 1;
}

static int
primitive_character_as_integer(void)
{
    st_oop  receiver = ST_stack_value(0);
    st_oop  value;

    /*
     *  And a field to read (Bugs09 OM-1): a Character with none -- which
     *  only a damaged image holds, the loader now refusing one in
     *  CharacterTable -- had its code point read from the heap past it.
     */
    if (!OM_is_object(receiver)
     || OM_fetch_class(receiver) != ST_CLASS_CHARACTER
     || OM_fetch_word_length(receiver) < 1)
        return 0;
    value = OM_fetch_pointer(0, receiver);
    if (!OM_is_int(value))
        return 0;
    return answer_integer(OM_int_value(value), 1);
}

/*
 *  230: hand the processor back for a while.
 *
 *  Pharo's idle loop calls it with a microsecond count.  Sleeping is the
 *  whole point: the alternative is a worker spinning a core to no purpose,
 *  which on this system means spinning one core out of however many.
 *
 *  THE SLEEP IS A BLOCKING REGION (Bugs07 INTERP-7).  It was a bare
 *  ST_sleep_ns, and a worker asleep in C does not reach WORKER_poll: every
 *  collection, become: and reshape on every other worker -- each needs all
 *  workers parked -- waited out the whole sleep.  One process asking for
 *  six seconds held `Smalltalk garbageCollect' on another worker for 5.7 s,
 *  and a count in the billions hung the image, the sleep being retried on
 *  EINTR so that nothing cut it short.  So the worker parks first, exactly
 *  as the database and crypto calls do (worker.h, `Blocking outside the
 *  object memory'), and the collector runs past it.  Nothing in the object
 *  memory is touched while it sleeps: the count is copied into C before,
 *  and the argument popped after.
 *
 *  And the count is CLAMPED to RELINQUISH_MAX_MICROS before it is turned
 *  into nanoseconds.  `micros * 1000' overflowed int64_t for any
 *  SmallInteger above 2^63 / 1000, which is undefined behaviour, not merely
 *  a wrong number.  A second is the cap because that is all an idle loop
 *  wants -- Pharo's asks for a millisecond or so -- and because a parked
 *  worker still holds its process: a sleep of hours could not be
 *  terminated, nor the image quit, until it ended.  Hand the processor back
 *  for longer and the caller loops, which is what a Delay is for anyway.
 *  A count of zero or less sleeps not at all; the primitive answers the
 *  receiver either way.
 */
#define RELINQUISH_MAX_MICROS   INT64_C(1000000)

static int
primitive_relinquish_processor(void)
{
    st_oop  micros = ST_stack_value(0);
    int64_t count;

    if (!OM_is_int(micros))
        return 0;
    count = (int64_t) OM_int_value(micros);
    if (count > RELINQUISH_MAX_MICROS)
        count = RELINQUISH_MAX_MICROS;
    if (count > 0) {
        WORKER_enter_native();
        ST_sleep_ns(count * 1000);
        WORKER_leave_native();
    }
    ST_pop_n(1);                /*  answers the receiver  */
    return 1;
}

/*
 *  135 and 240: the clocks Delay is built on.
 *
 *  240 is the UTC microsecond clock, which Pharo's DelayMicrosecondTicker
 *  and Time class>>primUTCMicrosecondsClock both name.  It counts from the
 *  Smalltalk epoch, 1 January 1901, because that is what the image's own
 *  date arithmetic expects.
 *
 *  135 does NOT.  It is the same free-running counter primitive 99 answers
 *  -- see ST_time_ms_clock for why the two had to be made one, and what
 *  eight hours of disagreement between them did to every Delay.
 *
 *  Answered UNMASKED, where primitive 99 still stores the low thirty bits
 *  into its four bytes.  The Blue Book's clock wraps every 12.43 days and
 *  the image compared against it with `<=', so a Delay that straddled a
 *  wrap was never due again and the timing process spun for ever (Bugs4
 *  CHRON-1).  Sixty-two bits of SmallInteger is 146 million years, so
 *  every image-side comparison -- Delay's queue, millisecondsToRun:, a
 *  socket deadline -- is a plain one again, and the only place the modulus
 *  survives is Delay>>armTimer, which masks the target it hands primitive
 *  136.  See ST_time_ms_wide.
 */
static int
primitive_millisecond_clock(void)
{
    return answer_positive((uint64_t) ST_time_ms_wide(), 1);
}

/*
 *  219 -- this system's own: the host's offset from UTC, in seconds.
 *
 *  Positive east of Greenwich, the way tm_gmtoff and Pharo's
 *  LocalTimeZone>>primOffset both count it, and it is asked at the moment
 *  it is needed rather than cached, because it changes twice a year.
 *
 *  1983 had no such primitive and did not need one: Time class>>currentTime:
 *  carries `m570 _ 16505. m571 _ 305', the Alto's California constants --
 *  eight hours west, daylight saving from the last Sunday in April to the
 *  last Sunday in October.  An image built anywhere else answered
 *  California time and said nothing, and the pharo-time profile, whose
 *  LocalTimeZone stub answered a flat zero, answered UTC instead: the two
 *  profiles in one build disagreed by seven hours (Bugs4 CHRON-3).
 *
 *  localtime_r is what knows the answer, because it reads the host's zone
 *  database -- the real rule for the real place, not a rule from 1983 --
 *  and it is asked about NOW, so a date months away is offset by today's
 *  rule.  That is the same approximation Pharo's own primitive makes.
 */
static int
primitive_local_utc_offset(void)
{
    long        offset;

    /*
     *  ST_local_utc_offset (src/port) is tm_gmtoff where the C library has
     *  it; on Windows, which has not, it is the distance between the local
     *  and the UTC reading of the same instant.  The Windows arithmetic
     *  used to be here, as `now - mktime(&utc)' with tm_isdst cleared,
     *  which answers the zone's STANDARD offset all summer (Bugs07
     *  KERNA-3); it lives in the port layer now so that tests/unit/
     *  test_port.c can run it on every platform under many zones.
     */
    if (!ST_local_utc_offset(&offset))
        return 0;
    return answer_integer((st_int) offset, 1);
}

/*
 *  primitive 210 -- Clipboard class>>primCommand:with: and
 *  InputSensor>>primWindowCommand:with:
 *
 *  The window's, five ways.  Three are the system's clipboard: 0 answers
 *  whether there is one (a window is open), 1 answers its text as a
 *  String or nil when there is none, 2 puts a String on it and answers
 *  whether it could.  The editor's copy and cut send 2 and its paste
 *  sends 1, so that text moves between a workspace and the rest of the
 *  desktop -- which the 1983 editor, whose clipboard was a class
 *  variable, could not do.  The fourth and fifth, 3 and 4, are below.
 *
 *  Two classes send it, and a change to a command has to suit both.
 *  Clipboard class>>primCommand:with: sends 0, 1 and 2, its isAvailable
 *  being 0.  InputSensor>>primWindowCommand:with: sends 0, 3 and 4: its
 *  hasWindow is 0, which Object>>canAskUser asks, so that under -run a
 *  menu, a prompt, confirm: or a wait for a click asked before the
 *  desktop's first search waits for the person (Bugs10 SIDE-113); its
 *  canHaveUser is 3; and its mayWaitForInput is 4 (Bugs10 SIDE-121).
 *  This comment named the Clipboard's alone (Bugs10 SIDE-118), and
 *  command 0 changed for the clipboard's sake -- answering
 *  whether the system's clipboard can be reached, say -- would have
 *  changed every question the image puts to a person.
 *
 *  Bytes cross as they are.  The image's strings are bytes and the
 *  system's clipboard is UTF-8, and translating between them is a job for
 *  the image, which knows what it wants; lib/Clipboard translates the line
 *  ends and nothing else.  The primitive FAILS when called wrongly and
 *  answers nil or false when there is no window -- headless, or -serve --
 *  so the editor's own buffer is what is left, as before.  2 answers false
 *  too for a String holding a NUL, which a C string cannot carry.
 *
 *  And 3 answers whether a person can ever be at this run: false under
 *  -serve and a bootstrap, which never open a window nor read input
 *  (GFX_set_windowless), true otherwise.  InputSensor>>canHaveUser asks
 *  it for Object>>canOpenUserInterface: an image saved from a running
 *  desktop brings the desktop's process with it, recorded as the
 *  desktop's, and under -serve that process is resumed into its loop, as
 *  a desktop image's startup is there, so the image took itself for a
 *  desktop -- a menu waited for ever for a click, and an error, a halt or
 *  a notify: opened a notifier nobody could see and stopped its process
 *  in it (Bugs10 SIDE-117).  And ControlManager>>
 *  suspendWhileNobodyCanBeHere asks it at each pass of the desktop's
 *  loops, which went round headless on a worker for as long as the server
 *  ran, and suspends the desktop's process at a no (Bugs10 SIDE-120).
 *
 *  And 4 answers whether the desktop's loops may wait for input between
 *  passes (GFX_desktop_may_wait): true under -run with its window open,
 *  unless the run is timed in bytecodes -- a bytecode limit, -wiggle, or
 *  an -inject script still to post.  InputSensor>>waitForInputSince: asks
 *  it at the end of each pass of ControlManager>>searchForActiveController
 *  and Controller>>controlLoop, which went round a pass and a yield at a
 *  time while nothing happened and held a core at full speed for as long
 *  as an idle desktop was up (Bugs10 SIDE-121).
 */
static int
primitive_clipboard(void)
{
    st_oop  arg = ST_stack_value(0);
    st_oop  cmd = ST_stack_value(1);

    if (!OM_is_int(cmd))
        return 0;
    switch (OM_int_value(cmd)) {

    case 0:
        ST_pop_n(3);
        ST_push(GFX_is_open() ? ST_TRUE : ST_FALSE);
        return 1;

    case 3:
        ST_pop_n(3);
        ST_push(GFX_is_windowless() ? ST_FALSE : ST_TRUE);
        return 1;

    case 4:
        ST_pop_n(3);
        ST_push(GFX_desktop_may_wait() ? ST_TRUE : ST_FALSE);
        return 1;

    case 1: {
        char   *text = GFX_clipboard_text();
        st_oop  string;

        if (text == NULL) {
            ST_pop_n(3);
            ST_push(ST_NIL);
            return 1;
        }
        string = string_from_c(text, strlen(text));
        free(text);
        if (string == ST_OOP_INVALID)
            return 0;
        ST_pop_n(3);
        ST_push(string);
        return 1;
    }

    case 2: {
        uint32_t    n;
        uint32_t    i;
        char       *text;
        int         rc;

        if (!OM_is_object(arg) || OM_pointer_bit(arg))
            return 0;
        n    = OM_fetch_byte_length(arg);
        text = (char *) malloc((size_t) n + 1);
        if (text == NULL)
            return 0;
        for (i = 0; i < n; ++i)
            text[i] = (char) OM_fetch_byte(i, arg);
        text[n] = '\0';
        /*
         *  A String with a NUL in it cannot go, and is refused rather than
         *  cut short.  The system's clipboard takes a C string, so `x', NUL,
         *  `y' arrived as `x' -- and the editor's paste, seeing outside text
         *  that was not the selection it had copied, pasted the stub instead
         *  of its own buffer, so copy and paste inside the image lost text
         *  (Bugs5 GUI-4, PRIM-4's fault on a path that fix did not reach).
         *  Answering false says "not on the clipboard", which is the truth;
         *  Clipboard class>>text: then empties it, so nothing older pastes.
         */
        if (memchr(text, '\0', n) != NULL) {
            free(text);
            ST_pop_n(3);
            ST_push(ST_FALSE);
            return 1;
        }
        rc = GFX_clipboard_set(text);
        free(text);
        ST_pop_n(3);
        ST_push(rc == 0 ? ST_TRUE : ST_FALSE);
        return 1;
    }

    default:
        return 0;
    }
}

/*
 *  primitive 242 -- InputSensor>>wheelDelta
 *
 *  Whole notches since the last ask, positive away from the user, and zero
 *  afterwards.  Signed, so it is a plain SmallInteger rather than one of the
 *  promoting answers: nobody turns a wheel four thousand million times.
 *
 *  A poll and not an event.  ScrollController asks from its control loop --
 *  the loop that already spins on `Processor yield' -- so nothing has to
 *  arrive to wake it, and a notch cannot be lost by a controller that was
 *  not looking when it landed.
 */
static int
primitive_wheel_delta(void)
{
    ST_pop_n(1);                            /*  the receiver  */
    ST_push(OM_int_oop((st_int) GFX_wheel_take()));
    return 1;
}

/*
 *  100 and 136: signal that semaphore when the millisecond clock reaches
 *  that value.  One request outstanding, re-armed by each call and cancelled by
 *  a nil semaphore -- the image keeps the queue of waiting Delays itself
 *  and asks the VM only about the nearest one.
 *
 *  Answering the receiver rather than failing on a nil semaphore is what
 *  Delay class>>startTimerEventLoop wants: it disarms with
 *  `Processor signal: nil atTime: 0' before installing its own loop, and a
 *  primitive failure there sends the fallback code down a path that
 *  assumes a live timer.
 */
static int
primitive_signal_at_time(void)
{
    st_oop  when      = ST_stack_value(0);
    st_oop  semaphore = ST_stack_value(1);

    if (!OM_is_int(when) || !semaphore_or_nil(semaphore))
        return 0;
    SCHED_signal_at_ms(semaphore, (uint32_t) OM_int_value(when));
    ST_pop_n(2);                /*  answers the receiver  */
    return 1;
}

/*
 *  100 is the same operation with the 1983 calling convention, and it is
 *  the one that matters here: ProcessorScheduler>>signal:atMilliseconds:
 *  is what sources/ actually sends, having taken the number apart into a
 *  four-byte indexable object, low order first.  136 is Squeak's later
 *  spelling with a plain SmallInteger.  Both are answered because both
 *  arrive -- the 1983 Delay through 100, anything ported through 136 --
 *  and the difference is entirely in how the argument is spelled.
 *
 *  Looking for 136 alone is why the first version of this changed nothing:
 *  the timer was implemented, correct, and never once armed.
 */
static int
primitive_signal_at_milliseconds(void)
{
    st_oop      bytes     = ST_stack_value(0);
    st_oop      semaphore = ST_stack_value(1);
    uint32_t    when      = 0;
    uint32_t    i;

    if (!semaphore_or_nil(semaphore))
        return 0;
    if (!OM_is_object(bytes) || OM_fetch_byte_length(bytes) < 4)
        return 0;
    for (i = 0; i < 4; ++i)
        when |= (uint32_t) OM_fetch_byte(i, bytes) << (8 * i);
    SCHED_signal_at_ms(semaphore, when);
    ST_pop_n(2);                /*  answers the receiver  */
    return 1;
}

/*
 *  255: the shortest decimal that reads back as this Float.
 *
 *  Printing a double is not a thing the image can do for itself here, and
 *  that was measured rather than assumed.  1983's absPrintOn:digits: builds
 *  its digits with Float arithmetic -- `10.0 raisedTo: exp', a fuzz term,
 *  repeated division -- which was accurate enough for the twenty-four bit
 *  mantissa it was written for and is not for fifty-three.  Asked for
 *  seventeen digits of 3.0/13.0 it answers 0.23076923076923074, and neither
 *  this system's compiler nor its own Number>>readFrom: reads that back as
 *  the number that produced it.  Seven of forty test values failed that way.
 *
 *  So the formatting is done where the exact answer is available.  The C
 *  library's %.*g is correctly rounded and strtod is its exact inverse, so
 *  trying fifteen, sixteen and seventeen digits and keeping the first that
 *  survives strtod gives the shortest decimal that round-trips -- which is
 *  the rule every modern dialect uses, and the reason 0.1 prints as 0.1
 *  rather than 0.10000000000000001.
 *
 *  Answering a String rather than writing to a stream keeps the primitive
 *  ignorant of how the image wants to print; Float>>printOn: puts it
 *  wherever it is going.
 */
/*
 *  The decimal of `digits' significant digits one unit in the last place
 *  above the correctly rounded one, in magnitude, written as %.*g writes
 *  at that precision -- or 0 when the text would not fit.
 *
 *  For primitive_float_print_string below, at an exact power of two.
 *  Everywhere else the doubles that read back as a given double lie
 *  symmetrically about it, half a unit in the last place either way, so
 *  the correctly rounded decimal of n digits is the nearest of all
 *  n-digit decimals and reads back whenever any of them does.  A power of
 *  two is where the exponent steps: the double below it is half as far
 *  away as the double above, so the interval that reads back is a quarter
 *  unit deep below and half a unit high above.  The correctly rounded
 *  decimal can then fall below that quarter while the decimal one unit
 *  higher is still inside the half above.  Only that one can: a
 *  correctly rounded decimal that misses ABOVE is more than half a unit
 *  high, and the decimal under it is at least as far below, past the
 *  quarter (Bugs08 KERNA-2).
 *
 *  The digits come from %.*e, which writes exactly `digits' of them; the
 *  unit is added to them as an integer, seventeen digits at most, and a
 *  carry out of the top (9.99e5 to 1.00e6) moves the exponent.  The text
 *  is then laid out by %g's own rule -- scientific when the exponent is
 *  below -4 or not below the precision, positional otherwise, trailing
 *  zeros gone -- so that what the caller does next to it is what it does
 *  to %g's.
 */
static int
float_text_one_unit_up(double value, int digits, char *out, size_t size)
{
    char                e[64];
    char                mantissa[32];
    const char         *p = e;
    unsigned long long  m = 0;
    unsigned long long  top = 1;
    int                 n = 0;
    int                 kept;
    int                 exp10;
    int                 i;
    size_t              at = 0;

    if (digits < 1 || digits > 17)
        return 0;
    snprintf(e, sizeof e, "%.*e", digits - 1, fabs(value));
    for (; *p != '\0' && *p != 'e' && *p != 'E'; ++p)
        if (*p >= '0' && *p <= '9') {
            m = m * 10 + (unsigned) (*p - '0');
            ++n;
        }
    if (*p == '\0' || n != digits)
        return 0;
    exp10 = atoi(p + 1);
    for (i = 0; i < n; ++i)
        top *= 10;
    if (++m == top) {
        m = top / 10;
        ++exp10;
    }
    snprintf(mantissa, sizeof mantissa, "%0*llu", n, m);
    kept = n;
    while (kept > 1 && mantissa[kept - 1] == '0')
        --kept;

#define PUT(c)  do { if (at + 1 >= size) return 0; out[at++] = (c); } while (0)
    if (value < 0.0)
        PUT('-');
    if (exp10 < -4 || exp10 >= digits) {
        PUT(mantissa[0]);
        if (kept > 1) {
            PUT('.');
            for (i = 1; i < kept; ++i)
                PUT(mantissa[i]);
        }
        if (at + 8 >= size)
            return 0;
        at += (size_t) snprintf(out + at, size - at, "e%c%02d",
                                exp10 < 0 ? '-' : '+', abs(exp10));
    } else if (exp10 >= 0) {
        for (i = 0; i <= exp10; ++i)
            PUT(mantissa[i]);
        if (kept > exp10 + 1) {
            PUT('.');
            for (i = exp10 + 1; i < kept; ++i)
                PUT(mantissa[i]);
        }
    } else {
        PUT('0');
        PUT('.');
        for (i = 0; i < -exp10 - 1; ++i)
            PUT('0');
        for (i = 0; i < kept; ++i)
            PUT(mantissa[i]);
    }
#undef PUT
    out[at] = '\0';
    return 1;
}

static int
primitive_float_print_string(void)
{
    st_oop      receiver = ST_stack_top();
    double      value;
    char        text[64];
    int         digits;
    st_oop      result;
    uint32_t    i;
    uint32_t    n;

    if (!float_value(receiver, &value))
        return 0;
    /*
     *  A NaN prints as "nan", never as "-nan".
     *
     *  IEEE 754 gives a NaN a sign bit and says nothing about what it
     *  means; which one you get out of `infinity - infinity' is the
     *  hardware's business, and on x86 it is the negative one.  So
     *  `Float nan printString' answered '-nan' here and would answer 'nan'
     *  on a machine that chose differently -- a platform detail leaking
     *  into a printed form, and one that makes a test written against
     *  either answer fail on the other.  There is only one NaN as far as
     *  this system is concerned, so there is only one spelling of it.
     *
     *  An infinity keeps its sign, because there its sign means something.
     */
    if (value != value) {
        snprintf(text, sizeof text, "nan");
        digits = 0;
    } else {
        /*
         *  Fifteen digits is a safe place to START for a normal double and
         *  not for a subnormal one.  A normal double carries 53 bits, so
         *  any decimal of fifteen digits or fewer that reads back as it is
         *  the one %.15g writes once the trailing zeros are gone -- the
         *  double is nearer it than half a unit of the fifteenth digit --
         *  and starting lower would only spend snprintf calls to find the
         *  same text.  A subnormal carries fewer bits, down to ONE for the
         *  smallest, and then a much shorter decimal reads back: Python's
         *  repr of 2^-1074 is 5e-324, and this printed
         *  4.94065645841247e-324, and 1e-320 as 9.99988867182683e-321 --
         *  both round-tripped, neither was the shortest that does (Bugs5
         *  KERN-11).  So below DBL_MIN every precision from one up is
         *  tried, which is the same rule done the long way where only the
         *  long way gives the right answer.
         */
        int first = (value != 0.0 && fabs(value) < DBL_MIN) ? 1 : 15;
        int power_of_two = 0;

        /*
         *  At an exact power of two the correctly rounded decimal is not
         *  always the shortest that reads back: the one a unit above it
         *  may, where it does not.  `(1.0 timesTwoPower: -24) printString'
         *  was 5.9604644775390625e-8, seventeen digits, where
         *  5.960464477539063e-8 reads back as the same double -- 46 of the
         *  2,046 normal powers of two printed a digit longer than Python's
         *  repr, JavaScript or Pharo (Bugs08 KERNA-2).  So there, and only
         *  there, that one is tried too before a longer precision; see
         *  float_text_one_unit_up for why no other double needs it.
         */
        if (first == 15 && value != 0.0 && isfinite(value)) {
            int     binary_exponent;
            double  fraction = frexp(value, &binary_exponent);

            power_of_two = fraction == 0.5 || fraction == -0.5;
        }
        for (digits = first; digits <= 17; ++digits) {
            snprintf(text, sizeof text, "%.*g", digits, value);
            if (strtod(text, NULL) == value)
                break;
            if (power_of_two && digits < 17) {
                char    up[64];

                if (float_text_one_unit_up(value, digits, up, sizeof up)
                 && strtod(up, NULL) == value) {
                    memcpy(text, up, strlen(up) + 1);
                    break;
                }
            }
        }
    }
    /*
     *  An infinity never compares equal to the text it printed, so the loop
     *  above always runs out for one.  Seventeen digits is what it leaves
     *  behind, and printing "inf" is better than failing the primitive and
     *  falling back on arithmetic that cannot represent it either.
     */
    /*
     *  %g writes an exponent C's way -- "1e+16", "1e-05", "1e+308" -- and
     *  the `+' is a spelling no Smalltalk scanner accepts.  Neither this
     *  system's nor Pharo's: the grammar has an optional MINUS after the
     *  `e' and nothing else.  So `1e+16' was not read back as a Float that
     *  differed in the last bit; it was read as THREE tokens, the Float 1.0
     *  and a binary #+ and the Integer 16, and
     *  `Compiler evaluate: (Array with: 1e16 with: 2.5) storeString'
     *  answered an Array of FOUR elements.  Sixteen of the sixty-one powers
     *  of ten from 1e-30 to 1e30 failed to round-trip this way -- all of
     *  them positive, because `-' happens to be the spelling both sides
     *  agree on.
     *
     *  It reached source as well as output: the Parser prints a parse tree
     *  back through Float>>printString, so a method holding `^1e16' filed
     *  out as `^1e+16', and reading THAT gave a method returning 17.0.
     *
     *  Leading zeros go too -- "1e-05" for "1e-5" -- which both scanners do
     *  accept, but 1983's own printer never wrote and no reader expects.
     */
    {
        char   *exponent = strpbrk(text, "eE");

        if (exponent != NULL) {
            char   *from = exponent + 1;
            char   *to   = exponent + 1;

            if (*from == '+')
                ++from;
            else if (*from == '-')
                *to++ = *from++;
            while (from[0] == '0' && from[1] != '\0')
                ++from;
            memmove(to, from, strlen(from) + 1);
        }
    }
    /*
     *  %g drops a trailing ".0", so 1.0 formats as "1" -- which reads back
     *  as an Integer, not as the Float that printed it.  A Float's printed
     *  form has to say it is one.
     *
     *  That holds for an exponent too, and there it is not merely tidiness.
     *  This dialect reads `1e16' as a Float, but Pharo and the ANSI grammar
     *  read a mantissa with no point as an INTEGER with a scale, so `2e3' is
     *  2000 the SmallInteger.  Writing the point makes the printed form say
     *  Float to every reader rather than only to this one, and it is what
     *  1983's absPrintOn:digits: wrote: "1.0e16".
     */
    if (!strpbrk(text, ".nN")) {
        char   *exponent = strpbrk(text, "eE");

        if (exponent == NULL) {
            size_t  used = strlen(text);

            if (used + 3 < sizeof text)
                snprintf(text + used, sizeof text - used, ".0");
        } else if (strlen(text) + 2 < sizeof text) {
            memmove(exponent + 2, exponent, strlen(exponent) + 1);
            exponent[0] = '.';
            exponent[1] = '0';
        }
    }
    n = (uint32_t) strlen(text);
    result = OM_instantiate_bytes(ST_CLASS_STRING, n);
    if (!OM_is_present(result))
        return 0;
    for (i = 0; i < n; ++i)
        OM_store_byte(i, result, (uint8_t) text[i]);
    ST_pop_n(1);
    ST_push(result);
    return 1;
}

static int
primitive_utc_microsecond_clock(void)
{
    return answer_positive((uint64_t) ST_time_smalltalk_ms() * 1000u, 1);
}

/*
 *  ----------  This system's own: parallel operations  ----------
 *
 *  Numbers matter here, and the range had to be chosen twice.  The plan
 *  reserved 240-245; Pharo turned out to use 240 and 242 for its clocks,
 *  249 for a bulk become: and 254 for VM parameters.  This system took all
 *  four in the end, two of them for something else: 240 is the UTC
 *  microsecond clock, as in Pharo; 242 is InputSensor>>wheelDelta, where
 *  Pharo's is the two-argument signal:atUTCMicroseconds:; 249 is the bulk
 *  become:, elementsForwardIdentityTo:; and 254 is FileStream
 *  nativeLineEnd, where Pharo's is vmParameterAt:.  241, 243-248 and
 *  250-253 are this system's own, and 255 is Float>>printString below, so
 *  no number in the top block is free.  Ported source that names 242 or
 *  254 in Pharo's sense reaches a primitive that means something else
 *  here; the argument-count table after the dispatch switch refuses it
 *  when the counts differ, so the method's own body runs (Bugs07
 *  INTERP-6).  A list of numbers in a comment is a list that goes stale;
 *  the switch is the only authority.
 *
 *  The header gives the primitive index eight bits, so there is nowhere
 *  else to go: every number this VM will ever have is below 256, and the
 *  ones ported source uses are spoken for.  That is the whole reason the
 *  block is documented rather than assumed.
 */

/*
 *  241: the process THIS worker is running.
 *
 *  Processor>>activeProcess reads one instance variable, and one variable
 *  cannot answer a question that now has a different answer per thread.
 *  The variable stays -- a snapshot carries it, and a freshly loaded image
 *  has nothing else -- but the primitive asks the caller.
 */
static int
primitive_active_process(void)
{
    st_oop  process = SCHED_active_process();

    if (!OM_is_present(process))
        return 0;
    ST_pop_n(1);
    ST_push(process);
    return 1;
}

/*
 *  243: which worker is asking, zero-based, for confining work to one.
 *
 *  A thread that is not a worker answers 0: right when there is no pool,
 *  since the one thread is then worker 0 of 1, and what the main thread
 *  gets while a pool is up, when it runs no Smalltalk.  Distinct per
 *  worker, in range and steady is a property tests/unit/test_parallel_lib
 *  checks from every worker at once, without printing anything -- a probe
 *  that printed the index to build keys once found 29 values on 31 workers
 *  and blamed this primitive, when it was printString that was shared.
 */
static int
primitive_active_worker_index(void)
{
    st_worker  *self = WORKER_self();

    return answer_integer(self ? (st_int) self->index : 0, 1);
}

/*  244: how many workers there are.  */
static int
primitive_worker_count(void)
{
    unsigned    count = WORKER_count();

    return answer_integer((st_int) (count ? count : 1), 1);
}

/*
 *  245: compareAndSwapSlot:from:to: -- the one operation a lock-free
 *  algorithm cannot be written without.
 *
 *  It answers whether the swap happened, rather than the old value,
 *  because that is what every caller tests and it leaves no room to forget
 *  the comparison.  The slot is a field index, one-relative as Smalltalk
 *  counts, and out-of-range fails rather than writing somewhere else.
 */
static int
primitive_compare_and_swap_slot(void)
{
    st_oop      receiver = ST_stack_value(3);
    st_oop      expected = ST_stack_value(1);
    st_oop      wanted = ST_stack_value(0);
    uint32_t    field;
    int         swapped;

    if (!OM_is_object(receiver) || !OM_pointer_bit(receiver)
     || !field_index_arg(2, OM_fetch_word_length(receiver), &field))
        return 0;
    swapped = OM_compare_and_swap_pointer(field, receiver, expected, wanted);
    /*
     *  A sender written into a context, as instVarAt:put: writes one: the
     *  depth a parked process keeps cannot see it (ST_switch_to_context).
     *  This primitive writes any pointer field of any object, a context's
     *  sender among them, and was the one writer of field 1 that did not
     *  say so -- a process 2,000 frames deep whose chain another cut to a
     *  few frames with it came back with its old depth, and was told
     *  RecursionDepthExceeded recursing 1,500 under a ceiling of 3,000
     *  (Bugs10 INTERP-4).
     */
    if (swapped && field == ST_CTX_SENDER && is_a_context(receiver))
        ST_chain_edited();
    return answer_boolean(swapped, 4);
}

/*
 *  252 and 253: the two ready-list walks ProcessorScheduler used to do in
 *  Smalltalk, field by field, with no lock and no idea that another worker
 *  might be walking the same chain.
 */
static int
primitive_remove_ready_process(void)
{
    st_oop  process = ST_stack_value(0);

    if (!OM_is_object(process))
        return 0;
    return answer_boolean(SCHED_remove_ready_process(process), 2);
}

static int
primitive_first_ready_process_at(void)
{
    st_oop  priority = ST_stack_value(0);
    st_oop  first;

    if (!OM_is_int(priority))
        return 0;
    first = SCHED_first_ready_process_at(OM_int_value(priority));
    ST_pop_n(2);
    ST_push(OM_is_present(first) ? first : ST_NIL);
    return 1;
}

/*  ----------  Cryptography  ----------
 *
 *  primitive 209 -- Crypto class >> primCommand:with:with:with:
 *
 *  SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256, random bytes and a
 *  constant-time compare, for lib/Crypto's PasswordHash: the stored form
 *  of a password is six hundred thousand HMAC rounds, a fifth of a second
 *  in C and minutes in the interpreter.  The arithmetic is
 *  src/crypto/st_crypto.c, which knows nothing about the object memory;
 *  this is the marshalling, in 208's shape -- a command number and three
 *  slots, arguments copied out before any call, answers built after --
 *  and under 208's contract: the primitive FAILS when it was called
 *  wrongly (an Integer where bytes were wanted, a count out of range) and
 *  the Smalltalk fallback raises; it answers NIL when the system could not
 *  do it (no entropy, no memory); and a value otherwise.
 *
 *  THE COPY OUT IS NOT AN OPTIMISATION.  A key derivation runs inside a
 *  WORKER_enter_native region, so that a worker spending a fifth of a
 *  second on a login does not hold up a collection on every other core
 *  (worker.h, `Blocking outside the object memory').  Inside the region
 *  the object memory may move; so the password, the salt and the message
 *  are copied into malloc'd buffers first and the digest is made into a
 *  String after, and the buffers that held key material are wiped before
 *  they are freed.  The hashes take the same road for the same reason: a
 *  64 MB upload's digest is a tenth of a second too.
 *
 *  Unlike 208 this is not under ST_OM_MT: nothing here needs a handle
 *  wider than fifteen bits or a worker, so the Blue Book memory computes
 *  the same answers.  Its fifteen-bit SmallInteger cannot hold 600,000,
 *  and a count that arrives as a LargePositiveInteger fails the
 *  primitive, which is the truth about that memory and the format.
 */

enum {
    CRYPTO_CMD_SHA256   = 1,    /*  bytes                      */
    CRYPTO_CMD_HMAC     = 2,    /*  key, message               */
    CRYPTO_CMD_PBKDF2   = 3,    /*  password, salt, iterations */
    CRYPTO_CMD_RANDOM   = 4,    /*  buffer                     */
    CRYPTO_CMD_EQUAL    = 5     /*  bytes, bytes               */
};

/*  Crypto class >> maxIterations says the same number; its comment says why.  */
#define CRYPTO_MAX_ITERATIONS   10000000

static int
crypto_is_bytes(st_oop p)
{
    return OM_is_object(p) && !OM_pointer_bit(p);
}

/*  A byte object's bytes in a fresh buffer -- one byte even for none, so
 *  that NULL means only that malloc said no.  */
static unsigned char *
crypto_copy_out(st_oop p, size_t *count)
{
    uint32_t        n = OM_fetch_byte_length(p);
    unsigned char  *buffer = (unsigned char *) malloc(n ? n : 1);
    uint32_t        i;

    if (buffer == NULL)
        return NULL;
    for (i = 0; i < n; ++i)
        buffer[i] = OM_fetch_byte(i, p);
    *count = n;
    return buffer;
}

static void
crypto_free(unsigned char *buffer, size_t count)
{
    if (buffer != NULL) {
        ST_crypto_wipe(buffer, count);
        free(buffer);
    }
}

/*  Answer, having popped the receiver and four arguments.  */
static int
crypto_answer(st_oop value)
{
    if (value == ST_OOP_INVALID)
        return 0;
    ST_pop_n(5);
    ST_push(value);
    return 1;
}

static int
primitive_crypto_command(void)
{
    st_oop          c   = ST_stack_value(0);
    st_oop          b   = ST_stack_value(1);
    st_oop          a   = ST_stack_value(2);
    st_oop          cmd = ST_stack_value(3);
    unsigned char   digest[ST_SHA256_DIGEST_BYTES];
    unsigned char  *first = NULL;
    unsigned char  *second = NULL;
    size_t          first_count = 0;
    size_t          second_count = 0;

    if (!OM_is_int(cmd))
        return 0;

    switch (OM_int_value(cmd)) {

    case CRYPTO_CMD_SHA256:
        if (!crypto_is_bytes(a))
            return 0;
        first = crypto_copy_out(a, &first_count);
        if (first == NULL)
            return crypto_answer(ST_NIL);
        WORKER_enter_native();
        ST_sha256(first, first_count, digest);
        WORKER_leave_native();
        crypto_free(first, first_count);
        return crypto_answer(string_from_c((const char *) digest, sizeof digest));

    case CRYPTO_CMD_HMAC:
        if (!crypto_is_bytes(a) || !crypto_is_bytes(b))
            return 0;
        first  = crypto_copy_out(a, &first_count);
        second = crypto_copy_out(b, &second_count);
        if (first == NULL || second == NULL) {
            crypto_free(first, first_count);
            crypto_free(second, second_count);
            return crypto_answer(ST_NIL);
        }
        WORKER_enter_native();
        ST_hmac_sha256(first, first_count, second, second_count, digest);
        WORKER_leave_native();
        crypto_free(first, first_count);
        crypto_free(second, second_count);
        return crypto_answer(string_from_c((const char *) digest, sizeof digest));

    case CRYPTO_CMD_PBKDF2: {
        int64_t     iterations;
        int         rc;
        st_oop      key;

        if (!crypto_is_bytes(a) || !crypto_is_bytes(b) || !OM_is_int(c))
            return 0;
        iterations = (int64_t) OM_int_value(c);
        if (iterations < 1 || iterations > CRYPTO_MAX_ITERATIONS)
            return 0;
        first  = crypto_copy_out(a, &first_count);
        second = crypto_copy_out(b, &second_count);
        if (first == NULL || second == NULL) {
            crypto_free(first, first_count);
            crypto_free(second, second_count);
            return crypto_answer(ST_NIL);
        }
        WORKER_enter_native();
        rc = ST_pbkdf2_hmac_sha256(first, first_count, second, second_count,
                                   (uint32_t) iterations, digest, sizeof digest);
        WORKER_leave_native();
        crypto_free(first, first_count);
        crypto_free(second, second_count);
        if (rc != 0)
            return crypto_answer(ST_NIL);
        key = string_from_c((const char *) digest, sizeof digest);
        ST_crypto_wipe(digest, sizeof digest);
        return crypto_answer(key);
    }

    case CRYPTO_CMD_RANDOM: {
        uint32_t    n;
        uint32_t    i;

        if (!crypto_is_bytes(a))
            return 0;
        n = OM_fetch_byte_length(a);
        first = (unsigned char *) malloc(n ? n : 1);
        if (first == NULL)
            return crypto_answer(ST_NIL);
        if (n > 0 && NET_random_bytes(first, n) != 0) {
            crypto_free(first, n);
            return crypto_answer(ST_NIL);
        }
        for (i = 0; i < n; ++i)
            OM_store_byte(i, a, first[i]);
        crypto_free(first, n);
        return crypto_answer(ST_TRUE);
    }

    case CRYPTO_CMD_EQUAL: {
        int     equal;

        if (!crypto_is_bytes(a) || !crypto_is_bytes(b))
            return 0;
        first  = crypto_copy_out(a, &first_count);
        second = crypto_copy_out(b, &second_count);
        if (first == NULL || second == NULL) {
            crypto_free(first, first_count);
            crypto_free(second, second_count);
            return crypto_answer(ST_NIL);
        }
        equal = first_count == second_count
             && ST_constant_time_equal(first, second, first_count);
        crypto_free(first, first_count);
        crypto_free(second, second_count);
        return crypto_answer(equal ? ST_TRUE : ST_FALSE);
    }

    default:
        return 0;
    }
}

/*  ----------  The network  ----------
 *
 *  primitive 208 -- Socket class >> primCommand:with:with:with:
 *
 *  One primitive with a command number, for the reason 129 and 130 are:
 *  a subsystem that grows should grow inside its own number.  The shape
 *  is 129's exactly -- four fixed slots, arguments copied out before any
 *  call, answers built after -- and so is the contract: the primitive
 *  FAILS when it was called wrongly, which is a bug in the Socket class
 *  and reaches its fallback code; it answers NIL when the operating system
 *  said no, with Socket class>>lastError carrying the reason; and it
 *  answers FALSE when a non-blocking call could not complete yet, which is
 *  the ordinary case and is what tells the caller to arm and wait.
 *
 *  What is NOT here is any blocking.  Every descriptor is non-blocking and
 *  a worker never waits in this primitive; it waits on a Semaphore that
 *  the network's own thread signals.  See src/net/st_socket.h.
 *
 *  Bytes cross in a per-thread buffer of 64 KiB: RECV reads into it and
 *  copies into the caller's byte object afterwards, SEND copies out first.
 *  That is the file primitive's pattern, and it keeps every pointer into
 *  an object's body out of the network layer, which the parking of
 *  getaddrinfo requires and which costs nothing next to a system call.
 */

/*  The command numbers, as Socket's class-side methods name them.  */
enum {
    NET_CMD_AVAILABLE       =  0,
    NET_CMD_LAST_ERROR      =  1,
    NET_CMD_LAST_ERRNO      =  2,
    NET_CMD_LISTEN          =  3,   /*  host, port, backlog        */
    NET_CMD_ACCEPT          =  4,   /*  listener                   */
    NET_CMD_RECV            =  5,   /*  handle, buffer, max        */
    NET_CMD_SEND            =  6,   /*  handle, bytes, start       */
    NET_CMD_CLOSE           =  7,   /*  handle                     */
    NET_CMD_SHUTDOWN_WRITE  =  8,   /*  handle                     */
    NET_CMD_SET_SEMAPHORES  =  9,   /*  handle, read, write        */
    NET_CMD_ARM             = 10,   /*  handle, mask               */
    NET_CMD_CONNECT         = 11,   /*  host, port                 */
    NET_CMD_CONNECT_RESULT  = 12,   /*  handle                     */
    NET_CMD_LOCAL_PORT      = 13,   /*  handle                     */
    NET_CMD_PEER_ADDRESS    = 14,   /*  handle                     */
    NET_CMD_SET_OPTION      = 15,   /*  handle, option, value      */
    NET_CMD_RANDOM_BYTES    = 16,   /*  buffer                     */
    NET_CMD_ARGUMENTS       = 17,
    NET_CMD_STOP_REQUESTED  = 18,
    NET_CMD_OPEN_COUNT      = 19,
    NET_CMD_ADDRESS_COUNT   = 20,   /*  host, port                 */
    NET_CMD_TLS_AVAILABLE   = 21,
    NET_CMD_TLS_START       = 22,   /*  handle, host name          */
    NET_CMD_TLS_HANDSHAKE   = 23,   /*  handle                     */
    NET_CMD_IS_TLS          = 24,   /*  handle                     */
    NET_CMD_ENVIRONMENT     = 25,   /*  name                       */
    NET_CMD_DISARM          = 26,   /*  handle, mask               */
    NET_CMD_STOP_GRACE      = 27,
    NET_CMD_IS_RESERVE      = 28,   /*  handle                     */
    NET_CMD_DESCRIPTOR_LIMIT = 29,
    NET_CMD_TLS_CLOSE_NOTICE = 30   /*  handle                     */
};

#define NET_SCRATCH_BYTES   65536

/*
 *  0 fresh, 1 initialising, 2 up.  A compare-and-swap, so two workers
 *  opening their first sockets together set the scheduler's hooks once.
 */
static st_atomic_int        net_prim_state;

int
ST_net_init(void)
{
    int expected = 0;

    if (ST_cas_strong(&net_prim_state, &expected, 1)) {
        /*
         *  The async queue's lock before the thread that will post to it,
         *  and the wait hook before any worker can idle on a socket.
         */
        SCHED_async_init();
        if (NET_init(SCHED_signal_token) != 0) {
            fprintf(stderr, "st2026: cannot initialise the network: %s\n",
                    NET_last_error());
            ST_store_release(&net_prim_state, 0);
            return -1;
        }
        SCHED_set_external_wait_hook(NET_waits_pending);
        ST_store_release(&net_prim_state, 2);
        return 0;
    }
    while (ST_load_acquire(&net_prim_state) == 1)
        ST_spin_hint();
    return ST_load_acquire(&net_prim_state) == 2 ? 0 : -1;
}

/*  Answer, having popped the receiver and four arguments.  */
static int
net_answer(st_oop value)
{
    if (value == ST_OOP_INVALID)
        return 0;
    ST_pop_n(5);
    ST_push(value);
    return 1;
}

#ifdef ST_OM_MT

static _Thread_local unsigned char  net_scratch[NET_SCRATCH_BYTES];

/*
 *  A port argument: a SmallInteger from 0 to 65535, or -1 for anything
 *  else, which fails the primitive.  A port is sixteen bits and the value
 *  was cast to an int and handed to getaddrinfo as decimal text, which
 *  kept the low sixteen bits of whatever it was given: listenOn: 65536 +
 *  40123 listened on 40123, and a connect to 65536 + P reached P (Bugs5
 *  NET-12).  Socket and ServerSocket refuse such a number first, by name;
 *  this is the VM not trusting that they did.
 */
static int
net_port_arg(st_oop p)
{
    st_int  v;

    if (!OM_is_int(p))
        return -1;
    v = OM_int_value(p);
    return v >= 0 && v <= 65535 ? (int) v : -1;
}

/*  A handle argument: a SmallInteger, or -1.  */
static int64_t
net_handle_arg(st_oop p)
{
    if (!OM_is_int(p))
        return -1;
    return (int64_t) OM_int_value(p);
}

/*  A byte object, or not.  */
static int
net_is_bytes(st_oop p)
{
    return OM_is_object(p) && !OM_pointer_bit(p);
}

/*
 *  A byte object the VM may write into: what the two commands that WRITE
 *  bytes -- a receive, and the entropy source -- are given to fill.
 *
 *  net_is_bytes was the whole check, and every byte object is one: `Socket
 *  primCommand: 16 with: #sym with: nil with: nil' answered true having
 *  overwritten an interned Symbol, so the symbol table held an object whose
 *  characters no longer matched where it was hashed, for the life of the
 *  image and into the next snapshot (Bugs08 NET-3); a CompiledMethod given
 *  to a receive would have had its bytecodes replaced by what the network
 *  sent.  The objects refused are those whose bytes ARE what they mean and
 *  whose class the VM can name: a Symbol (any, sealed or not -- a Symbol
 *  being interned is no buffer either), a CompiledMethod, a Float and a
 *  LargePositiveInteger.  A String or a ByteArray is a buffer, as Socket
 *  always passes; ByteArray is not a guaranteed pointer, so it cannot be
 *  the one class allowed, and LargeNegativeInteger is not one either, so
 *  it is the one meaningful byte object this cannot see.
 */
static int
net_is_writable_bytes(st_oop p)
{
    st_oop  class;

    if (!net_is_bytes(p) || is_a_symbol(p))
        return 0;
    class = OM_fetch_class(p);
    return class != ST_CLASS_COMPILED_METHOD && class != ST_CLASS_FLOAT
        && class != ST_CLASS_LARGE_POSITIVE_INTEGER;
}

/*  A Semaphore or nil, or not.  */
static int
net_is_semaphore_or_nil(st_oop p)
{
    return p == ST_NIL || SCHED_is_semaphore(p);
}

/*
 *  What a call answered: a count, would-block, or a failure.  The two
 *  other waits -- a TLS read that must first write, a TLS write that
 *  must first read, a handshake that is either -- are answered as the
 *  SmallIntegers -1 (wait readable) and -2 (wait writable), which no
 *  count can be; false stays "wait the obvious way", so that a plain
 *  socket's caller reads exactly what it always read.
 */
static st_oop
net_result(long n)
{
    if (n == NET_WOULD_BLOCK)
        return ST_FALSE;
    if (n == NET_WANT_READ)
        return OM_int_oop(-1);
    if (n == NET_WANT_WRITE)
        return OM_int_oop(-2);
    if (n < 0)
        return ST_NIL;
    return OM_int_oop((st_int) n);
}

static int  net_command_run(st_int command);

#endif  /*  ST_OM_MT  */

static int
primitive_net_command(void)
{
    st_oop  c   = ST_stack_value(0);
    st_oop  b   = ST_stack_value(1);
    st_oop  a   = ST_stack_value(2);
    st_oop  cmd = ST_stack_value(3);
    st_int  command;

    if (!OM_is_int(cmd))
        return 0;
    command = OM_int_value(cmd);

#ifndef ST_OM_MT
    /*
     *  The Blue Book memory has fifteen-bit SmallIntegers, which cannot
     *  hold a generation-tagged handle, and no worker pool, which is what
     *  a server is for.  It can say so, and nothing else.
     */
    switch (command) {
    case NET_CMD_AVAILABLE:
    case NET_CMD_TLS_AVAILABLE:
        return net_answer(ST_FALSE);
    case NET_CMD_LAST_ERROR: {
        static const char text[] = "this build has no sockets: the Blue "
                                   "Book memory cannot hold a handle";

        return net_answer(string_from_c(text, sizeof text - 1));
    }
    case NET_CMD_ENVIRONMENT: {
        /*  The one command with no socket in it works in every build.  */
        char        name[256];
        const char *value;

        if (!c_from_string(a, name, sizeof name))
            return 0;
        value = NET_environment(name);
        (void) b; (void) c;
        return net_answer(value ? string_from_c(value, strlen(value)) : ST_NIL);
    }
    default:
        (void) a; (void) b; (void) c;
        return 0;
    }
#else
    /*
     *  What a command's failure said is filed under the process that made
     *  it, and lastError and lastErrno read the asking process's entry
     *  (Bugs10 FILES-2, sockets; see failure_note).  The socket layer kept
     *  them per worker thread, and Socket class>>check: asks for them with
     *  two more primitives after the one that answered nil: a process
     *  preempted in between -- by the Delay timer, by another socket's
     *  semaphore -- was resumed on another worker and raised a NetError
     *  with that thread's last words, another process's refused bind or
     *  unknown host, while Socket class>>lastError's comment promised the
     *  failure "on THIS process".  The layer's own words are cleared
     *  before each command, so a failure filed is exactly what that
     *  command said; a command that says nothing leaves the process's
     *  last failure as it was, which is what the thread's words did, and
     *  costs a socket's every successful send and receive nothing.
     */
    {
        failure_note    note;
        const char     *text;
        int             answered;

        (void) a; (void) b; (void) c;
        switch (command) {
        case NET_CMD_LAST_ERROR:
            note_recall(NOTE_SOCKET, &note);
            return net_answer(string_from_c(note.text, strlen(note.text)));
        case NET_CMD_LAST_ERRNO:
            note_recall(NOTE_SOCKET, &note);
            return net_answer(OM_int_oop((st_int) note.code));
        }
        NET_clear_error();
        answered = net_command_run(command);
        text = NET_last_error();
        if (text[0])
            note_failure(NOTE_SOCKET, NET_last_errno(), text, NULL);
        return answered;
    }
#endif
}

#ifdef ST_OM_MT
/*  Every command but the two that read what a failure said.  */
static int
net_command_run(st_int command)
{
    st_oop  c   = ST_stack_value(0);
    st_oop  b   = ST_stack_value(1);
    st_oop  a   = ST_stack_value(2);

    if (command != NET_CMD_AVAILABLE && ST_net_init() != 0)
        return net_answer(ST_NIL);

    switch (command) {

    case NET_CMD_AVAILABLE:
        return net_answer(NET_available() ? ST_TRUE : ST_FALSE);

    case NET_CMD_LISTEN: {
        char        host[256];
        int         port;
        int         backlog;
        int64_t     handle;

        if (a == ST_NIL)
            host[0] = '\0';
        else if (!c_from_string(a, host, sizeof host))
            return 0;
        if ((port = net_port_arg(b)) < 0)
            return 0;
        backlog = OM_is_int(c) ? clamped_int_value(c) : 0;
        handle  = NET_listen(host, port, backlog);
        return net_answer(handle < 0 ? ST_NIL : OM_int_oop((st_int) handle));
    }

    case NET_CMD_ACCEPT: {
        int64_t handle = net_handle_arg(a);
        int64_t got;

        if (handle < 0)
            return 0;
        got = NET_accept(handle);
        if (got == NET_WOULD_BLOCK)
            return net_answer(ST_FALSE);
        return net_answer(got < 0 ? ST_NIL : OM_int_oop((st_int) got));
    }

    case NET_CMD_RECV: {
        int64_t     handle = net_handle_arg(a);
        uint32_t    room;
        size_t      want;
        long        n;
        long        i;

        if (handle < 0 || !net_is_writable_bytes(b) || !OM_is_int(c))
            return 0;
        room = OM_fetch_byte_length(b);
        want = (size_t) OM_int_value(c);
        if (want > room)
            want = room;
        if (want > NET_SCRATCH_BYTES)
            want = NET_SCRATCH_BYTES;
        n = NET_recv(handle, net_scratch, want);
        for (i = 0; i < n; ++i)
            OM_store_byte((uint32_t) i, b, net_scratch[i]);
        return net_answer(net_result(n));
    }

    case NET_CMD_SEND: {
        int64_t     handle = net_handle_arg(a);
        uint32_t    length;
        uint32_t    start;
        size_t      count;
        size_t      i;

        if (handle < 0 || !net_is_bytes(b) || !OM_is_int(c)
         || OM_int_value(c) < 1)
            return 0;
        length = OM_fetch_byte_length(b);
        /*  Compared whole before it is narrowed (Bugs08 INTERP-1).  */
        if ((uint64_t) OM_int_value(c) > (uint64_t) length)
            return net_answer(OM_int_oop(0));
        start  = (uint32_t) OM_int_value(c) - 1;       /*  1-based in  */
        count = length - start;
        if (count > NET_SCRATCH_BYTES)
            count = NET_SCRATCH_BYTES;
        for (i = 0; i < count; ++i)
            net_scratch[i] = OM_fetch_byte(start + (uint32_t) i, b);
        return net_answer(net_result(NET_send(handle, net_scratch, count)));
    }

    case NET_CMD_CLOSE: {
        int64_t     handle = net_handle_arg(a);
        uintptr_t   old_read;
        uintptr_t   old_write;
        int         rc;

        if (handle < 0)
            return 0;
        rc = NET_close(handle, &old_read, &old_write);
        /*
         *  The counts the Semaphores held for the table, released now that
         *  the slot is gone and no thread can hand them to the scheduler.
         */
        if (old_read)
            OM_decrease_ref((st_oop) old_read);
        if (old_write)
            OM_decrease_ref((st_oop) old_write);
        return net_answer(rc == 0 ? ST_TRUE : ST_NIL);
    }

    case NET_CMD_SHUTDOWN_WRITE: {
        int64_t handle = net_handle_arg(a);

        if (handle < 0)
            return 0;
        return net_answer(NET_shutdown_write(handle) == 0 ? ST_TRUE : ST_NIL);
    }

    case NET_CMD_SET_SEMAPHORES: {
        int64_t     handle = net_handle_arg(a);
        uintptr_t   old_read;
        uintptr_t   old_write;
        int         rc;

        if (handle < 0 || !net_is_semaphore_or_nil(b)
         || !net_is_semaphore_or_nil(c))
            return 0;
        /*
         *  Counted BEFORE the table holds them, released AFTER it lets
         *  them go, so that at no instant does the I/O thread hold a token
         *  whose object could be reclaimed.
         */
        if (b != ST_NIL)
            OM_increase_ref(b);
        if (c != ST_NIL)
            OM_increase_ref(c);
        rc = NET_set_tokens(handle,
                            b == ST_NIL ? 0 : (uintptr_t) b,
                            c == ST_NIL ? 0 : (uintptr_t) c,
                            &old_read, &old_write);
        if (rc != 0) {
            if (b != ST_NIL)
                OM_decrease_ref(b);
            if (c != ST_NIL)
                OM_decrease_ref(c);
            return net_answer(ST_NIL);
        }
        if (old_read)
            OM_decrease_ref((st_oop) old_read);
        if (old_write)
            OM_decrease_ref((st_oop) old_write);
        return net_answer(ST_TRUE);
    }

    case NET_CMD_ARM: {
        int64_t handle = net_handle_arg(a);
        int     events;

        if (handle < 0 || !int_value_ok(b, &events))
            return 0;
        return net_answer(NET_arm(handle, events) == 0
                          ? ST_TRUE : ST_NIL);
    }

    case NET_CMD_DISARM: {
        int64_t handle = net_handle_arg(a);
        int     events;

        if (handle < 0 || !int_value_ok(b, &events))
            return 0;
        return net_answer(NET_disarm(handle, events) == 0
                          ? ST_TRUE : ST_NIL);
    }

    case NET_CMD_CONNECT: {
        char        host[256];
        int64_t     handle;
        int         index;

        if (!c_from_string(a, host, sizeof host) || net_port_arg(b) < 0)
            return 0;
        /*  c: which of the host's addresses, from 0; nil is the first.  */
        index = 0;
        if (OM_is_int(c) && !int_value_ok(c, &index))
            return 0;
        if (index < 0)
            return 0;
        handle = NET_connect(host, (int) OM_int_value(b), index);
        return net_answer(handle < 0 ? ST_NIL : OM_int_oop((st_int) handle));
    }

    case NET_CMD_ADDRESS_COUNT: {
        char        host[256];
        int         count;

        if (!c_from_string(a, host, sizeof host) || net_port_arg(b) < 0)
            return 0;
        count = NET_address_count(host, (int) OM_int_value(b));
        return net_answer(count < 0 ? ST_NIL : OM_int_oop((st_int) count));
    }

    case NET_CMD_TLS_AVAILABLE:
        return net_answer(NET_tls_available() ? ST_TRUE : ST_FALSE);

    case NET_CMD_TLS_START: {
        int64_t handle = net_handle_arg(a);
        char    host[256];

        if (handle < 0 || !c_from_string(b, host, sizeof host))
            return 0;
        return net_answer(NET_tls_start(handle, host) == 0 ? ST_TRUE : ST_NIL);
    }

    case NET_CMD_TLS_HANDSHAKE: {
        /*  true when done; -1 or -2 to wait, as net_result spells them.  */
        int64_t handle = net_handle_arg(a);
        int     rc;

        if (handle < 0)
            return 0;
        rc = NET_tls_handshake(handle);
        return net_answer(rc == 0 ? ST_TRUE : net_result(rc));
    }

    case NET_CMD_IS_TLS: {
        int64_t handle = net_handle_arg(a);

        if (handle < 0)
            return 0;
        return net_answer(NET_is_tls(handle) ? ST_TRUE : ST_FALSE);
    }

    case NET_CMD_TLS_CLOSE_NOTICE: {
        /*
         *  Whether the TLS peer sent its close notice: true, false, or
         *  nil for a socket with no TLS (Bugs09 NET-4; see
         *  NET_tls_close_notice).
         */
        int64_t handle = net_handle_arg(a);
        int     seen;

        if (handle < 0)
            return 0;
        seen = NET_tls_close_notice(handle);
        return net_answer(seen < 0 ? ST_NIL : seen ? ST_TRUE : ST_FALSE);
    }

    case NET_CMD_ENVIRONMENT: {
        char        name[256];
        const char *value;

        if (!c_from_string(a, name, sizeof name))
            return 0;
        value = NET_environment(name);
        return net_answer(value ? string_from_c(value, strlen(value)) : ST_NIL);
    }

    case NET_CMD_CONNECT_RESULT: {
        int64_t handle = net_handle_arg(a);
        int     rc;

        if (handle < 0)
            return 0;
        rc = NET_connect_result(handle);
        return net_answer(rc == 0 ? ST_TRUE
                        : rc == NET_WOULD_BLOCK ? ST_FALSE : ST_NIL);
    }

    case NET_CMD_LOCAL_PORT: {
        int64_t handle = net_handle_arg(a);
        int     port;

        if (handle < 0)
            return 0;
        port = NET_local_port(handle);
        return net_answer(port < 0 ? ST_NIL : OM_int_oop((st_int) port));
    }

    case NET_CMD_PEER_ADDRESS: {
        int64_t handle = net_handle_arg(a);
        char    text[128];

        if (handle < 0)
            return 0;
        if (NET_peer_address(handle, text, sizeof text) != 0)
            return net_answer(ST_NIL);
        return net_answer(string_from_c(text, strlen(text)));
    }

    case NET_CMD_SET_OPTION: {
        int64_t handle = net_handle_arg(a);
        int     option;

        if (handle < 0 || !int_value_ok(b, &option))
            return 0;
        return net_answer(NET_set_option(handle, option,
                                         c == ST_TRUE) == 0
                          ? ST_TRUE : ST_NIL);
    }

    case NET_CMD_RANDOM_BYTES: {
        uint32_t    n;
        uint32_t    i;

        if (!net_is_writable_bytes(a))
            return 0;
        n = OM_fetch_byte_length(a);
        if (n > NET_SCRATCH_BYTES)
            n = NET_SCRATCH_BYTES;
        if (NET_random_bytes(net_scratch, n) != 0)
            return net_answer(ST_NIL);
        for (i = 0; i < n; ++i)
            OM_store_byte(i, a, net_scratch[i]);
        return net_answer(ST_TRUE);
    }

    case NET_CMD_ARGUMENTS: {
        int     n = NET_argument_count();
        int     i;
        st_oop  array = OM_instantiate_pointers(ST_CLASS_ARRAY, (uint32_t) n);

        if (!OM_is_present(array))
            return 0;
        /*
         *  On the stack while the strings are made: a collection during
         *  one of those allocations sees the array only through this
         *  context, and a reference held only in C protects nothing.
         */
        ST_push(array);
        for (i = 0; i < n; ++i) {
            const char *text = NET_argument(i);
            st_oop      s    = string_from_c(text, strlen(text));

            if (!OM_is_present(s)) {
                ST_pop_n(1);
                return 0;
            }
            OM_store_pointer((uint32_t) i, array, s);
        }
        ST_pop_n(1);
        return net_answer(array);
    }

    case NET_CMD_STOP_REQUESTED:
        /*
         *  Asking is also how an image says it takes stop requests, and
         *  from then on a SIGTERM is passed to it here rather than stopping
         *  the pool under it (Bugs07 NET-5, st_socket.h).  The scheduler's
         *  own flag is still read: a stop that is already happening is a
         *  stop to report.
         */
        return net_answer(NET_stop_asked() || SCHED_stop_requested()
                          ? ST_TRUE : ST_FALSE);

    case NET_CMD_IS_RESERVE: {
        /*  Accepted only in the spare descriptor's room (Bugs07 NET-3).  */
        int64_t handle = net_handle_arg(a);

        if (handle < 0)
            return 0;
        return net_answer(NET_is_reserve(handle) ? ST_TRUE : ST_FALSE);
    }

    case NET_CMD_DESCRIPTOR_LIMIT: {
        /*  The descriptor limit in force, or nil (Bugs07 NET-3).  */
        long    limit = NET_descriptor_limit();

        return net_answer(limit < 0 ? ST_NIL : OM_int_oop((st_int) limit));
    }

    case NET_CMD_STOP_GRACE:
        /*  How long an asked image has before the pool is stopped.  */
        return net_answer(OM_int_oop((st_int) NET_stop_grace_ms()));

    case NET_CMD_OPEN_COUNT:
        return net_answer(OM_int_oop((st_int) NET_open_count()));

    default:
        return 0;
    }
}
#endif  /*  ST_OM_MT  */

/*  ----------  The database  ----------
 *
 *  primitive 129 -- Odbc class >> primCommand:with:with:with:
 *
 *  ONE primitive with a command number, not thirty numbered primitives, for
 *  the reason primitive 130 is one primitive for the whole file system: a
 *  subsystem that grows should grow inside its own number rather than eat
 *  its way through a space of 255 that the Blue Book, Squeak, Pharo and this
 *  system are all already spending.  Adding a command here costs a case;
 *  adding a primitive costs a number that can never be given back.
 *
 *  Four argument slots, fixed, so that the hot path -- read one column of
 *  one row -- allocates nothing to make the call.  A command needing more
 *  than three operands packs the extras into an Array in the third, which is
 *  only ever the catalogue calls and the date binders, none of them hot.
 *
 *  ARGUMENTS ARE COPIED OUT OF THE OBJECT MEMORY BEFORE THE CALL, and results
 *  are built after it.  This is not tidiness.  ST_odbc_* parks the worker for
 *  the duration of anything that can block, which lets the collector run
 *  while this thread is inside the driver -- so an OOP survives, being an
 *  object-table index, but a pointer into an object's bytes does not.  Every
 *  string below is therefore copied to the C heap or a local buffer first,
 *  and every answer is made from C values afterwards.
 */

/*  The command numbers, as Odbc's class-side methods name them.  */
enum {
    ODBC_AVAILABLE          =  0,
    ODBC_LAST_ERROR         =  1,
    ODBC_CONNECT            =  2,
    ODBC_DISCONNECT         =  3,
    ODBC_IS_CONNECTED       =  4,
    ODBC_SET_AUTOCOMMIT     =  5,
    ODBC_SET_READ_ONLY      =  6,
    ODBC_COMMIT             =  7,
    ODBC_ROLLBACK           =  8,
    ODBC_INFO_STRING        =  9,
    ODBC_SET_SCHEMA         = 10,
    ODBC_GET_SCHEMA         = 11,
    ODBC_PREPARE            = 12,
    ODBC_CLOSE_STATEMENT    = 13,
    ODBC_CLEAR_PARAMETERS   = 14,
    ODBC_BIND               = 15,
    ODBC_BIND_NULL          = 16,
    ODBC_EXECUTE            = 17,
    ODBC_EXECUTE_DIRECT     = 18,
    ODBC_FETCH              = 19,
    ODBC_ROW_COUNT          = 20,
    ODBC_COLUMN_COUNT       = 21,
    ODBC_DESCRIBE_COLUMN    = 22,
    ODBC_GET_VALUE          = 23,
    ODBC_TABLES             = 24,
    ODBC_COLUMNS            = 25,
    ODBC_PRIMARY_KEYS       = 26,
    ODBC_IMPORTED_KEYS      = 27,
    ODBC_BIND_DATE          = 28,
    ODBC_BIND_TIME          = 29,
    ODBC_BIND_TIMESTAMP     = 30,
    /*
     *  A ByteArray parameter has its own command for the reason the dates
     *  have theirs: the primitive cannot tell a ByteArray from a String
     *  once it is here.  Both are byte objects, and ByteArray is not one of
     *  the guaranteed object pointers, so the class cannot be named in C
     *  without a lookup that would have to survive a snapshot.  The caller
     *  knows, and says so by which command it sends (Bugs4 FILES-1).
     */
    ODBC_BIND_BYTES         = 31,
    /*
     *  Whether the server is still at the other end of a connection, from
     *  the driver (SQL_ATTR_CONNECTION_DEAD).  IS_CONNECTED answers only
     *  whether the handle is one of this process's, which is true of a
     *  connection the server dropped mid-request for as long as the object
     *  lives; a pool that put such a connection back handed it to the
     *  next request and the next (Bugs6 FILES-8).
     */
    ODBC_IS_ALIVE           = 32,
    /*
     *  The SQLSTATE of the most recent failure on this thread, on its own,
     *  or nil when no driver described it (Bugs08 FILES-18): LAST_ERROR
     *  carries it in brackets in the middle of a sentence.
     */
    ODBC_LAST_STATE         = 33,
    /*
     *  Close a statement's result set and keep the statement prepared, its
     *  parameters bound: what DbCursor>>close sends for a cursor that does
     *  not own its statement, a DbCommand's, so that a cursor closed before
     *  its last row does not hold a streaming driver's connection until the
     *  command runs again (Bugs11 FILES-3).
     */
    ODBC_CLOSE_CURSOR       = 34
};

/*
 *  A Smalltalk byte object as a C string on the heap, or NULL.
 *
 *  On the heap rather than in a buffer because the longest thing that comes
 *  through here is SQL, and QueryBuilder writes SQL as long as the query is.
 *  A fixed buffer would work for years and then silently truncate somebody's
 *  forty-table join into a syntax error.
 *
 *  nil answers NULL with *ok set, which is how "no schema was named" reaches
 *  ODBC as the pattern that matches any -- see the note on pattern() in
 *  st_odbc.c, where an empty string would instead match nothing.
 */
/*
 *  Why the last odbc_string refused, per thread (Bugs07 FILES-15).  It was
 *  one plain static shared by every worker, and two workers binding at
 *  once raced on it -- a C11 data race, and one of them could report "a
 *  NUL" for a different refusal or the general sentence for a NUL.  The
 *  setter and its reader are the same primitive on the same thread, so a
 *  thread of its own is all the flag ever needed.
 */
static _Thread_local int    odbc_string_held_nul;
static int      odbc_answer(st_oop value);

/*
 *  The answer for a text odbc_string refused: a NUL inside is a refusal
 *  the caller is told about -- nil, with the last error saying what was
 *  wrong -- where it used to fail the primitive like a wrong argument and
 *  be reported as "the database primitive was called wrongly" (Bugs6
 *  FILES-10).  Anything else still fails the primitive.
 */
static int
odbc_refused_string(void)
{
    if (odbc_string_held_nul) {
        odbc_string_held_nul = 0;
        ST_odbc_set_error("the text holds a NUL character, which ODBC "
                          "cannot carry");
        return odbc_answer(ST_NIL);
    }
    return 0;
}

static char *
odbc_string(st_oop s, int *ok)
{
    uint32_t    n;
    uint32_t    i;
    char       *text;

    *ok = 0;
    odbc_string_held_nul = 0;
    if (s == ST_NIL) {
        *ok = 1;
        return NULL;
    }
    if (!OM_is_object(s) || OM_pointer_bit(s))
        return NULL;
    n = OM_fetch_byte_length(s);
    /*
     *  A NUL inside is refused rather than truncated, for c_from_string's
     *  reason (Bugs4 PRIM-4): what comes through here is a connection
     *  string, a SQL statement or a catalogue pattern, and a driver handed
     *  the prefix would connect somewhere else or run a different
     *  statement, with nothing said.  The bound PARAMETERS do not come
     *  through here -- they carry their length to SQLBindParameter and may
     *  hold any byte, which is Bugs4 FILES-1 in odbc_bind_value.
     */
    for (i = 0; i < n; ++i) {
        if (OM_fetch_byte(i, s) == 0) {
            odbc_string_held_nul = 1;
            return NULL;
        }
    }
    text = malloc((size_t) n + 1);
    if (!text)
        return NULL;
    for (i = 0; i < n; ++i)
        text[i] = (char) OM_fetch_byte(i, s);
    text[n] = '\0';
    *ok = 1;
    return text;
}

/*
 *  A Smalltalk byte object as a buffer of its REAL length, on the C heap.
 *
 *  This is what a bound PARAMETER goes through, and the difference from
 *  odbc_string is the whole of Bugs4 FILES-1.  odbc_bind_value used to bind
 *  every byte object with `strlen(text)', which is not the object's length:
 *  it is the distance to the first zero byte.  A String with an embedded NUL
 *  lost everything from the NUL on and a ByteArray BLOB was cut at its first
 *  0x00 -- a six-byte BLOB #(1 2 0 3 4 255) went into SQLite as two bytes,
 *  and one beginning with zero went in empty.  SQLBindParameter is handed a
 *  length and honours it; only the length handed in was wrong.
 *
 *  A NUL is not refused here, unlike odbc_string.  A parameter is data, and
 *  data may hold any byte; a connection string or a SQL statement is not,
 *  and truncating one of those silently connects somewhere else.
 *
 *  The buffer is one byte longer than the object and zero-terminated, so
 *  that a zero-length object still answers a real pointer -- ODBC wants a
 *  buffer address even for an empty parameter -- and so that the text path
 *  can hand it to anything that reads a C string as well as its length.
 */
static void *
odbc_bytes(st_oop s, size_t *length)
{
    uint32_t    n;
    uint32_t    i;
    char       *bytes;

    *length = 0;
    if (!OM_is_object(s) || OM_pointer_bit(s))
        return NULL;
    n = OM_fetch_byte_length(s);
    bytes = malloc((size_t) n + 1);
    if (!bytes)
        return NULL;
    for (i = 0; i < n; ++i)
        bytes[i] = (char) OM_fetch_byte(i, s);
    bytes[n] = '\0';
    *length = (size_t) n;
    return bytes;
}

/*
 *  An integer answer, whatever its size.
 *
 *  The Blue Book memory's SmallInteger holds fifteen bits, so on that build
 *  an ordinary row id is already too big and the LargePositiveInteger path
 *  is the common one rather than the exception.  A large NEGATIVE value is
 *  the one case answered as text: LargeNegativeInteger is not among the
 *  guaranteed object pointers, so the class cannot be named from here
 *  without a global lookup that would have to work in a resumed image too.
 *  The caller knows the column's type and sends asNumber, which is exact,
 *  and the case is a negative BIGINT beyond 2^62 -- rare enough that paying
 *  for it in text costs nothing real.
 */
static st_oop
odbc_integer(int64_t value)
{
    st_oop      big;
    unsigned    bytes = 0;
    uint64_t    scan;
    unsigned    i;

    if (value >= (int64_t) ST_INT_MIN && value <= (int64_t) ST_INT_MAX)
        return OM_int_oop((st_int) value);
    if (value < 0) {
        char    text[32];

        snprintf(text, sizeof text, "%lld", (long long) value);
        return string_from_c(text, strlen(text));
    }
    scan = (uint64_t) value;
    while (scan) {
        ++bytes;
        scan >>= 8;
    }
    big = OM_instantiate_bytes(ST_CLASS_LARGE_POSITIVE_INTEGER, bytes);
    if (!OM_is_present(big))
        return ST_OOP_INVALID;
    for (i = 0; i < bytes; ++i)
        OM_store_byte(i, big, (uint8_t) (((uint64_t) value >> (i * 8)) & 0xFF));
    return big;
}

/*  A SmallInteger argument, or -1 for anything else.  */
static int
odbc_int_arg(st_oop p)
{
    int     v;

    return int_value_ok(p, &v) ? v : -1;
}

/*
 *  A connection or statement handle argument, or -1 for anything else.
 *
 *  A handle is a slot and the serial of the claim that filled it (Bugs6
 *  FILES-1; see st_odbc.h), which is a SmallInteger under the 64-bit
 *  memory and a LargePositiveInteger of up to eight bytes under the Blue
 *  Book one, whose SmallIntegers stop at 16383.  Both are read here, so
 *  the image never has to know which it was handed; it is answered by
 *  odbc_integer, which makes the same choice the other way.  Anything
 *  else -- nil, a negative, a wider number -- is -1, which st_odbc.c
 *  answers "no such database connection" for.
 */
static st_odbc_handle
odbc_handle_arg(st_oop p)
{
    if (OM_is_int(p)) {
        st_int  v = OM_int_value(p);

        return v < 0 ? -1 : (st_odbc_handle) v;
    }
    if (OM_is_object(p) && !OM_pointer_bit(p)
     && OM_fetch_class(p) == ST_CLASS_LARGE_POSITIVE_INTEGER) {
        uint32_t    n = OM_fetch_byte_length(p);
        uint64_t    v = 0;
        uint32_t    i;

        if (n > 8)
            return -1;
        for (i = 0; i < n; ++i)
            v |= (uint64_t) OM_fetch_byte(i, p) << (i * 8);
        return v > (uint64_t) INT64_MAX ? -1 : (st_odbc_handle) v;
    }
    return -1;
}

/*
 *  Element `index' of an Array argument, or nil.
 *
 *  Answers nil rather than failing for a short array so that the caller's
 *  own checking is the only checking: a date is three elements and a
 *  timestamp is seven, and a Smalltalk-side mistake should arrive as a
 *  refused bind with a message, not as a primitive failure whose fallback
 *  code has to guess what went wrong.
 */
static st_oop
odbc_element(st_oop array, uint32_t index)
{
    if (!OM_is_object(array) || !OM_pointer_bit(array)
     || OM_fetch_word_length(array) <= index)
        return ST_NIL;
    return OM_fetch_pointer(index, array);
}

/*  Answer, having popped the receiver and four arguments.  */
static int
odbc_answer(st_oop value)
{
    if (value == ST_OOP_INVALID)
        return 0;
    ST_pop_n(5);
    ST_push(value);
    return 1;
}

/*
 *  Bind one value, choosing the SQL type from the Smalltalk object's class.
 *
 *  Dates, times and timestamps are NOT here.  An Array of three integers is
 *  a date to a reader and an array of three integers to this code, and a
 *  guess that is right most of the time is the worst kind: it fails on the
 *  row where somebody stores three numbers in an array column.  So the
 *  caller names those explicitly, with their own commands.
 */
static int
odbc_bind_value(st_odbc_handle statement, int index, st_oop value)
{
    if (value == ST_NIL)
        return ST_odbc_bind_null(statement, index, 0);
    if (value == ST_TRUE)
        return ST_odbc_bind_boolean(statement, index, 1);
    if (value == ST_FALSE)
        return ST_odbc_bind_boolean(statement, index, 0);
    if (OM_is_int(value))
        return ST_odbc_bind_int(statement, index,
                                (int64_t) OM_int_value(value));
    if (!OM_is_object(value))
        return -1;
    if (OM_fetch_class(value) == ST_CLASS_FLOAT) {
        double  d;

        if (!float_value(value, &d))
            return -1;
        return ST_odbc_bind_double(statement, index, d);
    }
    if (OM_fetch_class(value) == ST_CLASS_LARGE_POSITIVE_INTEGER) {
        uint32_t    n = OM_fetch_byte_length(value);
        uint64_t    v = 0;
        uint32_t    i;

        if (n > 8)                      /*  wider than the database has  */
            return -1;
        for (i = 0; i < n; ++i)
            v |= (uint64_t) OM_fetch_byte(i, value) << (i * 8);
        if (v > (uint64_t) INT64_MAX)
            return -1;
        return ST_odbc_bind_int(statement, index, (int64_t) v);
    }
    if (!OM_pointer_bit(value)) {
        /*
         *  Any other byte object: String, Symbol, ByteArray, and the
         *  LargeNegativeInteger the caller has already turned into digits
         *  -- see odbc_integer above for why the class is not named here,
         *  and Odbc class>>statement:bind:to: for the caller that does the
         *  turning.  Bound as characters, which every database converts
         *  from.
         */
        void   *bytes;
        size_t  length;
        int     result;

        bytes = odbc_bytes(value, &length);
        if (!bytes)
            return -1;
        result = ST_odbc_bind_string(statement, index, bytes, length);
        free(bytes);
        return result;
    }
    return -1;
}

/*
 *  One column of the current row, as a Smalltalk object.
 *
 *  DECIMAL and NUMERIC arrive as their digits and are answered as a String.
 *  That is deliberate and is explained in st_odbc.h: the caller knows the
 *  column's type, sends asNumber, and gets a Fraction -- exact, where a
 *  Float would have rounded somebody's money.  Bytes are answered as a
 *  String too, for the same reason large negatives are: ByteArray is not a
 *  guaranteed object pointer, and asByteArray on the Smalltalk side is one
 *  send against a global lookup here that would have to survive a snapshot.
 */
static st_oop
odbc_value_object(const st_odbc_value *value)
{
    st_oop  array;

    switch (value->kind) {
    case ST_ODBC_NULL:
        return ST_NIL;
    case ST_ODBC_BOOLEAN:
        return value->i ? ST_TRUE : ST_FALSE;
    case ST_ODBC_INT:
        return odbc_integer(value->i);
    case ST_ODBC_DOUBLE:
        return make_float(value->d);
    case ST_ODBC_STRING:
    case ST_ODBC_DECIMAL:
    case ST_ODBC_BYTES:
        return string_from_c(value->text, value->length);
    case ST_ODBC_DATE:
        array = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
        if (!OM_is_present(array))
            return ST_OOP_INVALID;
        OM_store_pointer(0, array, OM_int_oop((st_int) value->year));
        OM_store_pointer(1, array, OM_int_oop((st_int) value->month));
        OM_store_pointer(2, array, OM_int_oop((st_int) value->day));
        return array;
    case ST_ODBC_TIME:
        array = OM_instantiate_pointers(ST_CLASS_ARRAY, 4);
        if (!OM_is_present(array))
            return ST_OOP_INVALID;
        OM_store_pointer(0, array, OM_int_oop((st_int) value->hour));
        OM_store_pointer(1, array, OM_int_oop((st_int) value->minute));
        OM_store_pointer(2, array, OM_int_oop((st_int) value->second));
        OM_store_pointer(3, array, odbc_integer(value->nanosecond));
        return array;
    case ST_ODBC_TIMESTAMP:
        array = OM_instantiate_pointers(ST_CLASS_ARRAY, 7);
        if (!OM_is_present(array))
            return ST_OOP_INVALID;
        OM_store_pointer(0, array, OM_int_oop((st_int) value->year));
        OM_store_pointer(1, array, OM_int_oop((st_int) value->month));
        OM_store_pointer(2, array, OM_int_oop((st_int) value->day));
        OM_store_pointer(3, array, OM_int_oop((st_int) value->hour));
        OM_store_pointer(4, array, OM_int_oop((st_int) value->minute));
        OM_store_pointer(5, array, OM_int_oop((st_int) value->second));
        OM_store_pointer(6, array, odbc_integer(value->nanosecond));
        return array;
    }
    return ST_NIL;
}

static int odbc_command_run(st_int command);

/*
 *  Primitive 129.  What a command's failure said is filed under the
 *  process that made it, and lastError and lastState read the asking
 *  process's entry (Bugs10 FILES-2; see failure_note).  Each command
 *  starts with nothing said, so the entry is exactly what that command
 *  left: its failure's words, or none -- "every call starts by clearing
 *  it", as Odbc class>>lastState says.
 */
static int
primitive_odbc_command(void)
{
    st_oop          cmd = ST_stack_value(3);
    st_int          command;
    failure_note    note;
    int             answered;
    const char     *text;

    if (!OM_is_int(cmd))
        return 0;
    command = OM_int_value(cmd);

    switch (command) {

    case ODBC_AVAILABLE:
        return odbc_answer(ST_odbc_available() ? ST_TRUE : ST_FALSE);

    case ODBC_LAST_ERROR:
        note_recall(NOTE_ODBC, &note);
        return odbc_answer(string_from_c(note.text, strlen(note.text)));

    case ODBC_LAST_STATE:
        note_recall(NOTE_ODBC, &note);
        return odbc_answer(note.state[0]
                         ? string_from_c(note.state, strlen(note.state))
                         : ST_NIL);
    }
    ST_odbc_set_error("");
    answered = odbc_command_run(command);
    text = ST_odbc_last_error();
    if (text[0])
        note_failure(NOTE_ODBC, 0, text, ST_odbc_last_state());
    else
        note_success(NOTE_ODBC);
    return answered;
}

static int
odbc_command_run(st_int command)
{
    st_oop  c   = ST_stack_value(0);
    st_oop  b   = ST_stack_value(1);
    st_oop  a   = ST_stack_value(2);

    switch (command) {

    case ODBC_CONNECT: {
        char           *text;
        int             ok;
        st_odbc_handle  handle;

        text = odbc_string(a, &ok);
        if (!ok || !text) {
            free(text);
            return odbc_refused_string();
        }
        handle = ST_odbc_connect(text);
        free(text);
        /*  Through odbc_integer: a handle may not be a SmallInteger
         *  everywhere (Bugs6 FILES-1); see odbc_handle_arg.  */
        return odbc_answer(handle < 0 ? ST_NIL : odbc_integer(handle));
    }

    case ODBC_DISCONNECT:
        return odbc_answer(ST_odbc_disconnect(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_IS_CONNECTED:
        return odbc_answer(ST_odbc_is_connected(odbc_handle_arg(a))
                           ? ST_TRUE : ST_FALSE);

    case ODBC_IS_ALIVE:
        return odbc_answer(ST_odbc_is_alive(odbc_handle_arg(a))
                           ? ST_TRUE : ST_FALSE);

    case ODBC_SET_AUTOCOMMIT:
        return odbc_answer(ST_odbc_set_autocommit(odbc_handle_arg(a),
                                                  b == ST_TRUE) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_SET_READ_ONLY:
        return odbc_answer(ST_odbc_set_read_only(odbc_handle_arg(a),
                                                 b == ST_TRUE) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_COMMIT:
        return odbc_answer(ST_odbc_commit(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_ROLLBACK:
        return odbc_answer(ST_odbc_rollback(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_INFO_STRING: {
        char    text[512];

        if (ST_odbc_info_string(odbc_handle_arg(a), odbc_int_arg(b),
                                text, sizeof text) != 0)
            return odbc_answer(ST_NIL);
        return odbc_answer(string_from_c(text, strlen(text)));
    }

    case ODBC_SET_SCHEMA: {
        char   *text;
        int     ok;
        int     result;

        text = odbc_string(b, &ok);
        if (!ok)
            return odbc_refused_string();
        result = ST_odbc_set_schema(odbc_handle_arg(a), text ? text : "");
        free(text);
        return odbc_answer(result == 0 ? ST_TRUE : ST_FALSE);
    }

    case ODBC_GET_SCHEMA: {
        char    text[512];

        if (ST_odbc_get_schema(odbc_handle_arg(a), text, sizeof text) != 0)
            return odbc_answer(ST_NIL);
        return odbc_answer(string_from_c(text, strlen(text)));
    }

    case ODBC_PREPARE: {
        char           *sql;
        int             ok;
        st_odbc_handle  handle;

        sql = odbc_string(b, &ok);
        if (!ok || !sql) {
            free(sql);
            return odbc_refused_string();
        }
        handle = ST_odbc_prepare(odbc_handle_arg(a), sql);
        free(sql);
        return odbc_answer(handle < 0 ? ST_NIL : odbc_integer(handle));
    }

    case ODBC_CLOSE_STATEMENT:
        return odbc_answer(ST_odbc_close_statement(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_CLEAR_PARAMETERS:
        return odbc_answer(ST_odbc_clear_parameters(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_CLOSE_CURSOR:
        return odbc_answer(ST_odbc_close_cursor(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_BIND:
        return odbc_answer(odbc_bind_value(odbc_handle_arg(a), odbc_int_arg(b),
                                           c) == 0 ? ST_TRUE : ST_FALSE);

    case ODBC_BIND_NULL: {
        int     sql_type = 0;

        if (OM_is_int(c) && !int_value_ok(c, &sql_type))
            return odbc_answer(ST_FALSE);
        return odbc_answer(ST_odbc_bind_null(odbc_handle_arg(a), odbc_int_arg(b),
                                             sql_type) == 0
                           ? ST_TRUE : ST_FALSE);
    }

    /*
     *  A ByteArray, bound as SQL_C_BINARY and at its real length.  Sent as
     *  its own command because the primitive cannot tell a ByteArray from a
     *  String; see the enum above and Bugs4 FILES-1.
     */
    case ODBC_BIND_BYTES: {
        void   *bytes;
        size_t  length;
        int     result;

        bytes = odbc_bytes(c, &length);
        if (!bytes)
            return 0;
        result = ST_odbc_bind_bytes(odbc_handle_arg(a), odbc_int_arg(b),
                                    bytes, length);
        free(bytes);
        return odbc_answer(result == 0 ? ST_TRUE : ST_FALSE);
    }

    case ODBC_BIND_DATE:
        return odbc_answer(ST_odbc_bind_date(odbc_handle_arg(a), odbc_int_arg(b),
                                             odbc_int_arg(odbc_element(c, 0)),
                                             odbc_int_arg(odbc_element(c, 1)),
                                             odbc_int_arg(odbc_element(c, 2)))
                           == 0 ? ST_TRUE : ST_FALSE);

    case ODBC_BIND_TIME:
        return odbc_answer(ST_odbc_bind_time(odbc_handle_arg(a), odbc_int_arg(b),
                                             odbc_int_arg(odbc_element(c, 0)),
                                             odbc_int_arg(odbc_element(c, 1)),
                                             odbc_int_arg(odbc_element(c, 2)),
                                             0) == 0 ? ST_TRUE : ST_FALSE);

    case ODBC_BIND_TIMESTAMP:
        return odbc_answer(ST_odbc_bind_timestamp(
                               odbc_handle_arg(a), odbc_int_arg(b),
                               odbc_int_arg(odbc_element(c, 0)),
                               odbc_int_arg(odbc_element(c, 1)),
                               odbc_int_arg(odbc_element(c, 2)),
                               odbc_int_arg(odbc_element(c, 3)),
                               odbc_int_arg(odbc_element(c, 4)),
                               odbc_int_arg(odbc_element(c, 5)),
                               (uint32_t) odbc_int_arg(odbc_element(c, 6)))
                           == 0 ? ST_TRUE : ST_FALSE);

    case ODBC_EXECUTE:
        return odbc_answer(ST_odbc_execute(odbc_handle_arg(a)) == 0
                           ? ST_TRUE : ST_FALSE);

    case ODBC_EXECUTE_DIRECT: {
        char   *sql;
        int     ok;
        int64_t rows = 0;
        int     result;

        sql = odbc_string(b, &ok);
        if (!ok || !sql) {
            free(sql);
            return odbc_refused_string();
        }
        result = ST_odbc_execute_direct(odbc_handle_arg(a), sql, &rows);
        free(sql);
        return odbc_answer(result == 0 ? odbc_integer(rows) : ST_NIL);
    }

    case ODBC_FETCH: {
        int     got = ST_odbc_fetch(odbc_handle_arg(a));

        /*
         *  Three answers, not two.  A row, the end of the result set, and a
         *  failure are three different pieces of news, and a caller shown
         *  false for the last two treats a broken connection as an empty
         *  table -- which is a report that runs, and is wrong.
         */
        return odbc_answer(got < 0 ? ST_NIL : got ? ST_TRUE : ST_FALSE);
    }

    case ODBC_ROW_COUNT: {
        int64_t rows = 0;

        if (ST_odbc_row_count(odbc_handle_arg(a), &rows) != 0)
            return odbc_answer(ST_NIL);
        return odbc_answer(odbc_integer(rows));
    }

    case ODBC_COLUMN_COUNT: {
        int     count = ST_odbc_column_count(odbc_handle_arg(a));

        return odbc_answer(count < 0 ? ST_NIL : OM_int_oop((st_int) count));
    }

    case ODBC_DESCRIBE_COLUMN: {
        char        name[256];      /*  SQL Server's limit is 128 (Bugs6 FILES-10)  */
        int         sql_type = 0;
        int64_t     size = 0;
        int         digits = 0;
        int         nullable = 0;
        st_oop      array;
        st_oop      name_string;

        if (ST_odbc_describe_column(odbc_handle_arg(a), odbc_int_arg(b),
                                    name, sizeof name, &sql_type, &size,
                                    &digits, &nullable) != 0)
            return odbc_answer(ST_NIL);
        /*  The Array first, and on the stack, before the String it holds:
         *  the second allocation can collect, and only a root keeps the
         *  first one alive through it.  See command 3 of the directory
         *  primitive.  */
        array = OM_instantiate_pointers(ST_CLASS_ARRAY, 5);
        if (!OM_is_present(array))
            return 0;
        ST_push(array);
        name_string = string_from_c(name, strlen(name));
        ST_pop_n(1);
        if (!OM_is_present(name_string))
            return 0;
        OM_store_pointer(0, array, name_string);
        OM_store_pointer(1, array, OM_int_oop((st_int) sql_type));
        OM_store_pointer(2, array, odbc_integer(size));
        OM_store_pointer(3, array, OM_int_oop((st_int) digits));
        OM_store_pointer(4, array, OM_int_oop((st_int) nullable));
        return odbc_answer(array);
    }

    case ODBC_GET_VALUE: {
        st_odbc_value   value;

        if (ST_odbc_get(odbc_handle_arg(a), odbc_int_arg(b), &value) != 0)
            return 0;                   /*  the fallback code raises  */
        return odbc_answer(odbc_value_object(&value));
    }

    case ODBC_TABLES:
    case ODBC_COLUMNS:
    case ODBC_PRIMARY_KEYS:
    case ODBC_IMPORTED_KEYS: {
        char           *schema;
        char           *first;
        char           *second = NULL;
        int             ok;
        st_odbc_handle  handle;
        st_odbc_handle  connection = odbc_handle_arg(a);

        schema = odbc_string(b, &ok);
        if (!ok)
            return odbc_refused_string();
        first = odbc_string(odbc_element(c, 0), &ok);
        if (!ok) {
            free(schema);
            return odbc_refused_string();
        }
        if (command == ODBC_TABLES || command == ODBC_COLUMNS) {
            second = odbc_string(odbc_element(c, 1), &ok);
            if (!ok) {
                free(schema);
                free(first);
                return odbc_refused_string();
            }
        }
        handle = command == ODBC_TABLES
                     ? ST_odbc_tables(connection, schema, first, second)
               : command == ODBC_COLUMNS
                     ? ST_odbc_columns(connection, schema, first, second)
               : command == ODBC_PRIMARY_KEYS
                     ? ST_odbc_primary_keys(connection, schema, first)
                     : ST_odbc_imported_keys(connection, schema, first);
        free(schema);
        free(first);
        free(second);
        return odbc_answer(handle < 0 ? ST_NIL : odbc_integer(handle));
    }

    default:
        break;
    }
    return 0;
}

/*  ----------  Dispatch  ----------  */

/*  See ST_set_suspend_hook in prim.h.  */
static int  (*suspend_hook)(st_oop process);

void
ST_set_suspend_hook(int (*hook)(st_oop process))
{
    suspend_hook = hook;
}

int
ST_primitive_dispatch(unsigned index)
{
    if (index >= 1 && index <= 17)
        return arithmetic_primitive(index);

    switch (index) {
    case 18:  return primitive_make_point();
    case 60:  return primitive_at();
    case 61:  return primitive_at_put();
    case 62:  return primitive_size();
    case 63:  return primitive_string_at();
    case 64:  return primitive_string_at_put();
    case 70:  return primitive_new();
    case 71:  return primitive_new_with_arg();
    case 72:  return primitive_become();
    case 249: return primitive_elements_forward_identity();
    case 73:  return primitive_inst_var_at();
    case 74:  return primitive_inst_var_at_put();
    case 75:  return primitive_object_hash();
    case 77:  return primitive_some_instance();
    case 78:  return primitive_next_instance();
    case 80:  return primitive_block_copy();
    case 81:  return primitive_value(st_vm.argument_count);
    case 40: case 41: case 42: case 43: case 44: case 45: case 46:
    case 47: case 48: case 49: case 50: case 51: case 52: case 53:
    case 54:
        return float_primitive(index);
    case 68:  return primitive_object_at();
    case 69:  return primitive_object_at_put();
    case 79:  return primitive_new_method();
    case 83:  return primitive_perform();
    case 84:  return primitive_perform_with_arguments();
    case 85:  return SCHED_primitive_signal();
    case 167: return SCHED_primitive_yield();
    case 86:  return SCHED_primitive_wait();
    case 87:  return SCHED_primitive_resume();
    case 88:
        /*
         *  A driver with nobody to show a notifier to ends the run here
         *  rather than park a process nothing will resume (Bugs07 COMP-8).
         */
        if (suspend_hook && suspend_hook(ST_stack_top())) {
            ST_pop_n(1);
            ST_push(ST_NIL);
            return 1;
        }
        return SCHED_primitive_suspend();
    case 89:  return 1;         /*  flushCache: we keep no method cache yet  */
    case 90:  return primitive_mouse_point();
    case 91:  return primitive_cursor_loc_put();
    /*
     *  92 and 94 succeed and do nothing -- the host owns the pointer and
     *  samples it -- but each is a ONE-argument method, so doing nothing
     *  still means popping the argument and answering the receiver, as a
     *  1983 method with no explicit return does.  They returned 1 with the
     *  stack untouched, so the answer was the ARGUMENT and the receiver
     *  stayed behind as an extra slot in the sender's frame:
     *  `Array with: 1 with: (Cursor cursorLink: false) with: 3' sent
     *  with:with:with: to 1 (Bugs07 INTERP-6).
     */
    case 92:  ST_pop_n(1); return 1;    /*  cursorLink:                  */
    case 93:  return primitive_input_semaphore();
    case 94:  ST_pop_n(1); return 1;    /*  primSampleInterval:          */
    case 95:  return primitive_input_word();
    case 96:  return primitive_copy_bits();
    case 98:  return primitive_time_words_into();
    case 99:  return primitive_tick_words_into();
    case 101: return primitive_be_cursor();
    case 102: return primitive_be_display();
    case 105: return primitive_replace_from_to_with_starting_at();
    case 113:
        /*
         *  quit.  Stop, and let the driver leave.
         *
         *  Without it, SystemDictionary>>quitPrimitive fell through to
         *  "self primitiveFailed", so choosing "Quit, without saving" from
         *  the system menu raised an error and printed a backtrace instead
         *  of quitting -- the one menu item whose whole job is to leave.
         *
         *  The receiver stays on the stack; nothing will read it.
         */
        ST_quit_requested = 1;
        st_vm.running = 0;
        return 1;
    case 112:                   /*  coreLeft  */
        return answer_positive(OM_core_left(), 1);
    case 115:                   /*  oopsLeft  */
        return answer_positive(OM_oops_left(), 1);
    case 116:
        /*
         *  signal:atOopsLeft:wordsLeft: arms a low-space warning.  We have
         *  no such warning yet, so accept the request and answer the
         *  receiver rather than fail into the image's error path.
         */
        ST_pop_n(3);
        return 1;
    /*
     *  246 and 247: jumping to a context, which the exception library
     *  cannot say in Smalltalk.  This system's own numbers (240-255 is not
     *  a reserved block -- it holds a clock and Float printString too,
     *  Bugs07 X-16) because Squeak builds Context>>return: out of process
     *  machinery this VM does not have and ported source never names a
     *  number for it.
     */
    case 195: return primitive_find_next_unwind_up_to();
    case 197: return primitive_find_next_handler();
    case 246: return primitive_context_return();
    case 248: return primitive_report_on_standard_error();
    case 239: return primitive_note_unhandled_error();
    case 241: return primitive_active_process();
    case 243: return primitive_active_worker_index();
    case 244: return primitive_worker_count();
    case 245: return primitive_compare_and_swap_slot();
    case 251: return primitive_context_restart();
    case 252: return primitive_remove_ready_process();
    case 253: return primitive_first_ready_process_at();
    case 231: return SCHED_primitive_detach();
    /*
     *  236: the mourn queue, in src/om/finalize.c with the queue it
     *  drains -- the same arrangement as 231 and 232, which are in
     *  the scheduler with the lists they touch.
     */
    case 236: return OM_primitive_next_mourned();
    case 232: return SCHED_primitive_terminate_active();
    case 235: return SCHED_primitive_release();
    case 237: return SCHED_primitive_set_priority(st_vm.argument_count);
    case 250: return primitive_full_collect();
    case 247: return primitive_context_resume();

    /*
     *  82: BlockContext>>valueWithArguments:, a Blue Book number that was
     *  declared by the 1983 library and never implemented here.
     */
    case 82: return primitive_value_with_arguments(0);

    /*
     *  201-206 and 221-222: BlockClosure.  Squeak's numbers, kept because
     *  ported Pharo source declares them.  Every one fails harmlessly in a
     *  build with no BlockClosure, because ST_is_block_closure answers no.
     */
    case 201: return primitive_closure_value(0);
    case 202: return primitive_closure_value(1);
    case 203: return primitive_closure_value(2);
    case 204: return primitive_closure_value(3);
    case 205: return primitive_closure_value(4);
    case 206: return primitive_value_with_arguments(1);
    case 207: {
        /*
         *  BlockClosure>>asContext.  The one thing forking needs that
         *  cannot be said in Smalltalk: a context for this closure, with a
         *  nil sender, that Process>>forContext: can resume.
         */
        st_oop  ctx = ST_closure_as_context(ST_stack_top());

        if (!OM_is_object(ctx))
            return 0;
        ST_pop_n(1);
        ST_push(ctx);
        return 1;
    }
    case 221: return primitive_closure_value(0);
    case 222: return primitive_closure_value(1);
    case ST_PRIMITIVE_STRING_HASH: return primitive_string_hash();
    /*  220 is a number Squeak leaves unassigned, beside 219, already ours.  */
    case 220: return primitive_index_of_substring();

    /*
     *  What Pharo's Kernel names.  See doc/PHARO-INTAKE.md for the ones
     *  deliberately absent and why.
     */
    case  55: return primitive_float_sqrt();
    case  56: return primitive_float_sin();
    case  57: return primitive_float_arc_tan();
    case  58: return primitive_float_ln();
    case  59: return primitive_float_exp();
    case 224: return primitive_float_cos();
    case 225: return primitive_float_tan();
    case 226: return primitive_float_arc_sin();
    case 227: return primitive_float_arc_cos();
    case 233: return primitive_float_log10();
    case 238: return primitive_magnitude_of_digits();
    case 211: return primitive_raised_to_modulo();
    case 229: return primitive_float_raised_to();
    case 228: return primitive_compile_method();
    case 234: return ST_prim_migrate_instances();
    /*  Told apart by arity; see primitive_last_error.  */
    case 132: return st_vm.argument_count == 0
                     ? primitive_last_error()
                     : st_vm.argument_count == 1
                     ? primitive_inst_vars_include()
                     : 0;
    case 97:  return primitive_snapshot();
    case 128: return primitive_be_snapshot_file();
    case 130: return primitive_file_command();
    case 131: return primitive_directory_command();
    case 129: return primitive_odbc_command();
    case 208: return primitive_net_command();
    case 209: return primitive_crypto_command();
    case 133: return primitive_error_string();
    case 254: return primitive_native_line_end();
    case 100: return primitive_signal_at_milliseconds();
    case 135: return primitive_millisecond_clock();
    case 255: return primitive_float_print_string();
    case 136: return primitive_signal_at_time();
    case 148: return primitive_shallow_copy();
    case 159: return primitive_hash_multiply();
    case 163: return primitive_answer_false_of_receiver();  /*  isReadOnly  */
    case 164: return primitive_set_flag_false_only();
    case 168: return primitive_copy_from();
    case 169: return primitive_not_equivalent();
    case 170: return primitive_character_value();
    case 171: return primitive_character_as_integer();
    /*  173 and 174 are 73 and 74 by another number in Squeak.  */
    case 173: return primitive_inst_var_at();
    case 174: return primitive_inst_var_at_put();
    case 183: return primitive_answer_false_of_receiver();  /*  isPinned  */
    case 184: return primitive_set_flag_false_only();
    case 188: return primitive_execute_method();
    case 230: return primitive_relinquish_processor();
    case 242: return primitive_wheel_delta();
    case 215: return primitive_location_taken();
    case 216: return primitive_cursor_loc_move_by();
    case 217: return primitive_cursor_loc_grid();
    case 210: return primitive_clipboard();
    case 219: return primitive_local_utc_offset();
    case 240: return primitive_utc_microsecond_clock();

    case 110: return primitive_equivalent();
    case 111: return primitive_class();
    default:  return 0;
    }
}

/*
 *  ----------  How many arguments each primitive takes  ----------
 *
 *  A primitive that succeeds pops the receiver and its arguments and pushes
 *  one answer (prim.h), and every handler above pops a FIXED count: the
 *  count of the method it was written for.  Nothing compared that count
 *  with the method actually running it, so a primitive named by a method
 *  of another arity reached past the arguments it was given --
 *  `SmallInteger>>zork <primitive: 1>' sent as `t := 5. ^3 zork' added the
 *  caller's temporary t to 3, answered 8 and wrote it over t -- or left an
 *  argument behind in the sender's frame, where it shifted every argument
 *  pushed after it (Bugs07 INTERP-6).  stack_depth_ok catches only a read
 *  below the floor of the sender's frame, and above that floor lie the
 *  sender's own temporaries -- a wrong answer, not a refused one.
 *
 *  That is not only a porting slip.  Ported Pharo source names numbers
 *  this VM gives other meanings -- Pharo's 242 is the two-argument
 *  signal:atUTCMicroseconds: and here is wheelDelta; its 100 is
 *  perform:withArguments:inSuperclass: and here is signal:atMilliseconds:;
 *  its mirror primitives (Context>>objectClass:, object:instVarAt: and
 *  kin) send 111, 73 and others with the object as one argument more --
 *  and the 1983 sources declare the Alto's own 128 and 135 on AltoFile
 *  methods of five and two arguments, which here are beSnapshotFile and
 *  the millisecond clock.
 *
 *  So run_method_found asks ST_primitive_fits before it dispatches, and
 *  the primitive FAILS when the method's argument count is not the one
 *  listed here: the method's Smalltalk body runs, exactly as for any other
 *  refusal -- a clean fallback where there was a stack shift.  The table
 *  holds the count plus one, so that a number left out reads 0 and is not
 *  checked.  Every number the switch above dispatches is listed, and
 *  test_primitives checks that every number the status table below claims
 *  is, and that every number listed here has a row there (Bugs07 X-13); a
 *  number listed twice is an -Woverride-init warning (-Wextra).
 *  PRIMITIVE_ARGS_VARY marks the six that read the count themselves: 81
 *  (BlockContext value, value:, ...), 83 (perform:, perform:with:, ...),
 *  132 (lastError or instVarsInclude:, told apart by it), 228 (a
 *  compile in the closures dialect, or with a sixth argument in the one
 *  it names), and 211 and 238 (a modular power and a numeral's digits,
 *  each with a third argument to go on from a step before).
 *
 *  The special-selector bytecodes do not come this way: they run 1-18,
 *  110 and 111 on a stack the bytecode itself laid out, which has the
 *  count those take by construction.
 */
#define TAKES(n)            ((unsigned char) ((n) + 1))
#define PRIMITIVE_ARGS_VARY ((unsigned char) 0xFF)

static const unsigned char primitive_takes[256] = {
    /*  None: the receiver alone.  */
    [ 40] = TAKES(0), [ 51] = TAKES(0), [ 52] = TAKES(0), [ 53] = TAKES(0),
    [ 55] = TAKES(0), [ 56] = TAKES(0), [ 57] = TAKES(0), [ 58] = TAKES(0),
    [ 59] = TAKES(0), [ 62] = TAKES(0), [ 70] = TAKES(0), [ 75] = TAKES(0),
    [ 77] = TAKES(0), [ 78] = TAKES(0), [ 85] = TAKES(0), [ 86] = TAKES(0),
    [ 87] = TAKES(0), [ 88] = TAKES(0), [ 89] = TAKES(0), [ 90] = TAKES(0),
    [ 95] = TAKES(0), [ 96] = TAKES(0), [ 97] = TAKES(0), [101] = TAKES(0),
    [102] = TAKES(0), [111] = TAKES(0), [112] = TAKES(0), [113] = TAKES(0),
    [115] = TAKES(0), [128] = TAKES(0), [135] = TAKES(0), [148] = TAKES(0),
    [159] = TAKES(0), [163] = TAKES(0), [167] = TAKES(0), [171] = TAKES(0),
    [183] = TAKES(0), [197] = TAKES(0), [201] = TAKES(0), [207] = TAKES(0),
    [215] = TAKES(0), [219] = TAKES(0), [221] = TAKES(0), [224] = TAKES(0),
    [225] = TAKES(0), [226] = TAKES(0), [227] = TAKES(0), [232] = TAKES(0),
    [233] = TAKES(0), [239] = TAKES(0), [240] = TAKES(0), [241] = TAKES(0),
    [242] = TAKES(0), [243] = TAKES(0), [244] = TAKES(0), [250] = TAKES(0),
    [251] = TAKES(0), [254] = TAKES(0), [255] = TAKES(0),
    [ST_PRIMITIVE_STRING_HASH] = TAKES(0),

    /*  One.  */
    [  1] = TAKES(1), [  2] = TAKES(1), [  3] = TAKES(1), [  4] = TAKES(1),
    [  5] = TAKES(1), [  6] = TAKES(1), [  7] = TAKES(1), [  8] = TAKES(1),
    [  9] = TAKES(1), [ 10] = TAKES(1), [ 11] = TAKES(1), [ 12] = TAKES(1),
    [ 13] = TAKES(1), [ 14] = TAKES(1), [ 15] = TAKES(1), [ 16] = TAKES(1),
    [ 17] = TAKES(1), [ 18] = TAKES(1), [ 41] = TAKES(1), [ 42] = TAKES(1),
    [ 43] = TAKES(1), [ 44] = TAKES(1), [ 45] = TAKES(1), [ 46] = TAKES(1),
    [ 47] = TAKES(1), [ 48] = TAKES(1), [ 49] = TAKES(1), [ 50] = TAKES(1),
    [ 54] = TAKES(1), [ 60] = TAKES(1), [ 63] = TAKES(1), [ 68] = TAKES(1),
    [ 71] = TAKES(1), [ 72] = TAKES(1), [ 73] = TAKES(1), [ 80] = TAKES(1),
    [ 82] = TAKES(1), [ 91] = TAKES(1), [ 92] = TAKES(1), [ 93] = TAKES(1),
    [ 94] = TAKES(1), [ 98] = TAKES(1), [ 99] = TAKES(1), [110] = TAKES(1),
    [133] = TAKES(1), [164] = TAKES(1), [168] = TAKES(1), [169] = TAKES(1),
    [170] = TAKES(1), [173] = TAKES(1), [184] = TAKES(1), [195] = TAKES(1),
    [202] = TAKES(1), [206] = TAKES(1), [216] = TAKES(1), [222] = TAKES(1),
    [229] = TAKES(1),
    [230] = TAKES(1), [231] = TAKES(1), [235] = TAKES(1), [236] = TAKES(1),
    [246] = TAKES(1), [247] = TAKES(1), [248] = TAKES(1),
    [249] = TAKES(1), [252] = TAKES(1), [253] = TAKES(1),

    /*  Two.  */
    [ 61] = TAKES(2), [ 64] = TAKES(2), [ 69] = TAKES(2), [ 74] = TAKES(2),
    [ 79] = TAKES(2), [ 84] = TAKES(2), [100] = TAKES(2), [136] = TAKES(2),
    [174] = TAKES(2), [188] = TAKES(2), [203] = TAKES(2), [210] = TAKES(2),
    [217] = TAKES(2), [220] = TAKES(2),

    /*  Three, four and five.  */
    [116] = TAKES(3), [130] = TAKES(3), [131] = TAKES(3), [204] = TAKES(3),
    [245] = TAKES(3),
    [105] = TAKES(4), [129] = TAKES(4), [205] = TAKES(4), [208] = TAKES(4),
    [209] = TAKES(4), [234] = TAKES(4),

    /*  Told apart at run time.  */
    [ 81] = PRIMITIVE_ARGS_VARY, [ 83] = PRIMITIVE_ARGS_VARY,
    [132] = PRIMITIVE_ARGS_VARY, [228] = PRIMITIVE_ARGS_VARY,
    [211] = PRIMITIVE_ARGS_VARY, [238] = PRIMITIVE_ARGS_VARY,
    [237] = PRIMITIVE_ARGS_VARY
};

int
ST_primitive_fits(unsigned index, unsigned argument_count)
{
    unsigned char   takes;

    if (index >= sizeof primitive_takes)
        return 1;
    takes = primitive_takes[index];
    return takes == 0 || takes == PRIMITIVE_ARGS_VARY
        || argument_count + 1 == takes;
}

int
ST_primitive_arity(unsigned index)
{
    unsigned char   takes;

    if (index >= sizeof primitive_takes)
        return ST_PRIM_ARITY_UNKNOWN;
    takes = primitive_takes[index];
    if (takes == 0)
        return ST_PRIM_ARITY_UNKNOWN;
    if (takes == PRIMITIVE_ARGS_VARY)
        return ST_PRIM_ARITY_VARIES;
    return takes - 1;
}

/*
 *  ----------  The table, beside the switch  ----------
 *
 *  This says the same thing the dispatch switch above says, in a form a
 *  report can read.  It is maintained by hand and it sits here, immediately
 *  after the switch, because the only thing keeping the two in step is that
 *  they are impossible to read apart -- a table in another file would drift
 *  within a month.
 *
 *  test_primitives walks 1..255 and checks that every number the table
 *  claims is one the compiler will accept and that the four deliberate
 *  cases are still the four deliberate cases, which catches the edits that
 *  matter without pretending to catch every one.
 */
typedef struct {
    unsigned            number;
    st_primitive_status status;
    const char         *name;
} primitive_entry;

static const primitive_entry primitive_table[] = {
    {   1, ST_PRIM_PRESENT,  "SmallInteger +"                   },
    {   2, ST_PRIM_PRESENT,  "SmallInteger -"                   },
    {   3, ST_PRIM_PRESENT,  "SmallInteger <"                   },
    {   4, ST_PRIM_PRESENT,  "SmallInteger >"                   },
    {   5, ST_PRIM_PRESENT,  "SmallInteger <="                  },
    {   6, ST_PRIM_PRESENT,  "SmallInteger >="                  },
    {   7, ST_PRIM_PRESENT,  "SmallInteger ="                   },
    {   8, ST_PRIM_PRESENT,  "SmallInteger ~="                  },
    {   9, ST_PRIM_PRESENT,  "SmallInteger *"                   },
    {  10, ST_PRIM_PRESENT,  "SmallInteger /"                   },
    {  11, ST_PRIM_PRESENT,  "SmallInteger \\\\"                  },
    {  12, ST_PRIM_PRESENT,  "SmallInteger //"                  },
    {  13, ST_PRIM_PRESENT,  "SmallInteger quo:"                },
    {  14, ST_PRIM_PRESENT,  "SmallInteger bitAnd:"             },
    {  15, ST_PRIM_PRESENT,  "SmallInteger bitOr:"              },
    {  16, ST_PRIM_PRESENT,  "SmallInteger bitXor:"             },
    {  17, ST_PRIM_PRESENT,  "SmallInteger bitShift:"           },
    {  18, ST_PRIM_PRESENT,  "Number @"                         },
    {  40, ST_PRIM_PRESENT,  "SmallInteger asFloat"             },
    {  41, ST_PRIM_PRESENT,  "Float +"                          },
    {  42, ST_PRIM_PRESENT,  "Float -"                          },
    {  43, ST_PRIM_PRESENT,  "Float <"                          },
    {  44, ST_PRIM_PRESENT,  "Float >"                          },
    {  45, ST_PRIM_PRESENT,  "Float <="                         },
    {  46, ST_PRIM_PRESENT,  "Float >="                         },
    {  47, ST_PRIM_PRESENT,  "Float ="                          },
    {  48, ST_PRIM_PRESENT,  "Float ~="                         },
    {  49, ST_PRIM_PRESENT,  "Float *"                          },
    {  50, ST_PRIM_PRESENT,  "Float /"                          },
    {  51, ST_PRIM_PRESENT,  "Float truncated"                  },
    {  52, ST_PRIM_PRESENT,  "Float fractionPart"               },
    {  53, ST_PRIM_PRESENT,  "Float exponent"                   },
    {  54, ST_PRIM_PRESENT,  "Float timesTwoPower:"             },
    {  60, ST_PRIM_PRESENT,  "Object at:"                       },
    {  61, ST_PRIM_PRESENT,  "Object at:put:"                   },
    {  62, ST_PRIM_PRESENT,  "Object size"                      },
    {  63, ST_PRIM_PRESENT,  "String at:"                       },
    {  64, ST_PRIM_PRESENT,  "String at:put:"                   },
    {  68, ST_PRIM_PRESENT,  "CompiledMethod objectAt:"         },
    {  69, ST_PRIM_PRESENT,  "CompiledMethod objectAt:put:"     },
    {  70, ST_PRIM_PRESENT,  "Behavior new"                     },
    {  71, ST_PRIM_PRESENT,  "Behavior new:"                    },
    {  72, ST_PRIM_PRESENT,  "Object become:"                   },
    { 249, ST_PRIM_PRESENT,  "Array elementsForwardIdentityTo:" },
    {  73, ST_PRIM_PRESENT,  "Object instVarAt:"                },
    {  74, ST_PRIM_PRESENT,  "Object instVarAt:put:"            },
    {  75, ST_PRIM_PRESENT,  "Object identityHash"              },
    {  77, ST_PRIM_PRESENT,  "Behavior someInstance"            },
    {  78, ST_PRIM_PRESENT,  "Object nextInstance"              },
    {  79, ST_PRIM_PRESENT,  "Behavior newMethod:header:"       },
    {  80, ST_PRIM_PRESENT,  "ContextPart blockCopy:"           },
    {  81, ST_PRIM_PRESENT,  "BlockContext value"               },
    {  82, ST_PRIM_PRESENT,  "BlockContext valueWithArguments:" },
    {  83, ST_PRIM_PRESENT,  "Object perform:"                  },
    {  84, ST_PRIM_PRESENT,  "Object perform:withArguments:"    },
    {  85, ST_PRIM_PRESENT,  "Semaphore signal"                 },
    {  86, ST_PRIM_PRESENT,  "Semaphore wait"                   },
    {  87, ST_PRIM_PRESENT,  "Process resume"                   },
    {  88, ST_PRIM_PRESENT,  "Process suspend"                  },
    {  89, ST_PRIM_ACCEPTED, "flushCache -- there is no method cache yet" },
    {  90, ST_PRIM_PRESENT,  "InputSensor mousePoint"           },
    /*
     *  91 moves the pointer (primitive_cursor_loc_put has why every warp
     *  1983 makes is load-bearing).  It stood here as accepted and inert,
     *  "the host owns the pointer", which was true when the primitive did
     *  nothing and stayed in the table after it came to warp, so
     *  `st2026 -primitives' put InputState>>primCursorLocPut: among the
     *  primitives whose Smalltalk fallback never runs because they do
     *  nothing, the very list a port is told to treat as silent failures
     *  (Bugs10 SIDE-73).
     */
    {  91, ST_PRIM_PRESENT,  "InputState primCursorLocPut:"     },
    {  92, ST_PRIM_ACCEPTED, "cursorLink:"                      },
    {  93, ST_PRIM_PRESENT,  "InputSensor primInputSemaphore:"  },
    {  94, ST_PRIM_ACCEPTED, "sampleInterval:"                  },
    {  95, ST_PRIM_PRESENT,  "InputSensor inputWord"            },
    {  96, ST_PRIM_PRESENT,  "BitBlt copyBits"                  },
    {  98, ST_PRIM_PRESENT,  "Time primSecondsClockInto:"       },
    {  99, ST_PRIM_PRESENT,  "Time primMillisecondClockInto:"   },
    { 101, ST_PRIM_PRESENT,  "Cursor beCursor"                  },
    { 102, ST_PRIM_PRESENT,  "DisplayScreen beDisplay"          },
    { 105, ST_PRIM_PRESENT,  "String replaceFrom:to:with:startingAt:" },
    { 110, ST_PRIM_PRESENT,  "Object =="                        },
    { 111, ST_PRIM_PRESENT,  "Object class"                     },
    { 112, ST_PRIM_PRESENT,  "SystemDictionary coreLeft"        },
    { 113, ST_PRIM_PRESENT,  "SystemDictionary quitPrimitive"   },
    { 115, ST_PRIM_PRESENT,  "SystemDictionary oopsLeft"        },
    { 116, ST_PRIM_ACCEPTED, "signal:atOopsLeft:wordsLeft: -- no low-space "
                             "warning yet"                      },
    {  55, ST_PRIM_PRESENT,  "Float sqrt"                       },
    {  56, ST_PRIM_PRESENT,  "Float sin"                        },
    {  57, ST_PRIM_PRESENT,  "Float arcTan"                     },
    {  58, ST_PRIM_PRESENT,  "Float ln"                         },
    {  59, ST_PRIM_PRESENT,  "Float exp"                        },
    { 224, ST_PRIM_PRESENT,  "Float cos -- ours; no Blue Book number" },
    { 225, ST_PRIM_PRESENT,  "Float tan -- ours; no Blue Book number" },
    { 226, ST_PRIM_PRESENT,  "Float arcSin -- ours; no Blue Book number" },
    { 227, ST_PRIM_PRESENT,  "Float arcCos -- ours; no Blue Book number" },
    { 233, ST_PRIM_PRESENT,  "Float log -- log10; ours, no Blue Book number" },
    { 229, ST_PRIM_PRESENT,  "Float raisedTo: -- ours; no Blue Book number" },
    { 228, ST_PRIM_PRESENT,  "Compiler class compile -- ours"    },
    { 234, ST_PRIM_PRESENT,  "Behavior migrate instances -- ours" },
    { 238, ST_PRIM_PRESENT,  "Integer class magnitudeOfDigits:radix: -- ours" },
    { 211, ST_PRIM_PRESENT,  "Integer raisedTo:modulo: -- ours" },
    { 132, ST_PRIM_PRESENT,  "PosixFile lastError; Object instVarsInclude:" },
    { 100, ST_PRIM_PRESENT,  "signal a semaphore at a time"     },
    { 135, ST_PRIM_PRESENT,  "millisecond clock -- unmasked; see "
                             "ST_time_ms_wide"                  },
    { 219, ST_PRIM_PRESENT,  "the host's offset from UTC in seconds -- "
                             "ours; no Blue Book number"        },
    { 254, ST_PRIM_PRESENT,  "FileStream class nativeLineEnd -- ours" },
    { 129, ST_PRIM_PRESENT,  "Odbc primCommand:with:with:with: -- ours" },
    { 208, ST_PRIM_PRESENT,  "Socket primCommand:with:with:with: -- ours" },
    { 255, ST_PRIM_PRESENT,  "Float>>printString"               },
    { 136, ST_PRIM_PRESENT,  "signal a semaphore at a time"     },
    { 148, ST_PRIM_PRESENT,  "Object shallowCopy / clone"       },
    { 159, ST_PRIM_PRESENT,  "Integer hashMultiply"             },
    { 167, ST_PRIM_PRESENT,  "ProcessorScheduler yield -- Squeak's number" },
    { 163, ST_PRIM_PRESENT,  "Object isReadOnly -- always false here" },
    { 164, ST_PRIM_PRESENT,  "Object setIsReadOnly: -- false only"    },
    { 168, ST_PRIM_PRESENT,  "Object copyFrom:"                 },
    { 169, ST_PRIM_PRESENT,  "Object ~~"                        },
    { 170, ST_PRIM_PRESENT,  "Character class value:"           },
    { 171, ST_PRIM_PRESENT,  "Character asInteger"              },
    { 173, ST_PRIM_PRESENT,  "Object instVarAt: -- 73 renumbered" },
    { 174, ST_PRIM_PRESENT,  "Object instVarAt:put: -- 74 renumbered" },
    { 183, ST_PRIM_PRESENT,  "Object isPinnedInMemory -- always false here" },
    { 184, ST_PRIM_PRESENT,  "Object setPinnedInMemory: -- false only" },
    { 188, ST_PRIM_PRESENT,  "Object withArgs:executeMethod: -- Pharo's number" },
    { 195, ST_PRIM_PRESENT,  "ContextPart findNextUnwindContextUpTo:" },
    { 196, ST_PRIM_TAG,      "library lock mark -- Delay's AccessProtect "
                             "section and LibraryLocks', read by a walk up "
                             "the sender chain -- ours"         },
    { 197, ST_PRIM_PRESENT,  "ContextPart findNextHandlerContext"     },
    { 198, ST_PRIM_TAG,      "unwind mark -- ensure:/ifCurtailed:, read by "
                             "a walk up the sender chain"       },
    { 199, ST_PRIM_TAG,      "handler mark -- on:do:, read by a walk up "
                             "the sender chain"                 },
    { 201, ST_PRIM_PRESENT,  "BlockClosure value"               },
    { 202, ST_PRIM_PRESENT,  "BlockClosure value:"              },
    { 203, ST_PRIM_PRESENT,  "BlockClosure value:value:"        },
    { 204, ST_PRIM_PRESENT,  "BlockClosure value:value:value:"  },
    { 205, ST_PRIM_PRESENT,  "BlockClosure value:value:value:value:" },
    { 206, ST_PRIM_PRESENT,  "BlockClosure valueWithArguments:" },
    { 221, ST_PRIM_PRESENT,  "BlockClosure valueNoContextSwitch" },
    { 222, ST_PRIM_PRESENT,  "BlockClosure valueNoContextSwitch:" },
    { ST_PRIMITIVE_STRING_HASH, ST_PRIM_PRESENT,
                             "String hash, over every byte -- ours"   },
    { 230, ST_PRIM_PRESENT,  "ProcessorScheduler class "
                             "relinquishProcessorForMicroseconds:" },
    { 240, ST_PRIM_PRESENT,  "UTC microsecond clock"            },
    { 241, ST_PRIM_PRESENT,  "Processor activeProcess -- this worker's" },
    { 242, ST_PRIM_PRESENT,  "InputSensor wheelDelta -- this system's own" },
    { 215, ST_PRIM_PRESENT,  "InputState primLocationTaken -- ours" },
    { 216, ST_PRIM_PRESENT,  "InputSensor primCursorLocMoveBy: -- ours" },
    { 217, ST_PRIM_PRESENT,  "InputSensor primCursorLocGrid:offset: -- ours" },
    { 210, ST_PRIM_PRESENT,  "Clipboard and the window -- the system's, "
                             "this system's own"                },
    { 243, ST_PRIM_PRESENT,  "Processor activeWorkerIndex -- our own"    },
    { 244, ST_PRIM_PRESENT,  "Processor workerCount -- our own"          },
    { 245, ST_PRIM_PRESENT,  "Object compareAndSwapSlot:from:to: -- ours" },
    { 246, ST_PRIM_PRESENT,  "ContextPart return: -- this system's own"  },
    { 247, ST_PRIM_PRESENT,  "ContextPart resume: -- this system's own"  },
    { 248, ST_PRIM_PRESENT,  "Object reportOnStandardError -- this "
                             "system's own"                     },
    { 239, ST_PRIM_PRESENT,  "Error noteUnhandled -- this system's own" },
    { 251, ST_PRIM_PRESENT,  "ContextPart restartAndJump -- this system's "
                             "own"                              },
    { 252, ST_PRIM_PRESENT,  "Processor primRemoveReadyProcess: -- ours" },
    { 253, ST_PRIM_PRESENT,  "Processor primFirstReadyProcessAt: -- ours" },
    { 250, ST_PRIM_PRESENT,  "SystemDictionary garbageCollect -- this "
                             "system's own"                     },
    { 236, ST_PRIM_PRESENT,  "Finalizer class primNextMournedObject"
                             "Signalling: -- this system's own" },
    /*
     *  Dispatched above and missing here, so -primitives listed them as
     *  `not implemented here -- this is the work' while the VM answered
     *  every one (Bugs07 X-13).  test_primitives now walks the other way
     *  too: every number with a count in primitive_takes has a row.  The
     *  names stay inside the report's 44 columns; 97 is the 64-bit
     *  memory's alone -- the Blue Book one has no image writer and fails
     *  it, as primitive_snapshot says.
     */
    {  97, ST_PRIM_PRESENT,  "SystemDictionary snapshotPrimitive" },
    { 128, ST_PRIM_PRESENT,  "PosixFile beSnapshotFile"         },
    { 130, ST_PRIM_PRESENT,  "PosixFile doPrimCommand:name:page: -- ours" },
    { 131, ST_PRIM_PRESENT,  "PosixFileDirectory doPrimitive:arg1:arg2:" },
    { 133, ST_PRIM_PRESENT,  "PosixFile errorString:"           },
    { 207, ST_PRIM_PRESENT,  "BlockClosure asContext -- ours"   },
    { 209, ST_PRIM_PRESENT,  "Crypto class primCommand:with:with:with:" },
    { 220, ST_PRIM_PRESENT,  "String indexOfSubstring:startingAt: -- ours" },
    { 231, ST_PRIM_PRESENT,  "Process primDetach: -- ours"      },
    { 232, ST_PRIM_PRESENT,  "Process primTerminateActive -- ours" },
    { 235, ST_PRIM_PRESENT,  "Process primRelease: -- ours"     },
    { 237, ST_PRIM_PRESENT,  "Process primPriority:(floor:) -- ours" }
};

st_primitive_status
ST_primitive_status_of(unsigned index, const char **name)
{
    size_t  i;

    for (i = 0; i < sizeof primitive_table / sizeof primitive_table[0]; ++i) {
        if (primitive_table[i].number == index) {
            if (name)
                *name = primitive_table[i].name;
            return primitive_table[i].status;
        }
    }
    if (name)
        *name = NULL;
    return ST_PRIM_ABSENT;
}

/*
 *  The special-selector bytecodes.  The arithmetic group runs only when the
 *  receiver is a SmallInteger; everything else falls through to a real send,
 *  which is why "aMetaclass new" appears in the reference traces as a send
 *  followed by Primitive #70 from Behavior>>new's own header rather than as
 *  a silent special-selector primitive.
 */
int
ST_special_selector_primitive(uint8_t code)
{
    static const unsigned arithmetic_map[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 18, 17, 12, 14, 15
    };

    if (code >= 176 && code <= 191) {
        if (!OM_is_int(ST_stack_value(1)))
            return 0;
        /*
         *  Through the full dispatcher, not arithmetic_primitive: the @
         *  bytecode maps to primitive 18, which builds a Point and is not
         *  part of the 1..17 arithmetic group.
         */
        return ST_primitive_dispatch(arithmetic_map[code - 176]);
    }
    switch (code) {
    case 198: return primitive_equivalent();
    case 199: return primitive_class();
    case 200: return primitive_block_copy();
    case 201: return primitive_value(0);
    case 202: return primitive_value(1);
    default:  return 0;
    }
}
