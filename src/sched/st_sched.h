/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Processes and semaphores: Blue Book Chapter 29, control primitives.
 *
 *  This is the green scheduler -- cooperative, one process running at a
 *  time, exactly as Smalltalk-80 specifies.  It is what the image expects
 *  and what makes the display interactive: the input process waits on a
 *  semaphore that the VM signals when SDL delivers an event.
 *
 *  Phase 7 parallelizes this by multiplexing these same Process objects over
 *  a pool of native threads.  The structure here is chosen with that in
 *  mind: every state change goes through one of the operations below, so
 *  there is a single place to make them atomic.  What changes then is the
 *  guarantee, not the shape -- see doc/CONCURRENCY.md.
 */

#ifndef ST_SCHED_H_INCLUDED
#define ST_SCHED_H_INCLUDED

#include "om.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  Layouts, confirmed against the version 2 sources:
 *
 *      Object -> Link                        'nextLink'
 *      Link -> Process                       'suspendedContext priority myList'
 *      SequenceableCollection -> LinkedList  'firstLink lastLink'
 *      LinkedList -> Semaphore               'excessSignals'
 *      Object -> ProcessorScheduler          'quiescentProcessLists activeProcess'
 */
#define ST_LINK_NEXT                0

#define ST_PROCESS_SUSPENDED_CONTEXT 1
#define ST_PROCESS_PRIORITY          2
#define ST_PROCESS_MY_LIST           3

#define ST_LIST_FIRST_LINK          0
#define ST_LIST_LAST_LINK           1

#define ST_SEMAPHORE_EXCESS_SIGNALS 2

#define ST_SCHEDULER_PROCESS_LISTS  0
#define ST_SCHEDULER_ACTIVE_PROCESS 1

/*  The scheduler object itself, from the guaranteed association.  */
st_oop      SCHED_scheduler(void);
st_oop      SCHED_active_process(void);
/*
 *  The image's activeProcess field, read and written only in a scheduler
 *  that has it, and nil, or no write, otherwise -- before the bootstrap
 *  makes Processor, or in an image file written otherwise (Bugs11
 *  SIDE-14).
 */
st_oop      SCHED_image_active_process(void);
void        SCHED_set_image_active_process(st_oop process);

/*  Blue Book list operations.  */
int         SCHED_is_empty_list(st_oop list);
/*  A Semaphore, or an instance of a subclass of one (Bugs6 SCHED-4).  */
int         SCHED_is_semaphore(st_oop object);
st_oop      SCHED_remove_first_link(st_oop list);
st_oop      SCHED_pending_process(void);
/*  Executing, nominated, taken, named, or linked on a process list.  */
int         SCHED_holds_process(st_oop p);
void        SCHED_add_last_link(st_oop link, st_oop list);

/*  Process state changes.  */
/*
 *  Take the first process off the highest-priority non-empty ready list,
 *  or nil.  Finding and taking are one step, under the ready lock -- two
 *  workers that both look and both take would run one process on two
 *  native threads.
 */
st_oop      SCHED_wake_highest_priority(void);

/*
 *  The two things ProcessorScheduler used to do to the ready lists from
 *  Smalltalk, done inside the VM under the ready lock instead.  While those
 *  methods walked the array themselves the lists could not be split per
 *  worker; asking the VM means the VM can keep the processes where it likes.
 *
 *  remove answers whether the process was waiting for the processor at all.
 *  Only its own priority's ready list is considered: a process waiting on a
 *  semaphore is not waiting for the processor, and taking it off that list
 *  would lose the signal it is waiting for.
 */
int         SCHED_remove_ready_process(st_oop process);
st_oop      SCHED_first_ready_process_at(st_int priority);

int         SCHED_sleep(st_oop process);     /*  the priority queued at, or 0  */
void        SCHED_resume(st_oop process);
void        SCHED_suspend_active(void);
void        SCHED_transfer_to(st_oop process);
void        SCHED_synchronous_signal(st_oop semaphore);
/*
 *  A signal that runs nothing: the first process waiting on the semaphore
 *  goes onto its ready list whatever its priority, or the signal is kept
 *  as an excess.  For a writer that is about to save the image and run no
 *  more, so that the process is saved ready (Bugs08 OM-18; see main.c).
 */
