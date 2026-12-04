/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Processes and semaphores.  See sched.h for the contract.
 */

#include "st_sched.h"
#include "finalize.h"
#include "interp.h"
#include "prim.h"
#include "st_port.h"
#include "worker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 *  ----------  Made once, whoever arrives first  ----------
 *
 *  Every lock in this file is made on first use, and first use can be two
 *  workers at once.  A plain int saying "made" is a data race and not a
 *  guard: two workers both read 0 and both run ST_mutex_init on one mutex,
 *  the second possibly while the first already holds it -- undefined for
 *  pthread, a corrupted critical section for Windows -- and an image saved
 *  with several ready processes starts them on several workers in the same
 *  instant (Bugs07 SCHED-8).  The test harnesses start workers without
 *  SCHED_reset, so "SCHED_reset made it first" is not a promise either.
 *
 *  So the state is three-valued and atomic, as the timer's always was: 0
 *  not made, 1 being made by the worker that won the exchange, 2 made.  A
 *  loser waits for 2 rather than going on to lock a mutex that does not
 *  exist yet.  The fast path is one acquire load, which on x86 is the
 *  plain load it replaces.  once_begin answers 1 to the one caller that
 *  must make the thing and then call once_end; everybody else gets 0 once
 *  it is made.
 */
static int
once_begin(st_atomic_int *state)
{
    int     expected = 0;

    if (ST_load_acquire(state) == 2)
        return 0;
    if (ST_cas_strong(state, &expected, 1))
        return 1;
    while (ST_load_acquire(state) != 2)
        ST_sleep_ns(1000);
    return 0;
}

static void
once_end(st_atomic_int *state)
{
    ST_store_release(state, 2);
}

/*
 *  Asynchronous signals are queued rather than applied where they arise.
 *  An event can land while the interpreter is midway through a bytecode, and
 *  switching processes at that moment would leave the stack inconsistent, so
 *  the queue is drained at the next process-switch check.
 *
 *  Many producers, one consumer at a time, and a mutex rather than a lock-
 *  free ring.  The producers are interrupt-ish -- a keystroke, a timer --
 *  so the queue is touched a few thousand times a second at most, and the
 *  contention that would justify anything cleverer does not exist.  What
 *  DOES matter is that thread 0, which pumps the window system, never
 *  blocks for long: the critical section is a memcpy of at most 64 words
 *  and holds no other lock.
 */
/*
 *  1024 and not 64 since the network arrived.  A keystroke or a timer is
 *  one signal; a server with a thousand connections waiting is a thousand
 *  Semaphores the I/O thread may signal in one pass of poll(), and a full
 *  queue DROPS the signal -- which for a socket is a request that never
 *  wakes.  The I/O thread is told when that happens and tries again on its
 *  next pass, so the size is about how often it has to, not correctness;
 *  the drain's stack copy is eight kilobytes, which a worker affords.
 */
#define ASYNC_QUEUE_MAX     1024

static st_oop   async_queue[ASYNC_QUEUE_MAX];
/*
 *  Atomic because drain_async_signals reads it WITHOUT the lock, to skip an
 *  empty queue without paying for one -- and that read is on the hot path
 *  of every send.  The unlocked read was always there and was always a
 *  race; it went unreported because until the delay timer there was no
 *  producer running concurrently with a worker that could be interpreting.
 *  A relaxed load keeps the shortcut and gives it a defined meaning: a
 *  stale zero costs one more pass round the caller's loop and nothing else.
 */
static st_atomic_int    async_count;
/*
 *  Signals a drain has taken out of the queue and not yet delivered: on
 *  the draining worker's stack, in its `pending', and nowhere else
 *  (Bugs11 SCHED-2).  Raised under the async lock BEFORE async_count is
 *  zeroed and lowered after each SCHED_synchronous_signal, once the
 *  waiter it woke is on a ready list or in the drainer's hands, so that a
 *  worker asking whether a wake is on its way -- the idle loop's verdict,
 *  nothing_in_flight -- sees it in the queue, here, or where it landed,
 *  at every instant.  Without it a worker that drained the timer's signal
 *  while idle and was then taken off the core before signalling held the
 *  only trace of the wake in a local array, counted idle all the while,
 *  and the other idle workers saw every worker idle, no timer armed (it
 *  had fired), no socket armed and an empty queue for a hundred looks:
 *  `every process is blocked', and the image stopped with a process being
 *  woken.
 */
static st_atomic_int    async_in_hand;
/*
 *  A test's stand-in for the host taking an idle worker off the core at
 *  the worst moment: with ST_IDLE_STALL_MS set, a worker that is counted
 *  idle and has just drained a signal, been handed a nomination or taken a
 *  process off a ready list sleeps that long before going on (Bugs11
 *  SCHED-2).  Read once by SCHED_reset, before any worker starts; zero,
 *  and one plain load on a path that has just found work, when unset.
 *  Nothing else in the system reads it, and nothing should set it but a
 *  test of the idle loop's verdict.
 */
static int64_t  idle_stall_ns;

static void
idle_stall(void)
{
    if (idle_stall_ns > 0)
        ST_sleep_ns(idle_stall_ns);
}

/*
 *  Set when the finalization process's wake found the queue full: the next
 *  drain, which is what makes room, calls OM_mourn_wake again (Bugs08
 *  SCHED-12; see SCHED_mourn_wake_later).  Read on the same path as
 *  async_count and almost never written, so the read is one more relaxed
 *  load of a line every worker already holds.
 */
static st_atomic_int    mourn_wake_owed;
static st_mutex async_lock;
static st_atomic_int    async_lock_ready;   /*  see once_begin  */

/*
 *  Lazily, like the stripes, and for a reason found the hard way: making
 *  it SCHED_reset's job meant a signal arriving before the first reset was
 *  silently dropped, and the input events the Sensor tests post arrive
 *  exactly there.  An initialiser a caller can forget to run is an
 *  initialiser that will be forgotten.
 */
static void
async_lock_init(void)
{
    if (once_begin(&async_lock_ready)) {
        ST_mutex_init(&async_lock);
        once_end(&async_lock_ready);
    }
}

/*
 *  The same, for a caller about to start a thread that will post signals
 *  -- the network I/O thread -- so that the mutex exists before the thread
 *  does, on the thread that creates it.  The delay timer learnt this the
 *  hard way (see SCHED_signal_at_ms); a second thread must not learn it
 *  again.
 */
void
SCHED_async_init(void)
{
    async_lock_init();
}

/*
 *  ----------  Stopping, from outside  ----------
 *
 *  A server ends on a signal from the operating system, which arrives on
 *  no particular thread and inside no particular bytecode.  The handler
 *  may do almost nothing, so it does exactly one thing: sets this.  Every
 *  worker sees it at its next process-switch check or its next idle slice
 *  and lets its interpreter loop fall out, which is how the pool winds
 *  down without anybody being interrupted mid-object.
 */
/*
 *  Not rung on the idle workers' bell (Bugs08 SCHED-9), because the bell
 *  is a mutex and this is called from the signal handler: an idle worker
 *  waiting on it sees the stop when its wait times out, within
 *  IDLE_WAIT_LONGEST_NS.
 */
static st_atomic_int    stop_requested;

static void ring_the_bell(int everyone);        /*  the idle workers' bell  */

void
SCHED_request_stop(void)
{
    ST_store_seq(&stop_requested, 1);
}

int
SCHED_stop_requested(void)
{
    return ST_load_relaxed(&stop_requested) != 0;
}

/*
 *  ----------  Waits the scheduler cannot see  ----------
 *
 *  The idle loop below decides that nothing can ever run again when every
 *  worker is idle and no delay is armed.  A socket somebody is parked on
 *  is a wait of the same kind as a delay: something outside the scheduler
 *  will end it.  The network layer registers a hook that says whether any
 *  such wait is outstanding, and the loop asks it beside the timer.  A
 *  hook rather than a call, so that this file knows nothing about sockets.
 */
static int  (*external_wait_hook)(void);

void
SCHED_set_external_wait_hook(int (*hook)(void))
{
    external_wait_hook = hook;
}

/*
 *  The desktop's window is a third wait of the same kind (Bugs10 GUI-9).
 *
 *  The desktop's process polls, so for as long as it ran nothing else
 *  mattered: something was always running.  But a do-it runs in that
 *  process, and a do-it that waits -- `SharedQueue new next', a
 *  `Semaphore new wait', a Mutex somebody left held -- makes it wait.  On
 *  a quiet desktop no Delay is armed and no socket is open, so every
 *  process was then waiting: the Finalizer, Delay's timer, the desktop on
 *  the do-it's semaphore, and InputState on the window's.  The verdict
 *  below said so, `-run' exited with status 1, and the window and
 *  everything unsaved in it vanished the instant `do it' was chosen.  The
 *  last of those four is not stuck.  The window signals it at the next key
 *  or click, and the interrupt key that wakes it is 1983's way out of
 *  exactly this: `interruptName:' takes the desktop's process off the
 *  semaphore it waits on and opens a notifier on it.
 *
 *  A slot of its own rather than the external-wait hook, which the network
 *  layer installs the first time a socket is used and would overwrite.
 *  Installed only by `-run', which pumps the window while idle; `-serve'
 *  and the test harnesses have no window and keep the verdict as it was.
 */
static int  (*window_wait_hook)(void);

void
SCHED_set_window_wait_hook(int (*hook)(void))
{
    window_wait_hook = hook;
}

/*  A delay armed, or a socket somebody is parked on: owed from outside.  */
static int
outside_waits_pending(void)
{
    if (SCHED_timer_pending())
        return 1;
    return external_wait_hook && external_wait_hook();
}

int
SCHED_outside_wait_pending(void)
{
    return outside_waits_pending();
}

static int
waits_pending(void)
{
    if (outside_waits_pending())
        return 1;
    return window_wait_hook && window_wait_hook();
}

/*  ----------  The delay timer  ----------
 *
 *  Primitive 136, `Processor signal: aSemaphore atTime: ms'.  One pending
 *  request, re-armed on every call and cancelled by a nil semaphore, which
 *  is the whole of the Blue Book contract: the image keeps the queue of
 *  waiting Delays in Smalltalk and asks the VM only for the next one.
 *
 *  It is a thread of its own, and that is forced rather than chosen.  A
 *  delay expires while nothing is running -- that is what a delay IS -- so
 *  whoever notices cannot be a worker interpreting bytecodes.  Nor can it
 *  be the idle loop below: with every process waiting on a Delay, every
 *  worker is in that loop, and a loop that only polls what is ready would
 *  spin until the heat death of the machine.  Something outside the
 *  scheduler has to hold the clock.
 *
 *  Without it the four Chronology test classes that wait on a Delay --
 *  BlockClosureValueWithinTest and its Duration twin, StopwatchTest,
 *  DateAndTimeLeapTest -- parked on a semaphore nothing would ever signal
 *  and took the whole run down with them, so 559 passing tests in the same
 *  image reported nothing at all.
 */

static st_mutex     timer_lock;
static st_cond      timer_cond;
static st_atomic_int timer_ready;           /*  0 not yet, 1 in progress, 2 ready  */
static st_oop       timer_semaphore = ST_NIL;
static int64_t      timer_deadline_ns;
static int          timer_armed;
/*
 *  True from the instant the timer stops being armed until its signal is
 *  actually in the async queue.
 *
 *  Those are not the same moment, and the gap between them is microseconds
 *  wide and perfectly reliable: the waiter's loop asks "is a timer still
 *  pending?", the answer turns false as the timer fires, and the waiter
 *  gives up a moment before the signal it was waiting for arrives.  Every
 *  Delay in the system deadlocked on that window.  A timer that has fired
 *  but not yet delivered is still pending, because to everyone waiting it
 *  has not happened yet.
 */
static int          timer_delivering;
/*
 *  And the semaphore that delivery is carrying, as a ROOT for as long as
 *  it is between timer_semaphore and the async queue.
 *
 *  Bugs4 MEM-6.  A collection does not merely mark: it zeroes every
 *  reference count and rebuilds it, one for each heap reference and one for
 *  each root the walk visits.  So a count held in C is worth nothing unless
 *  a root stands behind it -- which is why provide_roots visits
 *  SCHED_timer_semaphore in the first place.  timer_main used to clear
 *  timer_semaphore and only THEN queue the signal, and for those few
 *  microseconds the semaphore it was carrying was a root nowhere: not the
 *  timer's, not yet the async queue's.  A collection landing in that window
 *  recounted Delay's TimingSemaphore as one -- the class variable that
 *  names it -- and the timer thread then gave up the count it thought it
 *  still held, taking it to zero.  With no worker pool up the object memory
 *  frees at zero rather than at the next safepoint, so the slot was handed
 *  straight out again: TimingSemaphore came back as a MethodContext, its
 *  `first link' was that context's sender, and the next Delay armed the
 *  timer on it and then scheduled a context as a process.  The switch's
 *  guard dropped that, which is the right thing to do with it, and the
 *  image then sat with a socket armed, no timer, and every worker idle --
 *  no deadlock verdict, because a pending socket wait is not a deadlock.
 *  Roughly one profile run in fifteen; pharo-weak and pharo-collections
 *  showed it because they collect most.
 *
 *  Read by SCHED_visit_async_roots, which provide_roots already calls, so
 *  the root set does not grow another entry point.
 */
static st_atomic_ptr timer_delivering_semaphore = ST_NIL;
static int          timer_stopping;
static st_thread    timer_thread;
static int          timer_started;

/*
 *  The millisecond clock primitive 135 answers wraps at 2^30, so a target
 *  time does too, and "is this in the past" cannot be a plain comparison.
 *  The difference is taken in the modulus and read as signed: more than
 *  half a wrap away in front means it is really behind, which is what the
 *  Blue Book's own delay arithmetic assumes.
 */
#define MS_CLOCK_MODULUS    (1u << 30)

static int64_t
milliseconds_until(uint32_t target_ms)
{
    uint32_t    now   = ST_time_ms_clock();
    uint32_t    delta = (target_ms - now) & (MS_CLOCK_MODULUS - 1);

    if (delta >= MS_CLOCK_MODULUS / 2)
        return 0;                       /*  already past  */
    return (int64_t) delta;
}

static void drain_async_signals(void);
static int  async_enqueue(st_oop semaphore, int take_count);

/*
 *  How long the delay timer waits before offering a signal again when the
 *  async queue is full (Bugs07 X-1; see timer_main).
 */
#define TIMER_RETRY_NS      INT64_C(1000000)

static void
timer_init(void)
{
    /*
     *  Once, whoever arrives first, and the rest wait for it: the first
     *  arming worker used to write the flag plainly while idle workers read
     *  it in SCHED_timer_pending, and two workers arming at once would both
     *  have initialised the lock.
     */
    if (once_begin(&timer_ready)) {
        ST_mutex_init(&timer_lock);
        ST_cond_init(&timer_cond);
        once_end(&timer_ready);
    }
}

/*
 *  True while a delay is outstanding.
 *
 *  The idle loop asks, because "every worker is idle" and "nothing can ever
 *  run again" are the same sentence only when no clock is counting.  A
 *  delay of a second in an otherwise quiet image is every worker idle for
 *  a second, and calling that a deadlock would have made Delay unusable in
 *  exactly the case it exists for.
 */
int
SCHED_timer_pending(void)
{
    int result;

    if (ST_load_acquire(&timer_ready) != 2)
        return 0;
    ST_mutex_lock(&timer_lock);
    result = timer_armed || timer_delivering;
    ST_mutex_unlock(&timer_lock);
    return result;
}

/*
 *  How far off the pending delay is.
 *
 *  SCHED_timer_pending answers a yes or a no, and the verdict below printed
 *  the yes; a reader then had no way to tell a wait of one millisecond from
 *  one of three minutes, and the difference is the difference between "it
 *  is about to happen" and "this run has stopped and is holding the
 *  deadlock detector off until Tuesday".  One hunt was spent on exactly
 *  that ambiguity, so the number is printed now.
 *
 *  Answers -1 when nothing is armed, and 0 for a deadline already past --
 *  the timer thread has it and has not delivered it yet.
 */
int64_t
SCHED_timer_remaining_ms(void)
{
    int64_t remaining;

    if (ST_load_acquire(&timer_ready) != 2)
        return -1;
    ST_mutex_lock(&timer_lock);
    if (!timer_armed) {
        ST_mutex_unlock(&timer_lock);
        return -1;
    }
    remaining = (timer_deadline_ns - ST_time_monotonic_ns()) / 1000000;
    ST_mutex_unlock(&timer_lock);
    return remaining > 0 ? remaining : 0;
}

/*
 *  The semaphore a pending delay will signal, as a root.
 *
 *  Held in C and reachable from nowhere in the image once the Delay has
 *  handed it over, so provide_roots visits it.  Deliberately NOT a slot in
 *  st_om_vm_state: that array is written into every snapshot, so adding to
 *  it changes the image format, and a delay armed before a snapshot should
 *  not fire in the image that resumes it hours later anyway.
 */
st_oop
SCHED_timer_semaphore(void)
{
    st_oop  semaphore;

    /*
     *  Under the timer's lock, because the timer thread writes this field
     *  under that lock and the root walk reads it from a worker at a
     *  safepoint -- which parks every worker and not the timer thread.
     *  ThreadSanitizer saw the two meet under a gate that collects while
     *  delays are pending; a torn read cannot happen on this platform,
     *  but a stale one could visit a semaphore the timer had already let
     *  go of, or miss the one it had just taken.
     */
    if (ST_load_acquire(&timer_ready) != 2)
        return ST_NIL;
    ST_mutex_lock(&timer_lock);
    semaphore = timer_semaphore;
    ST_mutex_unlock(&timer_lock);
    return semaphore;
}

static void
timer_main(void *arg)
{
    (void) arg;
    /*
     *  This thread changes no count: the one it delivers with is handed to
     *  the async queue whole (Bugs07 X-1, below).  Marked anyway, so that
     *  a release added here later is left for the collector rather than
     *  freeing in the middle of a collection this thread is not stopped
     *  by (Bugs07 OM-1; see OM_decrease_ref_object).
     */
    OM_thread_never_frees();
    ST_mutex_lock(&timer_lock);
    for (;;) {
        if (timer_stopping)
            break;
        if (!timer_armed) {
            ST_cond_wait(&timer_cond, &timer_lock);
            continue;
        }
        {
            int64_t remaining = timer_deadline_ns - ST_time_monotonic_ns();

            if (remaining > 0) {
                /*
                 *  Timed, not indefinite: re-arming while this waits must
                 *  be able to shorten the deadline, and a spurious wake
                 *  costs one trip round the loop.
                 *
                 *  And timed on the monotonic clock, as `remaining' was
                 *  measured: the port layer's condition variables never
                 *  read the wall clock (Bugs07 FILES-9).  When they did, a
                 *  wall clock stepped back during this wait put off the
                 *  next Delay, and every Delay queued behind it, by the
                 *  size of the step.
                 */
                ST_cond_timedwait(&timer_cond, &timer_lock, remaining);
                continue;
            }
        }
        {
            st_oop  semaphore = timer_semaphore;

            timer_armed      = 0;
            timer_delivering = 1;
            /*
             *  Named in the delivering slot BEFORE it stops being
             *  timer_semaphore, so that the root walk finds it in one or
             *  the other at every instant.  Both stores are under
             *  timer_lock; the walk reads the slot without it, which is
             *  why the slot is atomic and why the order is this way round.
             */
            ST_store_release(&timer_delivering_semaphore,
                             (uintptr_t) semaphore);
            timer_semaphore  = ST_NIL;
            /*
             *  Signalled with the lock dropped.  SCHED_asynchronous_signal
             *  takes the async lock, and holding two of this system's locks
             *  at once is how a lock order gets invented by accident.
             */
            ST_mutex_unlock(&timer_lock);
            /*
             *  The count this thread holds -- taken by SCHED_signal_at_ms,
             *  on the worker that armed it -- is HANDED to the queue, not
             *  matched by a new one there and then released here.
             *
             *  Bugs07 X-1.  The queue used to take a count of its own and
             *  this thread then gave its count back: one increment and one
             *  decrement of the Semaphore on a thread that is not the
             *  heap's mutator.  The threaded memory's counts are atomic,
             *  so that only had to be ordered against a collection (count
             *  first, root after -- Bugs5 OM-13; Bugs07 OM-1 for a release
             *  reaching zero).  The Blue Book memory's are not: its count
             *  is the high byte of an object-table word that the
             *  interpreter thread reads, modifies and writes back with no
             *  atomics, so an update from here landing between the
             *  interpreter's read and its write of the same Semaphore was
             *  lost -- a count one high, or one low and a live Semaphore
             *  freed.  Handed over, this thread touches no count and no
             *  object at all, in either memory.
             *
             *  The root still goes after the queue has the Semaphore, for
             *  the old reason: a collection between the two finds it in
             *  both places and counts it one high, which the next one
             *  repairs; the other order could find it in neither.
             *
             *  And a full queue is waited out instead of dropping the
             *  signal, since the count has nowhere else to go and a Delay
             *  whose signal is dropped never wakes (nor does anything
             *  queued behind it).  timer_delivering stays set, so to every
             *  waiter the timer has not fired yet -- which is the truth --
             *  and the workers' idle loops drain the queue meanwhile.  A
             *  stop gives up and leaves the Semaphore in the delivering
             *  slot, a root still, for SCHED_timer_stop to release.
             */
            {
                int     queued = async_enqueue(semaphore, 0);

                ST_mutex_lock(&timer_lock);
                while (!queued && !timer_stopping) {
                    (void) ST_cond_timedwait(&timer_cond, &timer_lock,
                                             TIMER_RETRY_NS);
                    ST_mutex_unlock(&timer_lock);
                    queued = async_enqueue(semaphore, 0);
                    ST_mutex_lock(&timer_lock);
                }
                if (queued)
                    ST_store_release(&timer_delivering_semaphore,
                                     (uintptr_t) ST_NIL);
            }
            /*
             *  Cleared here and not before.  A re-arm during the delivery
             *  above sets timer_armed again, so this must not touch it.
             */
            timer_delivering = 0;
        }
    }
    ST_mutex_unlock(&timer_lock);
}

/*
 *  Arm, re-arm or cancel.  A nil semaphore cancels, which is how the image
 *  says `Processor signal: nil atTime: 0'.
 */
void
SCHED_signal_at_ms(st_oop semaphore, uint32_t target_ms)
{
    timer_init();
    /*
     *  The async queue's lock is made HERE, on the thread arming the timer,
     *  and not left to the timer thread that will use it.
     *
     *  async_lock_init is lazy on purpose (see its own note), and lazy is
     *  fine while every caller is a worker.  The timer is not a worker: it
     *  is created below, and if it were the first to post a signal it would
     *  run pthread_mutex_init on a mutex a worker was already locking.  TSAN
     *  reported exactly that.  Arming always precedes the thread that
     *  delivers, so doing it here makes the initialisation strictly
     *  happen-before every use.
     */
    async_lock_init();
    ST_mutex_lock(&timer_lock);
    if (OM_is_present(timer_semaphore))
        OM_decrease_ref(timer_semaphore);
    timer_semaphore = ST_NIL;
    timer_armed     = 0;
    if (OM_is_present(semaphore)) {
        OM_increase_ref(semaphore);
        timer_semaphore   = semaphore;
        timer_deadline_ns = ST_time_monotonic_ns()
                          + milliseconds_until(target_ms) * 1000000;
        timer_armed       = 1;
    }
    ST_cond_broadcast(&timer_cond);
    ST_mutex_unlock(&timer_lock);

    if (!timer_started) {
        timer_started = 1;
        if (ST_thread_create(&timer_thread, timer_main, NULL) != 0) {
            fprintf(stderr, "st2026: cannot start the delay timer\n");
            timer_started = 0;
        }
    }
}

void
SCHED_timer_stop(void)
{
    if (!timer_started)
        return;
    ST_mutex_lock(&timer_lock);
    timer_stopping = 1;
    ST_cond_broadcast(&timer_cond);
    ST_mutex_unlock(&timer_lock);
    ST_thread_join(timer_thread);
    timer_started  = 0;
    timer_stopping = 0;
    if (OM_is_present(timer_semaphore))
        OM_decrease_ref(timer_semaphore);
    timer_semaphore = ST_NIL;
    timer_armed     = 0;
    /*
     *  A delivery the stop interrupted while the queue was full (Bugs07
     *  X-1): the timer's count is still on it.  Released here, on the
     *  thread that stopped the timer, count first and root after for the
     *  reason timer_main gives.
     */
    {
        st_oop  undelivered =
            (st_oop) ST_load_acquire(&timer_delivering_semaphore);

        if (undelivered != ST_NIL) {
            OM_decrease_ref(undelivered);
            ST_store_release(&timer_delivering_semaphore,
                             (uintptr_t) ST_NIL);
        }
    }
    timer_delivering = 0;
}

static st_oop   input_semaphore = ST_NIL;

/*
 *  What to do while nothing can run.
 *
 *  Both waits below sleep in tenth-of-a-millisecond slices rather than on a
 *  condvar, so there is a natural place to let the host breathe, and the
 *  host needs it: an interpreter idling on a Delay does not come back out
 *  of ST_interp_run, so a window driven from that call's return sees
 *  nothing for the whole of the wait.  With DisplayScreen>>flash: waiting
 *  60 ms between its two reverses, that is the difference between a screen
 *  that shows both halves and one that shows whichever half it happened to
 *  catch.
 *
 *  Left null for every headless run, which is every test.
 */
static void     (*idle_hook)(void);

void
SCHED_set_idle_hook(void (*hook)(void))
{
    idle_hook = hook;
}

/*
 *  new_process, new_process_waiting and the active process used to be file
 *  statics, and are now fields of the per-thread interpreter state -- see
 *  st_interp in interp.h for why there rather than in st_worker.  These
 *  spellings keep the code below reading as it did.
 */
#define new_process             (st_vm.new_process)
#define new_process_waiting     (st_vm.new_process_waiting)

