/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  ODBC.  See st_odbc.h for what this is and why it is shaped this way.
 */

#include "st_odbc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ST_HAVE_ODBC

#include "worker.h"
#include "st_port.h"
#include "st_atomic.h"

#include <sql.h>
#include <sqlext.h>
#include <sqltypes.h>

/*
 *  How many at once.
 *
 *  A connection is per worker by design -- Kiss's own documentation says one
 *  per thread, and that is exactly this system's shape -- so the connection
 *  table only has to be as large as the machine is wide, with room for the
 *  pools an application builds on top.  Statements are per cursor and there
 *  are many more of them.  Both are fixed because a table that grows needs a
 *  lock held across the growth, and every handle a caller is holding would
 *  have to be an index into something that moved.
 */
#define ST_ODBC_MAX_CONNECTIONS     64
#define ST_ODBC_MAX_STATEMENTS      1024

/*  Long enough for a driver's diagnostic and the SQLSTATE in front of it.  */
#define ST_ODBC_ERROR_MAX           1024

/*
 *  The first read of a value asks for this much and grows only if the driver
 *  says it truncated.  Large enough that ordinary columns are one call, small
 *  enough that a thousand-column fetch is not megabytes of idle buffer.
 */
#define ST_ODBC_VALUE_INITIAL       4096

/*
 *  One bound parameter.
 *
 *  THE ADDRESS OF THIS STRUCT MUST NOT CHANGE while the statement lives.
 *  SQLBindParameter records `&indicator' and the driver reads it later, at
 *  SQLExecute -- so a parameter that moves after being bound leaves the
 *  driver reading freed memory.  That is why a statement holds an array of
 *  POINTERS to these rather than an array of these: growing the array to
 *  make room for parameter N moves the array, and would move every
 *  indicator bound before it.
 *
 *  Found by adding DbParallelTest, which crashed inside the SQLite driver's
 *  own memmove.  The crash was the loud symptom; the quiet one is worse.  A
 *  stale indicator is a wrong LENGTH, so with this bug in place two
 *  single-threaded tests that had passed all along begin failing:
 *
 *      expected 'Alan' but got 'Al'
 *      expected 'Ada'  but got 'Ad'
 *
 *  String parameters were being stored truncated -- silently, into the
 *  database, permanently.
 *
 *  It had been latent for as long as the code existed.  realloc usually
 *  grows in place, so every earlier run bound its three and five parameters
 *  without anything moving; a test that runs four processes at once changed
 *  the heap enough to make realloc relocate, and the failures then appeared
 *  in tests that had nothing to do with concurrency.  AddressSanitizer does
 *  not catch it -- its allocator does not relocate where glibc's does.
 */
typedef struct {
    unsigned char  *data;           /*  the bound bytes, ours to keep     */
    size_t          capacity;
    SQLLEN          indicator;      /*  read by the driver at execute     */
    int             bound;
} st_odbc_param;

typedef struct {
    SQLSMALLINT     sql_type;
    SQLLEN          size;
    SQLSMALLINT     decimal_digits;
    SQLSMALLINT     nullable;
    char            name[256];      /*  SQL Server's limit is 128 (Bugs6 FILES-10)  */
} st_odbc_column;

typedef struct {
    int             in_use;
    uint64_t        serial;         /*  of the claim holding the slot     */
    st_odbc_handle  connection;     /*  which connection owns it          */
    SQLHSTMT        handle;

    st_odbc_param **params;         /*  pointers: see st_odbc_param  */
    unsigned        param_count;

    st_odbc_column *columns;
    unsigned        column_count;
    int             described;      /*  columns filled in yet             */

    unsigned char  *value;          /*  the buffer st_odbc_value points into  */
    size_t          value_capacity;
} st_odbc_statement;

typedef struct {
    int             in_use;
    uint64_t        serial;         /*  of the claim holding the slot     */
    SQLHDBC         handle;
} st_odbc_connection;

static SQLHENV              environment;
static st_atomic_int        environment_ready;      /*  0, or 1 once the environment is up (Bugs6 FILES-9)  */

static st_odbc_connection   connections[ST_ODBC_MAX_CONNECTIONS];
static st_odbc_statement    statements[ST_ODBC_MAX_STATEMENTS];

/*
 *  What a handle is made of (Bugs6 FILES-1): the slot in its low bits and
 *  the serial of the claim above them.  Eleven bits of slot hold the 1024
 *  statements with room over; the serial has the other fifty-two of a
 *  non-negative int64, which the image holds as a SmallInteger while it
 *  stays under 2^62 -- 2^41 milliseconds of serials at 1024 a millisecond,
 *  until the year 2095 or so; see claim_serial -- and as a
 *  LargePositiveInteger after that, which prim.c reads back just the same.
 */
#define ST_ODBC_SLOT_BITS           11
#define ST_ODBC_SLOT_MASK           ((1 << ST_ODBC_SLOT_BITS) - 1)

/*
 *  The next serial to hand out, under table_lock.
 *
 *  SEEDED FROM THE CLOCK, because a serial that counted from one in every
 *  process would come round again: a resumed image's stale handle says
 *  "slot 0, claim 1", and the new life's first connect IS slot 0, claim 1.
 *  The seed is the millisecond this process first touched the tables,
 *  counted from the start of 2026 and multiplied by 1024, and every claim
 *  takes the next number.  No process claims a thousand handles in one
 *  millisecond -- each is a lock and a driver call, and SQLPrepare alone
 *  is tens of microseconds -- so a process's last serial is always below
 *  the seed of any process that starts after it, and the handles a
 *  snapshot carries are never the handles the life that resumes it makes.
 *  Two lives that overlap in time have separate tables and separate
 *  numbers, and neither holds the other's handles.
 *
 *  Not the pid, which is sixteen bits on some systems and is reused; not a
 *  random number, which is not an argument.  The clock going backwards --
 *  a machine whose date is reset to before a snapshot was taken -- is the
 *  one way this can repeat, and it would take a reset to the same
 *  millisecond.
 */
#define ST_ODBC_SERIAL_EPOCH_MS     INT64_C(3944678400000)   /*  2026-01-01  */
#define ST_ODBC_SERIALS_PER_MS      1024

static uint64_t             next_serial;

static uint64_t
claim_serial(void)
{
    if (next_serial == 0) {
        int64_t     ms = ST_time_smalltalk_ms() - ST_ODBC_SERIAL_EPOCH_MS;

        if (ms < 1)
            ms = 1;                     /*  a clock set before 2026  */
        next_serial = (uint64_t) ms * ST_ODBC_SERIALS_PER_MS;
    }
    return next_serial++;
}

static st_odbc_handle
make_handle(int slot, uint64_t serial)
{
    return (st_odbc_handle) ((serial << ST_ODBC_SLOT_BITS) | (uint64_t) slot);
}

/*
 *  One lock, over the two tables and nothing else.
 *
 *  It is taken to find or claim a slot and released before any ODBC call is
 *  made, so a worker blocked in the driver holds nothing another worker
 *  wants.  Holding it across SQLExecute would serialise every database call
 *  in the image onto one at a time, which is the precise opposite of the
 *  point of this system.
 */
static st_mutex             table_lock;
static st_atomic_int        table_lock_state;       /*  0 fresh, 1 being made, 2 up (Bugs6 FILES-9)  */

/*
 *  Per thread, because the failure a caller wants explained is the one their
 *  own call just had.  A shared last-error is a race that reports another
 *  worker's problem as yours, and does it only under load.
 */
static _Thread_local char   error_text[ST_ODBC_ERROR_MAX];

/*
 *  And the SQLSTATE of that failure on its own, when a driver gave one
 *  (Bugs08 FILES-18).  It is in error_text too, in brackets after the
 *  name of the call that failed, behind whatever sentence the image puts
 *  in front -- `the statement would not execute: SQLExecute: [23000] ...'
 *  -- and a caller told to match on it had to scrape it out of the middle
 *  of a sentence.  Empty for a failure no driver described.
 */
static _Thread_local char   error_state[6];

/*  ----------  Errors  ----------  */

static void
clear_error(void)
{
    error_text[0] = '\0';
    error_state[0] = '\0';
}

static void
set_error(const char *text)
{
    size_t  n = strlen(text);

    error_state[0] = '\0';

    if (n >= sizeof error_text)
        n = sizeof error_text - 1;
    memcpy(error_text, text, n);
    error_text[n] = '\0';
}

/*
 *  Pull the driver's own diagnostic out of a handle.
 *
 *  Record one and only one.  A failing statement often carries several, the
 *  first being the real fault and the rest being the driver narrating its
 *  recovery, and a caller shown all of them reads the last -- which is the
 *  least informative.  SQLSTATE is kept in front because it is the part that
 *  is the same across drivers and therefore the part worth matching on.
 */
static void
record_diagnostic(SQLSMALLINT type, SQLHANDLE handle, const char *what)
{
    SQLCHAR         state[6];
    SQLCHAR         message[SQL_MAX_MESSAGE_LENGTH];
    SQLINTEGER      native = 0;
    SQLSMALLINT     length = 0;
    char            buffer[ST_ODBC_ERROR_MAX];

    state[0] = '\0';
    message[0] = '\0';
    if (handle != SQL_NULL_HANDLE
     && SQL_SUCCEEDED(SQLGetDiagRec(type, handle, 1, state, &native,
                                    message, sizeof message, &length))) {
        snprintf(buffer, sizeof buffer, "%s: [%s] %s",
                 what, (const char *) state, (const char *) message);
    } else {
        snprintf(buffer, sizeof buffer, "%s failed, and the driver "
                                        "reported no diagnostic", what);
        state[0] = '\0';
    }
    set_error(buffer);
    memcpy(error_state, state, sizeof error_state);
    error_state[sizeof error_state - 1] = '\0';
}

