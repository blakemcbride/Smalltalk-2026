/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Portability layer: native threads, mutexes, condition variables,
 *  thread-local storage, and timing.
 *
 *  We deliberately do NOT use C11 <threads.h>.  Apple does not ship it in
 *  any macOS SDK, and macOS is a required target.  This is a thin shim over
 *  pthreads on POSIX and the Win32 API on Windows, in the same spirit as
 *  Dynace's CRITICALSECTION abstraction but covering threads and condition
 *  variables as well.
 *
 *  Convention: functions returning int return 0 on success and -1 on
 *  failure.  Functions that cannot fail return void.
 */

#ifndef ST_PORT_H
#define ST_PORT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#if defined(_WIN32)
#define ST_WINDOWS      1
#else
#define ST_POSIX        1
#endif

/*
 *  A function that only the collector ever calls, and rarely: out of
 *  line, and out of the text the interpreter's loop and the allocation
 *  path run in, so that adding one does not move them.  Where they sit
 *  moves their speed whatever they run: 20 million `Array new: 1' took
 *  1 to 4% longer in four builds that placed the stack walk of Bugs10
 *  OM-1 (the bystander told by position) differently, each retiring the
 *  same 172 billion instructions, and the old source with two functions
 *  that nothing calls added took 0.6% less.  Out here it takes the time
 *  it took.  Nothing on other compilers.
 */
#if defined(__GNUC__)
#define ST_COLD         __attribute__((cold, noinline))
#else
#define ST_COLD
#endif

#ifdef ST_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*  Threads  */

#ifdef ST_WINDOWS
typedef HANDLE          st_thread;
typedef DWORD           st_thread_id;
#else
typedef pthread_t       st_thread;
typedef pthread_t       st_thread_id;
#endif

/*
 *  Thread bodies take a void * and return nothing.  Smalltalk workers never
 *  return a value to C; they signal completion through the object memory.
 */
typedef void (*st_thread_fn)(void *arg);

int             ST_thread_create(st_thread *t, st_thread_fn fn, void *arg);
int             ST_thread_join(st_thread t);
int             ST_thread_detach(st_thread t);
st_thread_id    ST_thread_self(void);
int             ST_thread_id_equal(st_thread_id a, st_thread_id b);
void            ST_thread_yield(void);

/*
 *  Best effort; used only to make debuggers and profilers readable.  Names
 *  are silently truncated on platforms with a length limit (15 chars on
 *  Linux).  Never fails in a way the caller should care about.
 */
void            ST_thread_set_name(const char *name);

/*  Number of CPUs available for scheduling.  Never returns less than 1.  */
int             ST_cpu_count(void);

/*  Mutexes  */

#ifdef ST_WINDOWS
typedef SRWLOCK             st_mutex;
#else
typedef pthread_mutex_t     st_mutex;
#endif

int     ST_mutex_init(st_mutex *m);
void    ST_mutex_destroy(st_mutex *m);
void    ST_mutex_lock(st_mutex *m);
void    ST_mutex_unlock(st_mutex *m);
int     ST_mutex_trylock(st_mutex *m);      /*  0 if acquired, -1 if not  */

/*  Condition variables  */

#ifdef ST_WINDOWS
typedef CONDITION_VARIABLE  st_cond;
#else
typedef pthread_cond_t      st_cond;
#endif

int     ST_cond_init(st_cond *c);
void    ST_cond_destroy(st_cond *c);
void    ST_cond_wait(st_cond *c, st_mutex *m);
int     ST_cond_timedwait(st_cond *c, st_mutex *m, int64_t ns);   /*  -1 on timeout  */
void    ST_cond_signal(st_cond *c);
void    ST_cond_broadcast(st_cond *c);

/*  Thread-local storage
 *
 *  Prefer the _Thread_local keyword for hot per-worker state; it is
 *  supported by gcc, clang and MSVC and costs far less than a key lookup.
 *  These dynamic keys exist for state whose lifetime needs a destructor.
 */

