/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The 64-bit object memory.  See om_mt.h for the design and the reasoning
 *  behind keeping an object table.
 */

#include "om_mt.h"
#include "finalize.h"
#include "worker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

st_atomic_ptr  *st_om_table;
st_atomic_uint *st_om_refcounts;
st_atomic_uint *st_om_rises;
uint32_t         st_om_table_size;
uint32_t         st_om_table_max = ST_OM_MAX_OBJECTS_CEILING;

/*
 *  How many entries the two arrays have ADDRESS SPACE for: reserved once,
 *  by OM_init, and never moved until OM_shutdown gives it back.
 *  st_om_table_size is how much of it is committed and in use.
 *
 *  Bugs07 OM-8.  The arrays used to be calloc'd at the starting size and
 *  realloc'd each time the table doubled, at a safepoint -- which parks
 *  every WORKER and nothing else.  The delay timer and the network I/O
 *  thread are not workers: on every delivery they read st_om_table (to
 *  ask OM_is_object) and add to st_om_refcounts (OM_increase_ref and
 *  OM_decrease_ref), so one that loaded the old pointer before the
 *  realloc and added after it wrote into a freed block -- or an unmapped
 *  one, where glibc moves a large block with mremap -- and an add that
 *  landed while realloc copied was lost, a Semaphore's count one short.
 *  With no workers the growth was not even at a safepoint.  Reserved
 *  whole and committed a piece at a time (ST_vm_reserve, ST_vm_commit),
 *  the arrays are where they were for the life of the memory, and a
 *  thread that indexes them while they grow indexes the same memory.
 */
static uint32_t     table_reserved;
static int          reserve_tables(void);  /*  with the reserve, below  */
static void         release_tables(void);

/*
 *  The ceiling, read once from the environment.
 *
 *  Called from OM_init rather than from a constructor so that a test can set
 *  it and re-init.  A value below TABLE_CEILING_FLOOR is the floor: a
 *  ceiling under what the bootstrap itself needs would fail one of its
 *  allocations, and the message would then be about a method rather than
 *  about the setting.  It was ignored, which put the sixty-four million
 *  default in its place -- asking for a TIGHTER ceiling than the floor gave
 *  the loosest there is -- and strtoul read `1e6' as 1 and `300000x' as
 *  300,000, with nothing said (Bugs08 DOCS-4).  A value under the floor is
 *  raised to it and one that is not a whole number is refused, each with
 *  a line saying what is used -- once, though a run inits the object
 *  memory more than once (-serve does it twice), and on the main thread
 *  before any worker exists.
 *
 *  The floor used to be the table's STARTING size, four million, and that
 *  was the wrong number.  A ceiling of one, two or three million was not
 *  refused, it was silently replaced by the sixty-four million default, so
 *  the run asked to stop early ran on to sixteen times the size it asked
 *  for: a runaway under ST_MAX_OBJECTS=1048576 was still allocating after a
 *  hundred seconds and 2.3 GB, and looked like a hang because nothing ever
 *  said OutOfMemory (Bugs5 OM-8, found alongside).  A ceiling below the
 *  starting size is perfectly meaningful -- OM_init starts the table at the
 *  ceiling instead -- so only a ceiling the bootstrap cannot fit under is
 *  ignored.  The booted image is about sixteen thousand objects; a quarter
 *  of a million is the collector's own threshold floor twice over.
 */
#define TABLE_CEILING_FLOOR (256u * 1024u)

/*
 *  A collection forced at every allocation of one class: ST_GC_AT_CLASS
 *  names the class's oop (32 is Message).  An oracle for the tests and
 *  for the next audit, not a tuning knob: an object held only in a C
 *  local across an allocation is freed by the collection that allocation
 *  runs, and this makes every such allocation run one, so a fault that
 *  takes a server minutes to reach by chance is reached on the first
 *  send.  Bugs6 OM-1 was found this way.  Zero, and one relaxed load on
 *  the allocation path, whenever it is unset.
 */
static st_oop   gc_at_class;

static void
read_forced_collection(void)
{
    const char *text = getenv("ST_GC_AT_CLASS");

    gc_at_class = 0;
    if (text && *text)
        gc_at_class = (st_oop) strtoull(text, NULL, 10);
}

static void
read_table_ceiling(void)
{
    static int          said;
    unsigned long long  wanted = 0;
    int                 kind = ST_env_number("ST_MAX_OBJECTS", UINT32_MAX,
                                             &wanted);

    st_om_table_max = ST_OM_MAX_OBJECTS_CEILING;
    if (kind < 0) {
        if (!said++)
            fprintf(stderr, "st2026: ST_MAX_OBJECTS=%s is not a whole number"
                            " of objects up to %lu; using %u\n",
                    getenv("ST_MAX_OBJECTS"), (unsigned long) UINT32_MAX,
                    st_om_table_max);
    } else if (kind > 0 && wanted < TABLE_CEILING_FLOOR) {
        st_om_table_max = TABLE_CEILING_FLOOR;
        if (!said++)
            fprintf(stderr, "st2026: ST_MAX_OBJECTS=%llu is below the floor"
                            " of %u objects; using %u\n",
                    wanted, TABLE_CEILING_FLOOR, st_om_table_max);
    } else if (kind > 0) {
        st_om_table_max = (uint32_t) wanted;
    }
}
st_atomic_uint   st_om_table_limit;

uint32_t     st_om_collections;
uint32_t     st_om_reclaimed;
uint32_t     st_om_weak_cleared;
uint32_t     st_om_ephemerons_mourned;

static uint32_t     free_head;          /*  index chain through class_oop  */
static void         rebuild_free_chain(uint32_t limit);

/*
 *  The free entries at or past the ceiling, on a chain of their own that
 *  only a process holding a lift draws from (Bugs10 SIDE-38).
 *
 *  A lift is made from the top of what is in use, so a process told
 *  OutOfMemory runs its handler on fresh indices above the ceiling, and
 *  what the handler made is freed as it returns -- into the worker's
 *  magazine, onto the one chain at the next collection -- and from there
 *  every process took them.  The ceiling held only for fresh indices
 *  (table_alloc_locked) and was asked about what is alive only once a
 *  process had run its chain dry and collected, so a process near the
 *  ceiling that was not told used every entry the last handler had left
 *  above it before it was refused, and was told with what is alive past
 *  the ceiling by as many: its room was the ceiling plus whatever the
 *  handlers before it had made.  And whatever a handler kept, or its
 *  process made before the collection that let its lift go, held the
 *  limit up there, the next lift was made from that limit, and its
 *  handler's entries were added to the rest: SIDE-12's slide, a loop
 *  told once a trial and keeping an Array a trial, was told after 390,
 *  438, 481 ... 4,381 allocations where it is told after the 600 the
 *  table has left, what is alive at each telling rising past the
 *  ceiling of 1,048,576 by some fifty a trial (1,049,001, 1,049,054 ...)
 *  and the limit with it, until the 4,000-slot Array it filled overflowed
 *  -- in one image layout of two, by which collections the byte bound
 *  happened to make between the handler and the trial's next Array.  A
 *  server told once a request would have had its ceiling climb a
 *  handler's worth at a time until the sixteen lifts' room was spent.
 *
 *  So the room past the ceiling is the holders' however it comes back:
 *  an entry at or past it is released to this chain and not to a
 *  magazine, the sweep and a rebuild put it here, and table_alloc_locked
 *  hands it out only to a process reserve_held_here says holds a lift,
 *  after the chain below the ceiling and before a fresh index.  A
 *  process that holds none has the entries below the ceiling and nothing
 *  else, as a fresh index past it was already refused it.
 *  `ceiling_index' is the ceiling the reserve is lifted from, which does
 *  not move once OM_init has set it: st_om_table_max leaves it only
 *  while a lift is held and comes back to it when the reserve is
 *  re-armed.
 */
static uint32_t     lifted_head;        /*  free entries past the ceiling  */
static uint32_t     ceiling_index;      /*  what the reserve is lifted from  */
static uint32_t     free_count;         /*  entries on free_head's chain  */
/*
 *  free_count is kept so that a magazine takes its share of a short
 *  chain and not all of it (Bugs10 SIDE-39; see the refill in
 *  instantiate_entry).
 */

/*  Onto the chain its index belongs on.  Under the table lock, or where
 *  nothing else is touching the table.  */
static void
chain_push(uint32_t index, om_header *head)
{
    if (index >= ceiling_index) {
        head->class_oop = lifted_head;
        lifted_head     = index;
    } else {
        head->class_oop = free_head;
        free_head       = index;
        ++free_count;
    }
}

/*
 *  When to collect.
 *
 *  Collection used to happen only when the table was completely full, so a
 *  program that allocates steadily ran the table to its four million entry
 *  ceiling before collecting once -- and then paid a pause proportional to
 *  four million, three times over, to find perhaps fifteen thousand live
 *  objects.  That is the whole of the hundred-millisecond safepoint.
 *
 *  Instead, collect when the table has to GROW past a bound set from the
 *  last collection's result.  Reusing a free entry never triggers one: the
 *  bound gates only fresh indices, so a program in a steady state, however
 *  much it allocates and drops, never collects at all.
 *
 *  The bound is set at the end of every collection to twice what
 *  survived, which is what keeps this from thrashing -- if the live set
 *  genuinely is large, the threshold moves up to meet it and the retry in
 *  instantiate() always succeeds.  Total collection work stays proportional
 *  to allocation, and each individual pause to the live set.  What
 *  survived is a count of objects alive, not the table's limit, which is
 *  only where the highest of them sits (Bugs08 OM-4; see
 *  collect_at_safepoint).
 */
/*
 *  The floor was measured, not guessed, on the benchmark's worst case at
 *  31 workers -- at the time, a mandelbrot kernel that was allocating a
 *  context per inner-loop iteration:
 *
 *       64k entries    458 ms stopped,  56 pauses, worst 23.6 ms
 *      128k entries    410 ms stopped, 135 pauses, worst 12.6 ms
 *        1M entries   1310 ms stopped,  27 pauses, worst 84.3 ms
 *
 *  Collecting less often loses on BOTH counts, which is worth knowing: the
 *  total is not the threshold-invariant O(allocations) the arithmetic
 *  predicts, because a table that fits in cache is swept several times
 *  faster per entry than one that does not.  A million entries is eight
 *  megabytes of table walked three times; a hundred and twenty-eight
 *  thousand is one megabyte, and stays resident.
 */
#define GC_THRESHOLD_FLOOR  (1u << 17)      /*  ~8x the booted image  */
#define GC_THRESHOLD_GROWTH 2u

static uint32_t     gc_threshold = GC_THRESHOLD_FLOOR;

/*
 *  And when to collect by BYTES (Bugs08 KERNA-14).
 *
 *  The bound above counts table entries and nothing else, so garbage made
 *  of a few LARGE objects never reached it.  Copying one 100,000-element
 *  Array again and again, one copy alive at a time, cost 0.76 MB a copy
 *  that waited for a collector that never came: 1,945 MB after 2,500
 *  copies, and then the kernel killed the process.  A server kept every
 *  request's body and reply until 131,072 more entries had been used,
 *  about 7,000 requests whatever they weighed, and 250 POSTs of 4 MB took
 *  it to its 2 GB ceiling (Bugs08 NET-1).  An object whose count falls to
 *  zero gives its bytes back at once; what waits for a collection is
 *  cyclic garbage -- a context and the blocks made in it, a parent and a
 *  child that name each other -- and whatever no count reached zero for.
 *
 *  So the rule the table follows is applied to bytes as well: collect when
 *  the bytes objects hold have grown, since the last collection, by as
 *  much as that collection found alive -- the heap may reach twice what
 *  survived -- and by at least the floor.  NET growth, made less what was
 *  freed by its count, so a program in a steady state still never
 *  collects: a context made and dropped adds and takes away the same
 *  bytes, and only memory that is kept, or left for the collector, moves
 *  the total.  (On a worker an object whose count falls to zero is freed
 *  by the epoch a few dozen retirements later.  Until then it is memory
 *  held and counted as such, which is noticed only when those objects are
 *  megabytes each, and then a collection is what frees them soonest.)
 *
 *  Kept per worker beside bytes_delta and published to bytes_grown a
 *  megabyte at a time, so the hottest path in the system adds no shared
 *  write -- the reason bytes_delta exists -- and the bound is seen within
 *  a megabyte a worker.  Looked at where an allocation begins, where
 *  nothing is held yet: the moment the calloc failure already collects.
 *
 *  The floor is 64 MB.  A booted image holds 4.8 MB in 38,700 objects and
 *  a collection of it takes 3 to 5 ms, so the floor is some thirteen
 *  times the image, as the table's is eight.  Measured on a loop whose
 *  garbage is all cycles -- `(1 to: 5) inject: 0 into: [...]' a million
 *  times, which the table's bound alone left at 683 MB resident -- floors
 *  of 16, 32, 64 and 128 MB made 40, 20, 10 and 6 collections, finished
 *  at 61 to 150 MB, and took the same time within the run's noise.  The
 *  copying loop above stays between 43 and 85 MB with this one.
 */
#define GC_BYTES_FLOOR      ((int64_t) 64 << 20)
#define GC_BYTES_CHUNK      ((int64_t) 1 << 20)

static st_atomic_i64    bytes_grown;
static st_atomic_i64    gc_bytes_threshold = GC_BYTES_FLOOR;

/*
 *  Guards the table's own bookkeeping -- the free chain, the used limit, and
 *  growth.  It is deliberately narrow: it is never held while an object's
 *  fields are released, because that release recurses back into
 *  OM_deallocate and would deadlock on a non-recursive lock.
 */
static st_mutex     table_lock;
static st_mutex     kept_lock;      /*  see kept_record (Bugs09 OM-2)  */
static int          table_lock_ready;
static uint32_t     live_objects;
static uint64_t     live_bytes;
static st_atomic_uint   next_hash;

#define TABLE_INITIAL   4096
#define FREE_END        0

/*
 *  ----------  Per-worker magazines  ----------
 *
 *  Every allocation and every release used to take one global mutex, and
 *  perf said what that costs once eight workers are sending: a third of all
 *  cycles in futex and spinlock machinery, IPC down from 3.37 to 1.05, and
 *  8.7 million context switches where one worker had 158.  The object being
 *  allocated was nearly always the same one -- 94% of everything was a
 *  MethodContext, because in Smalltalk a send IS an allocation.
 *
 *  So each worker keeps a small private stash of free table indices.
 *  Allocation pops from it and release pushes onto it, neither touching a
 *  lock; only refill and flush do, once per MAGAZINE_REFILL operations
 *  rather than once per operation.
 *
 *  Three things make this simpler than it looks:
 *
 *  An index in a magazine is an ordinary FREE table entry -- its header is
 *  still there, still flagged, merely unlinked from the global chain.  So
 *  nothing else in the system has to know magazines exist: OM_is_object
 *  still answers no, the sweep still skips it, and a stale pointer still
 *  finds the free flag rather than released memory.
 *
 *  Correctness does not depend on an index returning to the worker that
 *  handed it out.  A context can outlive its activation -- captured by
 *  thisContext, held as a closure's outerContext, unwound through by an
 *  exception -- and be released by another worker entirely.  It lands in
 *  whichever magazine is current.  These are caches, not ownership.
 *
 *  And a magazine only ever holds indices that were live once.  Growing the
 *  table is left to the locked path, so the "is this index below the
 *  published limit" question never arises here.
 *
 *  A caveat that cost a measurement to find, and that will matter the
 *  moment it stops being true: with a worker pool running, nothing reaches
 *  OM_deallocate at all.  OM_decrease_ref_object defers reclamation to the
 *  collector once WORKER_count() is non-zero, because a thread can hold an
 *  object pointer it has not counted and be about to dereference it.  So
 *  the release half of this -- and the body recycling below -- is live only
 *  on the single-threaded path today, and every context a worker drops is
 *  reclaimed by a stop-the-world sweep instead.  That, not this lock, is
 *  what keeps `intervals' from scaling.
 *
 *  Threads that are not workers -- the bootstrap, tests driving the VM
 *  directly -- take the global path.  They are single-threaded where it
 *  matters, so an uncontended mutex costs them nothing, and a magazine
 *  shared between them is the one place two threads could race on one.
 */
#define MAGAZINE_MAX        512
#define MAGAZINE_REFILL     256
/*
 *  How large a dead object's body a magazine keeps for reuse (Bugs6 OM-4).
 *
 *  Keeping the body is what makes recycling pay: contexts are 94% of what
 *  is allocated, come in two sizes well under a kilobyte, and a kept body
 *  is a malloc and a free not made.  But a kept body of any size is memory
 *  the process holds and nothing in the image refers to.  A five-megabyte
 *  String that died by its count kept five megabytes on the magazine until
 *  the entry was reused -- and reused by a 48-byte context, which then sat
 *  on those five megabytes for as long as it lived -- so a server that had
 *  once held a 500 MB burst stayed at 500 MB resident for the rest of its
 *  life, whatever it did afterwards, where the same program with no worker
 *  pool went straight back to where it started.  A page: every context and
 *  every small object recycles as before, and a body larger than that is
 *  given back to the allocator the moment its object dies, as the path
 *  without a magazine has always done.
 */
#define OM_RECYCLE_CAP      4096u

/*
 *  ----------  Epoch-based reclamation  ----------
 *
 *  Reference counting could not reclaim anything once a worker pool was
 *  running.  OM_decrease_ref_object ended with
 *
 *      if (WORKER_count() == 0)
 *          OM_deallocate(p);
 *
 *  and the reason was sound: a thread can hold an object pointer it never
 *  counted -- freshly loaded from a field, not yet pushed -- and be about
 *  to dereference it.  Freeing on a zero count pulls the body out from
 *  under it.  So every object a worker dropped waited for a stop-the-world
 *  sweep, which made the collector the ONLY reclamation mechanism and cost
 *  `intervals' its scaling: 800,056 contexts per run, two per element, all
 *  of them reclaimed with the world stopped.
 *
 *  What that argument actually needs is not a stopped world but a moment
 *  when the holder cannot still be holding.  Between two bytecodes a worker
 *  holds no uncounted pointer it will use later -- that is exactly the
 *  property the safepoint collector already depends on, since it frees
 *  everything unreachable from precise roots at a poll point.  So:
 *
 *      an object whose count reaches zero is RETIRED, not freed;
 *      each worker publishes the epoch it last saw at a bytecode boundary;
 *      the epoch advances when every worker has published the current one;
 *      a bucket retired two epochs ago is then nobody's to hold, and its
 *      objects are released into the retiring worker's own magazine.
 *
 *  The safety condition is therefore identical to the one the existing
 *  collector already relies on, which is the whole reason this is not a new
 *  hazard: if a worker could hold a raw pointer across a bytecode boundary
 *  and resurrect it, the stop-the-world sweep would already be wrong.
 *
 *  Three buckets, the classic arrangement.  Retire into epoch % 3; on
 *  reaching epoch g, bucket (g + 1) % 3 holds what was retired at g - 2,
 *  and every worker has been quiescent since.  A worker can never be more
 *  than one epoch behind, because advancing needs its publication.
 *
 *  Buckets are bounded.  Overflow is not an error: the object simply stays
 *  unreachable with a zero count and the next collection sweeps it, which
 *  is precisely the old behaviour.  Degrading into what we already had is
 *  the right failure mode for the delicate part of a memory manager.
 */
#define EPOCH_BUCKETS       3
#define PENDING_MAX         4096
#define EPOCH_TICKS         1024u   /*  bytecodes between publications  */
#define ADVANCE_SCAN_MIN    32      /*  do not scan the pool for nothing  */
/*
 *  ... unless what it holds is large (Bugs08 OM-14).  The minimum above
 *  counts objects, and 31 dropped 16 MB Strings are 31 objects as surely
 *  as 31 Points are: they stayed retired on that worker until it dropped
 *  more, or until the next collection.  So the bytes held in its buckets
 *  are counted beside the objects, and the advance is skipped only while
 *  both are small.  A megabyte: thirty-two of the small objects the count
 *  is meant for come to a few kilobytes, so the byte rule moves nothing
 *  for them and acts only on a handful of large ones.  See
 *  pending_bytes_now for why they are counted there and not in retire.
 */
#define ADVANCE_SCAN_BYTES  ((uint64_t) 1 << 20)

static st_atomic_uint   st_om_epoch;
static st_atomic_uint   worker_epoch[ST_MAX_WORKERS];
/*
 *  Set while a worker is out of the epoch altogether: asleep in the
 *  scheduler's idle loop or blocked in a native region, holding no pointer
 *  into the object memory and touching none.  See OM_epoch_quiesce.
 */
static st_atomic_int    worker_quiescent[ST_MAX_WORKERS];

typedef struct {
    uint32_t    n;
    uint32_t    pending_n[EPOCH_BUCKETS];
    uint32_t    pending[EPOCH_BUCKETS][PENDING_MAX];
    uint32_t    overflowed;
    /*
     *  live_objects and live_bytes are global and were kept exact under the
     *  lock.  Making them atomic would put an increment on one shared line
     *  in the hottest path in the system, which is the bug this file
     *  already fixed once for true and false.  Each worker keeps its own
     *  delta instead, and the collector folds them in at a safepoint.
     */
    int64_t     live_delta;
    int64_t     bytes_delta;
    /*  bytes_delta's part not yet published to bytes_grown (KERNA-14).  */
    int64_t     bytes_unflushed;
    /*
     *  Identity hashes, handed out in blocks.
     *
     *  Every allocation used to take one from a single global counter, so
     *  eight workers fought over one cache line thirty-two million times in
     *  a run whose whole point is that they do not fight.  A hash only has
     *  to be unique, never dense and never ordered, so a worker claims a
     *  block and spends it privately.
     */
    uint32_t    hash_next;
    uint32_t    hash_end;
    uint32_t    idx[MAGAZINE_MAX];
    /*
     *  The bytes the pending objects' bodies hold, by bucket, as far as
     *  pending_summed of them, which pending_bytes_now has added up
     *  (Bugs08 OM-14).
     */
    uint64_t    pending_bytes[EPOCH_BUCKETS];
    uint32_t    pending_summed[EPOCH_BUCKETS];
} om_magazine;

#define HASH_BLOCK  4096

static om_magazine  magazines[ST_MAX_WORKERS];

/*  The bytes an object's body holds, as live_bytes counts them.  */
static uint64_t
body_bytes(const om_header *head)
{
    return (head->flags & ST_FMT_POINTERS)
                ? (uint64_t) head->size * sizeof(st_oop)
                : ((head->flags & ST_FMT_WORDS)
                    ? (uint64_t) head->size * sizeof(uint16_t)
                    : head->size);
}

/*  A worker's change in bytes held, published a megabyte at a time.  */
static void
note_bytes(om_magazine *mag, int64_t delta)
{
    mag->bytes_delta     += delta;
    mag->bytes_unflushed += delta;
    if (mag->bytes_unflushed >= GC_BYTES_CHUNK
     || mag->bytes_unflushed <= -GC_BYTES_CHUNK) {
        ST_fetch_add_relaxed(&bytes_grown, mag->bytes_unflushed);
        mag->bytes_unflushed = 0;
    }
}

/*
 *  The next identity hash for this worker, from its own block.
 */
static uint32_t
next_identity_hash(om_magazine *mag)
{
    if (!mag)
        return (uint32_t) ST_fetch_add_relaxed(&next_hash, 1);
    if (mag->hash_next == mag->hash_end) {
        mag->hash_next = (uint32_t)
            ST_fetch_add_relaxed(&next_hash, HASH_BLOCK);
        mag->hash_end  = mag->hash_next + HASH_BLOCK;
    }
    return mag->hash_next++;
}

/*
 *  Carry the identity hashes on from past the highest one an image holds.
 *
 *  The counter restarts at one with the memory, and loading an image
 *  restarts the memory -- so every object made after a load took a hash
 *  the image's first objects already had.  While the hash was fourteen
 *  bits nothing could tell: sixteen thousand values over a bootstrapped
 *  image of a hundred and seventy thousand objects meant every value was
 *  shared a dozen times over anyway.  At thirty bits (Bugs3 B33) the
 *  loaded objects hold one dense run of values and the new ones would
 *  start a second run at one, colliding pairwise with the oldest objects
 *  in the image -- which are the kernel: the classes and selectors every
 *  identity collection holds.  The loader says where the image's run
 *  ends and the counter goes on from there.
 */
void
OM_continue_identity_hashes_after(uint32_t hash)
{
    if (hash != UINT32_MAX && (uint32_t) ST_load_relaxed(&next_hash) <= hash)
        ST_store_relaxed(&next_hash, hash + 1);
}

static om_magazine *
magazine_of(void)
{
    st_worker  *w = WORKER_self();

    if (!w || w->index >= ST_MAX_WORKERS)
        return NULL;
    return &magazines[w->index];
}

/*
 *  A free entry's body given back to the allocator, leaving the bare
 *  header the chain threads through and a stale pointer can still read a
 *  free flag from (Bugs6 OM-4).  `size' is a kept body's capacity and
 *  zero means none, which is what the reuse test in instantiate asks.
 */
static void
shrink_free_body(uint32_t index)
{
    om_header  *head = OM_table_get(index);
    om_header  *small;

    if (!head || head->size == 0)
        return;
    small = (om_header *) realloc(head, sizeof *head);
    if (!small)
        small = head;            /*  a shrink that fails keeps the body  */
    small->size = 0;
    OM_table_set(index, small);
}

/*
 *  Fold the per-worker deltas into the global counts and hand every
 *  magazine back.  Called by the collector, which runs with every worker
 *  parked, so reaching into their magazines is safe here and nowhere else.
 *
 *  The handing back has to happen, not merely help.  The sweep rebuilds the
 *  free chain by scanning the table for FREE entries, and an index sitting
 *  in a magazine is FREE.  Left there it would be handed out twice: once
 *  from the rebuilt chain and once from the magazine.  Zeroing the counts
 *  is all it takes, because the entries are already FREE in the table and
 *  the rebuild is about to find them.
 */
static void
magazines_drain(void)
{
    unsigned    i;

    for (i = 0; i < ST_MAX_WORKERS; ++i) {
        live_objects = (uint32_t) ((int64_t) live_objects
                                    + magazines[i].live_delta);
        live_bytes   = (uint64_t) ((int64_t) live_bytes
                                    + magazines[i].bytes_delta);
        magazines[i].live_delta  = 0;
        magazines[i].bytes_delta = 0;
        /*  And the part of it bytes_grown has not been told of (KERNA-14). */
        ST_fetch_add_relaxed(&bytes_grown, magazines[i].bytes_unflushed);
        magazines[i].bytes_unflushed = 0;
        /*
         *  Onto the global chain, not merely forgotten.  "The rebuild is
         *  about to find them" is true only when the collection moves the
         *  table's limit down -- that is the one case the sweep rebuilds
         *  the chain from the table.  With a live object at the top the
         *  limit stays put, the chain is kept as it was, and every index
         *  sitting in a magazine was FREE, on no chain and in no magazine:
         *  gone for the life of the run.  Up to a magazine's worth per
         *  worker per collection, and near a low ceiling, where every
         *  worker refills from the chain and collections come one after
         *  another, that is the table draining away entry by entry (Bugs5
         *  OM-8, found alongside, with OM_rebuild_free_chain's fault).  A
         *  magazine's entries are already FREE and are on no chain, so
         *  linking them is all it takes; a rebuild below starts again from
         *  the table and loses nothing by it.
         */
        {
            uint32_t    j;

            for (j = 0; j < magazines[i].n; ++j) {
                om_header  *f = OM_table_get(magazines[i].idx[j]);

                if (!f || !(f->flags & ST_FMT_FREE))
                    continue;
                /*
                 *  Without its body: an entry on the chain is nobody's
                 *  recycling, and its body was memory the image had let
                 *  go of (Bugs6 OM-4).
                 */
                shrink_free_body(magazines[i].idx[j]);
                f = OM_table_get(magazines[i].idx[j]);
                chain_push(magazines[i].idx[j], f);
            }
        }
        magazines[i].n           = 0;
        /*
         *  Retired-but-not-yet-released objects are simply unreachable
         *  with a zero count, which is exactly what the sweep about to run
         *  looks for.  Forgetting them here is what stops the sweep and a
         *  bucket from both freeing the same entry.
         */
        magazines[i].pending_n[0] = 0;
        magazines[i].pending_n[1] = 0;
        magazines[i].pending_n[2] = 0;
        memset(magazines[i].pending_bytes, 0,
               sizeof magazines[i].pending_bytes);
        memset(magazines[i].pending_summed, 0,
               sizeof magazines[i].pending_summed);
    }
}