/*
 *  Record an error the caller found before any driver was asked -- a
 *  text with a NUL in it, which prim.c refuses on the way in (Bugs6
 *  FILES-10) -- so that ST_odbc_last_error says what was wrong.
 */
void
ST_odbc_set_error(const char *text)
{
    set_error(text);
}

const char *
ST_odbc_last_error(void)
{
    return error_text;
}

const char *
ST_odbc_last_state(void)
{
    return error_state;
}

int
ST_odbc_available(void)
{
    return 1;
}

/*  ----------  Blocking calls  ----------  */

/*
 *  Every ODBC call that can wait on a server goes through one of these.
 *
 *  They exist as functions rather than as a macro around each call site so
 *  that the set of calls this system considers blocking is a list one can
 *  read, and so that adding a call means adding it here rather than
 *  remembering to bracket it.  See the note in worker.h: nothing between
 *  enter and leave may touch the object memory, and nothing here does --
 *  these take C buffers only.
 */
static SQLRETURN
blocking_driver_connect(SQLHDBC dbc, SQLCHAR *in, SQLCHAR *out, SQLSMALLINT max,
                        SQLSMALLINT *out_length)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLDriverConnect(dbc, NULL, in, SQL_NTS, out, max, out_length,
                         SQL_DRIVER_NOPROMPT);
    WORKER_leave_native();
    return r;
}

static SQLRETURN
blocking_disconnect(SQLHDBC dbc)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLDisconnect(dbc);
    WORKER_leave_native();
    return r;
}

/*
 *  ----------  The statements workers wait on  ----------
 *
 *  A stop has to be able to reach a worker inside the driver (Bugs10
 *  FILES-9).  The pool's stop joins every worker thread, and a worker in
 *  SQLExecute sees the stop only when the driver returns -- after SQLite's
 *  driver has retried a locked database for its whole Timeout (100 s by
 *  default), or PostgreSQL has waited on a row lock for as long as
 *  lock_timeout, unset by default.  A SIGTERM was answered 37 s later, and
 *  two of them with the default Timeout not within 130 s.
 *
 *  So each worker says here which statement it is waiting on, for as long
 *  as it waits, and ST_odbc_cancel_waits sends SQLCancel to every one --
 *  the ODBC call for cancelling a function running on a statement on
 *  another thread.  A driver that honours it (psqlODBC cancels the query
 *  on the server, as MySQL's driver kills it) answers the call SQL_ERROR,
 *  HY008, the worker reports it as any failure, and at its next bytecode
 *  it sees the stop.  SQLite's driver answers the SQLCancel with success
 *  and goes on waiting -- measured, its insert behind a locked database
 *  still waited its 40 s -- and so does a connection-level wait (a
 *  connect, a commit), which no SQLCancel reaches: WORKER_stop_within
 *  bounds those.
 *
 *  Indexed by the worker's place in the pool; a thread that is no worker
 *  is not stopped by the pool and does not say.  Each slot under a spin
 *  lock of its own, so that a statement is never cancelled after its
 *  worker has stopped waiting on it and may be freeing it -- the worker
 *  takes its slot back under the lock before it does anything else with
 *  the handle -- and so that workers fetching rows side by side, each a
 *  slot taken and given back per row, never meet at one lock: only the
 *  stop takes another worker's.
 */
typedef struct {
    st_atomic_int   spin;
    SQLHSTMT        stmt;
} waiting_slot;

static waiting_slot     waiting_on[ST_MAX_WORKERS];

static void
waiting_lock(waiting_slot *w)
{
    for (;;) {
        int     expected = 0;

        if (ST_cas_strong(&w->spin, &expected, 1))
            return;
        ST_thread_yield();
    }
}

static void
waiting_unlock(waiting_slot *w)
{
    ST_store_release(&w->spin, 0);
}

/*  Answers the slot to give back, or -1.  */
static int
wait_begin(SQLHSTMT stmt)
{
    st_worker  *self = WORKER_self();

    if (!self || self->index >= ST_MAX_WORKERS)
        return -1;
    waiting_lock(&waiting_on[self->index]);
    waiting_on[self->index].stmt = stmt;
    waiting_unlock(&waiting_on[self->index]);
    return (int) self->index;
}

static void
wait_end(int slot)
{
    if (slot < 0)
        return;
    waiting_lock(&waiting_on[slot]);
    waiting_on[slot].stmt = SQL_NULL_HSTMT;
    waiting_unlock(&waiting_on[slot]);
}

void
ST_odbc_cancel_waits(void)
{
    unsigned    i;

    for (i = 0; i < ST_MAX_WORKERS; ++i) {
        waiting_lock(&waiting_on[i]);
        if (waiting_on[i].stmt != SQL_NULL_HSTMT)
            (void) SQLCancel(waiting_on[i].stmt);
        waiting_unlock(&waiting_on[i]);
    }
}

static SQLRETURN
blocking_prepare(SQLHSTMT stmt, SQLCHAR *sql)
{
    SQLRETURN   r;
    int         slot = wait_begin(stmt);

    WORKER_enter_native();
    r = SQLPrepare(stmt, sql, SQL_NTS);
    WORKER_leave_native();
    wait_end(slot);
    return r;
}

static SQLRETURN
blocking_execute(SQLHSTMT stmt)
{
    SQLRETURN   r;
    int         slot = wait_begin(stmt);

    WORKER_enter_native();
    r = SQLExecute(stmt);
    WORKER_leave_native();
    wait_end(slot);
    return r;
}

/*
 *  Closing a cursor can go to the server: a driver that streams its rows
 *  (TDS, a MySQL result not stored) reads and drops what is still on the
 *  wire before the statement is free again (Bugs10 FILES-1).
 */
static SQLRETURN
blocking_close_cursor(SQLHSTMT stmt)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLFreeStmt(stmt, SQL_CLOSE);
    WORKER_leave_native();
    return r;
}

static SQLRETURN
blocking_execute_direct(SQLHSTMT stmt, SQLCHAR *sql)
{
    SQLRETURN   r;
    int         slot = wait_begin(stmt);

    WORKER_enter_native();
    r = SQLExecDirect(stmt, sql, SQL_NTS);
    WORKER_leave_native();
    wait_end(slot);
    return r;
}

/*
 *  Fetch blocks, and it is the one people forget.
 *
 *  A driver reads rows in blocks, so most fetches answer from memory and a
 *  minority go to the server -- which means the stall is rare, large, and
 *  arrives in the middle of a loop that looks local.  Bracketing every fetch
 *  costs two uncontended mutex operations per row against that.
 */
static SQLRETURN
blocking_fetch(SQLHSTMT stmt)
{
    SQLRETURN   r;
    int         slot = wait_begin(stmt);

    WORKER_enter_native();
    r = SQLFetch(stmt);
    WORKER_leave_native();
    wait_end(slot);
    return r;
}

static SQLRETURN
blocking_get_data(SQLHSTMT stmt, SQLUSMALLINT column, SQLSMALLINT c_type,
                  SQLPOINTER buffer, SQLLEN capacity, SQLLEN *indicator)
{
    SQLRETURN   r;
    int         slot = wait_begin(stmt);

    WORKER_enter_native();
    r = SQLGetData(stmt, column, c_type, buffer, capacity, indicator);
    WORKER_leave_native();
    wait_end(slot);
    return r;
}

static SQLRETURN
blocking_end_transaction(SQLHDBC dbc, SQLSMALLINT how)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLEndTran(SQL_HANDLE_DBC, dbc, how);
    WORKER_leave_native();
    return r;
}

/*
 *  The four below are the ones it is tempting to leave out, because they
 *  look local.  Each of them reaches the server on at least one supported
 *  driver:
 *
 *      SQLFreeHandle on a statement frees a server-side cursor.
 *      SQLSetConnectAttr(CURRENT_CATALOG) is a USE, which is a statement.
 *      SQLGetInfo answers from a cache on most drivers and asks on some.
 *      SQLDescribeCol is local after an execute on most drivers, and is a
 *      round trip on the ones that describe lazily.
 *
 *  "Most drivers" is the whole problem: a call that blocks on one machine
 *  and not another produces a safepoint that stalls only in production.
 *  Bracketing costs two uncontended mutex operations, which is nothing
 *  beside any of these, so the rule here is that every call crossing into
 *  the driver manager is bracketed unless it demonstrably cannot block --
 *  and SQLBindParameter, SQLAllocHandle, SQLGetDiagRec, SQLNumResultCols
 *  and SQLRowCount are the ones that meet that bar, because each of them
 *  reads or writes client-side state the driver already holds.
 */
static SQLRETURN
blocking_free_statement(SQLHSTMT stmt)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    WORKER_leave_native();
    return r;
}

static SQLRETURN
blocking_set_connect_attr(SQLHDBC dbc, SQLINTEGER attribute, SQLPOINTER value,
                          SQLINTEGER length)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLSetConnectAttr(dbc, attribute, value, length);
    WORKER_leave_native();
    return r;
}

/*
 *  And its reading twin, which looks local and is not (Bugs10 FILES-13).
 *  MySQL Connector/ODBC answers SQL_ATTR_CONNECTION_DEAD with a
 *  mysql_ping and SQL_ATTR_CURRENT_CATALOG with a SELECT DATABASE(), each
 *  a round trip to the server -- and RestConnectionPool>>release: asks
 *  isAlive of every connection handed back, once per request that used
 *  the database, so a slow or unreachable server held every collection,
 *  and every worker with it, for as long as the ping waited.  SQLite and
 *  psqlODBC answer both from memory, which is why the two calls stood
 *  bare.
 */
