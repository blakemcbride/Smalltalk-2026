/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The Phase 1 gate.
 *
 *  Loads the 1983 Xerox virtual image and checks the object memory against
 *  the reference dumps Xerox shipped on the same tape:
 *
 *      ref-count-distribution   a histogram of every object's reference count
 *      class.oops               every class and metaclass, with its pointer
 *
 *  Matching these exactly is a far sharper test than any hand-written one:
 *  a single bit-numbering slip, a byte-order mistake, or an off-by-one in
 *  the object-table addressing shows up immediately as thousands of
 *  mismatches.
 *
 *  The oracle files carry no license grant and are gitignored; when they are
 *  absent these tests skip rather than fail, so the suite still runs on a
 *  clean checkout.
 */

#include "st_test.h"

/*
 *  These check the Blue Book object memory against the 1983 image, so they
 *  only apply to that build.  Under OM=mt they compile to a stub.
 */
#ifdef ST_OM_BB

#include "om.h"
#include "census.h"
#include "st_port.h"
#include "st_sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ORACLE_DIR      "oracle"
#define IMAGE_PATH      ORACLE_DIR "/VirtualImage"
#define REFCOUNT_PATH   ORACLE_DIR "/ref-count-distribution"
#define CLASSOOPS_PATH  ORACLE_DIR "/class.oops"
#define METHODOOPS_PATH ORACLE_DIR "/method.oops"

static int  oracle_present;

static int
file_exists(const char *path)
{
    FILE   *f = fopen(path, "rb");

    if (!f)
        return 0;
    fclose(f);
    return 1;
}

/*  ----------  SmallInteger encoding  ----------  */

/*
 *  These need no image, and they are where an unsigned shift would quietly
 *  turn -1 into 32767.
 */
static void
test_small_integers(void)
{
    CHECK(OM_is_int(OM_int_oop(0)));
    CHECK(!OM_is_int(2));

    CHECK_EQ_INT(OM_int_value(OM_int_oop(0)), 0);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(1)), 1);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(-1)), -1);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(16383)), 16383);
    CHECK_EQ_INT(OM_int_value(OM_int_oop(-16384)), -16384);

    /*  -1 must encode as all ones, per the Blue Book's 15-bit two's
     *  complement in the high bits.  */
    CHECK_EQ_INT(OM_int_oop(-1), 0xFFFF);
    CHECK_EQ_INT(OM_int_oop(0), 1);
    CHECK_EQ_INT(OM_int_oop(1), 3);

    CHECK(OM_int_fits(16383));
    CHECK(!OM_int_fits(16384));
    CHECK(OM_int_fits(-16384));
    CHECK(!OM_int_fits(-16385));

    CHECK_EQ_INT(OM_fetch_class(OM_int_oop(42)), ST_CLASS_SMALL_INTEGER);
}

/*  ----------  Image loading  ----------  */

static void
test_image_loads(void)
{
    char    err[256];

    CHECK_EQ_INT(OM_init(), 0);
    CHECK_EQ_INT(OM_image_load(IMAGE_PATH, err, sizeof err), 0);
    if (err[0])
        printf("  loader said: %s\n", err);

    /*  The header values we decoded by hand from the file.  */
    CHECK_EQ_INT(st_om_image_object_words, 258880);
    CHECK_EQ_INT(st_om_image_ot_words, 38736);

    /*  Guaranteed pointers must be live and must be what they claim.  */
    CHECK(OM_is_object(ST_NIL));
    CHECK(OM_is_object(ST_TRUE));
    CHECK(OM_is_object(ST_FALSE));
    CHECK(OM_is_object(ST_SMALLTALK));
    CHECK(OM_fetch_class(ST_TRUE) != OM_fetch_class(ST_FALSE));
}

/*
 *  ----------  Images the loader must refuse  ----------
 *
 *  Bugs08 BB-5.  The loader refused only a table too long for the memory
 *  and checked only nil, true, false and nil's class.  An object table of
 *  odd length was taken and its unused tail freed from the wrong word,
 *  which made thirteen thousand live objects at location 0 and in time a
 *  free list that was a cycle; an entry past the object space, or whose
 *  size word was 0, or whose chunk lay on another's, was taken as it
 *  stood.  Each is made here from the 1983 image by changing a word or
 *  two, and each must be refused with a reason.  First of all, because
 *  each leaves the memory as the refused load did, and test_image_loads
 *  starts it again.
 */
enum { BAD_ODD_TABLE, BAD_PAST_SPACE, BAD_EMPTY_SIZE, BAD_OVERLAP };

static unsigned char *
read_whole(const char *path, long *size)
{
    FILE           *f = fopen(path, "rb");
    unsigned char  *b = NULL;

    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (*size = ftell(f)) > 0
     && fseek(f, 0, SEEK_SET) == 0 && (b = malloc((size_t) *size + 2)) != NULL
     && fread(b, 1, (size_t) *size, f) != (size_t) *size) {
        free(b);
        b = NULL;
    }
    fclose(f);
    return b;
}

static unsigned
be16(const unsigned char *p)
{
    return (unsigned) ((p[0] << 8) | p[1]);
}

static void
put_be16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char) (v >> 8);
    p[1] = (unsigned char) v;
}