/*
 *  Release everything in one bucket.  Called only by the worker that owns
 *  it, and only once the epoch says nobody can be looking.
 *
 *  OM_deallocate is what does the work: it drops the object's own
 *  references, which may retire its children in turn.  Those land in the
 *  bucket now being filled, never the one being emptied, so this does not
 *  re-enter itself.
 */
static void
bucket_release(om_magazine *mag, unsigned bucket)
{
    uint32_t    i;
    uint32_t    n = mag->pending_n[bucket];

    mag->pending_n[bucket] = 0;
    mag->pending_bytes[bucket]  = 0;
    mag->pending_summed[bucket] = 0;
    for (i = 0; i < n; ++i) {
        st_oop      p = (st_oop) mag->pending[bucket][i] << 1;
        om_header  *head = OM_table_get(mag->pending[bucket][i]);

        /*
         *  A collection between the retirement and now will have swept it
         *  already and left the entry FREE -- the buckets are dropped at a
         *  safepoint for exactly that reason, but a retirement can also
         *  race in just before one.  Either way, an entry that is already
         *  free is already reclaimed.
         */
        if (!head || (head->flags & ST_FMT_FREE))
            continue;
        /*
         *  Freed at the release of its last retirement, and no earlier.
         *
         *  An object dropped, stored again by a thread that still held it
         *  -- what the epoch is there to allow -- and dropped again is
         *  retired twice, into two buckets, maybe two workers' (Bugs08
         *  OM-17).  The first bucket freed it on its count, zero again by
         *  then, while the second drop's own two epochs had not passed: a
         *  thread holding it from that drop read a freed entry.  And the
         *  second bucket then freed whatever had taken the entry since, a
         *  new object whose count was still zero because nothing had
         *  stored it yet.  So each rise of the count from zero is counted
         *  (OM_increase_ref_object) and each release takes one back: an
         *  object is freed only by the release that takes the last, when
         *  every retirement has had its two epochs.  A release that leaves
         *  a rise standing was overtaken by a later store; an object whose
         *  count is above zero is alive; either way it is left, to a later
         *  release or to the collector.  An entry freed and reused cannot
         *  be reached here: every retirement of the old object was
         *  released before the last one freed it.
         */
        if (ST_fetch_sub_acq_rel(&st_om_rises[mag->pending[bucket][i]], 1) != 1)
            continue;
        if (ST_load_relaxed(OM_refcount_of(p)) != 0)
            continue;       /*  resurrected; leave it to the collector  */
        OM_deallocate(p);
    }
}

/*
 *  A zero count under threads: retire rather than free.
 */
static void
retire(st_oop p)
{
    om_magazine  *mag = magazine_of();
    unsigned      bucket;

    if (!mag) {
        /*  Not a worker: leave it for the collector, as before.  */
        return;
    }
    bucket = (unsigned) ST_load_relaxed(&st_om_epoch) % EPOCH_BUCKETS;
    if (mag->pending_n[bucket] >= PENDING_MAX) {
        mag->overflowed = 1;
        return;             /*  the sweep will get it  */
    }
    mag->pending[bucket][mag->pending_n[bucket]++] = (uint32_t) (p >> 1);
}

/*
 *  The bytes this worker's buckets hold, as far as anyone needs to know it
 *  (Bugs08 OM-14).  Counted here, at the epoch step, and not in retire,
 *  which runs for every object a worker drops: the number matters only
 *  when few objects are pending, so the drop pays nothing for it.  And
 *  only a bucket holding fewer than ADVANCE_SCAN_MIN is summed -- one
 *  that holds more has made its case by count -- and only the entries
 *  retired since the last look: at most 31 headers read per bucket for
 *  as long as it is filled.  An entry freed since it was retired (a
 *  resurrected object retired again elsewhere) counts nothing.
 */
static uint64_t
pending_bytes_now(om_magazine *mag)
{
    uint64_t    total = 0;
    unsigned    b;

    for (b = 0; b < EPOCH_BUCKETS; ++b) {
        if (mag->pending_n[b] < ADVANCE_SCAN_MIN) {
            uint32_t    i;

            for (i = mag->pending_summed[b]; i < mag->pending_n[b]; ++i) {
                om_header  *head = OM_table_get(mag->pending[b][i]);

                if (head && (head->flags & ST_FMT_FREE) == 0)
                    mag->pending_bytes[b] += body_bytes(head);
            }
            mag->pending_summed[b] = mag->pending_n[b];
        }
        total += mag->pending_bytes[b];
    }
    return total;
}

/*
 *  Publish where this worker is, reclaim what that makes safe, and advance
 *  the epoch if everyone else has caught up.  Called from the interpreter
 *  every EPOCH_TICKS bytecodes -- often enough that buckets stay small,
 *  rarely enough that walking the pool costs nothing measurable.
 */
void
OM_epoch_step(void)
{
    om_magazine  *mag = magazine_of();
    st_worker    *self = WORKER_self();
    unsigned      g;
    unsigned      i;
    unsigned      count;

    if (!mag || !self)
        return;
    g = (unsigned) ST_load_acquire(&st_om_epoch);
    if ((unsigned) ST_load_relaxed(&worker_epoch[self->index]) != g) {
        /*
         *  Entering epoch g.  Bucket (g + 1) % 3 was retired at g - 2 and
         *  every worker has published since; it is ours to release.
         */
        bucket_release(mag, (g + 1) % EPOCH_BUCKETS);
        ST_store_release(&worker_epoch[self->index], g);
    }

    /*
     *  Try to move the world on.  Cheap to skip when this worker has
     *  retired almost nothing, which is the case that would otherwise walk
     *  the pool on every tick for no benefit.
     */
    /*
     *  Or retired few objects that hold little.  The bytes are counted over
     *  all three buckets, not this epoch's alone: a large object retired at
     *  epoch g is released on entering g + 2, and the advance from g + 1
     *  has to be tried for it too, with nothing new retired since
     *  (Bugs08 OM-14).
     */
    if (mag->pending_n[g % EPOCH_BUCKETS] < ADVANCE_SCAN_MIN
     && pending_bytes_now(mag) < ADVANCE_SCAN_BYTES)
        return;
    /*
     *  Read again, sequentially consistent, so that this read and the
     *  quiescent flags read below are in the one total order that
     *  OM_epoch_resume's stores are in -- the order its argument rests on.
     *  Only on the way to scanning, so the every-tick path stays acquire.
     */
    if ((unsigned) ST_load_seq(&st_om_epoch) != g)
        return;
    count = WORKER_count();
    for (i = 0; i < count; ++i) {
        st_worker  *w = WORKER_at(i);

        if (!w || ST_load_relaxed(&w->exited))
            continue;       /*  gone, and not coming back to hold anything */
        /*
         *  Out of the epoch: asleep or in a native region, holding
         *  nothing, and bound to publish the current epoch before it
         *  touches anything again.  Waiting for its publication here is
         *  what turned reclamation off on every server -- most of the
         *  default 4 x CPU workers sit idle, never reach a bytecode
         *  boundary, and the epoch stood still for all of them (Bugs5
         *  OM-10).  Sequentially consistent, to pair with the stores in
         *  OM_epoch_resume; see there for why that order is the proof.
         */
        if (ST_load_seq(&worker_quiescent[i]))
            continue;
        if ((unsigned) ST_load_acquire(&worker_epoch[i]) != g)
            return;         /*  someone has not been quiescent yet  */
    }
    {
        unsigned    expected = g;

        (void) ST_cas_strong(&st_om_epoch, &expected, g + 1);
    }
}

/*
 *  Out of the epoch, and back in.
 *
 *  The epoch used to advance only when EVERY live worker had published it,
 *  and a worker publishes from the interpreter loop -- which an idle worker
 *  is not in.  It sleeps in SCHED_suspend_active's slices, or blocks in a
 *  database driver behind WORKER_enter_native, and on a server that is most
 *  of the pool most of the time: one busy worker among thirty-one idle
 *  ones retired into its buckets, overflowed them, and left everything to
 *  the stop-the-world collector.  `1 to: 3000000 do: [:i | x := Array
 *  with: i with: (Array new: 3)]' collected once on one worker and six
 *  times on two, eight or thirty-two, about 17% slower (Bugs5 OM-10).
 *
 *  A worker that is out holds nothing and touches nothing -- the idle loop
 *  marks only its sleep, not the signal drains between sleeps; a native
 *  region has made that promise already -- so the advance may pass it by.
 *
 *  What makes coming back safe is the order.  The flag is cleared FIRST,
 *  then the epoch is read and published, all sequentially consistent, and
 *  only then is the object memory touched.  An advancer that still saw the
 *  flag set read the epoch -- sequentially consistent too, just before its
 *  scan -- before this worker did, so this worker comes
 *  back at that epoch or a later one -- at worst one behind the advance,
 *  which is the ordinary state of any worker.  Every object it reaches from
 *  then on is live when it is reached, so it can only be retired at the
 *  epoch this worker published or later, and freeing it needs two more
 *  advances, both of which now wait for this worker's publication.
 *
 *  Its own buckets may have been left several epochs behind while it was
 *  out.  Everything in them was retired before it went out, which is at
 *  least as old as the bucket arithmetic assumes, so releasing them on the
 *  usual schedule -- one per epoch entered -- is still releasing late,
 *  never early.
 */
void
OM_epoch_quiesce(void)
{
    st_worker  *self = WORKER_self();

    if (!self || !magazine_of())
        return;
    ST_store_seq(&worker_quiescent[self->index], 1);
}

void
OM_epoch_resume(void)
{
    st_worker    *self = WORKER_self();
    om_magazine  *mag = magazine_of();
    unsigned      g;

    if (!self || !mag)
        return;
    ST_store_seq(&worker_quiescent[self->index], 0);
    g = (unsigned) ST_load_seq(&st_om_epoch);
    if ((unsigned) ST_load_relaxed(&worker_epoch[self->index]) != g) {
        bucket_release(mag, (g + 1) % EPOCH_BUCKETS);
        ST_store_seq(&worker_epoch[self->index], g);
    }
}

/*
 *  Take one index off the global free chain, leaving its header in place.
 *
 *  Deliberately NOT table_alloc_locked: that one also grows the table, and
 *  a magazine must never hold an index whose limit has not been published.
 *  When the chain is dry the caller falls back to the locked path, which
 *  knows how to grow and when to collect.
 */
static uint32_t
table_take_free_locked(void)
{
    uint32_t    index;

    if (free_head == FREE_END)
        return 0;
    index = free_head;
    free_head = (uint32_t) OM_table_get(index)->class_oop;
    --free_count;
    return index;
}


/*  ----------  Lifecycle  ----------  */

int
OM_init(void)
{
    uint32_t    initial;

    OM_shutdown();
    /*
     *  The ceiling first, because it can now be below the starting size,
     *  and then the table starts at it: a table bigger than its own ceiling
     *  is entries the allocator must remember never to hand out, and a
     *  message that says the table "holds 4194304 of at most 1048576".
     */
    read_table_ceiling();
    read_forced_collection();
    /*
     *  The whole range first, as address space, and then the starting
     *  size of it made usable.  Neither costs memory: the reservation is
     *  PROT_NONE (MEM_RESERVE on Windows), and a committed page arrives
     *  zeroed when it is first written.  The counts sit beside the table
     *  rather than inside the objects, four bytes an object against the
     *  forty that padding the header to a cache line would have cost.
     */
    if (reserve_tables() != 0)
        return -1;
    initial = ST_OM_MAX_OBJECTS < st_om_table_max
                ? ST_OM_MAX_OBJECTS : st_om_table_max;
    if (initial > table_reserved)
        initial = table_reserved;
    /*
     *  (void *) said out loud, here and below.
     *
     *  st_om_table and st_om_refcounts point at _Atomic objects, and C
     *  will not quietly drop a qualifier on the way to void * -- the
     *  conversion is a constraint violation and a compiler is entitled to
     *  say so.  gcc does not; MSVC answers C4090, "different '_Atomic'
     *  qualifiers", once per call.  Nothing is wrong: the port layer wants
     *  the memory, not the objects in it.  But "the object memory of a
     *  threaded system discards an _Atomic qualifier" is not a line anyone
     *  should learn to scroll past, so the cast makes it deliberate.
     *  memset((void *) worker_epoch, ...) below already did.
     */
    if (ST_vm_commit((void *) st_om_table,
                     (size_t) initial * sizeof *st_om_table) != 0
     || ST_vm_commit((void *) st_om_refcounts,
                     (size_t) initial * sizeof *st_om_refcounts) != 0
     || ST_vm_commit((void *) st_om_rises,
                     (size_t) initial * sizeof *st_om_rises) != 0) {
        release_tables();
        return -1;
    }
    st_om_table_size  = initial;
    /*
     *  Index 0 is never handed out: object pointer 0 means "invalid", and
     *  index 1 is nil, whose pointer is 2.
     */
    if (!table_lock_ready) {
        if (ST_mutex_init(&table_lock) != 0
         || ST_mutex_init(&kept_lock) != 0)
            return -1;
        table_lock_ready = 1;
    }
    ST_store_seq(&st_om_table_limit, 1);
    free_head         = FREE_END;
    lifted_head       = FREE_END;
    free_count        = 0;
    ceiling_index     = st_om_table_max;
    gc_threshold      = GC_THRESHOLD_FLOOR;
    ST_store_relaxed(&bytes_grown, 0);
    ST_store_relaxed(&gc_bytes_threshold, GC_BYTES_FLOOR);
    memset(magazines, 0, sizeof magazines);
    memset((void *) worker_epoch, 0, sizeof worker_epoch);
    memset((void *) worker_quiescent, 0, sizeof worker_quiescent);
    ST_store_seq(&st_om_epoch, 0);
    live_objects      = 0;
    live_bytes        = 0;
    OM_mourn_reset();
    ST_store_seq(&next_hash, 1);
    return 0;
}

static void reserve_reset(void);           /*  with the reserve, below  */
static void collector_arrays_free(void);   /*  with the collector, below  */

void
OM_shutdown(void)
{
    uint32_t    i;

    if (st_om_table) {
        uint32_t    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);

        for (i = 0; i < limit; ++i)
            free(OM_table_get(i));
    }
    release_tables();
    st_om_table_size  = 0;
    collector_arrays_free();
    reserve_reset();
    ST_store_seq(&st_om_table_limit, 0);
    free_head         = FREE_END;
    lifted_head       = FREE_END;
    free_count        = 0;
    memset(magazines, 0, sizeof magazines);
    live_objects      = 0;
    live_bytes        = 0;
    OM_mourn_reset();
}

int
OM_is_object(st_oop p)
{
    uint32_t    index;

    if (p == ST_OOP_INVALID || (p & 1))
        return 0;
    /*
     *  Acquire, to pair with the release in table_alloc: seeing an index
     *  below the limit must also mean seeing the header stored there.
     *
     *  And compared at FULL width, before the value is narrowed to a table
     *  index.  This used to read `index = (uint32_t) (p >> 1)' and compare
     *  the narrowed value against the limit, while every accessor that
     *  follows a yes from here -- OM_head, OM_refcount_of -- indexes with
     *  the whole 64-bit value.  So an oop with anything in its upper
     *  thirty-two bits and a plausible index in its lower ones was "an
     *  object" to this guard and a wild pointer to the next line: one byte
     *  flipped in the high half of a pointer field in an image file passed
     *  the loader, passed this, and took the collector down in mark_visit
     *  (Bugs3 B58).  Narrowing after the comparison makes the guard and
     *  the accessors agree about what an oop is.
     */
    if ((p >> 1) >= (st_oop) (uint32_t) ST_load_acquire(&st_om_table_limit))
        return 0;
    index = (uint32_t) (p >> 1);
    if (index == 0)
        return 0;
    {
        om_header  *head = OM_table_get(index);

        if (!head)
            return 0;
        return (head->flags & ST_FMT_FREE) == 0;
    }
}

/*  ----------  Allocation  ----------  */

/*  ----------  Growing the table  ----------  */

/*
 *  Both arrays, together, and the counts FIRST.
 *
 *  The order is the whole of the failure handling.  If the counts grow and
 *  the table then cannot, the counts are merely larger than they need to
 *  be, which costs memory and breaks nothing; the reverse would leave a
 *  table whose upper entries have no count behind them, which is the fault
 *  this function exists to make impossible.
 *
 *  Growing is committing more of the reservation, in place (Bugs07 OM-8):
 *  neither array moves, and the new entries are pages never written
 *  before, so they read as zero -- an empty slot and a zero count --
 *  without being cleared, and cost nothing until an entry is used.
 */
static int
grow_tables_within(uint32_t entries, uint32_t cap)
{
    uint32_t        size = st_om_table_size;

    if (entries <= size)
        return 1;
    if (entries > cap || entries > table_reserved)
        return 0;
    while (size < entries) {
        if (size > UINT32_MAX / 2u) {
            size = entries;
            break;
        }
        size *= 2u;
    }
    /*
     *  Doubling overshoots, and the overshoot must not cross the ceiling:
     *  growing to 8,388,608 under a ceiling of 6,000,000 left the allocator
     *  handing out entries past the limit it was asked to stop at, and
     *  OM_oops_left subtracting a larger number from a smaller one.
     */
    if (size > cap)
        size = cap;
    if (size > table_reserved)
        size = table_reserved;
    if (ST_vm_commit((void *) st_om_refcounts,
                     (size_t) size * sizeof *st_om_refcounts) != 0)
        return 0;
    if (ST_vm_commit((void *) st_om_rises,
                     (size_t) size * sizeof *st_om_rises) != 0)
        return 0;
    if (ST_vm_commit((void *) st_om_table,
                     (size_t) size * sizeof *st_om_table) != 0)
        return 0;
    st_om_table_size = size;
    return 1;
}

static int
grow_tables_to(uint32_t entries)
{
    return grow_tables_within(entries, st_om_table_max);
}

/*
 *  The loader's growth: to the limit the image was written with, which may
 *  be past the ceiling, and leaving the ceiling where it is.
 *
 *  A limit above the ceiling is an ordinary resting state of a running
 *  image (Bugs07 OM-2): a process told OutOfMemory runs its handler in
 *  the lifted region, what the handler keeps -- a log line, a session --
 *  sits above the ceiling, and the reserve is re-armed by what is ALIVE
 *  however high the last survivor is.  A snapshot writes that limit.
 *  Grown through OM_grow_table_to, which stops at the ceiling, the image
 *  the VM had just written was refused at the next start by the same VM
 *  with the same settings -- `cannot grow the object table to 1048667'
 *  under ST_MAX_OBJECTS=1048576 for an image of 38,700 objects (Bugs08
 *  OM-2).  The writer's table could never reach past the reservation,
 *  the ceiling and every lift above it, so up to there the loaded image
 *  is in exactly the state the writer was in: the free entries below the
 *  ceiling handed out as ever, those past it kept for a process holding a
 *  lift (Bugs10 SIDE-38; see lifted_head), a fresh one past it refused, and
 *  the next process out of room lifted from the limit
 *  (OM_release_table_reserve).  Past the reservation the file was written
 *  under a larger ceiling, and the loader says so.  Before any worker.
 */
int
OM_load_table_to(uint32_t entries)
{
    if (entries > table_reserved)
        return 0;
    return grow_tables_within(entries, entries > st_om_table_max
                                         ? entries : st_om_table_max);
}

uint32_t
OM_table_reservation(void)
{
    return table_reserved;
}

static uint32_t     grow_wanted;

static uint32_t
grow_at_safepoint(void *user)
{
    (void) user;
    return (uint32_t) grow_tables_to(grow_wanted);
}

/*
 *  A last handful of entries, released once, so that the image can raise an
 *  error about being out of room.
 *
 *  Signalling costs objects -- an Exception, its message text, the contexts
 *  the handler search walks through -- and the moment it is needed is the
 *  moment there are none.  So the ceiling is lifted by a reserve, ONCE, and
 *  the interpreter then sends #outOfMemory; a handler that unwinds gives the
 *  frames back, the collector reclaims them, and the reserve is re-armed
 *  below the ceiling it was lifted from.  A program that ignores the error
 *  and allocates on hits the raised ceiling with the reserve already spent,
 *  and that is the end of it -- which is the point: the rope is finite.
 *
 *  Sixty-four thousand entries is far more than a signal needs and far less
 *  than a runaway can hide in.
 */
#define OM_TABLE_RESERVE    (64u * 1024u)

/*
 *  One reserve PER PROCESS that reaches the ceiling, not one for the image
 *  (Bugs6 OM-5).  Released once for everyone, the first process to run
 *  out took it, and every other process -- allocating from the same 64K
 *  while that one's handler was still unwinding -- reached the raised
 *  ceiling with nothing left to release and stopped the image, although
 *  each of them handled OutOfMemory: four requests allocating heavily at
 *  the same moment, every one of them inside `on: OutOfMemory do:', and
 *  the server died.  So the ceiling is lifted once for each process that
 *  reaches it, and the processes are remembered: a process that ignores
 *  its error and allocates on finds itself on the list and is refused,
 *  which is the finite rope as before, and a process that was never told
 *  gets a reserve of its own.  Bounded, since the table is finite: more
 *  than OM_RESERVE_LIFTS processes out of room at once is the image out
 *  of room, and the ceiling is never lifted further than that many
 *  reserves above the one the first was lifted from.
 *  Under the table lock, which is the lock the ceiling is read under.
 *
 *  Bugs07 OM-2: what a holder IS, and when it stops being one.
 *
 *  A holder was a bare process oop, counted by nothing and walked by
 *  nothing, and it stayed on the list until every lift came back
 *  together -- which needed nothing alive above the first ceiling.  Both
 *  halves failed a server that handles OutOfMemory one request at a
 *  time.  A request process that handled its error and finished was
 *  freed, its entry was handed to the next Process forked -- a dead
 *  Process body is exactly the size a new one needs -- and that process,
 *  asking for a lift, found "itself" on the list: refused, and the image
 *  stopped at the third runaway.  And anything kept after a runaway (a
 *  session, a cached String) was allocated from the lifted region, which
 *  kept the limit above the first ceiling and so every lift spent for
 *  good: the seventeenth handled runaway stopped the image with the table
 *  sixteen reserves larger than its ceiling.
 *
 *  So a holder is now the process AND the context it asked from -- the
 *  frame whose send could not be made, which is where #outOfMemory was
 *  sent and where its answer goes -- and it holds the reserve exactly as
 *  long as that frame is still on the process's stack: its handler is
 *  running, or it was resumed into the frame that failed.  Once the
 *  stack has unwound past it, by a handler's return, or the process has
 *  ended, the rope is the process's own again.  Each collection asks
 *  (reserve_prune, through the interpreter's reserve_judge, at the
 *  safepoint between the walk and the sweep), and an unreachable process
 *  or frame is dropped by the collection that finds it unreachable,
 *  before the sweep can free the entry -- so no entry can be reused while
 *  it is still on the list.  Between collections the list holds a count
 *  on both, which keeps a count reaching zero (with no workers running,
 *  freed on the spot) from freeing them under it; the walk does not visit
 *  the list, so the list alone keeps neither alive through a collection.
 *
 *  And the lifted region belongs to the holders.  A process that is not
 *  one, needing an index past the ceiling, collects first
 *  (table_alloc_locked): the runaway that has just unwound has left the
 *  table full of garbage that only a collection turns back into free
 *  entries, and what is allocated before that collection lands at the
 *  top of the table -- above the ceiling, where one survivor holds the
 *  limit up for as long as it lives.  Collected first, it lands low.  If
 *  what is alive after that collection still fills the table to the
 *  ceiling, the process is out of room, is refused, and is told -- with a
 *  reserve of its own, as before -- whatever the collection happened to
 *  put back on the free chain (Bugs08 OM-1; see instantiate).
 *
 *  And every lift ends when a collection finds what is alive back under
 *  the ceiling, whatever frames are still on the holders' stacks (Bugs08
 *  OM-1; see OM_rearm_table_reserve).
 */
#define OM_RESERVE_LIFTS    16

/*
 *  The address space for both arrays: the ceiling and every lift above it
 *  that OM_release_table_reserve can make, which is all the table can ever
 *  reach (Bugs07 OM-8; see table_reserved).  Twelve bytes of address
 *  space per entry -- under a gigabyte at the default ceiling -- and no
 *  memory.  Where the platform will not give that much (a ulimit on
 *  address space), half as much is asked for, down to the starting size,
 *  and the ceiling comes down with it, leaving the lifts their room above
 *  it: a ceiling the arrays could not reach would refuse an allocation
 *  without the OutOfMemory a ceiling is there to give.
 */
static void
release_tables(void)
{
    ST_vm_release((void *) st_om_table,
                  (size_t) table_reserved * sizeof *st_om_table);
    ST_vm_release((void *) st_om_refcounts,
                  (size_t) table_reserved * sizeof *st_om_refcounts);
    ST_vm_release((void *) st_om_rises,
                  (size_t) table_reserved * sizeof *st_om_rises);
    st_om_table     = NULL;
    st_om_refcounts = NULL;
    st_om_rises     = NULL;
    table_reserved  = 0;
}

/*
 *  And one reserve more past the lifts' room, for a process the reserve
 *  cannot lift that is finishing an unwind block or a library lock's
 *  section (finish_lift_locked, Bugs11 OM-3).
 */
#define OM_FINISH_RESERVE   OM_TABLE_RESERVE
#define OM_FINISH_LIFTS     16

static int
reserve_tables(void)
{
    uint64_t    lifts = (uint64_t) OM_RESERVE_LIFTS * OM_TABLE_RESERVE
                      + OM_FINISH_RESERVE;
    uint64_t    want  = (uint64_t) st_om_table_max + lifts;
    uint32_t    least = ST_OM_MAX_OBJECTS < st_om_table_max
                          ? ST_OM_MAX_OBJECTS : st_om_table_max;

    if (want > UINT32_MAX)
        want = UINT32_MAX;
    for (;;) {
        table_reserved  = (uint32_t) want;
        st_om_table     = (st_atomic_ptr *) ST_vm_reserve(
                              (size_t) want * sizeof *st_om_table);
        st_om_refcounts = (st_atomic_uint *) ST_vm_reserve(
                              (size_t) want * sizeof *st_om_refcounts);
        st_om_rises     = (st_atomic_uint *) ST_vm_reserve(
                              (size_t) want * sizeof *st_om_rises);
        if (st_om_table && st_om_refcounts && st_om_rises)
            break;
        release_tables();
        if (want <= least)
            return -1;
        want /= 2;
        if (want < least)
            want = least;
    }
    if ((uint64_t) st_om_table_max + lifts > table_reserved)
        st_om_table_max = table_reserved > lifts + least
                            ? (uint32_t) (table_reserved - lifts)
                            : table_reserved;
    return 0;
}

/*
 *  `silent' is a lift given without telling (see cleanup_lift_locked): the
 *  process was running an unwind block or a section of a library lock --
 *  Delay's timer queue, LibraryLocks' -- `context' is the frame running
 *  it, and nobody has told it anything, so its rope is not spent.
 */
