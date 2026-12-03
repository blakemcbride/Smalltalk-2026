/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The native snapshot format.
 *
 *  Unlike the Xerox format this one is ours, so it is versioned from the
 *  start, little-endian, and self-describing: each object carries its class,
 *  its size and its format, so a reader never has to infer a layout.
 *
 *  Reference counts are deliberately not stored.  They are derived after
 *  loading by running the collector, which rebuilds every count from
 *  reachability -- so a snapshot cannot carry corrupt counts into a fresh
 *  session, and the format does not have to be revised if counting changes.
 */

#include "om_mt.h"
#include "om.h"
#include "finalize.h"
#include "st_port.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

st_oop      st_om_vm_state[ST_VM_STATE_SLOTS];

#define IMAGE_MAGIC     "ST26MT\0\0"
#define IMAGE_MAGIC_LEN 8
/*  2 added the VM-state slots; 3 added BlockClosure to them.  */
/*
 *  3 -> 4: st_om_vm_state gained a fifth slot, the #outOfMemory selector, and
 *  the header carries one 64-bit word per slot.  An older image is refused by
 *  version rather than read with its slots one short, which would put the
 *  object count where a selector belongs.
 */
/*
 *  4 -> 5: a sixth VM-state slot, the #recursionDepthExceeded selector.
 *  Refused by version rather than read one slot short, for the reason the
 *  fifth was.
 */
/*
 *  5 -> 6: a seventh VM-state slot, the #corruptMethod selector (Bugs3
 *  B11).  Refused by version for the same reason as the two before it.
 */
/*
 *  6 -> 7: an eighth VM-state slot, the holds a snapshot was taken across
 *  (Bugs08 SCHED-6; see om.h).  An image of version 6 is still read, with
 *  its seven slots and the eighth left empty: unlike the selectors before
 *  it, this slot is something an image may go without -- an image written
 *  with no stop in flight has nothing in it -- so the version says how
 *  many slots to read, rather than which images to refuse.
 */
/*
 *  7 -> 8: after the VM-state slots, two 64-bit words: the wide
 *  millisecond clock and the wall clock (milliseconds since 1901, UTC),
 *  read together as the image is written, so that the loader can make the
 *  clock read on from where it stood (ST_time_ms_continue; Bugs10
 *  SCHED-10).  Images of versions 6 and 7 are still read: they carry no
 *  clock, and the loader leaves it as it was, which is what every image
 *  had before.
 */
/*
 *  8 -> 9: after the last object, the reserve's holders: a 32-bit count
 *  and, for each, the process and the frame it was lifted in (64 bits
 *  each) and whether the lift was silent (32 bits), for the loader to
 *  lift again before anything runs (OM_reserve_lift_loaded; Bugs11
 *  OM-2).  A process saved inside its OutOfMemory handler was resumed
 *  with no lift in a full table and ended there.  After the objects, and
 *  not in the header, so that the objects begin where they began in
 *  format 8.  Images of versions 6 to 8 are still read, with no holders.
 *  At most IMAGE_RESERVE_HOLDERS, more than the reserve's list ever has
 *  (OM_RESERVE_LIFTS, 16): a count above it is a bad file, not a long
 *  list.
 */
#define IMAGE_VERSION   9
#define IMAGE_VERSION_NO_LIFTS      8
#define IMAGE_VERSION_NO_CLOCK      7
#define IMAGE_VERSION_SEVEN_SLOTS   6
#define IMAGE_RESERVE_HOLDERS       64

static void
fail(char *errbuf, size_t errlen, const char *fmt, ...)
{
    va_list ap;

    if (!errbuf || errlen == 0)
        return;
    va_start(ap, fmt);
    vsnprintf(errbuf, errlen, fmt, ap);
    va_end(ap);
}

static int
write_u32(FILE *f, uint32_t v)
{
    unsigned char   b[4];

    b[0] = (unsigned char) (v & 0xFF);
    b[1] = (unsigned char) ((v >> 8) & 0xFF);
    b[2] = (unsigned char) ((v >> 16) & 0xFF);
    b[3] = (unsigned char) ((v >> 24) & 0xFF);
    return fwrite(b, 1, 4, f) == 4 ? 0 : -1;
}

static int
read_u32(FILE *f, uint32_t *out)
{
    unsigned char   b[4];

    if (fread(b, 1, 4, f) != 4)
        return -1;
    *out = (uint32_t) b[0] | ((uint32_t) b[1] << 8)
         | ((uint32_t) b[2] << 16) | ((uint32_t) b[3] << 24);
    return 0;
}

static int
write_u64(FILE *f, uint64_t v)
{
    return write_u32(f, (uint32_t) (v & 0xFFFFFFFF)) != 0
        || write_u32(f, (uint32_t) (v >> 32)) != 0 ? -1 : 0;
}

static int
read_u64(FILE *f, uint64_t *out)
{
    uint32_t    lo;
    uint32_t    hi;

    if (read_u32(f, &lo) != 0 || read_u32(f, &hi) != 0)
        return -1;
    *out = (uint64_t) lo | ((uint64_t) hi << 32);
    return 0;
}