/*  Load the 1983 image with one fault made in it; 0 if it loaded.  */
static int
load_damaged(int kind, char *err, size_t errlen)
{
    long            size = 0;
    unsigned char  *b = read_whole(IMAGE_PATH, &size);
    unsigned long   ot_words;
    unsigned char  *ot;
    unsigned long   a = 0;
    unsigned long   z = 0;
    unsigned long   e;
    char            path[64];
    int             fd;
    FILE           *f;
    int             rc;

    snprintf(err, errlen, "could not make the image");
    if (!b)
        return 0;
    ot_words = ((unsigned long) b[4] << 24) | ((unsigned long) b[5] << 16)
             | ((unsigned long) b[6] << 8) | b[7];
    ot = b + size - (long) ot_words * 2;
    /*  Two live entries in one segment, the second after the first.  */
    for (e = 1000; e + 1 < ot_words; e += 2) {
        if ((be16(ot + e * 2) >> 5) & 1)
            continue;
        if (!a)
            a = e;
        else if ((be16(ot + e * 2) & 15) == (be16(ot + a * 2) & 15)
              && be16(ot + (e + 1) * 2) > be16(ot + (a + 1) * 2)) {
            z = e;
            break;
        }
    }
    switch (kind) {
    case BAD_ODD_TABLE:             /*  one more table word, as zero  */
        put_be16(b + 4, (unsigned) ((ot_words + 1) >> 16));
        put_be16(b + 6, (unsigned) ((ot_words + 1) & 0xFFFF));
        b[size] = b[size + 1] = 0;
        size += 2;
        break;
    case BAD_PAST_SPACE:            /*  segment 15, far past the space  */
        put_be16(ot + a * 2, (be16(ot + a * 2) & ~15u) | 15u);
        break;
    case BAD_EMPTY_SIZE:            /*  a size word of 0  */
        put_be16(b + 512 + (((be16(ot + a * 2) & 15ul) << 16)
                            + be16(ot + (a + 1) * 2)) * 2, 0);
        break;
    case BAD_OVERLAP:               /*  the second on top of the first  */
        put_be16(ot + (z + 1) * 2, be16(ot + (a + 1) * 2));
        break;
    }
    /*  With the pid, for the sweep of dead runs (Bugs11 TESTS-2).  */
    snprintf(path, sizeof path, "/tmp/st2026-%ld-bb5-XXXXXX", st_test_pid());
    fd = mkstemp(path);
    f = fd >= 0 ? fdopen(fd, "wb") : NULL;
    if (!f || fwrite(b, 1, (size_t) size, f) != (size_t) size) {
        if (f)
            fclose(f);
        free(b);
        remove(path);
        return 0;
    }
    fclose(f);
    free(b);
    rc = OM_init() == 0 ? OM_image_load(path, err, errlen) : -1;
    remove(path);
    return rc == 0;
}

static void
test_damaged_images_refused(void)
{
    char    err[256];

    CHECK(!load_damaged(BAD_ODD_TABLE, err, sizeof err));
    CHECK(strstr(err, "not a whole number of two-word entries") != NULL);
    CHECK(!load_damaged(BAD_PAST_SPACE, err, sizeof err));
    CHECK(strstr(err, "past the 258880 words of object space") != NULL);
    CHECK(!load_damaged(BAD_EMPTY_SIZE, err, sizeof err));
    CHECK(strstr(err, "claims 0 words") != NULL);
    CHECK(!load_damaged(BAD_OVERLAP, err, sizeof err));
    CHECK(strstr(err, "chunks overlap") != NULL);
}

/*
 *  ----------  Objects that cross a segment boundary  ----------
 *
 *  The Xerox object space is one flat run of words, and three objects in
 *  the 1983 image run on past the end of their segment: an Array of eight
 *  at segment 0, location 65529, a WordArray in segment 1 and a String in
 *  segment 2.  The sweep that made the free lists started each segment at
 *  location 0 and handed the words they hold past the boundary to the
 *  lists, writing a free chunk's size and link over them as the image
 *  loaded -- five words of the three came out of the loader different
 *  from the file.  Every live object's words are compared with the file
 *  here, which is the plainest statement of what a loader is for.
 */
static uint32_t
read_file_words(uint16_t *dst, uint32_t n)
{
    FILE           *f = fopen(IMAGE_PATH, "rb");
    unsigned char   b[2];
    uint32_t        i;

    if (!f)
        return 0;
    if (fseek(f, 512, SEEK_SET) != 0) {
        fclose(f);
        return 0;
    }
    for (i = 0; i < n && fread(b, 1, 2, f) == 2; ++i)
        dst[i] = (uint16_t) ((b[0] << 8) | b[1]);
    fclose(f);
    return i;
}

static void
test_loaded_words_match_file(void)
{
    uint32_t    n = st_om_image_object_words;
    uint16_t   *file = (uint16_t *) malloc(n * sizeof *file);
    uint32_t    entry;
    uint32_t    crossing = 0;
    uint32_t    differ = 0;

    CHECK(file != NULL);
    if (!file)
        return;
    CHECK_EQ_INT(read_file_words(file, n), n);
    for (entry = 2; entry < st_om_image_ot_words; entry += 2) {
        st_oop      p = (st_oop) entry;
        uint32_t    addr;
        uint32_t    size;
        uint32_t    i;

        if (OM_free_bit(p))
            continue;
        addr = OM_chunk_addr(p);
        size = OM_size_bits(p);
        if (OM_location(p) + size > ST_SEGMENT_WORDS)
            ++crossing;
        for (i = 0; i < size && addr + i < n; ++i)
            if (st_om_words[addr + i] != file[addr + i]) {
                if (differ < 5)
                    printf("  object %u word %u: %04x in memory, %04x in "
                           "the file\n", (unsigned) p, i,
                           st_om_words[addr + i], file[addr + i]);
                ++differ;
            }
    }
    free(file);
    printf("  %u objects cross a segment boundary\n", crossing);
    CHECK_EQ_INT(crossing, 3);
    CHECK_EQ_INT(differ, 0);
}