typedef struct {
    st_oop      process;
    st_oop      context;
    int         silent;
    int         spent;      /*  past its rope: finish_lift_locked's  */
} reserve_holder;

static uint32_t         reserve_lifts;      /*  holders on the list  */
static int              reserve_raised;     /*  st_om_table_max is lifted  */
static uint32_t         reserve_ceiling;    /*  what it is lifted from  */
static reserve_holder   reserve_holders[OM_RESERVE_LIFTS];

/*
 *  The processes finishing an unwind block or a library lock's section on
 *  a finishing lift, and the frame each is finishing (Bugs11 OM-3; see
 *  finish_lift_locked).  Counted while listed, pruned and re-armed with
 *  the holders.
 */
typedef struct {
    st_oop      process;
    st_oop      frame;
} finish_holder;

static uint32_t         finish_lifts;
static finish_holder    finish_holders[OM_FINISH_LIFTS];
static om_reserve_judge reserve_judge;
static int              was_marked(st_oop p);   /*  with the collector  */
static st_oop         (*reserve_current)(void);
static st_oop         (*cleanup_frame)(void);
static int            (*cleanup_running)(st_oop context);
static om_stack_walker  stack_walk;
static void             kept_clear(void);
static st_atomic_int    kept_on;

void
OM_set_reserve_hooks(om_reserve_judge judge, st_oop (*current)(void))
{
    reserve_judge   = judge;
    reserve_current = current;
}

/*  The frames of a process's stack, for kept_unheld_rounds.  */
ST_COLD void
OM_set_stack_hook(om_stack_walker walk)
{
    stack_walk = walk;
}

void
OM_set_cleanup_hooks(st_oop (*frame)(void), int (*running)(st_oop context))
{
    cleanup_frame   = frame;
    cleanup_running = running;
}

static void
reserve_reset(void)
{
    reserve_lifts  = 0;
    reserve_raised = 0;
    memset(reserve_holders, 0, sizeof reserve_holders);
    finish_lifts   = 0;
    memset(finish_holders, 0, sizeof finish_holders);
    ST_store_relaxed(&kept_on, 0);
    kept_clear();               /*  single-threaded: start and shutdown  */
}

/*
 *  Whether the running process holds a lift.  Under the table lock.
 *
 *  A silent one only while its unwind block is still running: the frame
 *  is looked for on the running stack, here and not only by the next
 *  collection as a told holder's is.  The process is not inside a handler
 *  that will let go of what it allocates; past the block it is back in
 *  the program that was out of room, and as a holder it would take fresh
 *  entries above the ceiling until that collection, where whatever it
 *  kept holds the limit up and the next lift is made from there (Bugs10
 *  OM-3's end, a lift at a time).  So once the block is done it is any
 *  other process past the ceiling: it collects first, and is judged and
 *  told as the program it is (cleanup_lift_locked).
 */
static int
reserve_held_here(void)
{
    st_oop      process = reserve_current ? reserve_current() : ST_NIL;
    uint32_t    i;

    for (i = 0; i < reserve_lifts; ++i)
        if (reserve_holders[i].process == process) {
            if (reserve_holders[i].spent)
                break;          /*  holds only what it is finishing  */
            return !reserve_holders[i].silent || !cleanup_running
                || cleanup_running(reserve_holders[i].context);
        }
    /*  Finishing, while the frame is still running (Bugs11 OM-3).  */
    for (i = 0; i < finish_lifts; ++i)
        if (finish_holders[i].process == process)
            return !cleanup_running
                || cleanup_running(finish_holders[i].frame);
    return 0;
}

/*
 *  What each process has kept since the reserve was raised (Bugs09 OM-2).
 *
 *  Once a lift is held, a process with none that needs room after a
 *  collection is one of two things, and reserve_full_here has to tell
 *  them apart.  A second runaway, filling the table beside the holder: it
 *  went round the loop Bugs08 OM-16 took from the first -- a collection
 *  freed what its own last allocations churned, the retry took one, and it
 *  was back -- 28 to 105 whole-table collections before one freed nothing
 *  at all and it was told.  Or a bystander that needs a handful of entries
 *  while the holder's handler finishes: the Delay's timing process, the
 *  process waiting to let the holder go.  Telling every process near the
 *  ceiling, as OM-16 tells the first, told the bystanders too, and Bugs07
 *  X-7's main process answered `ERR OutOfMemory'; nothing the table keeps
 *  -- what is alive, what a collection freed, how often one process asks
 *  -- tells the two apart, because both churn the same way.  What a
 *  process has KEPT does.  The runaway keeps what it allocates, and a
 *  bystander's allocations die.
 *
 *  So while the reserve is raised, each object allocated is written down
 *  against the process that made it -- the index and the identity hash,
 *  which tells the object at an index from whatever is given it after --
 *  and each collection, after its walk and before its sweep, strikes out
 *  what the walk did not reach (kept_prune).  What is left, `verified', is
 *  what the process has allocated since the reserve was raised that is
 *  alive now.  Only then: an allocation costs one load of kept_on, and the
 *  lock and the list are paid while the table is full, which is when a
 *  handler's work is all there is to do.
 *
 *  A record holds at most kept_limit entries, twice the slack and a
 *  little: a process that churns past it between collections stops being
 *  written down until the next, and is undercounted, which only leaves it
 *  to the test at the ceiling exactly.  Thirty-two processes are written
 *  down at once; the thirty-third is not, with the same effect.  A record
 *  whose process the walk did not reach is let go.
 */
#define KEPT_RECORDS    32u
#define KEPT_FLOOR      64u

/*
 *  And a record is known by its process's identity hash as well as its
 *  oop (Bugs10 OM-4), as its entries are and as the reserve's holders
 *  are known by a count and a context (Bugs07 OM-2).  Nothing counts the
 *  process for its record: a request process that finishes while the
 *  reserve is raised is freed by its count, and the next fork is handed
 *  its entry, body and all -- and found the dead process's record by the
 *  oop, its `n' and `verified', and at the next collection kept_prune
 *  found the "process" marked and kept every entry of the dead one's
 *  still alive, as the new one's.  reserve_full_here could then tell a
 *  process just forked that it had filled the table, with what another
 *  had stored into a shared structure.  A record whose hash is not the
 *  process's is that dead one's, and is let go wherever it is found.
 */

/*
 *  And what a process keeps is judged over the collections it goes
 *  through, not at one of them (Bugs10 OM-1).  `verified' against the
 *  room left is the right test for a runaway that keeps most of what it
 *  makes -- `b add: (Array new: 1)', told after 5 collections -- and the
 *  wrong one for a runaway that does any work for each object it keeps.
 *  Sorting, printing or copying before the add: makes hundreds of entries
 *  that die for each one kept; beside a holder the table is full of the
 *  holder's data, a collection frees only what the last round churned --
 *  about 150 entries at ST_MAX_OBJECTS=1048576, whatever the ceiling --
 *  and of those the runaway keeps a fraction of one: a String every four
 *  collections for `((1 to: 40) asOrderedCollection collect: [...])
 *  asArray size printString'.  `verified' climbed by that fraction a
 *  collection, under a working set of its own that rose and fell by a
 *  dozen, the room fell by the same fraction, and the two met when the
 *  runaway had eaten half of what had been free: 355 whole-table
 *  collections and 20 s in the audit, 321 to 350 here, 351 at a 4M
 *  ceiling; 21, and 46 to 52, for two lighter bodies (`n printString',
 *  and a Symbol made and printed).  At the default ceiling each of those
 *  collections stops every worker for seconds.
 *
 *  A count cannot tell that runaway from a bystander in a handful of
 *  collections: what it has kept by then is two or three objects, under a
 *  working set that comes and goes by more.  When the objects were made
 *  can.  What a bystander makes dies, in the collection after or the one
 *  after that, and what a runaway keeps stays, and goes on arriving.  So
 *  each entry is written down with the collection it was made after
 *  (`born'), and each walk counts, of the objects the process has made
 *  since its first refusal within the slack (`first_ask') that are alive
 *  and are not contexts, those that have lived through KEPT_AGE
 *  collections -- and counts them by the rounds they were made in, the
 *  stretch between two collections, not one by one (`rounds').  Within
 *  the slack, a process holding no lift is told once objects it made in
 *  KEPT_ROUNDS different rounds since it first needed room there have each
 *  outlived KEPT_AGE collections, if it is the one going round the loop
 *  -- it asked for at least one in KEPT_SHARE of the collections since
 *  that first refusal (`asks') -- (reserve_full_here).  The test above is
 *  kept beside it: a runaway that keeps everything meets it first.
 *
 *  Why each part.  KEPT_AGE: what a process makes is alive when the walk
 *  that finds it busy comes, and the transient bystanders Bugs09 OM-2 was
 *  made to spare -- the process that needs room while a holder's runaway
 *  outlives its handler by a collection, Bugs07 X-7's main process -- are
 *  within the slack for one collection or two; three, from a first
 *  refusal, is the least that passes them by.  Rounds, not a count: a
 *  burst of objects made together -- a fork's Process and closure, a
 *  Delay and its Semaphore -- is one round however many it holds, and a
 *  runaway's String, and the next one a few collections later, are two.
 *  A burst can straddle a collection, though, when the free chain runs
 *  dry every hundred and fifty entries: Bugs10 OM-3's probe, a process
 *  forking requests one at a time beside its own handled runaway's data,
 *  made a request's closure in one round and its Process in the next,
 *  held both while the request ran twelve collections, and was told at
 *  its next fork, outside any handler -- ERR OutOfMemory in four runs of
 *  five.  It asked for two of those collections; its request asked for
 *  the rest.  The share: a runaway asks for nearly every collection there
 *  is, since it is what empties the free chain, and a process that waits
 *  while others work asks for few, whatever it holds for them.
 *
 *  But asking is not the only thing a process that is not waiting does
 *  while a collection comes (Bugs10 SIDE-40).  A runaway whose turn forks
 *  a process -- SIDE-13's sweep: a fresh Promise or SharedQueue a turn, a
 *  fresh waiter forked on it, two yields, and an Array kept -- shares the
 *  turn's allocations with that waiter, and the waiter was the one the
 *  dry chain refused in 118 of the 192 collections of a trial: the loop
 *  asked for 74, its 137 rounds of kept Arrays never counted, and it was
 *  told only when what it kept met the room, 140 turns and 194
 *  whole-table collections on, in two trials of three -- 2,794
 *  collections and 107 s for the forty where its budget is 60, and the
 *  same cost at a 64M ceiling with collections of seconds.  What sets
 *  OM-3's forker apart is that it is WAITING: on its Semaphore through
 *  the ten collections its request asks for; the loop yields and is
 *  ready.  So a process is also counted as going round the loop if it was
 *  waiting on a Semaphore at fewer than one in KEPT_SHARE of the
 *  collections since its first refusal (`waits', kept_waiting), and a
 *  process that waits while others work is still spared, by what it was
 *  doing rather than by who happened to empty the chain.
 *
 *  Since its first refusal within the slack: what a process made before
 *  the table was full for it is not what is filling it, and OM-2's
 *  process -- told, and going on within the slack -- holds two objects
 *  made between its tell and that refusal for the whole of its ten
 *  seconds.  Not contexts: a process's frames are its stack, not what it
 *  keeps -- a request forked within the slack holds its own for as long
 *  as it runs, made at different rounds as it calls deeper -- and
 *  RecursionDepthExceeded and the ceiling are what bound a stack.  What a
 *  context's closures keep is not a context, and counts.  Nor what a
 *  frame on the stack holds in a slot, which is the computation in
 *  progress and not what the process keeps (kept_held): "nothing it
 *  makes outlives three collections" was said here of a process that
 *  keeps nothing, and is false wherever one turn of its work spans more
 *  than three collections of room (Bugs10 OM-1, the bystander told by
 *  position).
 *
 *  So the churning body is told after 8 or 9 collections (9 at a 4M
 *  ceiling), the two lighter ones after 5 or 6, the shape the test used
 *  after 5 as before, and a process that keeps nothing -- OM-2's loop,
 *  the churning body with nothing kept -- is never told.  What
 *  it costs is a process that holds objects of its own, made in different
 *  rounds, across three collections within the slack and would have let
 *  them go after: a loop collecting forty Strings while it makes 4,000
 *  entries of work, beside a handler's data that stays, used to crawl
 *  through each pass in about fifty collections and is told at each pass
 *  now.  Nothing tells the two apart that soon -- that loop keeps more,
 *  and sooner, than the runaway does -- and the runaway's hundreds of
 *  collections were the fault.
 */
#define KEPT_AGE        3u
#define KEPT_ROUNDS     2u
#define KEPT_SHARE      2u

typedef struct {
    st_oop      process;
    uint32_t    phash;          /*  its identity hash, as written down  */
    uint32_t   *idx;
    uint32_t   *hash;
    uint32_t   *born;           /*  the collection each was made after  */
    uint32_t    n;              /*  written down  */
    uint32_t    cap;            /*  room for, in idx, hash and born  */
    uint32_t    verified;       /*  of them, reached by the last walk  */
    uint32_t    first_ask;      /*  its first refusal within the slack  */
    uint32_t    last_ask;       /*  its latest  */
    uint32_t    asks;           /*  the collections it was refused after  */
    uint32_t    waits;          /*  those since, it was waiting at (SIDE-40)  */
    uint32_t    rounds;         /*  see above (Bugs10 OM-1)  */
} kept_record;

static uint32_t         kept_limit;
static kept_record      kept_records[KEPT_RECORDS];
static uint32_t         ceiling_slack(uint32_t ceiling);
static st_atomic_uint   collections_run;    /*  with the collector, below  */

static void
kept_clear(void)
{
    uint32_t    i;

    for (i = 0; i < KEPT_RECORDS; ++i) {
        free(kept_records[i].idx);
        free(kept_records[i].hash);
        free(kept_records[i].born);
    }
    memset(kept_records, 0, sizeof kept_records);
}

/*  As the reserve is raised, from empty records.  Under the table lock.  */
static void
kept_start_locked(void)
{
    ST_mutex_lock(&kept_lock);
    kept_clear();
    kept_limit = 2u * ceiling_slack(reserve_ceiling) + 4096u;
    ST_mutex_unlock(&kept_lock);
    ST_store_relaxed(&kept_on, 1);
}

/*  As the reserve is re-armed.  Under the table lock.  */
static void
kept_stop_locked(void)
{
    ST_store_relaxed(&kept_on, 0);
    ST_mutex_lock(&kept_lock);
    kept_clear();
    ST_mutex_unlock(&kept_lock);
}

/*  Let a record go.  Under kept_lock.  */
static void
kept_drop(kept_record *r)
{
    free(r->idx);
    free(r->hash);
    free(r->born);
    memset(r, 0, sizeof *r);
}

/*  The record of `process', made if `make' and there is room.  Under
 *  kept_lock.  */
static kept_record *
kept_record_of(st_oop process, int make)
{
    uint32_t    i;
    uint32_t    empty = KEPT_RECORDS;
    uint32_t    phash;

    if (!OM_is_object(process))
        return NULL;
    phash = OM_head(process)->hash;
    for (i = 0; i < KEPT_RECORDS; ++i) {
        kept_record    *r = &kept_records[i];

        if (r->process == process) {
            if (r->phash == phash)
                return r;
            kept_drop(r);       /*  a dead process's (Bugs10 OM-4)  */
        }
        if (empty == KEPT_RECORDS && r->process == ST_OOP_INVALID)
            empty = i;
    }
    if (!make || empty == KEPT_RECORDS)
        return NULL;
    kept_records[empty].process = process;
    kept_records[empty].phash   = phash;
    return &kept_records[empty];
}

/*  Write `p' down against the running process.  */
static void
note_kept(st_oop p)
{
    st_oop          process = reserve_current ? reserve_current() : ST_NIL;
    kept_record    *r;

    if (!OM_is_object(process))
        return;
    ST_mutex_lock(&kept_lock);
    if (ST_load_relaxed(&kept_on)
     && (r = kept_record_of(process, 1)) != NULL && r->n < kept_limit) {
        if (r->n == r->cap) {
            uint32_t    cap = r->cap ? r->cap * 2u : 256u;
            uint32_t   *idx;
            uint32_t   *hash;
            uint32_t   *born;

            if (cap > kept_limit)
                cap = kept_limit;
            idx = (uint32_t *) realloc(r->idx, cap * sizeof *idx);
            if (idx)
                r->idx = idx;
            hash = (uint32_t *) realloc(r->hash, cap * sizeof *hash);
            if (hash)
                r->hash = hash;
            born = (uint32_t *) realloc(r->born, cap * sizeof *born);
            if (born)
                r->born = born;
            if (idx && hash && born)
                r->cap = cap;
        }
        if (r->n < r->cap) {
            r->idx[r->n]  = (uint32_t) (p >> 1);
            r->hash[r->n] = OM_head(p)->hash;
            /*
             *  No collection can come between the allocation and this:
             *  the thread is a running worker, and a collection waits for
             *  it to park (Bugs10 OM-1).
             */
            r->born[r->n] = (uint32_t) ST_load_relaxed(&collections_run);
            ++r->n;
        }
    }
    ST_mutex_unlock(&kept_lock);
}

/*
 *  Forget what `process' has kept, as it is given a lift.  What it kept
 *  is what it was told for, and its handler is where it lets that go; but
 *  a handler that has returned leaves what it held alive, by the cycle
 *  between the exception and its signal context, until a later collection
 *  -- and counted after the lift was pruned, it told the process again
 *  for the same objects, outside any handler: Bugs07 X-7's main process,
 *  a second runaway, answered ERR OutOfMemory.  So the count starts again
 *  from the tell.  Under the table lock.
 */
static void
kept_forget_locked(st_oop process)
{
    kept_record    *r;

    ST_mutex_lock(&kept_lock);
    r = kept_record_of(process, 0);
    if (r) {
        r->n         = 0;
        r->verified  = 0;
        r->first_ask = 0;
        r->last_ask  = 0;
        r->asks      = 0;
        r->waits     = 0;
        r->rounds    = 0;
    }
    ST_mutex_unlock(&kept_lock);
}

/*
 *  What the running process has kept, as of the last walk, and in how
 *  many rounds what it has kept since its first refusal within the slack
 *  was made -- or none, if it has asked for fewer than one in KEPT_SHARE
 *  of the collections since (Bugs10 OM-1) and was waiting at one in
 *  KEPT_SHARE of them or more (Bugs10 SIDE-40).  Asked only within the slack,
 *  so the first time it is asked is that first refusal, and its number is
 *  written down -- with a record made for it if it has none, so that what
 *  it makes from here on is counted from here.  The collection that
 *  refused it has just run, and what is made after it is born at its
 *  number; a second refusal after the same collection is not counted
 *  twice.
 */
static uint32_t
kept_here(uint32_t *rounds)
{
    st_oop          process = reserve_current ? reserve_current() : ST_NIL;
    kept_record    *r;
    uint32_t        kept = 0;

    *rounds = 0;
    ST_mutex_lock(&kept_lock);
    if (ST_load_relaxed(&kept_on)
     && (r = kept_record_of(process, 1)) != NULL) {
        uint32_t    now = (uint32_t) ST_load_relaxed(&collections_run);

        kept = r->verified;
        if (r->first_ask == 0) {
            r->first_ask = now;
            r->asks      = 0;
            r->waits     = 0;
        }
        if (r->asks == 0 || r->last_ask != now) {
            r->last_ask = now;
            ++r->asks;
        }
        if ((uint64_t) r->asks * KEPT_SHARE
                >= (uint64_t) (now - r->first_ask) + 1u
         || (uint64_t) r->waits * KEPT_SHARE
                < (uint64_t) (now - r->first_ask) + 1u)
            *rounds = r->rounds;
    }
    ST_mutex_unlock(&kept_lock);
    return kept;
}

/*
 *  Whether `process' is waiting on a Semaphore -- a wait, a Mutex's or a
 *  Monitor's, a SharedQueue's, a Delay's, a socket's -- rather than
 *  running, ready to run or suspended (Bugs10 SIDE-40).  A Process's
 *  myList, its field 3 (st_sched.h), is the list it is on: a ready list
 *  is a LinkedList, and a wait puts it on the Semaphore's.  Subclasses of
 *  Semaphore count, their superclass chains walked (a class's field 0) no
 *  deeper than any image has them.  At the collector's safepoint.
 */
#define KEPT_MY_LIST        3u
#define KEPT_CLASS_DEPTH    16u

static int
kept_waiting(st_oop process)
{
    om_header  *h;
    st_oop      cls;
    uint32_t    depth;

    if (!OM_is_object(process))
        return 0;
    h = OM_head(process);
    if (!(h->flags & ST_FMT_POINTERS) || h->size <= KEPT_MY_LIST)
        return 0;
    cls = ST_oop_load(&((st_oop *) (h + 1))[KEPT_MY_LIST]);
    if (!OM_is_object(cls) || cls == ST_NIL)
        return 0;
    cls = OM_head(cls)->class_oop;
    for (depth = 0; depth < KEPT_CLASS_DEPTH; ++depth) {
        if (cls == ST_CLASS_SEMAPHORE)
            return 1;
        if (!OM_is_object(cls) || cls == ST_NIL)
            return 0;
        h = OM_head(cls);
        if (!(h->flags & ST_FMT_POINTERS) || h->size < 1)
            return 0;
        cls = ST_oop_load(&((st_oop *) (h + 1))[0]);
    }
    return 0;
}

/*  Whether `h' is a frame (Bugs10 OM-1: a stack is not what is kept).  */
static int
kept_is_context(const om_header *h)
{
    return h->class_oop == ST_CLASS_METHOD_CONTEXT
        || h->class_oop == ST_CLASS_BLOCK_CONTEXT;
}

/*
 *  What a process's frames hold is not what it keeps (Bugs10 OM-1, the
 *  bystander told by position).
 *
 *  The test of rounds counted an object once it had outlived KEPT_AGE
 *  collections, on the ground that what a bystander makes dies "in the
 *  collection after or the one after that".  That holds only while one
 *  unit of the bystander's work fits in a collection or two of room, and
 *  the room is not the bystander's to choose: it is what another's data
 *  leaves under the ceiling, which is wherever that data's runaway
 *  happened to be told.  bugs10_om1's bystander churns `[n := n + 1.
 *  ((1 to: 40) asOrderedCollection collect: [:i | i * n]) asArray size
 *  printString] on: OutOfMemory do: [...]' beside the data its own
 *  first runaway kept, and a turn of that loop takes six or seven
 *  hundred fresh entries.  Where the data left some 250 entries a
 *  collection, a turn's objects died within the age; where it left 187
 *  -- the same probe, its file's path a character longer or shorter,
 *  which moves every allocation after it -- a turn ran across three
 *  collections and four, and the two closures of the turn's own on:do:
 *  and its two OrderedCollections of forty, made in two rounds, were
 *  alive three collections on: told, `(A 3 true true )' to
 *  `(A 7 true true )' by hand at 6 of 25 lengths of the path a character
 *  apart, and in every full run of the suite, where the owner's decision
 *  on Bugs10 OM-2 says that a process that keeps nothing is not told.
 *  Nothing it held outlived the turn that made it.  The age could be
 *  made longer, but a smaller room -- 25 entries a collection at some
 *  lengths -- makes any age too short.
 *
 *  What a process keeps is what outlives the computation that made it,
 *  and what a computation is working on, its frames hold.  The turn's
 *  two closures are its on:do:'s receiver and argument; its first
 *  OrderedCollection is collect:'s receiver, handed on by the
 *  asOrderedCollection that made it and has returned; the second is
 *  asArray's in its turn.  The runaway's String is in its collection,
 *  and no frame holds it once the turn that printed it is over.  So a
 *  record whose rounds would tell is counted again, its process's stack
 *  walked (the stack hook, at the collector's safepoint, as reserve_judge
 *  is asked), and an object that a frame on it has in a slot --
 *  receiver, argument, temporary, a value on its stack -- is not counted,
 *  however long it lives (kept_unheld_rounds).
 *
 *  A slot, and not everything a frame on the stack has made since it
 *  began, which was tried first: a frame that never returns -- the
 *  runaway's repeat and whileTrue, made as it was refused before its
 *  loop began -- covered every String the runaway would ever keep, and
 *  at some lengths of the path bugs10_om1's three runaways were told
 *  after 22 to 643 collections, where its probe tells them after 5 to 8
 *  now.  Nor the round a frame was made in and the one after, tried
 *  second to cover what a frame makes as it begins and holds through
 *  something else -- a temporary vector, a stream's buffer: the loop's
 *  frames cover the round of Strings made as the loop begins, and
 *  everything of the bystander's turn is in a slot.  What a process
 *  holds through something other than its frames -- a collection it
 *  fills over several rounds, a cache, what a temporary vector holds --
 *  counts, which is what a runaway keeps, and the cost the owner
 *  accepted with Bugs10 OM-1 when it is a working set the process would
 *  have let go.
 *
 *  How many collections a turn spans is still the room's.  Beside data
 *  that leaves 25 entries a collection, a turn of the churning runaway
 *  spans 26 collections, and it is told after two turns, some sixty
 *  collections, where the old rule told it after 14 for its turn's own
 *  objects: before its first turn ends it has kept nothing that the
 *  bystander does not hold as well, and telling it sooner is telling the
 *  bystander.
 *
 *  What the walk finds past KEPT_HELD_MAX slots down is not looked at;
 *  less is covered then, which is the rule as it was.
 */
#define KEPT_HELD_MAX       8192u
#define KEPT_HELD_SLOTS     (2u * KEPT_HELD_MAX)    /*  a power of two  */

static uint32_t         kept_held_idx[KEPT_HELD_SLOTS];
static uint32_t         kept_held_gen[KEPT_HELD_SLOTS];
static uint32_t         kept_held_now;      /*  a slot is in use at this  */
static uint32_t         kept_held_n;

/*  Where `idx' is in the set, or the empty place it would go.  */
static uint32_t
kept_held_find(uint32_t idx)
{
    uint32_t    i = (idx * 2654435761u) & (KEPT_HELD_SLOTS - 1u);

    while (kept_held_gen[i] == kept_held_now && kept_held_idx[i] != idx)
        i = (i + 1u) & (KEPT_HELD_SLOTS - 1u);
    return i;
}

static int
kept_held_has(uint32_t idx)
{
    return kept_held_gen[kept_held_find(idx)] == kept_held_now;
}

/*  The stack hook's visitor: what a frame's slots hold, or stop.  */
ST_COLD static int
kept_held_visit(st_oop context, void *arg)
{
    om_header  *h = OM_is_object(context) ? OM_head(context) : NULL;
    st_oop     *slots;
    uint32_t    i;

    (void) arg;
    if (!h || !(h->flags & ST_FMT_POINTERS))
        return 0;
    slots = (st_oop *) (h + 1);
    for (i = 0; i < h->size; ++i) {
        st_oop      v = ST_oop_load(&slots[i]);
        uint32_t    at;

        if (!OM_is_object(v))
            continue;
        at = kept_held_find((uint32_t) (v >> 1));
        if (kept_held_gen[at] == kept_held_now)
            continue;
        if (kept_held_n >= KEPT_HELD_MAX)
            return 0;
        kept_held_gen[at] = kept_held_now;
        kept_held_idx[at] = (uint32_t) (v >> 1);
        ++kept_held_n;
    }
    return 1;
}

/*
 *  The set for `r', from its process's stack: answers whether there is
 *  one.  For kept_unheld_rounds, in kept_prune, under kept_lock, at the
 *  collector's safepoint, before anything is freed.
 */
