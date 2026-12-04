# The Concurrency Contract

This document defines how Smalltalk-2026 differs from Smalltalk-80 in the one
place where it deliberately does. It is normative. Read it before writing any
Smalltalk code for this system.

## The short version

**Smalltalk-80 guarantees that a process is never preempted by another process
of the same priority. Smalltalk-2026 does not.**

Two processes at the same priority may execute simultaneously on different CPUs.
That is the entire point of the system.

## Why this matters more than it sounds

The Blue Book scheduler contract reads:

> The scheduler is cooperative between processes of the same priority, and
> preemptive between processes of different priorities.

In a green-threaded Smalltalk this is not merely a scheduling policy — it is an
**implicit mutual-exclusion primitive**, and the 1983 class library leans on it
everywhere. Every unsynchronized read-modify-write of an instance variable, a
class variable, or a shared collection is correct *only* because no other
process at the same priority can run between two bytecodes.

Code that raises its priority to get an atomic section is using the same trick
deliberately. Under true parallelism that trick silently stops working: raising
your priority no longer stops anyone else, because they are on another core.

This is why the class library must be audited rather than inherited. See
Pallas & Ungar, *Multiprocessor Smalltalk* (PLDI '88), whose taxonomy we adopt:
for each piece of shared state, choose **serialize** (lock it), **replicate**
(give each worker its own), or **reorganize** (remove the sharing).

## What is guaranteed

1. **Bytecode-level memory safety.** The object memory never tears. A field read
   yields some value previously written to that field, never a mixture. Object
   headers, the object table, and the class of an object are always consistent.

2. **`become:` is atomic.** Identity mutation is two object-table stores,
   done at a safepoint, so no thread ever observes a half-completed
   `become:`. It used to be two stores with every other worker still
   running, and between them both object pointers named the same body --
   which matters more here than in a green system, because `become:` is not
   exotic in the 1983 library: `Set` and `Dictionary` grow through one, and
   so does every global added to `Smalltalk` at run time. What keeping an
   object table buys is that the safepoint is O(1) rather than a
   stop-the-world scan of every reference in the heap.

3. **`Semaphore>>#signal` and `#wait` are atomic** with respect to each other
   and to process suspension and resumption.

4. **Garbage collection is invisible.** Collection happens at safepoints, which
   the interpreter polls at message sends and backward jumps. No Smalltalk code
   observes a partially collected heap.

5. **Method lookup is coherent.** A class recompiled on one worker becomes
   visible to all workers; sends in flight complete against a consistent method
   dictionary. A class reshaped on one worker migrates its instances at a
   safepoint; a method still running on one of them, on any worker, keeps
   using the instance variables whose positions did not change, and so does
   an old superclass method it reaches through `super` while the subclasses
   are recompiled; the first moved or removed one either names ends that
   activation with a `CorruptMethod` error rather than reading or writing the
   wrong field.

## What is NOT guaranteed

1. **Same-priority atomicity.** Gone. See above.

2. **Priority as a mutual-exclusion mechanism.** Priorities are scheduling
   hints. A higher-priority process is *preferred*, not *exclusive*.

3. **Thread safety of the base collections.** `OrderedCollection`, `Dictionary`,
   `Set`, `Bag` and friends are **not** synchronized. This follows Java's
   post-`Vector` lesson: paying for a lock on every access to serve the rare
   shared case is the wrong default. Use the explicitly shared variants, or
   guard them yourself -- readers included. One writer against unguarded
   readers is not safe: a `Dictionary` or `Set` that grows under `at:put:`
   swaps in a new table (`Set>>grow`, a `become:`), and a reader that
   computed its probe for the old table carries on into the new one and
   answers absent for a key that was present throughout.

4. **`Transcript` interleaving.** One send — one `show:`, one `cr` — is
   atomic, since the Transcript's entry stream is written under a lock
   (`lib/Concurrency/TextCollector.extension.st`); lines from different
   processes arrive in whatever order they were sent. Build a line in a
   `WriteStream` and `show:` it in one send if it must stay together.
   The Transcript's windows are told of each entry under the same lock,
   and a `TextCollectorView` is released under it, so the release of a
   closed window waits for a line part-way through being told to it, and a
   line told after the close goes to the `TextCollector`, not to the closed
   or released view (Bugs10 SIDE-85,
   `lib/Concurrency/TextCollectorView.extension.st`, which also says what
   is left: the close's erase does not wait). A write that fails inside
   the lock -- `Transcript show: 3`, or a dependent whose `update:` fails
   -- gives the lock back before its notifier stops the process (Bugs10
   SIDE-92, `LibraryLocks class>>releaseHeldBeforeWaiting`, sent by
   the notifier's opening, the interrupt key's and `primitiveError:`): a
   stopped process runs no `ensure:`, so the notifier held the lock for as
   long as it was open, every other write waited, and so did the closing
   of the Transcript's window -- in a workspace, the desktop's own next
   write or close, after which no window answered. A write the person
   proceeds goes on with the rest of its section without the lock. A
   collection that is not a `String` is read into one before the lock is
   taken, so its `do:` -- `Transcript show: 3`'s, or one that asks the
   person something -- runs holding nothing (Bugs10 SIDE-98). A
   dependent's `update:` runs inside the lock, and one that asks the person
   something (`confirm:`, `request:`, a menu) holds every other write, and
   the closing of the window, until the question is answered: a wait, not
   a hang, since the question reads the mouse in the writer's own process.
   The lock is not given back across it, because the telling goes on
   afterwards and every view reads the entry from the one entry stream, so
   another writer telling in the gap would tell part of the entry twice or
   empty a stream holding someone else's untold text
   (`lib/Concurrency/TextCollector.extension.st`). Ask from a process of
   your own.

   **Headless it goes to standard error.** A `-serve` image has no
   Transcript window, so `self changed: #appendEntry` reached nobody and
   every entry was built, locked and dropped — output that failed without a
   word. `endEntry` now writes the entry to standard error when there are no
   dependents, carriage returns translated to newlines, which is where
   `printNl` and `displayNl` already go. Redirect `2>`, not `>`.

## What replaces it

The base library adds:

| Class | Purpose |
|---|---|
| `Mutex` | Non-reentrant mutual exclusion. `aMutex critical: [ ... ]` |
| `Monitor` | Reentrant lock with condition variables. `waitUntil:`, `waitForChange`, `signal`, `signalAll`; `waitUntil:within:` and `waitForChangeWithin:` give up after so many milliseconds. Every one but `critical:` is sent from inside `critical:` and refused from outside it |
| `SharedQueue` | Multi-producer, multi-consumer, blocking. `next`, `nextWithin:ifNone:`, `nextOrNil` |
| `Promise` | A value another process will supply. `aPromise value` |
| `Processor>>#forkParallel:` | Fork onto the worker pool explicitly |

`Semaphore` remains, with Blue Book semantics, now genuinely atomic.

## The thread map

```
Thread 0        Owns SDL: the only thread that reads events or presents
                pixels.  Under -run it also runs the desktop's interpreter,
                in slices, pumping SDL between them.

Threads 1..N    Under -serve: Smalltalk workers, N = 4 x CPUs (at most 63,
                -workers N to choose). Run bytecodes, allocate from
                thread-local buffers, poll safepoints. Never call SDL video.

Delay timer     One request outstanding, armed by primitive 100 or 136. Sleeps
                on a condvar until the deadline, then posts to the async signal
                queue. Never executes Smalltalk bytecodes, never touches the
                object memory beyond one refcount on the semaphore it holds.
```

Thread 0 is never one of the `-serve` pool's workers, by design. A worker can
be parked in a GC safepoint at the moment the window server needs a response,
and on thread 0 that would deadlock the compositor. Under `-run` the desktop's
interpreter is thread 0's own, run in slices with the pump between them, so a
collection there pauses the desktop for as long as it takes. SDL3's own rules
also force this: `SDL_PumpEvents`, `SDL_WaitEvent`,
`SDL_CreateRenderer` and `SDL_LockTexture` are main-thread-only, and on macOS
"main thread" means the thread that entered `main()` — that is not negotiable.

Smalltalk `Process` objects remain green and cheap, multiplexed M:N over the
worker pool from one set of ready lists: Processor's own
`quiescentProcessLists`, under one lock (`ready_lock` in
`src/sched/st_sched.c`), which every worker takes its next process from.
The variable is the image's to write, and the VM reads it only as what it
must be: a pointer object, each of whose elements is read as a list only
where it has a `firstLink` and a `lastLink` (`ready_lists` and
`is_list_shaped`). Anything else -- `Processor instVarAt: 1 put: (ByteArray
new: 8)` -- is no ready lists: a process made ready is queued nowhere, as
one at a priority past the last list is, and the image can schedule
nothing more, but nothing is read past an object's body (Bugs11 SIDE-14).
There are no per-worker queues and no work stealing; "Phase H4 was measured,
and deferred" below says why. `Processor activeProcess` is per-worker state.

The timer has to be a thread and not a poll in the idle loop, and the reason is
the whole nature of a delay: it expires while nothing is running. With every
process waiting on one, every worker is in the idle loop, and a loop that only
looks at what is already ready will look forever. Something outside the
scheduler has to hold the clock.

The process that resumes delays arms that clock for itself whenever a pass
over the queue does not complete: a retry ten milliseconds on, doubling to a
second while passes keep failing, armed by the handler the failure reaches as
its first act. So a pass cut short -- the process told `OutOfMemory` while
another holds the object table full -- is made again when the retry fires,
and no delay is lost to it (Bugs07 X-7). A pass that completes arms for the
head's deadline or cancels, and arms nothing else. The retry used to be armed
before every pass and replaced by the pass that completed (Bugs10 SIDE-57),
but replacing a request does not take back a signal already made: a pass
longer than ten milliseconds found its retry fired and the signal banked on
the semaphore, and the loop's next wait returned at once for a pass nobody
had asked for, which armed a retry of its own. Beside a table held at its
ceiling every pass is that long, each of its refusals a whole-table
collection, so the loop went round without waiting for as long as the table
stayed full -- 579 of the 1,101 collections in a run of SIDE-15's sweep in
`test_serve_faults`, every worker stopped at each, the process that would
let the table go among them. And nothing the process does is outside a
handler (Bugs10 SIDE-31): its first frame is the `on:do:` around its loop,
built by `Delay class>>timingProcessOn:` in the process that starts it, and
the handler retries the loop. It was forked on the loop, whose one
protection was the `on:do:` around each pass -- itself a send of the loop's
own frame, outside the handler it installs -- so an `OutOfMemory` told there
went unhandled, and since an unhandled `OutOfMemory` ends a forked process
(SIDE-16) it ended the timing process, and every `Delay` in the image waited
for good. And the retry is armed by a primitive (Bugs10 SIDE-32):
`ProcessorScheduler>>signal:atTime:` is primitive 136, with 1983's body only
for a value the primitive does not take. It was 1983's Smalltalk method --
`digitLength`, `negative`, four `digitAt:`s and a `ByteArray` before
primitive 100 -- and refused while the table was full it left the retry
unarmed and the tick that had woken the loop spent: the loop went back to its
wait with nothing coming, and every run of SIDE-15's sweep stopped with every
`Delay` waiting.

Two rules came out of building it, both learned by getting them wrong:

- **A timer that has fired but not yet delivered is still pending.** Clearing
  the armed flag before posting the signal leaves a window — microseconds wide,
  perfectly reliable — in which a waiter asks "is anything still coming?", hears
  no, and gives up just before it arrives. Every `Delay` in the system
  deadlocked there.
- **A new producer turns latent races into real ones.** TSAN found two the
  moment the timer existed, both in the async signal queue and both older than
  the timer: `drain_async_signals` read `async_count` unlocked to skip an empty
  queue, and `async_lock_init` was lazy, so whichever thread posted first ran
  `pthread_mutex_init` on a mutex another thread might already be locking. Until
  the timer, every producer was a worker and neither could be caught. The count
  is now atomic — the unlocked shortcut stays, with a defined meaning: a stale
  zero costs one more pass and nothing else — and the lock is made on the thread
  that arms the timer, which always runs before the thread that delivers.
  **TSAN reports only races that actually executed**, and the code that executes
  is the code some test exercises; no test had ever waited on a delay.
- **There is one millisecond clock.** Primitive 99 read the monotonic counter
  and primitive 135 read milliseconds since 1901; both called themselves the
  millisecond clock and were eight hours apart. The image computed a deadline on
  one and the VM compared it against the other. `ST_time_ms_clock` is now the
  only source, and primitive 240 stays the wall clock that dates are read from.
  The clock is also carried across a snapshot: the image file (format 8 on) holds
  its reading and the wall clock's, and the loader offsets the clock so that a
  resumed image reads on from the saved reading plus the wall clock's time
  away. The host's monotonic counter starts near zero at every boot, so without
  that every reading an image kept -- a session's last access, a deadline --
  was ahead of the clock it was resumed on by the difference in uptimes
  (Bugs10 SCHED-10).

## The safepoint's contract, and one way it was broken

While a safepoint is held, every worker other than the requester must be parked
or finished. That is what makes the collector's access to the object table
exclusive, and everything else in this document rests on it.

The hazard worth recording is how easily that contract admits a *third* state.
`WORKER_start` publishes `worker_count` before it creates any threads, so the
requester walks every slot; but each worker originally announced itself by
setting its own `running` flag as its first instruction. Between the two, a
worker that had been created and had not yet started read `running == 0` — the
same thing a worker that had already *finished* reads, and finished workers must
be skipped or the protocol never terminates. So the requester skipped it,
collected, and that worker's first act was to allocate into the table being
swept. The object it made had no references yet, so the collector reclaimed it
and handed its table slot to the next allocation, which freed the body its
creator was still initialising.

Two lessons generalise:

- **Not-yet-started and already-finished are opposite obligations, and one flag
  cannot carry both.** Workers now have `running` and `exited`, and are marked
  running before they are created.
- **Assert the invariant, not its consequences.** As a corrupted-memory symptom
  this reproduced about twice in twenty-five runs under ASAN, in a different
  place each time. `WORKER_unparked_count()` checks the property itself from
  inside the safepoint, and catches the same bug on every single run.

## Roots are the walk, not the count

A marking collection rebuilds every reference count from the root walk, so a
reference held only in C protects nothing — `interp.h` says exactly that, and
the bootstrap ignored it for months. It held 3601 symbols, every class and
metaclass object and every class-variable binding in C arrays, with
`OM_increase_ref` called on each, and none of it was visited.

The symptom was not a crash. It was that `BOOT_string_hash` answered two
different values for the same symbol depending on whether a collection had
happened in between: the symbol had been freed, its object-table slot handed
to something else, and the bytes read back belonged to a different string.
A crash would have been kinder. `BOOT_provide_roots` now visits all of it,
and a caller that installs its own provider must chain to it.

The same rule reaches into the compiler, which makes an object per literal and
keeps every one of them in a C array until the CompiledMethod is built at the
end. Each compile in flight is therefore a root: the compiler links it onto the
running interpreter's `compile_roots` chain for as long as it holds anything —
the literal frame it is filling, the literal-array buffers it has open, the
pragma arguments it parsed before the body, and the finished frame while the
method is allocated — and `provide_roots` walks the chain of every interpreter
through `COMPILE_visit_roots`. The chain is thread-local and lock-free for the
same reason the active context is: only its thread writes it, and the walk
reads it at a safepoint with that thread parked. Before this, the bootstrap of
one method with a 150,000-string literal collected mid-compile with no roots
installed at all (the bootstrap now installs `BOOT_provide_roots` before it
builds, not after), and a `-serve` compile was protected by a 256-slot guard
Array that silently stopped holding at the 257th object (Bugs6 COMP-2). The
oracle for this class of fault is `ST_GC_AT_CLASS=<class oop>` (see
`doc/MultiThreading.md`), which forces a collection at every allocation of one
class; with it set to 14, String, a `-serve` compile of a 300-string literal
array answers the strings it was given, where the guard-only version answered
freed objects for 299 of them.

The bootstrap did not survive that oracle. It died in `link_class_objects`,
which held an instance-variable-name Array in C while it made the Strings that
go into it, and that was the first of at least fifteen such windows in the
builder, `-startup` and `-eval` (Bugs07 OM-5, found independently as COMP-3):
a class's first class-side method freed by the collection its
MethodDictionary ran, after which the dictionary mapped `#new` to itself; the
DisplayScreen freed by the collection its own origin Point ran; the Processor
freed for its first Process; an organization or a pool the image had just
answered, held across the next send; the `-eval` method freed under its
context. The image's compile primitive had one too, inside the symbol table:
a new selector's Symbol was held while its bucket was copied one longer, and
under a collection at every Array allocation `Object compile:` answered a
random object as the selector. Reordering closes some of these and not
others — a value the image answered and C keeps across the next send has
nowhere to be stored — so C now says which of its variables hold objects:

```c
st_held held;
st_oop  dict = ST_NIL;

ST_hold_enter(&held);
ST_hold(&held, &dict);
...                         /*  any number of allocations  */
ST_hold_leave(&held);       /*  on every way out  */
```

The frame is linked onto the running interpreter's `held` chain, beside
`compile_roots` and for the same reasons (only its thread writes it; the walk
reads it with that thread parked), and the walk reads the variable — its
address is held, not its value — so whatever it holds when a collection runs
is kept. A frame left out of order stops the process: the chain would name a C
frame that has returned. The collecting thread's `return_value` is a root as
well, since the bootstrap reads it after each run and allocates before
storing it. `ST_interp_clear_registers` replaces the `memset` of the
interpreter's registers, which unlinked both chains in the middle of the
functions that hold them. It also lets go of the counts the active context
and the active and nominated processes hold, and gives the last answer the
count the walk would give it, since a caller may still be reading it; a heap
just made or loaded is not one the registers name, and there they are only
forgotten (`ST_interp_forget_registers`). With every window held, the
bootstrap answers the same under `ST_GC_AT_CLASS` at MethodDictionary, Array,
String, Point and Process as it does with no collection at all.

The same rule reaches into every primitive that makes more than one object,
because an allocation can run a full collection — the table fills, or another
worker's safepoint is entered by way of the allocator — and between two
allocations the first object is held by nothing the walk can see. The
directory-listing primitive made every name a String and then the Array to
hold them, keeping the Strings in a C array meanwhile; on thirty-one workers
with the collector forced along, a listing came back with a name that was
no longer an object. The order is: make the container first, `ST_push` it
so the active context's stack — a root — holds it, then make each element
and store it the moment it exists. `Smalltalk arguments` was written that
way; the directory listing and the ODBC column description are now too.

A length is not an oop. A collection moves nothing, so an object a primitive
holds on the stack is the same object after an allocation; but another
worker's two-way `become:` can run at the safepoint an allocation enters, and
then that object has another body. `perform:withArguments:` read the length
of its Array, allocated the context and copied that many elements: with the
Array swapped for an empty one in between, the method was handed what lay
past the empty body, each word stored as an object and counted, and under the
oracle the server dumped core (Bugs10 OM-5). What C read from an object before
an allocation it reads again after, or copied out before: the spread
arguments are taken before the context is made, and a closure's activation and
primitives 148 and 168 compare what they read and start again if it changed.

Nor is a method dictionary a root for the method a send has just found in it.
Another worker can replace the entry between the lookup and the allocation of
the context, and the method is then named by one interpreter register the
walk does not read: a collection in that allocation freed it, and the send
was abandoned with `CorruptMethod` (Bugs10 OM-6). The method is held across
the activation, and across a primitive that may fail into the method's body.

And a selector `perform:` is given need be in no dictionary at all. A String
computed at run time is held by the slot of the stack the arguments move down
over, and by nothing once they have: with no workers its count fell to zero
and it was freed on the spot, under workers a collection in
`doesNotUnderstand:`'s allocations freed it, and either way the Message named
some other object as its selector (Bugs10 OM-7). The perform primitives keep
a count on the selector until the send is made, and `doesNotUnderstand:` holds
it while it makes the Message. `withArgs:executeMethod:` is the same shape with
a method in the selector's place: a copy passed straight in is held by its
slot alone, the second argument lands there, and the method was run from the
free entry (Bugs10 OM-8). Primitive 188 keeps a count on the method until it
has run.

## A process belongs to nobody twice on its way to running

Scheduling a process is a sequence of handoffs, and at three points in it the
process is referred to by nothing at all. `removeFirstLinkOf:` unlinks it from
the list it was waiting on; the caller resumes it; resuming stores it on a run
queue or nominates it to run next. The list was the only thing holding it, so
the moment it is unlinked its count reaches zero and the collector is entitled
to it.

All three variants of this bug were found, and each looked like something else:

- **Written after being released.** Chapter 29 unlinks the link and then sends
  `nextLink: nil` to it. Where nothing is counting that is fine. Here the store
  landed in a freed body.
- **Used after being released.** `SCHED_synchronous_signal` was
  `SCHED_resume(SCHED_remove_first_link(semaphore))`. The removal returned a
  process that had already been reclaimed, `SCHED_resume` found it not present
  and returned, and the system reported that every process was blocked --
  pointing at the scheduler, which was not wrong and was not where the bug was.
- **Held only in C.** `SCHED_transfer_to` parks the nominated process in a C
  variable until the interpreter reaches a point where it can switch. A
  reference held only in C protects nothing (see below), so the nomination was
  not a reference; the process was collected between being chosen and being
  run, and its object-table slot was reused. The symptom was
  `aMethodContext does not understand #priority`, sent from the scheduler.

The fix is one rule: **`SCHED_remove_first_link` returns a held reference, and
every caller releases it only once something in the object memory holds the
process.** The nomination counts what it holds and the root walk visits it.

That last symptom is the useful one to recognise. A message sent to an object
of a class that has no business being there is rarely a wrong send -- it is
almost always a freed object whose slot has been handed to something else.

The REST server's gates found three more of the same family, months later:

- **A link in the middle of a list is held only by the link before it.**
  `SCHED_remove_first_link` cleared the removed link's `nextLink` before the
  list had taken hold of what it pointed at, so with three or more processes
  queued the second lost its only reference and the release cascaded down
  the chain. The list now takes hold of `next` first; `remove_link_from_list`
  the same.
- **One slot written by every worker.** The scheduler's `activeProcess`
  instance variable is stored on every switch by every worker, and
  `OM_store_pointer` is read-old, store-new, release-old as three steps. Two
  workers switching at once both read the same old occupant and both
  released it, and the value stored between was never released. The Delay
  timing process, which every worker runs in turn, lost a count that way
  about once a minute on 31 workers and was freed while linked on a
  semaphore. The slot was then exchanged atomically (`OM_exchange_pointer`)
  — and only that slot, which left every other shared slot with the same
  race: eight workers storing into one Array slot freed a String still held
  elsewhere (Bugs5 OM-1). `OM_store_pointer` itself exchanges now, so every
  counted store releases each old value exactly once.
- **A run that ends with a nominee.** `SCHED_check_process_switch` runs
  before the loop looks at `running`, so a worker whose process had just
  returned off the bottom could still drain, nominate and switch, then go
  home holding the nominee. A finished run neither drains nor switches, and
  `ST_interp_run` hands a nominee back to its ready list on the way out.
  `-serve` never ends a run; a test harness does.

And a fourth in a neighbouring family: `set_active_context` now reports an
oop that is not a context -- with the method, the chain and every worker --
and stops, instead of loading registers from a String's bytes and
dereferencing them.

ThreadSanitizer, run over the same gates, added two:

- **Instance enumeration walked the table while workers allocated.**
  `someInstance` / `nextInstance` read every header's flags and class, and a
  freed header is reused in place by the next allocation that takes its
  slot, so the walk could answer an object half of one thing and half of
  another. `Symbol rehash` walks every Symbol. With workers running the walk
  now happens at a safepoint; it is slow per instance, and enumeration is a
  tool, not a path.
- **The timer's once-init flag** was a plain int written by the first worker
  to arm a Delay and read by every idle worker asking whether a wait is
  pending. It is an atomic three-state now, and two workers arming at once
  no longer both initialise the lock.

## The library's implicit locks, and the first one found

The audit this document asks for -- serialize, replicate, or reorganize every
piece of shared state the 1983 library leans on -- has its first concrete
entry, and it is worth recording in full because of what it looked like.

`SmallInteger>>printOn:base:` writes each digit into `Digitbuffer`, a class
variable holding one `Array new: 32`, and reads them back in reverse. Under a
green scheduler that is correct: no process of the same priority can run
between the write and the read. Here eight workers printing at once write into
the same thirty-two slots and each reads back whichever digits landed last.

What it looked like was **anything but printing**. `i printString = i
printString` on eight workers was true 1,501 times in 16,000. A JSON document
written while other workers were writing their own came back with `00` where
`100` had been put. The diagnostics printed to explain it were themselves
wrong, because they printed integers to say so. And every tool said the code
was clean: ThreadSanitizer saw nothing, because a class variable read and
written by Smalltalk is not a data race in any C; an instrumented allocator
showed no object-table index ever handed out twice; and a build that never
recycled a freed slot, with an abort on any read of a freed object, still
failed at the same rate without ever aborting. Three days of plausible
theories about the collector were ruled out by that last experiment in one
run, which is the argument for building the experiment before the theory.

The fix is **replicate** in the taxonomy above: `lib/Concurrency` replaces the
method with one whose buffer is a temporary, sixty-four wide because this
system's SmallIntegers are 63 bits and `(2 raisedTo: 60) printStringRadix: 2`
had been overrunning the 1983 buffer on its own, with no second worker
needed. `tests/unit/test_parallel_lib.c` holds it: every worker prints every
integer from 1 to 2,000 and checks the length, the first digit and the last.

`Digitbuffer` has no other user. The other class variables in `sources/` that
hold mutable state -- `CachedClassNames`, `TempNameCache`, the `Symbol`
table, the `Transcript` -- are caches and structures rather than per-call
scratch space, and each is a separate question for the same audit.

## The audit, and what it found

The audit was run on 2026-08-25, against every class variable in `sources/`,
`lib/` and `pharo/` (245 of them, 71 written after class initialization, 7
mutated in place) and then against the image itself: a battery of kernels, each
run on eight and on thirty-one workers, each answering a number that only a
correct run can produce. `tests/unit/test_parallel_shared.c` is that battery,
kept. What it found in the library, and what was done:

| Shared state | What eight workers did to it | Taxonomy | Where |
|---|---|---|---|
| `Symbol class>>intern:` — `USTable`, read-modify-write | 1,170 of 2,400 symbols not identical across workers; 132 of 600 at two | serialize | `lib/Concurrency/Symbol.extension.st`, under `LibraryLocks` |
| `Smalltalk at:put:` — a `Dictionary` that grows by `become:` | 245 of 1,600 globals lost; and an unlocked *reader* mid-probe when the table was replaced missed a key that was there | serialize, readers too, and every writer -- `rehash`, `removeAssociation:ifAbsent:`, and Pharo's `removeAll` and `compact` under pharo-collections: rehashing beside four workers declaring 800 globals lost about 500 of them, and under pharo-collections never finished (Bugs07 X-22); a caller's block (`ifAbsent:`, `ifAbsentPut:`, an enumeration's) runs after the lock is given back, enumerations walk a copy taken under it | `lib/System/SystemDictionary.extension.st`, `lib/Collections-Compat/SystemDictionary.extension.st` |
| `Object>>addDependent:` — `DependentsFields`, one `IdentityDictionary` for every model | 143 of 1,600 dependents lost; 18 of 400 at two | serialize; `dependents` answers a copy | `lib/Concurrency/Object.extension.st` |
| `Compiler evaluate:` — installs `#DoIt` in the receiver's class, sends it, removes it | 138 of 800 answers nil, each a worker whose `DoIt` another had removed | reorganize: primitive 188, `withArgs:executeMethod:` | `lib/Concurrency/Compiler.extension.st`, `src/interp/prim.c` |
| `Delay` — the timing process, `initSignals`, a cancelled timer | two workers hung every run | reorganize: a stale signal is a look at the clock | `lib/Concurrency/Delay.extension.st` |
| `ProcessorScheduler>>activePriority`, `terminateActive` — read the `activeProcess` *variable* | a process forked with another worker's priority; a `yield` helper terminating another worker's process | replicate: ask this worker | `lib/Concurrency/ProcessorScheduler.extension.st` |
| `ProcessorScheduler>>yield` — a helper process per call, its block context shared with the caller | one run in two failed at thirty-one workers after everything else was fixed | reorganize: primitive 167 | same, `src/sched/st_sched.c` |
| `CompiledMethod>>setTempNamesIfCached:`, `SystemDictionary>>classNames` — a cache read twice | could tear; not seen to | replicate: read once | `lib/Concurrency`, `lib/System` |
| `SystemDictionary>>classNames` — a cache stored after a flush it did not see (Bugs07 KERNB-9) | a class defined during the walk was missing until the next definition: 2-6 of 200 | reorganize: each flush leaves a fresh mark, the list is stored only over the mark it was computed under, and every caller gets a copy | `lib/System/SystemDictionary.extension.st` |
| `Measure class>>of:` and `MeasureTable class>>default` (`lib/Probe`, in every st2026 image) — a read-modify-write counter, a check-then-act singleton, and the default table's `OrderedCollection` (Bugs07 KERNB-10) | 15,892 of 16,000 counted, two defaults made, thousands of entries lost | compare-and-swap for the counter and the default; the table's entries under a `Mutex` of its own | `lib/Probe/Measure.class.st`, `MeasureTable.class.st` |
| `FileDirectory` — `ExternalReferences` | add and remove with nothing between | serialize | `lib/Files-Fixes/FileDirectory.extension.st` |
| `Behavior>>addSelector:withMethod:` — a method dictionary | not exercised; the same find-then-write | serialize the write | `lib/Concurrency/Behavior.extension.st` |
| Pharo's `MethodDictionary>>removeKey:ifAbsent:`, `rehash`, `compact` and `removeAll`, and `MethodDictionary class>>compactAllInstances`, under the pharo-collections and pharo-weak profiles — each built the new layout aside and then wrote it over the old with `copyFrom:`, one indivisible primitive on Pharo's VM and a field at a time here (Bugs10 KERNB-5; `compactAllInstances`, Bugs11 KERNA-2) | four workers looking up twenty-two selectors beside one removing and re-adding a twenty-third: 26,010 lookups ran another selector's method and 14,463 raised `doesNotUnderstand:` for a selector nobody was removing; three workers performing twenty-two methods while their dictionary was compacted: 45,604 wrong methods and 9,858 refused sends in 3 s | reorganize: the new layout takes the old one's place in one step, `become:`, as 1983's `removeKey:ifAbsent:` does; `compactAllInstances` compacts each dictionary by that `compact`, holding the lock its writers hold | `lib/Collections-Compat/MethodDictionary.extension.st` |
| `Undeclared` — a name a compile could not find, declared there after the look (Bugs10 KERNB-11) | a compile racing `Smalltalk at:put:` of the name it used left a second `name -> nil` in `Undeclared` beside Smalltalk's binding in 191 of 200 rounds, and the next `removeKey:` handed the real binding to `Undeclared`'s `add:`, which kept the stale one: every method compiled in the race answered nil for good | serialize the decision: the name is stored only if neither dictionary has it, asked under the globals lock, by both compilers; `removeKey:` drops a stale entry before it files the binding | `lib/Compiler-Fixes/Compiler.extension.st`, `Encoder.extension.st`, `lib/System/SystemDictionary.extension.st` |
| the C compiler's look-up of a global — Smalltalk, then `Undeclared`, read with no lock, while a class definition moves the name from one to the other, add then remove, under the globals lock (Bugs10 KERNB-12) | read between the add and the remove, the name was in neither: 6 of 400 compiles racing the definition of the class they named raised `undeclared variable` and installed nothing, though the compile had just declared the name | serialize, readers too: the compile holds the globals lock inside the Symbol lock, the order the system keeps | `lib/Compiler-Fixes/Compiler.extension.st`, `src/compiler/image_compile.c` |
| a class variable's binding moved from `Undeclared` into the class pool by `Dictionary>>declare:from:` (`addClassVarName:`, a definition's `classVariableNames:`) — taken out under the globals lock, added to the pool after it was let go (Bugs10 KERNB-12, class variables) | a compile that looked between the two found the name in neither, declared it in `Undeclared` again and bound its method to that; 96 to 109 of 200 compiles racing `addClassVarName:` into a pool slow to add read a variable the class never set | the whole move, the removal and the add, under the globals lock the compile holds across its look | `lib/Collections-Protocol/Dictionary.extension.st`, `lib/Collections-Compat/Dictionary.extension.st` |
| `Transcript` — one `WriteStream` on one `String`, grown by `become:` | eight workers' lines in each other's bytes; ThreadSanitizer saw the freed `String` reused under a writer | serialize each send | `lib/Concurrency/TextCollector.extension.st` |
| class definition — every `ClassOrganizer` (three parallel Arrays replaced one at a time), every class's Set of subclasses (grown by `become:`), the system `ChangeSet` | eight workers defining fifty classes each lost 14-125 of 400 subclasses and 205-229 of 400 organizer entries, and one run in six looped for ever on a torn organizer (Bugs6 KERNB-1) | serialize, readers too | `lib/Concurrency/ClassOrganizer.extension.st`, `Behavior.extension.st`, `ChangeSet.extension.st`, under one `Monitor` |
| `InputSensor>>currentCursor:` — `CurrentCursor`, read for the offset the change leaves and stored after the pointer is moved by the difference; and primitive 216's read and store of the pointer, two holds of the input lock (Bugs10 SIDE-74) | eight workers each showing the cross-hair, the origin cursor and the arrow 3,000 times moved the hot spot -370@-372 from where it began, every `Compiler evaluate:` showing cursors too; on the desktop's one thread a process of higher priority changing the cursor every millisecond moved it 135@75 in 3,000 wakes | reorganize: compare-and-swap on the binding, the pointer moved by the step the swap made, so the moves add up whatever order they come in; lock-free because every compile on every worker passes through it; the move one hold in C | `lib/Graphics-Fixes/InputSensor.extension.st`, `src/gfx/display.c` |
| the changes file a snapshot copies beside the image it saves — copied under the sources lock, which was let go before primitive 97 wrote the image (Bugs10 FILES-10) | a compile waiting for the lock wrote its chunk and installed its method between the copy and the write: the saved image held a method pointing past the end of its file, four snapshots of four beside a compile loop | serialize: `snapshotAs:thenQuit:` holds the sources lock from before the copy until primitive 97 has answered, in both runs; a compile waiting for it is parked on a Semaphore and does not hold up the freeze | `lib/System/SystemDictionary.extension.st` |
| a compile's source and its method — the source logged under the sources lock, the method installed after the lock was let go (Bugs11 FILES-1) | a `condenseChanges` on another worker between the two, which moves only the methods it finds in a method dictionary, left the method pointing into the changes file it replaced: a Tonel load beside 30 condenses ended with 826 methods showing other methods' text, and every later condense refused | serialize: `ClassDescription>>basicCompile:classified:notifying:`, `basicInstall:selector:source:classified:`, `TonelReader>>installAll:` and `Behavior>>compileUnchecked:` log and install under one hold of the sources lock, the compile itself made before it | `lib/Tonel`, `lib/Compiler-Fixes/Behavior.extension.st` |
| `ControlManager` — `scheduledControllers`, one `OrderedCollection` that the desktop's `searchForActiveController` walks, asking each controller whether it wants control, while any process opening a window or a notifier adds to it and the interrupt key's process promotes in it (Bugs10 SIDE-86) | the walk asked `nil` -- `isControlWanted` not understood, in the desktop's own process -- when an `addFirst:` with no room at the front slid the elements along under it, and asked one controller twice when a `remove:` closed up the gap from the front; two processes adding at once on two workers could store into one slot | reorganize, copy on write: `promote:`, `pullBottomToTop`, `scheduleOnBottom:`, `schedulePassive:` and `unschedule:` change a copy, which takes the collection's place by compare-and-swap (`changeScheduledControllers:`), made again on a copy of what another process put there first; a walk goes on over the collection it read; a lock would make the desktop's search wait on any process opening a notifier. And so a window another process closes during a walk is asked once more after its release (Bugs10 SIDE-93): `containsPoint:` sent to nil, in the desktop's own process, by a probe closing windows from a process at user-interrupt priority; a closed window and a released controller answer false to `isControlWanted`, `restore` passes over them, and a window is unscheduled before it is released, not after as in 1983 | `lib/Concurrency/ControlManager.extension.st`, `lib/Graphics-Fixes/StandardSystemController.extension.st`, `Controller.extension.st` |
| a window opened by a process other than the desktop's -- a notifier for its error -- scheduled, and then drawn by that process, two steps that no process of the same priority came between in 1983, and a notifier is tens of thousands of bytecodes to draw (Bugs11 GUI-4) | six processes failing together had their notifiers scheduled in one order and drawn in another, and drawn into each other: 15 rounds of 30 left a screen the schedule's order did not give, 11 with no notifier whole on top, and a click goes to the first scheduled window that holds it | serialize: such a process schedules and draws holding `LibraryLocks`' windows lock (`ControlManager>>scheduleActiveNoTerminate:`), given back before a notifier as the others are, since its section runs a window's own display; the desktop's process, which hands a window to its loop and draws it as it takes control, takes no lock, and its search never waits on one | `lib/Graphics-Fixes/ControlManager.extension.st`, `lib/Concurrency/LibraryLocks.class.st` |

`LibraryLocks` holds the ten locks — a `Mutex` each, but a `Monitor` for
the source files, for class definition and for the weak dictionaries, whose
protected methods send one another — in `lib/Concurrency`,
because a class in `sources/` cannot be given a class variable from `lib/`.
Its `holding...:` methods run their block unlocked while the lock does not yet
exist — that is the bootstrap, single-threaded by construction — and never
after.

A process that stops to wait for the person holds none of these locks while
it waits. A notifier -- for an unhandled error, a `halt`, a `notify:`, the
interrupt key, or `primitiveError:` when the notifier itself cannot open --
stops its process where it stands, and a stopped process runs no `ensure:`,
so a lock it stopped inside stayed held for as long as the notifier was
open. Three of the sections run code that is not the library's own and so
fail in the ordinary way: the Transcript's (a dependent's `update:`, and
a collection's `do:` until SIDE-98 took it out; Bugs10 SIDE-92), the weak
dictionaries' (the keys'
`hash` and `=`, where a failing key held every weak dictionary's writers in
the image and the Finalizer, so nothing was mourned; Bugs10 SIDE-97), and
the dependents table's (the `=` of what `removeDependent:` is given, where a
failing one held every `changed:` in the image, and the notifier could not
even open, since building it makes views dependents of their models under
the same lock). `LibraryLocks class>>releaseHeldBeforeWaiting` gives back
every one of the ten the process holds -- a `Monitor` its whole depth --
before the notifier is built. An abandoned process is unwound, and each
`critical:` gives back only a lock that is still its own; a proceeded one
goes on with the rest of its section without the lock.