/*
 *  The guaranteed class pointers must name the classes the Blue Book says
 *  they do.  This is an independent check on the instance-variable layout
 *  and on Symbol decoding.
 */
static void
test_guaranteed_class_names(void)
{
    static const struct {
        st_oop      oop;
        const char *name;
    } expect[] = {
        { ST_CLASS_SMALL_INTEGER,          "SmallInteger"          },
        { ST_CLASS_STRING,                 "String"                },
        { ST_CLASS_ARRAY,                  "Array"                 },
        { ST_CLASS_FLOAT,                  "Float"                 },
        { ST_CLASS_METHOD_CONTEXT,         "MethodContext"         },
        { ST_CLASS_BLOCK_CONTEXT,          "BlockContext"          },
        { ST_CLASS_POINT,                  "Point"                 },
        { ST_CLASS_LARGE_POSITIVE_INTEGER, "LargePositiveInteger"  },
        { ST_CLASS_DISPLAY_BITMAP,         "DisplayBitmap"         },
        { ST_CLASS_MESSAGE,                "Message"               },
        { ST_CLASS_COMPILED_METHOD,        "CompiledMethod"        },
        { ST_CLASS_SEMAPHORE,              "Semaphore"             },
        { ST_CLASS_CHARACTER,              "Character"             },
    };
    size_t  i;
    char    buf[128];

    for (i = 0; i < sizeof expect / sizeof expect[0]; ++i) {
        CHECK(OM_class_name_of(expect[i].oop, buf, sizeof buf));
        CHECK_EQ_STR(buf, expect[i].name);
    }

    /*  Metaclass is discovered, not hardcoded; confirm the discovery.  */
    CHECK(OM_class_name_of(OM_metaclass(), buf, sizeof buf));
    CHECK_EQ_STR(buf, "Metaclass");
}

/*  ----------  Gate 1: the reference-count histogram  ----------  */

static void
test_refcount_histogram(void)
{
    om_census   c;
    FILE       *f;
    char        line[256];
    uint32_t    expected_objects = 0;
    uint64_t    expected_total   = 0;
    int         mismatches       = 0;
    int         lines            = 0;

    OM_census(&c);

    f = fopen(REFCOUNT_PATH, "r");
    if (!f) {
        printf("  SKIP: %s missing\n", REFCOUNT_PATH);
        return;
    }
    /*
     *  Each line is "<how many objects> <reference count>".  Compare every
     *  bucket rather than just the totals, so a shifted count field cannot
     *  cancel itself out.
     */
    while (fgets(line, sizeof line, f)) {
        unsigned long   objects;
        unsigned long   refcount;

        if (sscanf(line, "%lu %lu", &objects, &refcount) != 2)
            continue;
        ++lines;
        expected_objects += (uint32_t) objects;
        expected_total   += (uint64_t) objects * refcount;
        if (refcount >= ST_HUGE_SIZE)
            continue;
        if (c.refcount_histogram[refcount] != objects) {
            if (mismatches < 10)
                printf("  refcount %lu: got %u objects, Xerox says %lu\n",
                       refcount, c.refcount_histogram[refcount], objects);
            ++mismatches;
        }
    }
    fclose(f);

    printf("  %u live objects, %u free table entries, %llu words\n",
           c.objects, c.free_entries, (unsigned long long) c.total_words);
    printf("  %u pointer objects, %u non-pointer, %u odd-length\n",
           c.pointer_objects, c.nonpointer_objects, c.odd_objects);
    printf("  histogram: %d buckets in the Xerox dump\n", lines);

    CHECK_EQ_INT(mismatches, 0);
    CHECK_EQ_INT(c.objects, expected_objects);
    CHECK_EQ_INT(c.total_refcounts, expected_total);
}

/*
 *  ----------  A documented difference between the dumps and the image  -----
 *
 *  class.oops and method.oops were produced by an ImageStatistics package
 *  that was filed into a working image and is not present in the shipped
 *  VirtualImage.  The evidence is entirely self-consistent: the dumps carry
 *  two extra classes (ImageStatistics and its metaclass, at the two highest
 *  object pointers in the file), the four methods that make up the tool, the
 *  UndefinedObject>>DoIt that ran it, and a recompiled
 *  Integer>>printStringRadix: at a fresh pointer -- exactly what filing in a
 *  package that formats numbers in hex would produce.
 *
 *  ref-count-distribution, by contrast, matches our image object for object,
 *  so it was dumped from this image.
 *
 *  Everything else must match exactly.  These lists are deliberately
 *  specific: a wildcard would let a real regression hide behind them.
 */

static const char *const known_absent_classes[] = {
    "ImageStatistics",
    "ImageStatistics class",
};