/*  Bytes occupied by an object's data, given its format.  */
static size_t
body_bytes(uint32_t flags, uint32_t size)
{
    if (flags & ST_FMT_POINTERS)
        return (size_t) size * sizeof(st_oop);
    if (flags & ST_FMT_WORDS)
        return (size_t) size * sizeof(uint16_t);
    return size;
}

/*
 *  Ephemerons the writer's own collection fired, sorted, so that each
 *  object written can be asked whether it is one.
 */
static int
compare_oops(const void *a, const void *b)
{
    st_oop  x = *(const st_oop *) a;
    st_oop  y = *(const st_oop *) b;

    return x < y ? -1 : x > y;
}

typedef struct {
    const char *tmp;
    const char *path;
    char       *errbuf;
    size_t      errlen;
} write_args;

static int  write_objects(const char *tmp, const char *path, char *errbuf,
                          size_t errlen);

/*
 *  Set only for the length of one write, inside its safepoint, where
 *  nothing else runs -- which is why a file-scope pair will do.
 */
static st_oop      *mourning;
static uint32_t     mourning_n;

static uint32_t
write_at_safepoint(void *user)
{
    write_args *a = (write_args *) user;
    int         failed;

    /*
     *  The ephemerons waiting to be mourned go to disk AS ephemerons.
     *
     *  The collection just before this can be the one that finds a key
     *  dead: it queues the ephemeron for #mourn and clears its ephemeron
     *  bit, so that it is told once.  But the queue is C state and no image
     *  carries it, so in the image written here the ephemeron was a plain
     *  object holding its key strongly, and nothing would ever mourn it --
     *  its entry stayed in its WeakKeyDictionary for the life of every image
     *  made from this one (Bugs5 OM-9).  Writing the bit back makes the
     *  loader's own collection find the same dead key and queue it again
     *  there.  The writer's queue is untouched, so the image that goes on
     *  running mourns it too: two images, each told once.  Without the
     *  memory to sort them the image is still written, as it used to be.
     */
    {
        uint32_t    want = OM_mourn_pending();

        mourning   = NULL;
        mourning_n = 0;
        if (want) {
            mourning = (st_oop *) malloc((size_t) want * sizeof *mourning);
            if (mourning) {
                mourning_n = OM_mourn_queued(mourning, want);
                qsort(mourning, mourning_n, sizeof *mourning, compare_oops);
            }
        }
    }
    failed = write_objects(a->tmp, a->path, a->errbuf, a->errlen) != 0;
    free(mourning);
    mourning   = NULL;
    mourning_n = 0;
    return (uint32_t) !failed;
}

/*
 *  Write the whole image to `tmp'.  The messages name `path', the image
 *  the caller asked for, because that is the name the caller knows; the
 *  temporary is OM_image_save's business, below.
 */
static int
write_image(const char *tmp, const char *path, char *errbuf, size_t errlen)
{
    write_args  a;

    if (errbuf && errlen)
        errbuf[0] = '\0';
    a.tmp    = tmp;
    a.path   = path;
    a.errbuf = errbuf;
    a.errlen = errlen;
    /*
     *  Collect first, always -- and then write in the same safepoint.
     *
     *  The writer takes every table entry not marked free, and the collector
     *  runs only at a safepoint -- so between two of them the table holds
     *  every context ever activated, and all of it would go to disk.  Blake's
     *  desktop, a few minutes old, snapshotted to 423 MB: 3,032,732 objects
     *  written, 2,348,775 of them contexts, and 1,957,320 of THOSE with a
     *  non-integer instruction pointer or a method field pointing nowhere.
     *  Dead frames, written out in full, for a reachable image of ten
     *  megabytes.
     *
     *  It belongs here rather than in primitive 97 because it is the
     *  writer's own invariant: a snapshot is the reachable image.  The
     *  loader has always collected on the way in -- see the comment at the
     *  end of OM_image_load, which says it is reclaiming what the writer
     *  left -- and that is exactly the asymmetry this removes.
     *
     *  In the same safepoint, because between two the frozen workers still
     *  drain signals and move processes between lists, and a write that
     *  overlapped one could save a Semaphore and its Process each in a
     *  different state (Bugs5 OM-14).  See OM_collect_then.
     */
    return OM_collect_then(write_at_safepoint, &a) ? 0 : -1;
}