static int
kept_held(const kept_record *r)
{
    if (!stack_walk || r->first_ask == 0)
        return 0;
    if (++kept_held_now == 0) {
        memset(kept_held_gen, 0, sizeof kept_held_gen);
        kept_held_now = 1;
    }
    kept_held_n = 0;
    stack_walk(r->process, kept_held_visit, NULL);
    return 1;
}

/*
 *  kept_prune's count of rounds again, for a record it has just counted
 *  and compacted -- every entry live -- leaving out what a frame on its
 *  process's stack holds.  Asked only of a record whose count would tell
 *  (KEPT_ROUNDS), so the stack is walked only then; and a function apart,
 *  cold, so that the collector's loop and the allocation path beside it
 *  are the code they were (st_port.h).
 */
ST_COLD static uint32_t
kept_unheld_rounds(const kept_record *r, uint32_t now)
{
    uint32_t    rounds = 0;
    uint32_t    last   = 0;
    uint32_t    j;

    if (!kept_held(r))
        return r->rounds;
    for (j = 0; j < r->n; ++j) {
        if (r->born[j] >= r->first_ask
         && now - r->born[j] >= KEPT_AGE
         && (rounds == 0 || r->born[j] != last)
         && !kept_is_context(OM_table_get(r->idx[j]))
         && !kept_held_has(r->idx[j])) {
            ++rounds;
            last = r->born[j];
        }
    }
    return rounds;
}

/*
 *  Strike out what the walk did not reach.  In a collection, after the
 *  walk and before the sweep, beside reserve_prune: nothing is freed yet,
 *  so every index written down still holds what it held.
 */
static void
kept_prune(void)
{
    uint32_t    i;
    uint32_t    j;
    uint32_t    k;
    uint32_t    now = (uint32_t) ST_load_relaxed(&collections_run);

    if (!ST_load_relaxed(&kept_on))
        return;
    ST_mutex_lock(&kept_lock);
    for (i = 0; i < KEPT_RECORDS; ++i) {
        kept_record    *r = &kept_records[i];
        om_header      *ph;

        if (r->process == ST_OOP_INVALID)
            continue;
        /*  Unreached, or reached as some later process (Bugs10 OM-4).  */
        ph = OM_table_get((uint32_t) (r->process >> 1));
        if (!was_marked(r->process) || !ph || ph->hash != r->phash) {
            kept_drop(r);
            continue;
        }
        /*  What it is doing as this collection comes (Bugs10 SIDE-40).  */
        if (r->first_ask != 0 && kept_waiting(r->process))
            ++r->waits;
        /*
         *  The rounds: entries are written down in the order they are
         *  made, so `born' only rises along the record, and a round is a
         *  run of equal births (Bugs10 OM-1, see KEPT_AGE).
         */
        {
            uint32_t    rounds = 0;
            uint32_t    last   = 0;

            for (j = k = 0; j < r->n; ++j) {
                om_header  *h;

                if (!was_marked((st_oop) r->idx[j] << 1))
                    continue;
                h = OM_table_get(r->idx[j]);
                if (!h || h->hash != r->hash[j])
                    continue;
                r->idx[k]  = r->idx[j];
                r->hash[k] = r->hash[j];
                r->born[k] = r->born[j];
                if (r->first_ask != 0 && r->born[k] >= r->first_ask
                 && now - r->born[k] >= KEPT_AGE
                 && (rounds == 0 || r->born[k] != last)
                 && !kept_is_context(h)) {
                    ++rounds;
                    last = r->born[k];
                }
                ++k;
            }
            r->n        = k;
            r->verified = k;
            r->rounds   = rounds;
            /*  Less what its frames hold (kept_unheld_rounds).  */
            if (rounds >= KEPT_ROUNDS)
                r->rounds = kept_unheld_rounds(r, now);
        }
    }
    ST_mutex_unlock(&kept_lock);
}

/*
 *  The lift itself, under the table lock: OM_release_table_reserve's for
 *  a process about to be told, cleanup_lift_locked's, `silent', for one
 *  running an unwind block, which is not told.
 *
 *  A process already on the list is refused -- its rope is spent --
 *  unless what it holds is a silent lift: it was never told, so its entry
 *  is lifted again, with a reserve above whatever it used, in the frame
 *  it is told in now, or the frame of the unwind block it runs now.  Told
 *  while its silent lift holds is an unwind block that ran away inside
 *  it, the one way an OutOfMemory still arrives inside one; the rest is a
 *  process whose block was done before the collection that would have
 *  dropped the entry.  The frame the entry named is handed back in
 *  `*drop' for the caller to let go of once the lock is released: with no
 *  workers a count that reaches zero frees on the spot, and freeing takes
 *  this lock.
 */
static int
reserve_lift_locked(st_oop process, st_oop context, int silent,
                    st_oop *drop)
{
    uint32_t        i;
    uint32_t        base;
    uint32_t        limit;
    uint64_t        from;
    uint64_t        cap;
    reserve_holder *again = NULL;

    *drop = ST_NIL;
    for (i = 0; i < reserve_lifts; ++i)
        if (reserve_holders[i].process == process) {
            if (!reserve_holders[i].silent)
                return 0;       /*  its rope is spent  */
            again = &reserve_holders[i];
            break;
        }
    if (!again && reserve_lifts >= OM_RESERVE_LIFTS)
        return 0;
    if (!reserve_raised)
        reserve_ceiling = st_om_table_max;
    /*
     *  From the top of what is in use, when that is above the ceiling:
     *  the reserve is room to signal in, and room starts at the limit.
     *  Lifting from the ceiling alone gave nothing at all to a process
     *  arriving while survivors held the limit above it (Bugs07 OM-2).
     *
     *  Otherwise from the ceiling plus a reserve for each lift still held,
     *  and not from the top of the last lift (Bugs10 OM-3).  A lift whose
     *  holder had gone -- its handler returned, reserve_prune dropped it --
     *  stayed in st_om_table_max until a re-arm, and the next process told
     *  was lifted 64K above it.  Re-arming wants what is alive a slack short
     *  of the ceiling once no lift is held (OM_rearm_table_reserve), and a
     *  runaway whose handler keeps what it built -- a cache, a session
     *  table -- leaves the table resting inside that slack for good: no
     *  re-arm ever came, every request told after it took the maximum up
     *  another reserve, and the sixteenth found the room above the ceiling
     *  spent and could not be told at all.  It was ended inside its own
     *  `on: OutOfMemory do:', its handler never run, with a million
     *  entries free; a server that answered each over-large request with
     *  an error answered fifteen and then dropped them.  The lifts that
     *  holders still have are what the room above the ceiling is for, and
     *  what is in use above it is the limit, so between them they say
     *  where the next reserve starts.
     */
    cap = (uint64_t) reserve_ceiling
        + (uint64_t) OM_RESERVE_LIFTS * OM_TABLE_RESERVE;
    if (cap > UINT32_MAX)
        cap = UINT32_MAX;
    from = (uint64_t) reserve_ceiling
         + (uint64_t) reserve_lifts * OM_TABLE_RESERVE;
    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);
    if (limit > from)
        from = limit;
    if (from + OM_TABLE_RESERVE > cap)
        return 0;
    base = (uint32_t) from;
    st_om_table_max = base + OM_TABLE_RESERVE;
    /*
     *  A silent lift leaves the process's kept record as it was: it was
     *  not told, so what it kept is still what it will be told for once
     *  the unwind block is done (Bugs09 OM-2's test, Bugs10 OM-1's).
     */
    if (!reserve_raised)
        kept_start_locked();
    else if (!silent)
        kept_forget_locked(process);
    reserve_raised  = 1;
    if (again) {
        *drop           = again->context;
        again->context  = context;
        again->silent   = silent;
        again->spent    = 0;
        OM_increase_ref(context);
        return 1;
    }
    reserve_holders[reserve_lifts].process = process;
    reserve_holders[reserve_lifts].context = context;
    reserve_holders[reserve_lifts].silent  = silent;
    reserve_holders[reserve_lifts].spent   = 0;
    ++reserve_lifts;
    OM_increase_ref(process);
    OM_increase_ref(context);
    return 1;
}

int
OM_release_table_reserve(st_oop process, st_oop context)
{
    st_oop  drop;
    int     lifted;

    ST_mutex_lock(&table_lock);
    lifted = reserve_lift_locked(process, context, 0, &drop);
    ST_mutex_unlock(&table_lock);
    if (OM_is_object(drop))
        OM_decrease_ref(drop);
    return lifted;
}

/*
 *  The holders, copied out for the image writer, which saves them after
 *  the objects (Bugs11 OM-2).  The list lives in C and nothing else
 *  carried it: OM_init on load starts with no lift, so a process saved
 *  inside its OutOfMemory handler -- told, its frame still on its stack,
 *  the table still at the ceiling -- was resumed holding nothing in a
 *  table that was full.  Its handler's first allocations were refused,
 *  it was told OutOfMemory again inside its own handler, where its on:do:
 *  is no longer active, and was ended (Bugs10 SIDE-16), while the run
 *  that wrote the file finished the same handler; a process waiting for
 *  it waited for good.  And with no lift held, every other process near
 *  the ceiling was no bystander to a holder's handler and was told at
 *  once (Bugs09 OM-2): the process the handler waits for was told
 *  OutOfMemory for a context of its own.
 *  As Bugs08 SCHED-6 carries the scheduler's holds,
 *  so this carries the reserve's.  Asked at the writer's safepoint, after
 *  the collection that pruned the list, so each is a process still inside
 *  the frame it was lifted in, and both are written with the image.
 */
uint32_t
OM_reserve_holders(st_oop *process, st_oop *context, int *silent,
                   uint32_t max)
{
    uint32_t    i;
    uint32_t    n = 0;

    ST_mutex_lock(&table_lock);
    for (i = 0; i < reserve_lifts && n < max; ++i, ++n) {
        process[n] = reserve_holders[i].process;
        context[n] = reserve_holders[i].context;
        silent[n]  = reserve_holders[i].silent;
    }
    ST_mutex_unlock(&table_lock);
    return n;
}

/*
 *  A holder an image file names, lifted again by the loader once the
 *  objects are in and before anything runs (Bugs11 OM-2): from this
 *  run's ceiling, as a lift is made at run time, so the process has the
 *  reserve a process told now would have, above what the image holds.  A
 *  run with a ceiling the image fits under is re-armed by the load's own
 *  collection (OM_rearm_table_reserve), and the lifts go with it, as they
 *  would have in the run that wrote the file.  What the file names is
 *  checked first, as the scheduler checks the holds it carries: a
 *  process is a pointer object with room for the four fields the judge
 *  and the scheduler read, and a frame a MethodContext or BlockContext;
 *  anything else -- which our own writer never writes -- is passed over.
 */
int
OM_reserve_lift_loaded(st_oop process, st_oop context, int silent)
{
    st_oop  drop;
    int     lifted;

    if (!OM_is_object(process) || !OM_pointer_bit(process)
     || OM_fetch_word_length(process) < 4
     || !OM_is_object(context)
     || (OM_fetch_class(context) != ST_CLASS_METHOD_CONTEXT
      && OM_fetch_class(context) != ST_CLASS_BLOCK_CONTEXT))
        return 0;
    ST_mutex_lock(&table_lock);
    lifted = reserve_lift_locked(process, context, silent ? 1 : 0, &drop);
    ST_mutex_unlock(&table_lock);
    if (OM_is_object(drop))
        OM_decrease_ref(drop);
    return lifted;
}

/*
 *  A lift for the running process, given without telling it, because it
 *  is running an unwind block -- the side find of Bugs10 OM-2 (the
 *  Symbols lock left held by an OutOfMemory).  Under the table lock, in
 *  place of a refusal; answers whether it lifted, and the allocation is
 *  then made from the lift as a told holder's is.
 *
 *  An unwind block is disarmed before it runs -- runUnwindBlock nils its
 *  frame's slot with a compare-and-swap, so that the block runs once
 *  however many paths pass through the frame (Bugs3 B18, Bugs6 KERNB-13)
 *  -- and everything between that and the block's last bytecode is
 *  sends, each of which allocates a context.  An OutOfMemory replaces the
 *  send it is told at: told there, the block was never run, or was left
 *  half run, and the handler's return unwound past a frame that was
 *  already disarmed.  Mutex>>critical: gives its lock back in an unwind
 *  block, `owner == me ifTrue: [self release]', and release gives the
 *  semaphore back in another, `[owner := nil] ensure: [semaphore signal]':
 *  a loop that interned Symbols and handled OutOfMemory, left within the
 *  slack of the ceiling by a handler that kept its runaway's data (Bugs10
 *  OM-2's state), was told inside hasReturnedFromCurtailedReceiver --
 *  runUnwindBlock's first send after the disarm -- for release's frame,
 *  with owner already nil and the semaphore not signalled, and the next
 *  asSymbol waited on the Symbols lock for ever: `every process is
 *  blocked'.  Told there for critical:'s own frame, release never ran,
 *  and the next intern: raised `Mutex is already held by this process'.
 *  Every lock in the library is given back this way -- Mutex, Monitor,
 *  Semaphore>>critical:, LibraryLocks' nine -- and so is every file an
 *  ensure: closes.
 *
 *  The same holds inside a section of Delay's timer queue, a frame of
 *  Delay class>>holdingAccessProtect: or holdingAccessProtectForSnapshot:
 *  thenGiveBack:, marked 196 (Bugs10 SIDE-11): told there, the process
 *  reached its handler holding AccessProtect, and a handler that waited
 *  on a Delay waited for good on the lock it held -- a Delay wait in a
 *  loop that kept an object a turn, the table filled to within 600
 *  entries of its ceiling, was told inside the section at 9 to 16
 *  trials of 40.  The frame put_off_frame in src/interp/interp.c answers is that
 *  one, and the lift is held, and let go, as for an unwind block.  And
 *  inside a section of LibraryLocks' locks, whose holding...: methods are
 *  marked 196 too (Bugs10 SIDE-20): told there, a handler that interned
 *  a Symbol or wrote a global took the same Mutex again and was refused
 *  as a re-entry -- 3 and 9 or 10 trials of 40 of sweeps that filled the
 *  table to within 600 entries of its ceiling.
 *
 *  So an unwind block is not told; it is given room, as a told process
 *  is, from a reserve held for as long as the frame running it is on the
 *  stack -- looked for at each refusal, not left to the next collection
 *  (reserve_held_here) -- and once the block is done the process is
 *  refused as before and told at the refusal that tells it, its kept
 *  record untouched by the lift.  The room is one reserve: an unwind
 *  block that runs away inside it is told after all
 *  (reserve_lift_locked).  Not a process that holds a lift of its own
 *  already: it has room, and one refused past its rope is past it
 *  whatever it is running.  Process>>terminate and signalException: let
 *  a process finish an unwind block it is running for the same reason
 *  (Process>>unwindBlockInProgressFrom:); this is the one error the VM
 *  raises at an allocation, and the depth ceiling does the same for the
 *  other (depth_stops_activation in src/interp/interp.c).
 *
 *  `*drop' is reserve_lift_locked's, for the caller to let go of once
 *  the table lock is released.
 */
static int  finish_lift_locked(st_oop process, st_oop frame, st_oop *drop);

static reserve_holder *
told_holder_locked(st_oop process)
{
    uint32_t    i;

    for (i = 0; i < reserve_lifts; ++i)
        if (reserve_holders[i].process == process)
            return reserve_holders[i].silent ? NULL : &reserve_holders[i];
    return NULL;
}

static int
cleanup_lift_locked(st_oop *drop)
{
    st_oop          process;
    st_oop          frame;
    reserve_holder *spent;

    *drop = ST_NIL;
    if (!cleanup_frame || !reserve_current)
        return 0;
    process = reserve_current();
    if (!OM_is_present(process))
        return 0;
    /*
     *  A told holder refused here is past its rope: its own lift is
     *  spent, the reserve will not lift it again, and the refusal ends it
     *  (Bugs11 OM-3; see finish_lift_locked).  Any other holder, silent
     *  and still inside its block, has room as before.
     */
    spent = told_holder_locked(process);
    if (!spent && reserve_held_here())
        return 0;
    frame = cleanup_frame();
    if (!OM_is_present(frame))
        return 0;
    if (!spent && reserve_lift_locked(process, frame, 1, drop))
        return 1;
    if (!finish_lift_locked(process, frame, drop))
        return 0;
    /*
     *  And the told holder holds nothing else from now on: the finishing
     *  room is everybody's limit, and a holder past its rope that kept its
     *  own hold on the table took it outside the frame as well, and every
     *  reserve after it, one section at a time, while every other process
     *  near the ceiling was told for want of it.
     */
    if (spent)
        spent->spent = 1;
    return 1;
}

/*
 *  A finishing lift (Bugs11 OM-3): room for a process the reserve cannot
 *  lift -- a told holder past its rope, or one the list or the room above
 *  the ceiling has no place for, the seventeenth -- to finish the unwind
 *  block or library lock's section it is refused in, after which it is
 *  refused, and so ended, outside it.
 *
 *  Refused inside the frame, such a process cannot be told (send
 *  out-of-memory finds no lift for it) and the interpreter ends it there,
 *  with no unwinding (abandon_active_process in src/interp/interp.c):
 *  inside a holding...: section the lock stayed owned by a process that
 *  would never run again and its Semaphore unsignalled, and every later
 *  critical: on it waited for good.  A process whose OutOfMemory handler
 *  went on filling a collection a hundred Arrays at a time inside
 *  `LibraryLocks holdingSymbols:' was ended inside the section in three
 *  runs of three, the Symbols lock owned by it -- every later intern of a
 *  new name in the image waited for ever.  The telling was put off out of
 *  such a frame (cleanup_lift_locked) but the ending was not, as the
 *  depth ceiling's was not (depth_stops_activation).
 *
 *  So the frame is let finish: the limit for everybody goes up to a
 *  reserve above the top of what is in use, within one reserve of address
 *  space kept past the lifts' room for this (OM_FINISH_RESERVE), and the
 *  process holds it while the frame is on its running stack
 *  (reserve_held_here), and a told holder nothing else (its `spent').
 *  Once a frame: a process refused again inside
 *  the frame it was lifted for is running away there -- the recursion is
 *  inside the section, not the section at the end of a step -- and is
 *  ended inside it as before; the depth ceiling does the same.  A frame
 *  it enters later is another section, and is let finish too: a process
 *  past its rope is refused at its first allocation outside one, and
 *  every step that has any allocation outside a section is ended there.
 *  Not for a silent holder still inside its own block: it has room, and
 *  run away inside it is told after all, as before.
 */
static int
finish_lift_locked(st_oop process, st_oop frame, st_oop *drop)
{
    uint32_t    i;
    uint32_t    limit;
    uint64_t    want;
    uint64_t    cap;
    finish_holder  *again = NULL;

    if (!reserve_raised)
        return 0;               /*  nobody is past a rope: no lift yet  */
    for (i = 0; i < finish_lifts; ++i)
        if (finish_holders[i].process == process) {
            if (finish_holders[i].frame == frame)
                return 0;       /*  run away inside the frame  */
            again = &finish_holders[i];
            break;
        }
    if (!again && finish_lifts >= OM_FINISH_LIFTS)
        return 0;
    cap = (uint64_t) reserve_ceiling
        + (uint64_t) OM_RESERVE_LIFTS * OM_TABLE_RESERVE + OM_FINISH_RESERVE;
    if (cap > table_reserved)
        cap = table_reserved;
    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);
    want  = (uint64_t) limit + OM_TABLE_RESERVE;
    if (want > cap)
        want = cap;
    if (want <= limit)
        return 0;
    if (want > st_om_table_max)
        st_om_table_max = (uint32_t) want;
    if (again) {
        *drop        = again->frame;
        again->frame = frame;
        OM_increase_ref(frame);
        return 1;
    }
    finish_holders[finish_lifts].process = process;
    finish_holders[finish_lifts].frame   = frame;
    ++finish_lifts;
    OM_increase_ref(process);
    OM_increase_ref(frame);
    return 1;
}

/*
 *  Drop the holders that no longer hold (Bugs07 OM-2; see above).  In a
 *  collection, after the walk and before the sweep: every count has just
 *  been rebuilt from the walk, which does not visit the list, so a holder
 *  kept is counted again here and a holder dropped has nothing to give
 *  back; and nothing has been freed yet, so an unreached process or frame
 *  is still what the list says it is.
 */
static void
reserve_prune(void)
{
    uint32_t    i;
    uint32_t    kept = 0;

    ST_mutex_lock(&table_lock);
    for (i = 0; i < reserve_lifts; ++i) {
        reserve_holder  h = reserve_holders[i];

        if (!was_marked(h.process) || !was_marked(h.context))
            continue;           /*  dying in this collection  */
        if (reserve_judge && !reserve_judge(h.process, h.context))
            continue;           /*  ended, or unwound past the frame  */
        OM_increase_ref(h.process);
        OM_increase_ref(h.context);
        reserve_holders[kept++] = h;
    }
    for (i = kept; i < reserve_lifts; ++i) {
        reserve_holders[i].process = ST_NIL;
        reserve_holders[i].context = ST_NIL;
    }
    reserve_lifts = kept;
    /*  And the finishing processes, by the same tests (Bugs11 OM-3).  */
    kept = 0;
    for (i = 0; i < finish_lifts; ++i) {
        finish_holder   h = finish_holders[i];

        if (!was_marked(h.process) || !was_marked(h.frame))
            continue;
        if (reserve_judge && !reserve_judge(h.process, h.frame))
            continue;
        OM_increase_ref(h.process);
        OM_increase_ref(h.frame);
        finish_holders[kept++] = h;
    }
    for (i = kept; i < finish_lifts; ++i) {
        finish_holders[i].process = ST_NIL;
        finish_holders[i].frame   = ST_NIL;
    }
    finish_lifts = kept;
    ST_mutex_unlock(&table_lock);
}

/*
 *  Re-arm once what is alive fits under the ceiling the reserve was lifted
 *  from, and let every lift go with it.  Called by the collector, after
 *  reserve_prune and the sweep.
 *
 *  It waited for no process to hold a lift as well, and a lift is held
 *  for as long as the frame it was given in is on the stack -- so a
 *  process told in a frame that never returns held one for ever: the
 *  Delay timing process, told at the on:do: of its pass, in
 *  runTimingLoopOn:, the loop it never leaves; a server's accept loop told
 *  at a send of its own.  The reserve was never re-armed again, every
 *  later process out of room was lifted from the top of the last lift,
 *  the sixteen lifts' worth of room above the ceiling ran out a few
 *  incidents later, and from then on a process out of room could not be
 *  told at all; and the timing process, still on the list, was refused
 *  its second tell -- its rope spent -- and ended, and every Delay with it
 *  (Bugs08 OM-1).  A lift is room to signal in while the table is full.
 *  Once a collection finds a whole reserve's worth of room under the
 *  ceiling -- what is alive at least OM_TABLE_RESERVE short of it -- the
 *  table is not full: a holder still in its handler has the free entries
 *  below the ceiling like everyone else, and is told again, with a lift of
 *  its own, only if the table fills again.  Not merely `under the
 *  ceiling', which is where the first runaway is told -- one entry short,
 *  the table holding every index up to it but one -- so that the
 *  collection its handler's first allocation asked for took its lift
 *  back, it was refused again, and told again, for ever.  A process that
 *  ignores the error and allocates on keeps what it allocates alive, so
 *  the table stays full, the lifts stay, and its rope is spent where it
 *  always was.  With no holder left, a slack's worth short of it
 *  (ceiling_slack), and not merely under it: re-armed, the table answers
 *  to ceiling_full_here, which tells the next process within the slack at
 *  its first collection -- and the holders go before what they kept does.
 *  A handler that has returned left its runaway held until a later
 *  collection -- by the runaway's own Process, whose suspendedContext
 *  still named the handler's frame it had parked in, and through it the
 *  exception and its signal context, for as long as the process ran on;
 *  each worker brings that field up to date as it parks for a collection
 *  now (Bugs10 SIDE-47) -- so the collection that found no holder found
 *  the runaway's array still alive, 84 entries under the ceiling, and
 *  re-armed: Bugs07 X-7's main process, a second runaway whose own
 *  handler had returned, needed a context, was told by ceiling_full_here
 *  outside any handler, and answered ERR OutOfMemory -- once in three
 *  runs after Bugs09 OM-2 began
 *  telling second runaways within the slack.  Left raised, the table
 *  answers to reserve_full_here, which tells a process near the ceiling
 *  only for what it has kept, until a collection finds the room.
 *
 *  What that leaves, said plainly (Bugs10 OM-2, closed by the owner's
 *  decision).  When what the runaway built is not transient -- its
 *  handler returns an error and the cache or session table it was filling
 *  stays -- no collection finds the room, and the reserve stays raised
 *  with no holder for as long as that data lives.  A process that keeps
 *  nothing itself and needs room then is a bystander: it is NOT told.  It
 *  holds no lift, so past the ceiling it collects first
 *  (table_alloc_locked); what is alive is still within the slack, and it
 *  has kept nothing, so reserve_full_here does not tell it; it takes
 *  what the collection gave back -- the garbage its own last allocations
 *  made, a couple of hundred entries whatever the ceiling -- and when its
 *  free chain runs dry it collects the whole table again.  In the audit's
 *  probe that is 233 whole-table collections in ten seconds and 1,865
 *  passes of a loop that makes 1,345,293 with room, never told; at the
 *  default ceiling each collection walks 64M entries.  Nothing in the
 *  object memory ends that state.  What ends it is the data being freed:
 *  the first collection after it goes finds the room and re-arms here.
 *  Re-arming after a second holderless collection would end it sooner --
 *  ceiling_full_here would tell every process within the slack at its
 *  first collection, and the bystander would know -- and was not done:
 *  the transient case this rule exists for is a bystander too, the
 *  process that needs room once both handlers have returned while the
 *  first runaway's array outlives its handler by a collection or two
 *  (bugs9_om2), and telling it is the ERR OutOfMemory that Bugs07 X-7's
 *  main process answered.  The owner chose sparing bystanders over
 *  telling them; a process that does keep what it makes there is told
 *  by reserve_full_here's two tests (Bugs09 OM-2, Bugs10 OM-1).
 *
 *  "Fits under" is a count of what is ALIVE.  The limit -- a high-water
 *  mark trimmed only of trailing free entries -- is not the question: one
 *  live object near the top holds it up however little is alive, and
 *  asking for nothing above the ceiling (Bugs5 OM-8's second fact) kept a
 *  server whose runaway was followed by one cached String lifted for the
 *  rest of its life (Bugs07 OM-2).  Re-armed with the limit still above
 *  the ceiling, the table hands out the free entries below the ceiling as
 *  ever, keeps those between it and the limit for the next holder, and
 *  refuses a fresh one, and the next process out of room is lifted from
 *  the limit (OM_release_table_reserve), so its reserve is whole.  Bugs5
 *  OM-8's first fact still holds for the re-arming: the test is what is
 *  alive, not where.  Where an entry is decides only who may have it:
 *  the entries past the ceiling went to everyone, and a process near it
 *  had every handler's leavings as room of its own (Bugs10 SIDE-38; see
 *  lifted_head).
 */
void
OM_rearm_table_reserve(void)
{
    uint32_t    i;

    ST_mutex_lock(&table_lock);
    if (reserve_raised && live_objects < reserve_ceiling
     && (uint64_t) live_objects
            + (reserve_lifts == 0 ? ceiling_slack(reserve_ceiling)
                                  : OM_TABLE_RESERVE)
          <= reserve_ceiling) {
        /*
         *  The list's counts go back.  Each holder still listed was
         *  reached by this collection's walk, which counted it, so none
         *  of these reaches zero here.
         */
        for (i = 0; i < reserve_lifts; ++i) {
            OM_decrease_ref(reserve_holders[i].process);
            OM_decrease_ref(reserve_holders[i].context);
            reserve_holders[i].process = ST_NIL;
            reserve_holders[i].context = ST_NIL;
        }
        reserve_lifts   = 0;
        for (i = 0; i < finish_lifts; ++i) {        /*  Bugs11 OM-3  */
            OM_decrease_ref(finish_holders[i].process);
            OM_decrease_ref(finish_holders[i].frame);
            finish_holders[i].process = ST_NIL;
            finish_holders[i].frame   = ST_NIL;
        }
        finish_lifts    = 0;
        st_om_table_max = reserve_ceiling;
        reserve_raised  = 0;
        kept_stop_locked();
    }
    ST_mutex_unlock(&table_lock);
}