/*
 *  ----------  What each worker has in its hands  ----------
 *
 *  Bugs3 B16 and B17: `terminate', `suspend' and `signalException:' of a
 *  process running on ANOTHER worker did nothing, and `Processor
 *  activeProcess resume' handed the running process to a second worker.
 *  Both come from the same gap: the state above -- active_process,
 *  new_process, disowned -- is this worker's own, read and written
 *  plainly, and no other worker can ask "is that process running
 *  somewhere?" without a data race.  Chapter 29 never needed the
 *  question; with one thread a process that is not the active process is
 *  on a list or suspended, and there is nothing else it can be.
 *
 *  So every worker publishes, in a row of this table, the processes it
 *  has in its hands and nowhere else:
 *
 *      held      the process it is executing, or has parked and not yet
 *                LANDED -- put on a list, or deliberately set free
 *      nominee   the process it will switch to at its next check
 *      taken     a process it has taken off a list and not yet landed
 *
 *  Three words that only the owning worker writes, with release, and that
 *  any worker reads, with acquire.  The discipline that makes them exact:
 *  a process is written into the slot it is moving TO before it is
 *  cleared from the one it is moving FROM (taken before nominee before
 *  held), and it is cleared only once it has landed -- `land' below runs
 *  after SCHED_add_last_link, not before.  A reader that sees no slot
 *  naming a process on any worker, and no list holding it, has therefore
 *  seen it free, provided nothing can make it un-free behind the reader's
 *  back.  The detach table further down is what provides that.
 *
 *  A STATIC table, and not three fields of st_interp read through the
 *  registry, because the registry is read safely only at a safepoint: a
 *  worker that leaves the pool takes its thread-locals with it, and a
 *  scanner that had just loaded the pointer would read freed memory.
 *  A row here outlives every thread; the worst a scanner can read is a
 *  stale nil.
 */
/*
 *  And two words for preemption between workers (Bugs08 SCHED-10):
 *
 *      priority  the priority of the process it is executing, 0 when it
 *                is executing none -- a plain integer, so that a worker
 *                choosing whom to tell reads a number and never another
 *                worker's Process
 *      look      set by another worker that has made ready a process
 *                outranking that priority, and taken back by this one at
 *                its next bytecode boundary (SCHED_check_process_switch)
 *
 *  priority is written by the owning worker; look by anyone, taken by an
 *  exchange so that look_count counts each raised flag once.
 *
 *  And one for a worker that cannot look (Bugs10 SCHED-7):
 *
 *      native    set while the worker is inside a native call
 *                (SCHED_enter_native), where it reaches no bytecode
 *                boundary -- and so takes no look -- until the call
 *                returns
 *
 *  written by the owning worker; read by a wake choosing whom to ask.
 *
 *  And word from a stopper (Bugs10 SCHED-11):
 *
 *      stop_wanted  a process in this worker's hands that a stopper has
 *                   stopped waiting for in primitive 231 -- a native call
 *                   away from its next bytecode, or past DETACH_WAIT_NS --
 *                   and will ask for again; at that bytecode the worker
 *                   waits a moment for the stopper (wait_for_a_stopper)
 *
 *  written by the stopper, with `look' raised after it; taken back by the
 *  owning worker by an exchange.
 */
typedef struct {
    st_atomic_ptr   held;
    st_atomic_ptr   nominee;
    st_atomic_ptr   taken;
    st_atomic_int   priority;
    st_atomic_int   look;
    st_atomic_int   native;
    st_atomic_ptr   stop_wanted;
} st_hands;

static st_hands     hands[ST_MAX_INTERPRETERS];
/*  One past the highest row ever registered: how far a scan need go.  */
static st_atomic_uint   hands_in_use;
/*  How many rows have `look' raised; attention_wanted's third word.  */
static st_atomic_int    look_count;

/*  This worker's row, or NULL for a thread that never registered.  */
static st_hands *
my_hands(void)
{
    return st_vm.hands_slot ? &hands[st_vm.hands_slot - 1] : NULL;
}

static void
clear_hands(st_hands *h)
{
    ST_store_release(&h->held,    (uintptr_t) ST_OOP_INVALID);
    ST_store_release(&h->nominee, (uintptr_t) ST_OOP_INVALID);
    ST_store_release(&h->taken,   (uintptr_t) ST_OOP_INVALID);
    ST_store_relaxed(&h->priority, 0);
    ST_store_seq(&h->native, 0);
    ST_store_release(&h->stop_wanted, (uintptr_t) ST_OOP_INVALID);
    if (ST_exchange_acq_rel(&h->look, 0) != 0)
        ST_fetch_sub_acq_rel(&look_count, 1);
}

void
SCHED_hands_register(unsigned slot)
{
    unsigned    in_use;

    if (slot >= ST_MAX_INTERPRETERS)
        return;
    clear_hands(&hands[slot]);
    st_vm.hands_slot = slot + 1;
    in_use = ST_load_relaxed(&hands_in_use);
    while (in_use < slot + 1
        && !ST_cas_weak(&hands_in_use, &in_use, slot + 1))
        ;
}

void
SCHED_hands_unregister(void)
{
    st_hands   *h = my_hands();

    if (h)
        clear_hands(h);
    st_vm.hands_slot = 0;
}

static void
publish(st_atomic_ptr *slot, st_oop process)
{
    ST_store_release(slot, (uintptr_t) process);
}

/*  The priority of the process now in `held', for SCHED-10's scan.  */
static void
publish_priority(st_hands *h, st_oop process)
{
    st_oop  priority = OM_is_present(process)
                     ? OM_fetch_pointer(ST_PROCESS_PRIORITY, process)
                     : ST_NIL;

    ST_store_relaxed(&h->priority,
                     OM_is_int(priority) ? (int) OM_int_value(priority) : 0);
}

/*
 *  Lower this worker's `look', if another worker raised it, and answer
 *  whether it was raised.  Taken back by the worker that is about to
 *  look at the ready lists, whichever way it comes to look: at its next
 *  bytecode boundary (take_a_look), or because its process waits,
 *  yields or ends (SCHED_suspend_active), which takes the highest ready
 *  process anyway -- and a flag left raised by a worker that then went
 *  idle would keep every other worker on attention_wanted's slow path
 *  until that one ran something again.
 */
static int
take_back_look(void)
{
    st_hands   *h = my_hands();

    if (!h || ST_load_relaxed(&h->look) == 0)
        return 0;
    if (ST_exchange_acq_rel(&h->look, 0) == 0)
        return 0;
    ST_fetch_sub_acq_rel(&look_count, 1);
    return 1;
}

/*
 *  The process has arrived where it will wait -- on a list, or free on
 *  purpose -- and this worker no longer answers for it.
 */
static void
land(st_oop process)
{
    st_hands   *h = my_hands();

    if (!h)
        return;
    if ((st_oop) ST_load_relaxed(&h->taken) == process)
        publish(&h->taken, ST_OOP_INVALID);
    if ((st_oop) ST_load_relaxed(&h->nominee) == process)
        publish(&h->nominee, ST_OOP_INVALID);
    if ((st_oop) ST_load_relaxed(&h->held) == process) {
        publish(&h->held, ST_OOP_INVALID);
        ST_store_relaxed(&h->priority, 0);
    }
}

/*  Does any worker -- this one included -- have the process in hand?  */
static int
in_anyones_hands(st_oop process)
{
    unsigned    i;

    if (!OM_is_present(process))
        return 0;
    for (i = 0; i < ST_MAX_INTERPRETERS; ++i) {
        st_hands   *h = &hands[i];

        /*
         *  In the order the slots are cleared -- taken, nominee, held --
         *  so that a process moving between two of them on one worker is
         *  seen in at least one: it is written into the next before it
         *  is cleared from the last.
         */
        if ((st_oop) ST_load_acquire(&h->taken)   == process
         || (st_oop) ST_load_acquire(&h->nominee) == process
         || (st_oop) ST_load_acquire(&h->held)    == process)
            return 1;
    }
    return 0;
}

/*
 *  ----------  Processes that must not run  ----------
 *
 *  The other half of B16.  Knowing where a process is does not let
 *  another worker stop it: its registers are in that worker's
 *  interpreter, and only that worker can park them.  So a worker wanting
 *  a process stopped NAMES it here, and every worker honours the table
 *  at the three places a process can start or continue running:
 *
 *      SCHED_check_process_switch   a worker executing a named process
 *                                   parks it onto its ready list at its
 *                                   next bytecode boundary and goes to
 *                                   find something else; a named nominee
 *                                   is released to its ready list rather
 *                                   than switched to
 *      take_first_runnable          a named process is left on whatever
 *                                   list it waits on; the signal or the
 *                                   idle worker takes the next one
 *      SCHED_primitive_resume       a named process is refused
 *
 *  Between them a named process can only move TOWARDS being free: from a
 *  worker's hands to a list, never from a list or from freedom into
 *  anyone's hands.  That is what lets SCHED_detach, which names a process
 *  and then looks, conclude anything from what it sees.
 *
 *  Lock-free, and small: an entry is an oop stored with a compare-and-
 *  swap into an empty slot, cleared with a store, and the count beside
 *  the table is what every hot-path reader checks first -- one relaxed
 *  load, zero for the whole life of an image that never detaches
 *  anything.  A stale zero on that load is harmless: the requester's
 *  own list operations take the same locks the takers do, and a taker
 *  that took the process before the name landed shows it in `taken'.
 *
 *  Sixty-four entries, one per worker at most, since a worker names one
 *  process at a time and waits for it.  A full table makes the requester
 *  wait for a slot rather than proceed without one, because proceeding
 *  without one is the old behaviour -- a terminate that terminates
 *  nothing.
 */
#define DETACH_MAX          ST_MAX_INTERPRETERS

static st_atomic_ptr    detach_table[DETACH_MAX];
static st_atomic_int    detach_count;

/*
 *  And the same rule applied to EVERY process at once, for a snapshot
 *  (B9): while frozen, no worker switches to anything, and every worker
 *  parks what it runs onto its ready list and idles, so that the image
 *  written meanwhile holds every process on a list that a reloaded
 *  worker can take it from.  Signals are still delivered during a
 *  freeze -- a waiter taken off a semaphore lands on its ready list --
 *  because a signal spent as an excess while its waiter sits on the list
 *  would leave a semaphore that never wakes.
 */
static st_atomic_int    frozen;

static int
is_named(st_oop process)
{
    unsigned    i;

    if (ST_load_relaxed(&detach_count) == 0)
        return 0;
    for (i = 0; i < DETACH_MAX; ++i)
        if ((st_oop) ST_load_acquire(&detach_table[i]) == process)
            return 1;
    return 0;
}

static int
must_not_run(st_oop process)
{
    if (!OM_is_present(process))
        return 0;
    return ST_load_relaxed(&frozen) || is_named(process);
}

/*
 *  Whether either rule is in force, or some worker has been asked to
 *  look at the ready lists (SCHED-10); the loads the hot path pays.
 */
static int
attention_wanted(void)
{
    return ST_load_relaxed(&frozen) || ST_load_relaxed(&detach_count)
        || ST_load_relaxed(&look_count);
}

static int
name_process(st_oop process)
{
    unsigned    i;

    for (i = 0; i < DETACH_MAX; ++i) {
        uintptr_t   empty = (uintptr_t) ST_OOP_INVALID;

        if (ST_cas_strong(&detach_table[i], &empty, (uintptr_t) process)) {
            ST_fetch_add_acq_rel(&detach_count, 1);
            return 1;
        }
    }
    return 0;
}

static void
unname_process(st_oop process)
{
    unsigned    i;

    for (i = 0; i < DETACH_MAX; ++i) {
        uintptr_t   mine = (uintptr_t) process;

        if (ST_cas_strong(&detach_table[i], &mine, (uintptr_t) ST_OOP_INVALID)) {
            ST_fetch_sub_acq_rel(&detach_count, 1);
            return;
        }
    }
}

/*
 *  ----------  Processes a stopper holds  ----------
 *
 *  Bugs6 SCHED-7.  primDetach: answers with the process parked, on no
 *  list, in nobody's hands -- and what Process>>terminate,
 *  >>signalException: and >>suspend then do with it takes a while on the
 *  Smalltalk side: unwind blocks are run, a frame is spliced, or the
 *  process is resumed to finish the unwind block or the critical:
 *  section it was stopped in.  Between the answer and that resume the
 *  process looked exactly like one suspended on purpose, and `resume'
 *  from anyone else was accepted: it ran, the stopper's own resume then
 *  raised `already waiting', and a second stopper arriving in the same
 *  window detached a process the first was still working on and nilled
 *  its suspendedContext under it.  Letting a process finish its section
 *  widened that window from a rare instant to every terminate inside
 *  one, and the randomized stress saw `resume of a live process did not
 *  raise' within a run.
 *
 *  So a stopped process is HELD by its stopper until the stopper lets go:
 *  primDetach: takes hold of it before it does anything else, primitive
 *  87 refuses a held process, a second primDetach: of it answers 6 and
 *  the caller yields and asks again, and primitive 235 releases it --
 *  after resuming it, when that is what the stopper wants, so that there
 *  is no instant at which it is free and not yet on a list.  A plain
 *  table under a plain lock: nothing on the hot path looks here, which is
 *  why this is not the detach table -- a name is scanned by every worker
 *  at every bytecode while any name is held, and a hold lasts for as long
 *  as the Smalltalk side takes.
 *
 *  Bugs07 SCHED-1.  The hold outlasts the primitive, so it is an oop held
 *  in C for as long as the Smalltalk side takes -- and it was neither
 *  counted nor visited.  A stopper that never let go (one terminated
 *  between the detach and its release, which
 *  Process>>stopTakingFromSemaphore:thenDo: now
 *  rules out) left an entry naming a process nothing else referred to;
 *  the process was reclaimed, its oop was reused, and the new Process
 *  that got it was refused its first resume -- the one inside fork.  So
 *  each entry counts the process it holds and the process holding it,
 *  and SCHED_visit_async_roots visits both, the way the nomination and
 *  the async queue are counted and visited: a marking collection
 *  recomputes every count from the roots, and a count with no root
 *  behind it protects nothing.
 *
 *  The holder is recorded beside the process, because a release is only
 *  the holder's to make (primitive 235), and two hundred and fifty-six
 *  entries rather than one per worker: a hold belongs to a stopping
 *  PROCESS, not to a worker, and a stopper preempted before it lets go
 *  keeps its entry while its worker runs another stopper.  A full table
 *  answers 6, as a held process does, and the stopper yields and asks
 *  again -- it used to wait in C for a slot, and on one worker the
 *  holders it was waiting for could never run to free one.
 */
#define HELD_MAX            256

static st_atomic_ptr    held_table[HELD_MAX];
static st_atomic_ptr    held_by[HELD_MAX];
static st_mutex         held_lock;
static st_atomic_int    held_lock_ready;    /*  see once_begin  */

/*
 *  Made by SCHED_reset, before any worker exists, like every other lock
 *  here -- it used to be the one left to its first user, which in a fresh
 *  -serve of a saved image is whichever two workers first resume or stop
 *  a process (Bugs07 SCHED-8) -- and made once regardless, for the
 *  harnesses that never reset.
 */
static void
held_lock_init(void)
{
    if (once_begin(&held_lock_ready)) {
        ST_mutex_init(&held_lock);
        once_end(&held_lock_ready);
    }
}

/*  The slot holding the process, or -1.  Under held_lock.  */
static int
held_slot(st_oop process)
{
    unsigned    i;

    for (i = 0; i < HELD_MAX; ++i)
        if ((st_oop) ST_load_relaxed(&held_table[i]) == process)
            return (int) i;
    return -1;
}

/*
 *  Take hold of the process for the holder.  Answers 0 when it is
 *  already held -- by anyone, the holder included -- or the table is
 *  full.  Both counts are taken under the lock, before any other worker
 *  can see the entry and release it.
 */
static int
hold_process(st_oop process, st_oop holder)
{
    unsigned    i;
    int         slot = -1;

    held_lock_init();
    ST_mutex_lock(&held_lock);
    for (i = 0; i < HELD_MAX; ++i) {
        st_oop  entry = (st_oop) ST_load_relaxed(&held_table[i]);

        if (entry == process) {
            ST_mutex_unlock(&held_lock);
            return 0;
        }
        if (entry == ST_OOP_INVALID && slot < 0)
            slot = (int) i;
    }
    if (slot >= 0) {
        OM_increase_ref(process);
        OM_increase_ref(holder);
        ST_store_relaxed(&held_table[slot], (uintptr_t) process);
        ST_store_relaxed(&held_by[slot], (uintptr_t) holder);
    }
    ST_mutex_unlock(&held_lock);
    return slot >= 0;
}

static void
unhold_process(st_oop process)
{
    st_oop  holder = ST_OOP_INVALID;
    int     slot;

    held_lock_init();
    ST_mutex_lock(&held_lock);
    slot = held_slot(process);
    if (slot >= 0) {
        holder = (st_oop) ST_load_relaxed(&held_by[slot]);
        ST_store_relaxed(&held_table[slot], (uintptr_t) ST_OOP_INVALID);
        ST_store_relaxed(&held_by[slot], (uintptr_t) ST_OOP_INVALID);
    }
    ST_mutex_unlock(&held_lock);
    /*
     *  The counts after the lock: dropping the last one frees the object,
     *  and that is not something to do with every stopper in the image
     *  waiting on this lock.
     */
    if (slot >= 0) {
        OM_decrease_ref(process);
        OM_decrease_ref(holder);
    }
}

/*  For the root walk: every held process and every holder.  */
static void
visit_held(om_visit_fn visit)
{
    unsigned    i;

    held_lock_init();
    ST_mutex_lock(&held_lock);
    for (i = 0; i < HELD_MAX; ++i) {
        st_oop  entry = (st_oop) ST_load_relaxed(&held_table[i]);

        if (entry != ST_OOP_INVALID) {
            visit(entry);
            visit((st_oop) ST_load_relaxed(&held_by[i]));
        }
    }
    ST_mutex_unlock(&held_lock);
}

static int  remove_link_from_list(st_oop link, st_oop list);
static int  is_process_link(st_oop link);
static int  is_list_shaped(st_oop list);

/*
 *  The first process on the list that is allowed to run, taken off it
 *  and held; or nil.  SCHED_remove_first_link when nothing is named,
 *  which is always, and a walk past the named ones otherwise.  Under the
 *  list's lock, like every caller of SCHED_remove_first_link.
 */
static st_oop
take_first_runnable(st_oop list)
{
    st_oop  link;

    if (ST_load_relaxed(&detach_count) == 0)
        return SCHED_remove_first_link(list);
    if (!is_list_shaped(list))
        return ST_NIL;
    link = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
    while (OM_is_present(link)) {
        if (!is_process_link(link))
            return ST_NIL;
        if (!is_named(link)) {
            if (link == OM_fetch_pointer(ST_LIST_FIRST_LINK, list))
                return SCHED_remove_first_link(list);
            /*
             *  From the middle: counted first, as remove_link_from_list
             *  asks, and published BEFORE the unlink, exactly as
             *  SCHED_remove_first_link publishes what it takes.
             *
             *  Bugs4 MEM-1.  This used to publish afterwards, and the
             *  handful of instructions between remove_link_from_list
             *  clearing myList and `taken' naming the process were a
             *  window in which the process was on no list and in nobody's
             *  hands.  That is the one conclusion SCHED_primitive_detach
             *  draws without holding a lock, and everything terminate,
             *  suspend and signalException: do afterwards rests on it.  A
             *  `p resume. p terminate' storm on thirty-two workers hit the
             *  window in about four runs in five: the detach answered 0,
             *  "it was nowhere", Process>>terminate wrote nil over the
             *  suspendedContext of a process a third worker had already
             *  nominated, and that worker's switch was handed a nil.
             *
             *  Only this path was wrong, and only under load, which is why
             *  it took four audits: it runs solely while some other worker
             *  is detaching -- with the table empty the fast path above
             *  goes straight to SCHED_remove_first_link, which has had the
             *  right order since it was written.  Fork with no terminate
             *  names nothing and never reaches here; one worker and eight
             *  reach it too rarely to see it.
             *
             *  The rule the tables at the top of this file state is
             *  exactly this one: a process is written into the slot it is
             *  moving TO before it is cleared from the one it is moving
             *  FROM.  The list is the slot it is moving from, and myList
             *  is how a reader without the lock sees that slot.
             */
            OM_increase_ref(link);
            {
                st_hands   *h = my_hands();

                if (h)
                    publish(&h->taken, link);
            }
            remove_link_from_list(link, list);
            return link;
        }
        link = OM_fetch_pointer(ST_LINK_NEXT, link);
    }
    return ST_NIL;
}

/*
 *  ----------  Semaphore stripe locks  ----------
 *
 *  The bug being closed, which has been in this file since the day it was
 *  written and is Chapter 29's own algorithm:
 *
 *      wait    reads excessSignals, sees zero, and THEN queues the process
 *      signal  finds the list empty, and so spends the signal as an excess
 *
 *  Run those on two threads and a signal can land between the read and the
 *  queueing.  It finds the list still empty, increments excessSignals, and
 *  goes; the waiter then queues itself behind a signal that has already
 *  been spent, and waits for ever.  Single-threaded the sequence cannot
 *  interleave, which is why 1983 could write it this way.
 *
 *  The fix is that the test and the act are ONE critical section, and the
 *  lock is chosen by the semaphore's identity hash: sixty-four stripes, so
 *  two unrelated semaphores almost never contend, and no object gets wider
 *  and no header changes.  The hash is already stable across a collection
 *  and across a snapshot, which is what makes it usable as a key at all.
 *
 *  THE RULE, written down once here rather than rediscovered at each lock:
 *
 *      never poll a safepoint while holding a stripe lock.
 *
 *  A worker parked at a safepoint holding one would stop the collector
 *  dead: the collector waits for the worker, the worker waits for the
 *  collector to let it go.  Same hazard om_mt.c already solved by dropping
 *  table_lock before it collects.  Everything under a stripe lock here is
 *  field reads and writes on objects that already exist -- no allocation,
 *  no send, no poll -- and the debug build asserts it.
 */

/*
 *  ----------  The ready lists  ----------
 *
 *  One lock over Processor's quiescentProcessLists, and NOT one queue per
 *  worker -- which is what doc/PLAN-PHARO.md called for, and what reading
 *  the 1983 source talked me out of.
 *
 *  The plan's reasoning was that per-worker queues avoid contention.  What
 *  it did not account for is that the ready lists are not the VM's private
 *  data: ProcessorScheduler>>remove:ifAbsent: and >>suspendFirstAt:ifNone:
 *  walk quiescentProcessLists from SMALLTALK.  Split the lists per worker
 *  and those two methods look in an array that no longer holds the
 *  processes, and answer "not waiting" for a process that is -- silently,
 *  and only when more than one worker is running.
 *
 *  So the lists stay where the image can see them, and the VM's operations
 *  on them are serialized.  The plan's own argument says the cost is
 *  affordable: a green process switch happens at a semaphore wait or a
 *  yield, not per bytecode, so this lock is taken thousands of times a
 *  second rather than millions.  Per-worker queues remain the right
 *  optimisation the day a benchmark says so, and they will want those two
 *  Smalltalk methods reimplemented over a primitive first.
 *
 *  Same rule as the stripes below, for the same reason: nothing under this
 *  lock allocates, sends, or polls a safepoint.
 */
static st_mutex     ready_lock;
static st_atomic_int    ready_lock_ready;   /*  see once_begin  */

static void
ready_lock_init(void)
{
    if (once_begin(&ready_lock_ready)) {
        ST_mutex_init(&ready_lock);
        once_end(&ready_lock_ready);
    }
}

#define SEMAPHORE_STRIPES   64

static st_mutex     semaphore_stripe[SEMAPHORE_STRIPES];
static st_atomic_int    semaphore_stripes_ready;    /*  see once_begin  */

#ifndef NDEBUG
static _Thread_local int    stripes_held;

int
SCHED_holding_stripe_lock(void)
{
    return stripes_held > 0;
}
#endif

static void
semaphore_stripes_init(void)
{
    unsigned    i;

    if (!once_begin(&semaphore_stripes_ready))
        return;
    for (i = 0; i < SEMAPHORE_STRIPES; ++i)
        ST_mutex_init(&semaphore_stripe[i]);
    once_end(&semaphore_stripes_ready);
}

static st_mutex *
stripe_for(st_oop semaphore)
{
    semaphore_stripes_init();
    return &semaphore_stripe[OM_identity_hash(semaphore)
                             % SEMAPHORE_STRIPES];
}

static void
stripe_lock(st_mutex *m)
{
    ST_mutex_lock(m);
#ifndef NDEBUG
    ++stripes_held;
#endif
}

static void
stripe_unlock(st_mutex *m)
{
#ifndef NDEBUG
    --stripes_held;
#endif
    ST_mutex_unlock(m);
}

/*
 *  Bugs08 SCHED-6.  The holds an image was written across, taken again
 *  before anything in it runs.
 *
 *  A stopper holds the process it stopped from primitive 231 to primitive
 *  235, a few bytecodes, and the hold is this table's alone.  A snapshot
 *  that came in between -- the stopper frozen on its ready list by the
 *  freeze, preempted by the process saving the image, or the saver
 *  itself, saving from inside the stop -- wrote the stopper still inside
 *  Process>>detach:thenDo: and the process it had stopped on no list,
 *  and nothing to say that the one held the other.  Loaded, the stopper
 *  ran on to `primRelease: true', which found no hold and failed: the
 *  terminate or signalException: raised `a primitive has failed' in its
 *  sender, and the stopped process, its frame spliced and its section
 *  rewritten, was never resumed -- suspended by nobody, with whatever
 *  locks it had.  Eight resumed images of eight lost one or two
 *  processes so, while the image that went on was unharmed.
 *
 *  Waiting for the holds to end before writing is not enough: on one
 *  worker the holder cannot run while the saver is inside the primitive,
 *  and a saver holding a process itself would wait for itself.  So the
 *  writer publishes the table in the image (SCHED_publish_holds) and the
 *  loader's run takes it back here, the pairs counted as hold_process
 *  counts them, and lets go of the Array, whose count is the collector's
 *  for the slot.  A pair whose process or holder is not a Process --
 *  which our own writer never writes -- is passed over.
 */