static int
write_objects(const char *tmp, const char *path, char *errbuf, size_t errlen)
{
    FILE       *f;
    uint32_t    index;
    f = ST_fopen(tmp, "wb");
    if (!f) {
        fail(errbuf, errlen, "cannot write %s: %s", tmp, strerror(errno));
        return -1;
    }
    if (fwrite(IMAGE_MAGIC, 1, IMAGE_MAGIC_LEN, f) != IMAGE_MAGIC_LEN
     || write_u32(f, IMAGE_VERSION) != 0
     || write_u32(f, st_om_table_limit) != 0) {
        fail(errbuf, errlen, "%s: cannot write the header", path);
        fclose(f);
        return -1;
    }
    /*  The VM's own connections to the image -- see om.h.  */
    {
        unsigned    slot;

        for (slot = 0; slot < ST_VM_STATE_SLOTS; ++slot) {
            if (write_u64(f, (uint64_t) st_om_vm_state[slot]) != 0) {
                fail(errbuf, errlen, "%s: cannot write the header", path);
                fclose(f);
                return -1;
            }
        }
    }
    /*
     *  The clock, for the run that resumes this file to read on from
     *  (Bugs10 SCHED-10; see ST_time_ms_wide).  At the safepoint, with
     *  nothing running, so the reading is as late as any the image kept.
     */
    if (write_u64(f, (uint64_t) ST_time_ms_wide()) != 0
     || write_u64(f, (uint64_t) ST_time_smalltalk_ms()) != 0) {
        fail(errbuf, errlen, "%s: cannot write the header", path);
        fclose(f);
        return -1;
    }
    for (index = 1; index < st_om_table_limit; ++index) {
        om_header  *head = OM_table_get(index);
        unsigned char present;

        present = (head && (head->flags & ST_FMT_FREE) == 0) ? 1 : 0;
        if (fwrite(&present, 1, 1, f) != 1) {
            fail(errbuf, errlen, "%s: short write", path);
            fclose(f);
            return -1;
        }
        if (!present)
            continue;
        {
            st_oop      self  = (st_oop) index << 1;
            uint32_t    flags = head->flags;

            if (mourning_n && (flags & ST_FMT_POINTERS)
             && bsearch(&self, mourning, mourning_n, sizeof *mourning,
                        compare_oops))
                flags |= ST_FMT_EPHEMERON;
            if (write_u64(f, head->class_oop) != 0
             || write_u32(f, head->size) != 0
             || write_u32(f, flags) != 0
             || write_u32(f, head->hash) != 0) {
                fail(errbuf, errlen, "%s: short write", path);
                fclose(f);
                return -1;
            }
        }
        {
            size_t  bytes = body_bytes(head->flags, head->size);

            /*
             *  Pointer fields are written as 64-bit values one at a time so
             *  the file stays little-endian regardless of the host.
             */
            if (head->flags & ST_FMT_POINTERS) {
                uint32_t    i;

                for (i = 0; i < head->size; ++i) {
                    if (write_u64(f, ((st_oop *) (head + 1))[i]) != 0) {
                        fail(errbuf, errlen, "%s: short write", path);
                        fclose(f);
                        return -1;
                    }
                }
            }  else if (bytes && fwrite(head + 1, 1, bytes, f) != bytes) {
                fail(errbuf, errlen, "%s: short write", path);
                fclose(f);
                return -1;
            }
        }
    }
    /*  The reserve's holders (Bugs11 OM-2; see IMAGE_VERSION).  */
    {
        st_oop      process[IMAGE_RESERVE_HOLDERS];
        st_oop      context[IMAGE_RESERVE_HOLDERS];
        int         silent[IMAGE_RESERVE_HOLDERS];
        uint32_t    n = OM_reserve_holders(process, context, silent,
                                           IMAGE_RESERVE_HOLDERS);
        uint32_t    i;
        int         bad = write_u32(f, n) != 0;

        for (i = 0; i < n && !bad; ++i)
            bad = write_u64(f, (uint64_t) process[i]) != 0
               || write_u64(f, (uint64_t) context[i]) != 0
               || write_u32(f, silent[i] ? 1u : 0u) != 0;
        if (bad) {
            fail(errbuf, errlen, "%s: short write", path);
            fclose(f);
            return -1;
        }
    }
    /*
     *  Everything above went into a stdio buffer; the last of it reaches
     *  the kernel at fflush and the device at fsync, and either can be the
     *  step that fails -- a full disk says so at the flush, not at the
     *  fwrite that filled the buffer.  Checked, because a file this
     *  function reports as written is about to replace the only image.
     */
    if (ST_file_sync(f) != 0) {
        fail(errbuf, errlen, "%s: cannot flush the image to disk: %s", path,
             strerror(errno));
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) {
        fail(errbuf, errlen, "%s: cannot close the image: %s", path,
             strerror(errno));
        return -1;
    }
    return 0;
}

/*
 *  Written beside the target and renamed over it, never written in place.
 *
 *  fopen(path, "wb") truncates the old image before the first byte of the
 *  new one is written, so anything that stopped the write part way -- a
 *  full disk, a file-size limit, a SIGINT, the process dying -- left the
 *  only copy truncated: a 4.3 MB image cut to 1,024,000 bytes by a
 *  `ulimit -f 1000', and refused at the next start with "truncated in
 *  object 15173" (Bugs3 B10).  snapshotAs:, -o and the desktop's save all
 *  come through here, so every one of them could destroy the image it was
 *  asked to preserve.
 *
 *  So the new image goes to `<path>.tmp' in the same directory, is flushed
 *  and synced to the device, closed, and only then renamed over the target
 *  -- one step on every platform we build for; see ST_file_replace.  A
 *  failure anywhere before the rename leaves the old file exactly as it
 *  was, and the temporary is removed so it does not sit beside the image
 *  pretending to be one.  The same directory, deliberately: a rename
 *  across file systems is a copy, and a copy is not one step.
 */