The finalization process's work is given back the same way (Bugs10
SIDE-102). A `#mourn`, a `#finalize` and a weak key's `hash` run on that
process, and on the desktop a `halt` or a `notify:` in one of them opens a
notifier on it: nothing was mourned anywhere while the notifier was open,
and closing it terminated the process for the rest of the run.
`releaseHeldBeforeWaiting` sends `Finalizer class>>handOverBeforeWaiting`,
which makes a new process the finalization process when the one stopping
is it; the stopped one, proceeded, finishes the drain it was in and ends.
And a finalization process that ends while it is still the one --
terminated from outside, or by code that terminates the active process --
starts its successor from its `ensure:` (`Finalizer class>>workerEnded:`).
Dictionaries waiting for the end of a drain are taken one at a time, so a
stopped process holds only the one it stopped in. A wait for the person
hands the work on too (Bugs10 SIDE-104): a `#finalize` or a `#mourn` that
asked `confirm:` on the desktop held the finalization process in the
question's control loop, and nothing was finalized or mourned anywhere
until the person answered -- a wait, not a stop, so no notifier opened and
nothing was handed on. Every wait for the person sends
`handOverBeforeWaiting` as it begins: `Controller>>startUp`, which
`confirm:` and `FillInTheBlank`'s `request:` come to, `PopUpMenu`'s
startUps, `Sensor waitButton` and `waitNoButton`, `Rectangle
class>>fromUser:` and `originFromUser:grid:`, and `BitEditor
class>>locateMagnifiedView:scale:`. The asking process, answered, finishes
its drain beside the new one and ends, as a proceeded one does. The locks
are not given back across a wait, so a question asked inside one -- from a
weak key's `hash` or `=` in an `at:put:`, say -- still holds that lock's
other users, the new finalization process among them, until it is
answered. A `#finalize` that waits for something else -- a `Delay`, a
socket, a `Semaphore` -- holds the finalization process for as long as
it waits; that is the finalizer's own to avoid, by forking the wait.