static int
is_held_pair_member(st_oop p)
{
    return OM_is_object(p) && OM_pointer_bit(p)
        && OM_fetch_word_length(p) > ST_PROCESS_MY_LIST;
}

static void
retake_loaded_holds(void)
{
    st_oop      pairs = st_om_vm_state[ST_VM_HELD_PROCESSES];
    uint32_t    n;
    uint32_t    i;

    if (!OM_is_object(pairs) || OM_fetch_class(pairs) != ST_CLASS_ARRAY) {
        st_om_vm_state[ST_VM_HELD_PROCESSES] = ST_NIL;
        return;
    }
    n = OM_fetch_word_length(pairs);
    for (i = 0; i + 1 < n; i += 2) {
        st_oop  process = OM_fetch_pointer(i, pairs);
        st_oop  holder  = OM_fetch_pointer(i + 1, pairs);

        if (is_held_pair_member(process) && is_held_pair_member(holder))
            (void) hold_process(process, holder);
    }
    st_om_vm_state[ST_VM_HELD_PROCESSES] = ST_NIL;
    OM_decrease_ref(pairs);
}

/*
 *  Publish the held table in ST_VM_HELD_PROCESSES for the image about to
 *  be written -- an Array of process-and-holder pairs, or nil when
 *  nothing is held -- and take it out again when the write is over.  The
 *  snapshot primitive sends both, with every other worker frozen, so
 *  nothing takes or gives up a hold between them: a worker in the idle
 *  loop is not inside primitive 231 or 235.
 *
 *  Counted, the way every C root is counted, and made before the table
 *  is read again under its lock: an allocation can collect, and the
 *  collection's root walk (visit_held) takes held_lock.
 */
int
SCHED_publish_holds(void)
{
    uint32_t    count = 0;
    uint32_t    filled = 0;
    unsigned    i;
    st_oop      pairs;

    held_lock_init();
    ST_mutex_lock(&held_lock);
    for (i = 0; i < HELD_MAX; ++i)
        if ((st_oop) ST_load_relaxed(&held_table[i]) != ST_OOP_INVALID)
            ++count;
    ST_mutex_unlock(&held_lock);
    st_om_vm_state[ST_VM_HELD_PROCESSES] = ST_NIL;
    if (count == 0)
        return 1;
    pairs = OM_instantiate_pointers(ST_CLASS_ARRAY, count * 2);
    if (!OM_is_object(pairs))
        return 0;
    OM_increase_ref(pairs);
    st_om_vm_state[ST_VM_HELD_PROCESSES] = pairs;
    ST_mutex_lock(&held_lock);
    for (i = 0; i < HELD_MAX && filled < count; ++i) {
        st_oop  process = (st_oop) ST_load_relaxed(&held_table[i]);

        if (process == ST_OOP_INVALID)
            continue;
        OM_store_pointer(filled * 2, pairs, process);
        OM_store_pointer(filled * 2 + 1, pairs,
                         (st_oop) ST_load_relaxed(&held_by[i]));
        ++filled;
    }
    ST_mutex_unlock(&held_lock);
    return 1;
}

void
SCHED_unpublish_holds(void)
{
    st_oop  pairs = st_om_vm_state[ST_VM_HELD_PROCESSES];

    st_om_vm_state[ST_VM_HELD_PROCESSES] = ST_NIL;
    if (OM_is_object(pairs) && pairs != ST_NIL)
        OM_decrease_ref(pairs);
}

void
SCHED_reset(void)
{
    semaphore_stripes_init();
    async_lock_init();
    ready_lock_init();
    held_lock_init();
    /*  Whatever is queued is dropped, and its counts with it.  */
    {
        int     i;

        for (i = 0; i < ST_load_relaxed(&async_count); ++i)
            OM_decrease_ref(async_queue[i]);
    }
    async_count            = 0;
    ST_store_relaxed(&async_in_hand, 0);        /*  Bugs11 SCHED-2  */
    {
        unsigned long long  ms = 0;

        idle_stall_ns = ST_env_number("ST_IDLE_STALL_MS", 60000, &ms) == 1
                      ? (int64_t) ms * 1000000 : 0;
    }
    ST_store_relaxed(&mourn_wake_owed, 0);
    input_semaphore        = ST_NIL;
    new_process_waiting    = 0;
    new_process            = ST_NIL;
    st_vm.active_process   = ST_NIL;
    /*
     *  And the cross-worker tables, which a test harness that resets the
     *  scheduler between runs would otherwise carry from one to the next:
     *  a name left in the detach table is a process that can never run.
     */
    {
        unsigned    i;

        for (i = 0; i < DETACH_MAX; ++i)
            ST_store_release(&detach_table[i], (uintptr_t) ST_OOP_INVALID);
        /*
         *  The holds' counts are dropped with them, not given back: the
         *  next marking collection recomputes every count from the
         *  roots, and these are no longer among them.
         */
        for (i = 0; i < HELD_MAX; ++i) {
            ST_store_relaxed(&held_table[i], (uintptr_t) ST_OOP_INVALID);
            ST_store_relaxed(&held_by[i], (uintptr_t) ST_OOP_INVALID);
        }
        ST_store_seq(&detach_count, 0);
        ST_store_seq(&frozen, 0);
        if (my_hands())
            clear_hands(my_hands());
    }
    retake_loaded_holds();
}

int
SCHED_locks_made(void)
{
    return ST_load_acquire(&semaphore_stripes_ready) == 2
        && ST_load_acquire(&async_lock_ready) == 2
        && ST_load_acquire(&ready_lock_ready) == 2
        && ST_load_acquire(&held_lock_ready) == 2;
}

st_oop
SCHED_scheduler(void)
{
    return OM_fetch_pointer(ST_ASSOCIATION_VALUE, ST_SCHEDULER_ASSOCIATION);
}

/*
 *  The scheduler, when the association holds one whose fields C may read
 *  and write: a pointer object with quiescentProcessLists and
 *  activeProcess, the two fields the VM uses.  Nil otherwise (Bugs11
 *  SIDE-14).
 *
 *  SIDE-5 gave SCHED_active_process this test, for the bootstrap's runs
 *  before install_processor_object makes Processor, while the
 *  association holds nil; the other readers of the two fields, and every
 *  writer of activeProcess, ask it here too.  Nothing in a running image
 *  can put anything else there: the association C reads is a guaranteed
 *  pointer with no key and no class, not the binding the Processor
 *  global has (install_processor_object stores the scheduler in both),
 *  and become: is refused for the scheduler (Bugs08 OM-9).  So this is
 *  for the bootstrap's placeholder and an image file written otherwise,
 *  and costs one test of a header; the field Smalltalk CAN write is the
 *  scheduler's own first one -- see ready_lists.
 */
static st_oop
scheduler_with_fields(void)
{
    st_oop  scheduler = SCHED_scheduler();

    if (!OM_is_present(scheduler) || !OM_pointer_bit(scheduler)
     || OM_fetch_word_length(scheduler) <= ST_SCHEDULER_ACTIVE_PROCESS)
        return ST_NIL;
    return scheduler;
}

/*
 *  The scheduler's ready lists, or nil when its quiescentProcessLists is
 *  not an object the readers below may index as an Array of lists
 *  (Bugs11 SIDE-14).
 *
 *  They read its fields as oops up to its length, and the field is an
 *  instance variable like any other: `Processor instVarAt: 1 put:
 *  (ByteArray new: 8)' is plain Smalltalk, and a ByteArray's length is
 *  its count of bytes, eight times its body.  SCHED_sleep, the wake,
 *  ready_above, highest_ready_priority, ready_list_at and the yield then
 *  read the ByteArray's bytes as lists and went on to read seven words
 *  past it; is_ready_list alone asked for a pointer object.  A pointer
 *  object, then, and each list in it is asked in turn for the two fields
 *  a list has (is_list_shaped) before its firstLink is read.  An image
 *  whose ready lists are something else has no ready lists: a process
 *  made ready is queued on nothing, as one at a priority past the last
 *  list always was (SCHED_sleep answers 0), nothing is found to run, and
 *  the scheduler says so when every process is blocked -- an image that
 *  cannot schedule, which is what that store makes of it, without C
 *  reading memory that is not the object's.  Refusing the store instead
 *  would not do: a method compiled into ProcessorScheduler assigns the
 *  variable with no primitive to refuse it.
 */
static st_oop
ready_lists(void)
{
    st_oop  scheduler = scheduler_with_fields();
    st_oop  lists;

    if (scheduler == ST_NIL)
        return ST_NIL;
    lists = OM_fetch_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler);
    if (!OM_is_present(lists) || !OM_pointer_bit(lists))
        return ST_NIL;
    return lists;
}

/*  The image's activeProcess field, or nil with no scheduler to have it. */
st_oop
SCHED_image_active_process(void)
{
    st_oop  scheduler = scheduler_with_fields();

    if (scheduler == ST_NIL)
        return ST_NIL;
    return OM_fetch_pointer(ST_SCHEDULER_ACTIVE_PROCESS, scheduler);
}

/*
 *  And written: exchanged, so that the process it evicts is released once
 *  by one storer (see OM_exchange_pointer), and only into a scheduler
 *  that has the field.  With none, nothing is written and no count moves.
 */
void
SCHED_set_image_active_process(st_oop process)
{
    st_oop  scheduler = scheduler_with_fields();

    if (scheduler != ST_NIL)
        OM_exchange_pointer(ST_SCHEDULER_ACTIVE_PROCESS, scheduler, process);
}

st_oop
SCHED_active_process(void)
{
    /*
     *  This worker's, if it has one.
     *
     *  Two workers running green processes at once cannot share one
     *  answer, and the image's Processor>>activeProcess is one field.  So
     *  the field becomes the fallback -- what a freshly loaded image says
     *  before any worker has switched, and what a snapshot carries -- and
     *  the authoritative answer is per-thread.  The single-threaded path
     *  reaches the same value by the same route it always did.
     *
     *  And nil while there is no scheduler to have the field (Bugs11
     *  SIDE-5).  Until install_processor_object makes Processor, the
     *  scheduler association holds nil, which has no fields, and the
     *  bootstrap's runs before that -- the ones that build Smalltalk's
     *  dictionary and the class organizations -- reach here at every
     *  return off the bottom of a doIt, through do_return's
     *  bottom_is_not_the_runs_own: the read went past nil's body into
     *  whatever lay after it on the heap, which valgrind reported as an
     *  invalid read, and answered that word as the active process.
     *  Nothing used the answer, since no run of the bootstrap names a
     *  process of its own, but the field is read only from an object that
     *  has one -- the test every reader of it now makes (SIDE-14).
     */
    if (OM_is_present(st_vm.active_process))
        return st_vm.active_process;
    return SCHED_image_active_process();
}

/*  ----------  Linked lists  ----------  */

/*
 *  Whether the scheduler may take `link' for a Process: a pointer object
 *  with the four fields a Process has -- nextLink, suspendedContext,
 *  priority, myList -- since those are the fields every list operation
 *  below reads AND WRITES (Bugs08 OM-12).
 *
 *  The guards here used to ask only for a nextLink, which is what a Link
 *  has, and then clear the process's myList: field 3 of a one-field
 *  object.  `s add: Link new. s signal' made that store sixteen bytes past
 *  the Link's body, into the next malloc chunk's header, and two thousand
 *  of them aborted the run in malloc -- before SCHED_resume refused the
 *  "process" it had been handed.  A Semaphore is a LinkedList, and add:,
 *  addFirst: and instVarAt:put: are its protocol, so this is ordinary
 *  Smalltalk reaching raw memory, which doc/CONCURRENCY.md's first
 *  guarantee says it cannot.  One predicate, used by every function that
 *  takes a link off a list, puts one on, or walks to one, so that no two
 *  of them disagree about what a link is.
 *
 *  The SHAPE and not the class.  The class would need a walk up the chain
 *  on the hottest path there is, every process switch, and what keeps the
 *  heap whole is that each field written is inside the body; a pointer
 *  object of four fields that is not a Process is refused one step later,
 *  by SCHED_resume, when its suspendedContext turns out not to be one.
 */
static int
is_process_link(st_oop link)
{
    return OM_is_present(link) && OM_pointer_bit(link)
        && OM_fetch_word_length(link) > ST_PROCESS_MY_LIST;
}

/*  A LinkedList's two fields, firstLink and lastLink, are there to read. */
static int
is_list_shaped(st_oop list)
{
    return OM_is_present(list) && OM_pointer_bit(list)
        && OM_fetch_word_length(list) > ST_LIST_LAST_LINK;
}

/*
 *  Whether a process may be appended to the list: it is empty by its head,
 *  or its tail is a process whose nextLink is the field the append writes.
 *
 *  Emptiness is the head's to say, as SCHED_is_empty_list says it -- with
 *  no firstLink nothing on the list is reachable, and the append writes
 *  only the list's own two fields.  But a list with a head is taken to
 *  have a tail, and the append stored the newcomer into field 0 of
 *  whatever lastLink held: a list whose firstLink had been set and whose
 *  lastLink was still nil wrote into nil's body -- the one object every
 *  nil in the image is -- and the run died in free() at exit (Bugs08
 *  OM-12).  Such a list is malformed, and appending to it is refused.  So
 *  is one whose head is not a process: SCHED_remove_first_link will never
 *  take that head, so nothing queued behind it would ever be woken.
 */
static int
list_takes_a_last_link(st_oop list)
{
    st_oop  first;

    if (!is_list_shaped(list))
        return 0;
    first = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
    if (first == ST_NIL)
        return 1;
    return is_process_link(first)
        && is_process_link(OM_fetch_pointer(ST_LIST_LAST_LINK, list));
}

int
SCHED_is_empty_list(st_oop list)
{
    return OM_fetch_pointer(ST_LIST_FIRST_LINK, list) == ST_NIL;
}

/*
 *  One more signal nobody was waiting for.
 *
 *  Chapter 29 writes `excessSignals _ excessSignals+1', and Smalltalk's
 *  arithmetic promotes to a LargeInteger when the count outgrows a
 *  SmallInteger.  The VM's version could not: OM_int_oop of 2^62 wraps to
 *  a NEGATIVE SmallInteger, and SCHED_primitive_wait reads `excess <= 0'
 *  as nothing owed, so the very next waiter would sleep on a semaphore
 *  holding four quintillion signals (Bugs4 PROC-6).
 *
 *  Saturating rather than promoting, and that is a decision.  Promotion
 *  means allocating a LargeInteger, and both callers run under a
 *  semaphore's stripe lock, where the rule stated above is that nothing
 *  allocates, sends, or polls a safepoint; and the field would then hold
 *  something SCHED_primitive_wait's OM_is_int test refuses, so every wait
 *  on that semaphore would fail the primitive and fall back to 1983's
 *  Smalltalk body -- the test-then-act version whose race the lock exists
 *  to close.  A count that stops at 2^62-1 loses signals no run can reach;
 *  a count that wraps loses the semaphore.
 */
static void
remember_excess_signal(st_oop semaphore)
{
    st_oop  excess = OM_fetch_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, semaphore);

    if (!OM_is_int(excess) || OM_int_value(excess) >= ST_INT_MAX)
        return;
    OM_store_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, semaphore,
                     OM_int_oop(OM_int_value(excess) + 1));
}

st_oop
SCHED_remove_first_link(st_oop list)
{
    st_oop  first;
    st_oop  last;
    st_oop  next;

    /*
     *  A list whose links are not links.
     *
     *  Chapter 29's removeFirstLinkOf: assumes the chain holds Links,
     *  because in Smalltalk it cannot hold anything else -- the only way in
     *  is addLast:, which is typed by its callers.  Here the fields are raw
     *  memory, so a Semaphore that was never a Semaphore, or a list built by
     *  something that got the layout wrong, writes through field 0 of
     *  whatever it is holding and corrupts the heap somewhere else entirely.
     *
     *  Answering nil instead makes the list look empty, which is what a
     *  malformed one should look like: the signal is remembered as an excess
     *  and nothing is resumed.
     */
    if (!is_list_shaped(list))
        return ST_NIL;
    first = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
    if (first == ST_NIL)
        return ST_NIL;
    /*
     *  Pointer objects only.  A byte object -- a String, a Symbol -- has a
     *  word length of its own that says nothing about how many FIELDS it
     *  has, which is none, so the length test alone lets one through and
     *  field 0 is past the end of it.  And a whole Process, not a Link:
     *  myList, field 3, is cleared below (Bugs08 OM-12; is_process_link).
     */
    if (!is_process_link(first))
        return ST_NIL;

    /*
     *  Hold it before the list lets go.
     *
     *  The list is the only thing referring to a waiting process, so
     *  unlinking it drops the last reference and it is reclaimed before the
     *  caller has seen it -- the scheduler then resumes an object that is no
     *  longer there.  The reference is taken here, where it is still safe to
     *  take, and every caller releases it once it has stored the process
     *  somewhere that holds it.
     */
    OM_increase_ref(first);
    last = OM_fetch_pointer(ST_LIST_LAST_LINK, list);
    next = (first == last) ? ST_NIL
                           : OM_fetch_pointer(ST_LINK_NEXT, first);

    /*
     *  The list takes hold of the next link BEFORE this one lets go of it.
     *
     *  A link in the middle of a list is held by nothing but the link
     *  before it: the list itself refers only to its first and its last.
     *  Chapter 29 unlinks and then writes "link nextLink: nil", which is
     *  fine where nothing is counting.  Here that store was made first, and
     *  with three or more processes queued it dropped the second one's only
     *  reference -- and releasing it released ITS next, and so on down the
     *  chain, so the list's new first link named a freed object.  Ten
     *  connection processes forked at once found it: the slots were reused
     *  by contexts, and the scheduler resumed a MethodContext's instruction
     *  pointer as a suspended context.  Re-pointing the list first keeps
     *  every link counted at every step; `first' is safe throughout because
     *  of the reference taken above.
     */
    if (first == last) {
        OM_store_pointer(ST_LIST_FIRST_LINK, list, ST_NIL);
        OM_store_pointer(ST_LIST_LAST_LINK, list, ST_NIL);
    }  else  {
        OM_store_pointer(ST_LIST_FIRST_LINK, list, next);
    }
    OM_store_pointer(ST_LINK_NEXT, first, ST_NIL);
    /*
     *  Published as in this worker's hands BEFORE myList says it is on no
     *  list, and before the caller's lock is dropped -- every caller
     *  holds the list's lock here -- so that a worker asking after the
     *  process finds it somewhere at every instant: on the list, or here.
     *  The window between a removal and the nomination or requeue that
     *  follows it is a few instructions wide, and it is the one place a
     *  process is held by nothing but a C local.  Cleared by `land' from
     *  SCHED_sleep or SCHED_transfer_to.
     */
    {
        st_hands   *h = my_hands();

        if (h)
            publish(&h->taken, first);
    }
    /*
     *  And it is on no list now, which is what myList is for.  Leaving it
     *  set says the process is still queued when it is not, and the guard in
     *  addLastLink: below believes it.
     */
    OM_store_pointer(ST_PROCESS_MY_LIST, first, ST_NIL);
    return first;
}

void
SCHED_add_last_link(st_oop link, st_oop list)
{
    st_oop  first;

    /*  The same guard from the other side: never chain a non-link.  */
    if (!is_process_link(link) || !is_list_shaped(list))
        return;
    /*
     *  A process already on a list is not put on another.
     *
     *  Chaining one twice makes its nextLink point at itself, and from then
     *  on the list either loops forever or ends early depending on which end
     *  is walked.  It is also how a process comes to be both running and
     *  queued, so that suspending it hands control back to itself: the
     *  scheduler transfers to the process it just left, execution carries on
     *  from where it was, and a terminating process returns from the
     *  terminate it was never supposed to return from.
     */
    if (OM_is_present(OM_fetch_pointer(ST_PROCESS_MY_LIST, link))) {
        /*
         *  And SAID, once.  This refusal is silent by design -- it is a
         *  guard, and a guard that fires is a bug somewhere else -- but
         *  what it leaves behind is a process on no list that nothing will
         *  ever wake, which is indistinguishable afterwards from a lost
         *  signal and was hunted as one.  A caller in SCHED_primitive_wait
         *  reaches it having already parked and landed the process, so the
         *  refusal is the moment the process becomes unreachable, and this
         *  is the only place that knows it.
         */
        static int  told;

        if (!told++)
            fprintf(stderr, "st2026: a process already on a list was queued "
                            "again; it is left where it was\n");
        return;
    }
    /*
     *  And never append through a tail that is not a process (Bugs08
     *  OM-12): the store below is into field 0 of lastLink, which was nil's
     *  body when the list had a head and no tail.  SCHED_primitive_wait
     *  asks list_takes_a_last_link first and refuses the wait, so a
     *  waiter never parks on a list that would turn it away here; what
     *  reaches this refusal is a ready list damaged reflectively, and it
     *  is said once, like the refusal above, for the same reason.
     */
    if (!list_takes_a_last_link(list)) {
        static int  told;

        if (!told++)
            fprintf(stderr, "st2026: a process was queued on a list whose "
                            "ends are not processes; it is left off it\n");
        return;
    }
    first = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
    if (first == ST_NIL)
        OM_store_pointer(ST_LIST_FIRST_LINK, list, link);
    else
        OM_store_pointer(ST_LINK_NEXT,
                         OM_fetch_pointer(ST_LIST_LAST_LINK, list), link);
    OM_store_pointer(ST_LIST_LAST_LINK, list, link);
    OM_store_pointer(ST_PROCESS_MY_LIST, link, list);
}

/*  ----------  Scheduling  ----------  */

/*
 *  Put a process on the run queue for its priority.  Priorities are
 *  one-relative and index quiescentProcessLists.  Answers the priority
 *  it was queued at, or 0 when it was not queued.
 *
 *  The priority is read, and the list chosen, under the ready lock
 *  (Bugs10 SCHED-6), the lock `priority:' stores the field under
 *  (SCHED_primitive_set_priority).  Read before it, a `priority:' from
 *  another worker landing between the read and the lock found the
 *  process on no list -- in this worker's hands -- stored the field and
 *  did nothing more, and the process was then linked on the list of the
 *  priority it no longer had: raised from 3 to 6, it sat on list 3
 *  behind everything at 4 to 8, and the ask made for it was made for 3.
 *  Under the lock, either the store comes first and this reads it, or
 *  this comes first and `priority:' finds the process on a ready list
 *  and moves it, and asks, as it does for any ready process.
 */
int
SCHED_sleep(st_oop process)
{
    st_oop      priority;
    st_oop      lists;
    st_oop      list;
    int         at;

    /*
     *  Under the same lock the take is under, so that a process being
     *  queued and a process being taken cannot interleave halfway through
     *  the four field writes that put a link on a list.
     */
    ready_lock_init();
    ST_mutex_lock(&ready_lock);
    priority = OM_fetch_pointer(ST_PROCESS_PRIORITY, process);
    lists    = ready_lists();
    /*
     *  Compared whole, then narrowed: `(uint32_t)' first queued a process
     *  of priority 2^32 + 5 on list 5, and one of 2^32 on list 0 - 1, 32 GB
     *  past the Array (Bugs08 INTERP-1).
     */
    if (!OM_is_int(priority) || !OM_is_present(lists)
     || OM_int_value(priority) < 1
     || (uint64_t) OM_int_value(priority) > OM_fetch_word_length(lists)) {
        ST_mutex_unlock(&ready_lock);
        return 0;
    }
    at   = (int) OM_int_value(priority);
    list = OM_fetch_pointer((uint32_t) at - 1, lists);
    /*
     *  And a list at that priority, or the process is not queued, as at a
     *  priority past the last list (Bugs11 SIDE-14; see ready_lists).
     *  SCHED_add_last_link refuses anything else, and this answered the
     *  priority all the same, so its callers took a process left on no
     *  list for one queued.
     */
    if (!is_list_shaped(list)) {
        ST_mutex_unlock(&ready_lock);
        return 0;
    }
    SCHED_add_last_link(process, list);
    /*
     *  Landed: the list holds it, and only now does this worker stop
     *  answering for it.  Inside the lock, so that a worker which then
     *  takes the lock to look for the process sees it on the list.
     */
    land(process);
    ST_mutex_unlock(&ready_lock);
    ring_the_bell(0);                   /*  an idle worker can run it  */
    return at;
}

/*
 *  Nominate the process to run when the interpreter next reaches a point
 *  where it can switch.
 *
 *  The nomination is held in C, so it is counted here and visited by the
 *  root walk -- a reference held only in C protects nothing, because a
 *  marking collection recomputes every count from the roots.  Without the
 *  count the process nominated by removeFirstLinkOf: belongs to nobody at
 *  all between the two, and is reclaimed before it ever runs.
 */
void
SCHED_transfer_to(st_oop process)
{
    /*
     *  A nominee is on no list: whoever nominates it took it off one, or
     *  it was never on one.  A process nominated while still linked would
     *  be run from here and again by whoever next takes it from the list,
     *  which is the one fault every other scheduler symptom hides behind,
     *  so it is refused here rather than diagnosed later.
     */
    if (OM_is_present(process)
     && OM_is_present(OM_fetch_pointer(ST_PROCESS_MY_LIST, process))) {
        fprintf(stderr, "st2026: a process still on a list was nominated to "
                        "run; the scheduler's invariant is broken\n");
        ST_report_backtrace();
        abort();
    }
    OM_increase_ref(process);
    OM_decrease_ref(new_process);       /*  any nomination this supersedes  */
    new_process_waiting = 1;
    new_process         = process;
    /*
     *  Into `nominee' before out of `taken': a scanner reading the two in
     *  the opposite order still finds it in one of them.
     */
    {
        st_hands   *h = my_hands();

        if (h) {
            publish(&h->nominee, process);
            if ((st_oop) ST_load_relaxed(&h->taken) == process)
                publish(&h->taken, ST_OOP_INVALID);
        }
    }
}