static SQLRETURN
blocking_get_connect_attr(SQLHDBC dbc, SQLINTEGER attribute, SQLPOINTER value,
                          SQLINTEGER length, SQLINTEGER *out_length)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLGetConnectAttr(dbc, attribute, value, length, out_length);
    WORKER_leave_native();
    return r;
}

static SQLRETURN
blocking_get_info(SQLHDBC dbc, SQLUSMALLINT info, SQLPOINTER out,
                  SQLSMALLINT max, SQLSMALLINT *length)
{
    SQLRETURN   r;

    WORKER_enter_native();
    r = SQLGetInfo(dbc, info, out, max, length);
    WORKER_leave_native();
    return r;
}

static SQLRETURN
blocking_describe_column(SQLHSTMT stmt, SQLUSMALLINT column, SQLCHAR *name,
                         SQLSMALLINT name_max, SQLSMALLINT *name_length,
                         SQLSMALLINT *type, SQLULEN *size,
                         SQLSMALLINT *digits, SQLSMALLINT *nullable)
{
    SQLRETURN   r;
    int         slot = wait_begin(stmt);

    WORKER_enter_native();
    r = SQLDescribeCol(stmt, column, name, name_max, name_length, type, size,
                       digits, nullable);
    WORKER_leave_native();
    wait_end(slot);
    return r;
}

/*
 *  The catalogue calls run a query against the database's own dictionary and
 *  block exactly as any other query does.  All four have the same shape, so
 *  they share one wrapper and pass what differs.
 */
typedef SQLRETURN (*catalogue_call)(SQLHSTMT, SQLCHAR *, SQLCHAR *, SQLCHAR *,
                                    SQLCHAR *);

/*  ----------  The tables  ----------  */

static void
lock_tables(void)
{
    if (ST_load_acquire(&table_lock_state) == 2)
        ST_mutex_lock(&table_lock);
}

static void
unlock_tables(void)
{
    if (ST_load_acquire(&table_lock_state) == 2)
        ST_mutex_unlock(&table_lock);
}

/*
 *  The environment, made once.
 *
 *  Not made at start-up: a system that never opens a database should not
 *  load a driver manager, and on a machine with no odbc.ini the allocation
 *  is exactly where the honest failure belongs -- at the first connect, with
 *  a message, rather than at boot.
 */
static int
ensure_environment(void)
{
    SQLHENV     env = SQL_NULL_HENV;

    if (ST_load_acquire(&environment_ready))
        return 0;

    /*
     *  The table lock is made exactly once, by whichever worker wins a
     *  compare-and-swap on a three-state flag -- 0 fresh, 1 being made,
     *  2 up -- and every other worker waits for 2.  It was a plain int
     *  read and written outside any lock, so two workers whose first
     *  connect ran at the same instant could both initialise the mutex,
     *  the second after the first had taken it (Bugs6 FILES-9).  The
     *  same shape as NET_init's.
     */
    for (;;) {
        int     expected = 0;

        if (ST_load_acquire(&table_lock_state) == 2)
            break;
        if (ST_cas_strong(&table_lock_state, &expected, 1)) {
            if (ST_mutex_init(&table_lock) != 0) {
                ST_store_release(&table_lock_state, 0);
                set_error("could not create the ODBC table lock");
                return -1;
            }
            ST_store_release(&table_lock_state, 2);
            break;
        }
        ST_thread_yield();
    }

    lock_tables();
    if (ST_load_acquire(&environment_ready)) {  /*  another worker won  */
        unlock_tables();
        return 0;
    }
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) {
        unlock_tables();
        set_error("no ODBC environment: the driver manager could not "
                  "allocate one");
        return -1;
    }
    /*
     *  Declaring ODBC 3 is not optional.  A driver manager told nothing
     *  assumes version 2, where the date and time type codes are different
     *  numbers -- SQL_DATE was 9 and is now 91 -- and every timestamp column
     *  would be read as something else.
     */
    if (!SQL_SUCCEEDED(SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION,
                                     (SQLPOINTER) SQL_OV_ODBC3, 0))) {
        record_diagnostic(SQL_HANDLE_ENV, env, "SQLSetEnvAttr(ODBC_VERSION)");
        SQLFreeHandle(SQL_HANDLE_ENV, env);
        unlock_tables();
        return -1;
    }
    environment = env;
    ST_store_release(&environment_ready, 1);
    unlock_tables();
    return 0;
}

/*
 *  The slot a handle names, if it is still that handle's: a slot in use
 *  whose claim is the one the handle was made from.  Anything else -- a
 *  negative, a slot past the table, an empty slot, or a slot filled since
 *  by a later claim -- is NULL, and the caller says "no such ...".  Under
 *  table_lock, as every reader of the tables is.
 */
static st_odbc_connection *
connection_at(st_odbc_handle handle)
{
    int         index;
    uint64_t    serial;

    if (handle < 0)
        return NULL;
    index  = (int) (handle & ST_ODBC_SLOT_MASK);
    serial = (uint64_t) handle >> ST_ODBC_SLOT_BITS;
    if (index >= ST_ODBC_MAX_CONNECTIONS)
        return NULL;
    if (!connections[index].in_use || connections[index].serial != serial)
        return NULL;
    return &connections[index];
}

static st_odbc_statement *
statement_at(st_odbc_handle handle)
{
    int         index;
    uint64_t    serial;

    if (handle < 0)
        return NULL;
    index  = (int) (handle & ST_ODBC_SLOT_MASK);
    serial = (uint64_t) handle >> ST_ODBC_SLOT_BITS;
    if (index >= ST_ODBC_MAX_STATEMENTS)
        return NULL;
    if (!statements[index].in_use || statements[index].serial != serial)
        return NULL;
    return &statements[index];
}

/*
 *  A connection handle, or SQL_NULL_HDBC with the error already set.
 *
 *  The lookup is under the lock and the handle is copied out, so the caller
 *  makes its ODBC call holding nothing.  A connection cannot be closed out
 *  from under it by another worker without that worker also being wrong --
 *  closing a connection another worker is using is a program error, not a
 *  race this layer can paper over -- but the TABLE stays consistent.
 */
static SQLHDBC
connection_handle(st_odbc_handle index)
{
    st_odbc_connection *c;
    SQLHDBC             handle = SQL_NULL_HDBC;

    lock_tables();
    c = connection_at(index);
    if (c)
        handle = c->handle;
    unlock_tables();
    if (handle == SQL_NULL_HDBC)
        set_error("no such database connection");
    return handle;
}

static SQLHSTMT
statement_handle(st_odbc_handle index)
{
    st_odbc_statement  *s;
    SQLHSTMT            handle = SQL_NULL_HSTMT;

    lock_tables();
    s = statement_at(index);
    if (s)
        handle = s->handle;
    unlock_tables();
    if (handle == SQL_NULL_HSTMT)
        set_error("no such statement");
    return handle;
}

/*  ----------  Statements  ----------  */

static void
free_statement_slot(st_odbc_statement *s)
{
    unsigned    i;

    if (s->params) {
        for (i = 0; i < s->param_count; ++i)
            if (s->params[i]) {
                free(s->params[i]->data);
                free(s->params[i]);
            }
        free(s->params);
    }
    free(s->columns);
    free(s->value);
    memset(s, 0, sizeof *s);
}

static st_odbc_handle
claim_statement(st_odbc_handle connection, SQLHSTMT handle)
{
    int     i;

    lock_tables();
    for (i = 0; i < ST_ODBC_MAX_STATEMENTS; ++i) {
        if (!statements[i].in_use) {
            uint64_t    serial = claim_serial();

            memset(&statements[i], 0, sizeof statements[i]);
            statements[i].in_use     = 1;
            statements[i].serial     = serial;
            statements[i].connection = connection;
            statements[i].handle     = handle;
            unlock_tables();
            return make_handle(i, serial);
        }
    }
    unlock_tables();
    set_error("too many open statements");
    return -1;
}

/*
 *  A new statement on a connection, allocated and registered, or -1.
 *
 *  Shared by prepare and by the four catalogue calls, all of which produce a
 *  statement the caller then fetches from.
 */
static st_odbc_handle
new_statement(st_odbc_handle connection, SQLHDBC dbc, SQLHSTMT *out)
{
    SQLHSTMT        stmt = SQL_NULL_HSTMT;
    st_odbc_handle  id;

    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc, "SQLAllocHandle(STMT)");
        return -1;
    }
    id = claim_statement(connection, stmt);
    if (id < 0) {
        blocking_free_statement(stmt);
        return -1;
    }
    *out = stmt;
    return id;
}

/*
 *  Free a statement this file has just failed to make, keeping the error
 *  that says why (Bugs08 FILES-5).
 *
 *  The failure paths of ST_odbc_prepare and the catalogue queries record
 *  the driver's diagnostic and then free the statement, and they freed it
 *  through ST_odbc_close_statement, whose first act is clear_error: the
 *  text was gone before the image asked for it, and every statement the
 *  driver refused to prepare -- with SQLite every SELECT naming a table
 *  or column that is not there, every syntax error, two statements in
 *  one -- was raised as a DbError with no words at all.
 */
static int discard_statement(st_odbc_handle statement);

int
ST_odbc_close_statement(st_odbc_handle statement)
{
    clear_error();
    return discard_statement(statement);
}

static int
discard_statement(st_odbc_handle statement)
{
    st_odbc_statement  *s;
    SQLHSTMT            handle = SQL_NULL_HSTMT;

    lock_tables();
    s = statement_at(statement);
    if (s) {
        handle = s->handle;
        free_statement_slot(s);             /*  clears in_use  */
    }
    unlock_tables();
    if (handle == SQL_NULL_HSTMT) {
        /*
         *  Closing something already closed is not a failure.  Kiss closes
         *  a Cursor from its own close and again from the Connection's, and
         *  making the second one an error would mean every caller had to
         *  remember which had happened.
         */
        return 0;
    }
    blocking_free_statement(handle);
    return 0;
}