#ifdef ST_WINDOWS
typedef DWORD           st_tls_key;
#else
typedef pthread_key_t   st_tls_key;
#endif

int     ST_tls_create(st_tls_key *k, void (*destructor)(void *));
void    ST_tls_delete(st_tls_key k);
void   *ST_tls_get(st_tls_key k);
int     ST_tls_set(st_tls_key k, void *value);

/*  Time  */

/*  Monotonic nanoseconds; suitable for intervals, not wall clock.  */
int64_t ST_time_monotonic_ns(void);

/*
 *  The Smalltalk millisecond clock, in its two widths.  One counter, read
 *  two ways, and the two agree modulo 2^30 by construction.
 *
 *  One counter because there is one clock.  Primitive 99
 *  (Time>>millisecondClockInto:) read the monotonic counter and primitive
 *  135 (Squeak's millisecondClockValue) read milliseconds since 1901, and
 *  both called themselves the millisecond clock -- so the image computed a
 *  Delay's resumption time on one and the VM's timer compared it against
 *  the other, eight hours apart.  Every delay was already in the past and
 *  fired at once, which looks exactly like a delay that works until
 *  something measures it.
 *
 *  Monotonic because every caller is timing an interval --
 *  millisecondsToRun:, millisecondsSince:, uptime, a socket deadline --
 *  and none wants a wall clock that an operator can wind backwards.  Dates
 *  come from ST_time_smalltalk_ms and primitive 240 instead.
 *
 *  ST_time_ms_clock is the Blue Book's width: thirty bits, wrapping every
 *  12.43 days, which is what primitive 99 stores into four bytes and what
 *  primitive 136's target time is compared against.  ST_time_ms_wide is
 *  the same count unmasked, and it is what primitive 135 now answers.
 *
 *  The second one exists because the first one wraps and the image did not
 *  know it.  A Delay whose resumption time straddled the wrap was compared
 *  `resumptionTime <= now' against a clock that had just gone back to
 *  zero: never true again, so its waiter was never resumed, and the timing
 *  process -- the highest priority process in the image -- re-armed, woke,
 *  found nothing due and re-armed for ever.  On one worker that is the
 *  whole image hung, every 12.43 days of machine uptime (Bugs4 CHRON-1).
 *  Time millisecondsToRun: answered a negative number across the same
 *  boundary, and every socket deadline in lib/Network was computed the
 *  same unreduced way.
 *
 *  The repair could have been modular arithmetic in a dozen places in the
 *  image, each of which had to remember; widening the clock instead
 *  retires the question.  A SmallInteger here is 62 bits, so the wide
 *  clock runs for 146 million years, and the only place the narrow one is
 *  still needed is the four-byte word primitive 136 takes -- which
 *  Delay>>armTimer masks at the moment of arming, where the modulus is
 *  local and visible.
 */
uint32_t ST_time_ms_clock(void);
int64_t  ST_time_ms_wide(void);

/*
 *  Carry the millisecond clock across a snapshot: from now on both widths
 *  read on from `saved_ms', the wide clock's reading when the image being
 *  loaded was written, plus the time since `saved_wall_ms', the wall clock
 *  (ST_time_smalltalk_ms) at that same moment -- floored at none, so that
 *  a host whose wall clock is behind the writer's does not take the clock
 *  backwards.  Called by the image loader before any thread but the
 *  caller exists.  See ST_time_ms_wide (Bugs10 SCHED-10).
 */
void     ST_time_ms_continue(int64_t saved_ms, int64_t saved_wall_ms);

/*  Milliseconds since the Smalltalk-80 epoch (1 January 1901).  */
int64_t ST_time_smalltalk_ms(void);

/*
 *  Seconds from the Smalltalk-80 epoch (1 January 1901) to the Unix epoch
 *  (1 January 1970).  69 years = 25185 days, plus 17 leap days (1904 through
 *  1968), = 25202 days = 2177452800 seconds.  Note 1900 was not a leap year
 *  and in any case falls outside the range.  Here rather than in st_port.c
 *  because a file's modification time crosses the same gap.
 */