st_oop
SCHED_pending_process(void)
{
    return new_process;
}

/*
 *  Find the highest-priority runnable process.  Scanning from the top is
 *  what makes priorities preemptive between levels.
 */
st_oop
SCHED_wake_highest_priority(void)
{
    st_oop      lists = ready_lists();
    st_oop      found = ST_NIL;
    uint32_t    count;
    uint32_t    i;

    if (!OM_is_present(lists))
        return ST_NIL;
    /*
     *  Nothing is ready while a snapshot is being written: the ready
     *  lists are what the image is being saved WITH, and a process taken
     *  off one now would be running, on no list, when the file is closed.
     */
    if (ST_load_relaxed(&frozen))
        return ST_NIL;
    /*
     *  Finding the highest non-empty list and taking from it is ONE step.
     *  Two workers that both look, both see the same process at the head,
     *  and both take it end up running it twice -- on two native threads,
     *  through one context.
     */
    ready_lock_init();
    ST_mutex_lock(&ready_lock);
    count = OM_fetch_word_length(lists);
    for (i = count; i > 0; --i) {
        st_oop  list = OM_fetch_pointer(i - 1, lists);

        if (is_list_shaped(list) && !SCHED_is_empty_list(list)) {
            /*
             *  A list whose only occupants are being detached answers
             *  nil, and the search goes on to the next priority down
             *  rather than stopping at a list that has nothing to give.
             */
            found = take_first_runnable(list);
            if (OM_is_present(found))
                break;
        }
    }
    ST_mutex_unlock(&ready_lock);
    return found;
}

/*
 *  How long a worker with nothing to run waits before calling it a
 *  deadlock, and how finely it looks while it waits.
 *
 *  A tenth of a second is far longer than any critical section this system
 *  has, and far shorter than a human notices at the end of a genuinely
 *  wedged run.
 */
#define IDLE_WAIT_SLICE_NS  INT64_C(100000)     /*  0.1 ms  */
/*
 *  And nothing behind the criterion (Bugs10 SCHED-4).  There was a
 *  five-minute backstop, counted in slices, with ST_IDLE_BACKSTOP_SECONDS
 *  to shorten it for a test; since Bugs6 had every look that finds a
 *  worker running Smalltalk, a delay armed or a socket waited on start
 *  the count again -- a worker computing for six minutes while three
 *  others idled was ended under them as blocked -- the count went on
 *  only through looks that found every worker idle, and those end the
 *  wait at the hundredth.  So it never passed 99, against 10,000 slices a
 *  second asked for: the variable changed nothing, and the test written
 *  for it could not fail.  The wait ends when the pool is still, when it
 *  is stopped, or when there is something to run; never by the clock.
 */
/*
 *  How many consecutive looks must agree that every worker is idle.  A
 *  hundred of them is ten milliseconds of a genuinely still system.
 */
#define ALL_IDLE_CONFIRMATIONS  100

/*
 *  One idle slice, asleep, and out of the reclamation epoch while it is.
 *
 *  An idle worker never reaches the interpreter's bytecode boundary, so it
 *  never published the epoch, and the epoch advances only when every
 *  worker has: thirty-one idle workers held the one busy worker's retired
 *  objects for the stop-the-world collector to find (Bugs5 OM-10).  Only
 *  the SLEEP is marked: the signal drains and ready-list looks between
 *  slices do touch the object memory, and they do it back inside the
 *  epoch, which OM_epoch_resume rejoins before returning.
 */
/*
 *  And parked while it sleeps, as a worker blocked in a database driver is
 *  (Bugs08 OM-13).  A safepoint waits until every running worker has
 *  parked, and an idle worker parked only at the poll after its slice:
 *  every become: -- so every Set, Dictionary and OrderedCollection that
 *  grows -- and every collection waited out the longest of the idle
 *  workers' remaining sleeps.  20,000 become:s took 58 ms on one worker,
 *  251 ms with four idle and 1,392 ms with eight idle, against 165 ms
 *  with the same eight busy: a quiet pool was the slow case, and the
 *  default pool is four workers a CPU.  The sleep touches nothing, which
 *  is the promise WORKER_enter_native asks for, and it takes the worker
 *  out of the reclamation epoch as well; WORKER_leave_native waits for a
 *  safepoint begun meanwhile to end, and puts it back in.
 *
 *  Every idle sleep is idle_wait's, below, which waits on the bell.  The
 *  plain sleep of IDLE_WAIT_SLICE_NS that was here, idle_sleep, was left
 *  only to the pump of -run's window, which went round it ten thousand
 *  times a second for as long as every process waited (Bugs10 SIDE-121;
 *  IDLE_PUMP_WAIT_NS).
 */

/*
 *  The idle workers' bell (Bugs08 SCHED-9).
 *
 *  A worker with nothing to run slept a tenth of a millisecond, looked at
 *  the asynchronous queue and the ready lists, and slept again, for as
 *  long as nothing came: about 9,800 wakes a second, each taking the
 *  timer's lock and the ready lock that every busy worker takes too.
 *  Eight idle workers spent 12% of a core with every process asleep on a
 *  Delay or parked in accept, and the default pool of four workers a CPU
 *  -- sized on the promise that a worker with nothing to do costs a
 *  parked thread and nothing else -- spent most of a core on a server
 *  with no requests.
 *
 *  So an idle worker waits on a condition variable instead, and whatever
 *  makes work for it rings: a process landing on a ready list
 *  (SCHED_sleep, and the requeue of primitive 237), a signal queued from
 *  another thread (async_enqueue -- the timer, the network I/O thread,
 *  the finalizer's wake), a thaw.  Not a stop: SCHED_request_stop is
 *  called from a signal handler, which must not take a lock.  The wait is
 *  timed, and the time doubles from the tenth of a millisecond it was,
 *  while each look finds nothing, to IDLE_WAIT_LONGEST_NS: the backstop
 *  for a stop and for a maker of work this list has missed, and the pace
 *  at which an idle worker still polls the safepoint and the timer.  The fine slice is
 *  kept where the looks themselves are the point -- every worker idle
 *  with nothing outstanding, the hundred confirmations of a deadlock --
 *  and where an idle hook has to be run often, the window system's pump.
 *
 *  A ring is not lost between a look and the wait.  `bell_rung' is read
 *  before each look and compared under the lock before waiting, so a ring
 *  after the look stops the wait; and a listener is counted before its
 *  first look, so a maker of work that publishes after the look sees the
 *  count and rings.  For the ready lists the ready lock orders the two;
 *  the asynchronous queue's count is read without a lock, so both sides
 *  fence there (ring_the_bell's callers, and the idle loops before they
 *  drain).
 */
#define IDLE_WAIT_LONGEST_NS    INT64_C(20000000)       /*  20 ms  */

/*
 *  How long -run's thread waits on the bell between turns of the window's
 *  pump while every process waits (Bugs10 SIDE-121).
 *
 *  The pump is the idle hook, and a turn of it is the only way input from
 *  the window reaches a waiting image: SDL rings no bell.  It went round a
 *  plain sleep of IDLE_WAIT_SLICE_NS, ten thousand turns a second, which
 *  was little beside a desktop that never waited -- 1983's loops went round
 *  between every two slices -- and was most of what an idle desktop cost
 *  once its loops waited for input: 2.4% of a core under SDL's dummy
 *  driver with every process asleep on a Delay, more where a turn asks a
 *  real window system.  A millisecond on the bell instead: a Delay, a
 *  socket or anything else that queues a signal rings it and ends the wait
 *  at once, so they are as punctual as they were, and input waits at most
 *  a millisecond, a sixteenth of a frame, to be read.
 */
#define IDLE_PUMP_WAIT_NS       INT64_C(1000000)        /*  1 ms  */

static st_mutex         bell_lock;
static st_cond          bell;
static st_atomic_int    bell_ready;                     /*  see once_begin  */
static st_atomic_uint   bell_rung;
static st_atomic_int    bell_listeners;

static void
bell_init(void)
{
    if (once_begin(&bell_ready)) {
        ST_mutex_init(&bell_lock);
        ST_cond_init(&bell);
        once_end(&bell_ready);
    }
}

/*
 *  Wake one listening worker, or all of them.  Costs one load when
 *  nobody is listening, which is the busy pool's case.
 */
static void
ring_the_bell(int everyone)
{
    if (ST_load_seq(&bell_listeners) == 0)
        return;
    bell_init();
    ST_mutex_lock(&bell_lock);
    ST_fetch_add_relaxed(&bell_rung, 1u);
    if (everyone)
        ST_cond_broadcast(&bell);
    else
        ST_cond_signal(&bell);
    ST_mutex_unlock(&bell_lock);
}

/*  Counted in before the first look, out after the last; see above.  */
static void
bell_listen(int delta)
{
    if (delta > 0)
        ST_fetch_add_acq_rel(&bell_listeners, 1);
    else
        ST_fetch_sub_acq_rel(&bell_listeners, 1);
}

/*
 *  Wait up to `ns', parked and out of the reclamation epoch (the comment
 *  above the bell), unless the bell has rung since `seen' was read.
 */
static void
idle_wait(int64_t ns, unsigned seen)
{
    bell_init();
#ifdef ST_OM_MT
    WORKER_enter_native();
#endif
    ST_mutex_lock(&bell_lock);
    if (ST_load_relaxed(&bell_rung) == seen)
        (void) ST_cond_timedwait(&bell, &bell_lock, ns);
    ST_mutex_unlock(&bell_lock);
#ifdef ST_OM_MT
    WORKER_leave_native();
#endif
}

/*  The next wait after a look that found nothing: twice as long, to the
 *  longest.  */
static int64_t
longer_wait(int64_t ns)
{
    return ns >= IDLE_WAIT_LONGEST_NS / 2 ? IDLE_WAIT_LONGEST_NS : ns * 2;
}

/*  The bell's count, read before a look.  */
static unsigned
bell_heard(void)
{
    unsigned    seen = ST_load_seq(&bell_rung);

    ST_fence_seq();                     /*  before the look; see above  */
    return seen;
}

/*
 *  How many workers are sitting in the wait below with nothing to run.
 *
 *  This is the honest test for deadlock, and a timeout is not.  A worker
 *  cannot know whether the lock it wants will be released in a microsecond
 *  or never, so any deadline it picks is wrong in one direction or the
 *  other -- one second was long enough on bare metal and far too short
 *  under the thread sanitizer, where thirty-one workers ran ten times
 *  slower and thirty of them gave up on a queue that was about to be
 *  filled.
 *
 *  But if EVERY worker is in here at once, no worker is running Smalltalk,
 *  so nothing can ever make anything ready again.  That is a deadlock by
 *  construction rather than by guess, and it is true at any speed.
 */
static st_atomic_int    idle_workers;

/*
 *  But a worker in that wait is not always empty-handed (Bugs11 SCHED-2).
 *  It drains the asynchronous queue and looks at the ready lists between
 *  its sleeps, and from the moment it has taken a signal or a process
 *  until it leaves the wait and counts itself out, the wake it carries is
 *  in its hands alone -- a local array of drained Semaphores, a nominee,
 *  a process taken off a list -- while it is still counted idle.  A host
 *  that takes the thread off the core there for ten milliseconds, which a
 *  loaded machine does and the default pool of four workers a CPU invites,
 *  left every other idle worker seeing every worker idle, no timer armed
 *  (it had fired), no socket armed and an empty queue for a hundred looks,
 *  and the image stopped as `every process is blocked' with a process
 *  being woken: a 30 ms stall there ended a 2- or 4-worker image waiting
 *  on a 30 ms Delay in every run.  So "every worker idle" counts only
 *  when nothing is in flight: nothing queued, nothing drained and not yet
 *  delivered (async_in_hand), and no worker's hands holding a process.
 *  Each of those is published before the one before it is given up --
 *  queue, then in hand, then a ready list or a slot -- so a reader that
 *  looks at them in the order a wake moves through them finds it in one.
 *  The slots are read as SCHED_wait_frozen reads them, and for the same
 *  reason: idle is not the same as landed.
 */
static int
nothing_in_flight(void)
{
    unsigned    rows = ST_load_acquire(&hands_in_use);
    unsigned    i;

    if (ST_load_seq(&async_count) > 0 || ST_load_seq(&async_in_hand) > 0)
        return 0;
    for (i = 0; i < rows && i < ST_MAX_INTERPRETERS; ++i) {
        st_hands   *h = &hands[i];

        if (OM_is_present((st_oop) ST_load_acquire(&h->taken))
         || OM_is_present((st_oop) ST_load_acquire(&h->nominee))
         || OM_is_present((st_oop) ST_load_acquire(&h->held)))
            return 0;
    }
    return 1;
}

/*
 *  Set between parking a process and switching away from it.
 *
 *  Distinguishes "this worker deliberately gave its process up" from "this
 *  worker never had one".  They look identical through
 *  SCHED_active_process, which falls back to the scheduler's shared field
 *  -- and the difference matters exactly once: the switch below must park
 *  the context of a process this worker still owns, and must NOT park over
 *  one it has handed to somebody else.
 */
#define disowned                (st_vm.disowned)

/*
 *  Park the active process where another worker can pick it up from: its
 *  registers into its context, the context into the process.  After this
 *  the process belongs to whoever resumes it, and this worker must not
 *  write to it again -- disowned tells SCHED_check_process_switch so.
 *  Idempotent, because the wait primitive parks before it links and
 *  SCHED_suspend_active would otherwise park a second time.
 *
 *  Parking is not landing: `held' still names the process until the
 *  caller has put it on a list or set it free, which is the caller's
 *  next line in every case.
 */
static void
store_active_for_suspension(void)
{
    st_oop  self = SCHED_active_process();

    if (OM_is_object(self) && !disowned) {
        ST_store_active_context();
        /*  Before the caller publishes it: once on a list, another worker
         *  may switch to it and look for its depth (Bugs09 INTERP-7).  */
        ST_remember_depth(self);
        OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT, self,
                         st_vm.active_context);
        disowned = 1;
    }
}

/*
 *  What a worker with nothing to run still holds of the process it last
 *  ran, given up as it starts to wait (Bugs07 X-2).
 *
 *  Its active process and active context are collector roots and each
 *  holds a count, and they used to be released only by the next switch.
 *  A process that ended here -- terminated, or abandoned when the image
 *  could not be told it was out of memory -- kept its stack and every
 *  object its frames held alive for as long as this worker idled, which
 *  on a quiet server is until the next request happens to land on it: a
 *  runaway's objects were not reclaimed, and the next process to need
 *  memory was told OutOfMemory instead.  A parked process loses nothing:
 *  the list it waits on holds it, and its suspendedContext holds its
 *  stack.  So this worker becomes what SCHED_enter_idle makes a new one:
 *  no active process, disowned, its hands empty of it -- landed, which an
 *  abandoned process never was, so that a later process given the same
 *  entry is not taken for one in this worker's hands.
 *
 *  What still names the process is the image's own activeProcess field,
 *  when this worker was the last to switch; a terminated process has nil
 *  for a stack, so that holds the Process alone.
 */
static void
let_go_while_idle(void)
{
    st_oop  process = st_vm.active_process;

    if (!disowned)
        return;
    ST_interp_drop_context();
    if (OM_is_present(process)) {
        land(process);
        st_vm.active_process = ST_NIL;
        OM_decrease_ref(process);
    }
}

void
SCHED_suspend_active(void)
{
    st_oop  next;

    /*  Looking at the lists is what a raised `look' asked for (SCHED-10). */
    (void) take_back_look();

    /*
     *  Park this process BEFORE looking for another, and then disown it.
     *
     *  By the time anything calls this, the process is already on the list
     *  it is waiting on -- SCHED_primitive_wait puts it there first, and
     *  says in its own comment that a signal arriving in the gap "finds it
     *  and resumes it, which is the ordinary case, not a race".  It is a
     *  race, and this is where it lives: the process is reachable and
     *  resumable while its suspendedContext still points at wherever it
     *  was LAST parked, and this thread is still executing the real
     *  registers.  Another worker that resumes it in that window runs a
     *  stale context, and two native threads end up inside one context.
     *  ASAN finds it as a corrupt temp frame under pushRemoteTemp.
     *
     *  The window used to be the width of one list operation, so it almost
     *  never happened.  Waiting here for work made it a second wide and
     *  therefore certain, which is how it was finally seen.
     *
     *  Parking first closes most of it, and the rest was closed later: the
     *  width of one list operation is still a window, and twenty-four
     *  workers spinning in Processor yield found it in seconds -- one
     *  context pushed on by two threads overflowed its frame.  So a
     *  process that waits on a Semaphore is now parked INSIDE
     *  SCHED_primitive_wait, under the semaphore's lock and before it is
     *  linked, and arrives here already disowned; store_active_for_
     *  suspension does nothing twice.  Disowning matters just as much:
     *  once the process is resumable it belongs to whoever takes it, and
     *  the switch below must not write this thread's stale context over
     *  the progress that thread has since made.
     */
    store_active_for_suspension();

    /*
     *  Nothing is taken while a nomination is already pending: a signal
     *  earlier in the same bytecode can have nominated a process that
     *  outranks this one, and this function's only way to hand back what
     *  it takes is the ready list it came from.  The requeue below is the
     *  guarantee; this is the ordinary case not paying for it.
     */
    next = new_process_waiting ? ST_NIL : SCHED_wake_highest_priority();
    if (next == ST_NIL && !new_process_waiting)
        let_go_while_idle();

    /*
     *  Nothing ready HERE is not the same as nothing ready ANYWHERE.
     *
     *  With one thread it was: no runnable process meant the system was
     *  wedged, and saying so was right.  With a worker pool it is wrong,
     *  and wrong in the way that looks like a library bug.  A worker whose
     *  green process blocks on a Mutex held by another worker finds its own
     *  ready list empty, declares deadlock, and stops -- while the worker
     *  holding the lock is a microsecond from releasing it.  Eight workers
     *  contending for one Mutex printed this fourteen times in a run that
     *  should have printed it never, and seven of the eight returned no
     *  answer at all.
     *
     *  So while any other worker is still running, wait and look again.
     *  The safepoint is polled each time round: a collection must be able
     *  to happen while this worker idles, or the collector waits for a
     *  worker that is waiting for the collector.
     */
    if (next == ST_NIL && WORKER_count() > 1) {
        unsigned    all_idle = 0;
        int64_t     wait_ns  = IDLE_WAIT_SLICE_NS;
        unsigned    seen;

        bell_listen(1);
        seen = bell_heard();
        ST_fetch_add_relaxed(&idle_workers, 1);
        st_vm.idling        = 1;
        st_vm.idle_since_ns = ST_time_monotonic_ns();
        for (;;) {
            int     fine = idle_hook != NULL;

            if (SCHED_stop_requested())
                break;
            /*
             *  Every worker idle at once means nobody is left to make
             *  anything ready.  Checked before sleeping, so the last
             *  worker to arrive is the one that notices.
             */
            /*
             *  Every worker idle at once means nobody is left to make
             *  anything ready.  But it has to STAY true: a worker that has
             *  just been signalled and has not yet been picked up leaves
             *  everyone briefly idle with work already in flight, and
             *  believing that instant costs exactly one process.
             */
            /*
             *  And it has to be true with nothing owed from outside.  A
             *  delay armed, or a socket a process is parked on, is a wait
             *  somebody else will end: not a deadlock, so the count of
             *  confirmations starts again while one is outstanding.  A
             *  quiet server -- every worker idle, a listener armed, no
             *  client yet -- sits here, and the verdict stays reachable
             *  the moment the last socket is closed.
             */
            /*
             *  A freeze is a wait of the same kind: the worker writing
             *  the snapshot is not idle and will thaw the rest when the
             *  file is closed.  Counted as neither idle nor stuck.
             */
            if (waits_pending() || ST_load_relaxed(&frozen)) {
                all_idle = 0;
            }  else if (ST_load_seq(&idle_workers) >= (int) WORKER_count()) {
                fine = 1;               /*  the looks are the point  */
                /*
                 *  And with nothing in flight (Bugs11 SCHED-2; see
                 *  nothing_in_flight).  Every worker idle with a wake in
                 *  one of their hands is somebody about to run something,
                 *  as surely as a worker computing is, and the count
                 *  starts again.
                 */
                if (!nothing_in_flight())
                    all_idle = 0;
                else if (++all_idle >= ALL_IDLE_CONFIRMATIONS)
                    break;
            }  else {
                /*
                 *  Somebody is running Smalltalk, and what it does next
                 *  can make anything ready: a wait of the same kind as a
                 *  delay or a socket.  One worker computing past five
                 *  minutes -- a long request, a batch under -serve with
                 *  no listener and no Delay -- had the idle workers end
                 *  the image under it as `every process is blocked',
                 *  when a backstop counted on through it (see
                 *  ALL_IDLE_CONFIRMATIONS).
                 */
                all_idle = 0;
            }
            WORKER_poll();
            if (idle_hook)
                idle_hook();
            if (fine)
                wait_ns = IDLE_WAIT_SLICE_NS;
            idle_wait(wait_ns, seen);
            seen = bell_heard();
            wait_ns = longer_wait(wait_ns); /*  nothing yet: look less often  */
            drain_async_signals();
            /*
             *  The drain above can NOMINATE rather than enqueue.  A signal
             *  delivered from the timer resumes its waiter through the
             *  same path a running process would use, and when the waiter
             *  outranks this worker's (parked) active process that path is
             *  SCHED_transfer_to: the process is put in new_process and
             *  new_process_waiting is set, for the interpreter loop to
             *  pick up at its next send.  This loop is not the interpreter
             *  loop, and it went on idling with the process in its hand.
             *  The other workers saw every worker idle and no timer armed
             *  -- the timer had fired, that is why there was a signal --
             *  and after a hundred confirmations one of them declared that
             *  every process was blocked and stopped, taking its thread
             *  with it; the rest could then never again count every worker
             *  idle, and waited for ever.  Two workers waiting on
             *  one-millisecond Delays hung every run, and one worker never
             *  did, because the single-worker path below checks exactly
             *  this.  A nomination is something to run: leave the loop and
             *  let the switch at the bottom happen.
             */
            if (new_process_waiting) {
                idle_stall();           /*  Bugs11 SCHED-2's stand-in  */
                break;
            }
            next = SCHED_wake_highest_priority();
            if (next != ST_NIL) {
                idle_stall();           /*  and this one's  */
                break;
            }
        }
        st_vm.idling = 0;
        ST_fetch_sub_relaxed(&idle_workers, 1);
        bell_listen(-1);
    }

    /*
     *  A delay outstanding is not a deadlock, it is a wait -- and with one
     *  worker the loop above does not run at all, so this is the only place
     *  that notices.  Waited out on the idle workers' bell, which the timer
     *  and the I/O thread ring when they queue a signal, rather than on the
     *  timer's condvar: this thread must keep polling safepoints, and a
     *  thread asleep on another subsystem's condvar is a thread the
     *  collector waits for.  The bell's wait is timed and parked, as the
     *  slices it replaces were (Bugs08 SCHED-9; see the bell).
     */
    if (next == ST_NIL && !new_process_waiting && waits_pending()
     && !SCHED_stop_requested()) {
        int64_t     wait_ns = IDLE_WAIT_SLICE_NS;
        unsigned    seen;

        bell_listen(1);
        seen = bell_heard();
        do {
            WORKER_poll();
            if (idle_hook) {
                idle_hook();
                idle_wait(IDLE_PUMP_WAIT_NS, seen); /*  Bugs10 SIDE-121  */
            }  else  {
                idle_wait(wait_ns, seen);
                wait_ns = longer_wait(wait_ns);
            }
            seen = bell_heard();
            drain_async_signals();
            /*
             *  And only if that drain did not NOMINATE.  A drain that did
             *  has already chosen what runs next, and taking a second
             *  process off a ready list here is taking one this function
             *  is then going to have nowhere to put -- see the requeue
             *  below, which is what catches it when it happens anyway.
             */
            if (!new_process_waiting)
                next = SCHED_wake_highest_priority();
        } while (next == ST_NIL && !new_process_waiting && waits_pending()
              && !SCHED_stop_requested());
        bell_listen(-1);
    }
    if (next == ST_NIL && !new_process_waiting) {
        /*  One last look: the timer may have fired as the loop gave up.  */
        drain_async_signals();
        if (!new_process_waiting)
            next = SCHED_wake_highest_priority();
    }
    /*
     *  Asked to stop, and holding nothing: this worker's run is over.  A
     *  process that was taken above is run rather than dropped -- it is a
     *  held reference, and the stop is seen again at its next switch.
     */
    if (next == ST_NIL && !new_process_waiting && SCHED_stop_requested()) {
        st_vm.running = 0;
        return;
    }

    /*
     *  A nomination is not an empty run queue, and reading it as one is how
     *  a woken process was lost.
     *
     *  Signalling a semaphore resumes whoever waited on it, and SCHED_resume
     *  does not queue a process that outranks the running one -- it NOMINATES
     *  it, leaving the ready lists empty on purpose so the switch happens at
     *  the top of the interpreter's loop.  Delay's timing process runs at
     *  priority 8 and every delay is awaited from a lower one, so every
     *  single delay took this path: the semaphore was signalled, the right
     *  process was chosen to run next, and this function looked at the empty
     *  ready lists and announced that the image was deadlocked.
     *
     *  Nothing more is needed here -- the nomination IS the answer, and
     *  returning lets check_process_switch act on it.
     *
     *  Except for whatever was taken on the way, which goes BACK on its
     *  ready list.  Bugs4 SCHED-1.  The two drains above can nominate, and
     *  the line after each of them used to take the highest-priority READY
     *  process regardless -- so one drain that did both left this function
     *  holding a process it then returned past and dropped.  One drain
     *  doing both is not exotic: an HttpClient's timed read waits on a
     *  Delay and on a socket at once, and a pass that delivered the timer's
     *  signal to Delay's priority-8 timing process -- nominated, because it
     *  outranks the process this worker was leaving -- and the socket's
     *  signal to the priority-4 process waiting on it -- queued, because it
     *  does not -- ended exactly this way.
     *
     *  What the dropped process became is worth naming, because it is
     *  invisible: off its ready list, its `taken' slot overwritten by the
     *  next take on this worker, and alive only through the removal's loan.
     *  A live process with a good context, at a runnable priority, on no
     *  list and in nobody's hands, that nothing will ever look at again.
     *  Nothing reported it and nothing could: it is the state a suspended
     *  process is in on purpose.  The image stopped the next time nothing
     *  else could run, which was usually much later and somewhere else, and
     *  in the run that found it the process dropped was the one running the
     *  whole test suite -- about two runs in a hundred and thirty of
     *  pharo-collections and pharo-weak, and the last of Bugs4's hangs.
     */
    if (new_process_waiting) {
        if (OM_is_present(next)) {
            SCHED_sleep(next);
            /*  The list holds it now; this releases the removal's loan.  */
            OM_decrease_ref(next);
        }
        return;
    }

    if (next == ST_NIL) {
        /*
         *  Said with the evidence, because this verdict has been wrong
         *  before -- a lost nomination looked exactly like this -- and the
         *  state that decides it is what a reader needs first.
         */
        int64_t remaining = SCHED_timer_remaining_ms();

        fprintf(stderr, "st2026: every process is blocked; nothing can run\n");
        /*
         *  With the numbers, not just the flags.  "timer pending 1" was
         *  true of a delay about to fire and of one three minutes out, and
         *  a reader could not tell which -- so the remaining milliseconds
         *  are here, and "no deadline" says plainly that the clock is not
         *  what anybody is waiting for.  The external-wait hook answers a
         *  count and not an identity; which socket it is comes from the
         *  process list below, where the waiter's own frames name it.
         */
        fprintf(stderr, "       timer pending %d (%s",
                SCHED_timer_pending(),
                remaining < 0 ? "no deadline armed" : "fires in ");
        if (remaining >= 0)
            fprintf(stderr, "%lld ms", (long long) remaining);
        fprintf(stderr, "), external waits %d, "
                        "async signals queued %d, %d of %u workers idle\n",
                external_wait_hook ? external_wait_hook() : 0,
                ST_load_relaxed(&async_count),
                ST_load_seq(&idle_workers), WORKER_count());
        ST_interp_dump_workers();
        /*
         *  And every process, not just the one each worker holds: when
         *  nothing can run, the process that explains it is one no worker
         *  is holding.
         */
        ST_interp_dump_processes();
        st_vm.blocked_verdict = 1;      /*  an exit status, not just a line (Bugs6 SCHED-5)  */
        st_vm.running = 0;
        return;
    }
    SCHED_transfer_to(next);
    /*  The nomination holds it now; this releases the loan from removal.  */
    OM_decrease_ref(next);
}