void        SCHED_signal_without_preempting(st_oop semaphore);

/*
 *  Signal a semaphore from outside Smalltalk -- from the SDL event pump, or
 *  a timer.  The signal is queued and delivered at the next process-switch
 *  check rather than applied immediately, because the interpreter may be
 *  midway through a bytecode.
 */
/*
 *  Answers 1 if the signal was queued and 0 if the queue was full and it
 *  was dropped.  The pump and the timer ignore the answer; the network
 *  I/O thread keeps its socket armed and tries again.
 */
int         SCHED_asynchronous_signal(st_oop semaphore);

/*  The same, as the hook the network layer takes: a token is an oop.  */
int         SCHED_signal_token(uintptr_t token);

/*
 *  Have the next drain of the asynchronous queue call OM_mourn_wake again:
 *  the finalization process's wake was refused by a full queue, and the
 *  debt it left must not wait for the next collection (Bugs08 SCHED-12).
 */
void        SCHED_mourn_wake_later(void);

/*
 *  Make the async queue's lock before starting a thread that will post
 *  to it, on the thread that starts it.
 */
void        SCHED_async_init(void);

/*  The queued semaphores, for the root walk.  */
void        SCHED_visit_async_roots(om_visit_fn visit);

/*
 *  Something outside the scheduler that will end a wait -- the network
 *  layer's armed sockets.  Asked, beside the delay timer, before the idle
 *  loop declares that nothing can ever run again.
 */
void        SCHED_set_external_wait_hook(int (*hook)(void));

/*
 *  The desktop's window, a wait of the same kind: `-run' installs a hook
 *  that answers whether the open window can still end one, and the idle
 *  loop goes on pumping it rather than declaring every process blocked
 *  (Bugs10 GUI-9).  SCHED_outside_wait_pending answers whether anything
 *  other than the window -- a delay, a socket -- is owed.
 */
void        SCHED_set_window_wait_hook(int (*hook)(void));
int         SCHED_outside_wait_pending(void);

/*
 *  Stop every worker at its next bytecode boundary or idle slice.  Safe
 *  from a signal handler: one atomic store.
 */
void        SCHED_request_stop(void);
int         SCHED_stop_requested(void);

/*
 *  Join the scheduler with no process of one's own -- what a `-serve'
 *  worker other than the first does.  Returns with a nomination pending
 *  for the interpreter loop to act on, or with st_vm.running cleared.
 */
void        SCHED_enter_idle(void);

/*
 *  Called once per bytecode.  Delivers queued asynchronous signals and
 *  performs any pending process switch.  This is also where the safepoint
 *  poll will live once threads arrive.
 */
void        SCHED_check_process_switch(void);
void    SCHED_release_nomination(void);   /*  a run that ends hands its nominee back  */

/*  Primitives 85 to 88.  */
int         SCHED_primitive_signal(void);
int         SCHED_primitive_yield(void);      /*  167  */
int         SCHED_primitive_wait(void);
int         SCHED_primitive_resume(void);
int         SCHED_primitive_suspend(void);

/*
 *  This system's own, for stopping a process from outside it.  231 brings
 *  a process to a stop wherever it is -- running on another worker
 *  included -- and answers where that was; 232 ends the caller's own
 *  process.  See the block above them in st_sched.c: they are the whole
 *  of Bugs3 B16, and what Process>>terminate, >>suspend and
 *  >>signalException: in lib/Concurrency are written over.
 */
int         SCHED_primitive_detach(void);            /*  231  */
int         SCHED_primitive_terminate_active(void);  /*  232  */
int         SCHED_end_active(void);     /*  232's end, from C (Bugs07 X-2)  */
int         SCHED_primitive_release(void);           /*  235  */
int         SCHED_primitive_set_priority(uint32_t argc); /*  237  */
/*  A C caller of the detach lets go of what it stopped (235 with false).  */
void        SCHED_release_process(st_oop process);