/*  ----------  Connections  ----------  */

st_odbc_handle
ST_odbc_connect(const char *connection_string)
{
    SQLHDBC     dbc = SQL_NULL_HDBC;
    SQLCHAR         completed[2048];
    SQLSMALLINT     completed_length = 0;
    int             i;
    st_odbc_handle  id = -1;

    clear_error();
    if (!connection_string || !*connection_string) {
        set_error("empty ODBC connection string");
        return -1;
    }
    if (ensure_environment() != 0)
        return -1;

    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, environment, &dbc))) {
        record_diagnostic(SQL_HANDLE_ENV, environment,
                          "SQLAllocHandle(DBC)");
        return -1;
    }
    if (!SQL_SUCCEEDED(blocking_driver_connect(dbc,
                                               (SQLCHAR *) connection_string,
                                               completed, sizeof completed,
                                               &completed_length))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc, "SQLDriverConnect");
        SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        return -1;
    }

    lock_tables();
    for (i = 0; i < ST_ODBC_MAX_CONNECTIONS; ++i) {
        if (!connections[i].in_use) {
            uint64_t    serial = claim_serial();

            connections[i].in_use = 1;
            connections[i].serial = serial;
            connections[i].handle = dbc;
            id = make_handle(i, serial);
            break;
        }
    }
    unlock_tables();

    if (id < 0) {
        set_error("too many open database connections");
        blocking_disconnect(dbc);
        SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        return -1;
    }
    return id;
}

int
ST_odbc_disconnect(st_odbc_handle connection)
{
    SQLHDBC             dbc = SQL_NULL_HDBC;
    st_odbc_connection *c;
    int                 i;

    clear_error();
    /*
     *  A handle that names nothing -- closed already, or from a life
     *  before this one (Bugs6 FILES-1) -- has nothing to close, and in
     *  particular must not reach the slot's CURRENT holder: the stale
     *  DbConnection's close used to disconnect whichever connection had
     *  taken its slot number since.
     */
    lock_tables();
    if (connection_at(connection) == NULL) {
        unlock_tables();
        return 0;                       /*  already closed; see below  */
    }
    /*
     *  Close this connection's statements first, and do it before the
     *  disconnect rather than leaving them to SQLDisconnect.  A driver
     *  handed a connection with live statements is entitled to refuse, and
     *  the ones that do not refuse leak the handles instead.
     */
    for (i = 0; i < ST_ODBC_MAX_STATEMENTS; ++i)
        if (statements[i].in_use && statements[i].connection == connection) {
            SQLHSTMT    handle = statements[i].handle;

            free_statement_slot(&statements[i]);
            unlock_tables();
            blocking_free_statement(handle);
            lock_tables();
        }
    c = connection_at(connection);      /*  looked up again: the lock was let go  */
    if (c) {
        dbc = c->handle;
        c->in_use = 0;
        c->serial = 0;
        c->handle = SQL_NULL_HDBC;
    }
    unlock_tables();

    if (dbc == SQL_NULL_HDBC)
        return 0;                       /*  already closed; see above  */

    /*
     *  ROLL BACK FIRST, and this is not belt and braces.
     *
     *  Autocommit is off by design -- a connection opens inside a
     *  transaction -- so a connection that did anything at all, a SELECT
     *  included, has one open when it is closed.  ODBC does not say what
     *  disconnecting with an open transaction does, and drivers disagree:
     *  some roll back, some commit, and SQLite's leaves the rollback
     *  journal on disk and the database locked.  The symptom was a test
     *  suite that hung on its second connection with a stray
     *  `<database>-journal' beside the file.
     *
     *  Rolling back is also the only honest reading.  Work that was not
     *  committed by the time the connection closed was not committed, and
     *  a driver that decides to commit it is inventing an intention nobody
     *  expressed.
     */
    blocking_end_transaction(dbc, SQL_ROLLBACK);
    blocking_disconnect(dbc);
    SQLFreeHandle(SQL_HANDLE_DBC, dbc);
    return 0;
}

int
ST_odbc_is_connected(st_odbc_handle connection)
{
    int     open;

    lock_tables();
    open = connection_at(connection) != NULL;
    unlock_tables();
    return open;
}

/*
 *  SQL_ATTR_CONNECTION_DEAD is the one question ODBC lets a program ask
 *  about a connection without sending anything down it, and it is what a
 *  pool needs to know before it hands a connection to the next request
 *  (Bugs6 FILES-8).  A driver that does not support the attribute is
 *  believed alive: the next statement finds out, which is no worse than
 *  before.  "Without sending anything" is the attribute's definition and
 *  not every driver's: MySQL's pings the server, so the call is made
 *  outside the object memory like any other that may wait on one (Bugs10
 *  FILES-13; blocking_get_connect_attr).
 */
int
ST_odbc_is_alive(st_odbc_handle connection)
{
    SQLHDBC     dbc = connection_handle(connection);
    SQLUINTEGER dead = SQL_CD_FALSE;

    if (dbc == SQL_NULL_HDBC)
        return 0;
    if (!SQL_SUCCEEDED(blocking_get_connect_attr(dbc, SQL_ATTR_CONNECTION_DEAD,
                                                 &dead, 0, NULL)))
        return 1;
    return dead != SQL_CD_TRUE;
}

static int
set_connect_attribute(st_odbc_handle connection, SQLINTEGER attribute, SQLUINTEGER value,
                      const char *what)
{
    SQLHDBC     dbc = connection_handle(connection);

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (!SQL_SUCCEEDED(blocking_set_connect_attr(dbc, attribute,
                                       (SQLPOINTER) (uintptr_t) value, 0))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc, what);
        return -1;
    }
    return 0;
}

int
ST_odbc_set_autocommit(st_odbc_handle connection, int on)
{
    return set_connect_attribute(connection, SQL_ATTR_AUTOCOMMIT,
                                 on ? SQL_AUTOCOMMIT_ON : SQL_AUTOCOMMIT_OFF,
                                 "SQLSetConnectAttr(AUTOCOMMIT)");
}

int
ST_odbc_set_read_only(st_odbc_handle connection, int on)
{
    return set_connect_attribute(connection, SQL_ATTR_ACCESS_MODE,
                                 on ? SQL_MODE_READ_ONLY : SQL_MODE_READ_WRITE,
                                 "SQLSetConnectAttr(ACCESS_MODE)");
}

static int
end_transaction(st_odbc_handle connection, SQLSMALLINT how, const char *what)
{
    SQLHDBC     dbc = connection_handle(connection);

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (!SQL_SUCCEEDED(blocking_end_transaction(dbc, how))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc, what);
        return -1;
    }
    return 0;
}

int
ST_odbc_commit(st_odbc_handle connection)
{
    return end_transaction(connection, SQL_COMMIT, "SQLEndTran(COMMIT)");
}

int
ST_odbc_rollback(st_odbc_handle connection)
{
    return end_transaction(connection, SQL_ROLLBACK, "SQLEndTran(ROLLBACK)");
}

int
ST_odbc_info_string(st_odbc_handle connection, int info, char *out, size_t max)
{
    SQLHDBC     dbc = connection_handle(connection);
    SQLSMALLINT length = 0;

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (max == 0)
        return -1;
    out[0] = '\0';
    if (!SQL_SUCCEEDED(blocking_get_info(dbc, (SQLUSMALLINT) info, out,
                                         (SQLSMALLINT) (max - 1), &length))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc, "SQLGetInfo");
        return -1;
    }
    if ((size_t) length >= max)
        length = (SQLSMALLINT) (max - 1);
    out[length] = '\0';
    return 0;
}

int
ST_odbc_set_schema(st_odbc_handle connection, const char *schema)
{
    SQLHDBC     dbc = connection_handle(connection);

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (!SQL_SUCCEEDED(blocking_set_connect_attr(dbc, SQL_ATTR_CURRENT_CATALOG,
                                                 (SQLPOINTER) schema,
                                                 SQL_NTS))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc,
                          "SQLSetConnectAttr(CURRENT_CATALOG)");
        return -1;
    }
    return 0;
}

int
ST_odbc_get_schema(st_odbc_handle connection, char *out, size_t max)
{
    SQLHDBC     dbc = connection_handle(connection);
    SQLINTEGER  length = 0;

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (max == 0)
        return -1;
    out[0] = '\0';
    if (!SQL_SUCCEEDED(blocking_get_connect_attr(dbc, SQL_ATTR_CURRENT_CATALOG,
                                                 out, (SQLINTEGER) (max - 1),
                                                 &length))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc,
                          "SQLGetConnectAttr(CURRENT_CATALOG)");
        return -1;
    }
    if (length < 0 || (size_t) length >= max)
        length = (SQLINTEGER) (max - 1);
    out[length] = '\0';
    return 0;
}

/*  ----------  Preparing and binding  ----------  */

st_odbc_handle
ST_odbc_prepare(st_odbc_handle connection, const char *sql)
{
    SQLHDBC         dbc = connection_handle(connection);
    SQLHSTMT        stmt = SQL_NULL_HSTMT;
    st_odbc_handle  id;

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (!sql) {
        set_error("no SQL to prepare");
        return -1;
    }
    id = new_statement(connection, dbc, &stmt);
    if (id < 0)
        return -1;
    if (!SQL_SUCCEEDED(blocking_prepare(stmt, (SQLCHAR *) sql))) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLPrepare");
        discard_statement(id);
        return -1;
    }
    return id;
}

