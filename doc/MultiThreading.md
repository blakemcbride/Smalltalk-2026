# Multi-Threading

How Smalltalk-2026 runs bytecodes on more than one CPU.

This is the description of the mechanism. The *contract* — what the change
does to the meaning of Smalltalk programs — is `doc/CONCURRENCY.md`, and it is
normative. Read that one before writing Smalltalk for this system; read this
one before changing the VM.

---

## The claim

Every production Smalltalk — Squeak, Pharo, Cuis, VisualWorks, GNU Smalltalk —
multiplexes its `Process` objects onto a single OS thread. `Process`,
`ProcessorScheduler` and `Semaphore` are all real, and they buy concurrency,
never parallelism. Here, several native threads each hold their own
interpreter registers and send messages into one shared object memory at the
same time.

That single sentence is the source of every design decision below. Nothing
about it is free: a shared mutable heap under real threads breaks reference
counting, breaks the Blue Book's implicit mutual exclusion, and turns two
previously trivial operations — freeing an object and growing a table — into
protocol problems.

---

## The thread map

```
Thread 0        Owns SDL: the only thread that reads events or presents
                pixels.  Under -run it also runs the desktop's interpreter,
                in slices, pumping SDL between them.

Threads 1..N    Under -serve: Smalltalk workers, N = 4 x CPUs (at most 63,
                -workers N to choose).  Run bytecodes, allocate, poll
                safepoints.  NEVER call SDL video.
```

Thread 0 is not a worker, and that is not a stylistic choice:

- A worker parked in a garbage-collection safepoint at the moment the window
  server wants an answer deadlocks the compositor.
- `SDL_PumpEvents`, `SDL_WaitEvent`, `SDL_CreateRenderer` and
  `SDL_LockTexture` are documented main-thread-only.
- On macOS "main thread" means *the thread that entered `main()`*, because the
  Cocoa run loop is bound to it. That is not negotiable and no amount of
  care on our side changes it.

Workers reach thread 0 through `SDL_PushEvent`, which SDL documents as
thread-safe. Nothing goes the other way except through the object memory.

`ST_cpu_count()` reports the machine; `WORKER_start(0, ...)` reserves one core
for the pump and starts a worker on each of the rest.

---

## What is per-thread, and what is shared

| State | Where it lives |
|---|---|
| Interpreter registers — active context, IP, SP, receiver, method | `_Thread_local st_interp st_vm` |
| Which worker am I | `_Thread_local st_worker *current_worker` |
| Object table, object bodies, every Smalltalk object | shared, one copy |
| The safepoint flag | one atomic int, read by every worker |

`st_vm` being thread-local is the whole of what makes an interpreter
re-entrant across threads: `ST_interp_run` compiles to code that touches its
own thread's registers and the shared object memory, and nothing else.

The collector has to find every thread's stack, so a thread announces itself:

```c
void ST_interp_register(void);      /*  publishes &st_vm  */
void ST_interp_unregister(void);
```

These write a fixed table of atomic slots by compare-and-swap. The table is
deliberately **not** mutex-guarded. The collector reads it with every mutator
parked, but a thread on its way *out* of the pool is not parked — it has
stopped polling and is unregistering. A mutex there would let the collector
hold a lock while waiting for a thread that is blocked on it. Atomic slots
avoid the question entirely.

The root walk visits `vm->active_context` for every registered interpreter.
Missing one entry frees another thread's entire stack.

---

## The object memory under threads

### Why there is still an object table

Spur and every other modern VM dropped the object table for direct pointers,
because the indirection costs a load. Under threading the trade inverts:

| Operation | Object table | Direct pointers |
|---|---|---|
| `become:` | one swap of two table entries | stop-the-world heap-wide scan |
| Pinning for SDL / FFI | free — the entry *is* the identity | explicit pin lists |
| Compaction | move the body, update one entry | rewrite every referring slot |
| Per-object metadata | the entry is its natural home | widen every object header |
| Field access | one extra indirection | direct |

We pay one indirection per dereference to make identity mutation atomic. In a
system where a developer recompiles a class while eight threads are executing
its methods, that is architecture, not micro-optimization.

### The table itself

```c
extern st_atomic_ptr   *st_om_table;        /*  4M slots, allocated once  */
extern st_atomic_uint   st_om_table_limit;  /*  first index past the used range  */
```

Two properties matter, and both are threading requirements rather than
simplifications:

**The table starts at four million entries and grows in place.** Other
threads index it without a lock, since taking one on every field access would
defeat the point of having a table, and not all of them are workers: the delay
timer and the network thread look objects up and count them on every delivery,
and no safepoint parks them. So the table never moves. Its two arrays — the
slots and the counts beside them — are reserved whole, as address space, when
the object memory starts, and growing commits more of that reservation
(`ST_vm_reserve` and `ST_vm_commit` in the port layer: `mmap`/`mprotect`, or
`VirtualAlloc`). Growth still runs through `WORKER_at_safepoint`, which is what
lets two workers that both find the table full grow it one after the other. It
used to be a `realloc` at that safepoint, which moved the arrays under the two
threads the safepoint does not stop (Bugs07 OM-8).

Four million *was* the ceiling, and it was the wrong one. A table of four
million entries is four million live objects however much memory the machine
has, and the message a program got when it crossed the line said so: `out of
memory activating a method: 282316026 words and 0 object table entries free`
— two hundred and eighty-two million words of heap still free, and the process
gone. Two ordinary mistakes reach it: recursion about five million frames deep,
and `printString` of a structure that contains itself.