int
OM_grow_table_to(uint32_t entries)
{
    if (entries <= st_om_table_size)
        return 1;
    if (entries > st_om_table_max)
        return 0;
    /*
     *  At a safepoint, though the arrays no longer move (Bugs07 OM-8):
     *  it is what lets two workers that both find the table full grow it
     *  one after the other, and what orders the new size before every
     *  worker's next read of it.  Nothing reading the table depends on it
     *  any more -- which is as well, because the delay timer and the
     *  network thread were never parked by it.
     */
    if (WORKER_count() > 0) {
        grow_wanted = entries;
        return (int) WORKER_at_safepoint(grow_at_safepoint, NULL);
    }
    return grow_tables_to(entries);
}

static uint32_t
table_alloc_locked(void)
{
    uint32_t    index;

    if (free_head != FREE_END) {
        index = free_head;
        /*  The free chain threads through the unused class field.  */
        free_head = (uint32_t) OM_table_get(index)->class_oop;
        --free_count;
        free(OM_table_get(index));
        OM_table_set(index, NULL);
        return index;
    }
    /*
     *  The room past the ceiling that has come back, before a fresh index,
     *  and only to a process holding a lift (Bugs10 SIDE-38; see
     *  lifted_head).
     */
    if (lifted_head != FREE_END && reserve_held_here()) {
        index = lifted_head;
        lifted_head = (uint32_t) OM_table_get(index)->class_oop;
        free(OM_table_get(index));
        OM_table_set(index, NULL);
        return index;
    }
    /*
     *  A fresh index.  The limit is NOT published here: the caller stores
     *  the header first and then releases it, so no reader can see an index
     *  in range before the entry behind it exists.
     */
    {
        uint32_t    next = (uint32_t) ST_load_relaxed(&st_om_table_limit);

        /*
         *  Answering 0 here means "collect and try again" -- instantiate()
         *  drops the table lock, collects, and retries once.  Crossing the
         *  threshold borrows that path rather than adding a second one.
         */
        /*
         *  And never at or past the ceiling, even where the table is bigger
         *  than it.  Released once, the reserve grows the table to ceiling
         *  + 64K; re-armed, the ceiling drops back but the table stays that
         *  size, and a test against the size alone let the next runaway
         *  eat the reserve's 64K before anything noticed -- so releasing it
         *  added nothing and #outOfMemory could not be sent: the second
         *  out-of-memory in an image stopped it (Bugs5 OM-8).
         */
        if (next >= gc_threshold || next >= st_om_table_size
         || next >= st_om_table_max)
            return 0;
        /*
         *  Past the ceiling the reserve was lifted from is the holders'
         *  room; anyone else collects first (Bugs07 OM-2, see
         *  OM_release_table_reserve).
         */
        if (reserve_raised && next >= reserve_ceiling && !reserve_held_here())
            return 0;
        return next;
    }
}

/*
 *  Whether this thread's last refused allocation was refused for want of a
 *  table entry -- the ceiling, not a bad argument and not malloc.  Read and
 *  cleared by OM_take_table_refused; see there.
 */
static _Thread_local int    table_refused;

int
OM_take_table_refused(void)
{
    int was = table_refused;

    table_refused = 0;
    return was;
}

/*
 *  How near a ceiling counts as at it: a 1,024th of it, and never under
 *  1,024 entries.  Why there is a slack at all is said at
 *  ceiling_full_here; why the test once a lift is held, reserve_full_here,
 *  takes it only for a process that has kept what fills it is said there
 *  (Bugs09 OM-2).
 */
static uint32_t
ceiling_slack(uint32_t ceiling)
{
    uint32_t    slack = ceiling / 1024u;

    return slack < 1024u ? 1024u : slack;
}

/*
 *  Whether the table is full for the running process, which holds no lift,
 *  while the reserve is raised: what is alive is at the ceiling the
 *  reserve was lifted from, by what is alive and not by where the free
 *  entries happen to be (Bugs08 OM-1); or it is within ceiling_slack of
 *  it and this process has itself kept, since the reserve was raised, at
 *  least as much as is left, and at least KEPT_FLOOR entries (Bugs09
 *  OM-2), or has kept, since it was first refused there, objects made in
 *  KEPT_ROUNDS different rounds that have each outlived KEPT_AGE
 *  collections, and asked for at least one in KEPT_SHARE of the
 *  collections since or was waiting at fewer than one in KEPT_SHARE of
 *  them (Bugs10 SIDE-40) (Bugs10 OM-1: the runaway that works for what it
 *  keeps keeps too little at a time for the first test to meet it, and
 *  met it after hundreds of collections; see KEPT_AGE).  Under the table
 *  lock, after a collection.
 *
 *  The slack alone was tried first, as ceiling_full_here takes it before
 *  any lift: a second process running away while the first sat in its
 *  OutOfMemory handler was told after a collection or two rather than the
 *  28 to 105 it made, each freeing what its own last allocations churned.
 *  And every bystander near the ceiling was told at its first collection
 *  as well -- the Delay's timing process, the process waiting to let the
 *  holder go -- and Bugs07 X-7's probe answered ERR OutOfMemory from its
 *  main process, which never reached its last statement.  Telling a
 *  process only after four such collections in a row stopped the pool
 *  once in twelve; bystanders make four in a row too.  What tells them
 *  apart is what each has kept (kept_record): the room left is what the
 *  runaway's kept allocations have not yet taken, and a bystander's
 *  allocations die -- what a timing pass or a reply to the holder keeps
 *  is a few dozen entries, under the floor.  A bystander that does keep
 *  that much is filling the table beside the holder, and is told, as it
 *  would be at the ceiling.  And what a runaway keeps outlives the
 *  collections that a bystander's allocations die in, which is the
 *  second test.
 *
 *  A process that keeps nothing is never told here, however long the
 *  table stays within the slack: left there by somebody else's data that
 *  stays alive, it collects the whole table each time its free chain runs
 *  dry, until that data is freed (Bugs10 OM-2, closed by the owner's
 *  decision; see OM_rearm_table_reserve).
 */
static int
reserve_full_here(void)
{
    uint32_t    room;
    uint32_t    kept;
    uint32_t    rounds;

    if (!reserve_raised || reserve_held_here())
        return 0;
    if (live_objects >= reserve_ceiling)
        return 1;
    room = reserve_ceiling - live_objects;
    if (room > ceiling_slack(reserve_ceiling))
        return 0;
    kept = kept_here(&rounds);
    return (kept >= KEPT_FLOOR && kept >= room) || rounds >= KEPT_ROUNDS;
}

/*
 *  The same question before any lift (Bugs08 OM-16).  OM-1's test asks it
 *  only once the reserve is raised, so the FIRST process to run the table
 *  up to the ceiling went round the old loop: a whole-table collection
 *  freed the few entries its own churn had used, the retry took one, and
 *  a handful of allocations later it was back -- twenty collections at
 *  ST_MAX_OBJECTS=1048576, each finding 258, 195, 144 ... 3, 0 entries
 *  free, before the table could not grow and it was told.  At the default
 *  64M-entry ceiling each of those stops every worker for seconds.
 *
 *  Before a lift what is alive cannot pass the ceiling, so "at the
 *  ceiling" is within a slack of it: a 1,024th of the ceiling, and never
 *  under 1,024 entries.  A collection that leaves less free than that
 *  buys fewer allocations than the next whole-table collection costs, and
 *  a program left there does little but collect; it is told now, as it
 *  would be at the end of that loop, and #outOfMemory gives it the first
 *  lift.  Only once the table has stopped growing: below the ceiling a
 *  full table grows instead.  Under the table lock, after a collection.
 */
static int
ceiling_full_here(void)
{
    return !reserve_raised && st_om_table_size >= st_om_table_max
        && (uint64_t) live_objects + ceiling_slack(st_om_table_max)
               >= st_om_table_max;
}

/*
 *  Whether what is alive is short of the ceiling -- the one the reserve
 *  was lifted from while it is raised -- by more than its slack: room
 *  that a collection made, and not the handful a collection at the
 *  ceiling turns over.  Under the table lock.  Asked by an allocation
 *  whose growth was refused after somebody else's collection (Bugs10
 *  SIDE-48; see instantiate_entry).
 */
static int
room_after_collection(void)
{
    uint32_t    ceiling = reserve_raised ? reserve_ceiling : st_om_table_max;

    return (uint64_t) live_objects + ceiling_slack(ceiling) < ceiling;
}

/*
 *  The byte bound, set from what is alive now: at the end of a collection,
 *  and after an image is loaded.  Every worker is parked or there are none.
 */
static void
bytes_bound_from_survivors(void)
{
    int64_t     bound = (int64_t) live_bytes
                      * (int64_t) (GC_THRESHOLD_GROWTH - 1);

    if (bound < GC_BYTES_FLOOR)
        bound = GC_BYTES_FLOOR;
    ST_store_relaxed(&gc_bytes_threshold, bound);
    ST_store_relaxed(&bytes_grown, 0);
}

/*
 *  A collection for the byte bound, once however many ask.
 *
 *  Every worker that allocates past the bound asks, and each OM_collect is
 *  a whole collection, run one after another (Bugs08 OM-5): eight workers
 *  crossing it together would collect eight times, seven of them for
 *  nothing.  So
 *  the bound is looked at again with the world stopped, and a collection
 *  somebody else has just made -- which set bytes_grown back to zero -- is
 *  not made again.  Never asked for while a safepoint is pending: that is
 *  either another thread's, which is about to park this one anyway, or
 *  this thread's own, running something at a safepoint that allocates,
 *  and a safepoint cannot be requested from inside one.
 */
static uint32_t collect_at_safepoint(void *unused);

static uint32_t
collect_if_bytes_due(void *unused)
{
    (void) unused;
    if (ST_load_relaxed(&bytes_grown) < ST_load_relaxed(&gc_bytes_threshold))
        return 0;
    return collect_at_safepoint(NULL);
}

static void
collect_for_bytes(void)
{
    if (WORKER_poll_needed())
        return;
    (void) WORKER_at_safepoint(collect_if_bytes_due, NULL);
    OM_mourn_wake();
}

/*
 *  A collection for a refused allocation, once however many are refused
 *  together (Bugs08 OM-5).
 *
 *  When the free chain runs dry at the threshold, every worker whose
 *  magazine empties in the next few microseconds finds the same dry chain,
 *  and each asked for a whole collection of its own; the safepoint served
 *  them one after another, and each, on getting it, walked the whole table
 *  to free the handful of objects made since the one before had released
 *  -- eight allocating processes on eight workers ran 28 to 35 collections
 *  of which 22 to 30 freed fewer than a thousand objects, stopping the
 *  world four times as long as the productive ones needed.  So the caller
 *  says which collection it had seen when it was refused, and with the
 *  world stopped a collection somebody else has made since is not made
 *  again: the caller retries its allocation either way, which is what the
 *  code after it always did.  The count is read where the refusal was
 *  found, and no collection can finish between the two -- the refused
 *  thread is a running worker, and a safepoint waits for it to park.
 *  Smalltalk garbageCollect, the image writer and the test oracle collect
 *  unconditionally, through OM_collect.
 */
static st_atomic_uint   collections_run;    /*  st_om_collections, shared  */

static uint32_t
collect_unless_since(void *user)
{
    uint32_t    seen = *(const uint32_t *) user;

    if ((uint32_t) ST_load_relaxed(&collections_run) != seen)
        return 0;
    return collect_at_safepoint(NULL);
}

static void
collect_unless_collected(uint32_t seen)
{
    (void) WORKER_at_safepoint(collect_unless_since, &seen);
    OM_mourn_wake();
}

static st_oop
instantiate_entry(st_oop class_pointer, uint32_t size, uint32_t format,
                  size_t bytes)
{
    uint32_t    index;
    om_header  *head;
    int         lifted = 0;     /*  a silent lift taken here (see below)  */
    st_oop      drop   = ST_NIL;

    /*  The test oracle above: nothing is held yet, so collecting is safe.  */
    if (gc_at_class && class_pointer == gc_at_class)
        (void) OM_collect();
    /*  The byte bound (KERNA-14): the same moment, for the same reason.  */
    if (ST_load_relaxed(&bytes_grown) + (int64_t) bytes
            >= ST_load_relaxed(&gc_bytes_threshold))
        collect_for_bytes();

    /*
     *  Before anything else: a recycled entry whose body is already big
     *  enough needs no allocator call at all.
     *
     *  A free entry's `size' is meaningless -- nothing reads it, the census
     *  walk skips free entries entirely -- so it carries the body's
     *  capacity in bytes while the entry sits in a magazine.  Contexts come
     *  in two sizes and are 94% of everything allocated, so the capacity
     *  nearly always fits and malloc is never called.
     *
     *  This is worth as much as the lock was.  With one calloc and one free
     *  per allocation, glibc's own arena locks replaced ours: a header
     *  malloc'd by one worker and freed by another crosses arenas, and
     *  _int_malloc, _int_free_chunk and __libc_calloc2 together were 11% of
     *  the profile with the mutex traffic still on top of that.
     */
    {
        om_magazine  *mag = magazine_of();

        if (mag && mag->n) {
            om_header  *reuse = OM_table_get(mag->idx[mag->n - 1]);

            if (reuse && reuse->size >= bytes) {
                index = mag->idx[--mag->n];
                memset(reuse + 1, 0, bytes);
                reuse->class_oop = class_pointer;
                reuse->size      = size;
                reuse->flags     = format;
                ST_store_relaxed(&st_om_refcounts[index], 0);
                ST_store_relaxed(&st_om_rises[index], 0);
                reuse->hash      = next_identity_hash(mag);
                mag->live_delta  += 1;
                note_bytes(mag, (int64_t) bytes);
                OM_increase_ref(class_pointer);
                return (st_oop) index << 1;
            }
        }
    }

    head = (om_header *) calloc(1, sizeof *head + bytes);
    if (!head) {
        /*
         *  Collect and TRY AGAIN, whatever the collection answered.
         *
         *  OM_collect answers how many objects it freed, and treating zero
         *  as "cannot allocate" is wrong the moment there is more than one
         *  worker: two threads both find themselves short, the first
         *  collects and frees plenty, the second then collects and frees
         *  NOTHING because the first already did -- and gives up, with the
         *  memory it needed sitting there free.  What the collection
         *  freed is not the question; whether the retry succeeds is.
         *  And not a second collection if another thread's has finished
         *  since this one was refused (Bugs08 OM-5).
         */
        collect_unless_collected((uint32_t) ST_load_relaxed(&collections_run));
        head = (om_header *) calloc(1, sizeof *head + bytes);
        if (!head)
            return ST_OOP_INVALID;
    }
    head->class_oop = class_pointer;
    head->size      = size;
    head->flags     = format;
    head->hash      = next_identity_hash(magazine_of());

    /*
     *  The common case: an index this worker already has, no lock at all.
     */
    {
        om_magazine  *mag = magazine_of();

        if (mag) {
            if (!mag->n) {
                uint32_t    got = 0;
                uint32_t    want = MAGAZINE_REFILL;

                ST_mutex_lock(&table_lock);
                /*
                 *  A share of a short chain, not the whole of it (Bugs10
                 *  SIDE-39).  A refill took up to MAGAZINE_REFILL entries
                 *  whatever was left, and near the ceiling what is left is
                 *  a few dozen: the first worker to refill took every one,
                 *  the next found the chain dry and collected the whole
                 *  table, the collection put the first one's unused
                 *  entries back with the little it reclaimed, and whoever
                 *  refilled first took them all again.  SIDE-8's serving
                 *  check, two workers serving connections within a
                 *  hundred entries of the ceiling, made 399 to 1,514
                 *  collections in 20 to 58 s of its 60, 62 to 771 of them
                 *  reclaiming fewer than ten entries -- each a stop of the
                 *  world while the room sat in the other worker's
                 *  magazine.  So a refill takes at most half the chain
                 *  divided among the workers, and at least one entry: a
                 *  long chain, the common case, is taken MAGAZINE_REFILL
                 *  at a time as before, and the last few are shared.
                 */
                {
                    uint32_t    workers = (uint32_t) WORKER_count();
                    uint64_t    share;

                    if (workers < 1)
                        workers = 1;
                    share = (uint64_t) free_count / (2u * workers);
                    if (share < want)
                        want = share ? (uint32_t) share : 1u;
                }
                while (got < want) {
                    uint32_t    i = table_take_free_locked();

                    if (!i)
                        break;
                    mag->idx[got++] = i;
                }
                ST_mutex_unlock(&table_lock);
                mag->n = got;
            }
            if (mag->n) {
                index = mag->idx[--mag->n];
                free(OM_table_get(index));
                OM_table_set(index, head);
                ST_store_relaxed(&st_om_refcounts[index], 0);
                ST_store_relaxed(&st_om_rises[index], 0);
                mag->live_delta  += 1;
                note_bytes(mag, (int64_t) bytes);
                OM_increase_ref(class_pointer);
                return (st_oop) index << 1;
            }
            /*  Chain dry.  Fall through: the locked path grows or collects. */
        }
    }

    /*
     *  Claim an index, store the entry, and only then publish the limit.
     *  A reader that sees the new limit is guaranteed by the release to see
     *  the header too.
     */
    ST_mutex_lock(&table_lock);
    index = table_alloc_locked();
    /*
     *  A process holding a lift grows the table into it before it collects
     *  (Bugs10 SIDE-39).  The lift is its room, and the table is not grown
     *  to it when the lift is made: it was grown only by the loop below,
     *  which a process reaches once a collection has left nothing on the
     *  chain.  Bugs08 OM-1's runaway, told at a table full to its ceiling,
     *  ran its handler's 20,000 printStrings in the 258 entries the
     *  collection before had left below the ceiling, collected when they
     *  were spent, found its own churn back on the chain, took it, and
     *  collected again: 600-odd whole-table collections of 257 entries
     *  each, its 225 ms of work taking 28 s, and the probe's count far
     *  past its bound of 120.  What used to break the round was another
     *  worker's refill taking the whole chain just after a collection, so
     *  that the runaway found it dry and grew; since a refill takes only a
     *  share of a short chain (SIDE-39's fix, below) it nearly never did,
     *  and the probe stalled in twelve runs of thirteen on one image, and
     *  in none of thirteen on the VMs before.  A collection here would turn
     *  over the holder's own churn and nothing else; growth is one
     *  safepoint, and then the room past the ceiling is the holder's, as
     *  OM_release_table_reserve says it is.
     */
    if (index == 0 && st_om_table_size < st_om_table_max
     && reserve_held_here()) {
        int     grown;

        ST_mutex_unlock(&table_lock);
        grown = OM_grow_table_to(st_om_table_size + 1u);
        ST_mutex_lock(&table_lock);
        if (grown && gc_threshold < st_om_table_size)
            gc_threshold = st_om_table_size;
        index = table_alloc_locked();
    }
    if (index == 0) {
        /*
         *  The table is full, which is a reason to collect and was not
         *  treated as one.
         *
         *  There are two ways to run out here and only one of them was
         *  handled: a failed calloc collects and retries, a few lines above,
         *  but a full object table simply gave up.  So a long run died with
         *  every one of the four million table entries in use and three
         *  hundred million words of heap still free, having collected once
         *  in a hundred and seventy-four million bytecodes.  The desktop
         *  loop allocates a context per iteration and asks for nothing else,
         *  so it is exactly the shape of program that exhausts the table
         *  first.
         *
         *  The lock is dropped before collecting.  A collection parks every
         *  other worker at a safepoint and then walks the table; holding the
         *  table lock across that deadlocks against any worker that reaches
         *  its safepoint by way of an allocation.
         */
        uint32_t    seen = (uint32_t) ST_load_relaxed(&collections_run);

        ST_mutex_unlock(&table_lock);
        /*
         *  Again: collect, then retry regardless of what it freed.  This
         *  is the one that was actually failing -- "out of memory
         *  activating a method: 1914321 words and 4177478 object table
         *  entries free", once in a dozen runs of the scaling benchmark
         *  with thirty-one workers, which is exactly the shape of two
         *  collections racing.  One worker's entire share of the work
         *  vanished and the answer came out short.  Unless a collection
         *  has finished since the table was found full: the herd of
         *  workers that found it full together collects once (Bugs08
         *  OM-5).
         */
        collect_unless_collected(seen);
        ST_mutex_lock(&table_lock);
    collected:
        /*
         *  Past the ceiling with no lift of its own, what the retry finds
         *  is not the question (Bugs08 OM-1).  Every collection begins by
         *  putting each worker's magazine of free entries on the chain, so
         *  the retry nearly always found one -- the holder's own recycled
         *  contexts, as often as not -- and took it; the same process was
         *  back at the full table a few allocations later, and collected
         *  again.  While one process's OutOfMemory handler ran, every
         *  other that needed room stopped the world once per handful of
         *  allocations, nobody was refused and so nobody was told, and a
         *  handler whose work takes 60 ms alone had not finished in 110 s.
         *  The table is full for this process when what is alive is still
         *  at the ceiling: it is refused, and #outOfMemory gives it a lift
         *  of its own, as it gave the first.  Each such process pays the
         *  one collection, and only one, since it holds a lift after.  Not
         *  remembering that the table was found full and refusing the next
         *  without collecting: whether a collection would make room cannot
         *  be known without one.  A handler that has returned left its
         *  runaway held until its process parked or ended (Bugs10 SIDE-47:
         *  the process's stale suspendedContext, brought up to date at each
         *  safepoint now), and a holder whose frame is gone is dropped only
         *  by a collection; refused on the memory of the last, the process
         *  that waited for the handler was told after it had let go.  So any
         *  process that needs room while another's handler holds the table
         *  full is told, wherever it is; the one place no handler can be,
         *  a forked process's last send of terminateActive, ends that
         *  process and nothing else (interp.c, do_return).
         */
        /*
         *  Except a process running an unwind block, which is given a
         *  lift and not told, here and wherever below it would be refused:
         *  told there, the block is abandoned after it was disarmed, and a
         *  lock it was giving back is held for ever (cleanup_lift_locked,
         *  the side find of Bugs10 OM-2).
         */
        if (reserve_full_here() || ceiling_full_here()) {
            if (!cleanup_lift_locked(&drop))
                goto refused;
            lifted = 1;
        }
        index = table_alloc_locked();
        while (index == 0) {
            int         grown;
            uint32_t    before = (uint32_t) ST_load_relaxed(&collections_run);

            /*
             *  A collection did not help, so the table itself is full rather
             *  than merely due for one.  Grow it.
             *
             *  This is the line that used to be the end of the process:
             *  four million entries was a constant, nothing raised it, and
             *  crossing it killed the image with hundreds of millions of
             *  words of heap still free.  The lock goes first, for the same
             *  reason the collection above drops it -- growth parks every
             *  other worker, and a worker reaches its safepoint by way of
             *  an allocation, which would deadlock against a table lock
             *  held across the wait.
             */
            ST_mutex_unlock(&table_lock);
            grown = OM_grow_table_to(st_om_table_size + 1u);
            ST_mutex_lock(&table_lock);
            if (grown) {
                /*
                 *  The threshold is what a fresh collection would now
                 *  compute: what is alive is about the old size, which is
                 *  half the new one, so twice it is the new size.  Without
                 *  this the allocator would refuse on the threshold it was
                 *  already refusing on and the growth would buy nothing.
                 */
                if (gc_threshold < st_om_table_size)
                    gc_threshold = st_om_table_size;
                index = table_alloc_locked();
            }
            /*
             *  And not refused for a table another worker's collection
             *  has just emptied (Bugs10 SIDE-48).  Growing asks for a
             *  safepoint, and a worker that asks while another is stopping
             *  the world parks for that one first: what this process found
             *  full before may have been freed by the time it is refused.
             *  Bugs07 X-7's main process, its handler done, found the table
             *  full while the first runaway's array was still alive and
             *  asked to grow; a collection made meanwhile, that same
             *  handler having let the runaway go, freed its million
             *  entries and re-armed the reserve, the growth was refused at
             *  the re-armed ceiling, and so was the main process, with
             *  1,009,368 entries on the free chain: `ERR OutOfMemory: out
             *  of room: no object table entry for a method's context', in
             *  two runs of thirty-one beside other load.  A collection
             *  finished since this process last looked, and one that left
             *  what is alive short of the ceiling by more than its slack,
             *  is asked about as the one above was: the tests again,
             *  against the table as it is now, and then the chain.
             *
             *  Only such a collection.  Within the slack of the ceiling a
             *  collection has nearly always finished since -- another
             *  worker's, turning over the handful the last allocations
             *  churned -- and a process the tests let by there, one that
             *  has kept nothing while a lift is held, is refused nowhere
             *  else: looking again after any collection, it would never
             *  be told while anybody else allocated, and every worker
             *  would stop the world once per handful of allocations,
             *  Bugs08 OM-1's stall.  A table within the slack of its
             *  ceiling is still full, here as for the tests.
             *
             *  Not for a process that took a silent lift here: it holds
             *  its room, and the tests would lift it again over the frame
             *  it has not yet let go.
             */
            if (index == 0 && !grown && !lifted
             && (uint32_t) ST_load_relaxed(&collections_run) != before
             && room_after_collection())
                goto collected;
            if (index == 0) {
                /*  Once: lifted, it is a holder, and the lift is its room.  */
                if (lifted || !cleanup_lift_locked(&drop))
                    goto refused;
                lifted = 1;
                index = table_alloc_locked();
            }
        }
    }
    OM_table_set(index, head);
    ST_store_relaxed(&st_om_refcounts[index], 0);
    ST_store_relaxed(&st_om_rises[index], 0);
    if (index >= (uint32_t) ST_load_relaxed(&st_om_table_limit))
        ST_store_release(&st_om_table_limit, index + 1);
    live_bytes += bytes;
    ++live_objects;
    ST_mutex_unlock(&table_lock);
    ST_fetch_add_relaxed(&bytes_grown, (int64_t) bytes);
    if (OM_is_object(drop))
        OM_decrease_ref(drop);

    OM_increase_ref(class_pointer);
    return (st_oop) index << 1;

refused:
    ST_mutex_unlock(&table_lock);
    free(head);
    table_refused = 1;
    if (OM_is_object(drop))
        OM_decrease_ref(drop);
    return ST_OOP_INVALID;
}

/*
 *  Every allocation, written down against its process while the reserve
 *  is raised (Bugs09 OM-2; see kept_record).
 */
static st_oop
instantiate(st_oop class_pointer, uint32_t size, uint32_t format,
            size_t bytes)
{
    st_oop  p = instantiate_entry(class_pointer, size, format, bytes);

    if (ST_load_relaxed(&kept_on) && p != ST_OOP_INVALID)
        note_kept(p);
    return p;
}

st_oop
OM_instantiate_pointers(st_oop class_pointer, uint32_t size)
{
    st_oop      p = instantiate(class_pointer, size, ST_FMT_POINTERS,
                                (size_t) size * sizeof(st_oop));
    uint32_t    i;

    if (p == ST_OOP_INVALID)
        return p;
    /*  calloc gave zeroes; Smalltalk wants nil, which is a different value. */
    for (i = 0; i < size; ++i) {
        ST_oop_store(&((st_oop *) OM_body(p))[i], ST_NIL);
        OM_increase_ref(ST_NIL);
    }
    return p;
}