/*
 *  Room for one parameter's bytes, kept BY THE STATEMENT.
 *
 *  This is the detail that makes ODBC binding different from JDBC's
 *  setObject, and getting it wrong produces a bug that looks like anything
 *  but its cause.  SQLBindParameter records the ADDRESS of the buffer; the
 *  driver reads it later, at SQLExecute.  A value bound from a local
 *  variable is therefore read after that variable has gone, and what the
 *  database stores is whatever the stack happens to hold at execute time.
 *  So every bound value is copied into storage owned by the statement and
 *  kept until the statement is closed or its parameters are cleared.
 */
static st_odbc_param *
parameter_room(st_odbc_handle statement, int index, size_t bytes)
{
    st_odbc_statement  *s;
    st_odbc_param      *p;
    unsigned            wanted;

    if (index < 1) {
        set_error("parameter numbers begin at one");
        return NULL;
    }
    lock_tables();
    s = statement_at(statement);
    if (!s) {
        unlock_tables();
        set_error("no such statement");
        return NULL;
    }
    wanted = (unsigned) index;
    if (wanted > s->param_count) {
        st_odbc_param **grown = realloc(s->params, wanted * sizeof *grown);

        if (!grown) {
            unlock_tables();
            set_error("out of memory binding a parameter");
            return NULL;
        }
        memset(grown + s->param_count, 0,
               (wanted - s->param_count) * sizeof *grown);
        s->params      = grown;
        s->param_count = wanted;
    }
    /*
     *  The POINTER array may have just moved; the parameters it points at
     *  did not, which is the whole point.  See st_odbc_param.
     */
    if (!s->params[index - 1]) {
        s->params[index - 1] = calloc(1, sizeof **s->params);
        if (!s->params[index - 1]) {
            unlock_tables();
            set_error("out of memory binding a parameter");
            return NULL;
        }
    }
    p = s->params[index - 1];
    if (p->capacity < bytes) {
        unsigned char  *data = realloc(p->data, bytes);

        if (!data) {
            unlock_tables();
            set_error("out of memory binding a parameter");
            return NULL;
        }
        p->data     = data;
        p->capacity = bytes;
    }
    unlock_tables();
    return p;
}

static int
bind_parameter(st_odbc_handle statement, int index, SQLSMALLINT c_type,
               SQLSMALLINT sql_type, SQLULEN column_size,
               SQLSMALLINT decimal_digits, const void *bytes, size_t length,
               SQLLEN indicator)
{
    SQLHSTMT        stmt;
    st_odbc_param  *p;

    clear_error();
    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;
    p = parameter_room(statement, index, length ? length : 1);
    if (!p)
        return -1;
    if (bytes && length)
        memcpy(p->data, bytes, length);
    p->indicator = indicator;
    p->bound     = 1;
    if (!SQL_SUCCEEDED(SQLBindParameter(stmt, (SQLUSMALLINT) index,
                                        SQL_PARAM_INPUT, c_type, sql_type,
                                        column_size, decimal_digits,
                                        p->data, (SQLLEN) p->capacity,
                                        &p->indicator))) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLBindParameter");
        return -1;
    }
    return 0;
}

int
ST_odbc_bind_null(st_odbc_handle statement, int index, int sql_type)
{
    /*
     *  A null still needs a type, and a caller who does not know one says
     *  so by passing zero.  VARCHAR is the type every database will convert
     *  from, which is what makes it the right guess rather than merely a
     *  guess: `set x = ?' with a null VARCHAR sets a null integer column to
     *  null, and there is nothing to convert.
     */
    if (sql_type == 0)
        sql_type = SQL_VARCHAR;
    return bind_parameter(statement, index, SQL_C_CHAR,
                          (SQLSMALLINT) sql_type, 1, 0, NULL, 0,
                          SQL_NULL_DATA);
}

int
ST_odbc_bind_int(st_odbc_handle statement, int index, int64_t value)
{
    return bind_parameter(statement, index, SQL_C_SBIGINT, SQL_BIGINT, 0, 0,
                          &value, sizeof value, 0);
}

int
ST_odbc_bind_double(st_odbc_handle statement, int index, double value)
{
    return bind_parameter(statement, index, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0,
                          &value, sizeof value, 0);
}

int
ST_odbc_bind_boolean(st_odbc_handle statement, int index, int value)
{
    unsigned char   bit = value ? 1 : 0;

    return bind_parameter(statement, index, SQL_C_BIT, SQL_BIT, 0, 0,
                          &bit, sizeof bit, 0);
}

int
ST_odbc_bind_string(st_odbc_handle statement, int index, const char *text, size_t length)
{
    /*
     *  Column size is the length and not the capacity.  A driver told the
     *  buffer's size instead pads to it on the fixed-width types, and a CHAR
     *  column comes back with trailing spaces nobody asked for.
     */
    return bind_parameter(statement, index, SQL_C_CHAR,
                          length > 4000 ? SQL_LONGVARCHAR : SQL_VARCHAR,
                          length ? length : 1, 0, text, length,
                          (SQLLEN) length);
}

int
ST_odbc_bind_bytes(st_odbc_handle statement, int index, const void *bytes, size_t length)
{
    return bind_parameter(statement, index, SQL_C_BINARY,
                          length > 4000 ? SQL_LONGVARBINARY : SQL_VARBINARY,
                          length ? length : 1, 0, bytes, length,
                          (SQLLEN) length);
}

int
ST_odbc_bind_date(st_odbc_handle statement, int index, int year, int month, int day)
{
    SQL_DATE_STRUCT     d;

    d.year  = (SQLSMALLINT) year;
    d.month = (SQLUSMALLINT) month;
    d.day   = (SQLUSMALLINT) day;
    return bind_parameter(statement, index, SQL_C_TYPE_DATE, SQL_TYPE_DATE,
                          10, 0, &d, sizeof d, sizeof d);
}

int
ST_odbc_bind_time(st_odbc_handle statement, int index, int hour, int minute, int second,
                  uint32_t nanoseconds)
{
    SQL_TIME_STRUCT     t;

    (void) nanoseconds;             /*  SQL_TIME_STRUCT has no fraction  */
    t.hour   = (SQLUSMALLINT) hour;
    t.minute = (SQLUSMALLINT) minute;
    t.second = (SQLUSMALLINT) second;
    return bind_parameter(statement, index, SQL_C_TYPE_TIME, SQL_TYPE_TIME,
                          8, 0, &t, sizeof t, sizeof t);
}

int
ST_odbc_bind_timestamp(st_odbc_handle statement, int index, int year, int month, int day,
                       int hour, int minute, int second, uint32_t nanoseconds)
{
    SQL_TIMESTAMP_STRUCT    ts;

    ts.year     = (SQLSMALLINT) year;
    ts.month    = (SQLUSMALLINT) month;
    ts.day      = (SQLUSMALLINT) day;
    ts.hour     = (SQLUSMALLINT) hour;
    ts.minute   = (SQLUSMALLINT) minute;
    ts.second   = (SQLUSMALLINT) second;
    ts.fraction = (SQLUINTEGER) nanoseconds;
    /*
     *  Nine decimal digits, because the struct's fraction is nanoseconds.
     *  Saying fewer truncates on the drivers that honour it, which is a data
     *  loss that shows up only on the rows where it matters.
     */
    return bind_parameter(statement, index, SQL_C_TYPE_TIMESTAMP,
                          SQL_TYPE_TIMESTAMP, 29, 9, &ts, sizeof ts,
                          sizeof ts);
}

int
ST_odbc_clear_parameters(st_odbc_handle statement)
{
    st_odbc_statement  *s;
    SQLHSTMT            stmt;
    unsigned            i;

    clear_error();
    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;
    if (!SQL_SUCCEEDED(SQLFreeStmt(stmt, SQL_RESET_PARAMS))) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLFreeStmt(RESET_PARAMS)");
        return -1;
    }
    /*
     *  Keep the buffers, forget that they are bound.  Re-binding the same
     *  parameter next time reuses the allocation, and a statement run over
     *  ten thousand rows does its allocating on the first one.
     */
    lock_tables();
    s = statement_at(statement);
    if (s)
        for (i = 0; i < s->param_count; ++i)
            if (s->params[i])
                s->params[i]->bound = 0;
    unlock_tables();
    return 0;
}

/*
 *  Close the result set, keep the statement (Bugs11 FILES-3).
 *
 *  A DbCommand keeps its statement prepared for the next execution, and
 *  the cursor it hands out does not own that statement, so a cursor
 *  closed before its last row -- fetchOne:with:, which reads one row
 *  however many the query answers, a do: left early, a close by hand --
 *  closed nothing here: the result set stayed open until the command ran
 *  again, when ST_odbc_execute closes what the last execution left.  On
 *  a driver that streams its rows over one connection, a result set
 *  still open holds the connection: SQL Server's drivers without MARS
 *  refuse every other statement on it meanwhile (`Connection is busy
 *  with results for another command', or FreeTDS's 24000), and so does
 *  MySQL's for a result not stored -- an update after a lookup, a
 *  DbRecord's write, a catalogue read.  This is the close the cursor
 *  sends now.  SQLFreeStmt(SQL_CLOSE), not SQLCloseCursor, for the
 *  reason ST_odbc_execute gives: no error when nothing is open.  A
 *  statement no longer known -- freed by its command's close or by the
 *  connection's -- has nothing to close, and that is not a failure
 *  either, as discard_statement says of a second close.
 */
int
ST_odbc_close_cursor(st_odbc_handle statement)
{
    st_odbc_statement  *s;
    SQLHSTMT            stmt = SQL_NULL_HSTMT;
    SQLRETURN           r;

    clear_error();
    lock_tables();
    s = statement_at(statement);
    if (s)
        stmt = s->handle;
    unlock_tables();
    if (stmt == SQL_NULL_HSTMT)
        return 0;
    r = blocking_close_cursor(stmt);
    if (!SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLFreeStmt(SQL_CLOSE)");
        return -1;
    }
    return 0;
}