static const char *const known_absent_methods[] = {
    "<ImageStatistics>printMethodsWithHex:",
    "<ImageStatistics>printClassesWithHex:",
    "<Object>implementorOop",
    "<Integer>implementorOopAsObject",
    "<UndefinedObject>DoIt",
    "<Integer>printStringRadix:",        /*  recompiled; ours sits elsewhere  */
};

static int
in_list(const char *s, const char *const *list, size_t n)
{
    size_t  i;

    for (i = 0; i < n; ++i) {
        if (strcmp(s, list[i]) == 0)
            return 1;
    }
    return 0;
}

#define COUNT_OF(a)     (sizeof (a) / sizeof (a)[0])

/*  ----------  Gate 2: every class, by pointer and by name  ----------  */

static void
test_class_oops(void)
{
    FILE       *f;
    char        line[512];
    int         mismatches = 0;
    int         checked    = 0;

    f = fopen(CLASSOOPS_PATH, "r");
    if (!f) {
        printf("  SKIP: %s missing\n", CLASSOOPS_PATH);
        return;
    }
    /*
     *  Lines look like:   8r14<tab>16rC<tab>SmallInteger
     *  Octal, hex, then the printable class name.  We parse the hex form.
     */
    while (fgets(line, sizeof line, f)) {
        unsigned    oop;
        char        name[256];
        char       *tab;
        char       *hex;
        char       *nl;

        hex = strchr(line, '\t');
        if (!hex)
            continue;                       /*  the copyright banner  */
        ++hex;
        tab = strchr(hex, '\t');
        if (!tab)
            continue;
        *tab = '\0';
        if (sscanf(hex, "16r%x", &oop) != 1)
            continue;
        strncpy(name, tab + 1, sizeof name - 1);
        name[sizeof name - 1] = '\0';
        nl = strpbrk(name, "\r\n");
        if (nl)
            *nl = '\0';

        {
            char    got[256];

            if (in_list(name, known_absent_classes,
                        COUNT_OF(known_absent_classes))) {
                /*  Must be genuinely absent, not merely different.  */
                CHECK(!OM_is_object((st_oop) oop));
                continue;
            }
            ++checked;
            if (!OM_class_name_of((st_oop) oop, got, sizeof got)
             || strcmp(got, name) != 0) {
                if (mismatches < 10)
                    printf("  oop 16r%X: got \"%s\", Xerox says \"%s\"\n",
                           oop, got, name);
                ++mismatches;
            }
        }
    }
    fclose(f);

    printf("  checked %d classes from the Xerox dump\n", checked);
    CHECK_EQ_INT(checked, 446);
    CHECK_EQ_INT(mismatches, 0);
}

/*  ----------  Gate 3: every method, by pointer, class and selector  --------
 *
 *  This walks method dictionaries, which is the same structure the
 *  interpreter's method lookup will traverse in Phase 2.  Validating it
 *  against Xerox's own dump now means lookup is built on a layout that has
 *  already been proven against 4,494 real methods.
 */

static char   **method_index;       /*  oop -> "<Class>selector"  */

static void
index_method(st_oop cls, st_oop selector, st_oop method, void *user)
{
    char    text[600];
    char    cname[256];
    char    sel[256];

    (void) user;
    OM_class_name_of(cls, cname, sizeof cname);
    OM_string_of(selector, sel, sizeof sel);
    snprintf(text, sizeof text, "<%s>%s", cname, sel);
    /*  st_oop is 16 bits, so every value indexes the table.  */
    if (!method_index[method])
        method_index[method] = st_test_strdup(text);
}

static void
test_method_oops(void)
{
    FILE       *f;
    char        line[512];
    uint32_t    walked;
    int         mismatches = 0;
    int         checked    = 0;
    int         absent     = 0;

    method_index = (char **) calloc(ST_OT_WORDS, sizeof *method_index);
    CHECK(method_index != NULL);
    if (!method_index)
        return;
    walked = OM_walk_methods(index_method, NULL);
    printf("  walked %u methods in the image\n", walked);
    CHECK_EQ_INT(walked, 4494);

    f = fopen(METHODOOPS_PATH, "r");
    if (!f) {
        printf("  SKIP: %s missing\n", METHODOOPS_PATH);
        free(method_index);
        method_index = NULL;
        return;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned    oop;
        char       *hex;
        char       *tab;
        char       *nl;
        const char *got;

        hex = strchr(line, '\t');
        if (!hex)
            continue;                       /*  the copyright banner  */
        ++hex;
        tab = strchr(hex, '\t');
        if (!tab)
            continue;
        *tab = '\0';
        if (sscanf(hex, "16r%x", &oop) != 1)
            continue;
        nl = strpbrk(tab + 1, "\r\n");
        if (nl)
            *nl = '\0';

        if (in_list(tab + 1, known_absent_methods,
                    COUNT_OF(known_absent_methods))) {
            ++absent;
            continue;
        }
        ++checked;
        got = (oop < ST_OT_WORDS) ? method_index[oop] : NULL;
        if (!got || strcmp(got, tab + 1) != 0) {
            if (mismatches < 10)
                printf("  method 16r%X: got \"%s\", Xerox says \"%s\"\n",
                       oop, got ? got : "(none)", tab + 1);
            ++mismatches;
        }
    }
    fclose(f);

    printf("  checked %d methods from the Xerox dump (%d known absent)\n",
           checked, absent);
    CHECK_EQ_INT(checked, 4493);
    CHECK_EQ_INT(absent, (int) COUNT_OF(known_absent_methods));
    CHECK_EQ_INT(mismatches, 0);

    {
        uint32_t    i;

        for (i = 0; i < ST_OT_WORDS; ++i)
            free(method_index[i]);
        free(method_index);
        method_index = NULL;
    }
}