/*
 *  A weak object: the indexed fields past `fixed` are not traced.
 *
 *  `fixed` is remembered in the header's spare bits rather than looked up
 *  from the class at collection time, because the collector runs at a
 *  safepoint over the raw table and asking a class for its shape there
 *  would mean following pointers it is in the middle of recounting.
 *
 *  Refused, before anything is allocated, when the bits cannot hold it
 *  (Bugs07 OM-7).  This used to keep `fixed & 0x3F' -- "up to 63 named
 *  fields, which is ample" -- and a class may have 64, so a weak class
 *  with exactly 64 named instance variables wrapped to 0 and every named
 *  field was weak: silent loss of the object's strong state at the next
 *  collection.  The field is eight bits now (ST_FMT_WEAK_FIXED_MASK),
 *  four times what the class builder makes whole -- a class of 65 named
 *  fields or more does not come out of it working -- and past that the
 *  primitive fails, which says so where a wrapped count said nothing.
 */
st_oop
OM_instantiate_weak(st_oop class_pointer, uint32_t size, uint32_t fixed)
{
    st_oop      p;
    om_header  *head;

    if (fixed > ST_FMT_WEAK_FIXED_MAX || fixed > size)
        return ST_OOP_INVALID;
    p = OM_instantiate_pointers(class_pointer, size);
    if (p == ST_OOP_INVALID)
        return p;
    head = OM_head(p);
    head->flags |= ST_FMT_WEAK;
    head->flags |= fixed << ST_FMT_WEAK_FIXED_SHIFT;
    return p;
}

st_oop
OM_instantiate_ephemeron(st_oop class_pointer, uint32_t size)
{
    st_oop      p = OM_instantiate_pointers(class_pointer, size);
    om_header  *head;

    if (p == ST_OOP_INVALID)
        return p;
    head = OM_head(p);
    head->flags |= ST_FMT_EPHEMERON;
    return p;
}

/*  How many fields at the front of a weak object are still strong.  */
static uint32_t
weak_fixed_fields(const om_header *head)
{
    return (head->flags & ST_FMT_WEAK_FIXED_MASK) >> ST_FMT_WEAK_FIXED_SHIFT;
}

st_oop
OM_instantiate_words(st_oop class_pointer, uint32_t size)
{
    return instantiate(class_pointer, size, ST_FMT_WORDS,
                       (size_t) size * sizeof(uint16_t));
}

st_oop
OM_instantiate_bytes(st_oop class_pointer, uint32_t size)
{
    return instantiate(class_pointer, size, ST_FMT_BYTES, size);
}

/*
 *  ----------  Releasing without recursing  ----------
 *
 *  Releasing an object releases its fields, and a field whose count
 *  reaches zero is released in turn.  Written the obvious way that is a C
 *  recursion one frame pair deep per object -- OM_deallocate,
 *  OM_decrease_ref_object, OM_deallocate -- and its depth is the length of
 *  the longest chain of objects that die together.  A linked list of
 *  400,000 Arrays, dropped in a method, took every no-worker mode down
 *  with SIGSEGV on the C stack: -bootstrap, -eval, -run, every image build
 *  and every doctest (Bugs3 B8).  The same program survived under -serve
 *  only because a worker's zero counts go through the epoch buckets, which
 *  bucket_release drains in a loop.  The marker had already been made
 *  iterative, with mark_stack, for exactly this shape of graph, so the
 *  chain survived a collection and died on being dropped.
 *
 *  So the recursion is a worklist.  OM_deallocate is entered from outside,
 *  sets `draining', and releases the one object; any object whose count
 *  reaches zero while that is happening finds the flag set and is pushed
 *  rather than released, and the outer call pops and releases until the
 *  list is empty.  The list only grows as WIDE as one object's dying
 *  children -- a chain of three million is never more than one entry deep
 *  -- and it is thread-local because the bootstrap and the tests drive the
 *  memory from threads that are not workers, and two of them must not
 *  share a list.  A worker never fills it at all: with a pool running the
 *  children retire into a bucket instead of coming back here.
 *
 *  If the list cannot grow, the object is left where it is: unreachable,
 *  with a zero count, which is what the next collection sweeps.  That is
 *  the same degradation the epoch buckets choose when they overflow, and
 *  for the same reason -- the delicate part of a memory manager should fail
 *  into the mechanism that already works.
 */
typedef struct {
    uint32_t   *index;
    uint32_t    n;
    uint32_t    capacity;
    int         draining;
} om_release_work;

static _Thread_local om_release_work    release_work;

#define RELEASE_WORK_INITIAL    1024u
#define RELEASE_WORK_KEEP       (64u * 1024u)

static void release_one(st_oop p);

void
OM_deallocate(st_oop p)
{
    if (!OM_is_object(p))
        return;
    /*  A guaranteed pointer is not freed, whatever its count says.  */
    if (p <= ST_LAST_IMMORTAL_OOP)
        return;
    if (release_work.draining) {
        if (release_work.n == release_work.capacity) {
            uint32_t    grown = release_work.capacity
                                ? release_work.capacity * 2u
                                : RELEASE_WORK_INITIAL;
            uint32_t   *list  = (uint32_t *) realloc(release_work.index,
                                                      (size_t) grown
                                                      * sizeof *list);

            if (!list)
                return;         /*  the sweep will get it  */
            release_work.index    = list;
            release_work.capacity = grown;
        }
        release_work.index[release_work.n++] = (uint32_t) (p >> 1);
        return;
    }
    release_work.draining = 1;
    release_one(p);
    while (release_work.n > 0)
        release_one((st_oop) release_work.index[--release_work.n] << 1);
    release_work.draining = 0;
    /*
     *  A list that grew to hold one enormous object's children need not
     *  stay that size for the rest of the thread's life.
     */
    if (release_work.capacity > RELEASE_WORK_KEEP) {
        free(release_work.index);
        release_work.index    = NULL;
        release_work.capacity = 0;
    }
}

/*
 *  Release ONE object: drop what its fields hold, then give its entry
 *  back.  Only OM_deallocate calls this, and only with the worklist
 *  armed, so a field released here that reaches zero is queued rather
 *  than released underneath us.
 */
static void
release_one(st_oop p)
{
    om_header  *head;
    uint32_t    index;

    if (!OM_is_object(p))
        return;
    if (p <= ST_LAST_IMMORTAL_OOP)
        return;
    index = (uint32_t) (p >> 1);
    head  = OM_table_get(index);

    if (head->flags & ST_FMT_POINTERS) {
        uint32_t    i;

        for (i = 0; i < head->size; ++i)
            OM_decrease_ref(ST_oop_load(&((st_oop *) (head + 1))[i]));
    }
    OM_decrease_ref(head->class_oop);

    /*
     *  Fields are released above without the lock, because that recurses.
     *  Only the bookkeeping below is guarded.
     */
    /*
     *  The common case again: shrink the header, flag it free, and drop the
     *  index in this worker's magazine.  No lock.  A full magazine hands a
     *  batch back rather than reverting to the lock for every release,
     *  which would undo the whole point for a worker that frees more than
     *  it allocates.
     */
    {
        om_magazine  *mag = magazine_of();
        uint64_t      freed_bytes;

        /*
         *  Not an entry past the ceiling: a magazine's entries go to
         *  whatever process allocates next on this worker, and that room
         *  is the holders' (Bugs10 SIDE-38; see lifted_head).  The locked
         *  release below puts it on their chain.
         */
        if (index >= ceiling_index)
            mag = NULL;
        if (mag) {
            if (mag->n >= MAGAZINE_MAX) {
                uint32_t    i;

                ST_mutex_lock(&table_lock);
                for (i = 0; i < MAGAZINE_REFILL; ++i) {
                    om_header  *f;

                    /*  Handed back without its body (Bugs6 OM-4).  */
                    shrink_free_body(mag->idx[i]);
                    f = OM_table_get(mag->idx[i]);
                    chain_push(mag->idx[i], f);
                }
                ST_mutex_unlock(&table_lock);
                memmove(mag->idx, mag->idx + MAGAZINE_REFILL,
                        (mag->n - MAGAZINE_REFILL) * sizeof mag->idx[0]);
                mag->n -= MAGAZINE_REFILL;
            }
            freed_bytes = body_bytes(head);
            note_bytes(mag, -(int64_t) freed_bytes);
            mag->live_delta -= 1;

            /*
             *  Keep the body rather than realloc'ing it away, and record
             *  its capacity in `size' so the next allocation of this class
             *  can take it as it stands.  Releasing to a magazine is the
             *  half of recycling that makes the other half possible.
             *
             *  Up to OM_RECYCLE_CAP.  A larger body goes back to the
             *  allocator here and now, as it would without a magazine: it
             *  was memory the image had let go of, and kept it was the
             *  server whose resident size was its all-time high-water
             *  mark (Bugs6 OM-4).
             */
            head->flags     = ST_FMT_FREE;
            head->size      = (uint32_t) freed_bytes;
            ST_store_relaxed(&st_om_refcounts[index], 0);
            ST_store_relaxed(&st_om_rises[index], 0);
            head->class_oop = 0;        /*  not on the global chain  */
            OM_table_set(index, head);
            if (freed_bytes > OM_RECYCLE_CAP)
                shrink_free_body(index);
            mag->idx[mag->n++] = index;
            return;
        }
    }

    {
        uint64_t    freed = (head->flags & ST_FMT_POINTERS)
                            ? (uint64_t) head->size * sizeof(st_oop)
                            : ((head->flags & ST_FMT_WORDS)
                                ? (uint64_t) head->size * sizeof(uint16_t)
                                : head->size);

        ST_fetch_add_relaxed(&bytes_grown, -(int64_t) freed);
        ST_mutex_lock(&table_lock);
        live_bytes -= freed;
    }
    --live_objects;

    /*
     *  Keep a minimal header so the free chain has somewhere to live and so
     *  a stale pointer sees the free flag rather than released memory.
     */
    head = (om_header *) realloc(head, sizeof *head);
    if (!head) {
        /*  realloc shrinking should not fail; if it does, keep the old one. */
        head = OM_table_get(index);
    }
    head->flags     = ST_FMT_FREE;
    head->size      = 0;
    ST_store_relaxed(&st_om_refcounts[index], 0);
    ST_store_relaxed(&st_om_rises[index], 0);
    OM_table_set(index, head);
    chain_push(index, head);
    ST_mutex_unlock(&table_lock);
}


struct next_instance_args {
    st_oop  after;
    st_oop  class_oop;
};

static uint32_t
next_instance_scan(void *user)
{
    struct next_instance_args  *a = user;
    uint32_t    index = (a->after == ST_OOP_INVALID) ? 1
                        : (uint32_t) (a->after >> 1) + 1;
    uint32_t    limit = (uint32_t) ST_load_acquire(&st_om_table_limit);

    for (; index < limit; ++index) {
        om_header  *head = OM_table_get(index);
        st_oop      p;

        if (!head || (head->flags & ST_FMT_FREE) != 0)
            continue;
        p = (st_oop) index << 1;
        if (OM_fetch_class(p) == a->class_oop) {
            OM_increase_ref(p);     /*  the caller's, taken here (OM-10)  */
            return index;
        }
    }
    return 0;
}

/*
 *  The next instance of a class after `after' -- someInstance and
 *  nextInstance -- found by walking the table.
 *
 *  With workers running the walk happens at a safepoint.  A freed header is
 *  reused in place by the next allocation that takes its slot, so a walk
 *  that reads flags and class while another worker refills them can answer
 *  an object that is half of one thing and half of another; ThreadSanitizer
 *  saw exactly that under the REST gate, where Symbol rehash walks every
 *  Symbol while thirty workers allocate.  Stopping the world per instance is
 *  slow, and enumeration is meant to be: it is a tool, not a path.
 *
 *  The instance is answered COUNTED, and the count is taken inside the
 *  safepoint, where the object was found (Bugs08 OM-10).  The walk reaches
 *  objects through the table, not through a reference, so it finds an
 *  object retired with a zero count -- garbage waiting in some worker's
 *  epoch bucket -- as readily as a live one.  Taken after the safepoint,
 *  when the primitive pushed it, the count came too late: the worker that
 *  had retired it could reach the epoch that frees its bucket in between,
 *  the next allocation reused the entry, and allInstances handed out
 *  whatever had taken it -- with the gap widened to 200 microseconds,
 *  78,860 of 110,977 `instances' of a class were other processes'
 *  MethodContexts.  Counted with the world stopped, a retired object is
 *  simply resurrected, which bucket_release allows.  The caller owns the
 *  count: it pushes the oop and gives it back.
 */
st_oop
OM_next_instance_after(st_oop after, st_oop class_oop)
{
    struct next_instance_args   a;
    uint32_t                    index;

    a.after     = after;
    a.class_oop = class_oop;
    index = WORKER_count() > 0 ? WORKER_at_safepoint(next_instance_scan, &a)
                               : next_instance_scan(&a);
    return index ? (st_oop) index << 1 : ST_OOP_INVALID;
}

struct swap_args {
    st_oop  a;
    st_oop  b;
};

static uint32_t
swap_identities_unguarded(void *user)
{
    struct swap_args   *args = user;
    uint32_t            ia = (uint32_t) (args->a >> 1);
    uint32_t            ib = (uint32_t) (args->b >> 1);
    om_header          *ha;
    om_header          *hb;

    ha = OM_table_get(ia);
    hb = OM_table_get(ib);
    OM_table_set(ia, hb);
    OM_table_set(ib, ha);
    /*
     *  The counts do not move: they are indexed by identity and the
     *  identities are what stayed still.  Putting them back after the
     *  swap was necessary only while a count lived in the body.
     *
     *  The identity hashes do not move either, and they live in the
     *  headers that just did, so they are put back.  An identity hash
     *  belongs to the identity for the object's whole life -- that is what
     *  every identity collection holding it assumes -- and a two-way
     *  become: is a change of body, not of identity: every reference in the
     *  heap still names the same oop.  Left in the swapped headers, `self
     *  become: newSet' in Set>>grow would have handed the Set a new hash
     *  and left it in the wrong bucket of any IdentitySet that held it.
     *  Fourteen bits hid this behind ordinary collisions; at thirty
     *  (Bugs3 B33) it would have been visible, so it is fixed here rather
     *  than widened along with everything else.  The one-way become:
     *  is the other way round: there the references move to another
     *  object, and the hash moves with them (Bugs08 OM-8; see
     *  hashes_follow_references).
     */
    {
        uint32_t    hash = ha->hash;

        ha->hash = hb->hash;
        hb->hash = hash;
    }
    return 1;
}

static uint32_t
swap_identities_locked(void *user)
{
    struct swap_args   *args = user;

    /*
     *  Asked HERE and only here, inside the safepoint.
     *
     *  Not as a second opinion: as the only one.  Whether an object is
     *  pinned is a question about what some worker is executing right now,
     *  and both the question and the answer change until every worker has
     *  stopped.  Asking it first, outside, cost a whole test run -- 31
     *  threads through test_parallel_json, every Dictionary>>grow refused
     *  with `become: refused: nil, true, false, a fixed class or a pinned
     *  object cannot change identity' for Arrays that were pinned by
     *  nobody.
     */
    if (!OM_can_swap_identities(args->a, args->b))
        return 0;
    return swap_identities_unguarded(args);
}

/*
 *  The bootstrap's own door, and the reason it is a second function rather
 *  than a flag.
 *
 *  Building an image means giving the guaranteed pointers their bodies, and
 *  ST_SMALLTALK is filled in exactly this way: the globals go into a fresh
 *  Dictionary and then OOP 18 is exchanged with it, because the reserved
 *  pointer has to end up naming the real dictionary.  That is legitimate
 *  where nothing is running and no image exists yet, and it is precisely
 *  what OM_swap_identities must refuse afterwards.  Naming the two cases
 *  separately keeps the guard unconditional in the one that ships.
 */
void
OM_swap_identities_at_boot(st_oop a, st_oop b)
{
    struct swap_args    args;

    if (!OM_is_object(a) || !OM_is_object(b) || a == b)
        return;
    args.a = a;
    args.b = b;
    (void) swap_identities_unguarded(&args);
}

int
OM_swap_identities(st_oop a, st_oop b)
{
    struct swap_args    args;

    if (!OM_is_object(a) || !OM_is_object(b))
        return 0;
    if (a == b)
        return 1;
    args.a = a;
    args.b = b;
    /*
     *  Two-way become: the bodies stay put and only the table entries move,
     *  so no reference anywhere in the heap has to be found or rewritten.
     *
     *  But `only two stores' is not `atomic', and this system has other
     *  workers running during them.  Between the two OM_table_set calls both
     *  OOPs name the same body, and a reader that looks then sees an object
     *  that is about to stop existing -- which matters here more than it
     *  would in a green system, because become: is not exotic in the 1983
     *  library: Set>>grow and >>rehash, Dictionary>>grow and >>rehash,
     *  OrderedCollection>>grow, SortedCollection>>grow,
     *  MethodDictionary>>removeKey:ifAbsent:, CompiledMethod and
     *  ProcessorScheduler all reach it.  So the swap goes through the same
     *  safepoint the one-way path already used, and for the same reason.
     */
    if (WORKER_count() > 0)
        return (int) WORKER_at_safepoint(swap_identities_locked, &args);
    return (int) swap_identities_locked(&args);
}


/*  ----------  One-way become  ----------  */

static om_root_forwarder    root_forwarder;
static om_root_pin_fn       root_pinned;
static om_root_pin_fn       swap_pinned;

void
OM_set_root_forwarder(om_root_forwarder forwarder, om_root_pin_fn pinned)
{
    root_forwarder = forwarder;
    root_pinned    = pinned;
}

void
OM_set_swap_guard(om_root_pin_fn pinned)
{
    swap_pinned = pinned;
}

/*
 *  A forward, as one mapping from every source to its target.
 *
 *  The pairs travel to the safepoint through its `user' argument, as the
 *  swap path's do, and are never statics.  They were a pair of statics,
 *  written before the safepoint and cleared after it, and two workers
 *  forwarding at once overwrote each other's: one safepoint did the
 *  other's forward, or A's `from' with B's `to', and the clear turned the
 *  second into a sweep for ST_OOP_INVALID that found nothing -- both
 *  answering success.  MethodDictionary>>grow forwards, so any two
 *  concurrent compiles could lose a method dictionary that way.  Eight
 *  processes doing thirty `a becomeForward: b' each lost 127 of the 240
 *  (Bugs5 OM-3); one worker lost none.
 *
 *  And ALL the pairs of a bulk forward are applied in one sweep, each slot
 *  looked up once (Bugs07 OM-4).  The sweep was run once per pair, in
 *  order, so a slot one pair had just rewritten was looked at again by the
 *  next: `{a. b} elementsForwardIdentityTo: {b. c}' turned every `a' into a
 *  `b' and then every `b' -- the old ones and the new -- into a `c'; the
 *  same pairs listed the other way round gave the right answer; and the
 *  forwarding spelling of a swap, `{a. b}' to `{b. a}', left everything
 *  naming `a'.  Pharo forwards the pairs simultaneously, and so does this.
 *
 *  The sources are sorted, so a slot is matched by a binary search, and a
 *  slot that cannot be a source -- a SmallInteger, or outside the range the
 *  sources span -- by two comparisons.  One sweep for the whole batch
 *  where there used to be one per pair: MethodDictionary
 *  class>>compactAllInstances forwards every method dictionary in the
 *  image, and paid a pass over the heap for each.
 */
struct forward_pair {
    st_oop      from;
    st_oop      to;
    uint32_t    order;          /*  its index in the request  */
    uint32_t    hash;           /*  from's, read before anything moved  */
};

struct forward_map {
    const struct forward_pair  *pairs;      /*  by `from', no repeats  */
    uint32_t                    n;
    st_oop                      lowest;
    st_oop                      highest;
};

static st_oop
forward_target(const struct forward_map *map, st_oop p)
{
    uint32_t    lo;
    uint32_t    hi;

    if ((p & 1) || p < map->lowest || p > map->highest)
        return p;
    lo = 0;
    hi = map->n;
    while (lo < hi) {
        uint32_t    mid = lo + (hi - lo) / 2;

        if (map->pairs[mid].from < p)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < map->n && map->pairs[lo].from == p ? map->pairs[lo].to : p;
}

/*  The same, in the shape the root forwarder is handed.  */
static st_oop
forward_target_of(st_oop p, const void *forward)
{
    return forward_target((const struct forward_map *) forward, p);
}

static void
forward_slot(st_oop *slot, const struct forward_map *map)
{
    st_oop  was = ST_oop_load(slot);
    st_oop  now = forward_target(map, was);

    if (now != was)
        ST_oop_store(slot, now);
}

/*
 *  The sweep.  Every live object, every slot that can hold a pointer, and
 *  the class field, which is a reference like any other -- an object whose
 *  CLASS is being forwarded has to follow, or it is an instance of a class
 *  nothing else can name.
 *
 *  Counts are not adjusted here.  They are all rebuilt by the collection
 *  that follows, which is exact where per-slot arithmetic across a sweep of
 *  this shape would be a long list of chances to be one out.
 */
static void
forward_sweep(const struct forward_map *map)
{
    uint32_t    index;
    uint32_t    limit;

    /*
     *  Fold in every worker's deferred count deltas first, for the same
     *  reason the collector does: every worker is parked, and the table is
     *  about to be read as though it were the whole truth.
     */
    magazines_drain();
    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);
    for (index = 1; index < limit; ++index) {
        om_header  *head = OM_table_get(index);
        uint32_t    i;

        if (!head || (head->flags & ST_FMT_FREE))
            continue;
        {
            st_oop  cls = forward_target(map, head->class_oop);

            if (cls != head->class_oop)
                head->class_oop = cls;
        }
        /*
         *  A CompiledMethod is a byte object whose leading words are the
         *  header and the literal frame, and those ARE pointers.  Same
         *  special case the collector makes, and for the same reason:
         *  missing them would leave a method sending a selector that no
         *  longer exists.
         */
        if (head->class_oop == ST_CLASS_COMPILED_METHOD) {
            uint32_t    slots = head->size / (uint32_t) sizeof(st_oop);
            uint32_t    literals;

            if (slots == 0)
                continue;
            literals = (uint32_t)
                ((ST_oop_load(&((st_oop *) (head + 1))[0]) >> 1) & 63);
            for (i = 1; i <= literals && i < slots; ++i)
                forward_slot(&((st_oop *) (head + 1))[i], map);
            continue;
        }
        if (!(head->flags & ST_FMT_POINTERS))
            continue;
        /*
         *  Weak slots are rewritten along with the rest.  The collector
         *  skips them, because a weak reference must not keep its target
         *  alive; forwarding is the opposite question -- a weak reference
         *  that still names the old object after the forward would answer a
         *  dead object rather than nil.
         */
        for (i = 0; i < head->size; ++i)
            forward_slot(&((st_oop *) (head + 1))[i], map);
    }
    for (index = 0; index < ST_VM_STATE_SLOTS; ++index)
        forward_slot(&st_om_vm_state[index], map);
    if (root_forwarder)
        root_forwarder(forward_target_of, map);
}

/*
 *  Every pair of a bulk forward, under ONE safepoint.
 *
 *  Each pair is checked before any pair moves, and checked here, with every
 *  worker stopped, for the reason swap_identities_locked gives: whether
 *  `from' is pinned is a fact about what the other workers are executing,
 *  and it is true only while they are parked.  Asked only outside, a worker
 *  could start executing the method being forwarded between the answer and
 *  the sweep.
 *
 *  And one safepoint for all of them, because a safepoint per pair was the
 *  same mistake one level up: primitive 249 checked every pair outside and
 *  then forwarded them one safepoint at a time, so a pair refused at the
 *  third safepoint left the first two forwarded -- the half-done bulk
 *  become its own comment said it prevented.  Nothing runs between the
 *  checks and the sweep now, so what the checks answered is still true
 *  when it is done -- and there is one sweep, for every pair at once (see
 *  forward_map).
 */
struct forward_batch {
    st_oop          from_array;     /*  ST_OOP_INVALID: use from/to  */
    st_oop          to_array;
    const st_oop   *from;
    const st_oop   *to;
    uint32_t        n;
};