There is still a ceiling, now a variable rather than a constant: sixteen times
the starting size, and `ST_MAX_OBJECTS` in the environment moves it, down to a
floor of 262144 — a lower number is the floor, and a value that is not a whole
decimal number (`1e6`, `-5`) is named on standard error and the default kept;
a ceiling below the starting size starts the table there. A ceiling
is wanted — growing until `malloc` says no means a runaway takes the machine
rather than the image, and on a server that is other people's processes.
The whole range is reserved when the object memory starts — twelve bytes of
*address space* per possible object, the table's slot and its count — and
committed as the table grows, with nothing resident until a slot is touched,
because the pages arrive on first write; so the ceiling itself costs nothing,
and the table never moves. That matters beyond memory: the delay timer and the
network thread, which no safepoint stops, look objects up and count them while
the table grows.

A worker with nothing to run decides that every process is blocked when every
worker has been idle for ten milliseconds with no delay armed, no socket waited
on and no snapshot freezing the pool, and at no other time: there is no clock
behind that criterion. A five-minute backstop used to sit behind it, with
`ST_IDLE_BACKSTOP_SECONDS` to shorten it for a test, but once a look that finds
a worker running Smalltalk started its count again the count could never pass
the hundred all-idle looks that end the wait first, so it was removed and the
variable with it (Bugs10 SCHED-4).

A look counts only when nothing is in flight, either (Bugs11 SCHED-2): no
signal in the asynchronous queue, none drained from it and not yet delivered
(`async_in_hand`, raised under the queue's lock before the queue is emptied
and lowered once each waiter has landed), and no worker's hands holding a
process it has taken off a list or been nominated. An idle worker carries a
wake in exactly those places between its drain and leaving the wait, and is
counted idle all the while; a host that took it off the core there for ten
milliseconds let the others see every worker idle, the timer fired, no socket
armed and an empty queue, and stop the image as blocked while a process was
being woken. `ST_IDLE_STALL_MS=<ms>` makes every idle worker that has just
taken a signal or a process sleep that long, standing in for the host, for
test_serve_faults' check; nothing else reads it. The socket layer disarms a
socket with release after its signal is queued, and the hook reads the count
with acquire, so a spent arm is never seen before the signal it queued.

The counts beside the table grow with it, through the same function, and that
is not tidiness: the image loader used to double `st_om_table` until it covered
the image's own limit and leave `st_om_refcounts` at the size `OM_init` gave
it, so an image with more than four million objects would have written past the
end of the counts. It was unreachable only because the fixed ceiling stopped
such an image from being built.

The loader grows the table to the limit the image was written with even when
that is above the ceiling, as far as the reservation reaches (the ceiling and
every reserve lift above it), and leaves the ceiling where it is. A handled
`OutOfMemory` leaves whatever its handler kept above the ceiling, and the
limit with it, for as long as that lives; a snapshot taken then is loaded into
exactly the state it was written in, by the same VM with the same settings
(Bugs08 OM-2). Only an image written under a larger ceiling than the
reservation can hold is refused, and the message names `ST_MAX_OBJECTS`.
The free entries between the ceiling and that limit are on a chain of their
own, which only a process holding a lift draws from: given back to every
process, they were room past the ceiling for whichever process came next, and
a loop told once a turn had its room grow by what each handler before it had
made (Bugs10 SIDE-38).

A segmented table — a fixed directory of fixed-size chunks, so growth adds a
chunk and never moves an existing one — would not move either, but it is a
change to the hot path in `OM_table_get`; the reservation is not.

**The slots are atomic**, because they are written under `table_lock` but read
without it on every single dereference. Publishing a *new* entry is ordered by
the release store to `st_om_table_limit`. Slot *reuse* is not: handing a freed
index to the next allocation stores `NULL` and then a fresh header into a slot
another thread may be reading at that instant. A plain pointer there is a data
race, and the thread sanitizer reported it about one run in four.

The publication order is worth stating explicitly, because getting it backwards
is invisible in testing:

```
    claim an index  ->  store the header into the slot  ->  release the limit
```

A reader that sees the new limit is guaranteed by the release/acquire pair to
see the header behind it. `OM_is_object` loads the limit with acquire for
exactly this reason.

### Field access

```c
static inline st_oop ST_oop_load (const st_oop *slot);   /*  relaxed atomic  */
static inline void   ST_oop_store(st_oop *slot, st_oop);  /*  relaxed atomic  */
```

Relaxed is the correct strength, and the reasoning is the whole of what the
object memory promises under concurrency. What must never happen is a **torn**
value — half of one pointer and half of another, which would be neither object
and would send a message to nothing. A relaxed atomic promises exactly that
and nothing more. *Ordering between fields is the program's business*, and
`CONCURRENCY.md` says so in as many words.

So: the object memory never tears. Headers, table entries and an object's
class are always consistent. Two threads racing on the same instance variable
get one of the two values written, never a mixture — and no more than that is
guaranteed.

### `become:`

```c
void OM_swap_identities(st_oop a, st_oop b);
```

The bodies stay where they are; only the two table entries move. No reference
anywhere in the heap is found or rewritten, so no thread can observe a
half-completed `become:`. Reference counts belong to the identity rather than
to the body, so they are put back after the swap.

### The identity hash

`OM_identity_hash(p)` reads a per-object field assigned at allocation from an
atomic counter, and is stable across collection and across a snapshot. It has
to be, because the *image* hashes: `MethodDictionary>>findKeyOrNil:` probes
from `key asOop \\ length + 1`, and `IdentityDictionary>>findKeyOrNil:` from
the same number mixed. A method dictionary filled from slot zero is
perfectly good to the interpreter, which scans, and completely invisible to the
image, which hashes. Primitive 75 answers this value and nothing else may
compute it differently.

---

## Reference counting becomes a hint

This is the most consequential thing threading did to the object memory, and it
is worth stating plainly:

> **With a worker pool running, dropping the last reference does not free the
> object.**