/*
 *  The converse direction: every class we can find by walking the object
 *  table must appear in the Xerox dump.  Without this, a census that found
 *  only half the classes would still pass the test above.
 */
static void
test_no_extra_classes(void)
{
    FILE       *f;
    char        line[512];
    st_oop      p;
    int         found  = 0;
    int         extra  = 0;
    static unsigned char in_dump[ST_OT_WORDS];

    f = fopen(CLASSOOPS_PATH, "r");
    if (!f) {
        printf("  SKIP: %s missing\n", CLASSOOPS_PATH);
        return;
    }
    memset(in_dump, 0, sizeof in_dump);
    while (fgets(line, sizeof line, f)) {
        unsigned    oop;
        char       *hex = strchr(line, '\t');

        if (!hex)
            continue;
        if (sscanf(hex + 1, "16r%x", &oop) == 1 && oop < ST_OT_WORDS)
            in_dump[oop] = 1;
    }
    fclose(f);

    for (p = OM_first_object(); p != ST_OOP_INVALID; p = OM_next_object(p)) {
        char    name[256];

        if (!OM_class_name_of(p, name, sizeof name))
            continue;
        ++found;
        if (!in_dump[p]) {
            if (extra < 10)
                printf("  extra class 16r%X \"%s\" not in the Xerox dump\n",
                       (unsigned) p, name);
            ++extra;
        }
    }
    printf("  walked the object table and found %d classes\n", found);
    CHECK_EQ_INT(extra, 0);
}

/*  ----------  Allocation  ----------  */

static void
test_allocation(void)
{
    st_oop      a;
    st_oop      b;
    st_oop      s;
    uint32_t    before = OM_core_left();
    uint32_t    i;
    char        text[64];

    printf("  %u words free after load\n", before);
    CHECK(before > 0);

    /*  A pointer object arrives filled with nil and owning a reference.  */
    a = OM_instantiate_pointers(ST_CLASS_ARRAY, 5);
    CHECK(OM_is_object(a));
    CHECK_EQ_INT(OM_fetch_class(a), ST_CLASS_ARRAY);
    CHECK_EQ_INT(OM_fetch_word_length(a), 5);
    CHECK_EQ_INT(OM_pointer_bit(a), 1);
    CHECK_EQ_INT(OM_count_bits(a), 0);
    for (i = 0; i < 5; ++i)
        CHECK_EQ_INT(OM_fetch_pointer(i, a), ST_NIL);

    /*  Byte objects carry the odd bit when their length is odd.  */
    s = OM_instantiate_bytes(ST_CLASS_STRING, 5);
    CHECK(OM_is_object(s));
    CHECK_EQ_INT(OM_fetch_byte_length(s), 5);
    CHECK_EQ_INT(OM_odd_bit(s), 1);
    CHECK_EQ_INT(OM_pointer_bit(s), 0);
    for (i = 0; i < 5; ++i)
        OM_store_byte(i, s, (uint8_t) ("hello"[i]));
    OM_string_of(s, text, sizeof text);
    CHECK_EQ_STR(text, "hello");

    /*  An even-length byte object must not set the odd bit.  */
    b = OM_instantiate_bytes(ST_CLASS_STRING, 4);
    CHECK_EQ_INT(OM_odd_bit(b), 0);
    CHECK_EQ_INT(OM_fetch_byte_length(b), 4);

    /*  Distinct allocations must not overlap.  */
    CHECK(a != s && s != b && a != b);
    CHECK(OM_chunk_addr(a) != OM_chunk_addr(s));

    /*  Storing through OM_store_pointer maintains the counts.  */
    OM_store_pointer(0, a, s);
    CHECK_EQ_INT(OM_fetch_pointer(0, a), s);
    CHECK_EQ_INT(OM_count_bits(s), 1);
    OM_store_pointer(0, a, ST_NIL);
    /*  s lost its last reference, so it was reclaimed.  */
    CHECK(!OM_is_object(s));

    OM_deallocate(a);
    OM_deallocate(b);
    CHECK(!OM_is_object(a));
    CHECK(!OM_is_object(b));

    /*  All of it came back.  */
    CHECK_EQ_INT(OM_core_left(), before);
}

/*
 *  Allocate and release many objects in a churn, then confirm the heap is
 *  exactly as large as it started.  This is what catches a free-list bug
 *  that leaks a few words per cycle.
 */
static void
test_allocation_churn(void)
{
    uint32_t    before = OM_core_left();
    st_oop      held[64];
    int         round;
    int         i;
    int         failed = 0;

    for (round = 0; round < 100; ++round) {
        for (i = 0; i < 64; ++i) {
            held[i] = OM_instantiate_pointers(ST_CLASS_ARRAY,
                                              (uint32_t) (i % 40) + 1);
            /*  Counted once at the end; 6400 CHECKs would drown the log.  */
            if (!OM_is_object(held[i]))
                ++failed;
        }
        /*  Release in a different order than allocated.  */
        for (i = 63; i >= 0; i -= 2)
            OM_deallocate(held[i]);
        for (i = 0; i < 64; i += 2)
            OM_deallocate(held[i]);
    }
    CHECK_EQ_INT(failed, 0);
    CHECK_EQ_INT(OM_core_left(), before);

    /*  The image itself must be untouched by all that.  */
    {
        om_census   c;

        OM_census(&c);
        CHECK_EQ_INT(c.objects, 18391);
    }
}