/*
 *  Join the scheduler with no process of one's own.
 *
 *  A worker started by `st2026 -serve' other than the first has nothing to
 *  run: the image's startup process belongs to worker 0, and everything
 *  else is forked later.  The parallel tests give such a worker a compiled
 *  `Semaphore new wait' to park in, but a run mode has no compiler to hand
 *  after an image is loaded.  So the worker declares itself idle directly:
 *  no active process, and DISOWNED, so that store_active_for_suspension,
 *  SCHED_resume's requeue and SCHED_check_process_switch's park all skip
 *  the process SCHED_active_process would otherwise fall back to -- the
 *  scheduler's shared field, which names whatever some other worker
 *  switched to last.  Then the ordinary wait: the ready lists, the idle
 *  loop, and a nomination the interpreter loop picks up at its first
 *  switch check before it fetches a bytecode.  Returns with a nomination
 *  pending, or with running cleared because the image stopped.
 */
void
SCHED_enter_idle(void)
{
    st_vm.active_process = ST_NIL;
    new_process          = ST_NIL;
    new_process_waiting  = 0;
    disowned             = 1;
    st_vm.running        = 1;
    if (my_hands())
        clear_hands(my_hands());
    SCHED_suspend_active();
}

/*
 *  A worker that took its first process by hand -- `-serve''s worker 0
 *  adopts the image's startup process before it runs a bytecode -- says
 *  so here, so that a terminate from another worker finds that process
 *  in somebody's hands and not free.
 */
void
SCHED_publish_active(void)
{
    st_hands   *h = my_hands();

    if (h && OM_is_present(st_vm.active_process)) {
        publish(&h->held, st_vm.active_process);
        publish_priority(h, st_vm.active_process);
    }
}

/*
 *  Resuming a higher-priority process preempts the active one; resuming a
 *  lower or equal one merely queues it.  Under the green scheduler this is
 *  the whole of the preemption rule.
 */
/*
 *  The process that will be running, which is not always the one that is.
 *
 *  A transfer only NOMINATES; the switch happens when the interpreter next
 *  reaches the top of its loop.  Until then activeProcess still names the
 *  process being left, and scheduling against it gets the wrong answer as
 *  soon as two things want to preempt before a single bytecode boundary --
 *  the second displaces a process that has already been displaced and puts
 *  it on a run queue a second time.
 *
 *  Moving the mouse does exactly that.  Every motion posts an X event and a
 *  Y event, each signalling the input semaphore, and both are drained in one
 *  pass before any bytecode runs.
 */
static st_oop
effective_active_process(void)
{
    return new_process_waiting ? new_process : SCHED_active_process();
}

/*
 *  Bugs08 SCHED-10.  A process made ready that does not outrank this
 *  worker's goes onto its ready list, and preemption used to stop there:
 *  no other worker was told, and workers look at the ready lists only
 *  when their own process waits, yields or ends.  With every worker busy
 *  it sat there behind whatever the others ran, lower priorities
 *  included -- a priority-4 process asleep 10 ms woke 2,970 ms late
 *  while another worker ran a priority-3 computation, in every run.  The
 *  Blue Book's rule is that a process runs before any of lower priority,
 *  and on several workers that means before the lowest-priority process
 *  any of them is running.
 *
 *  So the worker whose process has the lowest priority below the woken
 *  one's is asked to look (its row's `look'), and at its next bytecode
 *  boundary it puts its process back on its ready list and takes the
 *  highest, if that still outranks it (take_a_look).  Only on a wake --
 *  a resume or a signal -- since that is when a process becomes ready
 *  behind running work; a yield or a wait looks at the lists itself.
 *
 *  An idle worker does not excuse the ask (Bugs09 SCHED-1).  Nobody was
 *  asked while any worker was idle, on the ground that SCHED_sleep rings
 *  the idle workers' bell and an idle worker takes the process.  But the
 *  bell wakes ONE idle worker per wake, and the worker counts as idle
 *  until it has left its loop: two processes made ready at priority 5 --
 *  `s signal. s signal', a timing pass resuming two Delays, the I/O
 *  thread draining two sockets -- beside one idle worker and two running
 *  priority 3, and the idle worker took the first while the second sat
 *  on its list for the whole of a priority-3 run, 500 ms of 500, every
 *  run.  The worker asked re-checks the lists before it gives anything
 *  up (take_a_look), so when the idle worker got there first the ask
 *  costs one look and nothing more.
 *
 *  And not a worker inside a native call (Bugs10 SCHED-7).  It goes on
 *  publishing the priority of the process that made the call, so it was
 *  chosen like any other -- and it reaches no bytecode boundary, where a
 *  look is taken, until the call returns: a database query's length, a
 *  key derivation's.  The ask was spent on it and no other worker was
 *  asked, so the woken process waited for the call although a worker
 *  running a lower priority was interpreting beside it -- a priority-5
 *  process woken beside priority-4 loops and a priority-3 process in a
 *  3.4 s key derivation ran after 2,500 ms, when the waker itself
 *  stopped, where it ran at once beside a priority-3 loop.  A worker in a
 *  native call is passed over.  One that goes into a call between this
 *  scan and the raise below is caught by a second look at its flag
 *  after the raise, as SCHED_enter_native looks at the raise after
 *  setting the flag: each side writes, fences and reads the other's
 *  word, so at least one of the two sees the other, and whichever takes
 *  the raised flag back by exchange passes the ask on -- this side by
 *  scanning again, the other by asking for the highest ready process.
 */
static void
ask_a_lower_worker_to_look(int woken)
{
    st_hands   *mine = my_hands();
    unsigned    in_use = ST_load_relaxed(&hands_in_use);
    unsigned    tries;

    for (tries = 0; tries <= in_use; ++tries) {
        st_hands   *lowest = NULL;
        int         lowest_priority = woken;
        unsigned    i;

        for (i = 0; i < in_use; ++i) {
            st_hands   *h = &hands[i];
            int         priority;

            /*
             *  Not a worker already asked: it is about to look, and will
             *  take one process; a second made ready in the same instant
             *  -- two waiters of one signalAll -- goes to the next lowest.
             *  Nor one inside a native call, which cannot look (above).
             */
            if (h == mine || ST_load_relaxed(&h->look)
             || ST_load_acquire(&h->native))
                continue;
            priority = ST_load_relaxed(&h->priority);
            if (priority > 0 && priority < lowest_priority) {
                lowest          = h;
                lowest_priority = priority;
            }
        }
        /*
         *  An exchange, so that a flag already raised is not counted twice;
         *  and with release, so that the worker taking it back with acquire
         *  sees the process on its list.
         */
        if (!lowest || ST_exchange_acq_rel(&lowest->look, 1) != 0)
            return;
        ST_fetch_add_acq_rel(&look_count, 1);
        ST_fence_seq();
        if (!ST_load_relaxed(&lowest->native))
            return;
        /*
         *  It went into a call after the scan.  Whoever takes the flag
         *  back passes the ask on; if it was the worker, it has.
         */
        if (ST_exchange_acq_rel(&lowest->look, 0) == 0)
            return;
        ST_fetch_sub_acq_rel(&look_count, 1);
    }
}

/*
 *  Ask this worker to look at the ready lists at its next bytecode
 *  boundary, as a wake asks a lower one (above), and take the highest
 *  ready process if it outranks the one running.
 *
 *  For a process made the active one by hand, which no resume made ready
 *  and so nothing compared with what was waiting already: the driver's
 *  -eval process, at priority 4, over an image whose finalization process
 *  is ready at 5.  The expression ran first, and to its end when it never
 *  waited, while the finalization process had not run once -- and C learns
 *  the Semaphore it waits on only when it first drains, so become: could
 *  swap that Semaphore until then (Bugs08 OM-18; OM-9's refusal).  The
 *  Blue Book's rule is that a process runs before any of lower priority,
 *  and that includes a process the driver starts.
 */
void
SCHED_look_at_ready_lists(void)
{
    st_hands   *h = my_hands();

    if (h && ST_exchange_acq_rel(&h->look, 1) == 0)
        ST_fetch_add_acq_rel(&look_count, 1);
}

void
SCHED_resume(st_oop process)
{
    st_oop  active = effective_active_process();
    st_oop  active_priority;
    st_oop  new_priority;

    if (!OM_is_present(process))
        return;
    active_priority = OM_fetch_pointer(ST_PROCESS_PRIORITY, active);
    new_priority    = OM_fetch_pointer(ST_PROCESS_PRIORITY, process);
    if (!OM_is_int(active_priority) || !OM_is_int(new_priority)) {
        SCHED_sleep(process);
        return;
    }
    if (OM_int_value(new_priority) > OM_int_value(active_priority)) {
        /*
         *  The process being preempted goes onto its ready list, and from
         *  that moment any idle worker may take it and run it -- from its
         *  suspendedContext.  So a running one is parked FIRST: registers
         *  into the context, context into the process, and disowned so
         *  that the switch this nomination causes does not write over it
         *  again.  Chapter 29 sleeps the active process and switches later,
         *  which is fine when only one thread can run it; here the gap
         *  between the two was a running process on the ready list, and
         *  with twenty-four workers scanning that list every tenth of a
         *  millisecond it was taken inside the gap.
         *
         *  A nominee -- the active process as far as priority goes, but
         *  not yet running -- is parked already and on no list, and goes
         *  back on its list.  A disowned one is NOT requeued: this worker
         *  parked it and handed it on, so it is on the list it waits on,
         *  or it has finished.  Chapter 29 puts "the active process" back
         *  unconditionally, and on an idle worker that was one that had
         *  terminated -- the helper Processor yield forks, which ends
         *  itself with terminateActive.  Requeued, it was run again from
         *  where it had stopped: its block signalled its semaphore a
         *  second time, and when it fell off the bottom of the block it
         *  took the worker's whole run with it.
         */
        int     displaced = 0;

        if (new_process_waiting) {
            SCHED_sleep(active);
            displaced = 1;
        }  else if (!disowned) {
            store_active_for_suspension();
            SCHED_sleep(active);
            displaced = 1;
        }
        SCHED_transfer_to(process);
        /*
         *  And the process displaced is ready behind running work as much
         *  as one woken without outranking this worker's, so a lower worker
         *  is asked to look for it the same way (Bugs10 SCHED-1).  Only the
         *  woken process was ever offered: SCHED_sleep rings the idle
         *  workers' bell and nothing else, so with every worker busy the
         *  displaced one sat on its list for the whole of its preemptor's
         *  run, whatever the other workers were running -- a priority-5
         *  request handler that signalled a priority-6 process waited 500
         *  ms of the 500 that process ran, while the other worker ran a
         *  priority-3 loop, in every run.  The same for a nominee
         *  superseded by a higher wake before it ran.
         */
        if (displaced)
            ask_a_lower_worker_to_look((int) OM_int_value(active_priority));
    }  else  {
        /*  For the priority it was queued at, which a `priority:' from
         *  another worker can have changed since the read above (Bugs10
         *  SCHED-6).  */
        int     at = SCHED_sleep(process);

        if (at > 0)
            ask_a_lower_worker_to_look(at);
    }
}

void
SCHED_synchronous_signal(st_oop semaphore)
{
    st_mutex   *lock;
    st_oop      woken = ST_NIL;

    if (!OM_is_present(semaphore))
        return;
    /*
     *  And a Semaphore, whatever registered it (Bugs6 INTERP-2): this is
     *  the one consumer every registration primitive feeds, and the
     *  fields below are read and written in whatever arrives.
     */
    if (!SCHED_is_semaphore(semaphore))
        return;
    /*
     *  Under the semaphore's stripe lock, exactly as SCHED_primitive_signal
     *  is, because SCHED_primitive_wait is: a waiter reads the excess count
     *  and links itself under that lock, and a signal that runs between
     *  the read and the link without it sees an empty list, spends itself
     *  as an excess, and leaves the waiter linked for ever.  This is the
     *  path the timer's and the input's signals take, drained by whichever
     *  worker drains them, so the waiter it lost was the Delay timing
     *  process -- on TimingSemaphore, with the excess count at one and
     *  nobody ever coming to take it.  Every Delay in the image then
     *  waited behind it.  One worker never showed it, since the drain and
     *  the wait were then the same thread; sixteen and up hung within a
     *  second.  The resume happens outside the lock, as in the primitive:
     *  resuming can transfer, which polls a safepoint, and a lock held
     *  across a safepoint poll is the deadlock the stripe rule forbids.
     */
    lock = stripe_for(semaphore);
    stripe_lock(lock);
    if (!SCHED_is_empty_list(semaphore))
        woken = take_first_runnable(semaphore);
    /*
     *  Nobody to wake -- an empty list, or one holding only a process
     *  that is being detached, which its detacher will take off the list
     *  and which must not be handed this signal -- is an excess.
     */
    if (!OM_is_present(woken))
        remember_excess_signal(semaphore);
    stripe_unlock(lock);
    if (OM_is_present(woken)) {
        SCHED_resume(woken);
        OM_decrease_ref(woken);
    }
}

void
SCHED_signal_without_preempting(st_oop semaphore)
{
    st_mutex   *lock;
    st_oop      woken = ST_NIL;

    if (!OM_is_present(semaphore) || !SCHED_is_semaphore(semaphore))
        return;
    lock = stripe_for(semaphore);
    stripe_lock(lock);
    if (!SCHED_is_empty_list(semaphore))
        woken = take_first_runnable(semaphore);
    if (!OM_is_present(woken))
        remember_excess_signal(semaphore);
    stripe_unlock(lock);
    if (OM_is_present(woken)) {
        SCHED_sleep(woken);         /*  ready, and nothing switches  */
        OM_decrease_ref(woken);
    }
}

int
SCHED_asynchronous_signal(st_oop semaphore)
{
    if (!OM_is_present(semaphore))
        return 1;                       /*  nothing to deliver: not owed  */
    return async_enqueue(semaphore, 1);
}

/*
 *  Queue a signal, with the count the queue then holds on it: taken here
 *  when `take_count', or handed over by a caller that held one and no
 *  longer does -- the delay timer, which must not change a count itself
 *  (Bugs07 X-1).  Answers whether it was queued; a caller that offered
 *  its count still owns it when the answer is no.
 */
static int
async_enqueue(st_oop semaphore, int take_count)
{
    int queued = 0;

    async_lock_init();
    ST_mutex_lock(&async_lock);
    {
        int n = ST_load_relaxed(&async_count);

        if (n < ASYNC_QUEUE_MAX) {
            /*
             *  Counted, not merely rooted.  The queue has always been
             *  visited by the root walk, which is what a collection needs;
             *  what it did not have was a reference of its own, so between
             *  collections the only thing keeping a queued semaphore alive
             *  was whatever the CALLER still held (Bugs4 MEM-6).  The
             *  drain releases this again once the signal has been
             *  delivered.
             */
            if (take_count)
                OM_increase_ref(semaphore);
            async_queue[n] = semaphore;
            ST_store_release(&async_count, n + 1);
            queued = 1;
        }
        /*
         *  else drop rather than corrupt -- and SAY SO, because for the
         *  network a dropped signal is a request that never wakes.  The
         *  I/O thread keeps the socket armed and tries again.
         */
    }
    ST_mutex_unlock(&async_lock);
    /*
     *  An idle worker drains it.  The fence orders the count's store
     *  before the bell's listener count is read, against the idle loop's
     *  fence between counting itself in and reading the queue's count
     *  without the lock (see the bell).
     */
    if (queued) {
        ST_fence_seq();
        ring_the_bell(0);
    }
    return queued;
}

/*  The same, with the signature the network layer's hook wants.  */
int
SCHED_signal_token(uintptr_t token)
{
    return SCHED_asynchronous_signal((st_oop) token);
}

/*
 *  The finalization process's wake, refused because the queue was full.
 *
 *  The queue fills only while no worker reaches a bytecode boundary to
 *  drain it -- a collection's stop-the-world, during which the network
 *  I/O thread goes on posting a signal for every socket that becomes
 *  ready -- and the wake is posted the instant that collection's
 *  safepoint ends.  The network and the timer keep what they could not
 *  post and try again; the finalizer's wake was cleared before it was
 *  posted and its refusal ignored, so the finalization process slept on
 *  with entries in the mourn queue until some LATER collection mourned
 *  something new, and on a quiet heap that could be never, with the
 *  file handles, sockets and ODBC handles those entries finalize held
 *  until then (Bugs08 SCHED-12).  OM_mourn_wake keeps the debt now and
 *  calls this, and the next drain -- which is what empties the queue --
 *  pays it.  After the queue is emptied rather than before, and outside
 *  the queue's lock, which OM_mourn_wake's post takes.
 */
void
SCHED_mourn_wake_later(void)
{
    ST_store_release(&mourn_wake_owed, 1);
}

/*
 *  The queued semaphores, as roots.
 *
 *  Between a producer's enqueue and a worker's drain the queue holds a bare
 *  oop that nothing counts.  For the timer the Delay still holds its
 *  semaphore, and for input the image does; for a socket whose owner was
 *  dropped in the same instant, nothing might.  A collection in that
 *  window -- and the I/O thread enqueues during collections, having no
 *  idea one is running -- would then reclaim what the drain is about to
 *  signal.  So the root walk visits the queue.  Under the lock, which the
 *  producers hold only for a store.
 */
void
SCHED_visit_async_roots(om_visit_fn visit)
{
    int     i;

    /*  The held table's processes and holders (Bugs07 SCHED-1).  */
    visit_held(visit);
    async_lock_init();
    ST_mutex_lock(&async_lock);
    for (i = 0; i < ST_load_relaxed(&async_count); ++i)
        visit(async_queue[i]);
    ST_mutex_unlock(&async_lock);
    /*
     *  And the one the timer is carrying between the two, which belongs to
     *  neither the timer's slot nor the queue for the length of a delivery.
     *  Visited here rather than beside SCHED_timer_semaphore in
     *  provide_roots because it is the same kind of root as the queue --
     *  something in flight -- and because one entry point is easier to keep
     *  right than two.  Not under timer_lock: this runs at a safepoint,
     *  which parks every WORKER and not the timer thread, so the lock would
     *  buy nothing the release store has not already given.
     */
    visit((st_oop) ST_load_acquire(&timer_delivering_semaphore));
}

/*
 *  Turn signals posted by other threads into ready processes.
 *
 *  Called from the interpreter's loop and again from the scheduler's idle
 *  wait, because those are two different moments: the loop runs when a
 *  process is running, and the wait runs when none is.  A delay expiring
 *  is precisely the second case, so draining only in the first left the
 *  timer's signal sitting in the queue while the scheduler concluded that
 *  nothing could ever run.
 */
static void
drain_async_signals(void)
{
  again:
    if (ST_load_acquire(&async_count) > 0) {
        st_oop      pending[ASYNC_QUEUE_MAX];
        int         count;
        int         i;

        ST_mutex_lock(&async_lock);
        count = ST_load_relaxed(&async_count);
        for (i = 0; i < count; ++i)
            pending[i] = async_queue[i];
        /*
         *  In hand before out of the queue (Bugs11 SCHED-2; see
         *  async_in_hand): a reader that finds the queue empty, by an
         *  acquire that sees this store, then finds them here.
         */
        ST_fetch_add_acq_rel(&async_in_hand, count);
        ST_store_seq(&async_count, 0);
        ST_mutex_unlock(&async_lock);
        if (count > 0 && st_vm.idling)
            idle_stall();               /*  a test's stand-in; see there  */

        for (i = 0; i < count; ++i) {
            SCHED_synchronous_signal(pending[i]);
            /*
             *  The count SCHED_asynchronous_signal took.  Released after
             *  the signal and on a worker, where the queue is already
             *  emptied and no collection can fall between the two.
             */
            OM_decrease_ref(pending[i]);
            /*
             *  Landed: its waiter is on a ready list or in this worker's
             *  hands (`taken', `nominee'), and a signal with no waiter is
             *  a count on the Semaphore.  Out of hand after, with release,
             *  so that a reader seeing the lower count sees where it went.
             */
            ST_fetch_sub_acq_rel(&async_in_hand, 1);
        }
    }
    /*
     *  A finalization wake a full queue refused, posted again now that the
     *  queue is empty, and delivered by this same drain rather than left
     *  for the next one -- the idle wait's last look drains once and then
     *  decides whether anything can run (see SCHED_mourn_wake_later).
     */
    if (ST_load_relaxed(&mourn_wake_owed)
     && ST_exchange_acq_rel(&mourn_wake_owed, 0)) {
        OM_mourn_wake();
        goto again;
    }
}

void
SCHED_release_nomination(void)
{
    st_oop  process;

    if (!new_process_waiting)
        return;
    process             = new_process;
    new_process_waiting = 0;
    new_process         = ST_NIL;
    if (!OM_is_present(process))
        return;
    SCHED_sleep(process);
    /*  Ready behind running work, as a displaced process is in
     *  SCHED_resume (Bugs10 SCHED-1).  */
    {
        st_oop  priority = OM_fetch_pointer(ST_PROCESS_PRIORITY, process);

        if (OM_is_int(priority))
            ask_a_lower_worker_to_look((int) OM_int_value(priority));
    }
    OM_decrease_ref(process);           /*  the nomination's count  */
}

/*
 *  Whether a ready list above `priority' holds anything.  Read without
 *  the lock, as SCHED_primitive_yield reads them: what this decides is
 *  only whether to put this worker's process back and take the highest,
 *  and SCHED_wake_highest_priority takes it under the lock.
 */
static int
ready_above(intptr_t priority)
{
    st_oop      lists = ready_lists();
    uint32_t    i;

    if (!OM_is_present(lists) || priority < 0)
        return 0;
    for (i = OM_fetch_word_length(lists); i > (uint64_t) priority; --i) {
        st_oop  list = OM_fetch_pointer(i - 1, lists);

        if (is_list_shaped(list) && !SCHED_is_empty_list(list))
            return 1;
    }
    return 0;
}

/*
 *  The priority of the highest ready list that holds anything, or 0; read
 *  without the lock, as ready_above reads them.
 */
static intptr_t
highest_ready_priority(void)
{
    st_oop      lists = ready_lists();
    uint32_t    i;

    if (!OM_is_present(lists))
        return 0;
    for (i = OM_fetch_word_length(lists); i > 0; --i) {
        st_oop  list = OM_fetch_pointer(i - 1, lists);

        if (is_list_shaped(list) && !SCHED_is_empty_list(list))
            return (intptr_t) i;
    }
    return 0;
}

/*
 *  A stopper left word here (Bugs10 SCHED-11; see leave_word_to_stop):
 *  it gave up waiting in primitive 231 for this worker to reach a
 *  bytecode -- it was inside a native call, or longer than a scheduling
 *  instant -- and will name the process again in a millisecond.  The
 *  process is not to run on past here meanwhile, as it would not have
 *  had the stopper waited, so the worker waits for the name, polling the
 *  safepoint, and the caller then parks the process as it parks any
 *  named one.  Bounded, for a stopper that was itself stopped, or cannot
 *  get a worker to run on: the process then goes on, and is caught at a
 *  later bytecode if the stopper does come back.
 */
#define STOPPER_WAIT_NS     (20 * 1000000)