`OM_decrease_ref` still maintains the count — acquire-release on the decrement,
so the thread that reaches zero sees every write another thread made before
releasing its own reference. But it reclaims nothing:

```c
    if (WORKER_count() == 0)
        OM_deallocate(p);
```

Another thread can be holding the same object pointer and be about to
dereference it. It has not *stored* a reference, so no count protects it, and a
thread that reclaimed the body would pull it out from under the reader. This is
the hazard that makes reference counting insufficient for a shared mutable heap
however carefully the counts are maintained — it is not a bug in the counting,
it is a property of counting.

So with threads running, reclamation is deferred to the next collection, which
happens at a safepoint where by construction nobody is reading. Reference
counting becomes *a hint about when collecting is worthwhile*, rather than the
mechanism that reclaims. The single-threaded builds keep the Blue Book's
immediate reclamation, because there the count is sufficient.

The corollary is the rule the bootstrap ignored for months:

> **A reference held only in C protects nothing.** The marking collector zeroes
> every count and recomputes it from the root walk. If your object is not
> visited, `OM_increase_ref` on it is a decoration.

---

## Safepoints

A collection cannot run while another thread is midway through a bytecode, so
every worker must reach a point where its registers are consistent and its
roots are known.

Three mechanisms exist. We use the first:

| Mechanism | Used by | Why not here |
|---|---|---|
| **Polled flag in the dispatch loop** | **this VM** | — |
| POSIX signals | Boehm, MPS | Windows has no signal-based thread suspension at all |
| `mprotect`ed guard page | HotSpot, OCaml | same Windows problem, plus it collides with debuggers and sanitizers |

Polling also wins on the merits. It costs almost nothing against the price of
interpreting a bytecode. And decisively, it yields **precise roots**: at a poll
we know exactly which context slots hold object pointers. Precise roots are
what make a moving, compacting collector possible later; conservative stack
scanning would foreclose that permanently.

The poll site is one line at the top of the dispatch loop, before the bytecode
is fetched, where the registers are known consistent:

```c
    WORKER_poll();
```

and the fast path is a single relaxed load:

```c
static inline void
WORKER_poll(void)
{
    if (ST_load_relaxed(&st_safepoint_requested) != 0)
        WORKER_poll_slow();
}
```

Polling once per bytecode bounds the time-to-safepoint: no bytecode sequence
can run indefinitely without passing one. `worker.h`'s design note describes
polling at sends and backward jumps, which is the cheapest placement that still
bounds it; the loop as written polls every bytecode, which is stricter, and
narrowing it is a Phase 9 measurement rather than a correctness question.

### The protocol

```
    requester                             worker
    ---------                             ------
    lock                                  ...running...
    st_safepoint_requested = 1            poll sees it
    wait until parked == needed           lock; at_safepoint = 1; parked++
                                          broadcast; wait for the flag to clear
    ...collect...                         (parked)
    st_safepoint_requested = 0            wakes; at_safepoint = 0; parked--
    broadcast                             ...running...
```

One mutex and two condition variables coordinate the whole thing, and the fast
path never touches any of them. A condition variable rather than a spin: a
collection can take a while, and burning a core to notice its end sooner is the
wrong trade on a machine whose entire purpose is to spend its cores on
Smalltalk.

`WORKER_at_safepoint(fn, user)` is the wrapper — request, run, release — and
`OM_collect()` is written in terms of it.

Two exclusions from the wait, both required for the protocol to *terminate*:

- **A worker that has finished** will never poll again, so waiting for it hangs
  forever.
- **The requester itself**, which is a worker in the common case — a collection
  is triggered by whoever ran out of room — and which plainly will not park
  while it is the one waiting. Counting yourself is a deadlock that stays
  hidden until a worker, rather than the main thread, asks for a safepoint.

### The bug that taught the rest of it

The exclusion for a finished worker and the requirement to wait for an
unstarted one are *opposite obligations*, and originally one flag carried both.

`WORKER_start` publishes `worker_count` before creating any thread, so the
requester walks every slot. Each worker then announced itself by setting its
own `running` flag as its first instruction. In between, a worker that had been
created and had not yet reached that instruction read `running == 0` — the same
thing a *finished* worker reads. So the requester skipped it, collected, and
that worker's first act was to allocate into the table being swept. The object
it made had no references yet, so the collector reclaimed it and handed its
table slot to the next allocation, which freed the body its creator was still
initialising.

Two lessons generalise, and both are now enforced in code:

1. **Not-yet-started and already-finished are opposite obligations, and one
   flag cannot carry both.** Workers have `running` *and* `exited`, and are
   marked running by `WORKER_start` *before* the thread is created. Counting an
   unstarted worker costs at most a short wait, because it will reach a poll —
   polling is what the interpreter loop does.

2. **Assert the invariant, not its consequences.** As a corrupted-memory
   symptom this reproduced about twice in twenty-five runs under ASAN, in a
   different place each time. `WORKER_unparked_count()` checks the property
   itself from inside the safepoint — *nobody else is running* — and catches
   the same bug on every single run.

`ST_SAFEPOINT_LOG=1` in the environment makes a stalled safepoint print which
workers it is still waiting for, once a second.

---

## Collection

`OM_collect()` runs entirely inside a safepoint. It is a mark-and-recount
collector, not a mark-and-sweep of a separate bit:

1. Zero every reference count in the table.
2. Visit the roots, incrementing as it goes; push newly-reached objects.
3. Drain the mark stack, following class pointers and pointer fields — and the
   header and literal frame of a `CompiledMethod`, which is flagged
   non-pointer because its body is bytecodes. Missing those frees every
   selector and global binding reachable only from a method.
4. Anything still at zero is unreachable: release it directly rather than
   through `OM_deallocate`, because the counts are now exact and decrementing
   its fields again would corrupt them.

