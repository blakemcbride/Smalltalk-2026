/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Primitive methods: Blue Book Chapter 29.
 *
 *  There are three ways into a primitive, and a VM must implement all of
 *  them separately:
 *
 *      1.  A numbered primitive named by a method's header extension.
 *      2.  The arithmetic and special-selector bytecodes 176 to 207, which
 *          run a primitive with no method lookup and no primitive index.
 *      3.  The quick returns, flag values 5 and 6 in a method header, which
 *          the interpreter handles without entering this file at all.
 *
 *  A primitive that succeeds pops its arguments and pushes its result, and
 *  returns 1.  A primitive that fails must leave the stack exactly as it
 *  found it and return 0, whereupon the interpreter runs the method's
 *  Smalltalk body instead.  That fallback is not an error path: it is how
 *  SmallInteger arithmetic promotes to LargePositiveInteger on overflow.
 */

#ifndef ST_PRIM_H
#define ST_PRIM_H

#include "om.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*  Run a numbered primitive.  Returns 1 if it answered, 0 if it failed.  */
int     ST_primitive_dispatch(unsigned index);

/*
 *  The descriptor that holds this process's lock on its image's changes
 *  file, or -1 (Bugs4 FILES-B).  The driver takes it at start; it lives
 *  here because primitive 131's replace command has to move it onto the
 *  new file when condenseChanges puts one in the old one's place (Bugs5
 *  FILES-9).  POSIX only; on Windows it stays -1.
 */
extern int  ST_changes_lock_fd;

/*
 *  Rename `from' over `to' in one step, and when `to' is the changes file
 *  this process holds the lock on, carry the lock onto `from' first --
 *  primitive 131's replace, for the driver's own use: an image saved
 *  before its changes file was condensed gets the file it was saved with
 *  put back at start-up (src/main.c, put_back_the_changes_file; Bugs08
 *  FILES-15).  Zero, or -1 with errno.
 */
int     ST_replace_changes_file(const char *from, const char *to);

/*
 *  Hold this process's changes-file lock on the file at `path' from now
 *  on, letting go of the one held -- primitive 131's command 8, for the
 *  driver's own use: an image loaded beside two changes files is handed
 *  the one its methods point into, which need not be the one locked
 *  before it was read (src/main.c, name_changes_file_after; Bugs08
 *  FILES-7).  Zero, or -1 with errno: EWOULDBLOCK (EBUSY on Windows)
 *  when another process holds it.
 */
int     ST_take_changes_lock(const char *path);

/*
 *  What primitive 97 calls just before it writes the image, every other
 *  worker parked: the driver's note of what it has to know, at a later
 *  start, about the moment the image was saved -- the length of the
 *  changes file, which a -serve start cuts the file back to (src/main.c,
 *  note_changes_length; Bugs08 COMP-24).  NULL when nobody has set it.
 */
extern void (*ST_before_snapshot)(void);

/*
 *  Run the primitive implied by a special-selector bytecode (176 to 207).
 *  Returns 1 if it answered, in which case no send takes place.
 */
int     ST_special_selector_primitive(uint8_t code);

/*
 *  Asked by primitive 88, before it suspends a process, whether the driver
 *  that is running this one wants to end the run instead.  Answering 1
 *  means the hook has stopped the run (st_vm.running is 0) and the process
 *  is not to be parked; the primitive then answers nil as a suspend does.
 *  -eval's, for an error the 1983 library reports by opening a notifier
 *  and suspending -- see main.c (Bugs07 COMP-8).  NULL, the default, asks
 *  nobody.  Set by a single-threaded driver around its run, never while
 *  a worker pool is up.
 */
void    ST_set_suspend_hook(int (*hook)(st_oop process));

/*
 *  ----------  What this VM actually implements  ----------
 *
 *  A porting effort's first question about a body of Smalltalk source is
 *  which primitives it names that this VM does not answer, and that
 *  question is only useful if the answer distinguishes four cases rather
 *  than two.  A primitive that is ACCEPTED and does nothing is not the same
 *  as one that is implemented: the image's fallback code never runs, so a
 *  method relying on the effect fails silently instead of loudly.  And a
 *  primitive that is deliberately absent -- 198 and 199 are LABELS, read by
 *  a walk up the sender chain, and would break the exception system if they
 *  ever started succeeding -- must never appear on a list of things to go
 *  and implement.
 */
typedef enum {
    ST_PRIM_ABSENT = 0,     /*  not implemented; the method body runs      */
    ST_PRIM_PRESENT,        /*  implemented                                */
    ST_PRIM_ACCEPTED,       /*  succeeds and does nothing                  */
    ST_PRIM_TAG             /*  must fail: it is a mark, not an operation  */
} st_primitive_status;

/*
 *  What this VM does with a primitive number.  `name` is filled with a
 *  short description when it is not NULL, and left alone for ST_PRIM_ABSENT.
 */
st_primitive_status ST_primitive_status_of(unsigned index, const char **name);

/*
 *  Does a method of argument_count arguments supply what primitive index
 *  consumes?  The interpreter asks before every numbered primitive and runs
 *  the method's Smalltalk body when the answer is no (Bugs07 INTERP-6; the
 *  table in prim.c says why).  A number this VM does not dispatch fits any
 *  method: it fails anyway.
 *
 *  ST_primitive_arity answers the count itself, for tests and reports:
 *  ST_PRIM_ARITY_VARIES for the three that read it at run time (81, 83,
 *  132), ST_PRIM_ARITY_UNKNOWN for a number the table does not list.
 */
#define ST_PRIM_ARITY_VARIES    (-1)
#define ST_PRIM_ARITY_UNKNOWN   (-2)

int     ST_primitive_fits(unsigned index, unsigned argument_count);
int     ST_primitive_arity(unsigned index);

/*
 *  String>>hash: the number, and the function behind it.
 *
 *  Exported because the bootstrap places symbols in the library's own
 *  table, and the image finds them there by sending hash; the two have to
 *  be one function, and this is it.  The number is here rather than a bare
 *  223 in two files so that the bootstrap can recognise the method by it.
 */
#define ST_PRIMITIVE_STRING_HASH    223

uint32_t ST_string_hash_text(const void *bytes, size_t length);
uint32_t ST_string_hash_object(st_oop string);

/*  Is this an instance of Symbol?  migrate.c refuses to move one.  */
int     ST_is_symbol(st_oop p);

/*
 *  Bring the network up, with its hooks into the scheduler.  Done on the
 *  first socket primitive, and by `st2026 -serve' before its workers start;
 *  safe from any thread, any number of times.  0, or -1 and a message on
 *  standard error.
 */
int     ST_net_init(void);

/*  Stack helpers shared with the interpreter.  */
st_oop  ST_stack_value(uint32_t from_top);
st_oop  ST_stack_top(void);
void    ST_stack_put(uint32_t from_top, st_oop value);
void    ST_push(st_oop value);
st_oop  ST_pop(void);
void    ST_pop_n(uint32_t n);
void    ST_unpop(uint32_t n);
void    ST_send_selector(st_oop selector, uint32_t argc);

#ifdef __cplusplus
}
#endif

#endif  /*  ST_PRIM_H  */