#define ST_EPOCH_OFFSET_SEC     INT64_C(2177452800)

void    ST_sleep_ns(int64_t ns);
/*
 *  How Windows' ST_sleep_ns turns nanoseconds into what its waits take --
 *  100 ns ticks for a waitable timer, milliseconds for Sleep -- rounding
 *  UP, so that a positive sleep is never a sleep of nothing (Bugs07
 *  FILES-7).  Portable, so tests/unit/test_port.c checks them everywhere.
 */
uint32_t ST_sleep_ms_rounded_up(int64_t ns);
int64_t  ST_sleep_100ns_ticks(int64_t ns);

/*
 *  The host's offset from UTC at this moment, in seconds, positive east of
 *  Greenwich: what primitive 219 answers.  Stored through `offset'; answers
 *  0 when the C library cannot say, 1 otherwise.  tm_gmtoff where the C
 *  library has it, ST_utc_offset_between on Windows, which has not.
 */
int     ST_local_utc_offset(long *offset);

/*
 *  The same offset, from the local and the UTC broken-down times of ONE
 *  instant: the difference of the two clock readings, the dates included.
 *  Portable C on purpose, so that the arithmetic the Windows build depends
 *  on is exercised by tests/unit/test_port.c on every platform, under as
 *  many zones as the host's database has (Bugs07 KERNA-3).
 */
struct tm;
long    ST_utc_offset_between(const struct tm *local, const struct tm *utc);
/*
 *  Give the C allocator's free pages back to the operating system, where
 *  the allocator has such a thing to do (glibc's malloc_trim); a no-op
 *  elsewhere.  The collector calls it once per collection (Bugs6 OM-4).
 */
void    ST_memory_trim(void);

/*
 *  Address space reserved once and made usable a piece at a time, so that
 *  an array can grow without ever moving.
 *
 *  ST_vm_reserve takes `bytes' of address space and nothing else -- no
 *  memory, no commit charge, and every access to it faults -- answering
 *  NULL when the platform will not give that much.  ST_vm_commit makes
 *  the first `bytes' of a reservation readable and writable, zero-filled
 *  where nothing has been written before; asking again for a longer
 *  prefix extends it and leaves what was already there.  ST_vm_release
 *  gives the whole reservation back.  `bytes' is rounded up to whole pages
 *  by each of them.  mmap and mprotect on POSIX, VirtualAlloc with
 *  MEM_RESERVE and then MEM_COMMIT on Windows.  The object table and its
 *  counts are reserved this way so that a thread the safepoint does not
 *  park can index them while they grow (Bugs07 OM-8).
 */
void   *ST_vm_reserve(size_t bytes);
int     ST_vm_commit(void *base, size_t bytes);
void    ST_vm_release(void *base, size_t bytes);

/*  Files
 *
 *  The two operations a snapshot writer needs that C leaves to the
 *  platform.  ST_file_sync pushes a stream's buffered bytes through the
 *  kernel to the device, so that a rename which follows it never publishes
 *  a file whose tail is still in a cache.  ST_file_replace renames `from'
 *  over `to' in one step, replacing an existing `to': POSIX rename does
 *  that and Win32's does not, so the Windows half is MoveFileEx with
 *  MOVEFILE_REPLACE_EXISTING.  Both are here so that OM_image_save, which
 *  is what needs them, can be written once; see the note there on why a
 *  snapshot is never written in place (Bugs3 B10).
 */