The count is therefore *rebuilt*, which is why the root walk is the definition
of liveness and a C-held reference is not.

The collection's working arrays — the mark stack, the list of ephemerons met,
and a mark byte per entry — are kept from one collection to the next and
grown only when the table's limit passes them, because the collection asked
for when `malloc` has said no is the one that most needs to run: with the
limit where the last collection left it, it allocates nothing. When they do
have to grow they are had before anything else, so a collection that cannot
have them changes nothing — every worker's retirement buckets go on freeing by
epoch — and prints `a collection could not run` on stderr (Bugs08 OM-3).

The roots are:

- the guaranteed object pointers (`nil` through `cannotInterpret`),
- **every registered interpreter's active context** — not just the collecting
  thread's,
- every registered interpreter's active and nominated process, and the
  collecting thread's own registers -- active context, active and
  nominated process, compiles and held variables -- when it is not
  registered. Each is visited once: every visit is a count, and the
  collecting thread's were visited a second time when it was registered,
  so its active context and its nominee came out of every collection one
  count above their holders and its stack outlived the return that let go
  of it, until the next collection (Bugs11 SIDE-16). The register naming
  the active process holds a count,
  which the next switch away lets go of; a walk that skips it leaves the
  process one count short after the collection, and freed while it is still
  queued after the switch. test_image's doIts and the bootstrap's class
  initializers run on a thread that is not registered. The three counted
  registers are let go of between runs in one heap by
  `ST_interp_clear_registers` (the bootstrap's `run_method_with`, `-eval`'s
  driver, the test harnesses), and only forgotten, by
  `ST_interp_forget_registers`, in a heap just made or loaded, whose entries
  they do not name,
- the display `Form` and the input `Semaphore`, which are genuinely held by C,
- every registered interpreter's compiles in flight (`compile_roots`) and the C
  variables its thread holds across an allocation (`held`, see `ST_hold` in
  `interp.h`), and the collecting thread's last answer (`return_value`),
  which holds no count of its own, as `held` does not: the clear between
  runs gives the answer the count this visit would, so that letting go of
  the context it was answered from cannot free it while C still reads it,
  and leaves that count for the next collection to settle,
- the run's own process (`ST_interp_set_own_process`: `-eval`'s expression,
  the desktop's process), which its name counts; a walk that skips it drops
  that count at every collection, and naming another process then gives
  back one the process no longer has,
- the VM-state slots carried in the snapshot -- every one of them in the
  collection the loader makes before the interpreter has installed its
  provider, the display `Form` and input `Semaphore` among them: a screen or
  input semaphore that only C held when the image was saved is held by
  nothing else in the file, and the load's collection reclaimed it and the
  interpreter adopted the freed entry (Bugs11 OM-1),
- whatever provider the embedder installed, which must chain to the
  bootstrap's.

`ST_GC_LOG=1` prints what each collection reclaimed and what it left alive,
in objects and in bytes. `ST_GC_AT_CLASS=<oop>` forces a collection at every
allocation of that class (32 is Message): a test oracle, since an object held
only in a C local across an allocation is freed by the collection that
allocation runs, and this makes every such allocation run one.

---

## Allocation, and the two deadlocks that aren't

Allocation is where the shared state is hottest, and `table_lock` guards
exactly three things: the free chain, the used limit, and growth. It is
deliberately narrow, and two places deliberately drop it:

**Releasing an object's fields happens outside the lock**, because that recurses
back into `OM_deallocate` and would deadlock on a non-recursive mutex. Only the
bookkeeping is guarded.

**A collection triggered by a full table drops the lock first.** A collection
parks every other worker and then walks the table; holding the table lock across
that deadlocks against any worker whose route to its safepoint runs through an
allocation.

That second one was also a live bug, and its shape is worth keeping. There are
two ways to run out of room and only one of them was handled: a failed `calloc`
collected and retried, but a *full object table* simply gave up. A long run
died with all four million table entries in use and three hundred million words
of heap still free, having collected once in a hundred and seventy-four million
bytecodes. The desktop's own event loop allocates a context per iteration and
asks for nothing else — precisely the shape of program that exhausts the table
first.

A collection that does not help is now a third case rather than the end: the
table grows, at a safepoint, up to `st_om_table_max`. Reaching *that* raises
an `OutOfMemory` the image can catch, which needed one more piece — raising an
error costs objects at the moment there are none, so the memory keeps an
emergency reserve of 64K entries and releases it once for each process that
runs out, for the signal (one for the whole image left every other process
allocating from the first one's reserve and stopped the image although each
handled the error -- Bugs6 OM-5; at most sixteen are outstanding).  A
process holds its reserve while the frame that could not be entered is still
on its stack -- its handler is running -- and the collector drops it from the
list once that frame is gone or the process has ended. A holder is the process
and that frame, both counted while listed, so an entry freed and handed to the
next process forked cannot pass for it (Bugs07 OM-2: a bare process oop did,
and the third request in a row to run out stopped the server). Once what is
alive fits under the ceiling with a whole reserve to spare -- or with a
1,024th of it to spare, with no holder left -- the reserves are re-armed and
every lift ends, however
high the last survivor sits in the table and whatever frames are still on the
holders' stacks: a process told in a frame that never returns, the Delay timing
process in its loop, held its lift for the life of the image, and the reserve
was never re-armed again (Bugs08 OM-1). Until then each reserve is lifted
from the ceiling plus one reserve for each holder still listed, or from the top
of what is in use if that is higher, so a lift whose holder has gone is given
back at once: a runaway whose handler keeps what it built leaves the table
resting just under its ceiling, where no re-arm comes, and each lift used to
start from the top of the last -- the sixteenth process told after that could
not be told at all, and was ended inside its own handler (Bugs10 OM-3). The
list goes into a snapshot, after the objects (image format 9), and the run
that loads the image lifts the reserve again for each holder before anything
runs, from its own ceiling, as Bugs08 SCHED-6 carries the scheduler's holds
(Bugs11 OM-2): resumed with no lift in a full table, a process saved inside
its handler was told again inside it, where its `on:do:` is no longer active,
and ended, while the run that wrote the file finished the same handler; and
with no lift held, the process the handler waited for was no bystander and was
told at once for a context of its own. A
process that ignores the error and allocates on keeps the table full, reaches
the raised ceiling with its reserve spent, and that is where the process
stops.