/*
 *  What each worker has in its hands, published for the others.  A row
 *  is claimed when a thread registers its interpreter and cleared when it
 *  unregisters; a worker that took its first process by hand rather than
 *  through a switch says so with SCHED_publish_active.
 */
void        SCHED_hands_register(unsigned slot);
void        SCHED_hands_unregister(void);
void        SCHED_publish_active(void);

/*
 *  Have this worker take the highest ready process at its next bytecode
 *  boundary if it outranks the running one: for a process the driver
 *  made active by hand (Bugs08 OM-18).
 */
void        SCHED_look_at_ready_lists(void);

/*
 *  This worker is going into a native call -- a database driver, a key
 *  derivation, a name lookup -- and will reach no bytecode until it
 *  returns; and it is back.  WORKER_enter_native and WORKER_leave_native
 *  say so, so that a wake does not spend its ask on a worker that cannot
 *  look (Bugs10 SCHED-7).
 */
void        SCHED_enter_native(void);
void        SCHED_leave_native(void);

/*
 *  The running process's suspendedContext set to the frame this worker
 *  is in, so that a collection does not find the frame it last parked in
 *  through the field (Bugs10 SIDE-47).  Called with the registers stored,
 *  as the worker parks for a safepoint, goes into a native call, or asks
 *  for a safepoint itself.
 */
void        SCHED_note_running_context(void);

/*
 *  Stop every other worker taking or running anything, wait until each
 *  has parked what it ran onto a ready list, and let them go again: what
 *  a snapshot needs so that the image it writes holds every process
 *  somewhere a reloaded worker can find it.  wait answers 0 if some
 *  worker had not parked within the timeout, in which case the snapshot
 *  is refused rather than written short a process.
 */
void        SCHED_freeze(void);
int         SCHED_wait_frozen(int64_t timeout_ns);
void        SCHED_thaw(void);
/*
 *  The holds a snapshot is written across (Bugs08 SCHED-6): published in
 *  the VM-state slot ST_VM_HELD_PROCESSES for the write, and emptied once
 *  it is over.  publish answers 0 if it could not make the Array, and the
 *  snapshot is then refused.  SCHED_reset takes again whatever holds an
 *  image was loaded with.
 */
int         SCHED_publish_holds(void);
void        SCHED_unpublish_holds(void);

/*  Set by primitive 93; signalled when input arrives.  */
/*
 *  The delay timer -- primitive 136.  See the block in st_sched.c for why
 *  it has to be a thread of its own rather than a poll in the idle loop.
 */
void        SCHED_signal_at_ms(st_oop semaphore, uint32_t target_ms);
int         SCHED_timer_pending(void);
st_oop      SCHED_timer_semaphore(void);

/*
 *  How long until the pending delay fires, in milliseconds; -1 when
 *  nothing is armed.  For the deadlock verdict, which used to say only
 *  that a timer was pending -- and "pending" told a reader nothing about
 *  whether the wait was a millisecond or three minutes.
 */
int64_t     SCHED_timer_remaining_ms(void);
void        SCHED_timer_stop(void);

void        SCHED_set_input_semaphore(st_oop semaphore);
st_oop      SCHED_input_semaphore(void);
int         SCHED_input_is_awaited(void);   /*  a process waits on it  */

/*
 *  Called while no process can run and the system is waiting on the timer.
 *
 *  An idling interpreter never returns to whoever called ST_interp_run, so
 *  without this the window is only serviced at the end of a bytecode slice
 *  -- and a slice that covers several delays covers seconds.  The hook is
 *  the host's chance to keep the screen honest while the image sleeps.
 */
void        SCHED_set_idle_hook(void (*hook)(void));

void        SCHED_reset(void);
/*
 *  For the tests: true once every lock SCHED_reset makes has been made.
 *  SCHED_reset makes them all before any worker exists, and each is made
 *  exactly once whoever gets there first (Bugs07 SCHED-8).
 */
int         SCHED_locks_made(void);

#ifdef __cplusplus
}
#endif

#endif  /*  ST_SCHED_H_INCLUDED  */
