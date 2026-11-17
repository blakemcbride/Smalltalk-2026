/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Reading a source file, whatever format it is in.
 *
 *  The bootstrap used to drive the chunk reader directly and scrape class
 *  definitions out of chunk text as it went, which was exactly right while
 *  there was one format.  There are two now -- the 1983 bang format and
 *  Pharo's Tonel -- and there is no reason for the bootstrap to know which
 *  it is reading.  So a file is a source of EVENTS:
 *
 *      class_def       a class is defined
 *      class_side_def  its metaclass gains instance variables
 *      comment         a class comment
 *      method          one method, as text, for a named class
 *
 *  and the bootstrap supplies a sink.  The producer decides what the bytes
 *  mean; the sink decides what to do about it.
 *
 *  Two things fall out of this that are worth stating, because they are why
 *  the interface is shaped this way rather than as a parser returning a
 *  tree.  A method arrives as SOURCE TEXT with its file and line, so the
 *  compiler's diagnostics keep naming the place a human can look -- that
 *  file:line pair is how nearly every bug in this project was found, and a
 *  format that lost it would be a bad trade.  And a class extension, which
 *  Tonel has and the chunk format does not, needs no new machinery at all:
 *  it is a file that emits no class_def and several method events naming a
 *  class defined somewhere else.
 */

#ifndef ST_SOURCE_H
#define ST_SOURCE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  A growable list of names.
 *
 *  Shared with the bootstrap, which holds a class's instance variables this
 *  way, so that `items` can be handed to the compiler as
 *  `const char *const *` without copying anything.
 */
typedef struct {
    char      **items;
    unsigned    count;
    unsigned    capacity;
} st_names;

int         SRC_names_add(st_names *l, const char *text);
void        SRC_names_free(st_names *l);

/*  What a class definition says.  Absent lists are simply empty.  */
typedef struct {
    const char *name;
    const char *superclass;         /*  "" or "nil" for the root  */
    const char *category;

    const st_names *ivars;
    const st_names *class_ivars;
    const st_names *cvars;
    const st_names *pools;

    int         indexable;
    int         bytes;              /*  byte-indexable rather than pointer  */
    int         words;
    int         weak;               /*  the indexed fields are weak  */
    /*
     *  An ephemeron: the first named field is a KEY held weakly, and every
     *  field including the key is strong exactly as long as the key is
     *  reachable some other way.  Not an indexed shape at all -- Pharo's
     *  WeakKeyAssociation has three named fields and no indexed part.
     */
    int         ephemeron;

    /*
     *  A Trait rather than a Class.  It defines no instances and gets no
     *  place in the superclass chain; it is a named bag of methods that
     *  classes name in #traits.  The methods that follow it in the file
     *  arrive as ordinary method events naming the trait.
     */
    int         is_trait;

    /*
     *  The trait composition, verbatim -- "TA + TB".  Kept as written so a
     *  sink that cannot honour an operator can refuse the class and quote
     *  the expression that made it do so.  NULL when absent.
     */
    const char *traits;
    const char *unsupported_shape;  /*  "immediate", "compiledMethod" ... */
    /*
     *  The first key of a Tonel header that the reader does not know, for
     *  the sink to report; NULL when every key is known (Bugs08 COMP-13).
     */
    const char *unknown_key;
} st_source_class_def;

/*
 *  Where a method's lines are in its file.
 *
 *  A compiler error and a doctest name a line of the SOURCE they were
 *  handed, and a human wants the line of the FILE.  For a chunk method the
 *  two differ by a constant: the source is the file's own text from
 *  `line' on, so source line k is file line `line + k - 1'.
 *
 *  A Tonel method is not one piece of the file.  Its source is the
 *  pattern, a carriage return the reader adds, and the body after the
 *  `['; and Tonel allows any white space -- line ends included -- between
 *  the class name, the `>>', the pattern and the `['.  So the pattern's
 *  lines run on from the line the pattern starts on, the body's run on
 *  from the line the `[' is on, and the two are related by nothing the
 *  source records.  One number cannot carry that: the sinks used to be
 *  handed the line of the CLASS NAME and to assume the pattern was on it
 *  and ended at a `[' on the same line, which is how Pharo writes a
 *  method and is not how every person does -- `[' on a line of its own,
 *  or a class name broken from its `>>', put every compile error and
 *  every doctest that many lines early (Bugs07 COMP-5).
 *
 *  So a reader states both halves:
 *
 *      line        the file line the source's first line is on
 *      body        the source line the body begins on, or 0 when the
 *                  source is one run of the file's own lines (a chunk)
 *      body_line   the file line that source line is on
 *
 *  and SRC_file_line, below, is the one place that turns a source line
 *  into a file line -- for the bootstrap's errors and for the doctests
 *  alike, so the two cannot disagree.
 */