static void
wait_for_a_stopper(void)
{
    st_hands   *h = my_hands();
    st_oop      wanted;
    int64_t     until;

    if (!h || (st_oop) ST_load_relaxed(&h->stop_wanted) == ST_OOP_INVALID)
        return;
    wanted = (st_oop) ST_exchange_acq_rel(&h->stop_wanted,
                                          (uintptr_t) ST_OOP_INVALID);
    if (!((!disowned && wanted == SCHED_active_process())
       || (new_process_waiting && wanted == new_process)))
        return;
    until = ST_time_monotonic_ns() + STOPPER_WAIT_NS;
    while (!is_named(wanted) && !SCHED_stop_requested()
        && ST_time_monotonic_ns() < until) {
        WORKER_poll();
        ST_sleep_ns(20000);
    }
}

/*
 *  Another worker made ready a process that outranks this one's, and
 *  asked this worker to look (SCHED-10, ask_a_lower_worker_to_look): if
 *  a ready list above this process's priority still holds something --
 *  another worker may have taken it meanwhile -- this process goes back
 *  on its ready list and the highest is taken, as SCHED_primitive_yield
 *  does for its own priority.  Not with a switch already nominated, and
 *  not with this process already given up: the switch below runs either.
 */
static void
take_a_look(void)
{
    st_oop      active;
    st_oop      priority;

    if (!take_back_look())
        return;
    wait_for_a_stopper();
    /*
     *  A worker handed a switch of its own since it was asked passes the
     *  ask on, for the highest process ready (Bugs10 SCHED-1).  It used to
     *  drop it with its flag spent: it switched to its nominee, and the
     *  process the ask was made for was offered to nobody else, behind
     *  whatever the other workers ran.
     */
    if (new_process_waiting || disowned) {
        intptr_t    ready = highest_ready_priority();

        if (ready > 0)
            ask_a_lower_worker_to_look((int) ready);
        return;
    }
    active   = SCHED_active_process();
    priority = OM_is_object(active)
             ? OM_fetch_pointer(ST_PROCESS_PRIORITY, active) : ST_NIL;
    if (!OM_is_int(priority) || !ready_above(OM_int_value(priority)))
        return;
    store_active_for_suspension();
    SCHED_sleep(active);
    SCHED_suspend_active();
}

/*
 *  The running process's suspendedContext brought up to the frame its
 *  worker is in, as the worker parks for a safepoint or goes into a
 *  native call (Bugs10 SIDE-47).
 *
 *  The field is written when a process parks and read when a worker
 *  switches to it, and in between it went on naming the frame the process
 *  had last parked in, as the Blue Book leaves it: the running stack is
 *  the interpreter's registers.  A process that parked in a frame and then
 *  left it -- returned from it, which nils its sender and not its
 *  temporaries, or jumped past it, as an exception's return: does, which
 *  nils nothing -- held that frame through the field, and whatever the
 *  frame held, for as long as it ran without parking again, and every
 *  collection in that time found it alive.  Test_serve_faults' Bugs09
 *  OM-2 check found it in a full run beside other load, `(A B told )'.
 *  The first runaway's handler parked on a Semaphore in the handler
 *  block, whose argument is the exception, whose signal context is the
 *  frame of the add: that was refused, whose stack holds the runaway's
 *  collection; it went on with `e return: #A' and signalled the main
 *  process, and the main process, needing room for 2,000 Arrays it keeps,
 *  collected five times with the million entries alive and was told for
 *  what it had kept.  Alone the runaway's process ends a few bytecodes
 *  after that signal, before the main process's first collection; beside
 *  load the host can take its worker off its core in between.  Kept
 *  running on purpose for three seconds after its handler, the runaway
 *  answered `(A B told )' in every run, and the collector's walk found
 *  1,009,561 objects through that one field at each of the twelve
 *  collections after the second runaway was told; a server's loop that
 *  carries on once an error is answered would hold them for good.
 *
 *  The frame the worker is in is the one the field would name were the
 *  process to park there, and the snapshot writes the same (primitive
 *  97).  Only for a process this worker owns: one it has disowned is
 *  parked already, by its own wait, or ended, and nil is the mark of a
 *  process terminated, which SCHED_end_active writes after disowning.
 */
void
SCHED_note_running_context(void)
{
    st_oop  process = st_vm.active_process;
    st_oop  context = st_vm.active_context;

    if (disowned || !OM_is_object(process) || !OM_is_object(context)
     || OM_fetch_word_length(process) <= ST_PROCESS_SUSPENDED_CONTEXT
     || (OM_fetch_class(context) != ST_CLASS_METHOD_CONTEXT
      && OM_fetch_class(context) != ST_CLASS_BLOCK_CONTEXT))
        return;
    if (OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT, process) != context)
        OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT, process, context);
}

/*
 *  Bugs10 SCHED-7: a worker inside a native call reaches no bytecode
 *  boundary, so it can take no look, and a wake asking it was an ask
 *  spent on nobody (see ask_a_lower_worker_to_look).  Its row says so for
 *  the length of the call.  Called by WORKER_enter_native before the
 *  worker parks, while it may still read the object memory.
 *
 *  An ask that reached it before the flag did -- raised while it was on
 *  its way into the call -- is taken back and passed on to the next
 *  worker down, for the highest process ready, as take_a_look passes on
 *  an ask it cannot act on.  The fence pairs with the asker's: flag
 *  written then raise read here, raise written then flag read there.
 */
void
SCHED_enter_native(void)
{
    st_hands   *h = my_hands();

    if (!h)
        return;
    ST_store_release(&h->native, 1);
    ST_fence_seq();
    if (take_back_look()) {
        intptr_t    ready = highest_ready_priority();

        if (ready > 0)
            ask_a_lower_worker_to_look((int) ready);
    }
}

/*
 *  Back from the call, and asked about nothing while it lasted: whatever
 *  was made ready meanwhile was offered to the other workers, and when
 *  every one of them ran a higher priority it was offered to none.  So
 *  the worker looks at its next bytecode boundary if a ready list above
 *  its own process's priority holds anything, as it would have looked
 *  had it been asked.  Called by WORKER_leave_native once the worker is
 *  back in the object memory.  Not for an idle worker, whose sleeps are
 *  native regions too (idle_wait) and whose process is given up: it
 *  takes the highest ready process when it wakes, asked or not.
 */
void
SCHED_leave_native(void)
{
    st_hands   *h = my_hands();
    st_oop      active;
    st_oop      priority;

    if (!h)
        return;
    ST_store_release(&h->native, 0);
    /*  Word from a stopper whose look went to the call's way in, passed
     *  on there: look again, to wait for it (Bugs10 SCHED-11).  */
    if ((st_oop) ST_load_acquire(&h->stop_wanted) != ST_OOP_INVALID)
        SCHED_look_at_ready_lists();
    if (disowned || new_process_waiting)
        return;
    active   = SCHED_active_process();
    priority = OM_is_object(active)
             ? OM_fetch_pointer(ST_PROCESS_PRIORITY, active) : ST_NIL;
    if (OM_is_int(priority) && ready_above(OM_int_value(priority)))
        SCHED_look_at_ready_lists();
}

/*
 *  A worker's row says what it ran until the switch below publishes what
 *  it runs now, and the process was taken off its ready list before that
 *  -- when the process it ran waited, yielded or ended -- so a process
 *  made ready in between was compared by SCHED-10's scan with the row as
 *  it stood: the priority of the process just left (Bugs10 SIDE-47).
 *  Test_serve_faults' Bugs10 SCHED-2 check found it in a full run beside
 *  other load, `late (1000 0 0 )': its priority-4 waiter waited on its
 *  Semaphore and the worker took the loop lowered to 2 off its list, the
 *  main process's signal 50 ms later made the waiter ready and found that
 *  worker publishing the waiter's own 4 -- nobody below it -- and the
 *  worker then published 2 and ran the loop, with the waiter ready behind
 *  it for the whole of the 1,000 ms the probe allowed.  A window of a few
 *  instructions, unless the host takes the worker off its core inside it,
 *  and under load it does.  So, the row written, the lists are read
 *  again, behind a full fence, as follow_a_running_priority reads them
 *  after a lowering: a process made ready after this read finds the new
 *  row and asks by the ordinary scan, and one made ready before it is
 *  found here, and this worker looks at its next bytecode boundary.  A
 *  few loads per switch, and the flag only when something outranks what
 *  it switched to.
 */
static void
look_again_after_publishing(st_hands *h, st_oop process)
{
    st_oop  priority;

    ST_fence_seq();
    priority = OM_is_present(process)
             ? OM_fetch_pointer(ST_PROCESS_PRIORITY, process) : ST_NIL;
    if (OM_is_int(priority) && ready_above(OM_int_value(priority))
     && ST_exchange_acq_rel(&h->look, 1) == 0)
        ST_fetch_add_acq_rel(&look_count, 1);
}

void
SCHED_check_process_switch(void)
{
    /*
     *  A stop asked for from outside ends this worker's run here, at a
     *  bytecode boundary, where its registers are consistent.  One relaxed
     *  load beside the one the drain already does.
     */
    if (SCHED_stop_requested()) {
        st_vm.running = 0;
        return;
    }
    /*
     *  Drain into a local copy and signal outside the lock.  Signalling
     *  can resume a process, which can transfer, which polls a safepoint --
     *  and holding a lock across a safepoint poll is the deadlock the
     *  stripe-lock rule above exists to forbid.  The same reasoning
     *  applies here and to every lock this system will ever add.
     */
    /*
     *  A run that has ended -- its process returned off the bottom -- must
     *  neither drain nor switch.  The check runs at the top of the cycle,
     *  before the loop looks at `running', so on the cycle after the return
     *  it used to drain the queue, wake the Delay timing process, nominate
     *  it here because its priority is higher, and switch onto it; the loop
     *  then broke and the worker went home with the timing process as its
     *  active process, on no list, run by nobody.  Every Delay after that
     *  waited for ever, with the timer disarmed and nothing to re-arm it.
     *  The parallel REST gate found it: its drivers return when the count
     *  is reached, and the wake that raced the last return lost the timer
     *  for the next phase.  The queue is left for a worker that is still
     *  running, and ST_interp_run hands a nominee already held back to its
     *  ready list on the way out.
     */
    if (!st_vm.running)
        return;
    drain_async_signals();

    /*
     *  The rare cases, behind one test: some worker has been asked to
     *  look at the ready lists (take_a_look, first), a snapshot has
     *  frozen the scheduler, or some worker is detaching a process (see
     *  the two tables above).  A process this worker is executing and
     *  must not run is parked onto its ready list exactly as Processor
     *  yield parks one; a nominee it must not switch to goes back to its
     *  ready list.  Then, holding nothing runnable, the worker goes to
     *  find something else -- and looks again at what it finds, since
     *  during a freeze nothing it finds may be run either, and the idle
     *  loop is where a frozen worker waits.  The look comes before that
     *  loop so that what it takes is checked by it like anything else.
     */
    if (attention_wanted()) {
        take_a_look();
        if (!st_vm.running)
            return;
        for (;;) {
            if (new_process_waiting && must_not_run(new_process))
                SCHED_release_nomination();
            if (!disowned && must_not_run(SCHED_active_process())) {
                st_oop  active = SCHED_active_process();

                store_active_for_suspension();
                SCHED_sleep(active);
            }
            if (new_process_waiting || !disowned)
                break;
            SCHED_suspend_active();
            if (!st_vm.running)
                return;
        }
    }

    for (;;) {
        st_oop  incoming;

        if (!new_process_waiting)
            return;
        new_process_waiting = 0;

        /*
         *  Park the running process's context in its Process object, then
         *  make the incoming one's context active.  Everything the old
         *  process needs to resume is in that one pointer.
         */
        /*
         *  Unless this worker has already parked and handed the process on.
         *  Parking again would write this thread's stale context over
         *  whatever progress the worker that took it has since made -- and
         *  so would storing the registers alone, since they are stored INTO
         *  the context, which the worker that took the process is
         *  executing.  Both stores are skipped, not just the second.
         */
        if (!disowned) {
            ST_store_active_context();
            ST_remember_depth(SCHED_active_process());
            OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT,
                             SCHED_active_process(), st_vm.active_context);
        }

        /*
         *  A nominee whose suspendedContext is not a context is never
         *  run.  Bugs3 B3: nil is the mark of a terminated process, and
         *  a terminated process can still arrive here -- taken off a
         *  semaphore by a signal that raced its terminate, or resumed by
         *  an image written before primitive 87 learnt to refuse it --
         *  and switching to it stopped the worker's whole run, and under
         *  -serve the whole image, on `asked to run an object that is not
         *  a context'.  Dropped instead: the nomination's count is
         *  released, the process stays terminated, and this worker either
         *  carries on with the process it never stopped running or, if it
         *  had parked that one already, looks for another.  Anything
         *  else in the field is a process somebody has broken, which is
         *  reported, once, and dropped the same way.
         *
         *  Read ONCE, here, and run below without a second look -- which
         *  is the second half of Bugs4 MEM-1.  The park above used to come
         *  after this test and the switch used to fetch the field again at
         *  the bottom, so what the guard approved and what the interpreter
         *  was handed were two reads of a field another worker can write.
         *  A terminate landing between them gave set_active_context a nil,
         *  and its fail-safe stops the image rather than a process: the
         *  guard's promise was kept for a value that was no longer the one
         *  being run.  Reading after the park also settles a switch to the
         *  process this worker is already running, if one is ever built --
         *  the park writes the field and this reads back what it wrote.
         */
        incoming = OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT, new_process);
        if (!OM_is_object(incoming)
         || (OM_fetch_class(incoming) != ST_CLASS_METHOD_CONTEXT
          && OM_fetch_class(incoming) != ST_CLASS_BLOCK_CONTEXT)) {
            st_oop  dead = new_process;

            if (incoming != ST_NIL)
                fprintf(stderr, "st2026: a process whose suspended context is "
                                "not a context was scheduled; it is dropped\n");
            new_process = ST_NIL;
            land(dead);
            OM_decrease_ref(dead);
            if (!disowned)
                return;
            SCHED_suspend_active();
            if (!st_vm.running)
                return;
            continue;
        }
        disowned = 0;
        /*
         *  The image's field as well as this worker's, because a snapshot
         *  carries the field and the image's own reflection reads it.
         *  With several workers running processes it holds whichever
         *  switched last, which is the honest answer to a question that no
         *  longer has one -- and is why Processor>>activeProcess becomes a
         *  primitive that asks the calling worker instead.
         */
        /*
         *  A running process is held by its worker, and the count says so.
         *
         *  This used to release the nomination's count here, once the
         *  process was active, on the strength of the field above: the
         *  image's activeProcess variable holds one count, and with one
         *  worker it always held the running process.  With N workers it
         *  holds whichever switched last, and every other running process
         *  -- on no list, since it is running -- had a count of zero.  The
         *  next switch on any worker stored over the field, the count of
         *  the process it had held went from one to nothing, and a process
         *  that was executing on some core was freed and its slot handed
         *  out: the Delay timing process came back as a MethodContext,
         *  with the semaphore it waited on pointing at it.  The
         *  nomination's count is now kept as the active count for as long
         *  as the process is active here, and the process that was active
         *  gives its own up.  That is also what the collector counts when
         *  it visits each worker's active process, so the two agree.
         */
        {
            st_oop      was = st_vm.active_process;
            st_hands   *h = my_hands();

            st_vm.active_process = new_process;
            /*  Into `held' before out of `nominee', for the same reader. */
            if (h) {
                publish(&h->held, new_process);
                publish_priority(h, new_process);
                publish(&h->nominee, ST_OOP_INVALID);
                look_again_after_publishing(h, new_process);
            }
            new_process = ST_NIL;
            /*
             *  One slot, written by every worker on every switch:
             *  exchanged, not stored, so the process this evicts is
             *  released once and by one worker.  See OM_exchange_pointer.
             *  Into a scheduler with the field (Bugs11 SIDE-14; see
             *  scheduler_with_fields).
             */
            SCHED_set_image_active_process(st_vm.active_process);
            /*  The context the guard above approved, not another look;
             *  its depth from the memo when it holds (Bugs09 INTERP-7). */
            ST_switch_to_context(incoming);
            OM_decrease_ref(was);
        }
        return;
    }
}

/*
 *  ----------  What Smalltalk used to do to the ready lists itself  --------
 *
 *  ProcessorScheduler>>remove:ifAbsent: and >>suspendFirstAt:ifNone: walked
 *  quiescentProcessLists from Smalltalk, field by field, with no lock and
 *  no idea that another worker might be walking the same chain.  These two
 *  do the same jobs inside the VM, under the ready lock that every other
 *  list operation takes.
 *
 *  That closes a hole, and it also unblocks something: while those methods
 *  read the array directly, the ready lists cannot be split per worker,
 *  because a split array is not the array they are reading.  Asking the VM
 *  instead means the VM can keep the processes wherever it likes.
 */

/*
 *  Unlink a process from the middle of a list.
 *
 *  Chapter 29 has no such operation -- 1983 only ever took from the head --
 *  so the walk is here.  Answers 1 if it was found and removed.
 */
static int
remove_link_from_list(st_oop link, st_oop list)
{
    st_oop  previous = ST_NIL;
    st_oop  current;

    /*
     *  The process taken off is a whole Process, since its myList is
     *  cleared; every link walked to reach it has a nextLink, since that
     *  is read, and the one before it is written (Bugs08 OM-12).  The walk
     *  read field 0 of whatever the chain held -- a 0-field Object, an
     *  empty Array, a String -- and wrote it back through the link before:
     *  a chain that has no nextLink to follow ends the walk, the process
     *  is not found on it, and nothing past a body is read or written.  A
     *  Link in the chain is walked past, as it always was: field 0 is all
     *  the walk touches in it.
     */
    if (!is_process_link(link) || !is_list_shaped(list))
        return 0;
    current = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
    while (OM_is_present(current) && current != link
        && OM_pointer_bit(current)
        && OM_fetch_word_length(current) > ST_LINK_NEXT) {
        previous = current;
        current  = OM_fetch_pointer(ST_LINK_NEXT, current);
    }
    if (current != link)
        return 0;
    {
        st_oop  next = OM_fetch_pointer(ST_LINK_NEXT, link);
        st_oop  last = OM_fetch_pointer(ST_LIST_LAST_LINK, list);

        /*
         *  The link is counted up first and released by the caller, and
         *  its own pointers are cleared before the list lets go -- the
         *  same discipline removeFirstLink follows, and for the same
         *  reason: the list may hold the only reference, and a store into
         *  a body that has just been released lands in freed memory.
         */
        OM_increase_ref(link);
        /*
         *  The same order as SCHED_remove_first_link, for the same reason:
         *  whoever comes before takes hold of `next' before this link lets
         *  go of it, or a link in the middle of the list loses its only
         *  reference.
         */
        if (OM_is_present(previous))
            OM_store_pointer(ST_LINK_NEXT, previous, next);
        else
            OM_store_pointer(ST_LIST_FIRST_LINK, list, next);
        if (link == last)
            OM_store_pointer(ST_LIST_LAST_LINK, list,
                             OM_is_present(previous) ? previous : ST_NIL);
        OM_store_pointer(ST_LINK_NEXT, link, ST_NIL);
        OM_store_pointer(ST_PROCESS_MY_LIST, link, ST_NIL);
        OM_decrease_ref(link);
    }
    return 1;
}

/*
 *  Whether the list is one of the scheduler's ready lists -- any of them,
 *  by identity (Bugs6 SCHED-3).  It used to be decided from the process's
 *  CURRENT priority: `p priority: 5' on a process sitting on list 3 (1983's
 *  priority: stores the field and moves nothing) made primDetach: and
 *  removeReadyProcess: compute list 5, find myList was not it, and take
 *  the process for one waiting on a Semaphore -- suspend refused it,
 *  terminate unlinked it from a ready list under a stripe lock instead of
 *  the ready lock, and a terminate inside an unwind block put it back
 *  into "the same wait" by sending wait to a LinkedList.
 *
 *  Whether Processor is a scheduler yet is asked first (found by ASAN
 *  after Bugs07 KERNB-1).  KERNB-1's fix made become:'s pin test ask this
 *  of a list, and become: runs during the bootstrap -- install_pools sends
 *  it -- before Processor's association holds a ProcessorScheduler: its
 *  value is still nil, an object with no fields, and "nil's field 0" was
 *  read from the next allocation.  Under ASAN every bootstrap stopped
 *  there; without it the answer rested on whatever that word held.  The
 *  test this made is ready_lists's now, which every reader of the lists
 *  asks (Bugs11 SIDE-14).
 */
static int
is_ready_list(st_oop list)
{
    st_oop      lists;
    uint32_t    n;
    uint32_t    i;

    if (!OM_is_present(list))
        return 0;
    lists = ready_lists();
    if (lists == ST_NIL)
        return 0;
    n = OM_fetch_word_length(lists);
    for (i = 0; i < n; ++i)
        if (OM_fetch_pointer(i, lists) == list)
            return 1;
    return 0;
}

/*
 *  The ready list a process of this priority waits on, or nil -- nil too
 *  where the Array holds something with no firstLink and lastLink to read
 *  (Bugs11 SIDE-14): SCHED_first_ready_process_at read field 0 of
 *  whatever it held, past the body of nil or of an object with no fields.
 */
static st_oop
ready_list_at(st_int priority)
{
    st_oop  lists = ready_lists();
    st_oop  list;

    if (!OM_is_present(lists) || priority < 1
     || (uint64_t) priority > OM_fetch_word_length(lists))
        return ST_NIL;                  /*  whole, not narrowed: INTERP-1  */
    list = OM_fetch_pointer((uint32_t) priority - 1, lists);
    return is_list_shaped(list) ? list : ST_NIL;
}

/*
 *  Bugs08 SCHED-13.  Called with the list's lock held, once
 *  remove_link_from_list has not found the process on the list its myList
 *  names.  If myList still names that list, the process is on no chain
 *  anybody can walk to: the list's links were rewritten from the image --
 *  `s instVarAt: 1 put: nil' on the Semaphore it waits on, or the same on
 *  a ready list -- and a signal, a yield or a detach that starts from
 *  firstLink never reaches it again.  Nothing will ever change that, so
 *  the detach that asked used to read the same myList, take the same
 *  lock, fail the same walk and start again, for ever: `p terminate' of
 *  such a waiter spun in C, its worker gone for good and with it every
 *  collection the others waited on.  The process is taken to be on no
 *  list -- what it is, as far as anybody can find -- and the caller goes
 *  on to the hands, where a parked process on no list is "nowhere".  The
 *  list keeps whatever its own fields say; its lastLink may still name
 *  the process, and the next link added to an empty list writes both
 *  ends.  Said once, like the refusals in SCHED_add_last_link: what made
 *  the list lose the process was a bug or a reflective write elsewhere.
 *  Answers 1 when myList was cleared.
 */
static int
forget_a_list_that_lost_it(st_oop process, st_oop list)
{
    static int  told;

    if (OM_fetch_pointer(ST_PROCESS_MY_LIST, process) != list)
        return 0;               /*  it moved: the caller reads it again  */
    OM_store_pointer(ST_PROCESS_MY_LIST, process, ST_NIL);
    if (!told++)
        fprintf(stderr, "st2026: a process was stopped while on a list "
                        "whose links no longer reach it; it is taken as "
                        "on none\n");
    return 1;
}

/*
 *  Take a process off the ready list it is on.  With `forget_if_lost',
 *  for the detach primitive, a process its ready list no longer reaches
 *  is taken off too, by clearing its myList (Bugs08 SCHED-13), and 0 is
 *  answered as for one that moved; primitive 252 leaves such a process as
 *  it is and answers false, as it always has.
 */
static int
remove_ready_process(st_oop process, int forget_if_lost)
{
    st_oop  priority;
    st_oop  list;
    int     removed;

    if (!OM_is_present(process) || !OM_pointer_bit(process)
     || OM_fetch_word_length(process) <= ST_PROCESS_MY_LIST)
        return 0;
    /*
     *  The detach does not ask the priority either: the list is known by
     *  identity, and a ready process whose priority field had been written
     *  over with something not an integer was answered 0 here every time,
     *  which the detach read as "it moved" and asked again, for ever --
     *  the same spin as a list that lost it (Bugs08 SCHED-13).
     */
    priority = OM_fetch_pointer(ST_PROCESS_PRIORITY, process);
    if (!OM_is_int(priority) && !forget_if_lost)
        return 0;

    ready_lock_init();
    ST_mutex_lock(&ready_lock);
    list = OM_fetch_pointer(ST_PROCESS_MY_LIST, process);
    /*
     *  Only a ready list -- the one it is on, whichever that is -- which
     *  is what the 1983 method meant: a process waiting on a SEMAPHORE is
     *  not "waiting for the processor", and quietly taking it off the
     *  semaphore's list would lose the signal it is waiting for.  Which
     *  list is asked of the list and not of the priority field, since the
     *  two disagree once priority: has been sent (Bugs6 SCHED-3).
     */
    removed = is_ready_list(list) && remove_link_from_list(process, list);
    if (!removed && forget_if_lost && is_ready_list(list))
        (void) forget_a_list_that_lost_it(process, list);
    ST_mutex_unlock(&ready_lock);
    (void) priority;
    return removed;
}

int
SCHED_remove_ready_process(st_oop process)
{
    return remove_ready_process(process, 0);
}