/*  ----------  Running and fetching  ----------  */

/*
 *  Forget what the last execution described.
 *
 *  A prepared statement run twice can answer result sets of different
 *  shapes -- not for a SELECT, but the catalogue calls and anything going
 *  through a stored procedure will -- so the cached description belongs to
 *  the execution and not to the statement.
 */
static void
forget_description(st_odbc_handle statement)
{
    st_odbc_statement  *s;

    lock_tables();
    s = statement_at(statement);
    if (s) {
        free(s->columns);
        s->columns      = NULL;
        s->column_count = 0;
        s->described    = 0;
    }
    unlock_tables();
}

int
ST_odbc_execute(st_odbc_handle statement)
{
    SQLHSTMT    stmt;
    SQLRETURN   r;

    clear_error();
    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;
    forget_description(statement);
    /*
     *  Close the cursor the last execution left open, if it left one.
     *
     *  A DbCommand keeps its prepared statement and runs it again when the
     *  next SQL is the same text, which is the whole reason the class
     *  exists; but a query not read to its end -- fetchOne:with:, which
     *  reads one row, a do: left early, a cursor closed by hand -- leaves
     *  the statement in ODBC's cursor-open state, and SQLExecute there is
     *  SQLSTATE 24000 by the state table, refused by the driver manager
     *  before any driver is asked.  So the second fetchOne:with: through
     *  one command raised `Invalid cursor state', and the lookup loop a
     *  command exists for failed on its second row (Bugs10 FILES-1).  Only
     *  a query read to SQL_NO_DATA ran again, because unixODBC lets that
     *  one through.  SQLFreeStmt(SQL_CLOSE) is SQLCloseCursor without the
     *  error when no cursor is open, so it is sent every time rather than
     *  remembered; it leaves the parameters bound, which the caller has
     *  just bound for this execution.
     */
    (void) blocking_close_cursor(stmt);
    r = blocking_execute(stmt);
    /*
     *  SQL_NO_DATA is what a searched UPDATE or DELETE that matched nothing
     *  answers.  It is not a failure -- nothing was wrong with the statement
     *  and nothing was wrong with the database -- and a caller learns the
     *  count from SQLRowCount, which will say zero.
     */
    if (r == SQL_NO_DATA)
        return 0;
    if (!SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLExecute");
        return -1;
    }
    return 0;
}

int
ST_odbc_execute_direct(st_odbc_handle connection, const char *sql, int64_t *rows_affected)
{
    SQLHDBC     dbc = connection_handle(connection);
    SQLHSTMT    stmt = SQL_NULL_HSTMT;
    SQLRETURN   r;
    SQLLEN      rows = 0;

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt))) {
        record_diagnostic(SQL_HANDLE_DBC, dbc, "SQLAllocHandle(STMT)");
        return -1;
    }
    r = blocking_execute_direct(stmt, (SQLCHAR *) sql);
    if (r != SQL_NO_DATA && !SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLExecDirect");
        blocking_free_statement(stmt);
        return -1;
    }
    if (rows_affected) {
        if (!SQL_SUCCEEDED(SQLRowCount(stmt, &rows)))
            rows = -1;
        *rows_affected = (int64_t) rows;
    }
    blocking_free_statement(stmt);
    return 0;
}

int
ST_odbc_fetch(st_odbc_handle statement)
{
    SQLHSTMT    stmt;
    SQLRETURN   r;

    clear_error();
    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;
    r = blocking_fetch(stmt);
    if (r == SQL_NO_DATA)
        return 0;
    if (!SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLFetch");
        return -1;
    }
    return 1;
}

int
ST_odbc_row_count(st_odbc_handle statement, int64_t *out)
{
    SQLHSTMT    stmt;
    SQLLEN      rows = 0;

    clear_error();
    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;
    if (!SQL_SUCCEEDED(SQLRowCount(stmt, &rows))) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLRowCount");
        return -1;
    }
    if (out)
        *out = (int64_t) rows;
    return 0;
}

/*
 *  Describe every column once, after an execute, and cache it.
 *
 *  Once rather than per column, because SQLDescribeCol is a driver-manager
 *  round trip on some drivers and a fetch loop asks for the type of every
 *  column of every row.  Reading a thousand rows of ten columns would be ten
 *  thousand describes for information that could not have changed.
 */
static int
describe_columns(st_odbc_handle statement)
{
    SQLHSTMT            stmt;
    SQLSMALLINT         count = 0;
    st_odbc_column     *columns;
    st_odbc_statement  *s;
    SQLSMALLINT         i;
    int                 already;

    lock_tables();
    s = statement_at(statement);
    already = s && s->described;
    unlock_tables();
    if (already)
        return 0;

    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;
    if (!SQL_SUCCEEDED(SQLNumResultCols(stmt, &count))) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLNumResultCols");
        return -1;
    }
    if (count < 0)
        count = 0;
    columns = count ? calloc((size_t) count, sizeof *columns) : NULL;
    if (count && !columns) {
        set_error("out of memory describing a result set");
        return -1;
    }
    for (i = 0; i < count; ++i) {
        SQLCHAR         name[256];
        SQLSMALLINT     name_length = 0;
        SQLSMALLINT     type = 0, digits = 0, nullable = 0;
        SQLULEN         size = 0;

        name[0] = '\0';
        if (!SQL_SUCCEEDED(blocking_describe_column(stmt,
                                          (SQLUSMALLINT) (i + 1),
                                          name, sizeof name, &name_length,
                                          &type, &size, &digits, &nullable))) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLDescribeCol");
            free(columns);
            return -1;
        }
        if (name_length < 0
         || (size_t) name_length >= sizeof columns[i].name)
            name_length = (SQLSMALLINT) (sizeof columns[i].name - 1);
        memcpy(columns[i].name, name, (size_t) name_length);
        columns[i].name[name_length] = '\0';
        columns[i].sql_type       = type;
        columns[i].size           = (SQLLEN) size;
        columns[i].decimal_digits = digits;
        columns[i].nullable       = nullable;
    }

    lock_tables();
    s = statement_at(statement);
    if (!s) {
        unlock_tables();
        free(columns);
        set_error("no such statement");
        return -1;
    }
    free(s->columns);
    s->columns      = columns;
    s->column_count = (unsigned) count;
    s->described    = 1;
    unlock_tables();
    return 0;
}

int
ST_odbc_column_count(st_odbc_handle statement)
{
    st_odbc_statement  *s;
    int                 count;

    if (describe_columns(statement) != 0)
        return -1;
    lock_tables();
    s = statement_at(statement);
    count = s ? (int) s->column_count : -1;
    unlock_tables();
    return count;
}

int
ST_odbc_describe_column(st_odbc_handle statement, int column, char *name, size_t name_max,
                        int *sql_type, int64_t *size, int *decimal_digits,
                        int *nullable)
{
    st_odbc_statement  *s;
    st_odbc_column      copy;
    int                 found = 0;

    if (describe_columns(statement) != 0)
        return -1;
    lock_tables();
    s = statement_at(statement);
    if (s && column >= 1 && (unsigned) column <= s->column_count) {
        copy  = s->columns[column - 1];
        found = 1;
    }
    unlock_tables();
    if (!found) {
        set_error("no such column");
        return -1;
    }
    if (name && name_max) {
        size_t  n = strlen(copy.name);

        if (n >= name_max)
            n = name_max - 1;
        memcpy(name, copy.name, n);
        name[n] = '\0';
    }
    if (sql_type)
        *sql_type = copy.sql_type;
    if (size)
        *size = (int64_t) copy.size;
    if (decimal_digits)
        *decimal_digits = copy.decimal_digits;
    if (nullable)
        *nullable = copy.nullable;
    return 0;
}

/*  ----------  Reading a value  ----------  */

/*
 *  The statement's value buffer, at least `bytes' long.
 *
 *  One buffer per statement rather than one per call: a fetch loop reads
 *  every column of every row through here, and a malloc per column per row
 *  is the allocation this design exists to avoid.  The buffer belongs to the
 *  statement, so two workers reading two statements never meet.
 */
static unsigned char *
value_room(st_odbc_handle statement, size_t bytes)
{
    st_odbc_statement  *s;
    unsigned char      *buffer = NULL;

    lock_tables();
    s = statement_at(statement);
    if (s) {
        if (s->value_capacity < bytes) {
            unsigned char  *grown = realloc(s->value, bytes);

            if (grown) {
                s->value          = grown;
                s->value_capacity = bytes;
            }
        }
        if (s->value_capacity >= bytes)
            buffer = s->value;
    }
    unlock_tables();
    if (!buffer)
        set_error("out of memory reading a column");
    return buffer;
}

/*
 *  Read a variable-length column, however long it turns out to be.
 *
 *  SQLGetData answers SQL_SUCCESS_WITH_INFO with SQLSTATE 01004 when it
 *  truncated, and the indicator then holds the length of the WHOLE value --
 *  which is what makes one retry enough rather than a doubling loop.
 *
 *  The retry reads the REST, not the value again.  A second SQLGetData on
 *  the same column continues where the first stopped, so re-reading into the
 *  front of the buffer would answer the tail of the value with its head
 *  overwritten -- a bug that appears only on values longer than the initial
 *  buffer, which is to say only in production.
 *
 *  The terminator is not counted by the indicator for character data and
 *  must still be paid for out of the buffer.  That is the classic off-by-one
 *  here, and it shows up as every long value being one character short.
 */