While one process's handler holds the table full, another that needs a fresh
entry collects once, and if what is alive is still at the ceiling it is told
too, with a reserve of its own (Bugs08 OM-1). It used to take whatever entry
the collection had put back on the chain -- every collection hands back each
worker's magazine -- and come back for more a few allocations later: a
whole-table collection every handful of allocations, nobody told, and a handler
whose work took 60 ms alone not finished in 110 s. So every process that may
need room beside a runaway is told wherever it is, and the one place no handler
can be -- a forked process's last send, `Processor terminateActive`, at the
bottom of the block `newProcess` made -- ends that process when its report
returns rather than letting the block return off the bottom of its stack, which
stopped the worker and with it the pool.

A worker refilling its magazine takes at most half of what is on the free
chain divided among the workers, so a long chain is taken 256 entries at a time
as ever and the last few dozen near the ceiling are shared. Taking them all left
the other worker a dry chain and a whole-table collection for the handful its
own churn had made, after which whoever refilled first took everything again:
two workers serving within a hundred entries of the ceiling made up to 1,514
collections in a minute, 771 of them reclaiming fewer than ten entries (Bugs10
SIDE-39). A process holding a lift grows the table into it before it collects:
the lift is its room, and a holder that waited for a dry chain to grow ran its
handler in the few hundred entries left below the ceiling, a whole-table
collection for each few hundred allocations of its own churn.

Near the ceiling is a slack of a 1,024th of it, never under 1,024 entries. The
first process whose collection leaves less free than that is told at once,
rather than after the twenty collections that each gave back what its own churn
had used (Bugs08 OM-16). Once a lift is held, a process holding none is told
within the slack only for what it has kept itself: the bystanders that need a
handful of entries while a holder's handler finishes -- the Delay timing
process, the process waiting to let the holder go -- were told as well when the
slack alone was the test, so each object made while the reserve is raised is
written down against its process, each collection strikes out what its walk did
not reach, and a process that has kept at least as much as is left, and at least
64 entries, is told (Bugs09 OM-2). That count meets a runaway that keeps most of
what it makes after five collections, and one that works for each object it
keeps -- prints it, copies it, sorts it first -- after hundreds: beside the
holder a collection gives back only the hundred or so entries the last round
churned, the runaway keeps a fraction of one of them, and the count climbs by
that fraction under a working set that rises and falls by a dozen: 321 to 350
whole-table collections for `(... collect: ...) asArray size printString` at
`ST_MAX_OBJECTS=1048576`, 351 at four times that; each stops every worker. So
what a process keeps is judged by when it was made as well (Bugs10 OM-1): each
entry is written down with the collection it was made after, and a process
holding no lift within the slack is told once objects it has made since it was
first refused there -- not contexts, which are its stack -- in two different
rounds between collections have each lived through three collections, if it
asked for at least half the collections since. A runaway empties the free chain
itself and asks for nearly all of them; a process that forks requests one at a
time and waits for each holds a request's closure and Process -- made either
side of a collection, when one comes every hundred and fifty entries -- while
asking for almost none, and without the share Bugs10 OM-3's probe was told so
outside any handler in four runs of five. What spares that process is that it
waits, so a process that was waiting on a Semaphore at fewer than half those
collections is counted as asking too (Bugs10 SIDE-40): a runaway whose turn
forks a helper that does most of the allocating is refused in fewer than half,
and was told only when what it kept met the room -- a hundred and more turns,
and 2,794 whole-table collections for SIDE-13's sweep of forty trials, where it
makes 488 now. Those bodies are told after 5 to 9 collections. A bystander's objects die with the work that made them, and it is
not told; a burst made at once is one round. How many collections one unit of
that work spans is not the bystander's to choose, though: it is the room
another's data leaves, which is wherever that data's runaway happened to be
told, and `bugs10_om1`'s bystander, a loop whose turn takes six or seven
hundred fresh entries, ran its turns across three collections and four at some
lengths of its probe's path, held each turn's closures and collections through
three of them, and was told (Bugs10 OM-1, the bystander told by position). So
what the process's frames hold is not counted: a record whose rounds would tell
is counted again with its process's stack walked, and an object a frame on it
has in a slot -- receiver, argument, temporary, a value on its stack -- is
passed over however long it lives. The turn's closures and collections are
slots of its `on:do:`, `collect:` and `asArray` frames; the runaway's String is
in its collection once the turn that printed it has returned. A slot, and not
everything a frame has made since it began: the runaway's `repeat` never
returns, and would cover every String it keeps. What a turn spans is still the
room's: beside data that leaves 25 entries a collection a turn of the churning
runaway spans 26 collections, and it is told after two turns, some sixty
collections, since before the first ends it has kept nothing a bystander does
not hold too. The
price is a process that holds objects of its own, made in different rounds,
across three collections while another's data holds the table there and would
have let them go after -- a loop collecting forty Strings over a few thousand
entries of work: it is told at each pass, where it crawled through each in
about fifty collections. Nothing tells the two apart that soon; that loop keeps
more, and sooner, than the runaway does.