With no desktop -- a bootstrap, `-eval`, a `-serve` worker -- none of
these waits waits (Bugs10 SIDE-107). `Sensor waitButton`, `Rectangle
fromUser` and the bit editor's placing raise an `Error`, and `confirm:`
signals a resumable `Warning` that the answer resumes; but a menu, a
`FillInTheBlank` prompt and a `BinaryChoice` asked directly waited for a
button or a key that nothing can press, and held the worker they ran on
for as long as the server ran -- and `FillInTheBlank`'s `message:...`,
which hands its window to the desktop, terminated the process that asked.
They are asked as `confirm:` asks now: unhandled, a menu answers 0, a
prompt the empty String and a `BinaryChoice` no. And a menu's loops yield
on each pass, as every other wait for the person does: 1983's are bare
backward jumps, and a menu up held its worker from every other process at
its priority -- on one worker, a counter beside it never ran.

Opening a window with no desktop raises an `Error` too, saying there is no
desktop to open it on (Bugs10 SIDE-109 and SIDE-110). Every open comes to
`StandardSystemController`'s four, and two of them end in
`ControlManager>>scheduleActive:`, whose last act is `Processor
terminateActive` -- 1983's desktop opening a window from its own process
and handing the screen to the window's: with no desktop the window went to
nobody and the process that opened it ended with no answer and no error,
under `-eval` `every process is blocked`. The opens that frame the window
asked the person first, and `-eval`, which answers nil to a send that
failed and goes on, then waited in `getFrame`'s loop until its bytecodes
ran out; and the two opens that do not terminate scheduled the window for
a desktop that never asks it anything, one more controller kept for every
window. Each open, `scheduleActive:`, `scheduleActiveNoTerminate:` and
`getFrame` ask first now, and raise before they frame, draw or schedule
anything. An `Error` and not a `Warning`, as for `waitButton`: an open has
no answer to resume with, and what followed an open in 1983's desktop
process never ran. A process that does not handle it goes on, or ends, as
for any error nobody handled; nothing is terminated by the open itself.