/*
 *  The rest of a value whose driver answered SQL_NO_TOTAL; see get_variable
 *  (Bugs5 FILES-11).  The first `capacity' bytes are in the statement's
 *  buffer already, less the terminator a character part ends with, and `r'
 *  is what the call that read them answered.
 *
 *  Each further part goes in just past the bytes held, over the previous
 *  part's terminator.  A part ends the value when the driver says how long
 *  it was and that fits the room it was given -- the last part of an
 *  unmeasured value is measured -- or when it answers SQL_NO_DATA, which a
 *  value that ended exactly on a part boundary is entitled to do.  A part
 *  answered SQL_SUCCESS with no length is taken as filling its room, less
 *  the terminator for character data, which is the most a driver that
 *  will not say can mean by it.
 */
static int
get_unmeasured(st_odbc_handle statement, SQLHSTMT stmt, int column, SQLSMALLINT c_type,
               SQLRETURN r, size_t capacity, const unsigned char **text,
               size_t *length)
{
    const size_t    terminator = (c_type == SQL_C_CHAR) ? 1 : 0;
    size_t          have = capacity - terminator;
    unsigned char  *buffer = NULL;
    SQLLEN          indicator = SQL_NO_TOTAL;

    while (r == SQL_SUCCESS_WITH_INFO) {
        size_t  room;

        if (capacity > ((size_t) -1) / 2) {
            set_error("out of memory reading a column");
            return -1;
        }
        capacity *= 2;
        buffer = value_room(statement, capacity);
        if (!buffer)
            return -1;
        room = capacity - have;
        r = blocking_get_data(stmt, (SQLUSMALLINT) column, c_type,
                              buffer + have, (SQLLEN) room, &indicator);
        if (r == SQL_NO_DATA)
            break;
        if (!SQL_SUCCEEDED(r)) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(part)");
            return -1;
        }
        if (indicator == SQL_NO_TOTAL || indicator == SQL_NULL_DATA
         || indicator < 0 || (size_t) indicator + terminator > room) {
            have += room - terminator;          /*  it filled its room  */
            continue;
        }
        have += (size_t) indicator;             /*  the last part  */
        break;
    }
    if (!buffer)
        buffer = value_room(statement, capacity);   /*  the first part  */
    if (!buffer)
        return -1;
    *text   = buffer;
    *length = have;
    return 0;
}

static int
get_variable(st_odbc_handle statement, SQLHSTMT stmt, int column, SQLSMALLINT c_type,
             const unsigned char **text, size_t *length)
{
    const size_t    terminator = (c_type == SQL_C_CHAR) ? 1 : 0;
    size_t          capacity = ST_ODBC_VALUE_INITIAL;
    size_t          have;
    size_t          total;
    unsigned char  *buffer;
    SQLLEN          indicator = 0;
    SQLRETURN       r;

    buffer = value_room(statement, capacity);
    if (!buffer)
        return -1;
    r = blocking_get_data(stmt, (SQLUSMALLINT) column, c_type, buffer,
                          (SQLLEN) capacity, &indicator);
    /*
     *  Nothing left of this column: a zero-length value, or one that ended
     *  exactly on the buffer and is being asked for again.  An empty result,
     *  not a failure.
     */
    if (r == SQL_NO_DATA) {
        *text   = buffer;
        *length = 0;
        return 0;
    }
    if (!SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData");
        return -1;
    }
    if (indicator == SQL_NULL_DATA) {
        *text   = NULL;
        *length = 0;
        return 0;
    }
    /*
     *  The driver will not say how long the value is, so it is read in
     *  parts, the buffer doubling, until a part fits (Bugs5 FILES-11).
     *
     *  This answered the first buffer as the whole value -- 4,095 bytes of
     *  a varchar(max), text or image column on SQL Server and FreeTDS,
     *  which say SQL_NO_TOTAL for exactly those, with nothing to show the
     *  rest had been dropped.  The reason given was that growing would
     *  loop for as long as a driver kept refusing to measure; but every
     *  SQLGetData that answers a part consumes it, so the loop ends when
     *  the value does, and the doubling keeps the copying linear.  What
     *  can stop it early is the memory to hold the value, and that fails
     *  the read with `out of memory' rather than answering part of it.
     */
    if (indicator == SQL_NO_TOTAL)
        return get_unmeasured(statement, stmt, column, c_type, r, capacity,
                              text, length);

    total = (size_t) indicator;
    if (total + terminator <= capacity) {           /*  it all fit  */
        *text   = buffer;
        *length = total;
        return 0;
    }

    have   = capacity - terminator;                 /*  what the first call got  */
    buffer = value_room(statement, total + terminator);
    if (!buffer)
        return -1;                                  /*  realloc kept the bytes  */

    r = blocking_get_data(stmt, (SQLUSMALLINT) column, c_type,
                          buffer + have,
                          (SQLLEN) (total - have + terminator),
                          &indicator);
    if (r != SQL_NO_DATA && !SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(rest)");
        return -1;
    }
    *text   = buffer;
    *length = total;
    return 0;
}

int
ST_odbc_get(st_odbc_handle statement, int column, st_odbc_value *out)
{
    SQLHSTMT        stmt;
    int             sql_type = 0;
    SQLLEN          indicator = 0;
    st_odbc_value   value;

    clear_error();
    memset(&value, 0, sizeof value);
    if (!out)
        return -1;
    if (ST_odbc_describe_column(statement, column, NULL, 0, &sql_type,
                                NULL, NULL, NULL) != 0)
        return -1;
    stmt = statement_handle(statement);
    if (stmt == SQL_NULL_HSTMT)
        return -1;

    switch (sql_type) {
    case SQL_BIT:
    case SQL_TINYINT:
    case SQL_SMALLINT:
    case SQL_INTEGER:
    case SQL_BIGINT: {
        SQLBIGINT   n = 0;

        if (!SQL_SUCCEEDED(blocking_get_data(stmt, (SQLUSMALLINT) column,
                                             SQL_C_SBIGINT, &n, sizeof n,
                                             &indicator))) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(integer)");
            return -1;
        }
        if (indicator == SQL_NULL_DATA)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind = sql_type == SQL_BIT ? ST_ODBC_BOOLEAN : ST_ODBC_INT;
            value.i    = (int64_t) n;
        }
        break;
    }

    case SQL_REAL:
    case SQL_FLOAT:
    case SQL_DOUBLE: {
        double  d = 0.0;

        if (!SQL_SUCCEEDED(blocking_get_data(stmt, (SQLUSMALLINT) column,
                                             SQL_C_DOUBLE, &d, sizeof d,
                                             &indicator))) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(float)");
            return -1;
        }
        if (indicator == SQL_NULL_DATA)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind = ST_ODBC_DOUBLE;
            value.d    = d;
        }
        break;
    }

    case SQL_DECIMAL:
    case SQL_NUMERIC: {
        /*  As characters.  See the note on ST_ODBC_DECIMAL in the header.  */
        const unsigned char    *text = NULL;
        size_t                  length = 0;

        if (get_variable(statement, stmt, column, SQL_C_CHAR, &text,
                         &length) != 0)
            return -1;
        if (!text)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind   = ST_ODBC_DECIMAL;
            value.text   = (const char *) text;
            value.length = length;
        }
        break;
    }

    case SQL_BINARY:
    case SQL_VARBINARY:
    case SQL_LONGVARBINARY: {
        const unsigned char    *bytes = NULL;
        size_t                  length = 0;

        if (get_variable(statement, stmt, column, SQL_C_BINARY, &bytes,
                         &length) != 0)
            return -1;
        if (!bytes)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind   = ST_ODBC_BYTES;
            value.text   = (const char *) bytes;
            value.length = length;
        }
        break;
    }

    case SQL_TYPE_DATE:
    case SQL_DATE: {
        SQL_DATE_STRUCT     d;

        memset(&d, 0, sizeof d);
        if (!SQL_SUCCEEDED(blocking_get_data(stmt, (SQLUSMALLINT) column,
                                             SQL_C_TYPE_DATE, &d, sizeof d,
                                             &indicator))) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(date)");
            return -1;
        }
        if (indicator == SQL_NULL_DATA)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind  = ST_ODBC_DATE;
            value.year  = d.year;
            value.month = d.month;
            value.day   = d.day;
        }
        break;
    }

    case SQL_TYPE_TIME:
    case SQL_TIME: {
        SQL_TIME_STRUCT     t;

        memset(&t, 0, sizeof t);
        if (!SQL_SUCCEEDED(blocking_get_data(stmt, (SQLUSMALLINT) column,
                                             SQL_C_TYPE_TIME, &t, sizeof t,
                                             &indicator))) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(time)");
            return -1;
        }
        if (indicator == SQL_NULL_DATA)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind   = ST_ODBC_TIME;
            value.hour   = t.hour;
            value.minute = t.minute;
            value.second = t.second;
        }
        break;
    }

    case SQL_TYPE_TIMESTAMP:
    case SQL_TIMESTAMP: {
        SQL_TIMESTAMP_STRUCT    ts;

        memset(&ts, 0, sizeof ts);
        if (!SQL_SUCCEEDED(blocking_get_data(stmt, (SQLUSMALLINT) column,
                                             SQL_C_TYPE_TIMESTAMP, &ts,
                                             sizeof ts, &indicator))) {
            record_diagnostic(SQL_HANDLE_STMT, stmt, "SQLGetData(timestamp)");
            return -1;
        }
        if (indicator == SQL_NULL_DATA)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind       = ST_ODBC_TIMESTAMP;
            value.year       = ts.year;
            value.month      = ts.month;
            value.day        = ts.day;
            value.hour       = ts.hour;
            value.minute     = ts.minute;
            value.second     = ts.second;
            value.nanosecond = (uint32_t) ts.fraction;
        }
        break;
    }

    default: {
        /*
         *  Everything else as characters: CHAR, VARCHAR, the national and
         *  long variants, and whatever a driver invented that this switch
         *  has never heard of.  Asking for SQL_C_CHAR is the one request
         *  every driver can satisfy for every type, so the unknown case
         *  degrades to text rather than to a failure.
         */
        const unsigned char    *text = NULL;
        size_t                  length = 0;

        if (get_variable(statement, stmt, column, SQL_C_CHAR, &text,
                         &length) != 0)
            return -1;
        if (!text)
            value.kind = ST_ODBC_NULL;
        else {
            value.kind   = ST_ODBC_STRING;
            value.text   = (const char *) text;
            value.length = length;
        }
        break;
    }
    }

    *out = value;
    return 0;
}