static int
forward_pair_order(const void *a, const void *b)
{
    const struct forward_pair  *x = a;
    const struct forward_pair  *y = b;

    if (x->from != y->from)
        return x->from < y->from ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

/*
 *  Whether a forward's target keeps its own identity hash rather than
 *  taking its source's (see hashes_follow_references).  The VM itself
 *  looks a Symbol up by its hash -- every method dictionary and the
 *  method cache are keyed by the selector's -- and a guaranteed pointer or
 *  a Character is a value shared by the whole image, held under its own
 *  hash by any identity collection anywhere.
 */
static int
keeps_own_hash(st_oop to)
{
    st_oop      cls;

    if (to <= ST_LAST_IMMORTAL_OOP)
        return 1;
    cls = OM_fetch_class(to);
    if (cls == ST_CLASS_CHARACTER)
        return 1;
    return OM_is_object(ST_SELECTOR_DOES_NOT_UNDERSTAND)
        && cls == OM_fetch_class(ST_SELECTOR_DOES_NOT_UNDERSTAND);
}

static int
forward_pair_latest_first(const void *a, const void *b)
{
    const struct forward_pair  *x = a;
    const struct forward_pair  *y = b;

    return x->order < y->order ? 1 : x->order > y->order ? -1 : 0;
}

/*
 *  Each target takes its source's identity hash (Bugs08 OM-8).
 *
 *  A forward rewrites every slot that named the source to name the
 *  target, and the hashed collections that held the source filed it in
 *  the bucket of the SOURCE's identity hash.  Kept with the target, its
 *  own hash sent every probe somewhere else: an IdentityDictionary keyed
 *  by `a' answered `at: b' absent after `a becomeForward: b', and `at: b
 *  put:' then gave it the same key twice.  Squeak and Pharo copy the hash
 *  for exactly this reason -- "the identityHashes remain with the pointers
 *  rather than with the objects so that the objects ... should still be
 *  properly indexed in any existing hashed structures after the mutation"
 *  -- and the classic use, a placeholder or proxy replaced by the real
 *  object, is a fresh target and a source that was already a key.  A
 *  target that keeps_own_hash does: the VM's own lookups depend on it.
 *
 *  The hashes were read before any was written, so {a. b} forwarded to
 *  {b. c} gives b a's hash and c b's.  A target named by two sources takes
 *  the hash of the one listed first: the pairs are written latest first.
 *  At the safepoint, where the Semaphore stripe a hash chooses
 *  (st_sched.c) is held by no worker.
 */
static void
hashes_follow_references(struct forward_pair *pairs, uint32_t n)
{
    uint32_t    i;

    if (n > 1)
        qsort(pairs, n, sizeof *pairs, forward_pair_latest_first);
    for (i = 0; i < n; ++i) {
        if (!keeps_own_hash(pairs[i].to))
            OM_head(pairs[i].to)->hash = pairs[i].hash;
    }
}

static uint32_t
forward_pairs(const st_oop *from, const st_oop *to, uint32_t n)
{
    struct forward_pair     one;
    struct forward_pair    *pairs;
    struct forward_map      map;
    uint32_t                kept;
    uint32_t                i;

    for (i = 0; i < n; ++i) {
        if (!OM_can_forward_identity(from[i], to[i]))
            return 0;
    }
    if (n == 0)
        return 1;
    /*
     *  A pair to itself is left out, as it always was: it moves nothing.
     *  becomeForward: is one pair and needs no allocation.
     */
    pairs = n == 1 ? &one : malloc((size_t) n * sizeof *pairs);
    if (!pairs)
        return 0;
    kept = 0;
    for (i = 0; i < n; ++i) {
        if (from[i] == to[i])
            continue;
        pairs[kept].from  = from[i];
        pairs[kept].to    = to[i];
        pairs[kept].order = i;
        pairs[kept].hash  = OM_head(from[i])->hash;
        ++kept;
    }
    if (kept > 0) {
        uint32_t    unique = 1;

        qsort(pairs, kept, sizeof *pairs, forward_pair_order);
        /*
         *  A source listed twice goes to the target of its first listing.
         *  Pair by pair that was the result too, whenever no target was
         *  also a source: the first sweep left nothing for the second to
         *  find.
         */
        for (i = 1; i < kept; ++i) {
            if (pairs[i].from != pairs[unique - 1].from)
                pairs[unique++] = pairs[i];
        }
        map.pairs   = pairs;
        map.n       = unique;
        map.lowest  = pairs[0].from;
        map.highest = pairs[unique - 1].from;
        forward_sweep(&map);
        hashes_follow_references(pairs, unique);
    }
    if (pairs != &one)
        free(pairs);
    return 1;
}

static uint32_t
forward_at_safepoint(void *user)
{
    const struct forward_batch *batch = user;
    st_oop                     *pairs;
    uint32_t                    n;
    uint32_t                    i;
    uint32_t                    result;

    if (batch->from_array == ST_OOP_INVALID)
        return forward_pairs(batch->from, batch->to, batch->n);
    /*
     *  The elements are read here, with every worker stopped, and copied
     *  out before the sweep.  Read before the safepoint, another worker
     *  could replace one -- and free it -- between the read and the
     *  forward; read during the sweep, the arrays would already have been
     *  rewritten, since they are among the objects that hold each `from'.
     */
    n = OM_fetch_word_length(batch->from_array);
    if (n != OM_fetch_word_length(batch->to_array))
        return 0;
    if (n == 0)
        return 1;
    pairs = malloc((size_t) n * 2 * sizeof(st_oop));
    if (!pairs)
        return 0;
    for (i = 0; i < n; ++i) {
        pairs[i]     = OM_fetch_pointer(i, batch->from_array);
        pairs[n + i] = OM_fetch_pointer(i, batch->to_array);
    }
    result = forward_pairs(pairs, pairs + n, n);
    free(pairs);
    return result;
}

int
OM_can_forward_identity(st_oop from, st_oop to)
{
    if (!OM_is_object(from) || !OM_is_object(to))
        return 0;
    if (from == to)
        return 1;
    /*  A guaranteed pointer names itself for the whole image's life.  */
    if (from <= ST_LAST_IMMORTAL_OOP)
        return 0;
    /*
     *  And so does a Symbol, which is not a guaranteed pointer and is the
     *  same fact anyway: a Symbol's identity IS its meaning.  The symbol
     *  table holds one object per spelling and every method dictionary is
     *  keyed by those objects, so forwarding one DESTROYS the spelling --
     *  afterwards `#zzE' in a compiled literal frame names the object that
     *  spells zzF, while `'zzE' asSymbol' finds nothing under zzE and
     *  interns a second Symbol spelling it.  Two Symbols spelled zzE then
     *  exist for the rest of the image's life, and the only symptom is a
     *  lookup that finds the wrong method, much later (Bugs4 MEM-6).
     *
     *  Two-way become: has refused this since Bugs3 B21 and one-way is the
     *  worse of the two -- a swap leaves both Symbols in existence and this
     *  leaves the source naming nobody -- so refusing here is the same rule
     *  reaching the case it had been left out of.  Pharo permits it; Pharo
     *  also has no bootstrap whose C symbol table would then disagree with
     *  the image's.  Nothing in the library forwards a Symbol:
     *  elementsForwardIdentityTo: has one caller, MethodDictionary
     *  class>>compactAllInstances, and it forwards method dictionaries.
     *
     *  The class of a guaranteed selector names Symbol.  There is no
     *  guaranteed pointer for the class itself, in this bootstrap or in the
     *  1983 image the bb build reads, so this is how it is asked -- and
     *  asked only once the selector itself exists, since a bootstrap that
     *  has not made it yet would be reading a table entry that is not
     *  there.
     */
    if (OM_is_object(ST_SELECTOR_DOES_NOT_UNDERSTAND)
     && OM_fetch_class(from)
          == OM_fetch_class(ST_SELECTOR_DOES_NOT_UNDERSTAND))
        return 0;
    /*
     *  What C holds in a place with no setter -- the context a worker is
     *  executing in, the method it is executing, the display form -- cannot
     *  be rewritten from here, and forwarding out from under it would leave
     *  the interpreter reading freed memory.
     */
    if (root_pinned && root_pinned(from))
        return 0;
    /*  A Character, for the reason OM_can_swap_identities gives.  */
    if (OM_fetch_class(from) == ST_CLASS_CHARACTER)
        return 0;
    return 1;
}

/*
 *  Whether a two-way become: may proceed.  ASK THIS AT A SAFEPOINT: half of
 *  what it answers -- whether either side is pinned -- is a fact about what
 *  the other workers are doing, and is true only while they are stopped.
 *
 *  Without any test at all, `nil become: Object new' SUCCEEDED.  nil is OOP
 *  2, which is an object by OM_is_object, and afterwards `nil printString'
 *  answered 'an Object' and the image was finished -- not an error, not a
 *  wrong answer that could be traced, but every nil in the heap quietly
 *  naming somebody else's body.  true and false are OOPs 6 and 4 and went
 *  the same way, and so would any of the fixed classes.
 *
 *  The test is NOT the one the one-way path applies, and the difference is
 *  the whole of this comment.  Forwarding a guaranteed pointer DESTROYS it
 *  -- afterwards nothing names the old object -- so the one-way path refuses
 *  every immortal outright.  A swap exchanges bodies and both pointers
 *  survive, so OOP 18 is still Smalltalk afterwards; what it must not become
 *  is a Smalltalk of a different SHAPE.  Refusing all of them was tried and
 *  broke the image: SystemDictionary>>grow is a become:, so every global
 *  added at run time goes through one, and test_parallel_shared -- 31
 *  threads defining classes -- printed fifty-five thousand refusals.
 *
 *  So: a guaranteed pointer may exchange bodies with an object of its own
 *  class and size and with nothing else -- Smalltalk with one of its own
 *  class of any size.  `nil become: Object new' is UndefinedObject against
 *  Object and is refused; `true become: false' is True against False and
 *  is refused; Smalltalk growing into a bigger SystemDictionary is the
 *  same class on both sides and is exactly what become: is for.
 */
int
OM_can_swap_identities(st_oop a, st_oop b)
{
    if (!OM_is_object(a) || !OM_is_object(b))
        return 0;
    if (a == b)
        return 1;
    if ((a <= ST_LAST_IMMORTAL_OOP || b <= ST_LAST_IMMORTAL_OOP)
     && OM_fetch_class(a) != OM_fetch_class(b))
        return 0;
    /*
     *  And the same SIZE, but for Smalltalk (Bugs08 OM-9).  The class was
     *  the whole test, and two of the guaranteed pointers are Arrays the
     *  interpreter indexes by number without asking their size:
     *  SpecialSelectors, a selector and an argument count for each of the
     *  special bytecodes, and CharacterTable, one Character per code
     *  point.  `Smalltalk specialSelectors become: (Array new: 2)' passed,
     *  and every special send after it read oops from the heap past a
     *  two-slot body -- seven and a half million `cannot run' lines in
     *  thirty seconds, never ending.  Smalltalk is the one that has to
     *  change size: SystemDictionary>>grow is this become:.
     */
    if ((a <= ST_LAST_IMMORTAL_OOP || b <= ST_LAST_IMMORTAL_OOP)
     && a != ST_SMALLTALK && b != ST_SMALLTALK
     && OM_head(a)->size != OM_head(b)->size)
        return 0;
    /*
     *  A Character names its code point for the image's life: there is one
     *  per code point in CharacterTable and every String answers its
     *  elements from there, so a swap rewrote every String in the image
     *  (Bugs5 INTERP-8).
     */
    if (OM_fetch_class(a) == ST_CLASS_CHARACTER
     || OM_fetch_class(b) == ST_CLASS_CHARACTER)
        return 0;
    /*
     *  What C holds in a place with no setter -- the context a worker is
     *  executing in, the method it is executing, the display form -- may not
     *  change body under it either, for the same reason the one-way path
     *  refuses to move it.
     */
    if (swap_pinned && (swap_pinned(a) || swap_pinned(b)))
        return 0;
    return 1;
}

/*
 *  Both doors share this: one safepoint, then one collection.
 */
static int
forward_batch_and_collect(struct forward_batch *batch)
{
    if (!WORKER_at_safepoint(forward_at_safepoint, batch))
        return 0;
    /*
     *  Every count in the image is now wrong by however many references
     *  moved, so rebuild them all.  This is also what frees the forwarded
     *  objects: after the sweeps nothing points at them.
     */
    OM_collect();
    return 1;
}

int
OM_forward_elements(st_oop from_array, st_oop to_array)
{
    struct forward_batch    batch;

    if (!OM_is_object(from_array) || !OM_is_object(to_array))
        return 0;
    if (!OM_pointer_bit(from_array) || !OM_pointer_bit(to_array))
        return 0;
    batch.from_array = from_array;
    batch.to_array   = to_array;
    batch.from       = NULL;
    batch.to         = NULL;
    batch.n          = 0;
    return forward_batch_and_collect(&batch);
}

int
OM_forward_identity(st_oop from, st_oop to)
{
    struct forward_batch    batch;

    if (!OM_is_object(from) || !OM_is_object(to))
        return 0;
    if (from == to)
        return 1;
    batch.from_array = ST_OOP_INVALID;
    batch.to_array   = ST_OOP_INVALID;
    batch.from       = &from;
    batch.to         = &to;
    batch.n          = 1;
    return forward_batch_and_collect(&batch);
}

/*  ----------  Reference counting  ----------  */

void
OM_increase_ref_object(st_oop p)
{
    unsigned    old;

    if (!OM_is_object(p))
        return;
    /*
     *  Relaxed: two threads counting the same object must not lose an
     *  update, but nothing else is ordered by this.
     *
     *  A count that rises from zero is noted beside it while workers run,
     *  so that the epoch frees an object at the release of its LAST
     *  retirement and at no earlier one (Bugs08 OM-17; see bucket_release).
     *  The first store into a new object is a rise too; its retirement is
     *  released against it.  Without workers nothing is retired, and an
     *  object whose rises were not noted is left to the collector.
     *
     *  At the ceiling the increment is taken back: a count that has come
     *  that far no longer counts, and the collector is what frees the
     *  object (see OM_COUNT_CEILING; Bugs11 SIDE-17).
     */
    old = (unsigned) ST_fetch_add_relaxed(OM_refcount_of(p), 1);
    if (old >= OM_COUNT_CEILING) {
        ST_fetch_sub_relaxed(OM_refcount_of(p), 1);
        return;
    }
    if (old == 0 && WORKER_count() > 0)
        ST_fetch_add_acq_rel(&st_om_rises[p >> 1], 1);
}

/*
 *  Whether this thread may free an object whose count it takes to zero.
 *
 *  The delay timer and the network I/O thread count the Semaphores they
 *  signal, and neither is an interpreter: a collection does not stop them.
 *  The I/O thread only ever adds a count (the async queue's, through its
 *  hook); the timer also releases one, its own hold on the Semaphore it
 *  has just delivered.
 *  With a pool running that never mattered, because a zero count off a
 *  worker is left for the collector (retire, below).  Without one --
 *  -eval, -run, the bootstrap, -startup, every unit-test driver -- a zero
 *  count was freed on the spot by whatever thread dropped it, and the
 *  timer drops one at every Delay's expiry: `SCHED_asynchronous_signal'
 *  (+1, the queue's) and then its own hold released (-1).  A collection on
 *  the interpreter thread zeroes every count first and only then rebuilds
 *  them from the walk; when both of the timer's steps landed between the
 *  zeroing of the Semaphore's entry and the walk's visit to it, the -1
 *  took the count from 1 to 0 and the timer thread freed the Semaphore
 *  that Delay's TimingSemaphore, the async queue and the timing process
 *  all still named.  The next allocation was handed the entry --
 *  TimingSemaphore became a MethodContext -- the timing process died, and
 *  every Delay in the image waited for ever: one run in five of a probe
 *  that collected a hundred times beside a 1 ms ticker (Bugs07 OM-1).  The
 *  sweep's was_marked guard describes exactly this hazard, but with no
 *  workers the free happened in the decrement and the sweep never saw it;
 *  and the free relinked free_head under table_lock while the sweep writes
 *  it with no lock at all.
 *
 *  So such a thread says what it is, once, and its zero counts are left
 *  for the collector exactly as retire leaves a non-worker's: the object
 *  is unreachable or it is not, and the walk decides.  A zero count left
 *  on a live object costs nothing -- the walk rebuilds it -- and one left
 *  on a dead Semaphore is freed by the next collection.  A thread-local
 *  rather than a test of "is this the interpreter's thread", because the
 *  -eval path never registers its interpreter, and the threads that are
 *  not mutators are known and few: the timer says so in timer_main, and
 *  the I/O thread, which never releases a count, has no need to.
 */
static _Thread_local int    never_frees;

void
OM_thread_never_frees(void)
{
    never_frees = 1;
}

void
OM_decrease_ref_object(st_oop p)
{
    unsigned    before;

    if (!OM_is_object(p))
        return;
    /*
     *  Acquire-release, because the thread that drops the last reference is
     *  about to read and free the object, and must see every write another
     *  thread made before releasing its own reference.
     */
    before = (unsigned) ST_fetch_sub_acq_rel(OM_refcount_of(p), 1);
    if (before == 0 || before >= OM_COUNT_RELEASES_STOP) {
        /*
         *  Already zero; put it back rather than wrap to four billion.
         *  Or past the point where a release counts, where it is put back
         *  so that a count that stopped counting at the ceiling can never
         *  come down to zero while the slots it stopped counting still
         *  name the object (see OM_COUNT_CEILING; Bugs11 SIDE-17).
         */
        ST_fetch_add_relaxed(OM_refcount_of(p), 1);
        return;
    }
    if (before != 1)
        return;

    /*
     *  The count reached zero.  Freeing the body here is safe only when this
     *  thread is the only one that could be looking at it.
     *
     *  With a worker pool running it is not.  Another thread can hold the
     *  same object pointer and be about to dereference it -- it has not
     *  stored a reference, so no count protects it, and a thread that
     *  reclaimed the body would pull it out from under the reader.  This is
     *  the hazard that makes reference counting insufficient for a shared
     *  mutable heap however carefully the counts are maintained.
     *
     *  So with threads running, reclamation is deferred: the object is
     *  simply unreachable, and the next collection frees it at a safepoint,
     *  where by construction nobody is reading.  Reference counting becomes
     *  a hint about when collecting is worthwhile rather than the mechanism
     *  that reclaims.
     */
    if (never_frees)
        return;                 /*  the collector's, never this thread's  */
    if (WORKER_count() == 0) {
        OM_deallocate(p);
        return;
    }
    retire(p);
}

/*
 *  The old value is taken by an atomic exchange, not read and then
 *  overwritten, so that each old value is released by exactly one storer.
 *
 *  Read, store, release as three steps is right for a slot one thread owns
 *  and wrong for any slot several workers write -- an instance variable of
 *  a shared object, a global, a class variable.  Two workers that read the
 *  same old value X both release it, so X loses a count every time the race
 *  is won; when the count reaches zero X is retired and freed while the
 *  heap still refers to it.  The clamp in OM_decrease_ref_object does not
 *  help: it catches a count about to go below zero, not one that reaches
 *  zero early.  Eight workers storing four strings into one Array slot
 *  300,000 times freed one of the strings two runs in three, and the next
 *  allocation handed its table entry to a context -- the array then printed
 *  `UndefinedObject>>unboundMethod' where a string had been.  Bugs5 OM-1.
 *
 *  This is the race OM_exchange_pointer was written for, and for a while it
 *  was fixed only there, for the scheduler's activeProcess slot, on the
 *  theory that ordinary slots were the program's business.  The ORDER of
 *  stores is the program's business; the counts are not, because a wrong
 *  count is a freed live object and doc/CONCURRENCY.md promises memory
 *  safety at the bytecode level whatever the program does.
 *
 *  The exchange is a locked instruction where the store was a plain one,
 *  and every push comes through here, so it was measured on the four
 *  kernels of tests/bench/bench_parallel.c, one worker, ms, two runs each:
 *
 *      arithmetic  217.6 213.3 -> 215.5 219.2
 *      mandelbrot  462.6 457.5 -> 463.8 474.9
 *      intervals   150.2 149.3 -> 149.9 154.8
 *      collections 239.3 244.2 -> 246.9 244.2
 *
 *  -- inside the run-to-run noise, at eight workers as well.
 */
void
OM_store_pointer(uint32_t field, st_oop p, st_oop value)
{
    OM_exchange_pointer(field, p, value);
}

int
OM_compare_and_swap_pointer(uint32_t field, st_oop p, st_oop expected,
                            st_oop value)
{
    _Atomic st_oop *slot = (_Atomic st_oop *) &((st_oop *) OM_body(p))[field];
    st_oop          seen = expected;

    /*
     *  The new value is counted BEFORE the attempt and released again if
     *  the attempt fails.  The other order -- swap, then count -- leaves a
     *  window in which the slot refers to an object whose count does not
     *  know about it, and a collection landing there frees a live object.
     *  Counting first can only ever be conservative, which is the side to
     *  be wrong on.
     */
    OM_increase_ref(value);
    if (!ST_cas_strong(slot, &seen, value)) {
        OM_decrease_ref(value);
        return 0;
    }
    OM_decrease_ref(expected);
    return 1;
}

/*  ----------  Enumeration  ----------  */

st_oop
OM_first_object(void)
{
    return OM_next_object(ST_OOP_INVALID);
}

st_oop
OM_next_object(st_oop p)
{
    uint32_t    index = (uint32_t) (p >> 1);

    for (++index; index < (uint32_t) ST_load_acquire(&st_om_table_limit); ++index) {
        if (OM_table_get(index)
         && (OM_table_get(index)->flags & ST_FMT_FREE) == 0)
            return (st_oop) index << 1;
    }
    return ST_OOP_INVALID;
}

uint32_t
OM_core_left(void)
{
    /*  Bounded only by the host allocator; report what is in use instead.  */
    return (uint32_t) (live_bytes / 2);
}

uint32_t
OM_oops_left(void)
{
    uint32_t    n = 0;
    uint32_t    index;

    /*
     *  Under the table lock (Bugs6 OM-2).  The chain is relinked under
     *  it by every refill, every magazine hand-back and every release
     *  without a magazine, and the one path that frees a header
     *  (table_alloc_locked) runs under it too; the rebuild runs at a
     *  safepoint, which a worker holding this lock has not reached.  An
     *  unlocked walk read a header mid-relink, landed in a cycle or on a
     *  reused entry, and never came back -- inside a primitive, so it
     *  never polled, and the next collection any worker asked for parked
     *  everyone else behind it for ever, SIGTERM included.  Seven
     *  workers allocating beside one calling oopsLeft hung every run.
     */
    ST_mutex_lock(&table_lock);
    for (index = free_head; index != FREE_END;
         index = (uint32_t) OM_table_get(index)->class_oop)
        ++n;
    ST_mutex_unlock(&table_lock);
    /*
     *  Against the CEILING, not against what is mapped today.  The table
     *  grows on demand, so what is left to allocate is what the ceiling
     *  allows and not what the last growth happened to reserve -- reporting
     *  the latter said "0 object table entries free" at a moment when the
     *  answer was tens of millions.
     */
    {
        uint32_t    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);

        return n + (limit >= st_om_table_max ? 0 : st_om_table_max - limit);
    }
}

/*  ----------  Garbage collection  ----------  */

static om_root_provider root_provider;
static st_oop          *mark_stack;
static uint32_t         mark_top;
static uint32_t         mark_capacity;

/*
 *  Which objects the walk has reached, one byte per table index, apart
 *  from the counts.
 *
 *  The walk used to take the count itself as the mark: zero every count,
 *  and an object whose count goes from 0 to 1 is reached for the first
 *  time and has its fields walked.  That holds only while the collector
 *  is the one thread changing counts, and it is not.  A safepoint parks
 *  the WORKERS; the network's I/O thread and the delay timer are not
 *  workers, and both post signals through SCHED_asynchronous_signal,
 *  which counts the Semaphore it queues -- and the timer thread releases
 *  its own hold on its Semaphore after that.  An increment that lands
 *  after the zeroing and before the walk reaches the Semaphore makes the
 *  walk's own visit see 1, not 0: the Semaphore is counted but never
 *  walked, and the one thing only it refers to -- the Process waiting on
 *  it, which nothing else in the image names -- is left at zero and swept
 *  while it waits.  The Semaphore then names a freed entry as its first
 *  link, and the next allocation is handed that entry.
 *
 *  test_parallel_net hung about one run in ten on it, more often with a
 *  bigger heap (a longer walk is a wider window): a connection's echo
 *  process, parked on its socket's read Semaphore with the socket armed,
 *  was swept by the collection the echo processes force, the client
 *  waited in recv for an echo that nobody was left to send, and the
 *  drivers polled for a count that never came.  It looked like a lost
 *  wakeup in the scheduler -- a process the scheduler had lost -- and
 *  was read as one in Bugs5; the scheduler had not lost it, the
 *  collector had freed it (Bugs5 SCHED-lost-wakeup).
 *
 *  So the mark is a byte of its own, which nothing but the walk writes,
 *  and every object is walked exactly once however its count moves
 *  meanwhile.  The counts are still rebuilt by the walk as before; a
 *  foreign increment leaves one a count high, which the next collection
 *  rebuilds, the trade OM-13 already made for the timer.
 */
static uint8_t         *marked;

/*
 *  Ephemerons met during the walk and not yet decided.  Sized with the mark
 *  stack because it cannot hold more entries than there are objects.
 */
static st_oop          *pending;
static uint32_t         pending_top;

/*
 *  How many entries the three arrays above have room for.  mark_capacity
 *  is the part of that one collection uses, the limit and one.
 *
 *  Bugs08 OM-3.  The arrays were malloc'd afresh at every collection and
 *  freed at its end -- seventeen bytes an entry, 2.2 MB at the booted
 *  image's limit and 1.1 GB of address space at a limit of 64 million --
 *  and a collection that could not have them answered 0 and said nothing.
 *  The one moment a collection is asked for because memory has run out is
 *  the moment those cannot be had either, and it was worse than a
 *  collection skipped: the arrays came after magazines_drain, which
 *  forgets every worker's retirement buckets on the promise that the
 *  sweep about to run frees what was in them.  No sweep ran.  Objects
 *  whose counts had already reached zero -- the very memory the program
 *  had dropped to make room -- were in no bucket and on no chain, only a
 *  collection could free them, and no collection could start until they
 *  were freed: with 460 MB dropped, a 4 MB ByteArray failed for the rest
 *  of the run (under `ulimit -v', a Windows commit limit, an
 *  address-space-limited container -- wherever malloc answers NULL rather
 *  than the process being killed).
 *
 *  So the arrays are kept from one collection to the next and grown only
 *  when the limit passes them: a collection asked for at exhaustion, with
 *  the limit where the last one left it, allocates nothing.  When they do
 *  have to grow, they are had BEFORE the buckets are touched, and a
 *  collection that cannot have them leaves everything as it was -- the
 *  buckets go on freeing by epoch, which is memory coming back that the
 *  next try can use -- and says so on stderr.  What keeping them costs is
 *  the pages one collection touched -- a byte an entry up to the limit for
 *  the marks, eight bytes for each object the walk held at once on its
 *  stack -- which the next collection touches again; room far past what
 *  the limit needs is handed back when the limit comes down.
 */
static uint32_t         collector_room;
static int              collector_refused;     /*  said once a run of it  */

/*  Give the arrays back: OM_shutdown, and a shrink that cannot realloc.  */
static void
collector_arrays_free(void)
{
    free(mark_stack);
    free(pending);
    free(marked);
    mark_stack     = NULL;
    pending        = NULL;
    marked         = NULL;
    collector_room = 0;
    mark_capacity  = 0;
}

/*
 *  Room for `want' entries in all three, or 0 with what there was kept.
 *  A quarter over what is wanted when they grow, so that a limit creeping
 *  up allocation by allocation does not reallocate at every collection;
 *  shrunk once they hold more than four times what is wanted.
 */
static int
collector_arrays_cover(uint32_t want)
{
    uint64_t    room;
    st_oop     *s;
    st_oop     *e;
    uint8_t    *m;

    if (want <= collector_room) {
        if (collector_room / 4u <= want || collector_room <= GC_THRESHOLD_FLOOR)
            return 1;
        /*
         *  A shrink, by realloc, which keeps the old block when it cannot
         *  move -- these must never be lost on the way down.
         */
        room = (uint64_t) want + want / 4u;
        s = (st_oop *) realloc(mark_stack, (size_t) room * sizeof *s);
        if (s)
            mark_stack = s;
        e = (st_oop *) realloc(pending, (size_t) room * sizeof *e);
        if (e)
            pending = e;
        m = (uint8_t *) realloc(marked, (size_t) room);
        if (m)
            marked = m;
        if (s && e && m)
            collector_room = (uint32_t) room;
        return 1;
    }
    /*
     *  Growing, the old ones go first: they cannot serve this collection,
     *  and what they held is room for the new.
     */
    collector_arrays_free();
    room = (uint64_t) want + want / 4u;
    if (room > (uint64_t) UINT32_MAX)
        room = UINT32_MAX;
    s = (st_oop *) malloc((size_t) room * sizeof *s);
    e = (st_oop *) malloc((size_t) room * sizeof *e);
    m = (uint8_t *) malloc((size_t) room);
    if (!s || !e || !m) {
        free(s);
        free(e);
        free(m);
        return 0;
    }
    mark_stack     = s;
    pending        = e;
    marked         = m;
    collector_room = (uint32_t) room;
    return 1;
}

void
OM_set_root_provider(om_root_provider provider)
{
    root_provider = provider;
}

static void
mark_visit(st_oop p)
{
    uint32_t    index;

    if (!OM_is_object(p))
        return;
    /*
     *  Each visit is a count, and four billion slots naming one object
     *  would wrap it here as at OM_increase_ref_object: the same ceiling
     *  (Bugs11 SIDE-17).
     */
    if ((unsigned) ST_fetch_add_relaxed(OM_refcount_of(p), 1)
            >= OM_COUNT_CEILING)
        ST_fetch_sub_relaxed(OM_refcount_of(p), 1);
    index = (uint32_t) (p >> 1);
    if (index >= mark_capacity || marked[index])
        return;
    marked[index] = 1;
    if (mark_top < mark_capacity)
        mark_stack[mark_top++] = p;
}

/*  Reached by this collection's walk -- not "has a count", see marked.  */
static int
was_marked(st_oop p)
{
    uint32_t    index = (uint32_t) (p >> 1);

    return index < mark_capacity && marked[index];
}

/*
 *  Walk everything the mark stack names, counting as it goes.
 *
 *  A function rather than a loop in line because it is entered more than
 *  once: an ephemeron whose key turns out to be reachable adds work after
 *  the first walk has run dry, and that work has to be walked the same way.
 */