/*
 *  The priority of `process' has just gone from `was' to `now'; if some
 *  worker is executing it, that worker's row says so, and when it went
 *  down the worker looks at the ready lists at its next bytecode boundary
 *  (Bugs10 SCHED-2).
 *
 *  The row used to follow only a process that changed its OWN priority:
 *  the caller's row was the only one looked at.  `p priority: 2' for a
 *  process another worker was executing stored the field and left that
 *  worker publishing 5 until its next switch -- for a computation that
 *  never waits, until it ended -- so SCHED-10's scan, which reads the
 *  rows, never found a worker below a priority-4 wake, and the woken
 *  process waited behind the demoted loop for the whole of a 1,000 ms
 *  probe, three runs of three.  Every worker's row is looked at now, as
 *  in_anyones_hands looks.  Both directions: a raise left unpublished
 *  makes the scan ask this worker for a wake it outranks, and the worker
 *  really below the wake is passed over.
 *
 *  And a lowering looks at the ready lists, whoever made it, its own
 *  process included.  The Blue Book's rule is that a process runs before
 *  any of lower priority; a process made ready while every worker ran
 *  its priority or higher was rightly left waiting then, and when one of
 *  those workers' processes drops beneath it, it runs now -- not when
 *  that process next waits, yields or ends, which for a loop demoted
 *  into background work (`Processor activeProcess priority: Processor
 *  userBackgroundPriority') is when it finishes.  Nothing looked before:
 *  a priority-4 process ready beside a loop lowered from 5 to 2 waited
 *  1,000 ms of 1,000, by its own hand or another's.  The look is raised
 *  only when a list above the new priority holds something -- read
 *  after the row is written, so that a process made ready after the read
 *  finds the new row and asks by the ordinary scan -- since
 *  Delay>>wait's holdingAccessProtect: lowers its caller back from the
 *  timing priority on every wait, and the flag costs every worker the
 *  slow path of attention_wanted until it is taken back.
 *
 *  A worker that switches away from `process' between the read of `held'
 *  and the write of the row publishes its new process's priority after
 *  writing `held' (SCHED_check_process_switch); `held' is read again
 *  after the write, with a full fence between, and the row is put right
 *  if the process has gone, so the two writes cannot cross the wrong
 *  way.  Reading the field of the process another worker now holds is
 *  safe: a collection wants every worker at a safepoint, this one
 *  included, and so frees nothing while this primitive runs.
 */
static void
follow_a_running_priority(st_oop process, st_int was, st_int now)
{
    unsigned    in_use = ST_load_relaxed(&hands_in_use);
    unsigned    i;

    for (i = 0; i < in_use; ++i) {
        st_hands   *h = &hands[i];
        st_oop      held;

        if ((st_oop) ST_load_acquire(&h->held) != process)
            continue;
        publish_priority(h, process);
        ST_fence_seq();
        held = (st_oop) ST_load_acquire(&h->held);
        if (held != process) {
            publish_priority(h, held);
            return;
        }
        if (now < was && ready_above(now)
         && ST_exchange_acq_rel(&h->look, 1) == 0)
            ST_fetch_add_acq_rel(&look_count, 1);
        return;
    }
}

/*
 *  237: Process>>primPriority: anInteger -- store the priority, and if the
 *  receiver is waiting for the processor move it to the ready list of its
 *  new priority, under the ready lock, as one step (Bugs6 SCHED-3).
 *
 *  And Process>>primPriority: anInteger floor: aFloor, the same store
 *  made only if it does not take the receiver from aFloor or above to
 *  below it, answering the priority it replaced, or false when it was
 *  refused (Bugs11 SCHED-1).  The timer queue's lock must never be held
 *  below the timing priority, and Delay class>>holdingAccessProtect:
 *  raises its caller to it for that; but `p priority: 3' from a
 *  supervisor stored the field whatever p was doing, and a p lowered
 *  inside the section -- holding AccessProtect, or waiting for it, or
 *  handed it -- sat at the back of the priority-3 list with every
 *  worker busy above it, and no Delay in the image fired again (4 runs
 *  of 6, a 1 ms sleeper lowered from 5 to 3 beside two priority-4 loops
 *  on 3 workers).  Process>>priority: sends this form, with the timing
 *  priority as the floor, for any process but the sender's own; the
 *  section raises its caller with it and keeps what it answers as the
 *  priority to go back to.  The test and the store are one step under
 *  the ready lock, as every store of the field is, so they cannot cross
 *  the section's own raise: a store before the raise is what the raise
 *  answers and the section puts back when it ends, and one after it
 *  finds the process at the floor and is refused, and priority: waits
 *  for the section to end.  Only a lowering across the floor is
 *  refused: a raise, a change above it, and anything for a process
 *  below it are stored as before.
 *
 *  1983 stored the field and left the process where it was, and Pharo
 *  re-queues; here the two have to agree, because every reader of the
 *  lists has been taught to trust the list over the field.  Published in
 *  this worker's `taken' slot across the move, as take_first_runnable
 *  publishes what it takes: a detacher that read myList between the
 *  unlink and the link would otherwise find a process on no list and in
 *  nobody's hands, and conclude.  A process waiting on a Semaphore, or
 *  running, or parked, only has its field stored, which is where 1983
 *  left it too: it goes onto the right list the next time it is queued.
 */
int
SCHED_primitive_set_priority(uint32_t argc)
{
    st_oop  lowest;
    st_oop  priority;
    st_oop  process;
    st_oop  list;
    st_oop  target;
    st_oop  was;
    int     requeued = 0;

    if (argc != 1 && argc != 2)
        return 0;
    lowest   = argc == 2 ? ST_stack_value(0) : ST_NIL;
    priority = ST_stack_value(argc - 1);
    process  = ST_stack_value(argc);
    if (!OM_is_object(process) || !OM_pointer_bit(process)
     || OM_fetch_word_length(process) <= ST_PROCESS_MY_LIST)
        return 0;
    if (!OM_is_int(priority))
        return 0;
    if (argc == 2 && !OM_is_int(lowest))
        return 0;
    target = ready_list_at(OM_int_value(priority));
    if (!OM_is_present(target))
        return 0;               /*  out of range: the fallback raises  */
    ready_lock_init();
    ST_mutex_lock(&ready_lock);
    was  = OM_fetch_pointer(ST_PROCESS_PRIORITY, process);
    if (argc == 2 && OM_int_value(priority) < OM_int_value(lowest)
     && OM_is_int(was) && OM_int_value(was) >= OM_int_value(lowest)) {
        ST_mutex_unlock(&ready_lock);
        ST_pop_n(3);
        ST_push(ST_FALSE);      /*  refused: see above  */
        return 1;
    }
    list = OM_fetch_pointer(ST_PROCESS_MY_LIST, process);
    if (is_ready_list(list) && list != target) {
        st_hands   *h = my_hands();

        if (h)
            publish(&h->taken, process);
        if (remove_link_from_list(process, list)) {
            OM_store_pointer(ST_PROCESS_PRIORITY, process, priority);
            SCHED_add_last_link(process, target);
            requeued = OM_fetch_pointer(ST_PROCESS_MY_LIST, process) == target;
        }
        if (h)
            publish(&h->taken, ST_OOP_INVALID);
    } else
        OM_store_pointer(ST_PROCESS_PRIORITY, process, priority);
    ST_mutex_unlock(&ready_lock);
    if (requeued)
        ring_the_bell(0);               /*  see SCHED_sleep  */
    /*
     *  A running process that changes its priority -- its own, `Processor
     *  activeProcess priority: Processor userBackgroundPriority', the
     *  usual way into background work, or another's, a supervisor
     *  demoting a long computation -- says so in the row of the worker
     *  running it, and a lowered one has that worker look at the ready
     *  lists (Bugs10 SCHED-2).  See follow_a_running_priority.
     */
    follow_a_running_priority(process, OM_is_int(was) ? OM_int_value(was) : 0,
                              OM_int_value(priority));
    /*
     *  And a READY process moved to a list that outranks what some busy
     *  worker runs asks that worker to make way, as a wake does (Bugs08
     *  SCHED-14).  SCHED-10 taught SCHED_resume to ask and left this path:
     *  `q priority: 5' on a process waiting at priority 2, while one
     *  worker ran a priority-3 loop and this one a priority-4 loop, left q
     *  on its new list until a loop ended, 1.3 s later in the test, where
     *  a wake at priority 5 ran at once.  Not this worker: like
     *  SCHED_resume's ask, it is the others that are asked, and the one
     *  that changed the priority goes on as 1983's priority: did.
     */
    if (requeued)
        ask_a_lower_worker_to_look((int) OM_int_value(priority));
    if (argc == 2) {
        ST_pop_n(3);
        ST_push(was);           /*  the priority replaced  */
    } else
        ST_pop_n(1);            /*  answers the receiver  */
    return 1;
}

st_oop
SCHED_first_ready_process_at(st_int priority)
{
    st_oop  list;
    st_oop  first = ST_NIL;

    ready_lock_init();
    ST_mutex_lock(&ready_lock);
    list = ready_list_at(priority);
    if (OM_is_present(list))
        first = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
    ST_mutex_unlock(&ready_lock);
    return first;
}

/*  ----------  Primitives 85 to 88  ----------  */

/*
 *  A Semaphore, or an instance of a subclass of one.
 *
 *  The layout is inherited -- firstLink, lastLink, excessSignals come first
 *  whatever a subclass adds after them -- and the primitives read and link
 *  exactly those fields, so a subclass is as good a receiver as the class.
 *  They used to ask for the exact class, and 1983's fallback bodies are
 *  `self primitiveFailed', so `Semaphore subclass: #X' gave instances whose
 *  first signal was 'a primitive has failed' (Bugs6 SCHED-4).  Pharo's
 *  Mutex and plenty of libraries subclass Semaphore.
 */
int
SCHED_is_semaphore(st_oop object)
{
    st_oop  cls;

    if (!OM_is_object(object))
        return 0;
    cls = OM_fetch_class(object);
    /*
     *  Up the chain while there is one: the walk ends at nil, which is a
     *  pointer object with no fields, and reading its superclass field
     *  read past the smallest object in the image (ASAN, after Bugs6
     *  SCHED-4 first wrote this with OM_is_object alone).
     */
    while (OM_is_present(cls) && OM_pointer_bit(cls)
        && OM_fetch_word_length(cls) > ST_CLASS_SUPERCLASS) {
        if (cls == ST_CLASS_SEMAPHORE)
            return 1;
        cls = OM_fetch_pointer(ST_CLASS_SUPERCLASS, cls);
    }
    return 0;
}

int
SCHED_primitive_signal(void)
{
    st_oop      semaphore = ST_stack_top();
    st_mutex   *lock;
    st_oop      woken;

    if (!SCHED_is_semaphore(semaphore))
        return 0;

    /*
     *  Under the stripe: deciding whether anyone is waiting and acting on
     *  the answer are one step.  Waking the process is NOT under it --
     *  SCHED_resume can transfer, which polls -- so the lock decides and
     *  releases, and the wake happens after.
     */
    lock = stripe_for(semaphore);
    stripe_lock(lock);
    woken = SCHED_is_empty_list(semaphore) ? ST_NIL
                                           : take_first_runnable(semaphore);
    /*  As in SCHED_synchronous_signal: nobody to wake is an excess.  */
    if (!OM_is_present(woken)) {
        remember_excess_signal(semaphore);
        stripe_unlock(lock);
        return 1;
    }
    stripe_unlock(lock);

    if (OM_is_present(woken)) {
        SCHED_resume(woken);
        /*  A list or the nomination holds it; release the removal's loan. */
        OM_decrease_ref(woken);
    }
    return 1;               /*  answers the receiver, already on the stack  */
}

/*
 *  167: Processor yield -- let another process at my priority run.
 *
 *  1983 had no primitive for this and wrote yield as `[semaphore signal]
 *  fork. semaphore wait': a helper process per call, whose block is a
 *  BlockContext with its home in the caller's frame, ended by
 *  terminateActive.  Under one thread that is a neat trick.  Under
 *  thirty-one it is a process created and destroyed on every call, whose
 *  context is shared between the two, and it was the one thing that still
 *  went wrong after every semaphore race in this file had been closed --
 *  a run of thirty-one workers yielding in a loop failed one time in two.
 *
 *  Reorganize, in the contract's word: the primitive parks the active
 *  process, puts it at the END of its ready list, and switches to whatever
 *  is ready -- which is itself, when nothing else is, in which case
 *  nothing happens at all.  No helper, no second context, no semaphore.
 */
int
SCHED_primitive_yield(void)
{
    st_oop  active = SCHED_active_process();
    st_oop  priority;
    st_oop  lists;
    st_oop  list;
    int     someone_waiting;

    if (!OM_is_object(active))
        return 0;
    priority = OM_fetch_pointer(ST_PROCESS_PRIORITY, active);
    lists    = ready_lists();
    if (!OM_is_int(priority) || !OM_is_present(lists)
     || OM_int_value(priority) < 1
     || (uint64_t) OM_int_value(priority) > OM_fetch_word_length(lists))
        return 0;                       /*  whole, not narrowed: INTERP-1  */
    /*
     *  Only worth a switch if something at my priority or above is ready:
     *  a yield with nothing to yield to answers at once, as Chapter 29's
     *  version effectively did.  Read without the lock -- a process that
     *  becomes ready a moment later will get its turn at the next yield.
     */
    {
        uint32_t    i;

        someone_waiting = 0;
        for (i = OM_fetch_word_length(lists); i >= (uint32_t) OM_int_value(priority); --i) {
            list = OM_fetch_pointer(i - 1, lists);
            if (is_list_shaped(list) && !SCHED_is_empty_list(list)) {
                someone_waiting = 1;
                break;
            }
        }
    }
    if (!someone_waiting)
        return 1;               /*  answers the receiver, already on the stack  */
    store_active_for_suspension();
    SCHED_sleep(active);
    SCHED_suspend_active();
    return 1;
}

int
SCHED_primitive_wait(void)
{
    st_oop  semaphore = ST_stack_top();
    st_oop  excess;

    if (!SCHED_is_semaphore(semaphore))
        return 0;
    /*
     *  The whole of the fix.  Reading excessSignals and either spending it
     *  or queueing behind it is one critical section, so a signal cannot
     *  land in the middle and be spent on a list that is about to stop
     *  being empty.
     *
     *  Suspending is outside it, because suspending transfers to another
     *  process and that polls.  By then the process is already on the
     *  semaphore's list, so a signal arriving in the gap finds it and
     *  resumes it -- which is the ordinary case, not a race.
     */
    {
        st_mutex   *lock = stripe_for(semaphore);
        int         must_wait;

        stripe_lock(lock);
        excess = OM_fetch_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, semaphore);
        if (!OM_is_int(excess)) {
            stripe_unlock(lock);
            return 0;
        }
        must_wait = OM_int_value(excess) <= 0;
        /*
         *  A list SCHED_add_last_link would turn away is refused here,
         *  before the process is parked (Bugs08 OM-12): parked and then
         *  not linked, it would be on no list and in nobody's hands --
         *  suspended for ever, with nothing to say why.  Failing the
         *  primitive instead runs Semaphore>>wait's body, whose
         *  primitiveFailed is an error this process can catch.  Checked
         *  under the stripe lock, so the list cannot change between the
         *  check and the link.
         */
        if (must_wait && !list_takes_a_last_link(semaphore)) {
            stripe_unlock(lock);
            return 0;
        }
        if (must_wait) {
            /*
             *  Parked BEFORE it is linked, and under the lock.
             *
             *  Once this process is on the semaphore's list, any worker
             *  can signal the semaphore, take the process off and run it
             *  -- from suspendedContext.  Linking first and parking in
             *  SCHED_suspend_active afterwards left a window, one list
             *  operation wide, in which another worker ran the process
             *  from the context it had been parked with LAST time while
             *  this worker was still finishing the wait.  One context
             *  pushed on by two threads overflowed its frame inside
             *  ProcessorScheduler>>yield; a Delay reported itself waited
             *  on twice; a mutual-exclusion Semaphore was signalled more
             *  often than it was taken.  Twenty-four workers yielding at
             *  once found it in seconds and sixteen never did, which is
             *  how wide the window was.
             */
            store_active_for_suspension();
            SCHED_add_last_link(SCHED_active_process(), semaphore);
            /*  Landed on the semaphore, under its lock: no longer ours. */
            land(SCHED_active_process());
        }  else
            OM_store_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, semaphore,
                             OM_int_oop(OM_int_value(excess) - 1));
        stripe_unlock(lock);
        if (!must_wait)
            return 1;
    }
    SCHED_suspend_active();
    return 1;
}

/*
 *  87: Process>>resume.  Fails, and so raises in the image, for a process
 *  that is anything but parked and free.  Bugs3 B3 and B17.
 *
 *  Chapter 29 queued whatever it was given.  A terminated process -- its
 *  suspendedContext nil, which is how both 1983's terminate and this
 *  system's leave it -- was queued too, and the next worker to take it
 *  called set_active_context(nil) and stopped the whole image; a watchdog
 *  that cleans up twice is exactly the shape that produced it.  And a
 *  process that is RUNNING -- `Processor activeProcess resume', or a
 *  process on another worker -- was queued while its registers were
 *  still in some interpreter, so an idle worker ran it from its stale
 *  context and two threads were inside one context.  Squeak's
 *  primitiveResume checks the first two conditions; the third has no
 *  meaning on one thread and is this system's own.
 *
 *  The order of the checks is the order of their cost.  The scan of the
 *  hands table is sixty-four rows of three loads, paid on every fork;
 *  it is nothing beside making the process.
 *
 *  Bugs07 SCHED-3.  The checks were five reads with no lock and no claim,
 *  and then the resume: two workers resuming one suspended process both
 *  read `parked and free' and both resumed it.  If it did not outrank
 *  them it was queued twice, and the ready list's guard said `a process
 *  already on a list was queued again'; if it did, both NOMINATED it --
 *  the nomination refuses only a process on a list, and neither had put
 *  it on one -- and two native threads ran one context, overwriting each
 *  other's stack slots: `+ sent to a True', a counter turned to nil.  Two
 *  event sources waking one parked process is the ordinary way there.
 *  So the decision and the resume are one act under held_lock, which is
 *  also the lock primitive 231 takes hold of a process under: a second
 *  resume waits for the first, and finds the process on its ready list
 *  or nominated, which it refuses; a stopper's detach either holds the
 *  process before the decision, which then refuses it, or after the
 *  resume, which it then takes off its list as it would any ready
 *  process.  SCHED_resume takes the ready lock inside this one, and
 *  nothing takes them the other way round.
 *
 *  Bugs07 X-8.  But held_lock orders resumes and stops, and a process
 *  also moves between the lists and the workers' hands by itself and by
 *  signals, which take no such lock -- so the checks in parked() are
 *  five reads of fields other workers are writing, and they can see a
 *  process in two different moments.  Seen so, a process running into
 *  `aSemaphore wait' was on no list (read before it linked itself) and
 *  in nobody's hands (read after it had let go), and a resume racing
 *  the wait nominated a process that was waiting on the Semaphore: the
 *  transfer's own check stopped the image with "a process still on a
 *  list was nominated", and without that check two workers would have
 *  run it.  A stress check that let its victim wait on a Semaphore while
 *  four resumers tried it did that on every run with four or more cores.
 *  parked() reads the hands on both sides of the list now, which catches
 *  that direction and the opposite one; and the reads are made under
 *  the ready lock, because a process landing on a ready list -- woken by
 *  a signal, or preempted -- is put on the list and let go of in two
 *  writes under that lock, which a reader in between the two would see
 *  as neither.
 */
static int
parked(st_oop process)
{
    st_oop  context = OM_fetch_pointer(ST_PROCESS_SUSPENDED_CONTEXT, process);

    if (!OM_is_object(context)
     || (OM_fetch_class(context) != ST_CLASS_METHOD_CONTEXT
      && OM_fetch_class(context) != ST_CLASS_BLOCK_CONTEXT))
        return 0;               /*  terminated, or never given a context  */
    /*
     *  Hands, list, hands (Bugs07 X-8).  A process moves between a list
     *  and a worker's hands in both directions, and each direction writes
     *  the two in its own order: one taken from a list is published in
     *  hand before it is unlinked, and one that waits on a Semaphore is
     *  linked before it is let go of.  Read list-then-hands, the second
     *  was missed: the list read while the process was still running
     *  (none) and the hands read after it had linked itself and landed
     *  (none), and a process waiting on a Semaphore was called parked and
     *  free -- a resume racing the process's own `aSemaphore wait'
     *  nominated it while it sat on the Semaphore.  Read hands-then-list,
     *  the first is missed the same way.  Read on both sides, each
     *  direction is caught by one of the two hands reads.  The ready
     *  lists, whose landing is a list write and a hands write together,
     *  are held still by primitive 87, which reads this under the ready
     *  lock; primitive 235's process is held, and goes nowhere.
     */
    if (in_anyones_hands(process))
        return 0;               /*  running, or about to: elsewhere  */
    if (OM_is_present(OM_fetch_pointer(ST_PROCESS_MY_LIST, process)))
        return 0;               /*  already waiting somewhere  */
    ST_fence_acquire();
    if (process == SCHED_active_process())
        return 0;               /*  running: here  */
    if (in_anyones_hands(process))
        return 0;               /*  running, or about to: elsewhere  */
    return 1;
}

static int
parked_and_free(st_oop process)
{
    return parked(process) && !is_named(process);   /*  named: being stopped  */
}

int
SCHED_primitive_resume(void)
{
    st_oop  process = ST_stack_top();
    int     resumed = 0;

    if (!OM_is_object(process) || !OM_pointer_bit(process)
     || OM_fetch_word_length(process) <= ST_PROCESS_MY_LIST)
        return 0;
    held_lock_init();
    ST_mutex_lock(&held_lock);
    ready_lock_init();
    ST_mutex_lock(&ready_lock);
    /*  Held: stopped, and its stopper not done.  */
    resumed = held_slot(process) < 0 && parked_and_free(process);
    ST_mutex_unlock(&ready_lock);
    if (resumed)
        SCHED_resume(process);
    ST_mutex_unlock(&held_lock);
    return resumed;
}

/*
 *  For C callers of SCHED_primitive_detach -- the test harnesses that
 *  park the process back themselves: what primRelease: false does.
 */
void
SCHED_release_process(st_oop process)
{
    unhold_process(process);
}

/*
 *  235: Process>>primRelease: resumeIt -- let go of a process this
 *  caller stopped with primDetach:, after putting it back to work if
 *  resumeIt is true.  Resumed FIRST and released second, so that at no
 *  instant is the process free for a stray resume to take: between the
 *  two it is on its ready list, or nominated, and primitive 87 refuses
 *  both.
 *
 *  Only the holder lets go (Bugs07 SCHED-2).  Any process could, and a
 *  stopper's late second release -- terminate released once in the
 *  section it rewrote and again in an ensure: -- took away the hold the
 *  NEXT stopper had just taken.  That one's own release then found
 *  nothing held and failed, and the victim, parked by the detach, was
 *  on no list and in nobody's hands: suspended for good in the middle of
 *  a critical: section, holding its Mutex.  Two terminators of one
 *  process lost the Mutex in more than a quarter of the rounds.  So a
 *  release with false from anyone but the holder -- a second release, or
 *  a stray one -- is a no-op, as one of a process nobody holds always
 *  was; and with true it fails, touching nothing, since the process is
 *  not the caller's to resume.
 *
 *  The holder's release with true resumes the process if it is parked,
 *  and its being NAMED is not a reason to refuse: nothing can take a
 *  held process anywhere, and a namer that has not yet found it parked
 *  takes it off its ready list as it would any other.  The test of the
 *  name is what made the second mechanism of SCHED-2: a waiting
 *  stopper's every retry named the process for an instant, and a release
 *  that met the name failed.  The retries no longer name a held process
 *  (primitive 231 takes the hold before it names), but a release that
 *  can be failed by somebody else's flicker is wrong whatever flickers.
 *  If the process is not parked at all -- terminated, already on a list,
 *  in somebody's hands -- there is nothing to resume; the hold is given
 *  up and the primitive fails, which leaves no process both unheld and
 *  parked by nobody.  The decision and the resume are made under
 *  held_lock, as primitive 87's are.
 */
int
SCHED_primitive_release(void)
{
    st_oop  resume  = ST_stack_value(0);
    st_oop  process = ST_stack_value(1);
    int     slot;
    int     resumed = 0;

    if (!OM_is_object(process) || !OM_pointer_bit(process)
     || OM_fetch_word_length(process) <= ST_PROCESS_MY_LIST)
        return 0;
    if (resume != ST_TRUE && resume != ST_FALSE)
        return 0;
    held_lock_init();
    ST_mutex_lock(&held_lock);
    slot = held_slot(process);
    if (slot < 0
     || (st_oop) ST_load_relaxed(&held_by[slot]) != SCHED_active_process()) {
        ST_mutex_unlock(&held_lock);
        if (resume == ST_TRUE)
            return 0;           /*  not the caller's to resume  */
        ST_pop_n(1);
        return 1;               /*  not the caller's to let go: no-op  */
    }
    if (resume == ST_TRUE && parked(process)) {
        SCHED_resume(process);
        resumed = 1;
    }
    ST_mutex_unlock(&held_lock);
    unhold_process(process);
    if (resume == ST_TRUE && !resumed)
        return 0;               /*  nothing there to resume  */
    ST_pop_n(1);
    return 1;
}

int
SCHED_primitive_suspend(void)
{
    st_oop  process = ST_stack_top();

    if (process != SCHED_active_process())
        return 0;               /*  only the active process may suspend  */
    ST_pop_n(1);
    ST_push(ST_NIL);
    /*
     *  Parked and then set free on purpose -- on no list, for a resume
     *  to find -- so it is landed here, before this worker goes looking
     *  for something else to run.
     */
    store_active_for_suspension();
    land(process);
    SCHED_suspend_active();
    return 1;
}

/*
 *  232: Process>>primTerminateActive -- end the process this worker is
 *  running, for good.  Bugs3 B3 and B13.
 *
 *  1983's Process>>terminate, for the active process, was `thisContext
 *  removeSelf suspend': the process parked itself in the terminate frame
 *  and stayed resumable, and resuming it ran off the bottom of that frame
 *  and took the worker's whole run with it.  What marks a process as
 *  terminated here is a nil suspendedContext -- the same mark 1983's
 *  other branch left, the one primitive 87 refuses and the switch drops
 *  -- so the active process's context is discarded rather than parked.
 *  The unwind blocks have already been run by the Smalltalk side, from
 *  thisContext outwards, before this is sent.
 *
 *  Nothing is written to the process after this except by its own
 *  worker's switch, which releases the count it held; disowned is what
 *  keeps the switch from parking the dead registers over the nil.
 */