/*
 *  ----------  The collector, become: and allInstances (Bugs08 BB-6)  ----------
 *
 *  No suite reached any of the three: the trace gates stop at 1,979
 *  bytecodes and the 1983 image first collects after about a million and
 *  a half, and the allocation tests release by reference count.  So a
 *  collector that stopped marking a CompiledMethod's literals -- the one
 *  object whose pointer bit lies, and the special case om_bb.c says would
 *  free literals out from under the running image -- passed every suite.
 *
 *  A collection straight after the load reclaims what nothing reaches,
 *  which in the 1983 image is six objects Xerox left behind, and rebuilds
 *  every count from the roots; a second one finds nothing and changes no
 *  count.  A collector that missed the literals reclaims thousands.
 */
static uint32_t
instances_of(st_oop class_oop)
{
    uint32_t    n = 0;
    uint32_t    entry;

    for (entry = 2; entry < st_om_ot_limit; entry += 2)
        if (OM_is_object((st_oop) entry)
         && OM_fetch_class((st_oop) entry) == class_oop)
            ++n;
    return n;
}

static void
test_collector(void)
{
    om_census   first;
    om_census   second;
    uint32_t    methods = instances_of(ST_CLASS_COMPILED_METHOD);
    uint32_t    reclaimed;
    uint32_t    i;
    int         same = 1;

    reclaimed = OM_collect();
    CHECK_EQ_INT(reclaimed, 6);
    OM_census(&first);
    CHECK_EQ_INT(first.objects, 18391 - 6);
    CHECK_EQ_INT(instances_of(ST_CLASS_COMPILED_METHOD), methods);
    CHECK_EQ_INT(OM_collect(), 0);
    OM_census(&second);
    CHECK_EQ_INT(second.objects, first.objects);
    CHECK_EQ_INT(second.total_refcounts, first.total_refcounts);
    for (i = 0; i < 256; ++i)
        if (first.refcount_histogram[i] != second.refcount_histogram[i])
            same = 0;
    CHECK(same);
    printf("  a collection after load reclaimed %u; %u methods kept\n",
           reclaimed, methods);
}

/*
 *  VM-state slot 7, the processes a snapshot holds, is a root of this
 *  collector as it is of the threaded one (Bugs08 BB-11): an Array named
 *  by nothing but the slot outlives a collection, counted once.  Before,
 *  nothing visited the slot here, and the collection freed the Array.
 */
static void
test_held_processes_slot_is_a_root(void)
{
    st_oop  pairs = OM_instantiate_pointers(ST_CLASS_ARRAY, 2);

    CHECK(OM_is_object(pairs));
    if (!OM_is_object(pairs))
        return;
    OM_increase_ref(pairs);
    st_om_vm_state[ST_VM_HELD_PROCESSES] = pairs;
    (void) OM_collect();
    CHECK(OM_is_object(pairs) && OM_fetch_class(pairs) == ST_CLASS_ARRAY);
    CHECK_EQ_INT(OM_count_bits(pairs), 1);
    st_om_vm_state[ST_VM_HELD_PROCESSES] = ST_NIL;
    OM_decrease_ref(pairs);
    CHECK(!OM_is_object(pairs));
}

/*
 *  become: here exchanges two table entries' bodies and leaves each
 *  entry's count where it was, because the count is how many references
 *  name the ENTRY.  And nextInstance walks the table: every instance
 *  once, in table order, each answered with a count the caller gives back.
 */
static void
test_become_and_instances(void)
{
    st_oop      a = OM_instantiate_pointers(ST_CLASS_ARRAY, 3);
    st_oop      b = OM_instantiate_bytes(ST_CLASS_STRING, 4);
    st_oop      p;
    st_oop      last = ST_OOP_INVALID;
    uint32_t    n = 0;
    uint32_t    i;
    int         ordered = 1;
    uint32_t    points;

    CHECK(OM_is_object(a) && OM_is_object(b));
    if (!OM_is_object(a) || !OM_is_object(b))
        return;
    OM_increase_ref(a);
    OM_increase_ref(a);
    OM_increase_ref(b);
    OM_store_pointer(0, a, OM_int_oop(7));
    for (i = 0; i < 4; ++i)
        OM_store_byte(i, b, (uint8_t) "abcd"[i]);

    CHECK(!OM_swap_identities(ST_NIL, a));
    CHECK(OM_swap_identities(a, b));
    CHECK_EQ_INT(OM_fetch_class(a), ST_CLASS_STRING);
    CHECK_EQ_INT(OM_fetch_byte_length(a), 4);
    CHECK_EQ_INT(OM_fetch_byte(3, a), 'd');
    CHECK_EQ_INT(OM_fetch_class(b), ST_CLASS_ARRAY);
    CHECK_EQ_INT(OM_fetch_word_length(b), 3);
    CHECK_EQ_INT(OM_fetch_pointer(0, b), OM_int_oop(7));
    CHECK_EQ_INT(OM_count_bits(a), 2);
    CHECK_EQ_INT(OM_count_bits(b), 1);

    /*  Every Point once, in table order, each counted and given back.  */
    points = instances_of(ST_CLASS_POINT);
    p = OM_instantiate_pointers(ST_CLASS_POINT, 2);
    OM_increase_ref(p);
    for (last = OM_next_instance_after(ST_OOP_INVALID, ST_CLASS_POINT);
         last != ST_OOP_INVALID;
         last = OM_next_instance_after(last, ST_CLASS_POINT)) {
        unsigned    count = OM_count_bits(last);

        if (OM_fetch_class(last) != ST_CLASS_POINT)
            ordered = 0;
        OM_decrease_ref(last);
        if (OM_count_bits(last) + 1 != count && count < ST_HUGE_SIZE)
            ordered = 0;
        ++n;
    }
    CHECK(ordered);
    CHECK(points > 0);
    CHECK_EQ_INT(n, points + 1);
    OM_decrease_ref(p);
    CHECK(!OM_is_object(p));

    OM_decrease_ref(a);
    OM_decrease_ref(a);
    OM_decrease_ref(b);
    CHECK(!OM_is_object(a));
    CHECK(!OM_is_object(b));
}