A process that keeps nothing itself is not told, however long the table stays
within the slack (Bugs10 OM-2, closed by the owner's decision). When what a
runaway built outlives its handler for good -- the handler returns an error and
the cache or session table it was filling stays -- no collection finds the
slack's worth of room that re-arms the reserve, and the reserve stays raised
with no holder for as long as that data lives. A bystander that needs room then
holds no lift, so past the ceiling it collects first; it has kept nothing, so it
is not told; it takes back the couple of hundred entries its own last
allocations left as garbage, and when its free chain runs dry it collects the
whole table again. In the audit's probe that is 233 whole-table collections in
ten seconds and 1,865 passes of a loop that makes 1,345,293 with room, and the
process is never told; at the default ceiling each of those collections walks
64M entries. Nothing in the object memory ends that state: what ends it is the
data being freed, and the first collection after that finds the room and re-arms
the reserve. Re-arming after a second collection with no holder would end it
sooner -- every process within the slack would then be told at its first
collection -- and was not done, because the case the rule exists for is a
bystander too: the process that needs room once both handlers have returned,
while the first runaway's array outlives its handler by a collection or two
(`bugs9_om2`), which used to answer ERR OutOfMemory (Bugs07 X-7's main process).
What held the array there was the runaway's own Process: a process's
`suspendedContext` is written when it parks, and while it ran on it went on
naming the handler's frame it had last waited in, and through it the exception,
its signal context and the runaway's collection. Each worker now writes the
frame it is in into its process's field as it parks for a collection (Bugs10
SIDE-47), so the array goes at the first collection after the handler is left.
The owner chose sparing bystanders over telling them. A process that does keep
what it makes there is told by the two tests above.

A process running an unwind block is not told at all, wherever the rules above
would tell it: it is given a lift without being told, held while the frame
running the block is on its stack -- looked for at each refusal, not left to
the next collection -- and once the block is done it is refused, collects and
is judged as before, its kept record untouched by the lift (the Symbols lock
left held by an OutOfMemory, found beside Bugs10 OM-2; `cleanup_lift_locked`
in `src/om/om_mt.c`). An unwind block is disarmed before it runs, and an
`OutOfMemory` replaces the send it is told at, so told there the block is never
finished: a loop interning Symbols beside a handler's data that stays was told
in `hasReturnedFromCurtailedReceiver`, `runUnwindBlock`'s first send after the
disarm of `Mutex>>release`'s frame, the Symbols lock was left with no owner and
its Semaphore unsignalled, and the next `asSymbol` waited for good -- `every
process is blocked`. Every lock in the library gives itself back in such a
block, and every file an `ensure:` closes. The room is one lift: a block that
runs away inside it is told after all, and one that holds a lift of its own
already is judged as a holder. The frame is found by its receiver -- every
unwind block runs in `ContextPart>>runUnwindBlock`, sent to the `ensure:` or
`ifCurtailed:` frame whose block it is -- and only when an allocation is about
to be refused, so `critical:` pays nothing for it. The send of
`runUnwindBlock` itself counts too, when the `ensure:` frame makes it to itself
on its normal path (Bugs10 SIDE-6): told there, the frame stayed armed and its
block ran only when the error unwound past it, after the handler, which found
`Mutex>>release` with no owner and no signal.

Nor is a process inside Delay's timer-queue section (Bugs10 SIDE-11, the
owner's decision): a frame of `Delay class>>holdingAccessProtect:` or
`holdingAccessProtectForSnapshot:thenGiveBack:`, both marked with primitive
196, which always fails, is found by the same walk, and the lift is held and
let go as for an unwind block. Told inside, a process reached its handler
holding `AccessProtect`, and a handler that waited on a Delay waited for good
on the lock it held, every Delay in the image behind it: a Delay wait in a
loop that kept an object a turn, the table filled to within 600 entries of
its ceiling, reached its `OutOfMemory` handler holding the lock at 9 to 16
trials of 40. The mark is a failed primitive per section, once for a wait
and once for a tick of the timing process, which takes the lock through
`holdingAccessProtect:` for it; 50,000 zero-millisecond Delay waits take the
same time either way. No section raises an error of its own, either: a
refusal -- `This Delay is already waiting` -- is decided inside and raised
once the lock is given back, and an `Error` the snapshot raises inside its
hold is raised again after it (`doc/CONCURRENCY.md`).

Nor is a process inside a section of one of `LibraryLocks`' ten locks
(Bugs10 SIDE-20): its `holding...:` methods carry the same mark. Told
inside, a handler that interned a Symbol or wrote a global took the same
`Mutex` again and was refused as a re-entry -- with the table filled to
within 600 entries of its ceiling, a loop interning a Symbol a turn whose
handler interned one more at 3 trials of 40, and one writing a global
whose handler wrote another at 9 or 10. The room is the same bounded room,
and the error is raised once the lock is given back.

Nor is a process ended inside one of these frames for want of room when it
cannot be told -- a told holder past its rope, or one the holder list or the
room above the ceiling has no place for (Bugs11 OM-3). Refused there, the
interpreter ended it with no unwinding, and the lock stayed owned by a process
that would never run again: a handler that went on filling a collection a
hundred Arrays at a time inside `LibraryLocks holdingSymbols:` was ended inside
the section in three runs of three, and every later intern of a new name in the
image waited for good. Such a process is given a finishing lift instead
(`finish_lift_locked`): the limit goes up to a reserve above what is in use,
within one reserve of address space kept past the lifts' room, held while the
frame is on its stack, and the process is refused, and ended, at its first
allocation outside it. Once a frame: refused again inside the one it was
lifted for, it is running away there and is ended there, as the depth ceiling
ends a recursion that is itself inside the section.

The depth of the stack does not limit when the error can be raised. Delivering
an exception is linear in the depth: timed here, an `Error` raised 100,000
frames down and caught at the top takes 82 ms, and a million frames down 853 ms.
(It once looked quadratic -- 100,000 frames had not finished after five minutes
-- but that was a guard in `context_is_live` giving up after 100,000 hops and
turning every handler's return into a fresh error; Bugs2 removed it.) A runaway
recursion never reaches the table's end: past `ST_MAX_CALL_DEPTH` frames
(200,000 by default, and never fewer than 100, the least at which the system
can still raise and handle the error itself; a value that is not a whole
number is named on standard error and the default kept) the interpreter
signals `RecursionDepthExceeded` instead, in about a tenth of a second.
Inside an unwind block it is put off as `OutOfMemory` is, for the same reason:
the block runs on untold for up to half the allowance past the ceiling (a
quarter of the ceiling, never under 10,000 frames), and the error is raised at
the first activation over the ceiling after the block is done. Raised in the
block, a recursion that reached the ceiling inside a `Mutex>>critical:` left
the Mutex held by its own process, or with no owner and its Semaphore
unsignalled, at eight of the depths around a ceiling of 300. Inside Delay's
timer-queue section too (Bugs10 SIDE-11): a recursion that waited on a Delay
at its bottom, its handler pausing a millisecond on another, was told inside
`armTimer` at four depths of 91 around a ceiling of 2000, and the image
stopped with every process blocked. And inside `LibraryLocks`' sections
(Bugs10 SIDE-20): a recursion that interned a new Symbol at its bottom,
its handler interning another, was refused by the Symbol lock as a
re-entry at three or four depths of 91 around a ceiling of 2000, and one
that wrote a global at two to four.
A stack told and still climbing is ended past the allowance -- but not inside
such a block or section begun within half the allowance of its top: it
finishes that first, within half the allowance again, and is ended at its
first activation past the allowance after it (Bugs11 OM-3). Ended where it
stood, a recursion that interned a Symbol at every level was ended inside
`holdingSymbols:`, the deepest point of each level, at every trial, and the
Symbol lock stayed owned by a process that would never run again: every later
intern of a new name in the image waited for good. A runaway whose recursion
is itself inside the section is told inside it at half the allowance and
ended inside it as before.
Whether a stack over the ceiling has been told is kept for its process across
a switch, and not read from the depth, which cannot say it of a stack going
on untold inside such a block (Bugs11 INTERP-1): read from the depth whenever
the process's depth memo had been taken by another, a recursion inside
`m critical: [[nil] ensure: [...]]` switched out at 4,000 frames under a
ceiling of 2,000 came back as told, was ended at the end of the allowance with
nothing raised, its handler and inner `ensure:` block never run, and left the
Mutex held for good.
The frame that puts the error off is looked for once, at the first activation
over the ceiling, and kept while the stack above it only grows and shrinks
(Bugs11 INTERP-3). Looked for at every activation, below the whole runaway,
it made the put-off quadratic: a runaway told in 283 ms outside took 60.8 s
inside `[nil] ensure: [...]` at the default ceiling, and one inside
`removeDependent:` held the dependents lock that minute while an unrelated
`addDependent:` on another worker waited for it.
The told flag is cleared by a return or a jump -- a handler's
`return:`, `resume:` or `retry` -- only once the stack is back at the ceiling
or under it (Bugs11 INTERP-2): the jumps cleared it wherever they landed, and a
`RecursionDepthExceeded` handler that handled a `ZeroDivide` of its own had
its next send refused and a second, unhandled `RecursionDepthExceeded` raised
in its place.
A jump takes the frames it leaves off the count -- the walk that finds its
target counts them -- and the whole stack is walked again only after a sender
has been written somewhere (Bugs11 INTERP-7). Recounted at every jump, a `^'
out of a `critical:` or an `ensure:` at every level of a recursion was
quadratic: 20,000 levels took 8.6 s against 59 ms for the same recursion
answering through the block's value.
A parked process's depth is kept for its switch back in a table whose slot is
chosen by the low ten bits of the process's oop, and a slot keeps two records
(Bugs11 SIDE-12). It kept one, so a deep process and a waiter it woke that
shared a slot wrote over each other's record at every park and walked their
whole stacks at every switch: two hundred switches back to 20,000 frames
walked 4,001,604 frames, against 2 for a waiter in a slot of its own, and about
one fresh process in six hundred shared its waker's slot.
`ST_OOM_MAX_UNWIND_DEPTH` -- 16M frames, where the interpreter stops rather
than signals -- stays only as a backstop for a stack nothing could walk, and
with the depth check on, no stack gets near it (Bugs07 X-17).

---

## The atomics and threading discipline

`src/port/st_atomic.h` wraps C11 `<stdatomic.h>` behind our own names. Two
self-imposed restrictions keep every operation on the lock-free path on every
target, and sidestep MSVC's initially locking atomics:

1. Only naturally-aligned int-, bool- and pointer-sized types.
2. Never `_Atomic` on a struct.

**Memory ordering is always explicit.** There is no default-seq_cst shorthand,
on purpose: in the interpreter's hot path the difference between relaxed and
seq_cst is the difference between a load and a fence, and that belongs at the
call site where a reader can see it.

`src/port/st_port.h` is the thread shim — create, join, mutex, condition
variable, TLS, monotonic time. It is written over pthreads and Win32
**deliberately not** over C11 `<threads.h>`, because Apple ships `<threads.h>`
in no macOS SDK and macOS is a required target.

`_Thread_local` is preferred over TLS keys for hot per-worker state; the
dynamic keys exist only for state that needs a destructor.

---

## Where the green scheduler stands

Smalltalk's own `Process`, `ProcessorScheduler` and `Semaphore` are
implemented per Blue Book Chapter 29 in `src/sched/`, and they are still green
processes: cheap objects the image makes, suspends and resumes, with
Chapter 29's priorities. That layer is what the image expects and what makes
the display interactive — the input process waits on a semaphore the VM
signals when SDL delivers an event. What is not Chapter 29's is how many of
them run at once.

The two layers meet like this: **green processes are multiplexed M:N over the
worker pool from one set of ready lists** — Processor's own
`quiescentProcessLists`, under one lock (`ready_lock` in
`src/sched/st_sched.c`) — which every worker takes its next process from.
Each worker runs one process at a time on its own interpreter, over one object
memory, so two processes at the same priority run at the same moment on
different CPUs; there are no per-worker queues and no work stealing. Every
green-scheduler state change goes through one of the operations in
`st_sched.h`, and those operations are atomic across workers: `Semaphore`
`signal` and `wait`, suspension, resumption and the ready-list moves.
`CONCURRENCY.md` states the contract code is written against, and the
`test_parallel_*.c` suites gate it. (Under `-run` the desktop's interpreter
is thread 0's own, run in slices between the pumps of the window.)

Scheduling a green process, meanwhile, taught its own lesson that threading
made lethal: **a process belongs to nobody at three points on its way to
running.** `removeFirstLinkOf:` unlinks it from the list it was waiting on,
the caller resumes it, and resuming stores it somewhere. The list was the only
thing holding it, so the instant it is unlinked its count is zero and the
collector is entitled to it. The rule now is that `SCHED_remove_first_link`
returns a *held* reference and every caller releases it only once something in
the object memory holds the process — and the pending nomination, which lives
in a C variable, is counted and visited by the root walk. `CONCURRENCY.md`
records all three variants of that bug.

---

## What is measured

There is no 1983 oracle for any of this — Xerox never ran Smalltalk on two
CPUs. The thread sanitizer is the judge:

```
$ make OM=mt TSAN=1 test
```

On a 32-CPU machine, today:

| Test | Result |
|---|---|
| `test_parallel` — 31 threads mutating one shared object memory, collections underneath | 398 checks, 0 failures, 0 races |
| `test_parallel_interp` — 31 threads interpreting the 36-class kernel | 11,160 expressions, every answer correct |
| `test_parallel_mvc` — 31 threads running the real 226-class library | 4,960 expressions, 3 collections, every answer correct |

The tests are built so that a fault *has* to show as a wrong answer rather than
as a hope that a sanitizer notices: every worker computes something only it can
check — `inject:into:` over an interval, `Interval>>collect:`, `Fraction`
arithmetic, `Rectangle>>area` — through ordinary library code. A torn field, a
lost reference count or a context freed under another thread arrives as
arithmetic that does not add up.

`test_parallel_mvc` matters most, because the claim the project rests on is not
that a toy image can be interpreted in parallel but that a Smalltalk-80 can:
226 classes, 4,521 methods, a `Display`, a window scheduler and a Browser's
worth of objects in the heap, with 31 threads inside them.

---

## What is not there yet

Stated plainly, because the surrounding documents describe the design and it is
easy to read a design as a report.

| | Status |
|---|---|
| Parallel bytecode execution over a shared heap | **working, measured, TSAN-clean** |
| Safepoints, parallel-safe collection, atomic `become:` | **working** |
| M:N multiplexing of green `Process`es over the worker pool, from one set of ready lists under one lock | **working** — `src/sched/st_sched.c`, gated by `test_parallel_shared.c`; `doc/CONCURRENCY.md` has the invariants |
| Per-worker ready queues and work stealing | **deferred** — measured and not justified; `doc/CONCURRENCY.md`, "Phase H4 was measured, and deferred" |
| `Mutex`, `Monitor`, `Promise`, `Processor>>#forkParallel:` | **implemented**, in `lib/Concurrency` |
| Genuinely atomic `Semaphore>>#signal` / `#wait` | **working**; `SharedQueue` is `lib/Concurrency`'s, on a `Monitor` |
| A run mode that starts the pool | **`st2026 -serve`** — `doc/NETWORK.md`. `-run` and `-bootstrap -eval` are still single-threaded |
| Per-thread allocation buffers (TLABs) | **per-worker magazines** in the 64-bit memory: a slot comes from the worker's own magazine, `table_lock` is taken only to refill it, and reclamation is batched by epoch (`src/om/om_mt.c`) |
| Generational / parallel scavenge | not implemented — collection is a single-threaded mark-and-recount at a safepoint |
| The interactive desktop (`st2026 -run`) | **runs single-threaded**: the main thread interleaves interpreter slices with the SDL pump. The worker pool is exercised by the parallel tests |
| A scaling benchmark showing speedup across cores | not written. Phase 7's exit criterion names one |

The first two rows are the hard part and they are done. The rest is
scheduling work built on top of a foundation that already holds.

---

## Where the code is

| File | What is in it |
|---|---|
| `src/sched/worker.h` / `worker.c` | the worker pool and the entire safepoint protocol |
| `src/port/st_port.h` / `st_port.c` | threads, mutexes, condition variables, TLS, time |
| `src/port/st_atomic.h` | atomics behind our own names, ordering always explicit |
| `src/om/om_mt.h` / `om_mt.c` | the 64-bit object table, atomic slots, counting, the collector |
| `src/interp/interp.c` | `_Thread_local st_vm`, the interpreter registry, the poll site, the root walk |
| `src/sched/st_sched.h` / `st_sched.c` | green `Process`, `Semaphore`, `ProcessorScheduler` |
| `src/gfx/display.c` | thread 0: the SDL pump, the event queue into the VM |
| `tests/unit/test_parallel*.c` | the three parallel tests above |
| `doc/CONCURRENCY.md` | **the contract.** Normative |