int
SCHED_primitive_terminate_active(void)
{
    return SCHED_end_active();  /*  the receiver stays on the dead stack  */
}

/*
 *  The same end from C, for a process the interpreter cannot go on with
 *  and cannot tell (abandon_active_process): answers 0, changing nothing,
 *  when this worker has no process of its own to end.
 */
int
SCHED_end_active(void)
{
    st_oop  process = SCHED_active_process();

    if (!OM_is_object(process) || disowned)
        return 0;
    disowned = 1;
    OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT, process, ST_NIL);
    land(process);
    SCHED_suspend_active();
    return 1;
}

/*
 *  231: Process>>primDetach: takeFromSemaphore -- bring the receiver to
 *  a stop wherever it is, and say where that was.  Bugs3 B16.
 *
 *  Answers a SmallInteger:
 *
 *      0   it was nowhere: on no list and in no worker's hands, which is
 *          a process already suspended, terminated, or never resumed
 *      1   it was running on a worker, or about to be; that worker has
 *          parked it and let go
 *      2   it was waiting for the processor on a ready list
 *      3   it was waiting on a Semaphore and was taken off it -- and
 *          the answer is then that Semaphore rather than 3, because
 *          terminate puts a process that was inside an unwind block back
 *          into the same wait (Bugs5 OM-5), and once it is off the list
 *          nothing else remembers which one it was
 *      4   it was waiting on a Semaphore and was LEFT there, because the
 *          argument was false -- suspend keeps 1983's refusal to take a
 *          process out of a wait it would later continue past
 *      5   nothing was done: the CALLER is itself being stopped by
 *          another worker's detach and gave way to it (below).  The
 *          caller yields and asks again, if it ever runs again
 *      6   nothing was done: another stopper holds the receiver (the
 *          held table above) and has not let go, or the table is full;
 *          or the worker running it is inside a native call, or has not
 *          parked it within DETACH_WAIT_NS (Bugs10 SCHED-11).  The
 *          caller waits a millisecond on a Delay and asks again
 *
 *  and in every case but 4, 5 and 6 the receiver is afterwards parked,
 *  on no list, in nobody's hands, with its suspendedContext where it
 *  stopped, and HELD by the caller until primitive 235 lets it go: the
 *  state Process>>terminate, >>suspend and >>signalException: each go
 *  on from.  Fails for the caller's own active process, which those
 *  methods handle themselves, and for anything that is not a Process.
 *
 *  The loop is the whole argument for the two tables above.  Naming the
 *  process first means that from here on it can only move towards being
 *  free: a worker executing it parks it onto its ready list at its next
 *  bytecode, a worker about to switch to it releases it to its ready
 *  list instead, no signal and no idle worker takes it off a list, and
 *  primitive 87 will not resume it.  So each pass either finds it on a
 *  list -- and takes it off under that list's lock, which is the lock the
 *  takers use, so the two cannot interleave -- or finds it in some
 *  worker's hands and waits a moment for that worker to land it, or
 *  finds it in neither and is done: with the exits closed, nowhere is
 *  free.  The order within a pass matters and is the order written:
 *  the hands, and THEN the list again, because a worker lands a process
 *  on a list before it clears `held' -- so a process seen in no hands is
 *  on a list or free, and only a look at the list taken after that
 *  sighting can tell which.
 *
 *  Waiting polls the safepoint and holds no lock, since the worker being
 *  waited for may be the one asking for a collection.  A stop request
 *  ends the wait: the run is over and the answer no longer matters.
 *
 *  Bugs6 SCHED-1.  The wait is for the worker holding the process to
 *  park it at its next bytecode -- and a worker inside this primitive
 *  never reaches one.  Process A on one worker detaching B while B on
 *  another detaches A: each saw the other in a `held' row and waited for
 *  it to land, neither landed, and both workers spun here for ever with
 *  their processes in hand.  On a pool of two nothing else ever ran
 *  again, the Delay timing process included, and the image was hung
 *  outright; on a larger pool two workers and two processes were lost
 *  silently.  A worker process and its watchdog each terminating the
 *  other at the moment both fire is the ordinary way to arrive here.
 *
 *  So the wait gives way.  A caller whose own process is named -- some
 *  worker wants it stopped -- un-names its target and answers 5, and at
 *  its next bytecode SCHED_check_process_switch parks it, which is what
 *  the worker naming it was waiting for.  That worker goes on; the
 *  caller, if it is ever resumed, yields and asks again.  Not every
 *  named caller gives way, or two naming each other would both back
 *  off and both retry, round after round: only the one whose target has
 *  the LOWER oop does.  The oops are a total order, so in any cycle of
 *  waiters the member with the highest oop has a lower target and
 *  gives way, which frees its predecessor, and so on round -- while a
 *  caller named by some third worker and waiting for a process that is
 *  merely running keeps waiting, as before, and parks the moment it
 *  returns.
 */
static int
must_give_way(st_oop process)
{
    st_oop  me = SCHED_active_process();

    return process < me && is_named(me);
}

/*
 *  Bugs10 SCHED-11.  The wait for a worker to park the process at its
 *  next bytecode is a microsecond for a worker that is interpreting.  A
 *  worker inside a native call -- SQLExecute, a name lookup, a key
 *  derivation -- reaches its next bytecode when the call returns, and the
 *  stopper waited for it here, in C, sleeping a microsecond at a time:
 *  its own worker reached no bytecode either, so nothing else ran on it,
 *  of any priority, the Delay timing process included.  A terminate at
 *  300 ms of a 3 s key derivation on two workers kept its terminator in
 *  this loop for 2,975 ms, a priority-3 process on 5 ms Delays went
 *  2,978 ms without a tick, and the sleeps cost a sixth of a core in the
 *  kernel; a watchdog stopping a request stuck in a slow query turned one
 *  blocked worker into two.  Nothing can stop a native call, so the stop
 *  itself still waits for it -- but as a process: the stopper lets go of
 *  the name and the hold and answers 6, and stopTakingFromSemaphore:
 *  thenDo: waits a millisecond on a Delay and asks again, as it does for
 *  a process another stopper holds.
 *
 *  And the plain wait is bounded the same way, for whatever else keeps a
 *  worker from its next bytecode for longer than a scheduling instant --
 *  a long primitive, a collection the stopper is parked for: past
 *  DETACH_WAIT_NS the stopper answers 6 and waits as a process.
 *
 *  Unnamed, the process would run on from its next bytecode -- past the
 *  call, into whatever it did next, a commit -- until the stopper's next
 *  try named it; named, it stops there.  So the stopper leaves word in
 *  the row (stop_wanted) and raises the row's look, and the worker,
 *  at that next bytecode, waits up to STOPPER_WAIT_NS for the stopper
 *  to name the process again (wait_for_a_stopper), then parks it as it
 *  parks any named process.  A stopper that never comes back costs that
 *  wait once.
 */
#define DETACH_WAIT_NS      (5 * 1000000)

/*
 *  If the worker with `process' in hand is inside a native call -- or
 *  whatever it is doing, when `force' -- leave word for it to wait for
 *  the stopper at its next bytecode, and answer 1; otherwise 0.
 */
static int
leave_word_to_stop(st_oop process, int force)
{
    unsigned    i;

    if (!OM_is_present(process))
        return 0;
    for (i = 0; i < ST_MAX_INTERPRETERS; ++i) {
        st_hands   *h = &hands[i];

        if ((st_oop) ST_load_acquire(&h->taken)   != process
         && (st_oop) ST_load_acquire(&h->nominee) != process
         && (st_oop) ST_load_acquire(&h->held)    != process)
            continue;
        if (!force && !ST_load_acquire(&h->native))
            return 0;
        ST_store_release(&h->stop_wanted, (uintptr_t) process);
        if (ST_exchange_acq_rel(&h->look, 1) == 0)
            ST_fetch_add_acq_rel(&look_count, 1);
        return 1;
    }
    return 0;
}

/*
 *  Give a Semaphore's excess signals to the processes on its list, as the
 *  signals would have been given had they found them.
 *
 *  A Semaphore must never hold an excess signal and a waiter at once: the
 *  stripe lock exists to make that state impossible, and a waiter in it
 *  sleeps until somebody signals again -- for a Delay's or a Socket's own
 *  Semaphore, never.  The one way left into it is a signal that lands
 *  while a detacher has the only waiter NAMED: take_first_runnable passes
 *  a named process by, so the signal is recorded as an excess, on the
 *  understanding that the detacher is about to take the process off the
 *  list.  A detacher that then leaves it there instead -- suspend, which
 *  refuses a process waiting on a Semaphore, or one that gives way or is
 *  stopped -- has to hand those signals on after it lets go of the name,
 *  and this is that hand-over (Bugs08 SCHED-2).  Under the stripe lock,
 *  one waiter at a time, resumed outside it as every signal path resumes.
 */
static void
spend_excess_on_waiters(st_oop semaphore)
{
    st_mutex   *lock = stripe_for(semaphore);

    for (;;) {
        st_oop  excess;
        st_oop  woken = ST_NIL;

        stripe_lock(lock);
        excess = OM_fetch_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, semaphore);
        if (OM_is_int(excess) && OM_int_value(excess) > 0
         && !SCHED_is_empty_list(semaphore)) {
            woken = take_first_runnable(semaphore);
            if (OM_is_present(woken))
                OM_store_pointer(ST_SEMAPHORE_EXCESS_SIGNALS, semaphore,
                                 OM_int_oop(OM_int_value(excess) - 1));
        }
        stripe_unlock(lock);
        if (!OM_is_present(woken))
            return;
        SCHED_resume(woken);
        OM_decrease_ref(woken);
    }
}

int
SCHED_primitive_detach(void)
{
    st_oop  take    = ST_stack_value(0);
    st_oop  process = ST_stack_value(1);
    int     where   = 0;
    int     seen_in_hands = 0;
    st_oop  taken_off = ST_NIL;     /*  counted while held here  */
    st_oop  left_on = ST_NIL;       /*  the same, for a Semaphore it is left on  */
    int64_t waited_from = 0;        /*  when a wait began (SCHED-11)  */

    if (!OM_is_object(process) || !OM_pointer_bit(process)
     || OM_fetch_word_length(process) <= ST_PROCESS_MY_LIST)
        return 0;
    if (take != ST_TRUE && take != ST_FALSE)
        return 0;
    if (process == SCHED_active_process())
        return 0;
    /*
     *  Held FIRST, before the process is named or touched (Bugs07 SCHED-1
     *  and SCHED-2).  Somebody else's, until they let go -- and a holder
     *  resumes before it releases, so a held process can be on a list or
     *  in a worker's hands for a moment, and must be left there.  This
     *  was asked inside the loop below, after the process had been named,
     *  so a second stopper waiting for the first named the process and
     *  un-named it on every retry; with nothing else ready its yield
     *  returned at once, the name flickered on and off continuously, and
     *  the first stopper's primitive 235 found the process named and
     *  refused to resume it -- `a primitive has failed' out of terminate,
     *  the process left parked inside its critical: section with the
     *  lock, in one round in five of two terminators.  Taken first, a
     *  hold that is refused leaves nothing to undo.  And a full table is
     *  answered here too, as 6: waiting for a slot used to happen at the
     *  end, with the process already off its list, where giving up was
     *  not possible, and it waited in C -- on one worker, for holders
     *  that could never run to let go.
     */
    if (!hold_process(process, SCHED_active_process())) {
        ST_pop_n(2);
        ST_push(OM_int_oop(6));
        return 1;
    }
    /*
     *  This worker's own nominee is the one case it can settle itself:
     *  the nomination goes back to the ready list, where the loop below
     *  finds it.
     */
    if (new_process_waiting && new_process == process) {
        SCHED_release_nomination();
        seen_in_hands = 1;
    }
    while (!name_process(process)) {
        /*  Every slot taken by another worker's detach: wait for one.  */
        if (SCHED_stop_requested()) {
            unhold_process(process);
            return 0;
        }
        if (must_give_way(process)) {
            unhold_process(process);
            ST_pop_n(2);
            ST_push(OM_int_oop(5));
            return 1;
        }
        /*
         *  Each slot is another detach waiting, and is let go within
         *  DETACH_WAIT_NS; past that, wait as a process (Bugs10 SCHED-11).
         */
        if (waited_from == 0)
            waited_from = ST_time_monotonic_ns();
        else if (ST_time_monotonic_ns() - waited_from > DETACH_WAIT_NS) {
            unhold_process(process);
            ST_pop_n(2);
            ST_push(OM_int_oop(6));
            return 1;
        }
        WORKER_poll();
        ST_sleep_ns(1000);
    }
    waited_from = 0;
    for (;;) {
        st_oop  list = OM_fetch_pointer(ST_PROCESS_MY_LIST, process);

        if (SCHED_stop_requested())
            break;
        if (OM_is_present(list)) {
            /*  A ready list is known by identity, not by the priority
             *  field, which may say another list (Bugs6 SCHED-3).  */
            if (is_ready_list(list)) {
                if (remove_ready_process(process, 1)) {
                    where = seen_in_hands ? 1 : 2;
                    break;
                }
                /*  it moved between the read and the lock, or its list no
                    longer reaches it and it is on none now (SCHED-13)  */
                continue;
            }
            if (take == ST_FALSE) {
                where = 4;
                break;
            }
            {
                st_mutex   *lock = stripe_for(list);
                int         removed;

                /*
                 *  Counted before the process lets go of it: its myList
                 *  may be the only reference to an anonymous Semaphore,
                 *  and the answer below hands this one back.
                 */
                OM_increase_ref(list);
                stripe_lock(lock);
                removed = OM_fetch_pointer(ST_PROCESS_MY_LIST, process) == list
                       && remove_link_from_list(process, list);
                /*
                 *  Not found where myList says, and not moved: the
                 *  Semaphore's links no longer reach it, and walking them
                 *  again would only fail again (Bugs08 SCHED-13).  On no
                 *  list now; the next pass finds it in nobody's hands.
                 */
                if (!removed)
                    (void) forget_a_list_that_lost_it(process, list);
                stripe_unlock(lock);
                if (!removed)
                    OM_decrease_ref(list);
                /*
                 *  3 even if it was seen in a worker's hands first: it
                 *  went on to block in the wait, and the wait did not
                 *  complete.  terminate asks exactly that -- a process
                 *  taken out of `semaphore wait' inside Mutex>>critical:
                 *  never got the lock, and one stopped just after it did
                 *  (Bugs5 OM-5) -- and answering 1 here made the first
                 *  look like the second.
                 */
                if (removed) {
                    where = 3;
                    taken_off = list;
                    break;
                }
                continue;
            }
        }
        if (in_anyones_hands(process)) {
            seen_in_hands = 1;
            if (must_give_way(process)) {
                where = 5;
                break;
            }
            /*
             *  Not for a worker that is a native call away from its next
             *  bytecode, nor for longer than a scheduling instant: leave
             *  word, let go and answer 6, and the stopper waits on a Delay
             *  and asks again (Bugs10 SCHED-11; see leave_word_to_stop).
             */
            if (waited_from == 0)
                waited_from = ST_time_monotonic_ns();
            if (leave_word_to_stop(process, ST_time_monotonic_ns() - waited_from
                                            > DETACH_WAIT_NS)) {
                where = 6;
                break;
            }
            WORKER_poll();
            ST_sleep_ns(1000);
            continue;
        }
        /*
         *  In nobody's hands -- and the list is looked at AGAIN, after
         *  that, not before it.  A worker that parks the process links it
         *  before it clears `held', so between this pass's first read of
         *  myList and its read of the hands the process can have landed
         *  on a semaphore: read in the other order that is a process on
         *  no list and in no hands, which is the conclusion, and wrong.
         *  Read in this order it is on the list, or it is free, and
         *  nothing can change either while it is named.
         */
        if (OM_is_present(OM_fetch_pointer(ST_PROCESS_MY_LIST, process)))
            continue;
        where = seen_in_hands ? 1 : 0;
        break;
    }
    /*
     *  Held since before it was named, so there is no instant at which
     *  the process is neither; and let go again here when nothing was
     *  done to it -- left in its wait (4), or given way to (5).
     */
    /*
     *  A process LEFT on a Semaphore -- by suspend, which takes nothing off
     *  one (4), or by a detach that gave way (5) or was stopped -- may have
     *  had signals spent as excess while it was named: see
     *  spend_excess_on_waiters.  Read and counted while it is still named,
     *  when nothing can take it off the Semaphore, and the excess handed
     *  on once the name is gone, so that the process can receive it.  A
     *  process taken off (3) is in the caller's hands, and the caller's
     *  `where wait' spends the excess itself.  Bugs08 SCHED-2.
     */
    if (where != 3) {
        st_oop  list = OM_fetch_pointer(ST_PROCESS_MY_LIST, process);

        if (OM_is_present(list) && !is_ready_list(list)
         && SCHED_is_semaphore(list)) {
            left_on = list;
            OM_increase_ref(left_on);
        }
    }
    if (where >= 4)
        unhold_process(process);
    unname_process(process);
    if (OM_is_present(left_on)) {
        spend_excess_on_waiters(left_on);
        OM_decrease_ref(left_on);
    }
    ST_pop_n(2);
    if (where == 3) {
        ST_push(taken_off);
        OM_decrease_ref(taken_off);
    } else
        ST_push(OM_int_oop(where));
    return 1;
}

/*
 *  Whether the scheduler holds this object as a process: executing or
 *  about to be on some worker, named by a detach, or linked on a
 *  Semaphore or ready list.  For ST_interp_swap_forbidden (Bugs6 OM-3):
 *  a process the scheduler holds is linked through its own body, and a
 *  become: moves bodies.
 *
 *  Membership of the list is checked, not merely the myList slot: any
 *  object with four pointer fields has a fourth, and an object that is
 *  not a process must not be refused for what happens to be in it.
 *  Under the list's lock, since the timer thread signals without being
 *  parked by a safepoint, and the forward path asks this before its
 *  safepoint in any case.  Answers 0 for the Blue Book memory's single
 *  thread as for the pool: the lists are the same.
 *
 *  And only a list the scheduler links processes on is walked (Bugs07
 *  KERNB-1).  This is asked of BOTH objects of every become:, which means
 *  of every collection that grows -- Set, Dictionary and OrderedCollection
 *  all grow by become: -- and the first version walked whatever object
 *  stood in field 3 the moment it had two fields.  For a collection that
 *  is an element, and field 0 of an element is its first instance
 *  variable, so the "list" was a chain of first instance variables.  A
 *  chain that led back to the collection (a child whose first field is
 *  its parent, whose first field is the collection of children; Pharo's
 *  AnnouncementSubscription -> Announcer -> SubscriptionRegistry -> the
 *  IdentitySet) made every grow a refused become:, so the Set stopped at
 *  three elements and an Announcer at six subscriptions.  A chain that
 *  closed on itself without passing the collection (an element whose
 *  first field is itself) never ended, and it ran inside the safepoint
 *  with every other worker parked waiting for it: the whole image stopped
 *  in C, where not even SIGTERM reached it.
 *
 *  The scheduler links a process on exactly two kinds of list: one of
 *  Processor's ready lists, known by identity, and a Semaphore (or an
 *  instance of a subclass of one), known by class.  Anything else in
 *  field 3 means this object is not linked by the scheduler, whatever it
 *  is, so the answer is no and nothing is walked.  The class of p itself
 *  is not tested: there is no fixed oop for Process, a subclass is a
 *  process too, and the walk below is exact -- an object found linked on
 *  a ready list or a Semaphore is linked through its own body, which is
 *  the hazard, whatever its class says.
 *
 *  The walk is bounded as well, by Brent's cycle test, because even a real
 *  list must not be able to spin a worker inside a safepoint: a Semaphore
 *  is a LinkedList that Smalltalk can add: to and corrupt.  The hare steps
 *  one link at a time and is the one compared with p, so every link of a
 *  cyclic list -- the tail and the whole cycle -- has been looked at by the
 *  time it meets the tortoise, and a cycle that does not hold p answers no
 *  having checked all of it.  The tortoise jumps to the hare at each power
 *  of two, so the cost is at most a few times the list's length and no
 *  memory is needed.
 */
int
SCHED_holds_process(st_oop p)
{
    st_oop      list;
    st_oop      link;
    st_oop      tortoise;
    uint64_t    power = 1;
    uint64_t    steps = 0;
    int         linked = 0;
    int         ready;
    st_mutex   *lock;

    if (!OM_is_object(p) || !OM_pointer_bit(p)
     || OM_fetch_word_length(p) <= ST_PROCESS_MY_LIST)
        return 0;
    if (in_anyones_hands(p) || is_named(p))
        return 1;
    list = OM_fetch_pointer(ST_PROCESS_MY_LIST, p);
    if (!OM_is_present(list) || !OM_pointer_bit(list)
     || OM_fetch_word_length(list) <= ST_LIST_LAST_LINK)
        return 0;
    ready = is_ready_list(list);
    if (!ready && !SCHED_is_semaphore(list))
        return 0;
    /*
     *  Each kind under the lock its own operations take: the ready lists
     *  under the ready lock, a Semaphore under its stripe.  Neither is
     *  ever held across a safepoint, so taking either inside one cannot
     *  wait on a parked worker.
     */
    if (ready) {
        ready_lock_init();
        lock = &ready_lock;
        ST_mutex_lock(lock);
    } else {
        lock = stripe_for(list);
        stripe_lock(lock);
    }
    tortoise = ST_NIL;
    for (link = OM_fetch_pointer(ST_LIST_FIRST_LINK, list);
         OM_is_present(link);
         link = OM_fetch_pointer(ST_LINK_NEXT, link)) {
        if (link == p) {
            linked = 1;
            break;
        }
        if (link == tortoise)
            break;                  /*  a cycle, all of it looked at  */
        if (!OM_pointer_bit(link)
         || OM_fetch_word_length(link) <= ST_LINK_NEXT)
            break;
        if (++steps == power) {
            tortoise = link;
            power <<= 1;
            steps = 0;
        }
    }
    if (ready)
        ST_mutex_unlock(lock);
    else
        stripe_unlock(lock);
    return linked;
}

/*
 *  ----------  Freezing every worker, for a snapshot  ----------
 *
 *  Bugs3 B9.  A snapshot from a worker pool parked the process taking it
 *  and nothing else: every process running on another worker at that
 *  instant was written with the suspendedContext it had been parked with
 *  LAST time, on no list, and was simply gone from the image that came
 *  back -- and whatever it held, a Mutex say, was held for ever there.
 *  SCHED_freeze asks every other worker to park what it runs onto its
 *  ready list and idle; SCHED_wait_frozen waits until they have; and
 *  SCHED_thaw lets them take it all back once the file is closed.
 *
 *  Not a safepoint, though it looks like one, because the image writer
 *  takes a safepoint of its own for the collection it runs first, and a
 *  safepoint inside a safepoint is a requester parked waiting for
 *  itself.  What the freeze provides is weaker and enough: the scheduler
 *  state the writer needs is the LISTS, and the lists are complete once
 *  every other worker is in the idle loop with nothing in its hands.
 *
 *  Signals keep flowing during a freeze -- a waiter taken off a
 *  semaphore lands on its ready list and stays there -- so an image
 *  saved mid-delay has that delay's waiter ready rather than lost.
 */
void
SCHED_freeze(void)
{
    ST_store_seq(&frozen, 1);
}

void
SCHED_thaw(void)
{
    ST_store_seq(&frozen, 0);
    ring_the_bell(1);           /*  what was made ready while frozen  */
}

int
SCHED_wait_frozen(int64_t timeout_ns)
{
    int64_t     deadline = ST_time_monotonic_ns() + timeout_ns;
    unsigned    others   = WORKER_count() > 0 ? WORKER_count() - 1 : 0;

    for (;;) {
        unsigned    i;
        int         quiet = ST_load_seq(&idle_workers) >= (int) others;

        /*
         *  Idle is not the same as landed: a worker enters the idle
         *  count before it has cleared `held' for a process a drained
         *  signal handed it a moment ago.  Both, then.
         */
        if (quiet) {
            for (i = 0; i < ST_MAX_INTERPRETERS; ++i) {
                st_hands   *h = &hands[i];

                if (h == my_hands())
                    continue;
                if (OM_is_present((st_oop) ST_load_acquire(&h->held))
                 || OM_is_present((st_oop) ST_load_acquire(&h->nominee))
                 || OM_is_present((st_oop) ST_load_acquire(&h->taken)))
                    quiet = 0;
            }
        }
        if (quiet)
            return 1;
        if (ST_time_monotonic_ns() > deadline || SCHED_stop_requested())
            return 0;
        WORKER_poll();
        ST_sleep_ns(IDLE_WAIT_SLICE_NS);
    }
}

/*  ----------  Input  ----------  */

void
SCHED_set_input_semaphore(st_oop semaphore)
{
    /*  Counted, because provide_roots visits it as a root.  */
    OM_increase_ref(semaphore);
    OM_decrease_ref(input_semaphore);
    input_semaphore = semaphore;
    /*  Published so a snapshot carries it -- see om.h.  */
    st_om_vm_state[ST_VM_INPUT_SEMAPHORE] = semaphore;
}

st_oop
SCHED_input_semaphore(void)
{
    return input_semaphore;
}

/*
 *  Whether a process waits on the input semaphore, so that an event from
 *  the window would make something ready (Bugs10 GUI-9).  Without such a
 *  waiter the window can end no wait, and an image whose every process is
 *  stuck is stuck whether its window is open or not: the verdict stays
 *  reachable for it.
 *
 *  Read without the semaphore's stripe lock.  It is asked from the idle
 *  wait and the verdict, on the one thread `-run' has, when no process is
 *  running to change the list; a stale answer costs one more turn of the
 *  idle loop, which asks again.
 */
int
SCHED_input_is_awaited(void)
{
    st_oop  semaphore = input_semaphore;

    return is_list_shaped(semaphore) && !SCHED_is_empty_list(semaphore);
}