static void
drain_mark_stack(void)
{
    while (mark_top > 0) {
        st_oop      p = mark_stack[--mark_top];
        om_header  *head = OM_head(p);
        uint32_t    i;

        mark_visit(head->class_oop);

        /*
         *  A CompiledMethod is flagged non-pointer because its body is
         *  bytecodes, but its leading words are the header and literal
         *  frame, and those are object pointers.  Missing them frees every
         *  selector and global binding reachable only from a method.
         */
        if (head->class_oop == ST_CLASS_COMPILED_METHOD) {
            /*
             *  A method is a byte object, so its size counts bytes while the
             *  header and literals are read as pointers.  The bound has to
             *  be in pointer-sized slots or the walk runs eight times too
             *  far off the end.
             */
            uint32_t    slots = head->size / (uint32_t) sizeof(st_oop);
            uint32_t    literals;

            if (slots == 0)
                continue;
            literals = (uint32_t) ((OM_fetch_pointer(0, p) >> 1) & 63);
            for (i = 0; i <= literals && i < slots; ++i)
                mark_visit(OM_fetch_pointer(i, p));
            continue;
        }
        if (!(head->flags & ST_FMT_POINTERS))
            continue;
        /*
         *  An ephemeron is set aside rather than walked.  Its first field is
         *  its KEY, and every field of it -- the key included -- is strong
         *  if and only if the key is reachable some other way.  That is not
         *  a question one pass can answer, because the other way may itself
         *  run through an ephemeron, so the answer is a fixed point and it
         *  is computed below in ephemerons_reached.
         */
        if (head->flags & ST_FMT_EPHEMERON) {
            if (pending_top < mark_capacity)
                pending[pending_top++] = p;
            continue;
        }
        if (head->flags & ST_FMT_WEAK) {
            /*
             *  A weak object's indexed fields are deliberately not visited.
             *  That is the whole mechanism: what only a weak reference
             *  points at ends the walk with a count of zero and is
             *  collected, and the reference is nilled below.
             */
            uint32_t    fixed = weak_fixed_fields(head);

            for (i = 0; i < fixed && i < head->size; ++i)
                mark_visit(ST_oop_load(&((st_oop *) (head + 1))[i]));
            continue;
        }
        /*
         *  A context is marked only as far as its stack pointer.
         *
         *  Everything above it is a slot some earlier send used and no
         *  longer owns, and marking those kept whatever they happened to
         *  hold alive -- which defeats a weak reference made in the very
         *  frame that dropped its last strong one, and is exactly what
         *  Pharo's WeakSet tests do.  Every worker writes its registers
         *  back into its context on the way into the safepoint, so the
         *  stack pointer read here is current and not the one from the last
         *  context switch.
         *
         *  The dead slots are then NILLED rather than left alone, and that
         *  is not tidiness.  OM_deallocate releases every field of an
         *  object; a stale slot pointing at something this collection is
         *  about to free would, when the context itself died later,
         *  decrement a count belonging to whatever had since been given
         *  that table entry.  Marking precisely and releasing imprecisely
         *  is the combination that corrupts.
         */
        if (head->class_oop == ST_CLASS_METHOD_CONTEXT
         || head->class_oop == ST_CLASS_BLOCK_CONTEXT) {
            st_oop     *slots = (st_oop *) (head + 1);
            uint32_t    live  = head->size;

            if (head->size > OM_CTX_SP_FIELD) {
                st_oop  sp = ST_oop_load(&slots[OM_CTX_SP_FIELD]);

                if (OM_is_int(sp)) {
                    st_int      n = OM_int_value(sp);

                    /*
                     *  Compared whole, then narrowed (Bugs08 INTERP-1).
                     *  `(uint32_t) n' made an sp of 2^32 into 0, and the
                     *  walk stopped at the temporaries: every slot above
                     *  was a reference the collector did not visit, in a
                     *  context the image could still read with instVarAt:.
                     */
                    if (n < 0)
                        n = 0;
                    if ((uint64_t) n + OM_CTX_TEMP_FRAME_START < live)
                        live = (uint32_t) n + OM_CTX_TEMP_FRAME_START;
                }
            }
            for (i = 0; i < live; ++i)
                mark_visit(ST_oop_load(&slots[i]));
            for (; i < head->size; ++i)
                ST_oop_store(&slots[i], ST_NIL);
            continue;
        }
        for (i = 0; i < head->size; ++i)
            mark_visit(ST_oop_load(&((st_oop *) (head + 1))[i]));
    }
}

/*
 *  Ephemerons whose key survived, to a fixed point.
 *
 *  Each round looks for a set-aside ephemeron whose key is now counted --
 *  reachable by something that is not an ephemeron slot -- and walks it,
 *  which may make another ephemeron's key reachable, which is why this
 *  repeats until a round finds nothing.  Whatever is left has a key nothing
 *  else holds, and neither the key nor anything reachable only through that
 *  ephemeron is alive.
 */
static void
ephemerons_reached(void)
{
    uint32_t    i;
    int         progress = 1;

    while (progress) {
        progress = 0;
        for (i = 0; i < pending_top; ++i) {
            st_oop      p = pending[i];
            om_header  *head;
            st_oop      key;
            uint32_t    j;

            if (p == ST_OOP_INVALID)
                continue;
            head = OM_head(p);
            key  = head->size > 0
                 ? ST_oop_load(&((st_oop *) (head + 1))[0])
                 : ST_NIL;
            /*
             *  A key that is not an object -- nil, a SmallInteger -- cannot
             *  die, so the ephemeron is simply strong.
             */
            if (OM_is_object(key)
             && ST_load_relaxed(OM_refcount_of(key)) == 0)
                continue;
            pending[i] = ST_OOP_INVALID;
            progress   = 1;
            for (j = 0; j < head->size; ++j)
                mark_visit(ST_oop_load(&((st_oop *) (head + 1))[j]));
            drain_mark_stack();
        }
    }
}

/*
 *  Ephemerons whose key did NOT survive: queue them to be mourned, and give
 *  them one more cycle of life so that the message can say something.
 *
 *  This used to nil the key and stop, which is half a mechanism.  The
 *  reachability half was right -- the key was reclaimed, and so was
 *  everything only the ephemeron named -- but the object that was supposed
 *  to hear about it never did, so a WeakKeyDictionary kept every entry it
 *  had ever been given, with a nil where its key used to be, for ever
 *  (Bugs4 MEM-2).  The only thing that can take a WeakKeyAssociation out of
 *  its dictionary is the association, in Smalltalk, sending removeKey: to
 *  the container it remembers -- and it needs the KEY to say which entry.
 *
 *  So the key is not nilled.  The ephemeron and everything it names are
 *  marked instead, which keeps the key addressable for exactly as long as
 *  the queue holds the ephemeron, and the queue is a root until the
 *  finalization process has taken it.  The next collection after that finds
 *  nothing holding either and reclaims both.
 *
 *  Resurrecting one ephemeron can make another's key reachable -- two
 *  associations in one dictionary, each keyed on something the other's
 *  value names -- and that second one is then alive and must not be mourned
 *  this cycle.  So each round re-runs the reachability fixed point and
 *  looks again, until a round queues nothing.
 */
static void
ephemerons_mourned(void)
{
    for (;;) {
        uint32_t    i;
        uint32_t    limit  = pending_top;
        int         queued = 0;

        /*
         *  Everything the fixed point left is decided together, before any
         *  of it is marked.  Two associations in one dictionary can be
         *  keyed on things the other's value names -- a cycle that runs
         *  through ephemeron slots and nothing else -- and the fixed point
         *  has already said that the whole cluster is unreachable.  Taken
         *  one at a time, the first one's resurrection would make the
         *  second one's key reachable and spare it a cycle it does not
         *  deserve; taken together they are what they are, which is dead.
         */
        for (i = 0; i < limit; ++i) {
            st_oop      p = pending[i];
            om_header  *head;
            uint32_t    j;

            if (p == ST_OOP_INVALID)
                continue;
            pending[i] = ST_OOP_INVALID;
            /*
             *  An ephemeron nothing reaches is not mourned: there is
             *  nobody left to hear the message, and resurrecting it would
             *  keep a dead dictionary's dead keys alive one cycle at a
             *  time for ever.  It is simply swept.
             */
            if (ST_load_relaxed(OM_refcount_of(p)) == 0)
                continue;
            head   = OM_head(p);
            queued = 1;
            /*
             *  Fired once, and then it is an ordinary object.
             *
             *  Nothing else could end it.  The queue holds the ephemeron
             *  until the image has been told, and it is a root while it
             *  does -- so the very next collection would find the same
             *  ephemeron with the same dead key and queue it again, and
             *  the one after that, for as long as anything referred to it.
             *  A WeakKeyAssociation survives its own mourning for exactly
             *  as long as it takes removeKey: to run, and that is enough
             *  to be told twice.  Clearing the bit is what Spur does with
             *  a fired ephemeron and says the same thing: this key has
             *  been reported dead, and from here on it is held the way any
             *  other instance variable is.
             */
            head->flags &= ~(uint32_t) ST_FMT_EPHEMERON;
            OM_mourn_queue_add(p);
            ++st_om_ephemerons_mourned;
            for (j = 0; j < head->size; ++j)
                mark_visit(ST_oop_load(&((st_oop *) (head + 1))[j]));
        }
        if (!queued)
            break;
        drain_mark_stack();
        /*
         *  What the resurrection reached may include ephemerons nothing
         *  had walked before, set aside by the drain just now.  Those get
         *  the reachability question asked of them, and whatever is still
         *  standing after it goes round again.
         */
        ephemerons_reached();
        if (pending_top == limit)
            break;
    }
}

static uint32_t
collect_at_safepoint(void *unused)
{
    uint32_t    index;
    uint32_t    reclaimed = 0;
    uint32_t    walked;

    int64_t     t0 = 0, t1 = 0, t2 = 0, t3 = 0;
    int         report = ST_env_switch("ST_COLLECT_LOG");

    (void) unused;
    /*
     *  The working arrays before anything else, and above all before the
     *  magazines are drained: a collection that cannot have them must
     *  leave the retirement buckets to free by epoch, not forget them
     *  (Bugs08 OM-3; see collector_room).  The drain does not move the
     *  limit, so the size taken here is the size the walk needs.
     */
    {
        uint32_t    want = (uint32_t) ST_load_relaxed(&st_om_table_limit) + 1;

        if (!collector_arrays_cover(want)) {
            if (!collector_refused)
                fprintf(stderr, "st2026: a collection could not run: no memory"
                                " for its mark arrays (%u entries, %llu"
                                " bytes); objects dropped in cycles are not"
                                " reclaimed until it can\n", want,
                        (unsigned long long) want * (2u * sizeof (st_oop) + 1u));
            collector_refused = 1;
            return 0;
        }
        collector_refused = 0;
        mark_capacity = want;
    }
    ++st_om_collections;
    ST_store_relaxed(&collections_run, st_om_collections);
    /*
     *  Then, before anything reads the table or the counts: fold in every
     *  worker's deltas and hand back every magazine.  Every worker is
     *  parked, which is the only moment this is safe -- and the only moment
     *  it is correct, because the rebuild at the end of this function
     *  relinks every FREE entry, including the ones the magazines hold.
     */
    magazines_drain();
    if (report)
        t0 = ST_time_monotonic_ns();
    memset(marked, 0, mark_capacity);
    mark_top    = 0;
    pending_top = 0;

    for (index = 1; index < (uint32_t) ST_load_relaxed(&st_om_table_limit); ++index) {
        if (OM_table_get(index)) {
            ST_store_relaxed(&st_om_refcounts[index], 0);
            ST_store_relaxed(&st_om_rises[index], 0);
        }
    }

    if (report)
        t1 = ST_time_monotonic_ns();
    for (index = 2; index <= ST_SELECTOR_CANNOT_INTERPRET; index += 2)
        mark_visit((st_oop) index);
    /*
     *  And the holds a snapshot was taken across (Bugs08 SCHED-6; see
     *  om.h): published for the writer's collection, and loaded for
     *  SCHED_reset to take again.  A root of the collector's own and not
     *  the interpreter's, because the collection the loader runs comes
     *  before any root provider is installed, and the Array is named by
     *  nothing but this slot -- it was reclaimed there, and the slot left
     *  naming a free entry.
     */
    mark_visit(st_om_vm_state[ST_VM_HELD_PROCESSES]);
    if (root_provider)
        root_provider(mark_visit);
    else {
        /*
         *  And, with no root provider -- the collection OM_image_load
         *  makes, before the interpreter has installed one -- every other
         *  slot the image file's header filled (Bugs11 OM-1).  Two of them
         *  are references C holds and nothing in the image need hold: the
         *  display Form primitive 102 made and the Semaphore primitive 93
         *  installed for input, which provide_roots visits once the image
         *  runs.  A Form made the screen and kept by nobody else --
         *  `(DisplayScreen extent: ...) beDisplay', or Display assigned
         *  another Form while the old one is still the screen -- was
         *  reclaimed by the load with the 3,000 Arrays it held, and
         *  ST_interp_init then handed the freed entry to GFX_set_display:
         *  whatever was made in it next was the screen, and the next
         *  `Display beDisplay' let go of a count it never had, and freed
         *  an Array still held in another (`Array with: 2904' read back as
         *  a BlockClosure).  The same went for an input Semaphore held
         *  nowhere else, which a MethodContext's entry took.  Visited here
         *  only when provide_roots will not, so that each is counted once.
         */
        unsigned    slot;

        for (slot = 0; slot < ST_VM_STATE_SLOTS; ++slot)
            if (slot != ST_VM_HELD_PROCESSES)
                mark_visit(st_om_vm_state[slot]);
    }
    /*
     *  And the ephemerons already waiting to be mourned.  They are roots
     *  until the finalization process has taken them: nothing in the image
     *  refers to a mourned WeakKeyAssociation any more -- taking it out of
     *  its dictionary is the whole point of #mourn -- so between the
     *  collection that queued it and the send that tells it, the queue is
     *  the only thing holding it, and its key with it.
     */
    OM_mourn_queue_visit(mark_visit);

    drain_mark_stack();
    ephemerons_reached();
    ephemerons_mourned();

    /*
     *  Nil the weak references to things that did not survive, and COUNT
     *  the ones to things that did.
     *
     *  Between the walk and the sweep, which is the only moment both facts
     *  are available: every count is exact, and nothing has been freed yet,
     *  so a dead target can still be recognised by its zero count rather
     *  than by reading memory that has been handed back.
     *
     *  The counting is not optional.  Outside a collection a weak slot is
     *  an ordinary counted slot: at:put: counts the value it stores and
     *  releases the one it replaces, and OM_deallocate releases every field
     *  of a dying WeakArray.  Only the walk leaves weak slots out, because
     *  that is what lets their targets die.  A survivor's count therefore
     *  came out one short for every weak slot holding it, and the next
     *  overwrite of that slot, or the death of the WeakArray, took a count
     *  that belonged to a strong reference -- `w at: 1 put: x. Smalltalk
     *  garbageCollect. w at: 1 put: nil` freed x while a temporary still
     *  held it, and the next allocation was given x's entry (Bugs5 OM-2).
     *  Adding the count back here makes the collector agree with every
     *  other path, and an image load agrees too: it zeroes the counts and
     *  rebuilds them with this function.
     */
    for (index = 1; index < (uint32_t) ST_load_relaxed(&st_om_table_limit);
         ++index) {
        om_header  *head = OM_table_get(index);
        st_oop     *slots;
        uint32_t    fixed;
        uint32_t    i;

        if (!head || (head->flags & ST_FMT_FREE)
         || !(head->flags & ST_FMT_WEAK))
            continue;
        if (ST_load_relaxed(&st_om_refcounts[index]) == 0)
            continue;               /*  the weak object is itself dying  */
        slots = (st_oop *) (head + 1);
        fixed = weak_fixed_fields(head);
        for (i = fixed; i < head->size; ++i) {
            st_oop      target = ST_oop_load(&slots[i]);
            om_header  *th;

            if (!OM_is_object(target))
                continue;
            th = OM_head(target);
            if (!th || (th->flags & ST_FMT_FREE))
                continue;
            if (ST_load_relaxed(OM_refcount_of(target)) != 0) {
                OM_increase_ref(target);
                continue;
            }
            ST_oop_store(&slots[i], ST_NIL);
            OM_increase_ref(ST_NIL);
            ++st_om_weak_cleared;
        }
    }

    /*
     *  The reserve's holders, while what the walk reached is known and
     *  nothing is freed yet (Bugs07 OM-2; see reserve_prune).
     */
    reserve_prune();
    kept_prune();               /*  Bugs09 OM-2, for the same reason  */

    if (report)
        t2 = ST_time_monotonic_ns();
    for (index = 1; index < (uint32_t) ST_load_relaxed(&st_om_table_limit); ++index) {
        st_oop  p = (st_oop) index << 1;

        /*
         *  The guaranteed pointers are never swept.
         *
         *  Nothing reference-counts them -- see ST_LAST_IMMORTAL_OOP in
         *  om_mt.h for why that is worth an order of magnitude -- so their
         *  counts say nothing about whether anything refers to them, and a
         *  sweep that believed a zero here would free nil.
         */
        if (p <= ST_LAST_IMMORTAL_OOP)
            continue;
        if (!OM_table_get(index))
            continue;
        if (OM_table_get(index)->flags & ST_FMT_FREE)
            continue;
        /*
         *  Every retirement is forgotten at a collection (the buckets are
         *  emptied above) and the count is rebuilt, so the rises begin
         *  again from it: one for a count above zero, the rise its next
         *  retirement will be released against (Bugs08 OM-17).
         */
        if (ST_load_relaxed(&st_om_refcounts[index]) != 0) {
            ST_store_relaxed(&st_om_rises[index], 1);
            continue;
        }
        /*
         *  And not reached, whatever its count says.  The walk reached it
         *  and a thread the safepoint does not park -- the timer letting go
         *  of its Semaphore -- took the count back to zero: it is still
         *  referred to, and freeing it is the fault the mark byte exists to
         *  prevent, from the other side.  Kept: something still refers to
         *  it, and the next collection rebuilds its count.
         */
        if (was_marked(p))
            continue;
        /*
         *  Unreachable.  Release it directly rather than through
         *  OM_deallocate: the counts are already exact, so decrementing its
         *  fields again would corrupt them.
         */
        {
            om_header  *head = OM_table_get(index);

            live_bytes -= (head->flags & ST_FMT_POINTERS)
                            ? (uint64_t) head->size * sizeof(st_oop)
                            : ((head->flags & ST_FMT_WORDS)
                                ? (uint64_t) head->size * sizeof(uint16_t)
                                : head->size);
            --live_objects;
            head = (om_header *) realloc(head, sizeof *head);
            if (!head)
                head = OM_table_get(index);
            head->flags     = ST_FMT_FREE;
            head->size      = 0;
            ST_store_relaxed(&st_om_refcounts[index], 0);
            ST_store_relaxed(&st_om_rises[index], 0);
            OM_table_set(index, head);
            chain_push(index, head);
            ++reclaimed;
        }
        (void) p;
    }
    /*
     *  Give the top of the table back.
     *
     *  st_om_table_limit was a high-water mark that never came down, and
     *  every one of the three passes above is O(limit).  A run that once
     *  had three million objects alive keeps paying for three million
     *  slots for ever: this collection walked 2,989,815 entries to find
     *  14,638 live ones, three times, and that is the whole of the 59 ms
     *  pause -- 20 ms to zero, 20 to mark, 19 to sweep.
     *
     *  Trailing free entries are handed back and the free list is rebuilt
     *  below the new limit, because an index above it must never be handed
     *  out again.  Both walks are bounded by what is actually there rather
     *  than by what once was.
     */
    {
        uint32_t    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);

        walked = limit;

        while (limit > 1) {
            om_header  *head = OM_table_get(limit - 1);

            if (head && !(head->flags & ST_FMT_FREE))
                break;
            free(head);
            OM_table_set(limit - 1, NULL);
            --limit;
        }
        if (limit != (uint32_t) ST_load_relaxed(&st_om_table_limit)) {
            ST_store_release(&st_om_table_limit, limit);
            /*
             *  The old chain may thread through indices that no longer
             *  exist, so it is rebuilt rather than trimmed.  Descending,
             *  so the head ends up lowest and allocation stays compact.
             */
            rebuild_free_chain(limit);
        }

        /*
         *  From what survived, not from where the last survivor sits
         *  (Bugs08 OM-4).  The limit comes down only past trailing free
         *  entries, so one object alive near the top -- the newest one a
         *  loop keeps, any running process's context -- held it where the
         *  garbage had pushed it, and twice the limit doubled the bound at
         *  every collection that object survived: 1M, 2M and 4M entries
         *  with 38,700 objects alive, and a loop making cycles of 1 KB was
         *  killed at 2 GB before its third collection.  The bound gates
         *  only fresh indices, so with it below the limit the free entries
         *  under the limit are used first and the collection comes when
         *  they run out: the table does not grow past what the garbage
         *  already took.  That is what a pinned limit costs and all it
         *  costs -- each collection walks the table to the limit and frees
         *  what lay under it, so the walk is paid for by the allocations it
         *  makes room for.  A live set that really is large still moves the
         *  bound up to meet it -- a collection that finds the table full of
         *  survivors has twice what survived at twice the limit, as before
         *  -- so the retry in instantiate goes on succeeding.
         */
        gc_threshold = (live_objects > st_om_table_size / GC_THRESHOLD_GROWTH)
                        ? st_om_table_size
                        : live_objects * GC_THRESHOLD_GROWTH;
        if (gc_threshold < GC_THRESHOLD_FLOOR)
            gc_threshold = GC_THRESHOLD_FLOOR;
        bytes_bound_from_survivors();
        /*
         *  And take the emergency reserve back if this collection put the
         *  image comfortably under the ceiling it was lifted from.  Here
         *  because a collection is the only thing that can make that true.
         */
        OM_rearm_table_reserve();
    }

    /*  The three arrays are kept for the next collection (OM-3).  */
    st_om_reclaimed += reclaimed;
    /*
     *  And the pages the C allocator is holding for nothing, back to the
     *  system: what this collection and every release before it freed
     *  (Bugs6 OM-4).
     */
    ST_memory_trim();
    if (ST_env_switch("ST_GC_LOG"))
        fprintf(stderr, "  gc #%u reclaimed %u; %u live objects holding"
                        " %llu bytes\n",
                st_om_collections, reclaimed, live_objects,
                (unsigned long long) live_bytes);
    if (report) {
        t3 = ST_time_monotonic_ns();
        fprintf(stderr, "st2026: collect %u entries (now %u), %llu live: "
                        "zero %.1f ms, mark %.1f ms, sweep %.1f ms, "
                        "freed %u\n",
                (unsigned) walked,
                (unsigned) ST_load_relaxed(&st_om_table_limit),
                (unsigned long long) live_objects,
                (double) (t1 - t0) / 1e6, (double) (t2 - t1) / 1e6,
                (double) (t3 - t2) / 1e6, reclaimed);
    }
    return reclaimed;
}

/*
 *  A collection rewrites every reference count and frees object bodies, so
 *  no mutator may be running.  Parking them all is what the safepoint
 *  protocol is for.
 */
uint32_t
OM_collect(void)
{
    uint32_t    reclaimed = WORKER_at_safepoint(collect_at_safepoint, NULL);

    /*
     *  The finalization process is woken here rather than inside the
     *  safepoint, and the difference is not tidiness.  A queued semaphore
     *  signal is delivered by a worker at a bytecode boundary; inside the
     *  safepoint every worker is parked and no boundary is coming until
     *  this function returns.  Signalling from in there would post to a
     *  queue nobody is going to read for as long as it takes to get out of
     *  the place that posted it.
     */
    OM_mourn_wake();
    return reclaimed;
}

/*
 *  Thread every FREE entry below `limit' onto the chain, from scratch.
 *  Descending, so the head ends up lowest and allocation stays compact.
 *  Only where nothing else is touching the table: inside a collection, or
 *  before any worker exists.
 */
static void
rebuild_free_chain(uint32_t limit)
{
    uint32_t    i;

    free_head   = FREE_END;
    lifted_head = FREE_END;
    free_count  = 0;
    for (i = limit; i-- > 1; ) {
        om_header  *head = OM_table_get(i);

        if (head && (head->flags & ST_FMT_FREE))
            chain_push(i, head);
    }
}

/*
 *  The loader's holes, onto the chain.
 *
 *  An image file has a hole for every entry that was free when it was
 *  written, and the loader keeps a FREE header in each so the index stays
 *  reserved -- with its class field zero, which is FREE_END, so on no chain
 *  at all.  The collection at the end of the load rebuilds the chain only
 *  when it can lower the limit, and a live object at the top of the table
 *  stops that.  So every hole a loaded image came with was unusable for
 *  the life of the run: the shipped image has 217,000 of them under a
 *  limit of 255,000, and under ST_MAX_OBJECTS=262144 a runaway found the
 *  chain empty with three quarters of the table free and collected for
 *  ever, reclaiming nothing (Bugs5 OM-8, found alongside).  At the default
 *  ceiling the table simply grew past them, which is why it was never seen.
 */
void
OM_rebuild_free_chain(void)
{
    rebuild_free_chain((uint32_t) ST_load_relaxed(&st_om_table_limit));
}

/*
 *  One safepoint for a collection and whatever has to see its result
 *  undisturbed.
 *
 *  The image writer collected through OM_collect and then wrote, and
 *  OM_collect's safepoint ended in between: the workers SCHED_freeze had
 *  idled went on draining timer and socket signals, and every drain is
 *  SCHED_synchronous_signal moving a process from a Semaphore to a ready
 *  list.  A timer that fired half way through the write could save the
 *  Semaphore from before the move and the Process from after it (Bugs5
 *  OM-14).  A freeze is not a safepoint and cannot be made one -- the
 *  writer needs a safepoint of its own for the collection, and two would
 *  be a requester waiting for itself -- so the write goes INSIDE the
 *  collection's.  Nothing runs Smalltalk while an image is being written
 *  anyway; parked is merely idle made exact.
 */
typedef struct {
    uint32_t  (*fn)(void *user);
    void       *user;
} om_collect_then_args;

static uint32_t
collect_then_at_safepoint(void *user)
{
    om_collect_then_args  *a = (om_collect_then_args *) user;

    (void) collect_at_safepoint(NULL);
    return a->fn(a->user);
}

uint32_t
OM_collect_then(uint32_t (*fn)(void *user), void *user)
{
    om_collect_then_args    a;
    uint32_t                result;

    a.fn   = fn;
    a.user = user;
    result = WORKER_at_safepoint(collect_then_at_safepoint, &a);
    /*  Outside, for the reason OM_collect gives.  */
    OM_mourn_wake();
    return result;
}

/*
 *  Count what the table already holds.
 *
 *  live_objects and live_bytes are kept by the allocator and the sweep, and
 *  a loaded image is neither: OM_init sets them to zero and OM_image_load
 *  then puts a million objects in the table behind their backs.  The first
 *  sweep decremented from zero and the GC log said "4294967182 live
 *  objects" for the rest of the run (Bugs4 MEM-4).  Nothing decides
 *  anything on these two -- they are a diagnostic and an answer to
 *  Smalltalk core -- which is why it took an audit to notice, and is no
 *  reason to leave a counter saying something that is not true.
 */
void
OM_recount_live(void)
{
    uint32_t    index;
    uint32_t    limit = (uint32_t) ST_load_relaxed(&st_om_table_limit);

    live_objects = 0;
    live_bytes   = 0;
    for (index = 1; index < limit; ++index) {
        om_header  *head = OM_table_get(index);

        if (!head || (head->flags & ST_FMT_FREE))
            continue;
        ++live_objects;
        live_bytes += (head->flags & ST_FMT_POINTERS)
                        ? (uint64_t) head->size * sizeof(st_oop)
                        : ((head->flags & ST_FMT_WORDS)
                            ? (uint64_t) head->size * sizeof(uint16_t)
                            : head->size);
    }
    /*
     *  And now that a decision rests on live_bytes (KERNA-14), the loaded
     *  image is what the first byte bound grows from, as a collection's
     *  survivors are for every later one.
     */
    bytes_bound_from_survivors();
}