typedef struct {
    unsigned    line;
    unsigned    body;
    unsigned    body_line;
} st_source_lines;

/*
 *  The file line of source line `source_line' (one-based) of a method
 *  whose lines are `at'.  0 -- a compiler that could not say -- answers
 *  the method's own first line.
 */
unsigned    SRC_file_line(const st_source_lines *at, unsigned source_line);

/*
 *  Every callback answers non-zero to continue and zero to stop the file.
 *  diagnostic never stops anything; it reports something the producer could
 *  not act on, and the sink decides whether that is fatal.
 */
typedef struct {
    int  (*class_def)(const st_source_class_def *def, void *user);
    int  (*class_side_def)(const char *name, const st_names *ivars,
                           void *user);
    int  (*comment)(const char *class_name, int class_side, const char *text,
                    void *user);
    int  (*method)(const char *class_name, int class_side,
                   const char *category, const char *source,
                   const char *file, const st_source_lines *lines,
                   void *user);
    void (*diagnostic)(const char *file, unsigned line, const char *message,
                       void *user);
} st_source_sink;

/*
 *  ----------  A very small STON  ----------
 *
 *  Tonel headers are written in it, and so are the profiles that say which
 *  packages make an image, so there is one reader rather than two.  Only
 *  what those two need: an object of `#key : value` pairs, where a value is
 *  a symbol, a string, a list of them, a number, or a constant.  Values
 *  arrive as text and the caller knows which keys mean what.
 */

typedef struct {
    const char *text;
    size_t      length;
    size_t      pos;
    unsigned    line;
    unsigned    unclosed_comment;   /*  0, or the line a comment that ran
                                        to the end of the text opened on  */
} st_cursor;

typedef struct {
    char        key[64];
    /*
     *  1024, not 256.  A trait composition is a scalar and can be long:
     *  Pharo's BagTest writes 329 characters of #traits and 471 of
     *  #classTraits.  Truncating one produced a reader that could parse
     *  every file it was given and quietly disagreed about what two of the
     *  fields said.
     */
    char        value[1024];        /*  a scalar  */
    st_names    list;               /*  a [ ... ] */
    int         is_list;
    int         is_nil;
    /*
     *  A list entry carried "=> Something", as Pharo's #slots does when a
     *  slot is not a plain instance variable: #a => WeakSlot.  The first
     *  such qualifier is kept, so a reader can refuse the class by name
     *  rather than by failing to parse it.
     */
    int         is_qualified;
    char        qualifier[64];
} st_ston_pair;

#define ST_STON_MAX_PAIRS   32

/*  Whitespace and "comments"; the last comment seen is kept if asked for.  */
void        SRC_skip_separators(st_cursor *c, char *comment,
                                size_t comment_len);

/*
 *  The same, answering the last comment as a string the caller must free --
 *  or NULL if there was none.  For a class comment, which has no length a
 *  reader is entitled to assume.
 */
char       *SRC_take_comment(st_cursor *c);

/*
 *  Read "{ #a : b, #c : [ d, e ] }" at the cursor.  Answers 0 and fills
 *  `error` on a malformed header.  The caller frees each pair's list.
 */
int         SRC_ston_object(st_cursor *c, st_ston_pair *pairs,
                            unsigned *count, unsigned max,
                            char *error, size_t error_len);
void        SRC_ston_free(st_ston_pair *pairs, unsigned count);

/*  A scalar value by key, or NULL when absent or nil.  */
const char *SRC_ston_value(const st_ston_pair *pairs, unsigned count,
                           const char *key);
/*  A list value by key, or NULL.  */
const st_names *SRC_ston_list(const st_ston_pair *pairs, unsigned count,
                              const char *key);
/*  The pair itself, for a caller that needs to know it was qualified.  */
const st_ston_pair *SRC_ston_pair_named(const st_ston_pair *pairs,
                                        unsigned count, const char *key);

/*  Slurp a whole file.  The caller frees the result.  */
char       *SRC_slurp(const char *path, size_t *length, char *error,
                      size_t error_len);

/*
 *  Read one file, dispatching on its suffix:
 *
 *      .st  .stClass                the 1983 bang/chunk format
 *      .class.st  .extension.st  .trait.st  package.st     Tonel
 *
 *  Answers 1 on success, 0 if the file could not be read or a callback
 *  stopped it.  `error` is filled on failure.
 */
int SRC_read(const char *path, const st_source_sink *sink, void *user,
             char *error, size_t error_len);

/*  Which producer a path selects, for reporting.  */
const char *SRC_format_of(const char *path);

#ifdef __cplusplus
}
#endif

#endif  /*  ST_SOURCE_H  */