/*  ----------  Catalogue  ----------  */

/*
 *  NULL and the empty string are different questions.
 *
 *  ODBC reads a null pattern as "any" and an empty one as "those whose name
 *  is empty", which nothing has.  A caller who does not know the schema
 *  passes nothing, and that has to arrive here as NULL or the answer is
 *  reliably no rows -- which reads like a database with no tables in it.
 */
static SQLCHAR *
pattern(const char *text)
{
    if (!text || !*text)
        return NULL;
    return (SQLCHAR *) text;
}

static st_odbc_handle
catalogue(st_odbc_handle connection, int which, const char *schema, const char *a,
          const char *b)
{
    SQLHDBC         dbc = connection_handle(connection);
    SQLHSTMT        stmt = SQL_NULL_HSTMT;
    SQLRETURN       r = SQL_ERROR;
    st_odbc_handle  id;
    int             slot;

    if (dbc == SQL_NULL_HDBC)
        return -1;
    clear_error();
    id = new_statement(connection, dbc, &stmt);
    if (id < 0)
        return -1;

    slot = wait_begin(stmt);
    WORKER_enter_native();
    switch (which) {
    case 0:
        r = SQLTables(stmt, NULL, 0, pattern(schema), SQL_NTS,
                      pattern(a), SQL_NTS, pattern(b), SQL_NTS);
        break;
    case 1:
        r = SQLColumns(stmt, NULL, 0, pattern(schema), SQL_NTS,
                       pattern(a), SQL_NTS, pattern(b), SQL_NTS);
        break;
    case 2:
        r = SQLPrimaryKeys(stmt, NULL, 0, pattern(schema), SQL_NTS,
                           pattern(a), SQL_NTS);
        break;
    case 3:
        /*
         *  Naming the table as the FOREIGN-KEY end asks which keys point
         *  out of it, which is getImportedKeys.  Naming it as the primary
         *  end would ask the opposite question and answer a graph pointing
         *  the wrong way, which SchemaGraph would then walk backwards.
         */
        r = SQLForeignKeys(stmt, NULL, 0, NULL, 0, NULL, 0,
                           NULL, 0, pattern(schema), SQL_NTS,
                           pattern(a), SQL_NTS);
        break;
    default:
        break;
    }
    WORKER_leave_native();
    wait_end(slot);

    if (!SQL_SUCCEEDED(r)) {
        record_diagnostic(SQL_HANDLE_STMT, stmt, "a catalogue query");
        discard_statement(id);
        return -1;
    }
    return id;
}

st_odbc_handle
ST_odbc_tables(st_odbc_handle connection, const char *schema, const char *table,
               const char *types)
{
    return catalogue(connection, 0, schema, table, types);
}

st_odbc_handle
ST_odbc_columns(st_odbc_handle connection, const char *schema, const char *table,
                const char *column)
{
    return catalogue(connection, 1, schema, table, column);
}

st_odbc_handle
ST_odbc_primary_keys(st_odbc_handle connection, const char *schema, const char *table)
{
    return catalogue(connection, 2, schema, table, NULL);
}

st_odbc_handle
ST_odbc_imported_keys(st_odbc_handle connection, const char *schema, const char *table)
{
    return catalogue(connection, 3, schema, table, NULL);
}

#else   /*  no ODBC in this build  */

/*
 *  A build without ODBC.
 *
 *  Every entry point is here and every one fails with the same sentence,
 *  rather than the file being absent and its callers not compiling.  The
 *  reason is the one HEADLESS=1 has for the display: a system that builds
 *  everywhere and tells you what it cannot do is worth more than one that
 *  refuses to build, and a Smalltalk that answers "this build has no ODBC"
 *  when asked to connect is diagnosing itself.
 */

static const char   absent[] =
    "this build has no ODBC -- rebuild with unixODBC's development package "
    "installed, or see `make deps'";

int         ST_odbc_available(void)                     { return 0; }
const char *ST_odbc_last_error(void)                    { return absent; }
const char *ST_odbc_last_state(void)                    { return ""; }
void        ST_odbc_set_error(const char *t)            { (void) t; }
void        ST_odbc_cancel_waits(void)                  { }

st_odbc_handle ST_odbc_connect(const char *s)                     { (void) s; return -1; }
int  ST_odbc_disconnect(st_odbc_handle c)                          { (void) c; return -1; }
int  ST_odbc_is_connected(st_odbc_handle c)                        { (void) c; return 0; }
int  ST_odbc_is_alive(st_odbc_handle c)                            { (void) c; return 0; }
int  ST_odbc_set_autocommit(st_odbc_handle c, int o)          { (void) c; (void) o; return -1; }
int  ST_odbc_set_read_only(st_odbc_handle c, int o)           { (void) c; (void) o; return -1; }
int  ST_odbc_commit(st_odbc_handle c)                              { (void) c; return -1; }
int  ST_odbc_rollback(st_odbc_handle c)                            { (void) c; return -1; }

int
ST_odbc_info_string(st_odbc_handle c, int i, char *out, size_t max)
{
    (void) c; (void) i;
    if (out && max)
        out[0] = '\0';
    return -1;
}

int  ST_odbc_set_schema(st_odbc_handle c, const char *s)      { (void) c; (void) s; return -1; }

int
ST_odbc_get_schema(st_odbc_handle c, char *out, size_t max)
{
    (void) c;
    if (out && max)
        out[0] = '\0';
    return -1;
}

st_odbc_handle ST_odbc_prepare(st_odbc_handle c, const char *s)         { (void) c; (void) s; return -1; }
int  ST_odbc_close_statement(st_odbc_handle s)                     { (void) s; return -1; }
int  ST_odbc_clear_parameters(st_odbc_handle s)                    { (void) s; return -1; }
int  ST_odbc_close_cursor(st_odbc_handle s)                        { (void) s; return -1; }

int  ST_odbc_bind_null(st_odbc_handle s, int i, int t)   { (void) s; (void) i; (void) t; return -1; }
int  ST_odbc_bind_int(st_odbc_handle s, int i, int64_t v){ (void) s; (void) i; (void) v; return -1; }
int  ST_odbc_bind_double(st_odbc_handle s, int i, double v){ (void) s; (void) i; (void) v; return -1; }
int  ST_odbc_bind_boolean(st_odbc_handle s, int i, int v){ (void) s; (void) i; (void) v; return -1; }

int
ST_odbc_bind_string(st_odbc_handle s, int i, const char *t, size_t n)
{
    (void) s; (void) i; (void) t; (void) n;
    return -1;
}

int
ST_odbc_bind_bytes(st_odbc_handle s, int i, const void *b, size_t n)
{
    (void) s; (void) i; (void) b; (void) n;
    return -1;
}

int
ST_odbc_bind_date(st_odbc_handle s, int i, int y, int m, int d)
{
    (void) s; (void) i; (void) y; (void) m; (void) d;
    return -1;
}

int
ST_odbc_bind_time(st_odbc_handle s, int i, int h, int m, int sec, uint32_t ns)
{
    (void) s; (void) i; (void) h; (void) m; (void) sec; (void) ns;
    return -1;
}

int
ST_odbc_bind_timestamp(st_odbc_handle s, int i, int y, int mo, int d,
                       int h, int mi, int sec, uint32_t ns)
{
    (void) s; (void) i; (void) y; (void) mo; (void) d;
    (void) h; (void) mi; (void) sec; (void) ns;
    return -1;
}

int  ST_odbc_execute(st_odbc_handle s)                             { (void) s; return -1; }

int
ST_odbc_execute_direct(st_odbc_handle c, const char *sql, int64_t *rows)
{
    (void) c; (void) sql; (void) rows;
    return -1;
}

int  ST_odbc_fetch(st_odbc_handle s)                               { (void) s; return -1; }
int  ST_odbc_row_count(st_odbc_handle s, int64_t *o)          { (void) s; (void) o; return -1; }
int  ST_odbc_column_count(st_odbc_handle s)                        { (void) s; return -1; }

int
ST_odbc_describe_column(st_odbc_handle s, int c, char *name, size_t max, int *type,
                        int64_t *size, int *digits, int *nullable)
{
    (void) s; (void) c; (void) type; (void) size;
    (void) digits; (void) nullable;
    if (name && max)
        name[0] = '\0';
    return -1;
}

int  ST_odbc_get(st_odbc_handle s, int c, st_odbc_value *o)  { (void) s; (void) c; (void) o; return -1; }

st_odbc_handle
ST_odbc_tables(st_odbc_handle c, const char *s, const char *t, const char *y)
{
    (void) c; (void) s; (void) t; (void) y;
    return -1;
}

st_odbc_handle
ST_odbc_columns(st_odbc_handle c, const char *s, const char *t, const char *col)
{
    (void) c; (void) s; (void) t; (void) col;
    return -1;
}

st_odbc_handle
ST_odbc_primary_keys(st_odbc_handle c, const char *s, const char *t)
{
    (void) c; (void) s; (void) t;
    return -1;
}

st_odbc_handle
ST_odbc_imported_keys(st_odbc_handle c, const char *s, const char *t)
{
    (void) c; (void) s; (void) t;
    return -1;
}

#endif  /*  ST_HAVE_ODBC  */