/*
 *  Bugs07 X-1: the delay timer changes no count in this memory.
 *
 *  A count here is the high byte of an object-table word that the
 *  interpreter thread reads, modifies and writes back without atomics, so
 *  a change made on the timer thread at the same moment as one made by the
 *  interpreter loses one of them.  The timer used to make two at every
 *  Delay's expiry: the async queue's increment and the release of its own
 *  count.  It hands its count to the queue now, and the memory counts the
 *  changes any thread marked OM_thread_never_frees makes -- which must
 *  stay at none while the timer fires and delivers.  The Semaphore ends
 *  with the arming count, held by the queue, and a reset gives it back.
 */
static void
test_bugs7f_om(void)
{
    st_oop      sem = OM_instantiate_pointers(ST_CLASS_SEMAPHORE, 3);
    unsigned    before;
    unsigned    changes;
    int         waited;

    printf("  Bugs07 X-1: the delay timer touches no count\n");
    CHECK(OM_is_object(sem));
    if (!OM_is_object(sem))
        return;
    OM_increase_ref(sem);
    SCHED_reset();
    before  = OM_count_bits(sem);
    changes = OM_foreign_count_changes();
    SCHED_signal_at_ms(sem, ST_time_ms_clock());
    for (waited = 0; waited < 2000 && SCHED_timer_pending(); ++waited)
        ST_sleep_ns(INT64_C(1000000));
    CHECK(!SCHED_timer_pending());
    CHECK_EQ_INT(OM_foreign_count_changes() - changes, 0);
    CHECK_EQ_INT(OM_count_bits(sem), before + 1);
    SCHED_timer_stop();
    SCHED_reset();
    CHECK_EQ_INT(OM_count_bits(sem), before);
    OM_decrease_ref(sem);
}

/*
 *  The other half of a crossing object: releasing one.  A free chunk lives
 *  on one segment's lists, and the location of what an allocation leaves
 *  of it is sixteen bits, so the ten-word Array at segment 0, location
 *  65529, freed whole, was a chunk that an eight-word request split with
 *  its remainder at location 65537 -- which is location 1, nil's class
 *  word, overwritten with a free chunk's size.  Only the seven words inside
 *  the segment are given back now.  Last of all, because the Array's holder
 *  is left pointing at a freed entry.
 */
static void
test_crossing_object_release(void)
{
    st_oop      crossing = 9650;
    st_oop      nil_class = OM_fetch_class(ST_NIL);
    uint32_t    before;
    st_oop      a;

    CHECK(OM_is_object(crossing));
    CHECK_EQ_INT(OM_location(crossing) + OM_size_bits(crossing), 65539);
    if (!OM_is_object(crossing))
        return;
    before = OM_core_left();
    OM_deallocate(crossing);
    CHECK_EQ_INT(OM_core_left() - before, 7);
    a = OM_instantiate_pointers(ST_CLASS_ARRAY, 6);
    CHECK(OM_is_object(a));
    CHECK(OM_location(a) + OM_size_bits(a) <= ST_SEGMENT_WORDS);
    CHECK_EQ_INT(OM_fetch_class(ST_NIL), nil_class);
}

/*
 *  ----------  Compaction (Bugs08 BB-4)  ----------
 *
 *  A freed chunk went onto the list for its own size and was never joined
 *  to the one beside it, and nothing ever slid objects together, so a
 *  string concatenated in a loop -- each String a little longer than the
 *  last, the last dropped -- left a trail of chunks each too small for the
 *  next and carved the rest out of the large ones until there were none:
 *  a String of 3,063 bytes failed with 789,978 words free.  The allocator
 *  compacts and tries again now, as the Blue Book's does.  The loop goes
 *  to 9,000 bytes; every object that was live before it must hold the
 *  words it held, wherever it was moved to, and the census must be what
 *  it was.  Last, after test_crossing_object_release, which needs the
 *  crossing Array where the image put it.
 */
static uint32_t
object_checksum(st_oop p)
{
    uint32_t    addr = OM_chunk_addr(p);
    uint32_t    size = OM_size_bits(p);
    uint32_t    h = 2166136261u;
    uint32_t    i;

    for (i = 0; i < size; ++i)
        h = (h ^ st_om_words[addr + i]) * 16777619u;
    return h;
}