int
OM_image_save(const char *path, char *errbuf, size_t errlen)
{
    size_t  len = strlen(path);
    char   *tmp = (char *) malloc(len + sizeof ".tmp");

    if (errbuf && errlen)
        errbuf[0] = '\0';
    if (!tmp) {
        fail(errbuf, errlen, "out of memory");
        return -1;
    }
    memcpy(tmp, path, len);
    memcpy(tmp + len, ".tmp", sizeof ".tmp");
    if (write_image(tmp, path, errbuf, errlen) != 0) {
        (void) ST_remove(tmp);
        free(tmp);
        return -1;
    }
    if (ST_file_replace(tmp, path) != 0) {
        fail(errbuf, errlen, "cannot replace %s with the new image: %s",
             path, strerror(errno));
        (void) ST_remove(tmp);
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}

/*
 *  Every pointer the file gave us, checked before anything follows it.
 *
 *  The loader used to take the file's word for every oop: a pointer field
 *  went into the body as read, and the first thing to look at it was the
 *  collector's mark, which reads the header it names.  So a corrupt image
 *  was found out by a segfault in mark_visit -- three of twenty-four
 *  single-byte flips did that -- or not found out at all: a class pointer
 *  aimed at a free entry, a field aimed past the table, both loaded and
 *  ran until something reached the hole (Bugs3 B58).  OM_is_object guards
 *  the collector now, but the interpreter reads fields with OM_head and no
 *  guard at all, on purpose, because not asking is what an object table is
 *  for.  The interpreter's guard is here: nothing gets into the table that
 *  is not what the interpreter assumes about it.
 *
 *  What is assumed, and therefore checked, object by object: the format
 *  bits name one of the three formats, and every other flag bit is one
 *  that format defines (check_flags); the class pointer names an object
 *  that is present; every field of a pointer object is a SmallInteger or
 *  names a present object; a CompiledMethod's header is a SmallInteger and
 *  each literal it counts is a SmallInteger or a present object, which is
 *  the walk the marker makes; the guaranteed objects -- nil, true, false,
 *  the kernel classes, the special selectors -- are all present, since the
 *  interpreter names them by number and never asks; and each VM-state slot
 *  is empty, a SmallInteger or a present object.  A file that fails any of
 *  these is refused with the object's index in the message and nothing of
 *  it runs: the caller reports and exits.
 *
 *  The walk also finds the highest identity hash in the image, for
 *  OM_continue_identity_hashes_after, since every object is being looked
 *  at anyway.
 */
static int
oop_present(st_oop p, uint32_t limit)
{
    om_header  *head;

    if (p == ST_OOP_INVALID || (p & 1))
        return 0;
    if ((p >> 1) >= (st_oop) limit)
        return 0;
    head = OM_table_get((uint32_t) (p >> 1));
    return head != NULL && (head->flags & ST_FMT_FREE) == 0;
}

static int
oop_valid(st_oop p, uint32_t limit)
{
    return (p & 1) != 0 || oop_present(p, limit);
}

/*
 *  The flag bits beside the format, which the collector and the
 *  interpreter act on without asking the format first (Bugs07 OM-6).
 *
 *  This walk used to check the three format bits and keep every other bit
 *  the file had.  The collector's weak pass picks its objects by the WEAK
 *  bit alone and walks head->size eight-byte slots of each, so a byte
 *  object of n bytes that a damaged file flagged weak was read for 8n
 *  bytes -- 7n past its body -- and any word out there that happened to
 *  name an object with a zero count was overwritten with nil: an
 *  out-of-bounds read and write in the heap, done by this loader's own
 *  collection before any Smalltalk ran, and a segfault on a 3 MB String.
 *  Nothing in a running image makes such an object -- OM_instantiate_weak
 *  is the only writer of the bit and it is given pointer objects -- so it
 *  is the same class of fault as a class pointer aimed at a free entry
 *  (Bugs3 B58), reached through the flags instead of a field.
 *
 *  So each bit is refused unless the object's format gives it a meaning.
 *  A word or byte object has its format bit and nothing else.  A pointer
 *  object may be weak (the fixed-field count beside it no larger than the
 *  object, since the collector walks the fields past it) or an ephemeron
 *  -- the writer flags a fired one still on the mourn queue that way, to
 *  be mourned again -- but not both, which nothing allocates; and only a
 *  context carries the reshape mark in the top byte (ST_FMT_KEPT_MASK).
 *  The mark bit and the free bit are the collector's and the table's own
 *  and are never written: a present object with either is not one this
 *  memory saved.
 */
static int
check_flags(const char *path, uint32_t index, const om_header *head,
            uint32_t format, char *errbuf, size_t errlen)
{
    uint32_t    known  = format;
    uint32_t    flags  = head->flags;
    uint32_t    fixed;

    if (format == ST_FMT_POINTERS)
        known |= ST_FMT_WEAK | ST_FMT_EPHEMERON | ST_FMT_WEAK_FIXED_MASK
               | ST_FMT_KEPT_MASK;
    if (flags & ~known) {
        fail(errbuf, errlen,
             "%s: object %u has flag bits 0x%x, which its format (%s) "
             "does not define",
             path, index, (unsigned) (flags & ~known),
             format == ST_FMT_POINTERS ? "pointers"
             : format == ST_FMT_WORDS ? "words" : "bytes");
        return -1;
    }
    if ((flags & ST_FMT_WEAK) && (flags & ST_FMT_EPHEMERON)) {
        fail(errbuf, errlen,
             "%s: object %u is flagged both weak and an ephemeron",
             path, index);
        return -1;
    }
    fixed = (flags & ST_FMT_WEAK_FIXED_MASK) >> ST_FMT_WEAK_FIXED_SHIFT;
    if (fixed != 0 && !(flags & ST_FMT_WEAK)) {
        fail(errbuf, errlen,
             "%s: object %u has a weak fixed-field count of %u but is "
             "not weak",
             path, index, (unsigned) fixed);
        return -1;
    }
    if (fixed > head->size) {
        fail(errbuf, errlen,
             "%s: object %u is weak with %u fixed fields of %u",
             path, index, (unsigned) fixed, (unsigned) head->size);
        return -1;
    }
    if ((flags & ST_FMT_KEPT_MASK)
     && head->class_oop != ST_CLASS_METHOD_CONTEXT
     && head->class_oop != ST_CLASS_BLOCK_CONTEXT) {
        fail(errbuf, errlen,
             "%s: object %u carries a context's reshape mark but is not "
             "a context",
             path, index);
        return -1;
    }
    return 0;
}

/*
 *  The two guaranteed objects the interpreter indexes by number without
 *  asking their size (Bugs09 OM-1).
 *
 *  SpecialSelectors is read as a selector and an argument count for each
 *  of the 32 special bytecodes -- send_special_selector fetches slot 2n and
 *  2n + 1 for n up to 31 -- and CharacterTable as one Character per code
 *  point, String>>at: and `Character value:' fetching slot n for any byte
 *  and primitive 171 reading the Character's first field.  The walk above
 *  asks only that each is present and that its fields name objects, so an
 *  image whose SpecialSelectors had two slots loaded, and every special
 *  send read 8-byte words past a 16-byte body as selectors: 1,774,898
 *  `cannot run' lines in five seconds and never a prompt.  A ten-slot
 *  CharacterTable made every Character above 9 the same read, and a
 *  Character with no fields made `$A printString' print the next malloc
 *  chunk's size word.  Bugs08 OM-9 already refuses the become: that gives
 *  a running image either shape; this is the other way in, a file.
 *
 *  So each must be a pointer object at least as large as the interpreter
 *  reads it, the argument counts must be SmallIntegers, and every entry
 *  of CharacterTable a Character whose code point is a SmallInteger.  An
 *  entry holding a different code point from its slot would not read
 *  outside anything and is left alone.  These run after the walk, so
 *  every field is known to name an object or a SmallInteger.
 */
#define SPECIAL_SELECTOR_SLOTS  64
#define CHARACTER_TABLE_SLOTS   256

static int
check_tables(const char *path, char *errbuf, size_t errlen)
{
    om_header  *head = OM_table_get((uint32_t) (ST_SPECIAL_SELECTORS >> 1));
    st_oop     *fields;
    uint32_t    i;

    if ((head->flags & ST_FMT_POINTERS) == 0
     || head->size < SPECIAL_SELECTOR_SLOTS) {
        fail(errbuf, errlen,
             "%s: SpecialSelectors (object %u) has %u slots, and the "
             "interpreter reads %u",
             path, (unsigned) (ST_SPECIAL_SELECTORS >> 1),
             (unsigned) ((head->flags & ST_FMT_POINTERS) ? head->size : 0),
             (unsigned) SPECIAL_SELECTOR_SLOTS);
        return -1;
    }
    fields = (st_oop *) (head + 1);
    for (i = 1; i < SPECIAL_SELECTOR_SLOTS; i += 2) {
        if ((fields[i] & 1) == 0) {
            fail(errbuf, errlen,
                 "%s: SpecialSelectors (object %u): the argument count in "
                 "slot %u is not a SmallInteger",
                 path, (unsigned) (ST_SPECIAL_SELECTORS >> 1), i);
            return -1;
        }
    }
    head = OM_table_get((uint32_t) (ST_CHARACTER_TABLE >> 1));
    if ((head->flags & ST_FMT_POINTERS) == 0
     || head->size < CHARACTER_TABLE_SLOTS) {
        fail(errbuf, errlen,
             "%s: CharacterTable (object %u) has %u slots, and the "
             "interpreter reads %u",
             path, (unsigned) (ST_CHARACTER_TABLE >> 1),
             (unsigned) ((head->flags & ST_FMT_POINTERS) ? head->size : 0),
             (unsigned) CHARACTER_TABLE_SLOTS);
        return -1;
    }
    fields = (st_oop *) (head + 1);
    for (i = 0; i < CHARACTER_TABLE_SLOTS; ++i) {
        om_header  *ch = (fields[i] & 1)
                       ? NULL : OM_table_get((uint32_t) (fields[i] >> 1));

        if (!ch || ch->class_oop != ST_CLASS_CHARACTER
         || (ch->flags & ST_FMT_POINTERS) == 0 || ch->size < 1
         || (((st_oop *) (ch + 1))[0] & 1) == 0) {
            fail(errbuf, errlen,
                 "%s: CharacterTable (object %u): entry %u is not a "
                 "Character with its code point",
                 path, (unsigned) (ST_CHARACTER_TABLE >> 1), i);
            return -1;
        }
    }
    return 0;
}

static int
check_image(const char *path, uint32_t limit, char *errbuf, size_t errlen,
            uint32_t *max_hash)
{
    uint32_t    index;
    unsigned    slot;

    *max_hash = 0;
    /*
     *  The guaranteed objects first, on their own, because everything
     *  refers to them: with nil missing, the first fault the walk below
     *  would report is a VM-state slot or a class pointer that "is not an
     *  object", and the useful message is that the image has no nil.
     */
    for (index = 1; ((st_oop) index << 1) <= ST_LAST_IMMORTAL_OOP; ++index) {
        om_header  *head = index < limit ? OM_table_get(index) : NULL;

        if (!head || (head->flags & ST_FMT_FREE)) {
            fail(errbuf, errlen, "%s: guaranteed object %u is missing",
                 path, index);
            return -1;
        }
    }
    for (slot = 0; slot < ST_VM_STATE_SLOTS; ++slot) {
        st_oop  value = st_om_vm_state[slot];

        if (value != ST_OOP_INVALID && !oop_valid(value, limit)) {
            fail(errbuf, errlen,
                 "%s: VM state slot %u holds 0x%llx, which is not an object",
                 path, slot, (unsigned long long) value);
            return -1;
        }
    }
    for (index = 1; index < limit; ++index) {
        om_header  *head = OM_table_get(index);
        st_oop     *fields;
        uint32_t    format;
        uint32_t    i;

        if (!head || (head->flags & ST_FMT_FREE))
            continue;
        if (head->hash > *max_hash)
            *max_hash = head->hash;
        format = head->flags & (ST_FMT_POINTERS | ST_FMT_WORDS | ST_FMT_BYTES);
        if (format != ST_FMT_POINTERS && format != ST_FMT_WORDS
         && format != ST_FMT_BYTES) {
            fail(errbuf, errlen,
                 "%s: object %u has format flags 0x%x, which name no format",
                 path, index, (unsigned) head->flags);
            return -1;
        }
        if (!oop_present(head->class_oop, limit)) {
            fail(errbuf, errlen,
                 "%s: object %u: class pointer 0x%llx is not an object",
                 path, index, (unsigned long long) head->class_oop);
            return -1;
        }
        if (check_flags(path, index, head, format, errbuf, errlen) != 0)
            return -1;
        fields = (st_oop *) (head + 1);
        if (head->class_oop == ST_CLASS_COMPILED_METHOD) {
            uint32_t    slots = head->size / (uint32_t) sizeof(st_oop);
            uint32_t    literals;

            if (slots == 0)
                continue;
            if ((fields[0] & 1) == 0) {
                fail(errbuf, errlen,
                     "%s: object %u: a CompiledMethod whose header 0x%llx "
                     "is not a SmallInteger",
                     path, index, (unsigned long long) fields[0]);
                return -1;
            }
            literals = (uint32_t) ((fields[0] >> 1) & 63);
            for (i = 1; i <= literals && i < slots; ++i) {
                if (!oop_valid(fields[i], limit)) {
                    fail(errbuf, errlen,
                         "%s: object %u: literal %u is 0x%llx, which is "
                         "not an object",
                         path, index, i, (unsigned long long) fields[i]);
                    return -1;
                }
            }
        }
        if (format != ST_FMT_POINTERS)
            continue;
        for (i = 0; i < head->size; ++i) {
            if (!oop_valid(fields[i], limit)) {
                fail(errbuf, errlen,
                     "%s: object %u: field %u is 0x%llx, which is not an "
                     "object",
                     path, index, i, (unsigned long long) fields[i]);
                return -1;
            }
        }
    }
    return check_tables(path, errbuf, errlen);
}

int
OM_image_load(const char *path, char *errbuf, size_t errlen)
{
    FILE       *f;
    char        magic[IMAGE_MAGIC_LEN];
    uint32_t    version;
    uint32_t    limit;
    uint32_t    index;
    uint64_t    saved_ms      = 0;
    uint64_t    saved_wall_ms = 0;
    int         has_clock     = 0;
    uint32_t    holders       = 0;
    uint64_t    holder_process[IMAGE_RESERVE_HOLDERS];
    uint64_t    holder_context[IMAGE_RESERVE_HOLDERS];
    uint32_t    holder_silent[IMAGE_RESERVE_HOLDERS];

    if (errbuf && errlen)
        errbuf[0] = '\0';
    f = ST_fopen(path, "rb");
    if (!f) {
        fail(errbuf, errlen, "cannot open %s", path);
        return -1;
    }
    if (fread(magic, 1, IMAGE_MAGIC_LEN, f) != IMAGE_MAGIC_LEN
     || memcmp(magic, IMAGE_MAGIC, IMAGE_MAGIC_LEN) != 0) {
        fail(errbuf, errlen,
             "%s: not a Smalltalk-2026 image (the Xerox format needs OM=bb)",
             path);
        fclose(f);
        return -1;
    }
    version = 0;
    if (read_u32(f, &version) != 0
     || (version != IMAGE_VERSION && version != IMAGE_VERSION_NO_LIFTS
      && version != IMAGE_VERSION_NO_CLOCK
      && version != IMAGE_VERSION_SEVEN_SLOTS)) {
        fail(errbuf, errlen, "%s: image version %u, expected %u", path,
             version, IMAGE_VERSION);
        fclose(f);
        return -1;
    }
    if (read_u32(f, &limit) != 0 || limit == 0) {
        fail(errbuf, errlen, "%s: bad object count", path);
        fclose(f);
        return -1;
    }
    {
        unsigned    slot;

        for (slot = 0; slot < ST_VM_STATE_SLOTS; ++slot) {
            uint64_t    value;

            if (version == IMAGE_VERSION_SEVEN_SLOTS
             && slot == ST_VM_HELD_PROCESSES) {
                st_om_vm_state[slot] = ST_OOP_INVALID;
                continue;
            }
            if (read_u64(f, &value) != 0) {
                fail(errbuf, errlen, "%s: truncated header", path);
                fclose(f);
                return -1;
            }
            st_om_vm_state[slot] = (st_oop) value;
        }
    }
    if (version >= IMAGE_VERSION_NO_LIFTS) {
        if (read_u64(f, &saved_ms) != 0 || read_u64(f, &saved_wall_ms) != 0) {
            fail(errbuf, errlen, "%s: truncated header", path);
            fclose(f);
            return -1;
        }
        has_clock = 1;
    }

    if (OM_init() != 0) {
        fail(errbuf, errlen, "cannot allocate the object table");
        fclose(f);
        return -1;
    }
    /*
     *  Object pointers in the file refer to table indices, so the table has
     *  to regain exactly its old shape -- including the gaps, which keep
     *  every stored pointer valid.
     *
     *  Through the object memory's own growth, which grows the COUNTS
     *  beside the table.  This loop used to be written out here and doubled
     *  st_om_table alone, leaving st_om_refcounts at the size OM_init gave
     *  it -- so an image with more than four million objects would have
     *  written past the end of the counts a few lines below.  Nothing could
     *  build such an image while the table had a fixed ceiling; now that it
     *  grows, the two limits are one variable and there is one function
     *  that moves it.
     *
     *  OM_load_table_to rather than OM_grow_table_to, which stops at the
     *  ceiling: the limit is a high-water mark, a handled OutOfMemory
     *  leaves it above the ceiling for good, and the snapshot of such an
     *  image was refused by the VM that had just written it (Bugs08 OM-2).
     *  Past even the reservation the image was written under a larger
     *  ceiling, and the message names the setting that moves it.
     */
    if (limit > OM_table_reservation()) {
        fail(errbuf, errlen,
             "%s: the image's object table reaches %u entries, past this"
             " run's ceiling of %u and its reserve; set ST_MAX_OBJECTS to"
             " %u or more", path, limit, st_om_table_max, limit);
        fclose(f);
        return -1;
    }
    if (!OM_load_table_to(limit)) {
        fail(errbuf, errlen, "cannot grow the object table to %u", limit);
        fclose(f);
        return -1;
    }
    st_om_table_limit = limit;

    for (index = 1; index < limit; ++index) {
        unsigned char   present;
        uint64_t        class_oop;
        uint32_t        size;
        uint32_t        flags;
        uint32_t        hash;
        om_header      *head;
        size_t          bytes;

        if (fread(&present, 1, 1, f) != 1) {
            fail(errbuf, errlen, "%s: truncated at object %u", path, index);
            fclose(f);
            return -1;
        }
        if (!present) {
            /*  A hole: keep a free header so the index stays reserved.  */
            head = (om_header *) calloc(1, sizeof *head);
            if (!head) {
                fail(errbuf, errlen, "out of memory");
                fclose(f);
                return -1;
            }
            head->flags = ST_FMT_FREE;
            OM_table_set(index, head);
            continue;
        }
        if (read_u64(f, &class_oop) != 0 || read_u32(f, &size) != 0
         || read_u32(f, &flags) != 0 || read_u32(f, &hash) != 0) {
            fail(errbuf, errlen, "%s: truncated at object %u", path, index);
            fclose(f);
            return -1;
        }
        bytes = body_bytes(flags, size);
        head  = (om_header *) calloc(1, sizeof *head + bytes);
        if (!head) {
            fail(errbuf, errlen, "out of memory at object %u", index);
            fclose(f);
            return -1;
        }
        head->class_oop = class_oop;
        head->size      = size;
        head->flags     = flags & ~ST_FMT_FREE;
        head->hash      = hash;
        /*  Counts live beside the table now; see om_mt.h.  */
        ST_store_relaxed(&st_om_refcounts[index], 0);
        ST_store_relaxed(&st_om_rises[index], 0);
        if (flags & ST_FMT_POINTERS) {
            uint32_t    i;

            for (i = 0; i < size; ++i) {
                uint64_t    value;

                if (read_u64(f, &value) != 0) {
                    fail(errbuf, errlen, "%s: truncated in object %u", path,
                         index);
                    free(head);
                    fclose(f);
                    return -1;
                }
                ((st_oop *) (head + 1))[i] = value;
            }
        }  else if (bytes && fread(head + 1, 1, bytes, f) != bytes) {
            fail(errbuf, errlen, "%s: truncated in object %u", path, index);
            free(head);
            fclose(f);
            return -1;
        }
        OM_table_set(index, head);
    }
    /*  The reserve's holders (Bugs11 OM-2; see IMAGE_VERSION).  */
    if (version >= IMAGE_VERSION) {
        uint32_t    i;

        if (read_u32(f, &holders) != 0) {
            fail(errbuf, errlen, "%s: truncated after the objects", path);
            fclose(f);
            return -1;
        }
        if (holders > IMAGE_RESERVE_HOLDERS) {
            fail(errbuf, errlen, "%s: %u reserve holders, more than %u",
                 path, holders, (unsigned) IMAGE_RESERVE_HOLDERS);
            fclose(f);
            return -1;
        }
        for (i = 0; i < holders; ++i)
            if (read_u64(f, &holder_process[i]) != 0
             || read_u64(f, &holder_context[i]) != 0
             || read_u32(f, &holder_silent[i]) != 0) {
                fail(errbuf, errlen, "%s: truncated after the objects",
                     path);
                fclose(f);
                return -1;
            }
    }
    fclose(f);

    /*
     *  Before the collector, which is the first thing that would follow a
     *  pointer -- see check_image.  A refused image leaves the table as it
     *  is; the caller exits, and a test that loads another calls OM_init
     *  through this function again.
     */
    {
        uint32_t    max_hash;

        if (check_image(path, limit, errbuf, errlen, &max_hash) != 0)
            return -1;
        OM_continue_identity_hashes_after(max_hash);
    }

    /*
     *  The Blue Book loader's st_om_image_object_words and _ot_words were
     *  set here to the table's entry count and zero, figures in units the
     *  64-bit file does not have, and -census printed them as words; they
     *  are gone from this memory, whose census counts its table itself
     *  (Bugs10 FILES-16).
     */

    /*
     *  Counts were not stored.  One collection rebuilds them all from
     *  reachability, and reclaims anything the writer left unreferenced.
     *
     *  The live totals are not counts and are not rebuilt by it: they are
     *  kept by the allocator and the sweep, and the loop above put every
     *  object in the table without going through either.  Count them here,
     *  before the collection, or the first sweep decrements from zero and
     *  the GC log spends the rest of the run reporting four billion live
     *  objects (Bugs4 MEM-4).
     */
    OM_recount_live();
    /*
     *  And every hole onto the free chain, or none of them is ever handed
     *  out -- see OM_rebuild_free_chain (Bugs5 OM-8, found alongside).
     */
    OM_rebuild_free_chain();
    /*
     *  And the reserve lifted again for each process the run that wrote
     *  the file had lifted it for (Bugs11 OM-2), once the image is known
     *  to be whole and before the collection, which keeps a holder its
     *  walk reaches and drops one it does not (reserve_prune), and
     *  re-arms the reserve at once if the image fits under this run's
     *  ceiling.
     */
    {
        uint32_t    i;

        for (i = 0; i < holders; ++i)
            (void) OM_reserve_lift_loaded((st_oop) holder_process[i],
                                          (st_oop) holder_context[i],
                                          (int) holder_silent[i]);
    }
    OM_collect();
    /*
     *  Last, once the image is known to be whole: a load that fails leaves
     *  the clock as it was (Bugs10 SCHED-10; see ST_time_ms_wide).
     */
    if (has_clock)
        ST_time_ms_continue((int64_t) saved_ms, (int64_t) saved_wall_ms);
    return 0;
}