int     ST_file_sync(FILE *f);
int     ST_file_replace(const char *from, const char *to);
/*
 *  Take an exclusive lock on the file at `path', creating it if need be,
 *  and keep it until the process ends: 1 when this process now holds it;
 *  0 when it is held already -- by another process, or through another
 *  descriptor of this one; -1, with errno, when the file cannot be opened
 *  or the lock cannot be asked for.  Nothing ever lets it go but the end
 *  of the process, which the system does whatever way the process ends.
 *
 *  For the Windows half of the one-st2026-per-image refusal (Bugs07
 *  FILES-11): main.c locks `<changes file>.lock' with it there.  POSIX
 *  locks the changes file itself, with an flock that condenseChanges
 *  carries to the file that replaces it (src/main.c, prim.c), and does not
 *  use this; the POSIX half is here so that the contract -- the first
 *  taker holds, a second is refused -- is exercised by tests/unit/
 *  test_port.c on every platform, as it cannot be on Windows here.
 */
int     ST_file_lock_for_life(const char *path);

/*
 *  File names are UTF-8, on every platform.
 *
 *  A String holds the UTF-8 of its text, and POSIX file systems take
 *  bytes, so there a name is passed as it is and these are fopen, remove
 *  and stat.  Windows names files in UTF-16, and every narrow call --
 *  fopen, the CRT's _open, the -A functions -- converts from the ANSI code
 *  page, which is 1252 on a Western install: the bytes of `café' named
 *  `cafÃ©', and a listed name outside the code page came back as `?'.
 *  st2026.exe's manifest makes the code page UTF-8, but only Windows 10
 *  1903 and later read it (Bugs07 FILES-10).  So on Windows every path
 *  goes through these to the -W calls, converted here, and the code page
 *  no longer matters (Bugs07 X-24).
 *
 *  ST_wide_from_utf8 answers a malloc'd UTF-16 copy, or NULL with errno.
 *  Text that is not UTF-8 -- a String holding Latin-1 bytes, which named
 *  the file it meant through the old -A calls on a 1252 system -- is read
 *  in the ANSI code page instead, so that it still names that file.
 *  ST_utf8_from_wide answers a malloc'd UTF-8 copy, or NULL.
 *
 *  ST_path_kind: 1 for a directory, 0 for anything else that is there,
 *  -1 with errno when there is nothing; `size' (when not NULL) gets the
 *  length.  stat() on POSIX, GetFileAttributesExW on Windows.
 *
 *  ST_utf8_arguments: the command line as UTF-8.  The CRT builds argv in
 *  the ANSI code page; when that is not UTF-8 this rebuilds it from the
 *  UTF-16 command line.  Elsewhere it answers argv.
 */
#ifdef ST_WINDOWS
FILE   *ST_fopen(const char *path, const char *mode);
int     ST_remove(const char *path);
wchar_t *ST_wide_from_utf8(const char *text);
char   *ST_utf8_from_wide(const wchar_t *text);
#else
#define ST_fopen        fopen
#define ST_remove       remove
#endif
int     ST_path_kind(const char *path, int64_t *size);
char  **ST_utf8_arguments(int argc, char **argv);

/*
 *  A number a person set in the environment: 0 when the variable is unset
 *  or empty, 1 with *out set when it is a whole decimal number from 0 to
 *  `most', and -1 when it is anything else -- `abc', `1e5', `200k', `-5',
 *  `12 ', a number past `most'.  strtoul alone read `abc' as 0 and `1e5'
 *  as 1 and said nothing, so a limit written the way people write limits
 *  turned a guard off or into nonsense (Bugs08 DOCS-4).  The caller says
 *  what it used instead; this only answers whether there was a number.
 */
int     ST_env_number(const char *name, unsigned long long most,
                      unsigned long long *out);

/*
 *  Whether an on/off switch in the environment is on: set to anything but
 *  nothing or `0'.  Every trace and log switch tested whether the variable
 *  was there at all, so the way a script turns one off -- ST_EVAL_TRACE=0,
 *  or ST_GC_LOG= to clear it -- turned it on: ST_EVAL_TRACE=0 printed the
 *  bytecode trace (Bugs08 DOCS-8).  Every switch is read through this.
 */
int     ST_env_switch(const char *name);

#ifdef __cplusplus
}
#endif

#endif  /*  ST_PORT_H  */