static void
test_compaction(void)
{
    uint32_t   *sums = (uint32_t *) calloc(ST_OT_ENTRIES, sizeof *sums);
    uint8_t    *live = (uint8_t *) calloc(ST_OT_ENTRIES, 1);
    uint32_t    entry;
    uint32_t    len = 0;
    uint32_t    changed = 0;
    uint32_t    moved = 0;
    uint32_t    objects;
    om_census   c;
    st_oop      s;
    st_oop      t;

    CHECK(sums != NULL && live != NULL);
    if (!sums || !live) {
        free(sums);
        free(live);
        return;
    }
    for (entry = 2; entry < st_om_ot_limit; entry += 2)
        if (!OM_free_bit((st_oop) entry)) {
            live[entry >> 1] = 1;
            sums[entry >> 1] = object_checksum((st_oop) entry);
        }
    OM_census(&c);
    objects = c.objects;
    {
        uint32_t    *where = (uint32_t *) calloc(ST_OT_ENTRIES, sizeof *where);

        CHECK(where != NULL);
        if (where)
            for (entry = 2; entry < st_om_ot_limit; entry += 2)
                if (live[entry >> 1])
                    where[entry >> 1] = OM_chunk_addr((st_oop) entry);
        s = OM_instantiate_bytes(ST_CLASS_STRING, 0);
        CHECK(OM_is_object(s));
        while (OM_is_object(s) && len < 9000) {
            t = OM_instantiate_bytes(ST_CLASS_STRING, len + 3);
            if (!OM_is_object(t)) {
                printf("  a String of %u bytes failed with %u words free\n",
                       len + 3, OM_core_left());
                break;
            }
            OM_store_byte(len, t, 'a');
            OM_deallocate(s);
            s = t;
            len += 3;
        }
        if (where) {
            for (entry = 2; entry < st_om_ot_limit; entry += 2)
                if (live[entry >> 1]
                 && OM_chunk_addr((st_oop) entry) != where[entry >> 1])
                    ++moved;
            free(where);
        }
    }
    CHECK_EQ_INT(len, 9000);
    CHECK_EQ_INT(OM_fetch_byte_length(s), 9000);
    CHECK_EQ_INT(OM_fetch_byte(8997, s), 'a');
    for (entry = 2; entry < st_om_ot_limit; entry += 2)
        if (live[entry >> 1]
         && (OM_free_bit((st_oop) entry)
          || object_checksum((st_oop) entry) != sums[entry >> 1]))
            ++changed;
    printf("  concatenated to %u bytes: %u objects moved, %u changed\n",
           len, moved, changed);
    CHECK(moved > 0);
    CHECK_EQ_INT(changed, 0);
    OM_deallocate(s);
    OM_census(&c);
    CHECK_EQ_INT(c.objects, objects);
    free(sums);
    free(live);
}

/*
 *  Bugs10 BB-1.  The largest object instantiate admits, 65,535 words with
 *  its header, could never be allocated: release_gap cut every free chunk
 *  at 65,534, so an empty segment -- the Xerox image leaves twelve of them
 *  -- was one chunk a word too short, and `Array new: 65533' compacted,
 *  collected, compacted again and failed.  It is allocated now, and one
 *  word more is still refused, as a size field cannot hold it.  Before:
 *  the first allocation answered no object.
 */
static void
test_bugs10_bb1(void)
{
    uint32_t    before = OM_core_left();
    st_oop      a;
    st_oop      w;

    a = OM_instantiate_pointers(ST_CLASS_ARRAY, 65533);
    CHECK(OM_is_object(a));
    if (OM_is_object(a)) {
        CHECK_EQ_INT(OM_fetch_word_length(a), 65533);
        CHECK_EQ_INT(OM_fetch_pointer(65532, a), ST_NIL);
        OM_deallocate(a);
    }
    w = OM_instantiate_words(ST_CLASS_ARRAY, 65533);
    CHECK(OM_is_object(w));
    if (OM_is_object(w))
        OM_deallocate(w);
    CHECK(!OM_is_object(OM_instantiate_pointers(ST_CLASS_ARRAY, 65534)));
    CHECK_EQ_INT(OM_core_left(), before);
}

int
main(void)
{
    int status;

    ST_TEST_BEGIN("Blue Book object memory");

    test_small_integers();

    oracle_present = file_exists(IMAGE_PATH);
    if (!oracle_present) {
        printf("  SKIP: %s missing -- see doc/LICENSING.md\n", IMAGE_PATH);
        return ST_TEST_END();
    }

    test_damaged_images_refused();
    test_image_loads();
    test_loaded_words_match_file();
    test_guaranteed_class_names();
    test_refcount_histogram();
    test_class_oops();
    test_no_extra_classes();
    test_method_oops();
    test_allocation();
    test_allocation_churn();
    test_collector();
    test_held_processes_slot_is_a_root();
    test_become_and_instances();
    test_bugs7f_om();
    test_crossing_object_release();
    test_compaction();
    test_bugs10_bb1();

    status = ST_TEST_END();
    OM_shutdown();
    return status;
}

#else   /*  not ST_OM_BB  */

int
main(void)
{
    printf("skipped: this suite validates the Blue Book object memory\n");
    return 0;
}

#endif