1983's `Form exampleMagnify`, `Form exampleShrink` and `DisplayText
example` run until a mouse button goes down, and with no desktop held
their worker for as long as the server ran; their loops were bare backward
jumps, so on a desktop each held its worker from every other process at
its priority while it ran. They raise an `Error` with no desktop, as
`waitButton` does, and yield each time round (Bugs10 SIDE-111). `Form
exampleSketch` follows the pointer for as long as a button is held, in
the same bare loop, and held its worker so while the person drew; it
yields each time round too, and with no desktop raises before it makes
its pen (Bugs10 SIDE-114).

`No desktop` for these questions is `Object>>canAskUser`'s no, not
`canOpenUserInterface`'s (Bugs10 SIDE-113). Each takes control itself and
needs only a screen, so a window open for `-run` is enough; asking for a
desktop, which is the process the desktop's first `searchForActiveController`
records, a menu, a prompt, `confirm:` and `waitButton` asked under `-run`
before that -- by a start-up before its control loop, or a process it forked
above the desktop's priority -- answered as though nobody were there, with
the window up. A notifier, an inspector and `FillInTheBlank`'s `message:...`
are handed to the desktop's loop and still ask `canOpenUserInterface`: from
a start-up that has not reached its loop, that hand-over would stop the
start-up and the desktop would never come up.

And a `-serve` or a bootstrap has no desktop, whatever the image holds
(Bugs10 SIDE-117). The process `canOpenUserInterface` asked for travels with
the image: one saved from a running desktop resumes with it recorded, and
under `-serve` the saved desktop's process is resumed into its loop, as a
desktop image's own startup is there. So such an image took
itself for a desktop with nobody at it: a menu or `confirm:` waited for ever
for a click, an error, a `halt` or a `notify:` -- in a request, say --
opened a notifier nobody could see and stopped its process in it for good,
and opening a window ended the process that opened it. The VM says which
runs nobody can ever be at (`GFX_set_windowless`, primitive 210's command
3, `InputSensor>>canHaveUser`), and `canOpenUserInterface` answers no in
them, so they answer as any headless run does; `-run`'s desktop, and a
program's that drives the image itself as the test suites do, is a desktop
as before. A test that fakes a desktop under `-serve` (test_serve_faults'
SIDE-97 check and the ones after it) makes `canHaveUser` answer yes for its
length.

Nor does the desktop's loop go round there (Bugs10 SIDE-120). Its two
loops -- `ControlManager>>searchForActiveController`'s, and
`Controller>>controlLoop`'s while a window holds control -- run a pass and
a yield at a time until the person does something, and at a `-serve`
nobody ever does: the resumed desktop held a worker for as long as the
server ran (a desktop image served alone took 3.99 s of processor in 4 s
and served nothing), and on one worker nothing below the desktop's
priority ever ran. Each pass asks `ControlManager>>
suspendWhileNobodyCanBeHere` first, which suspends the desktop's process
-- only the desktop's, the one `activeControllerProcess` records -- for as
long as `canHaveUser` says no; the run gives the worker to everything
else, and a desktop image with nothing else to run stops at once, as any
run whose every process waits does (`every process is blocked`). The
process is suspended and not ended, and stays recorded as the desktop's,
because the image can still be saved from that run, by a request say: the
run that resumes such an image asks `ControlManager>>
wakeDesktopSuspendedBeforeResume` (from `SystemDictionary>>
snapshotAs:thenQuit:`), which resumes it where somebody can be at the run,
so under `-run` the image comes up as a desktop. test_serve_faults'
SIDE-120 check and test_image's hold both.

Where somebody can be at the run, the same loops wait for input when nothing
happens (Bugs10 SIDE-121). They went round a pass and a yield at a time
under `-run` too, and an idle desktop held its one thread at full speed for
as long as the window was up (3.98 s of processor in 4 s). A pass notes how
many input words `EdgeInputState`'s process has taken as it begins, and
ends, where nothing wanted control, waiting on a Semaphore of its own until
that process takes another or a 16 ms `Delay` signals it, unless one was
taken during the pass. The Semaphore is put among the input state's waiters
before the count is looked at the last time, so a word is never slept
through; the waiters are an Array replaced, never changed in place, by the
input process and by each waiter, and every replacement is a
compare-and-swap (`EdgeInputState>>changeWaiters:`, Bugs10 SIDE-124). A read
and a store made in two steps let a loop at a higher priority, woken
between a lower one's read and its store -- two loops waiting at once, the
desktop's and a `confirm:` asked from above it -- put its Semaphore in and
lose it to that store, and wait out its frame for a word already taken; a
change now made again on the Array another process put there loses neither,
and the input process, which takes every word, never waits on a lock a loop
holds. test_image's SIDE-124 check makes that interleaving happen every
time: `lost woken` before, `woken woken` after. A process forked at the
desktop's priority, which before ran between the desktop's passes, runs
while the desktop waits, and one below it runs at all. The VM allows the
wait only under `-run` with no bytecode limit, no `-wiggle` and no
`-inject` script still to post (primitive 210's command 4): those runs are
timed in slices, and a desktop that waited would stretch them by the clock.
And while every process waits, `-run`'s thread pumps the window between
waits on the scheduler's bell of at most a millisecond rather than ten
thousand sleeps a second, so a `Delay` still ends the wait as it fires
(`IDLE_PUMP_WAIT_NS`); a close of the window ends the run at once with a
`Delay` armed, where it waited for the slice to end. test_image's SIDE-121
check holds the wait, and the run: `waits punctual runs runs` and about
0.3 s of processor in 2.8 s, against `polls punctual starved runs` and
2.7 s before.

The desktop's own loops that follow the hand yield on each pass too
(Bugs10 SIDE-112). `-run` runs every process on one thread, and 1983 wrote
most of the loops that run until the person lets a button go as bare
backward jumps: a list following a held button (`ListController` and
`SelectionInListController>>redButtonActivity`), a text selection or a
scroll-bar marker being dragged (`Paragraph>>mouseSelect:to:`,
`ScrollController>>scrollAbsolute`), a bit editor painting, a form editor's
brush following the pointer, copying or rubber-banding, a window being
moved (`DisplayObject>>follow:while:`), and `Rectangle
class>>fromUserAspectRatio:`'s corner. For as long as the button was held
-- in a form editor, for as long as the pointer rested in it -- no other
process at the desktop's priority ran, a do-it's `[...] fork` among them:
a counter beside the desktop ran between none and five times in each
gesture of 6,000,000 bytecodes. Each yields as the last thing in its pass,
after the pointer is read, so the loop's question about the button and its
read of the pointer stay together (SIDE-52); the yield is not in `Sensor`'s
button questions, which every `isControlWanted` asks too and which would
then give a busy process several turns in each pass of the desktop's
search (`lib/Graphics-Fixes/Controller.extension.st`; held by
test_image's SIDE-112 check).

A yield gives way only to a process at its own priority, so each of those
loops, and the waits for the person beside them -- `Sensor waitButton` and
`waitNoButton`, a menu, a window's frame being placed and dragged out --
still held the desktop's one thread at full speed while it waited, and a
process below the desktop's priority never ran (Bugs10 SIDE-123). The yield
in each is `InputSensor>>yieldUntilInputSince:`: the SIDE-121 wait for the
next input word or a frame, unless one was taken while the pass ran, then
the yield, then the mark for the next pass. The yield stays where SIDE-112
put it, and a process beside the loop still runs between its passes; one
below it runs while it waits. Where the loops may wait, a move of the
hand is put into the input stream by the pump that sees it, so a loop that
follows the pointer is woken by the move rather than at its frame's end
(src/gfx/display.c, `GFX_pump`). test_image's SIDE-123 check holds four of
the waits: `waits` for each, and 0.07 s of processor in 3.3 s, against
`polls` and 2.13 s before.

The emergency evaluator control-shift-C forks (`Object>>
forkEmergencyEvaluatorAt:`, at user-interrupt priority) waits for each
key in the keyboard queue, `Sensor keyboard`, which holds nothing while
it waits and is woken as the key comes (Bugs10 SIDE-115). 1983's asked
`Sensor keyboardPressed` in a bare loop, and a yield would not have
helped: nothing else runs at that priority, and every process below it
on its core was starved for as long as the person took to type. Woken
at once and above the desktop, it still takes each key before anything
below it can; a look every few milliseconds would let the desktop's
text editor take keys typed for the evaluator.

And a weak dictionary's rebuild at the end of a drain asks its live keys
for their `hash` outside the weak dictionaries' lock (Bugs10 SIDE-103 and
SIDE-105): a halt there stops the process outside the lock, so a proceeded
rebuild still puts its table in place under it and keeps what the owner
wrote meanwhile, where it threw that away; and a key whose `hash` fails is
kept in the slot it held, said on standard error, while the dead entries
are taken out, where the first such key ended the rebuild and every dead
entry stayed in the table, holding its key, for as long as the key's
`hash` failed. SIDE-103 asked again under the lock for a key the owner put
or moved after the first asking, and a halt in that one stopped the
process inside the lock as before, a key put while its notifier was open
being lost when it was proceeded. The lock is taken only to look now: if
every live entry stands where a home was found for it, the table is built
and put in place with none of the program's code run; if not, the lock is
let go, the new entries' homes are found outside it, and the rebuild looks
again. An owner that writes without pause could change the table between
every look and the next, so from the fourth look on the homes of the
entries written since the last are found under the lock -- `hash` the
owner's own `at:put:` asked under the same lock a moment before -- and
the table is put in place only if the process still holds the lock and
the table is as it was, so a halt there that is proceeded loses nothing
either. Nobody else writes the table while the rebuild holds the lock,
so a table changed under that asking, the lock still held, was changed
by the hashes just asked: a key whose own `hash` puts a new key of its
kind into the dictionary each time it is asked gave every look a new key
to ask, and the rebuild looked for ever, the finalization process held
in it (Bugs10 SIDE-108). The rebuild gives up then, leaving the dead
entries marked for the dictionary's next rebuild and saying so on
standard error; a grown table is asked under the lock from the fourth
look on too, its hashes being the ones the grow asked under it.

Two things the audit left alone, on purpose. The GUI's globals — the
`ParagraphEditor` clipboard, the lazily-built menus, `Cursor`, `Project` — are
shared by design under one active controller, and a race there produces a
second identical menu (`InputSensor`'s `CurrentCursor`, which the table
lists, is the exception: the pointer is kept under the hot spot by moving it
by differences, and a lost update there moves it for good, Bugs10 SIDE-74;
`Cursor>>showWhile:` still puts back the cursor it found, so two blocks that
overlap without nesting leave up the cursor the first put up, as they did in
1983 between priorities, and no lock mends that without being held across
the block; and `Cursor`'s own `CurrentCursor`, set by `Cursor
class>>currentCursor:` and read by `Cursor>>changed:` a bytecode before each
shows a cursor, left a cursor no longer current on the screen when another
process changed it between, 22 of 1,000 direct sends against a show at a
higher priority, so each shows the current cursor again until it is still
current after the show, Bugs10 SIDE-75; and `View>>insetDisplayBox`,
`displayTransformation` and `getViewport`, caches that another process's
`unlock` -- or, what emptied them on the desktop, the window's pump fitting
the display to the window between two slices (`screen_follows_display` in
`src/main.c`, Bugs10 SIDE-78) -- could empty between the check and the
answer, so that the desktop's own `isControlWanted` failed on nil at
start-up, answer the value they checked; the other 1983 interface methods
that check a variable and read it again are listed, with why none of them
is reached, in `lib/Graphics-Fixes/View.extension.st`; and the same three
caches computed across such a reset stored what they had made of the old
window over its nil, so the screen view kept its old size after the first
fit in 10 of 20 start-ups, and now mark the variable with an object of
their own before computing and keep the value only over that mark, by
compare-and-swap, which a reset's nil makes fail, Bugs10 SIDE-84). `Object`'s
`ErrorRecursion` was not among them, and its race was not benign: it is the flag 1983's notifier opening set and
cleared around the building of the window, one for every process, so of five
forked processes failing together the fifth took the first one's opening for
a recursion of its own, went to `primitiveError:`, read the next key typed
anywhere and started a second control loop beside the desktop's. The opening
asks the process's own stack now, and `primitiveError:` in a process that is
not the desktop's suspends it (`lib/Concurrency/NotifierView.extension.st`,
Bugs10 GUI-4). And a `WriteStream` shared by every worker loses
characters (14,217 of 16,000 at eight), which is the contract above: base
collections and streams are yours to guard.

A scan of class variables cannot see shared state that is an instance variable
of an object everybody reaches, and the seventh audit (Bugs07) found such a
case in the text machinery. Every `CharacterScanner` -- the composer, the
displayer and the hit test behind every `Paragraph` -- wrote its stop
selectors into the stop-conditions `Array` of its `StrikeFont`, and every
paragraph of a style shares the style's fonts, so all of them wrote one
`Array`; a composer and a displayer disagree about the space slot, and on
eight workers three compositions in four broke lines mid-word while displays
died with `space` not understood (GUI-3). The fix is **replicate**: the table
is the scanner's own, copied from the font once and refilled from it at each
run (`lib/Graphics-Fixes/CharacterScanner.extension.st`; held by
`bugs7c_gui` in `tests/unit/test_serve_faults.c`). Fonts, styles and the
Forms a pool hands out are the kind of shared instance to look at next.

The same audit found a class variable the scan above passed over because
nothing ever assigns it: `Form`'s `OneBitForm`, one 1x1 `Form` made by
`Form class>>initialize` and only ever written through. `Form>>valueAt:`
blitted a pixel into it and then read its word, and `valueAt:put:` painted it
and then blitted it out -- two steps with nothing held between them, so on
eight workers one read in eight and half the writes came back with another
worker's pixel (GUI-4). The fix is **replicate**: each call blits through a
1x1 `Form` of its own (`lib/Graphics-Fixes/Form.extension.st`; the same
test). Mutated in place is the other half of that scan's question, and the
one it did not ask.

So is code written into. `ContextPart`'s simulator -- the Debugger's `step`
and `send`, and `ContextPart class>>runSimulated:` -- ran a primitive for real
by writing its number into a literal of one of seven template methods in
`Object` (one for each number of arguments, none to six since Bugs10
INTERP-1), held in the class variable `TryPrimitiveMethods`, and sending it:
seven methods every process shares, written and then run, so two workers
simulating at once ran each other's primitives (found while fixing GUI-5).
The fix is **replicate**: the number goes into a copy of the template, made
for the call and run with `withArgs:executeMethod:`
(`lib/Kernel-Methods/ContextPart.extension.st`; the same test).

And an object shared by design keeps its own state. Pharo's `Announcer` is
the one object of Announcements-Core that every worker announces through,
and its registry is guarded; its other three pieces of state were not
(Bugs10 KERNB-4). `suspendAllWhile:` counts with a read and a store, and
eight workers' balanced calls left the count at 79, after which every
`announce:` went to nobody; `prevent:during:` put back a copy of the
prevented set taken before another worker's prevention began, which left
that class prevented for good; `suspendAllWhileStoring:` tested for its
collection and then made one. The fix is **serialize**: a `Mutex` of the
announcer's own around each read-modify-write and never around the block,
the prevented set made afresh from the preventions in force and never
changed once in place, so `announce:` reads it unlocked
(`pharo/Announcements-Core/Announcer.class.st`, a local edit its
`PROVENANCE.md` records; `bugs10_kernb4` in `tests/unit/test_serve_faults.c`).

## Six faults in the scheduler, found by the same audit

The Delay and yield kernels did not fail in the library. They failed in
`src/sched/st_sched.c`, and each fault looked like something else until an
invariant was written down and checked. The invariant is: **a process runs on
one worker at a time, and a worker holds what it runs.** Every symptom below
— a frame overflowed, a `Delay` "already waiting", a mutual-exclusion
`Semaphore` signalled more often than taken, a `SortedCollection` whose compare
answered nil, a `Process` that came back as a `MethodContext` — was that
invariant broken, seen late. The scheduler now refuses to nominate a process
that is still on a list, and says so, rather than letting the symptom arrive.

1. **An idle worker never looked at its own nomination.** The timer's signal
   is drained by whichever worker drains it, and resuming a waiter that
   outranks that worker's parked process *nominates* it rather than queueing
   it. The idle loop only looked at the ready lists, went on idling with the
   process in its hand, and the other workers — every worker idle, no timer
   armed because it had just fired — declared every process blocked and
   stopped. Two workers waiting on one-millisecond delays hung every run; one
   never did, because the single-worker path checked exactly this.
2. **A process was linked onto its semaphore before it was parked.** One list
   operation wide, and twenty-four workers found it in seconds: a signaller
   on another worker took the process off the list and ran it from the
   context it had been parked with *last* time. Parked first now, under the
   semaphore's lock.
3. **A preempted process went onto the ready list while it was still
   running.** Chapter 29 sleeps the active process and switches later, which
   is fine when only one thread can run it. Parked first now — and a process
   this worker has already parked and handed on is not requeued at all, which
   is how a terminated `yield` helper was being run a second time.
4. **The timer's signal did not take the semaphore's lock.** `wait` reads the
   count and links under it; a signal between the two saw an empty list,
   spent itself as an excess, and left the timing process linked for ever
   with the count at one. One worker never showed it: the drain and the wait
   were the same thread.
5. **A running process was kept alive by nothing but the last worker's
   switch.** The switch released the nomination's count once the process was
   active, trusting the image's `activeProcess` variable to hold one — one
   slot, for N workers. The next switch on any worker stored over it, and a
   process executing on some core was freed. The Delay timing process came
   back as a `MethodContext`, with its semaphore pointing at it. A worker now
   keeps the count for as long as the process is active, which is also what
   the collector counts when it visits each worker's active process.
6. **The safepoint wrote a parked process's registers over a running one's.**
   Every worker stores its registers into its active context before a
   collection, idle workers included — and an idle worker is one whose last
   process was parked and taken. `ST_store_active_context` is now a no-op for
   a disowned process.

And one hazard that is not a fault but a property: `Set>>grow` makes a bigger
copy and `become:`s it, so an unlocked reader that has already read the old
`basicSize` probes the new table with the old arithmetic. That is why
`Smalltalk`'s *readers* are locked as well as its writers, and why a
collection shared between workers wants a lock around its reads too, not just
its writes.

## Stopping a process from outside it

The third audit (Bugs3 B3, B9, B13, B16, B17) found the one question Chapter
29 never had to answer: *is that process running somewhere?* With one thread
a process that is not the active process is on a list or suspended, and its
`suspendedContext` is where it stands. On a pool, a process on another core
is on no list and its real stack is in that core's registers. Every 1983
method that touches another process assumed the first world: `terminate`
unlinked it from nothing and cleared a field nobody read, so the loop kept
counting; `suspend` said it was not active; `signalException:` gave up on the
nil it found; and `resume` -- of the active process, or of a process another
worker was running -- queued it, so an idle worker ran it from a stale
context and two threads were inside one context.

Two tables in `st_sched.c` answer the question and act on the answer, and
the shape of each is the argument for it:

- **What each worker has in its hands.** Every worker publishes, in a static
  row that outlives its thread, the process it is executing (`held`), the
  one it will switch to (`nominee`), and one it has taken off a list and not
  yet put anywhere (`taken`). Three atomic words, written only by the owner,
  read by anyone. The discipline that makes them exact is that a process is
  written into the slot it is moving *to* before it is cleared from the one
  it is moving *from*, and cleared from `held` only once it has *landed* --
  the list holds it, or it is free on purpose. A reader that sees a process
  in no row and on no list has seen it free, *provided* nothing can make it
  un-free behind the reader's back.

- **Processes that must not run.** That proviso is the second table: a
  worker that wants a process stopped names it there, and every place a
  process can start or continue running honours the name -- a worker
  executing a named process parks it onto its ready list at its next
  bytecode and goes to find something else, a named nominee is released
  to its ready list instead of switched to, no signal and no idle worker
  takes a named process off a list, and `resume` refuses it. A named process
  can only move towards being free. So `primDetach:` names the process, then
  loops: take it off its list under that list's lock if it is on one, or
  wait a moment if some row names it, or -- neither -- conclude. The
  conclusion is sound because the exits are closed, and it is what
  `terminate`, `suspend` and `signalException:` in `lib/Concurrency` go on
  from. The moment is a scheduling instant and no more (Bugs10 SCHED-11):
  a worker inside a native call -- a database query, a key derivation --
  reaches no bytecode until the call returns, and a stopper waiting for
  it in the primitive held its own worker as long, running nothing else,
  the Delay timing process included. So when the row's worker is in a
  native call, or the wait passes five milliseconds, the stopper lets go
  of the name and the hold and answers 6, and waits on a Delay as for a
  held process (below). The wait has one exception: a worker inside `primDetach:` never
  reaches the bytecode it would be parked at, so two processes detaching
  each other would wait for each other for ever (Bugs6 SCHED-1). A caller
  whose own process is named, and whose target has the lower oop, gives
  way instead: it un-names its target and answers 5, parks at its next
  bytecode, and -- if it is ever resumed -- yields and asks again. The oop
  order makes exactly one member of any cycle give way. And a process the
  primitive has stopped stays *held* by its stopper -- a second table, off
  the hot path -- until the stopper releases it with primitive 235, which
  resumes it first when that is wanted: `resume` from anyone else is
  refused meanwhile, and a second stopper's `primDetach:` answers 6 and
  retries -- by a one-millisecond Delay, not a yield, since the holder
  may be of a lower priority on the same worker (Bugs6 SCHED-7, Bugs07
  X-5). The hold is taken first, before the process is
  named, so a stopper that finds it held leaves no trace; a full table
  answers 6 too; and each entry counts the process it holds and its
  holder, and is visited by the root walk. Only the holder lets go
  (Bugs07 SCHED-2): a release with false from anyone else does nothing,
  and one with true fails without touching the hold. Any process could,
  and a stopper's late second release took away the hold the next stopper
  had just taken; that stopper's own release then failed and left the
  victim parked by nobody inside its section, holding its Mutex. Nor does
  the holder's release refuse a process for being named: nothing can take
  a held process anywhere. And the stopper cannot itself
  be stopped while it holds (Bugs07 SCHED-1): the detach and everything
  done with its answer run in `Process>>detach:thenDo:`, whose frame,
  once past the primitive, a `terminate` or `signalException:` of the
  stopper lets finish first, as it lets an unwind block finish -- and
  `terminate` waits for it. A `suspend` of the stopper waits for the
  stop to end too, and suspends it outside (Bugs07 X-5): suspended
  inside, it kept its victim held for as long as it slept. Nor is a
  process suspended inside Delay's `AccessProtect` section, which every
  `Delay>>wait` passes through; it is let finish the section first, as a
  stopper is (Bugs09 SCHED-3). Suspended there, no Delay in the image
  fired until it was resumed. The lock has one other holder, a process
  writing a snapshot, which holds it from before the write of the image
  to after it inside `Delay class>>holdingAccessProtectForSnapshot:thenGiveBack:`;
  a process found there is let finish the write the same way (Bugs10
  SCHED-5). Nor is a process lowered below the timing priority by another
  while it is inside `Delay class>>holdingAccessProtect:` (Bugs11
  SCHED-1): `p priority: 3` stored the field wherever `p` stood, and
  lowered there -- holding the lock, waiting for it, or handed it -- `p`
  sat at the back of the priority-3 list with every worker busy above it,
  and no Delay in the image fired again. `Process>>priority:` stores a
  lowering of another process through `primPriority:floor:` (primitive
  237 with a second argument), which refuses, in the same step under the
  ready lock as the store, to take a process from the timing priority to
  below it; refused, it looks with the process stopped
  (`lowerAcrossTimingPriorityTo:`), stores the priority if the process is
  outside the section, and otherwise waits a millisecond and asks again,
  as `suspend` does. The section raises its caller with the same
  primitive, and puts back the priority it answers, so a lowering stored
  just before the raise is the one put back. Before the
  primitive the stopper holds
  nothing and is stopped like any other process: two processes
  terminating each other must not both be let go on to do it. A stopper used to
  release in an `ensure:` entered several bytecodes after the detach, and
  one terminated in between left its victim held for good, or let go of
  it without resuming it. `resume` (primitive 87) decides "parked and
  free" and resumes in one act under the held table's lock, the lock a
  hold is taken under (Bugs07 SCHED-3): its five reads used to be made
  with no lock, so two workers resuming one suspended process both found
  it free, and both queued it -- or, when it outranked them, both
  nominated it and two threads ran one context. Now the second waits for
  the first and finds the process on its ready list or nominated. The
  reads are also made under the ready lock, and the workers' hands are
  read on both sides of the list (Bugs07 X-8): a process moves between
  lists and hands by itself and by signals too, with neither lock, and a
  resume that read the list before a process linked itself onto a
  Semaphore and the hands after it let go nominated a waiting process.

`terminate` then runs the process's `ensure:` blocks, innermost first, *on
the terminating process*, the way `Exception>>unwindTo:` and Squeak's
terminate before `runUntilErrorOrReturnFrom:` ran them -- the only model
this system's machinery supports, and enough for what an `ensure:` is for.
Two places a process is let out of first rather than unwound from: an
unwind block it is already running (the frame is disarmed before the block
runs, so an unwind from outside would skip the rest of it -- half of a
`Mutex>>release`), and a `critical:` section it is *running* in (the lock's
`ensure:` would give the lock back around a half-done update; Delay's queue
was left with a nil at its head, Bugs6 SCHED-7). The process is resumed to
finish, and the terminate or the `signalException:` takes effect when it
has -- for a section, through the section's own unwind block, which runs
however the section ends. A process *waiting* inside a section is unwound
as before: a wait is a stable point. So is a process inside a Mutex's or a
Monitor's section that does not hold its lock at that moment -- woken in
`Monitor>>waitForChange` and not yet holding the mutex again, the ordinary
state of a consumer of a busy `SharedQueue` (Bugs07 SCHED-4) -- and a
process let finish a section does not go to sleep in it: Monitor's waits
send `Process>>stopIfDeferred`, which acts on the put-off request there.
Let finish and then waiting, a consumer was ended only by the next item,
which it took and nobody received. And the request is not written into the
section's unwind block as code; it is kept in a `DeferredStop` there, acted
on only by the process it was made for (Bugs07 SCHED-5): run by a
terminator, the unwind block only releases the lock.
A section is let finish for a grace -- `DeferredStop graceMilliseconds`, a
tenth of a second -- and no longer (Bugs07 FIXES-3). `terminate` and
`signalException:` wait for it that long; a section still running then
*gives up*: it no longer counts, the process is stopped again and unwound
from outside (its `ensure:` releasing the lock), or the exception is taken
back out of the `DeferredStop` and delivered where the process stands --
unless a terminate has been asked of the process too: that exception is
never raised, and a signaller whose grace runs out first leaves the section
to the terminator (Bugs07 X-8). `DeferredStop graceMilliseconds:` sets
another grace, and nil puts the tenth of a second back; a test that asks
what happens when a section is let finish sets one no run outlasts, since a
run descheduled for a tenth of a second gives the section up. A
section entered inside the one given up is one of its own, with its own
grace, so a library section the process happens to be in is still let
finish. Without the bound, a loop inside a user's `aMutex critical:` could
not be stopped: `terminate` returned at once and the process ran on holding
the lock. The bound is a time and not a list of the library's sections
because the frames cannot tell them apart -- `Monitor>>critical:` runs
`SharedQueue`'s two stores and a user's loop alike, and `LibraryLocks` runs
whatever block it is handed -- and what made the deferral wrong was never
who wrote the section but that nothing ended it.
An unwind block a process is let finish has the same grace under
`terminate` (Bugs09 SCHED-2): `terminate` waits for it, so it returns with
the process ended and not still inside `Mutex>>release`, and a block still
*running* when the grace is over -- a loop -- is given up: the process is
stopped again, that block is not let finish a second time
(`terminateAbandoning:` remembers its frame), and the process is unwound
from outside from where it stands, the rest of that block lost and the
blocks outside it run. `terminate` used to return at once and leave such a
process running for good. A block *waiting* on a Semaphore when the grace
is over is put back into its wait instead and `terminate` returns: the wait
is for somebody -- a Mutex the cleanup needs, or the terminator itself,
which may signal it once `terminate` returns (Bugs5 OM-5) -- and the
process finishes the block, and ends, when the wait does. One waiting for
a signal that never comes waits for good.
The VM's own two errors are put off in an unwind block as well (the
Symbols lock left held by an OutOfMemory, found beside Bugs10 OM-2).
`OutOfMemory` and `RecursionDepthExceeded` replace the send they are
raised at, so raised between the disarm and the block's last bytecode they
leave the block unfinished, and the handler's return unwinds past a frame
that is already disarmed: told in `runUnwindBlock` as it ran
`Mutex>>release`'s block, a loop interning Symbols left the Symbols lock
with no owner and its Semaphore unsignalled, and the next `asSymbol`
waited for good. A process running an unwind block -- a frame whose
receiver is an `ensure:` or `ifCurtailed:` frame, which is
`runUnwindBlock` and what it sends -- is given room past the table's
ceiling without being told, and runs on past the depth ceiling within half
the allowance; it is told at the first refusal or activation over the
ceiling after the block (`doc/MultiThreading.md`). A block that runs away
inside that room is told after all, and is left unfinished as before.
Nor is a process ended for climbing on past the allowance after it was told
while it runs such a block, or one of the sections below, begun near the top
of its stack: it finishes it, and is ended at its next activation past the
allowance outside it (Bugs11 OM-3). Ended inside, a recursion that interned
a Symbol at every level left the Symbol lock owned by an ended process, and
every later `asSymbol` of a new name waited for good. The same holds for a
process ended for want of room when it cannot be told -- past its
`OutOfMemory` rope, or with no lift left to give it: it is given room to
finish the block or section and is ended outside it (`doc/MultiThreading.md`).
So is a process inside Delay's timer-queue section, a frame of
`Delay class>>holdingAccessProtect:` or of the snapshot's hold, marked with
primitive 196 for the VM to find (Bugs10 SIDE-11, the owner's decision):
told there, a process reached its handler with `AccessProtect` held, and a
handler that waited on a Delay -- a retry's pause, a timeout -- waited for
good on a lock its own process held, and every Delay in the image with it.
So is a process inside a section of one of `LibraryLocks`' ten locks --
the Symbol table, Smalltalk's entries, the method dictionaries, the
Transcript, the dependents table, the open directories, the source files,
class definition, the weak dictionaries, the order of the windows on the
screen -- whose `holding...:` methods are
marked 196 too (Bugs10 SIDE-20): told inside, a handler that did what any
code does without asking for a lock, `asSymbol` on a new name or
`Smalltalk at:put:`, took the same Mutex again and was refused as a
re-entry, `Mutex is already held by this process`, raised inside the
handler where its `on:do:` no longer guards (3 or 4 depths of 91 around a
ceiling of 2000, and 3 and 9 or 10 trials of 40 of sweeps near the table's
ceiling); the three that are Monitors let it into a section half done. A
lock that belongs to an object the program holds -- a `SharedQueue`'s, a
`Promise`'s, a `Mutex` of its own -- or to a subsystem that takes it only
in its own explicit sends (the Finalizer's, the REST loader's,
`TonelSource`'s) is not marked: a runaway inside the program's own
`critical:` is told where it is.
And no section raises an error of its own (Bugs10 SIDE-11, the refusal
raised outside the section): a second wait on a Delay already waiting, or
a wait on a Delay with neither a duration nor a time, is decided inside
and refused once the lock is given back, where it was raised inside and a
handler that waited on a Delay at the refusal waited for good; a Semaphore
for a Delay to signal is checked when it is handed over, not when the
timing process signals it; and an `Error` the snapshot raises inside its
hold is raised again once the hold is given back.
The send that starts the block on `ensure:`'s normal path, `thisContext
runUnwindBlock`, is the block's too (Bugs10 SIDE-6): raised in its place,
an error left the frame armed and the block to run only when the error
unwound past it, after the handler, which found `Mutex>>release` with no
owner and no signal and, taking the same Mutex, waited for good. And
`release` signals only once its store is made: refused at `ensure:`'s
`self value`, the block that clears the owner never ran, and the unwind
signalled a Mutex that still named its holder.
A terminated process has a nil `suspendedContext`, primitive 87 refuses to
resume one, and the switch drops one that a racing signal delivers anyway
rather than stopping the image on it.

An exception raised into a process waiting in a Monitor's `waitForChange`
-- and so `waitUntil:` and `waitForChangeWithin:` -- is raised holding the
monitor (Bugs09 KERNB-1): the waiter gives its claim up, takes the monitor
back, and only then lets the exception go on, as Java's `wait` re-acquires
before it throws. A handler inside the section runs the rest of it holding
the lock; a handler outside unwinds through `critical:`, which lets go. An
exception the handler resumes comes back as a wakeup with nothing changed,
which `waitUntil:` tests and waits again. Raised without the monitor, a
handler inside the section ran the rest of it beside the next process to
enter. The giving up is guarded too (Bugs10 SIDE-3): the waiter lets the
monitor go inside the region its handler guards, so an error the VM raises
at any send there -- `OutOfMemory`, `RecursionDepthExceeded` -- is raised
with the monitor taken back. Given up before the guard was entered, such an
error at the closures or the `on:do:` between reached a handler inside the
section with nothing held. And nothing in that region takes Delay's
`AccessProtect` (Bugs10 SIDE-4): `waitForChangeWithin:` schedules its timer
before it lets the monitor go and retires it after it has the monitor back.
A handler runs before anything unwinds, and an error raised inside
`schedule`'s section reached the waiter's handler with `AccessProtect`
still held, whose `timer retire` waited on it for good, every Delay in the
image behind it. The wait is the whole of it, the take-back included (Bugs10
KERNB-3): a waiter a `signalAll` has woken waits for the lock for as long
as the signaller stays inside, and an exception that lands then is
raised once the waiter has the monitor back. Only the wait for the wakeup
was guarded, and a timeout landing in the take-back reached a handler
inside the section beside the signaller. And however many arrive (Bugs10
KERNB-2): the handler's own take-back waits for the lock too, and runs in
`Monitor>>takeBack:`, a frame `Process>>deliver:stoppedAt:` lets finish before it
raises anything signalled meanwhile, as it lets an unwind block finish. A
second exception landing there -- two nested timeouts, a timeout and a
cancel -- was raised inside the first one's handler, which its `on:do:`
does not guard, and went to the caller's handler with nothing held.
The giving up is such a frame too, `Monitor>>giveUp` (Bugs11 KERNB-1):
`Mutex>>release` clears the owner and signals the semaphore in an unwind
block, which holds for a terminate, which unwinds first, but an exception
is handled on top of the frame it lands in. One signalled into the waiter
between the store and the signal was handled with the mutex held by nobody
and its semaphore still to be signalled, and the handler's take-back went
for the mutex and waited for good on the signal its own handling held up;
the monitor was dead, a `SharedQueue`'s or a `Promise`'s with it. Put off
until `giveUp` returns, the exception is raised with the mutex released.
A terminator runs its victim's unwind blocks, and one that re-enters a
Monitor the victim holds is let in as the victim would be (Bugs09
KERNB-4): `Monitor>>critical:` takes an owner whose stack the active
process is unwinding for the active process. Taken for a second process,
the cleanup waited for the victim's own lock, `terminate` never returned,
and the monitor stayed locked. `isHeldByActiveProcess` answers the same
way (Bugs10 KERNB-1), so such a cleanup may `signal` and `signalAll`: it
was let in and then told it was outside, and the cleanup that exists to
wake the waiters -- `m critical: [done := true. m signalAll]` -- raised on
the terminator, and every waiter slept on with its condition true.
`waitForChange` and `waitForChangeWithin:` are refused it, with a sentence
saying why: what it would give up is the victim's lock. A `Mutex` is not
reentrant, and refuses the terminator as it refuses the victim (Bugs10
KERNB-8): `critical:` and `acquire` raise `Mutex is already held by this
process` for an owner whose stack the active process is unwinding, the
predicate `Process>>isBeingUnwoundByActiveProcess` that the Monitor asks
too. Taken for a second process, a cleanup that took its victim's Mutex
waited for good on a lock only the next unwind block out would have
released, where the same cleanup run by the victim got the error.
And a lock records who holds it inside the block its `ensure:` protects,
never before that block is entered (Bugs10 SIDE-2): `Mutex>>critical:`
waits and writes its owner there, and `Monitor>>critical:` writes its owner
and depth there, its unwind block asking whether this entry made the
stores. Between a store and the `ensure:` frame there is room for an error
-- the unwind block's closure is an allocation and the send of `ensure:` an
activation, and the VM raises `OutOfMemory` and `RecursionDepthExceeded` in
place of either -- and the Monitor wrote its owner first: a recursion that
reached the depth ceiling there unwound through the Mutex, which let go,
and left the monitor owned by a process no longer inside, whose next
`critical:` took the re-entry branch and ran beside whoever took the mutex.
That leaves a gap on the way in, between `Mutex>>waitFor:` handing the
process the mutex and the monitor's store of its owner, and a handler of an
error the VM raises there runs on top of that stack, inside the monitor in
all but the books: so `Monitor>>critical:` lets a process that holds the
mutex in as the process inside it, a first entry that makes and undoes its
own stores and leaves the mutex to the entry that took it (Bugs10 SIDE-17).
Taken for a second process, such a handler went for the mutex and was
refused as a re-entry, `Mutex is already held by this process` --
`forkParallel:`'s handler, told inside its task's `fulfill:`, breaking the
promise under the same monitor.
So does anything else an unwind block undoes (Bugs10 SIDE-5): the change is
made inside the protected block and the unwind block asks whether it was.
`Delay class>>holdingAccessProtect:` raised its caller to the timing
priority first, and an `OutOfMemory` at the closures left the process
there for good; `Delay>>wait` queued the Delay first, which stayed queued
with nothing to retire it; and the same was true of switching an `on:do:`
off to run its handler, starting a timeout's watchdog or a profiler's
timer, leasing a pooled database connection, claiming a REST back end's
class names, moving the changes file's lock, and defining Tonel's scratch
class. `wait`'s unwind block retires only a wait it queued, which
`Delay>>scheduleMarking:` marks once `Delay>>claim` has claimed the Delay:
a second process waiting on a Delay already waiting is refused there with
the first one's `delayInProgress`, and reading that alone would retire the
first wait. A change made in steps is made in the order that leaves it
whole between any two of them (Bugs10 SIDE-10): `Delay>>activate`, making
a shorter Delay the head, published it before it queued the head it
displaced, and an `OutOfMemory` at that add left the displaced Delay
neither the head nor queued, its waiter asleep for good. It arms, queues
the old head and publishes, in that order, now. And a change that cannot
be ordered so makes everything that can raise before its first store, and
then nothing that can raise between its stores (Bugs10 SIDE-12):
`OrderedCollection>>moveBasicFrom:to:by:` slid the elements, then sent
`min:` and allocated the Array of nils it cleared the vacated slots with,
and its callers moved `firstIndex` and `lastIndex` after it returned, so
an error there left the slots moved and the indices not -- 1 2 3 4 5 read
as 1 2 3 1 2. `slideTo:` makes the Array first and then moves the slots,
clears them and moves both indices with primitives that cannot refuse and
stores. `removeFirst:` and `removeLast:` fill their answer before they take
anything out, where elements taken off one at a time were lost with an
answer never handed back; `SortedCollection>>addAll:` and `sortBlock:`
sort into an Array before they change the collection, where an error, or
a block refusing the elements, left it unsorted or ordered by the other
block; and `reSort` puts the sorted elements back in one primitive, where
a send a turn could leave half of them back.
`OrderedCollection>>removeAllSuchThat:` decides before it changes anything
(Bugs10 SIDE-18): it removed each element as its block accepted it, into an
answer only its normal end hands back, so an error partway -- the block's
own, or the VM's at the block's activation -- lost every element already
accepted. Its walk only marks and gathers the answer now, and the kept
elements close up after it in `whileTrue:` loops of `basicAt:` and
`basicAt:put:` -- `to:do:` is a send and its block an activation, where the
VM can raise -- and one store into `lastIndex`.
A hashed collection's removal finds every home before it empties a slot
(Bugs10 SIDE-19): `Set>>remove:` and `Dictionary>>removeKey:` cleared the
slot and then re-probed each element of the cluster after it, a hash and
an `=` a slot, and an error at one of those sends -- deeper than the find
before it, so the first to cross a recursion's ceiling -- left the cluster
cut, and every entry behind the cut that its probe reaches only across it
unfindable, a key gone from `at:` and its value with it.
`Set>>closeGapAt:values:` finds each element's home first with
`bucketOf:length:`, the slot its class's probe starts at, and then moves
back the elements a probe would no longer reach, with `basicAt:put:` and
nothing that can refuse. `IdentityDictionary` removes the same way, its
values moving beside its keys, and makes the Association it answers before
it takes the key out. A class that probes from another slot than its
superclass answers its own `bucketOf:length:`.
Under the pharo profiles, Pharo's `Set` and `Dictionary` remove the same
way (Bugs10 SIDE-26): their `fixCollisionsFrom:` re-probed the cluster
after the emptied slot with `scanFor:` and moved with `swap:with:`, sends
at which an error cut it, and `lib/Collections-Compat`'s
`HashedCollection>>closeGapAt:` finds each home with `homeSlotOf:` before
it empties the slot. `WeakSet` and `WeakIdentitySet` do the same with
`flag` for the empty slot, leaving a slot the collector has emptied where it
stands, and the weak-keyed dictionaries' `vacate:in:` finds every home before
it empties the slot too (Bugs10 SIDE-34).
`removeAllSuchThat:` is whole or not at all in every collection of the
library that removes (Bugs10 SIDE-25), and answers what it removed, as
`OrderedCollection`'s does: `Collection`'s took each accepted element out
with `remove:ifAbsent:`, a send at a time, and answered the receiver.
`Set` asks the block about a copy of its slots, places what it keeps in a
fresh Array from each element's home, and then writes its slots from it;
`Bag` makes the table of what it keeps and stores it once; `LinkedList`
relinks both chains with `instVarAt:put:`. `Collection`'s, for a class
known only as a Collection, asks the block and makes the answer before its
first removal.
A change that waiters are told of is made after they are woken, never
before (Bugs10 SIDE-13): `Promise>>fulfill:`, `signalError:` and
`breakIfUnsettled:` set `settled` and then sent `signalAll`, and
`SharedQueue>>nextPut:` added its item and then sent it, so an error the VM
raised in the wake left the promise settled, or the item queued, with its
waiters asleep and nothing coming to wake them -- and a settled promise
refused the settling `forkParallel:`'s handler made next, with `Promise is
already settled`. They wake first and change after, with only stores
between, or an add that changes nothing when it fails; a woken waiter takes
the monitor back once the section ends and finds the change made.
`Monitor>>signalAll` takes each waiter off the list as it wakes it, where
it took them all off at once and woke them a block activation at a time,
so an error in it leaves every waiter not yet woken on the list, where the
next signal finds it; and `forkParallel:`'s handler settles with
`breakIfUnsettled:`, so an error raised once the task's promise is settled
is reported as itself.
Bookkeeping that had no unwind block at all is given one (Bugs10 SIDE-8):
`RestConnectionPool>>acquire` draws a connection inside an `ifCurtailed:`
that puts it back unless it was lent, where an error at the sends between
the draw and the lend lost it from the pool for good; `condenseChanges`
switches `SourceFiles` to the new file as the last act of the region whose
undo puts the method pointers back, where a refused close of the old file
left every method pointing into a file the image was not reading; and
`HttpServer>>serve:` counts a connection inside an `ifCurtailed:` that gives
the place back until the connection's process is running.
A process whose cleanup is bookkeeping somebody else waits on starts life
inside its `ensure:` (Bugs10 SIDE-8 and SIDE-9):
`BlockClosure>>newProcessEnsuring:` builds the `ensure:` frame in the
process that forks, under the context `newProcess` would have run. Forked
as `[[work] ensure: [cleanup]] fork`, the new process makes its block's
activation, two closures and the frame before it is inside it, an
`OutOfMemory` told at any of them is raised with no `ensure:` in sight, and
the process ends with the cleanup never run; a process terminated before
it first runs ends the same way. `HttpServer`'s connections are made so.
`forkParallel:`'s tasks are made by `newProcessIfCurtailed:`, the same with an
`ifCurtailed:` frame, since a task that finishes has settled its promise one
way or the other: a task ended before it was inside its `ensure:` left the
promise unsettled and its asker waiting for good. `Error>>isOnForkedProcess` counts the
wrapper as a fork's, so such a process that raises and is not handled ends
once its unwind blocks have run, as a forked one does.
And a forked process that does not handle an `OutOfMemory` ends at it
whether or not anything was torn down (Bugs10 SIDE-16,
`OutOfMemory>>carriesOnWhenUnhandled`): the VM raises it in place of a send
there was no room for, so the `nil` an unhandled error answers is the answer
of nothing, and a process at the ceiling that went on with it failed again
at once -- `nil primitive` from the terminate a `forkParallel:` task ends
with, told in its walk for unwind blocks, `nil is not a Boolean` -- each one
more error reported and counted, until the VM ended it anyway with its
reserve spent. Any other unhandled error in a fork that tore nothing down
still carries on from the failed send, and a top-level evaluator still
answers, `OutOfMemory` included: the `-serve` run's own process ending is
the pool ending. A process that must outlive such an error is made with its
handler as its first frame, by `BlockClosure>>newProcessInside:withArguments:`,
so that no send it makes is outside the handler: HttpServer's accept process
(Bugs10 SIDE-30) and Delay's timing process (Bugs10 SIDE-31).

The desktop's interrupt key is a stop of this kind too (Bugs10 GUI-8).
1983's `ControlManager>>interruptName:` suspended the desktop's process
wherever it stood, and a looping do-it stands inside a library lock most of
the time: `Smalltalk at:put:` inside the globals lock, `Transcript show:`
inside the Transcript's. The lock stayed held for as long as the notifier
was open, the next compile anywhere waited for it, and no window answered
again. The interrupt is now a `UserInterrupt` handed to the process with
`signalException:`, so a process running in a section finishes the section
first, and its `signal` opens the notifier on the process it runs in and
suspends it there, as `halt` does. It looks for no handler: an
`on: Exception do:` around a runaway loop does not keep the key from
stopping it.

The same rule applied to every process at once is a **freeze**, which is
what a snapshot on a pool takes: every other worker parks what it runs onto
its ready list and idles, the image is written with every process on a list
a reloaded worker can take it from and the snapshotting process published as
the scheduler's `activeProcess`, and the workers are thawed. Not a
safepoint, though it looks like one, because the image writer takes a
safepoint of its own for the collection it runs first, and a safepoint
inside a safepoint is a requester waiting for itself. Signals keep flowing
during a freeze -- a waiter taken off a semaphore lands on its ready list --
because a signal spent as an excess while its waiter sits on the list is a
semaphore that never wakes.

One residual, inherent and recorded rather than solved: a process terminated
in the instant between a semaphore signal being handed to it and its running
again consumes that signal. Squeak's `<criticalSection>` pragma exists for
exactly this; `Mutex>>critical:` here is exposed to it as every mutex built
on a semaphore is.


## The VM's own connections to the image

Two links from the VM to the image live in C rather than in any instance
variable: the semaphore `primInputSemaphore:` (primitive 93) installs for
input, and the Form `beDisplay` (primitive 102) makes the screen. A snapshot
stores objects, so both were dropped by a save and reload, and a reloaded image
came up unable to be told about a key or a mouse button. The events queued and
the semaphore they signalled was nobody's.

Smalltalk-80 reconnects by sending `Smalltalk install` on resume -- that is
what `SystemDictionary>>install` is for, and its comment says so: *"Get
connected back up to the hardware after a snapshot or quit."* But that is the
image putting the VM back together, and it cannot run before the VM can run it.
The snapshot now carries both connections as VM state, and `ST_interp_init`
restores them when nothing is connected yet.

The same input semaphore taught a second lesson about ordering. `InputSensor
class>>install` forks the process that drains the event queue, and that process
takes its priority from `Processor activePriority` -- so it needs not just a
Processor but one with an active process. Run with the other initialisers, it
stopped at that line, and the last line, the one that installs the semaphore,
never ran. Nothing announced it. Input simply never arrived, which is a hard
thing to go looking for. It now runs inside `BOOT_install_scheduler`, after the
startup process exists and before that process is given its real priority --
the startup process is briefly at the highest priority so that resuming the
input process can only queue it, never transfer to it.

## Status

This build implements the contract: `-serve` runs Smalltalk processes on the
worker pool, and the parallel suites `make unit-test` runs hold the system to
it.

## Phase H4 was measured, and deferred

`doc/PLAN-PHARO.md` asks that work-stealing deques be "justified by
measurement, not adopted on reputation". They were measured, and they are not
justified yet.

Profiled on the most lock-heavy workload this system has —
`test_parallel_lib` at eight workers, 62,000 `Mutex` acquisitions and 62,000
items through one `SharedQueue`, sampled after the bootstrap:

| | |
|---|---|
| `SCHED_wake_highest_priority` — the ready-list walk under `ready_lock` | 1.42% |
| `pthread_mutex_lock` + unlock | 0.93% |
| futex | 0.28% |
| `SCHED_check_process_switch` + `SCHED_suspend_active` | 0.81% |

Under 4% between them, on the workload built to contend. Splitting the ready
lists per worker and stealing from a victim's tail would be a real amount of
delicate code to buy a fraction of that.

**Where the time actually goes**, in the same profile:

| | |
|---|---|
| `OM_method_dict_key` | 18–33% |
| `OM_is_object` | 17–22% |
| `lookup_method` | 7–13% |
| reference counting | ~15% |

**Method lookup is 40–60% of the run, and there is no method cache** —
primitive 89, `flushCache`, is a no-op because there is nothing to flush.
That is the next scaling work, and it is worth an order of magnitude more
than per-worker ready queues.

The design is already written down in `doc/PLAN-PHARO.md`'s audit table:
per-worker cache, a global epoch bumped on publish, and method dictionaries
that become immutable once published so a stale entry is impossible rather
than unlikely. Designing it now costs nothing; retrofitting it later costs a
week of confusing bugs.

## The method cache was re-justified, and declined

It was filed as the next scaling work when `OM_method_dict_key` was 18–33% of
every profile. That was because `lookup_method` scanned every slot of every
method dictionary in the chain instead of probing from the selector's hash.
Once it probed, the justification had to be re-taken from scratch — a task
filed on a measurement that has stopped being true is worse than no task.

**What a perfect cache would save**, measured as the *inclusive* cost of
`lookup_method` — the honest ceiling, since a cache that never missed would
remove exactly that subtree:

| workload | `lookup_method` inclusive |
|---|---|
| steady-state kernel (`intervals`, sends and blocks) | **0.10%** |
| bootstrap + both Pharo packages, 6,202 methods compiled and initialised | **8.40%** |

The second is the friendly case: an image build is the most polymorphic,
most send-heavy thing this system does, and it is what every `-eval`, every
test run and every ratchet turn pays. Even there a *perfect* cache — no
misses, no invalidation cost, free lookups — buys 8.4%.

For that we would take on a per-worker cache, a global epoch bumped on
publish, and method dictionaries made immutable-once-published. That is
delicate, concurrency-sensitive machinery whose failure mode is a stale
method silently answering an old body.

**Declined.** For comparison, in the same steady-state profile:

| | |
|---|---|
| `OM_decrease_ref_object` + `OM_increase_ref_object` | **25.6%** |
| `OM_store_pointer` | 9.3% |
| allocation (`instantiate` + `OM_instantiate_pointers`) | ~10% |
| `lookup_method` | 0.1% |

Reference counting is three times the *ceiling* of a method cache and has had
no work since the immortal-object fix. That is where the next measurement
should go — and it should be a measurement, because `doc/SCALING.md` records
that refcounting was once 99.81% of cross-core stalls and was fixed by not
counting at all rather than by counting faster.
