/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The Smalltalk-80 compiler.  See compiler.h for scope.
 *
 *  This is a single-pass recursive-descent compiler: it parses and emits at
 *  once, because Smalltalk's grammar needs no lookahead beyond one token and
 *  the bytecode set maps onto the grammar directly.  Jumps whose distance is
 *  not yet known are patched afterwards, which is the only backward step.
 */

#include "compiler.h"
#include "lexer.h"
#include "interp.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TEMPS       64
#define MAX_ARGS        16
#define MAX_BLOCK_DEPTH 16

/*
 *  How deeply an expression may nest, in parentheses, braces, blocks and
 *  literal arrays together.
 *
 *  This is a C-stack limit made visible.  compile_primary reaches
 *  compile_expression for a parenthesis and compile_expression reaches
 *  compile_primary again, and each turn of that holds two compiler_marks
 *  -- each carrying a whole st_token -- plus a name buffer, about 2.7 KB;
 *  three thousand parentheses exhausted an 8 MB thread stack and the
 *  server died of SIGSEGV with nothing to read.  A literal array nested
 *  ten thousand deep did the same through parse_literal_array, which keeps
 *  64 oops per level.  Nothing counted depth: MAX_SCOPES bounds real
 *  blocks, "method is too long" happens to save nested conditionals, and
 *  parentheses emit no bytes at all.  Bugs3 B2.
 *
 *  256 is far past any method anyone writes and far short of the stack:
 *  a quarter of a megabyte at the worst per-level cost, on every thread
 *  this compiler runs on.  1983's Parser raises RecursionDepthExceeded at
 *  its own ceiling; this one refuses by name at a lower one.
 */
#define MAX_NESTING     256

/*
 *  What the bytecode set can address, which the header and the extended
 *  bytecodes fix and this compiler must refuse rather than mask:
 *
 *      temporaries and arguments   header temp field, five bits      31
 *      a frame slot                bytecodes 128..130, six bits       63
 *      an instance variable        bytecodes 128..130, six bits       63
 *      a method's arguments        header extension, five bits        31
 *      a block's arguments         bytecode 143, four bits            15
 *      a vector's slots            bytecode 138, seven bits          127
 *
 *  Every one of these used to be masked away at emission -- `temps & 31',
 *  `index & 63', `argc & 15' -- so a method with 32 temporaries started
 *  its stack on top of its first temporary, the 65th instance variable
 *  read and wrote the first, and a 16-argument block installed with
 *  numArgs 0.  Wrong answers, nothing said.  Bugs3 B22, B23, B24.
 */
#define MAX_HEADER_TEMPS    31
#define MAX_FRAME_INDEX     63
#define MAX_IVAR_INDEX      63
#define MAX_METHOD_ARGS     31
#define MAX_BLOCK_ARGS      15
#define MAX_VECTOR_SIZE     127
/*
 *  A byte-array literal's size.
 *
 *  Raised from 1024 because Pharo embeds whole fonts as byte-array
 *  literals -- SourceSansProRegular>>fontContentsData is one method and one
 *  literal, and it is over a quarter of a megabyte.  Nothing about the
 *  format cares; this was only ever a scratch buffer.
 *
 *  Which is why it is on the HEAP.  Half a megabyte of automatic storage
 *  inside a recursive-descent parser is a stack overflow waiting for a
 *  deeply nested method, and it would arrive as a crash with nothing to
 *  read.
 */
#define MAX_BYTE_ARRAY  (1024 * 1024)
#define MAX_PRAGMAS     16
#define MAX_PRAGMA_ARGS 8

/*  Save and restore enough to compile a stretch of source a second time.  */
/*  The most names one method may declare, across every scope in it.  */
#define MAX_DECLS       192

typedef struct {
    st_lexer_state  lexer;
    st_token        token;
    unsigned        length;
    unsigned        literal_count;
    unsigned        name_count;
    /*
     *  Blocks are numbered as the parser meets them, so an abandoned parse
     *  must give its numbers back -- otherwise the two passes disagree about
     *  which scope a block is, and every frame index after it is wrong.
     */
    unsigned        block_seen;
    unsigned        inline_seen;
    unsigned        decl_count;
    unsigned        decl_visible;
    unsigned        decl_seen;
    /*  The source map, which an abandoned parse must give back too.  */
    size_t          last_end;
    size_t          map_used;
} compiler_mark;

/*
 *  ----------  Scopes, for the closure dialect  ----------
 *
 *  A Blue Book block has no frame of its own: its arguments and temporaries
 *  live in the home method's, which is exactly why two activations of one
 *  block tread on each other.  A closure activation has a frame, so the
 *  compiler has to know which frame every name belongs to -- and that is a
 *  whole-method property, which is why this dialect needs two passes.
 *
 *  Each frame is laid out
 *
 *      [ arguments ][ copied values ][ vector ][ local temporaries ]
 *
 *  A name referenced from an inner scope and ASSIGNED anywhere cannot be
 *  copied by value, because the two scopes have to see each other's stores.
 *  It moves into a "vector" -- an Array in a frame slot -- and inner scopes
 *  copy the vector instead, so they share the variable rather than its
 *  value.  A name that is captured but never assigned is copied directly;
 *  that is the common case and it costs nothing.
 *
 *  The bookkeeping that makes this more than an afternoon: a block nested
 *  two deep that reads a grandparent's boxed name needs the grandparent's
 *  VECTOR, which means the block's parent must copy that vector too, even
 *  though the parent never mentions the name.  Needs therefore propagate up
 *  the scope tree, which is what record_need does.
 *
 *  Simplifying to one vector for the whole method would be wrong in a way
 *  that hides: an outer block's own captured temporaries would then be
 *  shared between that block's own activations.
 *
 *  The same hiding wrong, one level down: an INLINED block -- the body of
 *  a whileTrue:, an arm of an ifTrue: -- has no activation of its own, so
 *  its temporaries are hoisted into the enclosing frame, and a hoisted
 *  name that an inner closure shares went into the enclosing scope's one
 *  vector.  Every iteration's closures then shared it.  So a vector is
 *  named by (scope, group), where group 0 is the scope's own and every
 *  other group is one inlined block's; an inlined block's vector sits in
 *  the enclosing frame like its own and is made afresh each time the
 *  block is entered.  See enter_inline_temporaries.  Bugs6 COMP-5.
 */

/*
 *  The longest variable name the frame tables hold, terminator included.
 *
 *  Sixty-four used to be it, and going past it did not refuse the name --
 *  it stored a DIFFERENT one.  The declaration truncated and so did every
 *  use, but an assignment target was looked up against the full text, so
 *  "| ccc...(64 c's) | ccc...(64 c's) := 5" reported "cannot assign to
 *  'ccc...'", which is the one thing that was not wrong with the code.
 *  Now the ceiling is twice as far away and hitting it says so by name.
 */
#define MAX_NAME        128

/*
 *  Blocks per method.  Thirty-two was generous for 1983 source and is not
 *  for a Metacello baseline, which is one method holding a spec for every
 *  package in a project -- four of Pharo's exceed it.  The bytecode limit
 *  that matters is elsewhere and unchanged: numCopied is four bits.
 */
#define MAX_SCOPES      256
#define MAX_COPIED      15      /*  numCopied is four bits in bytecode 143  */
#define MAX_NEEDS       512

typedef struct {
    char        name[MAX_NAME];
    unsigned    scope;
    int         is_argument;
    int         assigned;       /*  appears as an assignment target  */
    int         captured;       /*  read or written from an inner scope  */
    /*
     *  Which vector of its scope it would go in: 0 for a name the scope
     *  declares itself, else the number of the inlined block that declares
     *  it.  Numbered as the parser meets them, in both passes.
     */
    unsigned    group;
    /*
     *  Out of scope for good: the inlined block that declared it has
     *  closed (Bugs10 COMP-7).  See compile_inline_block.
     */
    int         hidden;
    /*  Decided between the passes.  */
    int         remote;         /*  lives in a vector of its scope  */
    unsigned    vector;         /*  which one, if remote: an index into vectors[]  */
    unsigned    slot;           /*  frame slot, or slot within the vector  */
} var_decl;

typedef struct {
    int         is_vector;      /*  copying a vector, not a value  */
    unsigned    which;          /*  vector index if is_vector, else decl index  */
    unsigned    slot;           /*  where it lands in this frame           */
} copied_item;

/*
 *  One vector: an Array in a frame slot of `scope', holding that scope's
 *  remote names of one group.  Laid out by plan_frames.
 */
typedef struct {
    unsigned    scope;
    unsigned    group;
    unsigned    size;
    unsigned    slot;
} vector_info;

/*  A vector holds at least one name, so there are never more than names.  */
#define MAX_VECTORS     MAX_DECLS

typedef struct {
    unsigned    parent;
    unsigned    argc;
    copied_item copied[MAX_COPIED];
    unsigned    copied_count;
    unsigned    inline_vectors; /*  vectors of inlined blocks in this scope  */
    unsigned    locals;         /*  non-remote, non-argument names  */
    unsigned    frame_size;     /*  args + copied + vectors + locals  */
} scope_info;

typedef struct {
    st_lexer                   *lx;
    st_token                    token;      /*  the current token  */
    const st_compile_context   *ctx;
    st_compiled_code           *out;

    /*
     *  Which language this is being compiled as.  Blue Book is the default
     *  and is byte-for-byte what it always was: the closure machinery below
     *  is reached only when the caller asks for it, so the 1983 library and
     *  the trace oracle cannot be affected by any of it.
     */
    int         dialect;
    int         pass;           /*  0 records names, 1 emits  */

    var_decl    decls[MAX_DECLS];
    unsigned    decl_count;
    /*
     *  How many of them are lexically in scope at this point.  See
     *  find_decl for why this is not simply decl_count.
     */
    unsigned    decl_visible;
    /*
     *  How many declarations the parser has MADE, as against how many are
     *  in scope.  The two differ after an inlined block, which puts its
     *  temporaries back out of scope without unmaking them.
     *
     *  Pass zero can use decl_count for this and pass one cannot -- the
     *  array is already built, so pass one only walks along it -- and
     *  advancing pass one's cursor by one where pass zero jumps to an
     *  absolute index is exactly the off-by-N that made a block argument
     *  resolve to a hoisted temporary of the same name.
     */
    unsigned    decl_seen;
    scope_info  scopes[MAX_SCOPES];
    unsigned    scope_count;
    unsigned    current_scope;
    unsigned    block_seen;     /*  how many real blocks so far, both passes */
    unsigned    inline_seen;    /*  and inlined blocks with temporaries  */
    vector_info vectors[MAX_VECTORS];
    unsigned    vector_count;
    struct {
        unsigned    scope;
        unsigned    decl;
    }           needs[MAX_NEEDS];
    unsigned    need_count;

    /*
     *  Pragmas the method declared, other than the two primitive forms,
     *  which mean something to the compiler rather than to the image.
     *
     *  The keyword is as long as parse_pragma's selector, which refuses
     *  one that will not fit.  It was 64 bytes and copied with "%.63s", so
     *  a keyword of 64 characters or more was kept cut -- `pragmaAt:' with
     *  the real keyword answered nil, the Pragma's selector had fewer
     *  parts than arguments, and the decompiled text did not compile --
     *  without a word, where the seventeenth pragma is refused by name
     *  (Bugs08 COMP-21).
     */
    struct {
        char        keyword[256];
        st_oop      args[MAX_PRAGMA_ARGS];
        unsigned    argc;
    }           pragmas[MAX_PRAGMAS];
    unsigned    pragma_count;
    /*  How many of the three primitive forms this pass has read.  */
    unsigned    primitives_read;

    /*
     *  The innermost literal-array buffer being filled, or NULL; see
     *  literal_elements.  Walked by COMPILE_visit_roots.
     */
    struct literal_elements *open_elements;

    /*  Argument and temporary names, arguments first as the frame expects. */
    char        names[MAX_TEMPS][MAX_NAME];
    unsigned    name_count;
    unsigned    argument_count;
    /*
     *  Which of `names' are ARGUMENTS, so that an assignment to one can be
     *  refused.  1983's Parser says "Cannot store into argument" for a
     *  method argument, and this compiler stored into any name it could
     *  find a slot for, so `zzArg: a  a := 5. ^a' compiled and answered
     *  5.  Bugs3 B31.  Kept beside names[] because that is the table the
     *  Blue Book dialect resolves from; the closure dialect keeps the same
     *  fact in var_decl.is_argument.
     */
    unsigned char name_is_argument[MAX_TEMPS];
    /*
     *  Which of `names' are out of scope but still hold their slot: a Blue
     *  Book block's arguments and temporaries after its closing bracket.
     *  A 1983 block has no frame, its arguments are temporaries of the
     *  home method, and 1983's Encoder gives each distinctly named one a
     *  slot of its own for the life of the method.  This compiler gave the
     *  slot back when the block closed, so the next block's arguments took
     *  it: a block that called an earlier sibling had its own argument
     *  overwritten -- `b2 := [:q | b1 value: q + 1. q]' answered 6 for 5
     *  -- where the method compiled by 1983's compiler in the same image
     *  answered 5 (Bugs08 COMP-11).  Now the name is hidden at the bracket
     *  and the slot kept.  resolve_for does not see a hidden name; a later
     *  block argument of the SAME name takes its slot, as in 1983.  The
     *  closure dialect does not use this: its blocks have frames.
     */
    unsigned char name_hidden[MAX_TEMPS];

    /*
     *  How many expressions, literal arrays and blocks are open around the
     *  one being compiled.  Compared against MAX_NESTING, which see.
     */
    unsigned    depth;

    /*
     *  The most names ever in scope at once.
     *
     *  name_count falls back when a block's arguments go out of scope, so it
     *  ends the method describing only the method's own temporaries -- while
     *  the frame has to be big enough for every slot any block ever used.
     *  The context holds the temporaries first and the working stack
     *  immediately above them, so undercounting does not merely waste room:
     *  the stack starts ON TOP of the block arguments, and a block storing
     *  its argument overwrites whatever the stack had put there.
     *
     *  VariableNode class>>initialize is where this surfaced.  It reads
     *  "encoder fillDict: ... mapping: ((1 to: n) collect: [:i | ...]) ...",
     *  and the block argument shared its slot with the first thing pushed
     *  for that send, which was the encoder.  The send went out with 32 --
     *  the last value of i -- as its receiver, so the compiler's own tables
     *  were never built and every method compiled inside the image came out
     *  in a larger dialect than the same source compiled in C.
     */
    unsigned    max_names;

    /*
     *  Where an inlined loop's nil answer was emitted, if the last thing
     *  emitted was one.  A loop in statement position has no value anyone
     *  wants, and pushing nil only to pop it off is two dead bytes that the
     *  1983 compiler does not emit -- see discard_statement_value.
     */
    size_t      loop_nil_end;

    /*
     *  Where a store that did NOT pop its value was emitted, if it was the
     *  last thing emitted.
     *
     *  An assignment leaves its value on the stack, because "b _ a _ 1" is
     *  legal and the inner one has to answer something.  In statement
     *  position nobody wants it, and the bytecode set has a store-and-pop
     *  for exactly that -- one byte where a store and a separate pop are
     *  three.  The 1983 compiler emits it; recording where the store began
     *  is what lets discard_statement_value go back and do the same.
     */
    size_t      store_at;
    size_t      store_end;
    int         store_kind;
    unsigned    store_index;
    st_oop      store_association;

    /*  Whether a super send was emitted, and so needs the class literal.  */
    int         used_super;

    /*
     *  Where the receiver of the outermost message just compiled ended.
     *
     *  A cascade sends to the receiver of the LAST message before the
     *  semicolon, not to the primary.  In
     *
     *      OrderedCollection new add: 1; add: 2
     *
     *  the cascade receiver is "OrderedCollection new", so add: 2 goes to
     *  the collection.  Marking after the primary instead sends it to the
     *  class, which answers something plausible and wrong.
     *
     *  Each level records its own receiver and assigns here after emitting
     *  its send, so the outermost assignment lands last -- inner calls,
     *  including the ones that compile arguments, have already returned.
     */
    compiler_mark receiver_mark;

    /*
     *  For the source map (see note_source): where the token most recently
     *  consumed ends, and how much of out->source_map is written.
     *  map_full is sticky -- a map that did not fit once is not handed
     *  back at all, rather than handed back with holes.
     */
    size_t      last_end;
    size_t      map_used;
    int         map_full;

    int         failed;
} st_compiler;

#define NO_LOOP_NIL     ((size_t) -1)
#define NO_STORE        ((size_t) -1)

/*  Which of the three store emitters left the value on the stack.  */
#define STORE_TEMPORARY         0
#define STORE_RECEIVER          1
#define STORE_LITERAL           2

/*  ----------  Diagnostics  ----------  */

static void
fail(st_compiler *c, const char *fmt, ...)
{
    va_list ap;

    if (c->failed)
        return;
    c->failed = 1;
    va_start(ap, fmt);
    vsnprintf(c->out->error, sizeof c->out->error, fmt, ap);
    va_end(ap);
    c->out->error_line   = c->token.line;
    c->out->error_offset = c->token.offset;
}

/*
 *  Refuse a name the frame tables cannot hold, rather than storing a
 *  shorter one that means something else.  See MAX_NAME.
 *
 *  Answers whether it fits.  Callers that ignore the answer are still
 *  correct: fail() has set c->failed, so at() answers false, every parse
 *  loop unwinds, and the first message is the one that reaches the caller.
 */
static int
name_fits(st_compiler *c, const char *name)
{
    size_t  length = strlen(name);

    if (length < MAX_NAME)
        return 1;
    fail(c, "'%.32s...' is %u characters long; a variable name here may be "
            "at most %u", name, (unsigned) length, (unsigned) MAX_NAME - 1);
    return 0;
}

/*  ----------  Token handling  ----------  */

static void
advance(st_compiler *c)
{
    if (c->failed)
        return;
    c->last_end = c->token.end;
    LEX_next(c->lx, &c->token);
    if (c->token.kind == ST_TOK_ERROR) {
        fail(c, "%s", c->token.text);
        return;
    }
    /*
     *  A name is not data.
     *
     *  A string or a symbol may be as long as it likes -- the lexer keeps
     *  the whole of it, see st_token.long_text -- but an identifier, a
     *  keyword or a binary selector past what a token holds would be
     *  truncated by the buffers this file resolves names and builds
     *  selectors in, and a truncated name is a name that resolves to
     *  something else.  Refused here, once, rather than mis-read in eight
     *  places; below this line every one of those buffers is provably big
     *  enough for any token that reaches it.
     */
    if (c->token.long_text
     && (c->token.kind == ST_TOK_IDENTIFIER
      || c->token.kind == ST_TOK_KEYWORD
      || c->token.kind == ST_TOK_BINARY))
        fail(c, "'%.32s...' is %u characters long; a name may be at most %u",
             c->token.text, (unsigned) c->token.text_length,
             (unsigned) (sizeof c->token.text - 1));
}

static int
at(st_compiler *c, st_token_kind kind)
{
    return !c->failed && c->token.kind == kind;
}

static int
accept(st_compiler *c, st_token_kind kind)
{
    if (!at(c, kind))
        return 0;
    advance(c);
    return 1;
}

/*
 *  Accept the bar that closes a block's argument list.
 *
 *  "[ :index || segment | ... ]" writes that bar hard against the bar that
 *  opens the temporaries, and the lexer -- which cannot see the grammar --
 *  hands the pair over as one two-character binary selector.  Only the
 *  parser knows that a block's arguments have just ended and that what
 *  follows can only be bars, so the splitting belongs here: take the first
 *  and leave a bar token standing for the second.
 */
/*
 *  Whether the token is the binary selector `text', which the lexer makes
 *  of bars it cannot tell from one.
 */
static int
at_binary(st_compiler *c, const char *text)
{
    return at(c, ST_TOK_BINARY) && strcmp(c->token.text, text) == 0;
}

/*
 *  Accept a bar that closes a declaration: method or block temporaries,
 *  an inlined block's, a block's arguments.
 *
 *  The lexer makes a bar a binary selector when a binary character
 *  follows it, and a minus that begins a number is one, so `| t |-1 abs'
 *  and `[:a|-1]' came here as the selector `|' and the literal -1 --
 *  right in an expression, where `3 |-1' is `3 | -1', and never what a
 *  declaration's closing bar is: an expression cannot begin with a
 *  binary selector, so a `|' where the grammar wants a closing bar is
 *  that bar whatever the lexer called it.  The C compiler refused all of
 *  these (`expected | after temporaries') where the image's own Parser
 *  and Pharo read them, and the two compilers are to accept one language
 *  (Bugs10 COMP-4).
 */
static int
accept_closing_bar(st_compiler *c)
{
    if (accept(c, ST_TOK_BAR))
        return 1;
    if (at_binary(c, "|")) {
        advance(c);
        return 1;
    }
    return 0;
}

/*
 *  An empty declaration written as one token, `||': taken where a
 *  declaration may begin, which an expression never does with a binary
 *  selector -- `foo || ^1' is a method with no temporaries (Bugs10
 *  COMP-4).
 */
static int
accept_empty_declaration(st_compiler *c)
{
    if (!at_binary(c, "||"))
        return 0;
    advance(c);
    return 1;
}

static int
accept_argument_bar(st_compiler *c)
{
    if (accept_closing_bar(c))
        return 1;
    if (at(c, ST_TOK_BINARY) && strcmp(c->token.text, "||") == 0) {
        c->token.kind        = ST_TOK_BAR;
        c->token.text[0]     = '|';
        c->token.text[1]     = '\0';
        c->token.long_text   = NULL;
        c->token.text_length = 1;
        return 1;
    }
    return 0;
}

/*  ----------  Emission  ----------  */

static void
emit(st_compiler *c, uint8_t byte)
{
    if (c->failed)
        return;
    if (c->out->length >= sizeof c->out->bytecodes) {
        fail(c, "method is too long");
        return;
    }
    c->out->bytecodes[c->out->length++] = byte;
}

/*  Record a literal, reusing an identical one.  */
static unsigned
literal_index(st_compiler *c, st_oop value)
{
    unsigned    i;

    for (i = 0; i < c->out->literal_count; ++i) {
        if (c->out->literals[i] == value)
            return i;
    }
    /*
     *  The header holds the count in six bits, so 63 is the ceiling and
     *  exceeding it is not a thing to mask away -- see ST_HEADER_LITERAL_MAX
     *  in interp.h.  The 1983 Encoder refuses here too, with the same
     *  advice.
     */
    if (c->out->literal_count >= ST_HEADER_LITERAL_MAX) {
        fail(c, "more than %u literals referenced; split this method",
             (unsigned) ST_HEADER_LITERAL_MAX);
        return 0;
    }
    c->out->literals[c->out->literal_count] = value;
    return c->out->literal_count++;
}

/*
 *  Whether two literal constants are one literal: the same object, or of
 *  one class with the same contents -- a String's or a LargeInteger's
 *  bytes, a Float's words, an Array's elements compared by this same
 *  rule.  Any other kind of pointer object is one literal only with
 *  itself.
 *
 *  The 1983 Encoder keeps a method's literals in a LiteralDictionary,
 *  whose rule is `the same class and =', and Pharo's compiler merges
 *  equal literals too, so in both of them the two 'test's of
 *  `d at: 'test' put: nil. d associationAt: 'test'' are one String and
 *  an identity dictionary finds the key it was given.  This compiler
 *  merged only identical objects, and every literal it reads is a new
 *  one, so they were two, and Pharo's
 *  WeakIdentityValueDictionaryTest>>testReturnedAssociationsAreRight
 *  failed with `object not found' (Bugs08 KERNB-3).
 *
 *  The class has to match and not only the contents, which is the reason
 *  1983 has a LiteralDictionary at all: 3 and 3.0 are =, and a method
 *  that pushes both must push both.  An Array's elements are held to the
 *  same rule, which is stricter than 1983's Array = (#(1) = #(1.0) there)
 *  and is what Pharo's literalEqual: asks.
 */
static int
same_literal(st_oop a, st_oop b, unsigned depth)
{
    uint32_t    n;
    uint32_t    i;

    if (a == b)
        return 1;
    if (depth > 16 || OM_is_int(a) || OM_is_int(b)
        || !OM_is_object(a) || !OM_is_object(b)
        || OM_fetch_class(a) != OM_fetch_class(b))
        return 0;
    if (OM_pointer_bit(a)) {
        if (OM_fetch_class(a) != ST_CLASS_ARRAY)
            return 0;
        n = OM_fetch_word_length(a);
        if (n != OM_fetch_word_length(b))
            return 0;
        for (i = 0; i < n; ++i) {
            if (!same_literal(OM_fetch_pointer(i, a), OM_fetch_pointer(i, b),
                              depth + 1))
                return 0;
        }
        return 1;
    }
    if (OM_words_bit(a)) {
        n = OM_fetch_word_length(a);
        if (n != OM_fetch_word_length(b))
            return 0;
        for (i = 0; i < n; ++i) {
            if (OM_fetch_word(i, a) != OM_fetch_word(i, b))
                return 0;
        }
        return 1;
    }
    n = OM_fetch_byte_length(a);
    if (n != OM_fetch_byte_length(b))
        return 0;
    for (i = 0; i < n; ++i) {
        if (OM_fetch_byte(i, a) != OM_fetch_byte(i, b))
            return 0;
    }
    return 1;
}

static void
emit_push_literal_constant(st_compiler *c, st_oop value)
{
    unsigned    index;
    unsigned    i;

    /*  An equal literal already in the frame is this one; see same_literal.  */
    for (i = 0; i < c->out->literal_count; ++i) {
        if (same_literal(c->out->literals[i], value, 0)) {
            value = c->out->literals[i];
            break;
        }
    }
    index = literal_index(c, value);

    if (index < 32) {
        emit(c, (uint8_t) (32 + index));
    }  else  {
        emit(c, 128);
        emit(c, (uint8_t) (0x80 | (index & 63)));
    }
}

static void
emit_push_literal_variable(st_compiler *c, st_oop association)
{
    unsigned    index = literal_index(c, association);

    if (index < 32) {
        emit(c, (uint8_t) (64 + index));
    }  else  {
        emit(c, 128);
        emit(c, (uint8_t) (0xC0 | (index & 63)));
    }
}

/*
 *  The extended push and store bytecodes carry a two-bit kind and a six-bit
 *  index, so 63 is the last frame slot and the last instance variable they
 *  can name.  Masking a larger index down named a DIFFERENT slot: the 65th
 *  instance variable was read and written as the first, and temporary 64
 *  as temporary 0.  Refused here, once, for every emitter that writes the
 *  six-bit form.  Bugs3 B22, B23.
 */
static int
frame_index_fits(st_compiler *c, unsigned index)
{
    if (index <= MAX_FRAME_INDEX)
        return 1;
    fail(c, "this frame needs %u slots and the bytecode set addresses %u",
         index + 1, (unsigned) MAX_FRAME_INDEX + 1);
    return 0;
}

static int
receiver_index_fits(st_compiler *c, unsigned index)
{
    if (index <= MAX_IVAR_INDEX)
        return 1;
    fail(c, "instance variable %u is beyond the %u the bytecode set can "
            "address", index + 1, (unsigned) MAX_IVAR_INDEX + 1);
    return 0;
}

static void
emit_push_temporary(st_compiler *c, unsigned index)
{
    if (index < 16)
        emit(c, (uint8_t) (16 + index));
    else if (frame_index_fits(c, index)) {
        emit(c, 128);
        emit(c, (uint8_t) (0x40 | index));
    }
}

static void
emit_push_receiver_variable(st_compiler *c, unsigned index)
{
    if (index < 16)
        emit(c, (uint8_t) index);
    else if (receiver_index_fits(c, index)) {
        emit(c, 128);
        emit(c, (uint8_t) index);
    }
}

/*  Remember a store that left its value, so a statement can take it back.  */
static void
note_store(st_compiler *c, size_t at, int kind, unsigned index, st_oop assoc)
{
    c->store_at          = at;
    c->store_end         = c->out->length;
    c->store_kind        = kind;
    c->store_index       = index;
    c->store_association = assoc;
}

/*  Store into a name held in a vector.  141 keeps the value, 142 pops it. */
static void
emit_store_remote(st_compiler *c, unsigned index, unsigned vector, int pop)
{
    emit(c, (uint8_t) (pop ? 142 : 141));
    emit(c, (uint8_t) index);
    emit(c, (uint8_t) vector);
}

static void
emit_store_temporary(st_compiler *c, unsigned index, int pop)
{
    size_t  at = c->out->length;

    if (pop && index < 8) {
        emit(c, (uint8_t) (104 + index));
        return;
    }
    if (!frame_index_fits(c, index))
        return;
    emit(c, (uint8_t) (pop ? 130 : 129));
    emit(c, (uint8_t) (0x40 | index));
    if (!pop)
        note_store(c, at, STORE_TEMPORARY, index, ST_NIL);
}

static void
emit_store_receiver_variable(st_compiler *c, unsigned index, int pop)
{
    size_t  at = c->out->length;

    if (pop && index < 8) {
        emit(c, (uint8_t) (96 + index));
        return;
    }
    if (!receiver_index_fits(c, index))
        return;
    emit(c, (uint8_t) (pop ? 130 : 129));
    emit(c, (uint8_t) index);
    if (!pop)
        note_store(c, at, STORE_RECEIVER, index, ST_NIL);
}

static void
emit_store_literal_variable(st_compiler *c, st_oop association, int pop)
{
    unsigned    index = literal_index(c, association);
    size_t      at = c->out->length;

    emit(c, (uint8_t) (pop ? 130 : 129));
    emit(c, (uint8_t) (0xC0 | (index & 63)));
    if (!pop)
        note_store(c, at, STORE_LITERAL, index, association);
}

/*
 *  The special selectors have one-byte sends.  Matching them is what makes
 *  compiled code compact, and it is required to match the 1983 bytecodes.
 */
static const char *const arithmetic_selectors[16] = {
    "+", "-", "<", ">", "<=", ">=", "=", "~=",
    "*", "/", "\\\\", "@", "bitShift:", "//", "bitAnd:", "bitOr:"
};

static const char *const special_selectors[16] = {
    "at:", "at:put:", "size", "next", "nextPut:", "atEnd", "==", "class",
    "blockCopy:", "value", "value:", "do:", "new", "new:", "x", "y"
};

static void
emit_send(st_compiler *c, const char *selector, unsigned argc, int to_super)
{
    unsigned    i;
    st_oop      symbol;
    unsigned    index;

    if (to_super)
        c->used_super = 1;
    if (!to_super) {
        for (i = 0; i < 16; ++i) {
            if (strcmp(selector, arithmetic_selectors[i]) == 0) {
                emit(c, (uint8_t) (176 + i));
                return;
            }
        }
        for (i = 0; i < 16; ++i) {
            if (strcmp(selector, special_selectors[i]) == 0) {
                emit(c, (uint8_t) (192 + i));
                return;
            }
        }
    }

    symbol = c->ctx->intern_symbol(selector, c->ctx->user);
    index  = literal_index(c, symbol);

    if (!to_super && argc <= 2 && index < 16) {
        emit(c, (uint8_t) (208 + argc * 16 + index));
        return;
    }
    if (argc <= 7 && index < 32) {
        emit(c, (uint8_t) (to_super ? 133 : 131));
        emit(c, (uint8_t) ((argc << 5) | index));
        return;
    }
    emit(c, (uint8_t) (to_super ? 134 : 132));
    emit(c, (uint8_t) argc);
    emit(c, (uint8_t) index);
}

/*
 *  ----------  The source map  ----------
 *
 *  A debugger shows which send a frame is waiting on by selecting it in
 *  the method's source, and to do that it needs, for each send, where the
 *  send's bytes end and which characters it was compiled from.  1983's
 *  Debugger asked the image's own compiler, which lays a method out the
 *  Blue Book way: a block is a blockCopy: send and its body, a vector is
 *  not there at all.  Once this compiler laid out the methods the
 *  Debugger shows, every pc after the first block meant something else to
 *  that map, and the selection landed on the wrong message -- `+ e' for a
 *  frame suspended in `suspend', `suspend' for one waiting on inject:into:
 *  (Bugs07 X-26).  So the compiler that emitted the bytes says where they
 *  came from: after each send and each ^, the offset just past it and the
 *  first and last character of its message, 1-based, as the image's
 *  Interval for a selection is.  An abandoned parse gives back what it
 *  wrote (mark and rewind_to), and a pass starts the map again.
 */
static void
note_source(st_compiler *c, size_t start, size_t stop)
{
    char    entry[64];
    int     n;

    if (c->failed || c->map_full)
        return;
    n = snprintf(entry, sizeof entry, "%s%u %lu %lu",
                 c->map_used > 0 ? " " : "", c->out->length,
                 (unsigned long) start + 1, (unsigned long) stop);
    if (n < 0 || c->map_used + (size_t) n + 1 > sizeof c->out->source_map) {
        c->map_full = 1;
        return;
    }
    memcpy(c->out->source_map + c->map_used, entry, (size_t) n + 1);
    c->map_used += (size_t) n;
}

/*
 *  Jumps.  Three forms, and picking the wrong one fails silently -- an
 *  unconditional jump where a branch belongs simply always takes the arm.
 *
 *      164..167   jump
 *      168..171   pop and jump if true
 *      172..175   pop and jump if false
 *
 *  The distance is unknown when the jump is emitted, so a placeholder goes
 *  down and is patched once the target is known.
 */
#define JUMP_ALWAYS     164
#define JUMP_IF_TRUE    168
#define JUMP_IF_FALSE   172

static unsigned
emit_jump_placeholder(st_compiler *c, uint8_t opcode)
{
    unsigned    at_byte = c->out->length;

    emit(c, opcode);
    emit(c, 0);
    return at_byte;
}

static void
patch_jump(st_compiler *c, unsigned at_byte)
{
    int32_t     distance;
    uint8_t     base;

    if (c->failed)
        return;
    /*
     *  A jump now lands where the code currently ends, so the byte before
     *  that end is no longer the last thing emitted in any sense that
     *  matters: it sits between a jump and its target.
     *
     *  discard_statement_value deletes a trailing "push nil" that an inlined
     *  loop pushed and nobody wanted, on the reasoning that the only jump
     *  reaching it is the loop's own exit, which lands on whatever follows
     *  either way.  That reasoning holds only until some OTHER jump is
     *  patched to just past it.  It happens whenever a loop is the last
     *  statement of an arm of an inlined ifTrue:ifFalse:, because the jump
     *  over the second arm is patched to exactly that point: deleting the
     *  nil afterwards left that jump pointing one byte past the end of the
     *  method, and execution ran off into the source-pointer trailer.
     *
     *  Number>>to:by:do: is written that way, so "5 to: 1 by: -1 do: [...]"
     *  read three bytes of a source position as a push and a send, and
     *  reported that nil did not understand a selector that was not a
     *  Symbol.  Anything reaching reverseDo: went the same way.
     */
    c->loop_nil_end = NO_LOOP_NIL;
    c->store_end    = NO_STORE;
    distance = (int32_t) c->out->length - (int32_t) (at_byte + 2);
    base     = (uint8_t) (c->out->bytecodes[at_byte] & 0xFC);

    if (base == JUMP_ALWAYS) {
        if (distance < -1024 || distance > 1023) {
            fail(c, "jump out of range");
            return;
        }
        c->out->bytecodes[at_byte] =
            (uint8_t) (JUMP_ALWAYS + (distance >> 8));
        c->out->bytecodes[at_byte + 1] = (uint8_t) (distance & 255);
        return;
    }
    /*  A conditional jump only ever goes forward here.  */
    if (distance < 0 || distance > 1023) {
        fail(c, "conditional jump out of range");
        return;
    }
    c->out->bytecodes[at_byte]     = (uint8_t) (base + (distance >> 8));
    c->out->bytecodes[at_byte + 1] = (uint8_t) (distance & 255);
}

/*
 *  A backward jump, for loops.  The distance is negative and known.
 *
 *  The unconditional jump encodes its offset as (opcode - 164) * 256 plus
 *  the following byte, so the high part is a SIGNED three-bit quantity and
 *  must not be masked -- masking turns -1 into 7, which is opcode 171, a
 *  pop-and-jump-on-true.  A loop compiled that way falls straight out and
 *  the body never runs.
 */
static void
emit_jump_back_to(st_compiler *c, unsigned target)
{
    int32_t     distance = (int32_t) target - (int32_t) (c->out->length + 2);
    int32_t     high     = distance >> 8;

    if (high < -4 || high > 3) {
        fail(c, "loop is too long to jump back over");
        return;
    }
    emit(c, (uint8_t) (JUMP_ALWAYS + high));
    emit(c, (uint8_t) (distance & 255));
}

/*  ----------  Variable resolution  ----------  */

typedef enum {
    VAR_NONE, VAR_TEMPORARY, VAR_INSTANCE, VAR_GLOBAL,
    VAR_SELF, VAR_SUPER, VAR_THIS_CONTEXT,
    VAR_NIL, VAR_TRUE, VAR_FALSE,
    /*
     *  A temporary held in a vector rather than a frame slot, because some
     *  inner block shares it.  `index` is the slot within the vector and
     *  `vector` is the frame slot holding the vector.  Closure dialect only.
     */
    VAR_REMOTE
} var_kind;

typedef struct {
    var_kind    kind;
    unsigned    index;
    unsigned    vector;
    st_oop      association;
} var_ref;

/*  ----------  Scope analysis  ----------  */

/*  Is `inner` `outer`, or nested inside it?  */
static int
scope_within(const st_compiler *c, unsigned inner, unsigned outer)
{
    for (;;) {
        if (inner == outer)
            return 1;
        if (inner == 0)
            return 0;
        inner = c->scopes[inner].parent;
    }
}

/*
 *  The innermost declaration of `name` visible from the current scope, or
 *  -1.  Backwards, so an inner declaration shadows an outer one of the same
 *  name -- which is the rule the flat Blue Book frame also follows, for the
 *  same reason.
 */
static long
find_decl(const st_compiler *c, const char *name)
{
    unsigned    i;

    /*
     *  From decl_visible, not decl_count.
     *
     *  The two passes have to agree on WHICH declaration a name means, and
     *  without this they do not.  An inlined block's temporaries live in
     *  the enclosing frame -- there is no other frame for them to live in
     *  -- so two sibling inlined blocks each declaring "t" put two
     *  declarations named "t" in one scope.  Searching the whole array
     *  backwards, pass zero (where only the first exists yet) finds the
     *  first and pass one finds the second.  Everything downstream is then
     *  computed about one declaration and emitted about the other: if a
     *  real closure inside the first block captures t, pass zero makes the
     *  FIRST t remote and pass one emits a plain frame access to the
     *  second.  That is a wrong answer with nothing to see.
     *
     *  decl_visible advances on every declaration in both passes and is
     *  saved and restored around an inlined block, so both passes see the
     *  same names in the same order at the same points.
     */
    for (i = c->decl_visible; i-- > 0; ) {
        if (!c->decls[i].hidden
         && strcmp(c->decls[i].name, name) == 0
         && scope_within(c, c->current_scope, c->decls[i].scope))
            return (long) i;
    }
    return -1;
}

/*
 *  Declare a name in the current scope.
 *
 *  Called in BOTH passes.  Pass zero builds the array; pass one only walks
 *  the cursor along it, in the same order, so that a name resolves to the
 *  same declaration in both.
 */
static void
declare(st_compiler *c, const char *name, int is_argument, unsigned group)
{
    var_decl   *d;

    if (c->pass != 0) {
        /*
         *  Back in scope, if an abandoned attempt walked past the close of
         *  its inlined block and hid it: a rewind only ever goes back to a
         *  point before the declaration, and the parse comes forward over
         *  it again here (Bugs10 COMP-7).  Pass zero's memset below does
         *  the same.
         */
        if (c->decl_seen < c->decl_count)
            c->decls[c->decl_seen++].hidden = 0;
        c->decl_visible = c->decl_seen;
        return;
    }
    if (c->decl_count >= MAX_DECLS) {
        fail(c, "too many names in one method");
        return;
    }
    if (!name_fits(c, name))
        return;
    d = &c->decls[c->decl_count++];
    memset(d, 0, sizeof *d);
    snprintf(d->name, sizeof d->name, "%s", name);
    d->scope       = c->current_scope;
    d->group       = group;
    d->is_argument = is_argument;
    if (is_argument)
        ++c->scopes[c->current_scope].argc;
    c->decl_seen    = c->decl_count;
    c->decl_visible = c->decl_count;
}

/*
 *  Record that `scope` needs decl `decl`, which is declared further out.
 *
 *  Every scope between the two needs it as well: a block can only copy from
 *  the frame it is being created in, so an item has to be handed down one
 *  level at a time.  This is the propagation that makes the analysis a tree
 *  walk rather than a lookup.
 */
static void
record_need(st_compiler *c, unsigned scope, unsigned decl)
{
    unsigned    declaring = c->decls[decl].scope;
    unsigned    s;

    for (s = scope; s != declaring && s != 0; s = c->scopes[s].parent) {
        unsigned    i;
        int         already = 0;

        for (i = 0; i < c->need_count; ++i) {
            if (c->needs[i].scope == s && c->needs[i].decl == decl) {
                already = 1;
                break;
            }
        }
        if (already)
            continue;
        if (c->need_count >= MAX_NEEDS) {
            fail(c, "too many captured names in one method");
            return;
        }
        c->needs[c->need_count].scope = s;
        c->needs[c->need_count].decl  = decl;
        ++c->need_count;
    }
}

/*  Note a use of decl `d` from the current scope.  */
static void
note_use(st_compiler *c, long d, int assigning)
{
    var_decl   *decl;

    if (d < 0)
        return;
    decl = &c->decls[d];
    if (assigning)
        decl->assigned = 1;
    if (decl->scope != c->current_scope) {
        decl->captured = 1;
        record_need(c, c->current_scope, (unsigned) d);
    }
}

/*  The vector holding scope `s`'s remote names of `group`, or -1.  */
static long
find_vector(const st_compiler *c, unsigned s, unsigned group)
{
    unsigned    v;

    for (v = 0; v < c->vector_count; ++v) {
        if (c->vectors[v].scope == s && c->vectors[v].group == group)
            return (long) v;
    }
    return -1;
}

/*
 *  Between the passes: decide what is remote and lay every frame out.
 *
 *  A name is remote when an inner scope shares it AND something assigns it.
 *  Captured-but-never-assigned is copied by value, which is the common case
 *  -- a block reading an enclosing temporary costs one slot and no
 *  indirection.
 */
static void
plan_frames(st_compiler *c)
{
    unsigned    i;
    unsigned    s;
    unsigned    v;

    for (i = 0; i < c->decl_count; ++i)
        c->decls[i].remote = c->decls[i].captured && c->decls[i].assigned;

    /*
     *  The vectors, one per (scope, group) that has a remote name, and
     *  each remote name's slot within its vector, in declaration order.
     */
    c->vector_count = 0;
    for (i = 0; i < c->decl_count; ++i) {
        long    found;

        if (!c->decls[i].remote)
            continue;
        found = find_vector(c, c->decls[i].scope, c->decls[i].group);
        if (found < 0) {
            found = (long) c->vector_count++;
            c->vectors[found].scope = c->decls[i].scope;
            c->vectors[found].group = c->decls[i].group;
            c->vectors[found].size  = 0;
            c->vectors[found].slot  = 0;
        }
        c->decls[i].vector = (unsigned) found;
        c->decls[i].slot   = c->vectors[found].size++;
    }
    /*
     *  A vector is made by bytecode 138, whose operand keeps its top bit
     *  for "take the elements off the stack" and seven bits for the size.
     *  A vector of 128 would have been emitted as that flag plus a size of
     *  0 and popped nothing into nothing.  MAX_DECLS is 192, so it is
     *  reachable.  Bugs3 B22's family.
     */
    for (v = 0; v < c->vector_count; ++v) {
        if (c->vectors[v].size > MAX_VECTOR_SIZE) {
            fail(c, "%u names are shared with blocks and assigned in one "
                    "scope; the bytecode set holds %u in a vector",
                 c->vectors[v].size, (unsigned) MAX_VECTOR_SIZE);
            return;
        }
    }

    for (s = 0; s < c->scope_count; ++s) {
        scope_info *scope = &c->scopes[s];
        unsigned    next;

        scope->copied_count   = 0;
        scope->inline_vectors = 0;
        scope->locals         = 0;

        /*  Arguments first, in declaration order, as an activation fills them. */
        next = 0;
        for (i = 0; i < c->decl_count; ++i) {
            if (c->decls[i].scope == s && c->decls[i].is_argument
             && !c->decls[i].remote)
                c->decls[i].slot = next;
            if (c->decls[i].scope == s && c->decls[i].is_argument)
                ++next;
        }
        /*
         *  A remote argument still ARRIVES in a frame slot -- the activation
         *  puts it there -- and the prologue moves it into the vector.  So
         *  the slot is reserved either way, and remembered separately.
         */
        next = scope->argc;

        /*  Then the copied values, one slot each.  */
        for (i = 0; i < c->need_count; ++i) {
            unsigned    decl;
            int         is_vector;
            unsigned    which;
            unsigned    k;
            int         already = 0;

            if (c->needs[i].scope != s)
                continue;
            decl      = c->needs[i].decl;
            is_vector = c->decls[decl].remote;
            which     = is_vector ? c->decls[decl].vector : decl;

            for (k = 0; k < scope->copied_count; ++k) {
                if (scope->copied[k].is_vector == is_vector
                 && scope->copied[k].which == which) {
                    already = 1;
                    break;
                }
            }
            if (already)
                continue;
            if (scope->copied_count >= MAX_COPIED) {
                fail(c, "a block captures more than %d names", MAX_COPIED);
                return;
            }
            scope->copied[scope->copied_count].is_vector = is_vector;
            scope->copied[scope->copied_count].which     = which;
            scope->copied[scope->copied_count].slot      = next++;
            ++scope->copied_count;
        }

        /*
         *  Then this scope's own vector, if it has one, and after it the
         *  vectors of the inlined blocks in this scope.  A block's prologue
         *  pushes the first in place and a nil for each of the others, which
         *  are made when their blocks are entered.
         */
        for (v = 0; v < c->vector_count; ++v) {
            if (c->vectors[v].scope == s && c->vectors[v].group == 0)
                c->vectors[v].slot = next++;
        }
        for (v = 0; v < c->vector_count; ++v) {
            if (c->vectors[v].scope == s && c->vectors[v].group != 0) {
                c->vectors[v].slot = next++;
                ++scope->inline_vectors;
            }
        }

        /*  Then the local temporaries that stayed in the frame.  */
        for (i = 0; i < c->decl_count; ++i) {
            if (c->decls[i].scope == s && !c->decls[i].is_argument
             && !c->decls[i].remote) {
                c->decls[i].slot = next++;
                ++scope->locals;
            }
        }
        scope->frame_size = next;
    }
}

/*
 *  ----------  What the frames hold, for a debugger  ----------
 *
 *  The layout above is this compiler's alone: nothing in a CompiledMethod
 *  records which slot of which frame holds which name, and the image's
 *  own Encoder, which 1983's Debugger asks, lays every block's names into
 *  the home method's frame, the Blue Book way.  So a debugger shown a
 *  closure's frame named its slots with the home method's temporaries --
 *  the block's argument under the method's first temporary's name -- and
 *  a method frame holding a vector showed the vector under the name of
 *  the first variable declared (Bugs07 X-27).  The compiler that laid the
 *  frames out says what is in them instead.
 *
 *  One line per scope, the method's first and then each block's in the
 *  order the blocks were met -- which is the order their closures are made
 *  in the bytecode, so a frame's line is found by counting closures.  One
 *  word per frame slot, in slot order: the name an argument, a copied
 *  value or a local has, or `[a,b]' for a slot holding a vector, naming
 *  what the vector holds in its order.  A slot nothing claims is `?'.  An
 *  empty answer means no description (the Blue Book dialect, or one that
 *  does not fit), and a debugger falls back on what it did before.
 */
static int
describe_append(char *out, size_t *used, const char *text)
{
    size_t  n = strlen(text);

    if (*used + n + 1 > ST_FRAME_NAMES_MAX)
        return 0;
    memcpy(out + *used, text, n + 1);
    *used += n;
    return 1;
}

static int
describe_vector(const st_compiler *c, unsigned v, char *out, size_t *used)
{
    unsigned    k;
    unsigned    i;

    if (!describe_append(out, used, "["))
        return 0;
    for (k = 0; k < c->vectors[v].size; ++k) {
        for (i = 0; i < c->decl_count; ++i) {
            if (c->decls[i].remote && c->decls[i].vector == v
             && c->decls[i].slot == k) {
                if ((k > 0 && !describe_append(out, used, ","))
                 || !describe_append(out, used, c->decls[i].name))
                    return 0;
                break;
            }
        }
    }
    return describe_append(out, used, "]");
}

static void
describe_frames(const st_compiler *c, char *out)
{
    size_t      used = 0;
    unsigned    s;

    out[0] = '\0';
    for (s = 0; s < c->scope_count; ++s) {
        const scope_info   *scope = &c->scopes[s];
        unsigned            slot;

        if (s > 0 && !describe_append(out, &used, "\n"))
            goto too_long;
        for (slot = 0; slot < scope->frame_size; ++slot) {
            unsigned    i;
            unsigned    k;
            unsigned    argument = 0;
            int         said = 0;

            if (slot > 0 && !describe_append(out, &used, " "))
                goto too_long;
            /*
             *  An argument's slot is its place among the scope's arguments,
             *  remote or not: a remote one still arrives there.
             */
            for (i = 0; i < c->decl_count && !said; ++i) {
                if (c->decls[i].scope != s || !c->decls[i].is_argument)
                    continue;
                if (argument++ == slot) {
                    if (!describe_append(out, &used, c->decls[i].name))
                        goto too_long;
                    said = 1;
                }
            }
            for (k = 0; k < scope->copied_count && !said; ++k) {
                if (scope->copied[k].slot != slot)
                    continue;
                if (scope->copied[k].is_vector
                        ? !describe_vector(c, scope->copied[k].which,
                                           out, &used)
                        : !describe_append(out, &used,
                                c->decls[scope->copied[k].which].name))
                    goto too_long;
                said = 1;
            }
            for (k = 0; k < c->vector_count && !said; ++k) {
                if (c->vectors[k].scope != s || c->vectors[k].slot != slot)
                    continue;
                if (!describe_vector(c, k, out, &used))
                    goto too_long;
                said = 1;
            }
            for (i = 0; i < c->decl_count && !said; ++i) {
                if (c->decls[i].scope != s || c->decls[i].is_argument
                 || c->decls[i].remote || c->decls[i].slot != slot)
                    continue;
                if (!describe_append(out, &used, c->decls[i].name))
                    goto too_long;
                said = 1;
            }
            if (!said && !describe_append(out, &used, "?"))
                goto too_long;
        }
    }
    return;

too_long:
    out[0] = '\0';
}

/*  Where scope `s` keeps vector `v`, as a frame slot of s.  */
static int
copied_vector_slot(const st_compiler *c, unsigned s, unsigned v,
                   unsigned *slot)
{
    unsigned    k;

    if (c->vectors[v].scope == s) {
        *slot = c->vectors[v].slot;
        return 1;
    }
    for (k = 0; k < c->scopes[s].copied_count; ++k) {
        if (c->scopes[s].copied[k].is_vector
         && c->scopes[s].copied[k].which == v) {
            *slot = c->scopes[s].copied[k].slot;
            return 1;
        }
    }
    return 0;
}

/*  Where scope `s` keeps decl `decl`'s copied value, as a frame slot of s. */
static int
copied_value_slot(const st_compiler *c, unsigned s, unsigned decl,
                  unsigned *slot)
{
    unsigned    k;

    for (k = 0; k < c->scopes[s].copied_count; ++k) {
        if (!c->scopes[s].copied[k].is_vector
         && c->scopes[s].copied[k].which == decl) {
            *slot = c->scopes[s].copied[k].slot;
            return 1;
        }
    }
    return 0;
}

/*
 *  Resolve a name in the closure dialect.  Answers 0 if it is not a
 *  temporary at all, and the caller falls through to instance variables and
 *  globals exactly as before.
 */
static int
resolve_scoped(st_compiler *c, const char *name, int assigning, var_ref *out)
{
    long        d = find_decl(c, name);
    var_decl   *decl;
    unsigned    slot;

    if (d < 0)
        return 0;
    note_use(c, d, assigning);
    decl = &c->decls[d];

    /*
     *  A METHOD argument is not assignable: 1983's Parser says "Cannot
     *  store into argument", and this compiler stored into it.  A block
     *  argument stays assignable, as it is in 1983 -- Encoder>>autoBind:
     *  makes it an ordinary temporary -- and the library uses that:
     *  ChangeList>>list writes `fieldList do: [:f | f _ c perform: f ...]'.
     *  Pharo refuses the block case too, but every 1983 method is
     *  recompiled through this dialect the moment somebody accepts it in
     *  a Browser, so the 1983 rule is the one this compiler can afford.
     *  The method's arguments are the ones declared in scope zero.
     *  Bugs3 B31.
     */
    if (assigning && decl->is_argument && decl->scope == 0) {
        fail(c, "cannot assign to argument '%s'", name);
        out->kind  = VAR_TEMPORARY;
        out->index = 0;
        return 1;
    }

    if (c->pass == 0) {
        /*
         *  Nothing is laid out yet, so answer something structurally right
         *  and numerically meaningless.  The bytes of this pass are thrown
         *  away; only the names it records are kept.
         */
        out->kind  = VAR_TEMPORARY;
        out->index = 0;
        return 1;
    }
    if (decl->remote) {
        if (!copied_vector_slot(c, c->current_scope, decl->vector, &slot)) {
            fail(c, "'%s' is shared but its vector is not in scope", name);
            return 1;
        }
        out->kind   = VAR_REMOTE;
        out->index  = decl->slot;
        out->vector = slot;
        return 1;
    }
    if (decl->scope == c->current_scope) {
        out->kind  = VAR_TEMPORARY;
        out->index = decl->slot;
        return 1;
    }
    if (!copied_value_slot(c, c->current_scope, (unsigned) d, &slot)) {
        fail(c, "'%s' is used in a block that did not capture it", name);
        return 1;
    }
    out->kind  = VAR_TEMPORARY;
    out->index = slot;
    return 1;
}

static var_ref
resolve_for(st_compiler *c, const char *name, int assigning)
{
    var_ref     v;
    unsigned    i;

    memset(&v, 0, sizeof v);
    if (strcmp(name, "self") == 0)        { v.kind = VAR_SELF;         return v; }
    if (strcmp(name, "super") == 0)       { v.kind = VAR_SUPER;        return v; }
    if (strcmp(name, "thisContext") == 0) { v.kind = VAR_THIS_CONTEXT; return v; }
    if (strcmp(name, "nil") == 0)         { v.kind = VAR_NIL;          return v; }
    if (strcmp(name, "true") == 0)        { v.kind = VAR_TRUE;         return v; }
    if (strcmp(name, "false") == 0)       { v.kind = VAR_FALSE;        return v; }

    if (c->dialect == ST_DIALECT_CLOSURES) {
        if (resolve_scoped(c, name, assigning, &v))
            return v;
        /*  Fall through to instance variables and globals, as below.  */
        for (i = 0; i < c->ctx->instance_variable_count; ++i) {
            if (strcmp(c->ctx->instance_variables[i], name) == 0) {
                /*
                 *  Named here, where the name is known, as well as in the
                 *  emitter: "instance variable 65" is the same fact as
                 *  "'v65' is beyond the 64th", and the second is what a
                 *  person can act on.  Bugs3 B23.
                 */
                if (i > MAX_IVAR_INDEX)
                    fail(c, "'%s' is instance variable %u of this class, "
                            "and the bytecode set addresses only the "
                            "first %u", name, i + 1,
                         (unsigned) MAX_IVAR_INDEX + 1);
                v.kind  = VAR_INSTANCE;
                v.index = i;
                return v;
            }
        }
        if (c->ctx->lookup_global) {
            st_oop  association = c->ctx->lookup_global(name, c->ctx->user);

            if (association != ST_NIL && association != ST_OOP_INVALID) {
                v.kind        = VAR_GLOBAL;
                v.association = association;
                return v;
            }
        }
        v.kind = VAR_NONE;
        return v;
    }

    /*
     *  Arguments and temporaries shadow instance variables, which shadow
     *  globals -- innermost scope first.
     *
     *  Innermost means LAST here.  Names are appended to one frame as their
     *  scopes open: the method's arguments, then its temporaries, then a
     *  block's arguments, then a nested block's.  So the newest declaration
     *  of a name is the innermost one, and the search has to run backwards.
     *
     *  Running it forwards is wrong in a way that stays hidden until a block
     *  argument happens to share a name with a method temporary.  Then the
     *  block's uses of the name read the METHOD's slot, which nothing ever
     *  writes, while the loop faithfully stores each value into the block's.
     *  Symbol class>>hasInterned:ifTrue: is exactly that shape --
     *
     *      | v i ascii |
     *      ...
     *      1 to: v size do: [:i | ... (v at: i) ... ]
     *
     *  -- so every element access became "v at: nil", and interning any
     *  symbol whose bucket was not empty walked into the error path instead
     *  of answering.
     */
    for (i = c->name_count; i-- > 0; ) {
        if (!c->name_hidden[i] && strcmp(c->names[i], name) == 0) {
            /*
             *  1983's rule exactly: a METHOD argument cannot be stored
             *  into.  A block argument here is a temporary of the home
             *  frame -- Encoder>>autoBind: makes it one -- and 1983 let a
             *  block store into its own argument, so this dialect does
             *  too; only the closure dialect refuses both.  Bugs3 B31.
             */
            if (assigning && c->name_is_argument[i])
                fail(c, "cannot assign to argument '%s'", name);
            v.kind  = VAR_TEMPORARY;
            v.index = i;
            return v;
        }
    }
    for (i = 0; i < c->ctx->instance_variable_count; ++i) {
        if (strcmp(c->ctx->instance_variables[i], name) == 0) {
            if (i > MAX_IVAR_INDEX)
                fail(c, "'%s' is instance variable %u of this class, and "
                        "the bytecode set addresses only the first %u",
                     name, i + 1, (unsigned) MAX_IVAR_INDEX + 1);
            v.kind  = VAR_INSTANCE;
            v.index = i;
            return v;
        }
    }
    if (c->ctx->lookup_global) {
        st_oop  association = c->ctx->lookup_global(name, c->ctx->user);

        if (association != ST_NIL && association != ST_OOP_INVALID) {
            v.kind        = VAR_GLOBAL;
            v.association = association;
            return v;
        }
    }
    v.kind = VAR_NONE;
    return v;
}

static var_ref
resolve(st_compiler *c, const char *name)
{
    return resolve_for(c, name, 0);
}

/*
 *  Add a name to names[], the flat table both dialects keep of a method's
 *  arguments and temporaries (and, in the Blue Book dialect, of every
 *  block's as well, since a Blue Book block lives in its home frame).
 *
 *  Two refusals live here rather than at the six places that used to
 *  write the table.  A name already in the table from `from' on is a
 *  DUPLICATE -- `| a a |', or `foo: a | a |', or `[:a :a | ]' -- which
 *  1983's Encoder refuses as "Name is already defined" and this compiler
 *  accepted, giving the second declaration a slot of its own that the
 *  first name's uses never saw.  And a table with no room used to skip
 *  the name in silence, so the 65th temporary was simply undeclared at
 *  its first use, a message about the wrong thing.  Bugs3 B31, B22.
 *
 *  `from' is where the caller's own declaration list begins: a block or
 *  an inlined block checks against its own arguments and temporaries,
 *  not against the enclosing method's, because shadowing an outer name
 *  is legal and 1983's block arguments do it on purpose.
 */
/*
 *  The six names the language itself defines, which no declaration may
 *  take (Bugs08 COMP-14).  resolve_for answers them before it looks at a
 *  declared name, so `foo: self ^self' compiled and answered the receiver,
 *  and `| true | true := 5. ^true' answered true: the declared variable
 *  could never be reached.  The same names as INSTANCE variables are
 *  refused, and 1983's Encoder and Pharo refuse them here too.
 */
static int
is_reserved_name(const char *name)
{
    return strcmp(name, "self") == 0 || strcmp(name, "super") == 0
        || strcmp(name, "thisContext") == 0 || strcmp(name, "nil") == 0
        || strcmp(name, "true") == 0 || strcmp(name, "false") == 0;
}

static int
refuse_reserved_name(st_compiler *c, const char *name)
{
    if (!is_reserved_name(name))
        return 0;
    fail(c, "'%s' is reserved and cannot be declared", name);
    return 1;
}

static int
name_declared_since(const st_compiler *c, const char *name, unsigned from)
{
    unsigned    i;

    for (i = from; i < c->name_count; ++i) {
        if (!c->name_hidden[i] && strcmp(c->names[i], name) == 0)
            return 1;
    }
    return 0;
}

static int
add_name(st_compiler *c, const char *name, unsigned from, int is_argument)
{
    if (refuse_reserved_name(c, name))
        return 0;
    if (name_declared_since(c, name, from)) {
        fail(c, "'%s' is already declared", name);
        return 0;
    }
    if (c->name_count >= MAX_TEMPS) {
        fail(c, "more than %d names in one method", MAX_TEMPS);
        return 0;
    }
    if (!name_fits(c, name))
        return 0;
    snprintf(c->names[c->name_count], MAX_NAME, "%s", name);
    c->name_is_argument[c->name_count] = (unsigned char) (is_argument != 0);
    c->name_hidden[c->name_count] = 0;
    ++c->name_count;
    return 1;
}

static void
emit_push_variable(st_compiler *c, const var_ref *v, const char *name)
{
    switch (v->kind) {
    case VAR_REMOTE:
        emit(c, 140);
        emit(c, (uint8_t) v->index);
        emit(c, (uint8_t) v->vector);
        break;
    case VAR_SELF:
    case VAR_SUPER:      emit(c, 112); break;
    case VAR_TRUE:       emit(c, 113); break;
    case VAR_FALSE:      emit(c, 114); break;
    case VAR_NIL:        emit(c, 115); break;
    case VAR_THIS_CONTEXT: emit(c, 137); break;
    case VAR_TEMPORARY:  emit_push_temporary(c, v->index); break;
    case VAR_INSTANCE:   emit_push_receiver_variable(c, v->index); break;
    case VAR_GLOBAL:     emit_push_literal_variable(c, v->association); break;
    default:
        snprintf(c->out->undeclared, sizeof c->out->undeclared, "%s", name);
        fail(c, "undeclared variable '%s'", name);
        break;
    }
}

/*  ----------  Expressions  ----------  */

static void compile_expression(st_compiler *c);
static int  compile_statements(st_compiler *c, int inside_block);
static void mark(st_compiler *c, compiler_mark *m);
static void rewind_to(st_compiler *c, const compiler_mark *m);
static void compile_closure(st_compiler *c);
static void emit_push_temporary(st_compiler *c, unsigned index);

/*  Push a small integer using the shortest form available.  */
static void
emit_push_integer(st_compiler *c, int64_t value)
{
    if (value >= -1 && value <= 2) {
        emit(c, (uint8_t) (116 + (value + 1)));
        return;
    }
    if (!OM_int_fits((st_int) value)) {
        emit_push_literal_constant(c,
            c->ctx->make_large_integer((int64_t) value, c->ctx->user));
        return;
    }
    emit_push_literal_constant(c, OM_int_oop((st_int) value));
}

static st_oop parse_byte_array(st_compiler *c);

/*
 *  A literal array.  Bare words inside are symbols rather than variables,
 *  and nested parentheses are nested arrays.
 */
/*
 *  One integer literal.
 *
 *  Three cases and they are not interchangeable: it fits a SmallInteger; it
 *  fits int64_t and becomes a LargeInteger from that; or it fits neither and
 *  only its digits will do.  The third used to be the second with the top
 *  bits thrown away, so `18446744073709551616' answered 0 and
 *  `12345678901234567890' answered its own negation modulo 2^64 -- wrong
 *  answers with nothing to see.
 */
static st_oop
integer_literal(st_compiler *c)
{
    if (c->token.integer_big) {
        if (!c->ctx->make_large_integer_digits) {
            fail(c, "integer literal too large for this compile context");
            return ST_NIL;
        }
        st_oop  big = c->ctx->make_large_integer_digits(
                          LEX_text(&c->token), c->token.integer_radix,
                          c->token.integer < 0, c->ctx->user);

        /*
         *  Nil is the builder saying it could not, never a value: no
         *  integer literal is nil.  It was compiled as the literal all the
         *  same, so a literal of 1,234 digits or more -- past the fixed
         *  buffer the builder had then -- evaluated to nil with no error
         *  (found alongside Bugs5 KERN-6).  The buffer is gone, and what
         *  can still fail (memory) fails the compile here, by name.
         */
        if (big == ST_NIL)
            fail(c, "integer literal of %u digits could not be built",
                 (unsigned) strlen(LEX_text(&c->token)));
        return big;
    }
    if (OM_int_fits((st_int) c->token.integer))
        return OM_int_oop((st_int) c->token.integer);
    return c->ctx->make_large_integer(c->token.integer, c->ctx->user);
}

/*
 *  One string literal, the whole of it.
 *
 *  A String may hold a NUL and a string literal may spell one -- that is
 *  what `(String with: (Character value: 0) with: $a) storeString' writes
 *  -- and make_string takes a C string, which ends at the first NUL.  So
 *  the literal's byte count goes with its bytes, through make_string_n,
 *  when the context offers it; a context that offers only make_string
 *  (the bootstrap, whose source comes from files as C strings anyway)
 *  gets what it always got.  Bugs3 B28.
 */
static st_oop
string_literal(st_compiler *c)
{
    if (c->ctx->make_string_n)
        return c->ctx->make_string_n(LEX_text(&c->token),
                                     c->token.text_length, c->ctx->user);
    return c->ctx->make_string(LEX_text(&c->token), c->ctx->user);
}

/*
 *  The elements of one literal array, however many there are.
 *
 *  This used to be `st_oop elements[256]' with the store past the end
 *  simply skipped while the parser read on to the closing paren, so
 *  `#(1 2 ... 300)' compiled to an Array of 256 with nothing said.  The
 *  visible half of that was storeString: Array>>storeOn: writes the literal
 *  form when every element is a literal, so any Array of more than 256
 *  numbers or strings stored itself into something that read back 74%
 *  shorter -- printString and storeString being readable back is the
 *  contract, and it was silently not being kept.
 */
typedef struct literal_elements {
    st_oop     *elements;
    unsigned    count;
    unsigned    capacity;
    /*
     *  The buffer this one is nested in, if any -- `#(1 #(2 3) 4)' has the
     *  inner one open while the outer one still holds 1.  The chain hangs
     *  off the compiler, where the root walk finds it: an element that is
     *  in a buffer and nowhere else would otherwise be freed by the
     *  collection that the NEXT element's allocation runs.  Bugs6 COMP-2.
     */
    struct literal_elements *outer;
    st_oop      first[64];      /*  most literal arrays are small  */
} literal_elements;

/*
 *  Open a buffer and make it a root: it goes on the compiler's chain of
 *  open buffers, which COMPILE_visit_roots walks, and comes off again in
 *  elements_close.  Open and close pair as a stack, because the parse is
 *  recursive and the innermost array is always the one being filled.
 */
static void
elements_open(st_compiler *c, literal_elements *e)
{
    e->elements = e->first;
    e->count    = 0;
    e->capacity = (unsigned) (sizeof e->first / sizeof e->first[0]);
    e->outer    = c->open_elements;
    c->open_elements = e;
}

/*  Answers 0 when there was no memory for it, which the caller reports.  */
static int
elements_add(literal_elements *e, st_oop element)
{
    if (e->count == e->capacity) {
        unsigned    want  = e->capacity * 2;
        st_oop     *grown = (e->elements == e->first)
                                ? (st_oop *) malloc(want * sizeof *grown)
                                : (st_oop *) realloc(e->elements,
                                                     want * sizeof *grown);

        if (!grown)
            return 0;
        if (e->elements == e->first)
            memcpy(grown, e->first, e->count * sizeof *grown);
        e->elements = grown;
        e->capacity = want;
    }
    e->elements[e->count++] = element;
    return 1;
}

static void
elements_close(st_compiler *c, literal_elements *e)
{
    c->open_elements = e->outer;
    if (e->elements != e->first)
        free(e->elements);
}

static st_oop parse_literal_array_body(st_compiler *c);

/*
 *  The depth guard around the recursion; see MAX_NESTING.  A literal array
 *  nested ten thousand deep used to recurse through here with 64 oops of
 *  automatic storage per level until the stack ran out.  Bugs3 B2.
 */
static st_oop
parse_literal_array(st_compiler *c)
{
    st_oop  result;

    if (c->depth >= MAX_NESTING) {
        fail(c, "expression nested too deeply; more than %d levels",
             MAX_NESTING);
        return ST_NIL;
    }
    ++c->depth;
    result = parse_literal_array_body(c);
    --c->depth;
    return result;
}

static st_oop
parse_literal_array_body(st_compiler *c)
{
    literal_elements    elements;
    st_oop              result;

    elements_open(c, &elements);
    while (!c->failed && !at(c, ST_TOK_RPAREN) && !at(c, ST_TOK_END)) {
        st_oop  element = ST_NIL;

        /*
         *  A minus written against a number is that number's SIGN.
         *
         *  The lexer decides this from what came before, because in code
         *  it is genuinely ambiguous -- "3-4" is a send and "foo: -4" is a
         *  literal.  Inside #( ) it is not ambiguous at all: there are no
         *  sends, so a minus can only be a sign or the symbol #-, and the
         *  space tells them apart.
         *
         *  Without this "#(1 5 10 -4)" was FIVE elements -- 1, 5, 10, the
         *  symbol #-, and 4.  Nothing failed; the array was simply the
         *  wrong array, and "#(1 5 10 -4) min" answered 1.
         */
        if (at(c, ST_TOK_BINARY) && strcmp(c->token.text, "-") == 0) {
            st_token    look;

            LEX_peek(c->lx, &look);
            if ((look.kind == ST_TOK_INTEGER || look.kind == ST_TOK_FLOAT)
             && !look.after_space) {
                advance(c);             /*  past the minus  */
                c->token.integer = -c->token.integer;
                c->token.real    = -c->token.real;
            }
        }

        switch (c->token.kind) {
        case ST_TOK_INTEGER:
            element = integer_literal(c);
            advance(c);
            break;
        case ST_TOK_FLOAT:
            element = c->ctx->make_float(c->token.real, c->ctx->user);
            advance(c);
            break;
        case ST_TOK_STRING:
            element = string_literal(c);
            advance(c);
            break;
        case ST_TOK_CHARACTER:
            /*  Characters live in a table the image owns.  */
            element = c->ctx->make_character
                        ? c->ctx->make_character((unsigned) c->token.integer,
                                                 c->ctx->user)
                        : OM_fetch_pointer((uint32_t) c->token.integer,
                                           ST_CHARACTER_TABLE);
            advance(c);
            break;
        case ST_TOK_KEYWORD: {
            /*
             *  Keyword parts that touch are one selector.
             *
             *  The lexer hands back a token per keyword, because that is
             *  what a message send needs; inside a literal array they have
             *  to be joined again, since "#(ifTrue:ifFalse:)" holds one
             *  symbol and "#(ifTrue: ifFalse:)" holds two, and nothing but
             *  the space between them says which.
             *
             *  Splitting them silently produced Symbols that were spelled
             *  right individually and were not the selectors meant.
             *  MessageNode class>>initialize builds MacroSelectors from a
             *  literal array of exactly this shape, and the compiler inside
             *  the image looks a selector up in it by identity -- so with
             *  the array holding #ifTrue: and #ifFalse: where
             *  #ifTrue:ifFalse: belonged, the lookup answered nothing,
             *  nothing was ever recognised as a macro, and the image
             *  compiled every conditional and every loop as a real message
             *  send with real blocks.
             */
            char        stack[256];
            char       *joined   = stack;
            size_t      capacity = sizeof stack;
            size_t      n        = 0;
            int         ran_out  = 0;
            int         joined_word = 0;
            int         ends_in_colon;

            for (;;) {
                const char *part = LEX_text(&c->token);
                size_t      len  = strlen(part);

                if (n + len + 1 > capacity) {
                    size_t  want = capacity;
                    char   *grown;

                    while (n + len + 1 > want)
                        want *= 2;
                    grown = joined == stack ? (char *) malloc(want)
                                            : (char *) realloc(joined, want);
                    if (!grown) {
                        ran_out = 1;
                        break;
                    }
                    if (joined == stack)
                        memcpy(grown, stack, n);
                    joined   = grown;
                    capacity = want;
                }
                memcpy(joined + n, part, len);
                n += len;
                /*  part is the token's own text, which advance replaces.  */
                ends_in_colon = len > 0 && part[len - 1] == ':';
                advance(c);
                /*
                 *  And a word glued to the last keyword ends the Symbol,
                 *  as it does after a #: `#(e:f)' holds #e:f, as the 1983
                 *  Scanner and Pharo read it and as `#e:f' is here.  It
                 *  held #e: and #f, two elements where one was written
                 *  (Bugs08 COMP-14).
                 */
                if (ends_in_colon && at(c, ST_TOK_IDENTIFIER)
                 && !c->token.after_space) {
                    joined_word = 1;
                    continue;
                }
                if (joined_word || !at(c, ST_TOK_KEYWORD)
                 || c->token.after_space)
                    break;
            }
            if (ran_out) {
                if (joined != stack)
                    free(joined);
                fail(c, "out of memory building a literal array");
                elements_close(c, &elements);
                return ST_NIL;
            }
            joined[n] = '\0';
            element = c->ctx->intern_symbol(joined, c->ctx->user);
            if (joined != stack)
                free(joined);
            break;
        }
        case ST_TOK_IDENTIFIER:
            /*
             *  nil, true and false inside #( ) are the OBJECTS, not three
             *  symbols that print like them.
             *
             *  1983 interned every bare word in a literal array, this one
             *  included, and the failure is invisible: #nil printString is
             *  'nil', so printing the array cannot tell you what it holds.
             *  `#(1 nil 2) copyWithout: nil' removed nothing, `indexOf: nil'
             *  answered 0, and `#(nil) = (Array with: nil)' was false --
             *  an array written to hold a hole held a symbol instead.
             *
             *  ANSI specifies the objects and Squeak, Pharo and VisualWorks
             *  all answer them, and the compiler was already inconsistent
             *  with itself about it: pragma_literal below special-cases the
             *  same three words, so <foo: nil> got nil while #(nil) got
             *  #nil.  { } -- the brace form -- got them right too.
             *
             *  It is taken in the closure dialect only.  Under the Blue
             *  Book this is 1983's own compiler compiling 1983's own
             *  library, where ClassDescription>>subclassOf:... builds
             *  `#(self super thisContext true false nil) asSet' and MEANS
             *  the six names; and the trace oracle checks this compiler's
             *  literal frames against the ones Xerox shipped.  See
             *  doc/LanguageExtensions.md.
             */
            if (c->dialect == ST_DIALECT_CLOSURES) {
                const char *word = LEX_text(&c->token);

                if (strcmp(word, "nil") == 0) {
                    element = ST_NIL;
                    advance(c);
                    break;
                }
                if (strcmp(word, "true") == 0) {
                    element = ST_TRUE;
                    advance(c);
                    break;
                }
                if (strcmp(word, "false") == 0) {
                    element = ST_FALSE;
                    advance(c);
                    break;
                }
            }
            element = c->ctx->intern_symbol(LEX_text(&c->token), c->ctx->user);
            advance(c);
            break;
        case ST_TOK_SYMBOL:
        case ST_TOK_BINARY:
            element = c->ctx->intern_symbol(LEX_text(&c->token), c->ctx->user);
            advance(c);
            break;
        /*
         *  Inside #( ) everything that is not a literal is a SYMBOL, and
         *  that includes the punctuation the grammar uses elsewhere.
         *
         *  Pharo writes #( double sx; double shx; ) as a field descriptor
         *  and means six symbols, two of which are #; -- seventy-nine
         *  methods of its graphics code do.  Brackets get in by accident
         *  rather than design, from source that meant to close the array
         *  earlier, and Pharo reads them as symbols too rather than
         *  refusing the file.
         *
         *  ( and ) keep their meanings: a nested array, and the end.
         */
        case ST_TOK_SEMICOLON:
        case ST_TOK_BAR:
        case ST_TOK_LBRACKET:
        case ST_TOK_RBRACKET:
        case ST_TOK_LBRACE:
        case ST_TOK_RBRACE:
        case ST_TOK_COLON:
        case ST_TOK_PERIOD:
        case ST_TOK_RETURN: {
            static const char *const punctuation[] = {
                NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                NULL, NULL, NULL, ";", ".", "|", ":", NULL, NULL, "[", "]",
                "{", "}", NULL
            };
            const char *text = c->token.kind == ST_TOK_RETURN
                                ? "^" : punctuation[c->token.kind];

            element = c->ctx->intern_symbol(text ? text : "?", c->ctx->user);
            advance(c);
            break;
        }
        case ST_TOK_LPAREN:
        case ST_TOK_ARRAY_OPEN:
            advance(c);
            element = parse_literal_array(c);
            break;
        case ST_TOK_BYTE_ARRAY_OPEN:
            /*  #(#[1 2] #[3 4]) -- a byte array nests like any literal.  */
            element = parse_byte_array(c);
            break;
        default:
            fail(c, "unexpected token in a literal array");
            elements_close(c, &elements);
            return ST_NIL;
        }
        if (!elements_add(&elements, element)) {
            fail(c, "out of memory building a literal array");
            elements_close(c, &elements);
            return ST_NIL;
        }
    }
    /*
     *  Expected, not accepted.  The loop above stops at a right
     *  parenthesis or at the end of the text, and at the end of the text
     *  an `accept' simply answered no: `zzUnterm3 ^ #(1 2' compiled, with
     *  everything to the end of the method read as symbols into the
     *  array.  1983 says "right parenthesis expected".  Bugs3 B31.
     */
    if (!accept(c, ST_TOK_RPAREN))
        fail(c, "expected ) closing a literal array");
    result = c->ctx->make_array(elements.elements, elements.count,
                                c->ctx->user);
    elements_close(c, &elements);
    return result;
}

/*
 *  A literal ByteArray, #[1 2 3].  The current token is the opening #[.
 *
 *  Every element must be an integer that fits in a byte.  Anything else is
 *  reported rather than coerced or skipped: a byte array whose elements were
 *  quietly dropped would be the wrong length, and length is the only thing
 *  the reader of a byte array has to go on.
 */
static st_oop
parse_byte_array(st_compiler *c)
{
    uint8_t    *bytes = (uint8_t *) malloc(MAX_BYTE_ARRAY);
    unsigned    count = 0;
    st_oop      result;

    if (!bytes) {
        fail(c, "out of memory for a byte array literal");
        return ST_NIL;
    }
    advance(c);
    result = ST_NIL;
    while (!c->failed && !at(c, ST_TOK_RBRACKET) && !at(c, ST_TOK_END)) {
        if (!at(c, ST_TOK_INTEGER)) {
            fail(c, "a byte array holds whole numbers 0 to 255");
            goto done;
        }
        if (c->token.integer < 0 || c->token.integer > 255) {
            fail(c, "%lld does not fit in a byte",
                 (long long) c->token.integer);
            goto done;
        }
        if (count >= MAX_BYTE_ARRAY) {
            fail(c, "a byte array literal holds at most %u bytes",
                 (unsigned) MAX_BYTE_ARRAY);
            goto done;
        }
        bytes[count++] = (uint8_t) c->token.integer;
        advance(c);
    }
    if (!accept(c, ST_TOK_RBRACKET)) {
        fail(c, "a byte array must end with ]");
        goto done;
    }
    if (c->ctx->make_byte_array)
        result = c->ctx->make_byte_array(bytes, count, c->ctx->user);
done:
    free(bytes);
    return result;
}

/*
 *  ----------  Pragmas  ----------
 *
 *  The Blue Book has exactly one, <primitive: 60>, and the lexer used to
 *  scan it as a single token.  Squeak generalised the notation to arbitrary
 *  annotations, and Pharo source is full of them, so they are recognised
 *  here instead -- in the parser, which knows that the only place a pragma
 *  can appear is between the temporaries and the first statement.
 *
 *  Everything but the two primitive forms is KEPT, in an
 *  AdditionalMethodState in the literal frame, which is where Pharo puts
 *  them and where CompiledMethod>>pragmas looks -- see
 *  add_method_state_literal below.  A profile with no such class compiles
 *  the method exactly as it did before pragmas were kept, which is what the
 *  bluebook profile does.
 */

typedef struct {
    st_oop      value;
    int         is_integer;
    int64_t     integer;
    int         is_string;
    /*
     *  A bare identifier, which only <primitive: N error: ec> uses: the
     *  name is not a value, it is a temporary the pragma DECLARES.
     */
    int         is_identifier;
    char        text[256];
} pragma_arg;

/*  One literal argument of a pragma.  Answers 0 if the token is not one.  */
static int
pragma_literal(st_compiler *c, pragma_arg *out)
{
    memset(out, 0, sizeof *out);
    out->value = ST_NIL;

    switch (c->token.kind) {
    case ST_TOK_INTEGER:
        out->is_integer = 1;
        out->integer    = c->token.integer;
        out->value      = integer_literal(c);
        break;
    case ST_TOK_FLOAT:
        out->value = c->ctx->make_float(c->token.real, c->ctx->user);
        break;
    case ST_TOK_STRING:
        out->is_string = 1;
        snprintf(out->text, sizeof out->text, "%s", c->token.text);
        out->value = string_literal(c);
        break;
    case ST_TOK_SYMBOL:
        snprintf(out->text, sizeof out->text, "%s", c->token.text);
        out->value = c->ctx->intern_symbol(LEX_text(&c->token), c->ctx->user);
        break;
    case ST_TOK_CHARACTER:
        out->value = c->ctx->make_character
                        ? c->ctx->make_character((unsigned) c->token.integer,
                                                 c->ctx->user)
                        : OM_fetch_pointer((uint32_t) c->token.integer,
                                           ST_CHARACTER_TABLE);
        break;
    case ST_TOK_IDENTIFIER:
        /*  true, false and nil are the only bare words a pragma may hold.  */
        if (strcmp(c->token.text, "true") == 0)
            out->value = ST_TRUE;
        else if (strcmp(c->token.text, "false") == 0)
            out->value = ST_FALSE;
        else if (strcmp(c->token.text, "nil") == 0)
            out->value = ST_NIL;
        else
            return 0;
        break;
    case ST_TOK_ARRAY_OPEN:
        advance(c);
        out->value = parse_literal_array(c);
        return !c->failed;
    case ST_TOK_BYTE_ARRAY_OPEN:
        out->value = parse_byte_array(c);
        return !c->failed;
    default:
        return 0;
    }
    advance(c);
    return 1;
}

/*
 *  Act on a pragma that parsed.  Only the two primitive forms mean anything
 *  to this compiler; the rest are accepted and dropped.
 */
static void
apply_pragma(st_compiler *c, const char *selector,
             const pragma_arg *args, unsigned argc)
{
    /*
     *  Two things the compiler took and then meant something else by
     *  (Bugs08 COMP-14).  A second primitive replaced the first --
     *  `<primitive: 60> <primitive: 110>' made a method of primitive 110
     *  -- and a primitive: whose argument is not a number fell through to
     *  the pragmas that mean nothing to the compiler, so `<primitive: 1.5>'
     *  made a method with no primitive at all, as `<primitive: 60 error:
     *  false>' did, whose second argument is not the name of a temporary.
     *  All of them are refused, as 1983's Parser and Pharo's refuse them.
     *  A string is the named primitive's spelling, `<primitive: 'fn'
     *  module: 'Mod'>', and is read as it was.
     */
    if (strcmp(selector, "primitive:") == 0
     || strcmp(selector, "primitive:error:") == 0
     || strcmp(selector, "primitive:module:") == 0) {
        if (!args[0].is_integer && !args[0].is_string) {
            fail(c, "<%s> takes a primitive number, a whole number from 1 "
                    "to 65535", selector);
            return;
        }
        if (strcmp(selector, "primitive:error:") == 0
         && !args[1].is_identifier) {
            fail(c, "<primitive:error:> names the temporary the error code "
                    "goes in, and its second argument is not a name");
            return;
        }
        if (c->primitives_read++ > 0) {
            fail(c, "a method has one primitive, and <%s> is a second",
                 selector);
            return;
        }
    }
    if (strcmp(selector, "primitive:") == 0 && argc == 1
     && args[0].is_integer) {
        if (args[0].integer < 1 || args[0].integer > 65535) {
            fail(c, "primitive number %lld is out of range",
                 (long long) args[0].integer);
            return;
        }
        c->out->primitive = (unsigned) args[0].integer;
        /*
         *  Eight bits in the header extension.  A larger number is recorded
         *  and not written: see primitive_encodable in compiler.h for why
         *  that is the same thing as a primitive this VM does not have.
         */
        c->out->primitive_encodable = args[0].integer <= 255;
        return;
    }
    /*
     *  <primitive: N error: ec> -- Pharo's error-code form.
     *
     *  The second argument is not a value: it names a TEMPORARY that the
     *  VM fills in with why the primitive failed, so the fallback body can
     *  tell "insufficient object memory" from "bad argument".  This VM
     *  sets no error codes, so the temporary stays nil -- which is exactly
     *  right, because every one of those bodies tests the code against a
     *  specific symbol and takes the general path when it does not match.
     *  The method behaves as it would on a VM that failed for a reason it
     *  declined to name.
     */
    if (strcmp(selector, "primitive:error:") == 0 && argc == 2
     && args[0].is_integer && args[1].is_identifier) {
        if (args[0].integer < 1 || args[0].integer > 65535) {
            fail(c, "primitive number %lld is out of range",
                 (long long) args[0].integer);
            return;
        }
        c->out->primitive = (unsigned) args[0].integer;
        c->out->primitive_encodable = args[0].integer <= 255;
        if (refuse_reserved_name(c, args[1].text))
            return;
        if (c->name_count < MAX_TEMPS) {
            name_fits(c, args[1].text);
            snprintf(c->names[c->name_count], MAX_NAME, "%s", args[1].text);
            c->name_is_argument[c->name_count] = 0;
            c->name_hidden[c->name_count] = 0;
            ++c->name_count;
            if (c->name_count > c->max_names)
                c->max_names = c->name_count;
        }
        if (c->dialect == ST_DIALECT_CLOSURES)
            declare(c, args[1].text, 0, 0);
        return;
    }
    if (strcmp(selector, "primitive:module:") == 0 && argc == 2
     && args[0].is_string && args[1].is_string) {
        /*
         *  A named primitive, <primitive: 'fn' module: 'Mod'>.
         *
         *  Squeak's encoding, which ported source depends on by number:
         *  primitive index 117, and the method's FIRST literal is the
         *  descriptor {module. function. sessionID. address}.  The last two
         *  are the VM's own scratch and start at zero.
         *
         *  "First" is the load-bearing word.  Pragmas are parsed before any
         *  statement, so the literal frame is still empty and the descriptor
         *  necessarily lands at index 0 -- but a later change that interned
         *  something earlier would move it silently, so the check is here
         *  rather than in a comment.
         */
        st_oop      descriptor[4];
        st_oop      array;

        if (c->out->literal_count != 0) {
            fail(c, "a named primitive's descriptor must be the first "
                    "literal, and something is already there");
            return;
        }
        descriptor[0] = args[1].value;          /*  module    */
        descriptor[1] = args[0].value;          /*  function  */
        descriptor[2] = OM_int_oop(0);
        descriptor[3] = OM_int_oop(0);
        array = c->ctx->make_array(descriptor, 4, c->ctx->user);
        if (literal_index(c, array) != 0) {
            fail(c, "a named primitive's descriptor must be the first "
                    "literal");
            return;
        }
        c->out->primitive = 117;
        c->out->primitive_encodable = 1;
        snprintf(c->out->primitive_name, sizeof c->out->primitive_name,
                 "%.63s", args[0].text);
        snprintf(c->out->primitive_module, sizeof c->out->primitive_module,
                 "%.63s", args[1].text);
        return;
    }
    /*
     *  A bare name means something only as primitive:error:'s temporary,
     *  handled above.  Anywhere else it is not a value at all, and kept it
     *  would be a pragma argument that is not an object (Bugs5 COMP-1).
     */
    {
        unsigned    i;

        for (i = 0; i < argc; ++i) {
            if (args[i].is_identifier) {
                fail(c, "pragma <%s> takes literals, and '%s' is a name",
                     selector, args[i].text);
                return;
            }
        }
    }
    /*
     *  Any other pragma means nothing to the compiler and something to the
     *  image, so it is kept rather than dropped.  <shared: #serialize> is
     *  the one the parallel-safety audit is going to want; <test> and
     *  <deprecated:> are what ported code declares.
     */
    if (c->pragma_count < MAX_PRAGMAS) {
        unsigned    i;
        unsigned    slot = c->pragma_count++;

        snprintf(c->pragmas[slot].keyword, sizeof c->pragmas[slot].keyword,
                 "%s", selector);
        c->pragmas[slot].argc = (argc < MAX_PRAGMA_ARGS) ? argc
                                                         : MAX_PRAGMA_ARGS;
        for (i = 0; i < c->pragmas[slot].argc; ++i)
            c->pragmas[slot].args[i] = args[i].value;
    }  else  {
        /*
         *  Refused by name, as every other ceiling in this compiler is.
         *  The seventeenth was dropped without a word (Bugs6 COMP-7).
         */
        fail(c, "more than %d pragmas in one method", MAX_PRAGMAS);
    }
}

/*
 *  Read one pragma.  The current token is the opening '<'.  Answers 1 if a
 *  well-formed pragma was consumed and 0 if this is not one, in which case
 *  the caller rewinds and '<' goes back to being a binary selector.
 */
static int
parse_pragma(st_compiler *c)
{
    char                selector[256];
    pragma_arg          args[8];
    literal_elements    held;
    unsigned            argc = 0;
    size_t              n = 0;
    int                 answer = 1;

    advance(c);                                 /*  past '<'  */
    selector[0] = '\0';

    /*
     *  The argument literals already parsed are held only in args[] while
     *  the next one is made -- `<primitive: 'name' module: 'mod'>' makes
     *  two Strings -- and then in c->pragmas[] for the whole of the body's
     *  compile.  Both are roots through the compiler's chain: this buffer
     *  for the parse, and COMPILE_visit_roots reads the table.  Bugs6
     *  COMP-2.  Every return from here on goes through `done'.
     */
    elements_open(c, &held);

    if (at(c, ST_TOK_IDENTIFIER)) {
        snprintf(selector, sizeof selector, "%s", c->token.text);
        advance(c);
    } else if (at(c, ST_TOK_BINARY)) {
        snprintf(selector, sizeof selector, "%s", c->token.text);
        advance(c);
        if (argc >= 8 || !pragma_literal(c, &args[argc]))
            goto refused;
        (void) elements_add(&held, args[argc].value);
        ++argc;
    } else if (at(c, ST_TOK_KEYWORD)) {
        while (at(c, ST_TOK_KEYWORD)) {
            const char *part = c->token.text;

            if (n + c->token.text_length >= sizeof selector)
                goto refused;           /*  not a pragma this compiler knows */
            while (*part && n + 1 < sizeof selector)
                selector[n++] = *part++;
            selector[n] = '\0';
            advance(c);
            if (argc >= 8)
                goto refused;
            /*
             *  An identifier where a literal was expected is the
             *  error-code form: <primitive: 148 error: ec>.  Nothing else
             *  in either dialect writes a bare name in a pragma, so taking
             *  one here costs nothing and is what lets Pharo's Kernel --
             *  where nine methods use it -- compile at all.
             *
             *  Except true, false and nil, which are literals and go to
             *  pragma_literal.  This arm used to take them too, with the
             *  value left at the 0 memset wrote, and apply_pragma copied
             *  that 0 into the method's pragma list: `<menu: true>' made
             *  `pragmas' dereference oop 0 and a saved image that held one
             *  refused to load (Bugs5 COMP-1).  apply_pragma now refuses a
             *  bare name anywhere but primitive:error:.
             */
            if (at(c, ST_TOK_IDENTIFIER)
             && strcmp(c->token.text, "true") != 0
             && strcmp(c->token.text, "false") != 0
             && strcmp(c->token.text, "nil") != 0) {
                memset(&args[argc], 0, sizeof args[argc]);
                args[argc].is_identifier = 1;
                args[argc].value = ST_NIL;
                snprintf(args[argc].text, sizeof args[argc].text, "%s",
                         c->token.text);
                advance(c);
            }  else if (!pragma_literal(c, &args[argc])) {
                goto refused;
            }
            (void) elements_add(&held, args[argc].value);
            ++argc;
        }
    } else {
        goto refused;
    }

    /*
     *  The closing '>'.  It has to be a bar '>' and nothing else: binary
     *  selectors are greedy up to two characters, so a '>' immediately
     *  followed by another binary character arrives as one token and this is
     *  not the pragma it looks like.  Answering 0 rewinds, which is the
     *  right outcome -- better a compile error naming the line than a pragma
     *  that swallowed the character after it.
     */
    if (!at(c, ST_TOK_BINARY) || strcmp(c->token.text, ">") != 0)
        goto refused;
    advance(c);
    apply_pragma(c, selector, args, argc);
    answer = !c->failed;
    goto done;

refused:
    answer = 0;
done:
    elements_close(c, &held);
    return answer;
}

/*
 *  ----------  A block, in the closure dialect  ----------
 *
 *  The current token is '['.  Emits
 *
 *      <push each copied value from this frame>
 *      143 (numCopied<<4 | numArgs) sizeHi sizeLo
 *      <the block's prologue>
 *      <its body>
 *      125
 *
 *  and nothing else: 143 skips its own body, so there is no jump around it
 *  the way blockCopy: needs one.
 *
 *  Both passes come through here.  The first is looking only for names, so
 *  it emits a shape rather than the right bytes; the second has the frames
 *  laid out and emits for real.  Running the same parser twice is what keeps
 *  the two in step -- an independent analysis would have to re-derive which
 *  blocks are real blocks and which are inlined conditionals, and stay in
 *  agreement about it forever.
 */
/*
 *  Declare one of a closure's own arguments or temporaries.
 *
 *  A name already declared by THIS block -- from `first_decl', where the
 *  block's declarations begin -- is a duplicate, `[:a :a | ]' or
 *  `[:a | | a | ]', and is refused as 1983's Encoder refuses it.  A name
 *  declared further out is shadowing, which is legal.  Pass one only walks
 *  the declarations pass zero made, so the check is pass zero's.  Bugs3
 *  B31.
 */
static int
block_declared(const st_compiler *c, const char *name, unsigned first_decl)
{
    unsigned    i;

    for (i = first_decl; i < c->decl_count; ++i) {
        if (strcmp(c->decls[i].name, name) == 0)
            return 1;
    }
    return 0;
}

static void
declare_in_block(st_compiler *c, const char *name, unsigned first_decl,
                 int is_argument)
{
    if (refuse_reserved_name(c, name))
        return;
    if (c->pass == 0 && block_declared(c, name, first_decl)) {
        fail(c, "'%s' is already declared", name);
        return;
    }
    declare(c, name, is_argument, 0);
}

static void
compile_closure(st_compiler *c)
{
    unsigned        outer_scope = c->current_scope;
    unsigned        scope;
    scope_info     *info;
    unsigned        argc = 0;
    unsigned        first_decl = c->decl_count;
    size_t          size_at;
    size_t          body_start;
    unsigned        i;

    /*
     *  Blocks are numbered in the order the parser meets them, which is the
     *  same order in both passes because the parse is the same.  mark and
     *  rewind_to save this along with the literal count, so an abandoned
     *  attempt does not shift the numbering.
     */
    scope = ++c->block_seen;
    if (scope >= MAX_SCOPES) {
        fail(c, "blocks are nested or repeated more than %d times",
             MAX_SCOPES);
        return;
    }
    if (c->pass == 0) {
        if (scope >= c->scope_count)
            c->scope_count = scope + 1;
        memset(&c->scopes[scope], 0, sizeof c->scopes[scope]);
        c->scopes[scope].parent = outer_scope;
    }
    info = &c->scopes[scope];

    advance(c);                             /*  past '['  */
    c->current_scope = scope;

    while (at(c, ST_TOK_COLON)) {
        advance(c);
        if (!at(c, ST_TOK_IDENTIFIER)) {
            fail(c, "expected a block argument name");
            c->current_scope = outer_scope;
            return;
        }
        declare_in_block(c, c->token.text, first_decl, 1);
        ++argc;
        advance(c);
    }
    /*
     *  Bytecode 143 gives numArgs four bits.  Sixteen arguments used to be
     *  emitted as `argc & 15' -- zero -- and the block installed with
     *  numArgs 0, answering wrongly to anyone who asked.  1983 refuses a
     *  sixteen-argument block too, in its own words.  Bugs3 B24.
     */
    if (argc > MAX_BLOCK_ARGS) {
        fail(c, "a block may have at most %d arguments; this one has %u",
             MAX_BLOCK_ARGS, argc);
        c->current_scope = outer_scope;
        return;
    }
    if (argc > 0 && !at(c, ST_TOK_RBRACKET) && !accept_argument_bar(c)) {
        fail(c, "expected | after block arguments");
        c->current_scope = outer_scope;
        return;
    }
    /*  Block-local temporaries, which here really are local.  */
    if (accept_empty_declaration(c)) {
        /*  `[|| ...]': nothing declared (Bugs10 COMP-4)  */
    }  else if (at(c, ST_TOK_BAR)) {
        compiler_mark   before_temps;
        char            duplicate[sizeof c->token.text];
        char            reserved[sizeof c->token.text];

        duplicate[0] = '\0';
        reserved[0] = '\0';
        mark(c, &before_temps);
        advance(c);
        while (at(c, ST_TOK_IDENTIFIER)) {
            /*
             *  Speculative, like the Blue Book path: `[:a | a | c]' is a
             *  send, not a declaration, and the duplicate can only be
             *  reported once the closing bar has made it one.  So can a
             *  reserved name: `[:a | true | false]' is the send `true |
             *  false'.
             */
            if (!reserved[0] && is_reserved_name(c->token.text))
                snprintf(reserved, sizeof reserved, "%s", c->token.text);
            if (c->pass == 0 && !duplicate[0]
             && block_declared(c, c->token.text, first_decl))
                snprintf(duplicate, sizeof duplicate, "%s", c->token.text);
            declare(c, c->token.text, 0, 0);
            advance(c);
        }
        if (accept_closing_bar(c)) {
            if (reserved[0]) {
                refuse_reserved_name(c, reserved);
                c->current_scope = outer_scope;
                return;
            }
            if (duplicate[0]) {
                fail(c, "'%s' is already declared", duplicate);
                c->current_scope = outer_scope;
                return;
            }
        }  else  {
            rewind_to(c, &before_temps);
        }
    }

    /*  The copied values, taken from the frame this block is created in.  */
    if (c->pass == 1) {
        for (i = 0; i < info->copied_count; ++i) {
            unsigned    slot;

            if (info->copied[i].is_vector) {
                if (!copied_vector_slot(c, outer_scope,
                                        info->copied[i].which, &slot)) {
                    fail(c, "a shared name's vector is not in scope");
                    c->current_scope = outer_scope;
                    return;
                }
            }  else  {
                unsigned    decl = info->copied[i].which;

                if (c->decls[decl].scope == outer_scope) {
                    slot = c->decls[decl].slot;
                }  else if (!copied_value_slot(c, outer_scope, decl, &slot)) {
                    fail(c, "a captured name is not in scope");
                    c->current_scope = outer_scope;
                    return;
                }
            }
            emit_push_temporary(c, slot);
        }
    }

    emit(c, 143);
    emit(c, (uint8_t) ((c->pass == 1 ? (info->copied_count << 4) : 0)
                       | (argc & 15)));
    size_at = c->out->length;
    emit(c, 0);
    emit(c, 0);
    body_start = c->out->length;

    /*
     *  The prologue.  The vector is made first, because a remote argument
     *  has to be moved into it; then one nil per local temporary, which is
     *  how the frame grows past the copied values.
     */
    if (c->pass == 1) {
        long    own = find_vector(c, scope, 0);

        if (own >= 0) {
            emit(c, 138);
            emit(c, (uint8_t) c->vectors[own].size);
        }
        for (i = 0; i < c->decl_count; ++i) {
            if (c->decls[i].scope != scope || !c->decls[i].is_argument
             || !c->decls[i].remote)
                continue;
            /*
             *  An argument arrives in its frame slot however it is stored,
             *  so a shared one is moved across before anything reads it.
             *  Its frame slot is its position among the arguments.
             */
            {
                unsigned    k;
                unsigned    position = 0;

                for (k = 0; k < i; ++k) {
                    if (c->decls[k].scope == scope && c->decls[k].is_argument)
                        ++position;
                }
                emit_push_temporary(c, position);
                emit_store_remote(c, c->decls[i].slot,
                                  c->vectors[own].slot, 1);
            }
        }
        /*  A nil for each inlined block's vector slot, then each local.  */
        for (i = 0; i < info->inline_vectors + info->locals; ++i)
            emit(c, 115);               /*  push nil  */
    }

    compile_statements(c, 1);
    emit(c, 125);                       /*  return stack top from block  */
    if (!accept(c, ST_TOK_RBRACKET))
        fail(c, "expected ] closing a block");

    {
        size_t  size = c->out->length - body_start;

        if (size > 0xFFFF) {
            fail(c, "a block body is longer than 65535 bytes");
        }  else  {
            c->out->bytecodes[size_at]     = (uint8_t) (size >> 8);
            c->out->bytecodes[size_at + 1] = (uint8_t) (size & 0xFF);
        }
    }
    c->current_scope = outer_scope;
    /*
     *  A jump can no longer land where the peepholes think the end is.
     *  Same reason patch_jump clears them.
     */
    c->loop_nil_end = NO_LOOP_NIL;
    c->store_end    = NO_STORE;
}

/*  A primary: a literal, a variable, a parenthesised expression, a block.  */

static void
compile_primary(st_compiler *c, var_ref *out_var)
{
    if (out_var)
        out_var->kind = VAR_NONE;
    if (c->failed)
        return;

    switch (c->token.kind) {
    case ST_TOK_INTEGER:
        /*
         *  A literal too wide for int64_t has to go through its digits;
         *  emit_push_integer only carries a machine word, and carrying one
         *  is how `18446744073709551616' came to answer 0.
         */
        if (c->token.integer_big)
            emit_push_literal_constant(c, integer_literal(c));
        else
            emit_push_integer(c, c->token.integer);
        advance(c);
        return;
    case ST_TOK_FLOAT:
        emit_push_literal_constant(c,
            c->ctx->make_float(c->token.real, c->ctx->user));
        advance(c);
        return;
    case ST_TOK_STRING:
        emit_push_literal_constant(c, string_literal(c));
        advance(c);
        return;
    case ST_TOK_CHARACTER:
        emit_push_literal_constant(c,
            c->ctx->make_character
                ? c->ctx->make_character((unsigned) c->token.integer,
                                         c->ctx->user)
                : OM_fetch_pointer((uint32_t) c->token.integer,
                                   ST_CHARACTER_TABLE));
        advance(c);
        return;
    case ST_TOK_SYMBOL:
        emit_push_literal_constant(c,
            c->ctx->intern_symbol(LEX_text(&c->token), c->ctx->user));
        advance(c);
        return;
    case ST_TOK_ARRAY_OPEN: {
        st_oop  array;

        advance(c);
        array = parse_literal_array(c);
        emit_push_literal_constant(c, array);
        return;
    }
    case ST_TOK_BYTE_ARRAY_OPEN:
        emit_push_literal_constant(c, parse_byte_array(c));
        return;
    case ST_TOK_LBRACE: {
        /*
         *  A dynamic array, { a. b. c }.
         *
         *  Unlike #(...) the elements are expressions evaluated at run time,
         *  so this is code rather than a literal:
         *
         *      <element> <element> ... <element>
         *      push new Array of n, taking the n elements off the stack
         *
         *  which is bytecode 138 with the top bit of its operand set --
         *  the form the interpreter has implemented all along for exactly
         *  this, and the one Squeak and Pharo emit.  Each element is
         *  compiled once, in order, and the count is known by the time the
         *  bytecode that needs it is written.
         *
         *  It used to be `Array new: n' followed by dup, push i, element,
         *  at:put:, pop for every element.  That spent a LITERAL on each
         *  index from 3 up (only -1..2 have push bytecodes), so eight
         *  strings cost fifteen literals and a brace of sixty-two strings
         *  was refused for exceeding the frame -- and the count had to be
         *  pushed before any element was compiled, so the elements were
         *  compiled once to count them and again for real, which compiled
         *  a brace nested d deep 2^d times: a 22-deep brace took 68
         *  seconds and a Tonel file holding one hung the server's reload.
         *  Bugs3 B30.  One change removes both.
         *
         *  The operand keeps seven bits for the count, so 127 elements is
         *  the ceiling and it is refused by name.  Keeping the old shape
         *  as a fallback past it was considered and is pointless: it
         *  spends a literal per index from 3 up, so a brace of 128 or more
         *  elements could never have compiled that way either -- it was
         *  refused for its literals -- and the refusal below at least says
         *  what the limit is.
         */
        unsigned        count = 0;

        advance(c);
        while (!c->failed && !at(c, ST_TOK_RBRACE) && !at(c, ST_TOK_END)) {
            compile_expression(c);
            ++count;
            if (!accept(c, ST_TOK_PERIOD))
                break;
        }
        if (c->failed)
            return;
        if (count > MAX_VECTOR_SIZE) {
            fail(c, "a brace array may have at most %u elements; this one "
                    "has %u", (unsigned) MAX_VECTOR_SIZE, count);
            return;
        }
        emit(c, 138);
        emit(c, (uint8_t) (128 | count));
        /*
         *  The last element's store or loop nil is no longer the last thing
         *  emitted, and must not be taken back by discard_statement_value
         *  as if it were.  Same reason compile_closure clears them.
         */
        c->loop_nil_end = NO_LOOP_NIL;
        c->store_end    = NO_STORE;
        if (!accept(c, ST_TOK_RBRACE))
            fail(c, "a dynamic array must end with }");
        return;
    }
    case ST_TOK_IDENTIFIER: {
        char        name[256];
        var_ref     v;

        snprintf(name, sizeof name, "%s", c->token.text);
        v = resolve(c, name);
        if (out_var)
            *out_var = v;
        emit_push_variable(c, &v, name);
        advance(c);
        return;
    }
    case ST_TOK_LPAREN:
        advance(c);
        compile_expression(c);
        if (!accept(c, ST_TOK_RPAREN))
            fail(c, "expected )");
        return;
    case ST_TOK_LBRACKET:
        if (c->dialect == ST_DIALECT_CLOSURES) {
            compile_closure(c);
            return;
        }
        goto blue_book_block;
    blue_book_block: {
        /*
         *  A block compiles to blockCopy: followed by a jump over its body.
         *  The jump is what the interpreter's initial instruction pointer
         *  skips, which is why primitive 80 adds three to the pointer.
         */
        unsigned    argc = 0;
        unsigned    first_arg = c->name_count;
        unsigned    arg_slots[MAX_ARGS];
        /*  Arguments that took a hidden slot of their name; see below.  */
        unsigned    reused[MAX_ARGS];
        unsigned    reused_count = 0;
        unsigned    jump_at;
        unsigned    temp_first = c->name_count;
        unsigned    temp_count = 0;

        advance(c);
        while (at(c, ST_TOK_COLON)) {
            unsigned    slot;
            unsigned    k;

            advance(c);
            if (!at(c, ST_TOK_IDENTIFIER)) {
                fail(c, "expected a block argument name");
                return;
            }
            /*
             *  A block argument that shares a name with an enclosing
             *  temporary IS that temporary -- it is given the same slot, not
             *  one of its own.
             *
             *  This looks like a mistake and is the 1983 rule, and a good
             *  deal of the library depends on it.  RunArray>>copyFrom:to:
             *  declares "| run1 offset1 value1 ... |" and then writes
             *
             *      self at: start setRunOffsetAndValue:
             *          [:run1 :offset1 :value1 | value1]
             *
             *  before going on to use run1 and offset1 in the METHOD.  The
             *  block is how those variables get their values; give the
             *  argument a slot of its own and the method reads nil for ever.
             */
            /*
             *  The innermost name in scope first -- `[:x | ...]' inside a
             *  scope that declares x shares that x -- and failing that a
             *  hidden one: an earlier block's argument of the same name,
             *  whose slot 1983 would give this one too (Bugs08 COMP-11).
             *  It is in scope again until this block's bracket.
             */
            slot = c->name_count;
            for (k = c->name_count; k-- > 0; ) {
                if (!c->name_hidden[k]
                 && strcmp(c->names[k], c->token.text) == 0) {
                    slot = k;
                    break;
                }
            }
            if (slot == c->name_count) {
                for (k = c->name_count; k-- > 0; ) {
                    if (c->name_hidden[k]
                     && strcmp(c->names[k], c->token.text) == 0) {
                        slot = k;
                        break;
                    }
                }
                if (slot != c->name_count && reused_count < MAX_ARGS) {
                    c->name_hidden[slot] = 0;
                    reused[reused_count++] = slot;
                }
            }
            /*
             *  Sharing an ENCLOSING name is the rule above; sharing a name
             *  this same block already declared is `[:a :a | ]', which is
             *  a mistake and is refused as one.  Bugs3 B31.
             */
            if (slot != c->name_count && slot >= first_arg) {
                fail(c, "'%s' is already declared", c->token.text);
                return;
            }
            /*
             *  Added as a plain name, not as an argument: a Blue Book block
             *  argument is a temporary of the home frame and 1983 lets a
             *  block store into it -- ChangeList>>list does -- so only the
             *  method's own arguments are marked; see resolve_for.
             */
            if (slot == c->name_count
             && !add_name(c, LEX_text(&c->token), first_arg, 0))
                return;
            /*
             *  arg_slots has room for MAX_ARGS, and past it the arguments
             *  used to be counted but not stored, so the block's stores
             *  below missed them and its stack was left misaligned.  The
             *  closure dialect's ceiling is the same number, for the
             *  bytecode's reasons; see MAX_BLOCK_ARGS.  Bugs3 B24.
             */
            if (argc >= MAX_BLOCK_ARGS) {
                fail(c, "a block may have at most %d arguments",
                     MAX_BLOCK_ARGS);
                return;
            }
            arg_slots[argc] = slot;
            ++argc;
            advance(c);
        }
        /*
         *  The bar is required only when a body follows it.  The Blue Book
         *  grammar shows it as mandatory, but Xerox's own compiler did not
         *  insist: the 1983 sources contain [:result], [:byte ] and a dozen
         *  more argument-only blocks, and the class library will not load
         *  without them.  Such a block takes its argument and answers nil.
         */
        if (argc > 0 && !at(c, ST_TOK_RBRACKET) && !accept_argument_bar(c)) {
            fail(c, "expected | after block arguments");
            return;
        }

        /*
         *  Block-local temporaries, [:x | | t | ...].  Post-Blue-Book.
         *
         *  The bar that opens them is the same token a binary send uses, and
         *  the difference is only visible at the end: "[:a | b | c]" is the
         *  send "b | c", while "[:a | | t | c]" is a declaration.  Both begin
         *  after the argument bar with something the parser has already
         *  consumed, so this speculatively reads BAR IDENTIFIER* BAR and
         *  rewinds if the closing bar never arrives -- the same mark/rewind
         *  the cascade and the whileTrue: receiver use.  rewind_to restores
         *  name_count too, so a failed attempt leaves no names behind.
         *
         *  Note we are only ever HERE when the token is a bar in declaration
         *  position: after arguments their own bar has been eaten, so
         *  "[:a | b | c]" is sitting on the identifier b, not on a bar, and
         *  never enters this at all.
         */
        temp_first = c->name_count;
        if (accept_empty_declaration(c)) {
            /*  `[|| ...]': nothing declared (Bugs10 COMP-4)  */
        }  else if (at(c, ST_TOK_BAR)) {
            compiler_mark   before_temps;
            char            duplicate[sizeof c->token.text];
            char            reserved[sizeof c->token.text];

            duplicate[0] = '\0';
            reserved[0] = '\0';
            mark(c, &before_temps);
            advance(c);
            while (at(c, ST_TOK_IDENTIFIER)) {
                /*
                 *  Unlike a block ARGUMENT, a declared temporary never shares
                 *  an enclosing slot of the same name.  The argument rule is
                 *  a 1983 artifact the library depends on (see above); a
                 *  declaration means "a new variable", and appending it gives
                 *  that for free, because resolve searches names backwards
                 *  and so finds the innermost.
                 *
                 *  A name this block already declared is only a DUPLICATE if
                 *  this turns out to be a declaration at all.  `[:a | a | c]'
                 *  is the send `a | c', and this loop reads its `a' before
                 *  the missing closing bar says so; failing here would
                 *  refuse a legal block.  So the duplicate is remembered,
                 *  and reported only once the closing bar has been seen.
                 *  Bugs3 B31.
                 */
                /*  And a reserved name likewise; see compile_closure.  */
                if (is_reserved_name(c->token.text)) {
                    if (!reserved[0])
                        snprintf(reserved, sizeof reserved, "%s",
                                 c->token.text);
                }  else if (name_declared_since(c, LEX_text(&c->token),
                                                first_arg)) {
                    if (!duplicate[0])
                        snprintf(duplicate, sizeof duplicate, "%s",
                                 c->token.text);
                }  else if (!add_name(c, LEX_text(&c->token), first_arg, 0)) {
                    return;
                }
                advance(c);
            }
            if (accept_closing_bar(c)) {
                if (reserved[0]) {
                    refuse_reserved_name(c, reserved);
                    return;
                }
                if (duplicate[0]) {
                    fail(c, "'%s' is already declared", duplicate);
                    return;
                }
                temp_count = c->name_count - temp_first;
            }  else  {
                rewind_to(c, &before_temps);
            }
        }

        /*
         *  blockCopy: takes the HOME CONTEXT, not the receiver.  Pushing
         *  self happens to work whenever self is a context-like object and
         *  fails everywhere else -- in a doIt, self is nil, and the block is
         *  then built out of nil.  Bytecode 137 pushes thisContext, which is
         *  what the 1983 compiler emits and what trace2 shows.
         */
        emit(c, 137);                       /*  push active context  */
        emit_push_integer(c, (int64_t) argc);
        emit(c, 200);                       /*  blockCopy:  */
        jump_at = emit_jump_placeholder(c, JUMP_ALWAYS);

        /*
         *  Block arguments arrive on the stack and are stored into their
         *  slots, last first -- which are not necessarily consecutive, since
         *  one that shares a name with an enclosing temporary shares its
         *  slot too.
         */
        {
            unsigned    i;

            for (i = 0; i < argc && i < MAX_ARGS; ++i)
                emit_store_temporary(c, arg_slots[argc - 1 - i], 1);
        }
        /*
         *  Block temporaries start at nil on every activation, and here they
         *  have to be told so explicitly.  A method's temporaries are nil
         *  because its context is freshly made; a block in this dialect
         *  borrows its home's frame, so a block evaluated a second time --
         *  inside a do:, say -- would otherwise still see what the first
         *  evaluation left in the slot.  Emitted after the arguments, which
         *  are popped off the stack and must not have nils pushed over them.
         */
        {
            unsigned    i;

            for (i = 0; i < temp_count; ++i) {
                emit(c, 115);               /*  push nil  */
                emit_store_temporary(c, temp_first + i, 1);
            }
        }
        compile_statements(c, 1);
        emit(c, 125);                       /*  return stack top from block  */
        if (!accept(c, ST_TOK_RBRACKET)) {
            fail(c, "expected ] closing a block");
            return;
        }
        patch_jump(c, jump_at);

        /*  The frame still has to hold them; see max_names.  */
        if (c->name_count > c->max_names)
            c->max_names = c->name_count;
        /*
         *  The arguments and temporaries leave scope and keep their slots
         *  (Bugs08 COMP-11; see name_hidden), and so do the inner blocks'
         *  that are still listed after them.
         */
        {
            unsigned    k;

            for (k = first_arg; k < c->name_count; ++k)
                c->name_hidden[k] = 1;
            for (k = 0; k < reused_count; ++k)
                c->name_hidden[reused[k]] = 1;
        }
        return;
    }
    default:
        fail(c, "unexpected token");
        return;
    }
}

/*
 *  ----------  Inlined control flow  ----------
 *
 *  The Blue Book compiler turns conditionals and loops into jumps rather
 *  than sends, and the reference traces confirm it: a conditional appears as
 *  bytecode 172, never as a send of ifTrue:.  Doing the same is not an
 *  optimization here, it is a requirement -- Boolean has no ifTrue: method
 *  to fall back on, and a loop compiled as sends would grow the sender chain
 *  once per iteration.
 *
 *  to:do: is deliberately NOT inlined.  The reference traces show it
 *  arriving as a real send with a block argument, so the 1983 compiler left
 *  it alone and so do we.
 */


static void
mark(st_compiler *c, compiler_mark *m)
{
    LEX_save(c->lx, &m->lexer);
    m->token         = c->token;
    m->length        = c->out->length;
    m->literal_count = c->out->literal_count;
    m->name_count    = c->name_count;
    m->block_seen    = c->block_seen;
    m->inline_seen   = c->inline_seen;
    m->decl_count    = c->decl_count;
    m->decl_visible  = c->decl_visible;
    m->decl_seen     = c->decl_seen;
    m->last_end      = c->last_end;
    m->map_used      = c->map_used;

}

static void
rewind_to(st_compiler *c, const compiler_mark *m)
{
    LEX_restore(c->lx, &m->lexer);
    c->token               = m->token;
    c->out->length         = m->length;
    /*
     *  Literals added by the abandoned attempt are dropped too.  They are
     *  only reachable by index, and the indices are about to be reused.
     */
    c->out->literal_count  = m->literal_count;
    c->name_count          = m->name_count;
    c->block_seen          = m->block_seen;
    c->inline_seen         = m->inline_seen;
    c->decl_count          = m->decl_count;
    c->decl_visible        = m->decl_visible;
    c->decl_seen           = m->decl_seen;
    c->last_end            = m->last_end;
    c->map_used            = m->map_used;
    c->out->source_map[c->map_used] = '\0';
    /*
     *  Only in pass zero: pass one reads the analysis rather than building
     *  it, and giving any of it back there would delete conclusions.
     */



}

/*
 *  Whether a message is inlined, found by LOOKING rather than by parsing.
 *
 *  "[cond] whileTrue: [body]" has to be compiled inlined -- a jump back,
 *  no BlockContext -- and "[cond] value" has to be compiled as a real
 *  block.  Which one it is cannot be known until the selector after the
 *  block has been read, and the block comes first.
 *
 *  This used to be settled by compiling the block as a REAL block, looking
 *  at what came next, and rewinding if the answer was whileTrue:.  That is
 *  sound for tokens and bytecodes, which rewind_to gives back, and unsound
 *  for the closure analysis, which it cannot.  The speculative reading
 *  marks every enclosing name the block touches as captured and records
 *  that its scope needs them; the real reading, inlined, needs neither.
 *  Worse, the two passes disagree about which happened: pass zero's
 *  conclusions describe the FINAL reading, so when pass one re-runs the
 *  same speculative parse it cannot resolve the names it is about to throw
 *  away, and fails a method it would have compiled.
 *
 *  So no block is parsed twice under two readings.  The lexer scans to the
 *  matching bracket -- it already knows what a comment, a string and a $]
 *  are -- and the tokens after it settle the question.  Nothing in the
 *  compiler is touched, so there is nothing to give back.
 *
 *  And it is the WHOLE message that is looked at.  A literal block after
 *  a keyword is the argument only when nothing continues it: `c ifTrue:
 *  [1] ifFalse: [2] yourself' sends ifTrue:ifFalse: with the argument `[2]
 *  yourself', an expression, in 1983's Parser and in Pharo alike, and `c
 *  ifTrue: [1] foo: 2' is the message ifTrue:foo:.  The decision was taken
 *  from the token after the keyword alone, so the block was inlined and
 *  the rest left standing -- `unexpected yourself after the end of the
 *  method' -- and the Decompiler writes exactly that text for a method
 *  compiled from `whileTrue: ([...] yourself)', which then did not compile
 *  again (Bugs08 COMP-2).
 */

/*  A token that goes on with the operand before it: a unary or binary send. */
static int
continues_operand(const st_token *tok)
{
    return tok->kind == ST_TOK_IDENTIFIER || tok->kind == ST_TOK_BINARY
        || tok->kind == ST_TOK_BAR;
}

/*
 *  `first' has just been read from the lexer.  If it opens a literal block
 *  without arguments, read past the matching bracket, put the token after
 *  it in *after and answer 1; anything else answers 0.  The caller saves
 *  and restores the lexer around it.
 *
 *  A byte array opens with a token of its own, `#[', and closes with the
 *  same `]' a block does, so it counts as an opening here (Bugs09 COMP-2).
 *  It did not, and the `]' of `[#[1]]' brought the depth to 0 inside the
 *  block: the token taken for the one after the block was the block's own
 *  `]', so `false ifTrue: [#[1]] ifFalse: b' -- an ordinary send, its
 *  second argument not a block -- was judged inlinable on its first
 *  keyword and refused with `expected ] closing an inlined block', and
 *  `(true ifTrue: [#[1 2]] yourself) value' with `expected )'.
 */
static int
skip_literal_block(st_lexer *lx, const st_token *first, st_token *after)
{
    st_token    tok;
    int         depth = 1;

    if (first->kind != ST_TOK_LBRACKET || !LEX_next(lx, &tok)
     || tok.kind == ST_TOK_COLON)
        return 0;
    for (;;) {
        if (tok.kind == ST_TOK_END || tok.kind == ST_TOK_ERROR)
            return 0;
        if (tok.kind == ST_TOK_LBRACKET || tok.kind == ST_TOK_BYTE_ARRAY_OPEN)
            ++depth;
        else if (tok.kind == ST_TOK_RBRACKET && --depth == 0)
            break;
        if (!LEX_next(lx, &tok))
            return 0;
    }
    (void) LEX_next(lx, after);         /*  ST_TOK_END at the end  */
    return 1;
}

/*
 *  Is the keyword message that begins at the current token one the
 *  compiler inlines?  Its whole selector is ifTrue:, ifFalse:,
 *  ifTrue:ifFalse:, ifFalse:ifTrue:, and: or or:, and every argument is a
 *  literal block without arguments that is the whole argument.  Anything
 *  else -- `ifTrue: [a] ifFalse: aBlock', `and: [b] yourself', `ifTrue:
 *  [a] foo: 2' -- is an ordinary send of the message written.  A cascade
 *  may follow: `c ifTrue: [1] ifFalse: [2]; yourself' is c yourself.
 */
static int
keyword_message_inlines(st_compiler *c)
{
    static const char *const forms[] = {
        "ifTrue:", "ifFalse:", "ifTrue:ifFalse:", "ifFalse:ifTrue:",
        "and:", "or:"
    };
    st_lexer_state  saved;
    st_token        part = c->token;
    st_token        argument;
    char            selector[64];
    size_t          n = 0;
    int             whole = 0;
    unsigned        i;

    /*  c->token is the first keyword; the lexer sits just past it.  */
    LEX_save(c->lx, &saved);
    for (;;) {
        size_t  length = strlen(part.text);

        if (n + length >= sizeof selector)
            break;                      /*  longer than any of the six  */
        memcpy(selector + n, part.text, length + 1);
        n += length;
        if (!LEX_next(c->lx, &argument)
         || !skip_literal_block(c->lx, &argument, &part)
         || continues_operand(&part))
            break;
        if (part.kind != ST_TOK_KEYWORD) {
            whole = 1;
            break;
        }
    }
    LEX_restore(c->lx, &saved);
    if (!whole)
        return 0;
    for (i = 0; i < sizeof forms / sizeof forms[0]; ++i) {
        if (strcmp(selector, forms[i]) == 0)
            return 1;
    }
    return 0;
}

/*
 *  Is the literal block at the current token the test of a loop the
 *  compiler inlines?  `[...] whileTrue: [...]' (or whileFalse:) whose body
 *  is a literal block without arguments and the whole argument, and the
 *  whole message -- not whileTrue:foo:, and not the first message of a
 *  cascade, which goes to the block itself -- or `[...] whileTrue' (or
 *  whileFalse) with no cascade after it.  The unary loop may be followed
 *  by more messages, sent to its value: `[...] whileTrue isNil' is `nil
 *  isNil'.  "[cond] whileTrue: aBlock" is a perfectly ordinary message
 *  send -- BlockClosure implements it -- and refusing it was this compiler
 *  mistaking its own optimisation for a rule of the language.
 *
 *  The four selectors exactly, not anything that begins with them:
 *  `whileTrueish' and `whileTrueDo:' are ordinary sends, and trying them
 *  inlined parsed the test block under a reading that was then thrown
 *  away, with its capture facts kept and its undeclared names put into
 *  Undeclared (Bugs6 COMP-6).  And a block with arguments is not one a
 *  loop can inline -- it needs a frame of its own: `whileTrue: [:x | ...]'
 *  used to be tried inlined, abandoned once the body was reached, and the
 *  abandoned reading of the test block had already recorded what its inner
 *  blocks captured, so the real reading failed with "a shared name's
 *  vector is not in scope" (Bugs6 COMP-6 again).
 */
static int
loop_inlines(st_compiler *c)
{
    st_lexer_state  saved;
    st_token        selector;
    st_token        token;
    st_token        after;
    int             answer = 0;

    /*  c->token is the test's bracket; the lexer sits just past it.  */
    LEX_save(c->lx, &saved);
    if (skip_literal_block(c->lx, &c->token, &selector)) {
        if (selector.kind == ST_TOK_IDENTIFIER
         && (strcmp(selector.text, "whileTrue") == 0
          || strcmp(selector.text, "whileFalse") == 0)) {
            (void) LEX_next(c->lx, &token);
            answer = token.kind != ST_TOK_SEMICOLON;
        }  else if (selector.kind == ST_TOK_KEYWORD
                && (strcmp(selector.text, "whileTrue:") == 0
                 || strcmp(selector.text, "whileFalse:") == 0)) {
            (void) LEX_next(c->lx, &token);
            answer = skip_literal_block(c->lx, &token, &after)
                  && !continues_operand(&after)
                  && after.kind != ST_TOK_KEYWORD
                  && after.kind != ST_TOK_SEMICOLON;
        }
    }
    LEX_restore(c->lx, &saved);
    return answer;
}

/*
 *  Compile a literal block's body in place, with no BlockContext.  Answers 0
 *  if what follows is not a block that can be inlined -- one taking
 *  arguments cannot, since there is no frame to put them in.
 */
static int
at_inlinable_block(st_compiler *c)
{
    st_token    look;

    if (!at(c, ST_TOK_LBRACKET))
        return 0;
    /*  A block with arguments begins with a colon and needs a real frame.  */
    LEX_peek(c->lx, &look);
    return look.kind != ST_TOK_COLON;
}

/*
 *  Enter an inlined block that declares temporaries: make each of them nil
 *  again, and remake the vector that holds the shared ones.
 *
 *  The names are hoisted into the enclosing frame (below), so without this
 *  they kept their values from one entry to the next.  For the body of an
 *  inlined whileTrue: that meant `[ | t | t isNil ifTrue: [...]. t := 1 ]'
 *  saw nil once in three iterations, where the manual promises that a
 *  block's temporaries are nilled at every activation.  Worse, a `t' that
 *  a real closure inside the body captured and the body assigned lived in
 *  the enclosing scope's one vector, so the closures made in different
 *  iterations all shared it: `[i < 3] whileTrue: [ | t | t := i. blocks
 *  add: [t]. i := i + 1]' answered (2 2 2).  The same source as a real
 *  block, `#(1 2 3) do: [:e | | t | ...]', answered (1 2 3), and inlining
 *  must not change what the source means.  Bugs6 COMP-5.
 *
 *  So the shared names of an inlined block have a vector of their own --
 *  plan_frames gives every (scope, group) one -- and it is made afresh
 *  here, on each entry, so that each iteration's closures copy a different
 *  one; and each unshared name is stored nil.  Squeak's compiler does the
 *  same for the body of an optimized loop.  Every inlined block gets it,
 *  not only a loop body: an ifTrue: arm inside a loop is entered once per
 *  iteration too, and outside a loop the two bytes per name are dead and
 *  harmless.  The Blue Book dialect has no vectors, and its names are
 *  nilled from names[]; no 1983 method declares a block temporary, so no
 *  1983 method's bytecodes move.
 */
static void
enter_inline_temporaries(st_compiler *c, unsigned group, unsigned first_name)
{
    unsigned    i;

    if (c->dialect != ST_DIALECT_CLOSURES) {
        for (i = first_name; i < c->name_count; ++i) {
            emit(c, 115);               /*  push nil  */
            emit_store_temporary(c, i, 1);
        }
    }  else if (c->pass == 1) {
        long    v = find_vector(c, c->current_scope, group);

        if (v >= 0) {
            emit(c, 138);
            emit(c, (uint8_t) c->vectors[v].size);
            emit_store_temporary(c, c->vectors[v].slot, 1);
        }
        for (i = 0; i < c->decl_count; ++i) {
            if (c->decls[i].group != group || c->decls[i].remote)
                continue;
            emit(c, 115);               /*  push nil  */
            emit_store_temporary(c, c->decls[i].slot, 1);
        }
    }
    /*
     *  Nothing emitted before this is the last thing emitted any more.
     *  Same reason compile_closure clears them.
     */
    c->loop_nil_end = NO_LOOP_NIL;
    c->store_end    = NO_STORE;
}

/*
 *  Temporaries declared inside a block that is being inlined.
 *
 *  They have nowhere of their own to live: the whole point of inlining is
 *  that there is no BlockContext and no frame, so the statements run in the
 *  enclosing method's frame and the names are HOISTED into it.  That is
 *  what every Smalltalk that inlines these does.
 *
 *  Hoisting has to keep the LEXICAL extent, though, or the hoist becomes
 *  visible: the names must stop resolving at the closing bracket, so that
 *
 *      x ifTrue: [ | t | t := 1. y ifTrue: [ | t | t := 2 ]. ^t ]
 *
 *  answers 1, and so that two sibling blocks each declaring "t" get two
 *  variables rather than one shared by accident.  Saving and restoring the
 *  end of the visible name list is the whole of it -- in the Blue Book
 *  dialect the list IS names[], and in the closure dialect it is the
 *  declaration cursor.
 *
 *  A leading bar here is unambiguous.  A statement cannot begin with a
 *  binary selector, so "[ | ..." can only be a declaration -- unlike the
 *  bar after a block's arguments, which needs the speculative read.
 */
static void
compile_inline_block(st_compiler *c)
{
    unsigned    outer_names   = c->name_count;
    unsigned    outer_visible = c->decl_visible;
    unsigned    first_decl    = c->decl_seen;

    advance(c);                         /*  past [  */
    if (accept_empty_declaration(c)) {
        /*  `[|| ...]': nothing declared (Bugs10 COMP-4)  */
    }  else if (at(c, ST_TOK_BAR)) {
        /*
         *  Numbered as the parser meets them, like the real blocks, so the
         *  two passes agree on which group a name is in; rewind_to gives
         *  an abandoned attempt's number back for the same reason.
         */
        unsigned    group = ++c->inline_seen;

        advance(c);
        while (at(c, ST_TOK_IDENTIFIER)) {
            /*
             *  Checked against this block's own names only (from
             *  outer_names): shadowing an enclosing temporary from an
             *  inlined block is legal and Pharo source does it.
             */
            if (!add_name(c, LEX_text(&c->token), outer_names, 0))
                return;
            if (c->name_count > c->max_names)
                c->max_names = c->name_count;
            if (c->dialect == ST_DIALECT_CLOSURES)
                declare(c, c->token.text, 0, group);
            advance(c);
        }
        if (!accept_closing_bar(c)) {
            fail(c, "expected | after an inlined block's temporaries");
            return;
        }
        enter_inline_temporaries(c, group, outer_names);
    }
    compile_statements(c, 1);
    if (!accept(c, ST_TOK_RBRACKET))
        fail(c, "expected ] closing an inlined block");
    /*
     *  The names go out of scope; their frame slots stay reserved, because
     *  max_names is the high-water mark the frame is sized from.  In the
     *  Blue Book dialect the slots of the names this block declared, and of
     *  the real blocks inside it, are not handed out again either: a real
     *  block's arguments live in them, and a sibling block that reused one
     *  would overwrite it while the first was running (Bugs08 COMP-11; see
     *  name_hidden).
     */
    if (c->dialect == ST_DIALECT_CLOSURES) {
        c->name_count = outer_names;
    }  else  {
        unsigned    k;

        if (c->name_count > c->max_names)
            c->max_names = c->name_count;
        for (k = outer_names; k < c->name_count; ++k)
            c->name_hidden[k] = 1;
    }
    /*
     *  And the declarations it made are hidden for good (Bugs10 COMP-7).
     *  Putting decl_visible back hid them only until the next declaration
     *  -- a closure's argument, a closure's temporary, another inlined
     *  block's temporary -- which sets decl_visible to the end of the
     *  whole array again, in either pass, and so uncovered them: from
     *  there to the end of the method a temporary of this block that
     *  shadowed an outer name won find_decl's backward search over it.
     *  `| tz | tz := 0. true ifTrue: [| tz | tz := 1]. ^[:a | tz] value:
     *  9' answered 1, a later `tz := 5' wrote the dead slot, an instance
     *  variable shadowed this way was lost the same way, and when a
     *  closure captured the name the INNER temporary became the shared
     *  one, its vector made inside this block, so down the arm that did
     *  not run the method was refused mid-run, `an index past the
     *  shared-temporary vector'.  Both passes agreed on the wrong
     *  declaration, so nothing complained.
     *
     *  Every declaration from where this block began: its temporaries,
     *  and those of the real blocks inside it, which scope_within already
     *  rules out here.  Both passes hide the same ones at the same point,
     *  and declare() uncovers a declaration a rewound parse comes to
     *  again.  The Blue Book dialect does the same with name_hidden.
     */
    {
        unsigned    k;

        for (k = first_decl; k < c->decl_seen; ++k)
            c->decls[k].hidden = 1;
    }
    c->decl_visible = outer_visible;
}

/*
 *  cond ifTrue: [a] ifFalse: [b] and its relatives.  The receiver's code has
 *  already been emitted; what is left is to branch around one arm or the
 *  other.  An arm that is absent answers nil, which is what the message
 *  would have answered.
 */
static int
compile_inline_conditional(st_compiler *c, const char *first)
{
    int         jump_on_false;
    int         has_else = 0;
    unsigned    branch;
    unsigned    skip;
    char        second[64] = "";

    if (strcmp(first, "ifTrue:") == 0)
        jump_on_false = 1;
    else if (strcmp(first, "ifFalse:") == 0)
        jump_on_false = 0;
    else
        return 0;
    /*
     *  Whether the form can be inlined was settled BEFORE anything is
     *  emitted, by keyword_message_inlines.  A second arm that is not a
     *  literal block -- "ifTrue: [a] ifFalse: aBlock" -- makes the whole
     *  thing an ordinary send, and finding that out halfway through leaves
     *  a jump and an arm already emitted with nowhere to put them.
     */
    if (!at_inlinable_block(c))
        return 0;

    branch = emit_jump_placeholder(c,
                    jump_on_false ? JUMP_IF_FALSE : JUMP_IF_TRUE);
    compile_inline_block(c);

    /*  A second keyword makes it the two-armed form.  */
    if (at(c, ST_TOK_KEYWORD)) {
        snprintf(second, sizeof second, "%.63s", c->token.text);
        if ((jump_on_false && strcmp(second, "ifFalse:") == 0)
         || (!jump_on_false && strcmp(second, "ifTrue:") == 0)) {
            advance(c);
            has_else = 1;
        }
    }

    skip = emit_jump_placeholder(c, JUMP_ALWAYS);
    patch_jump(c, branch);
    if (has_else)
        compile_inline_block(c);
    else
        emit(c, 115);                   /*  the untaken arm answers nil  */
    patch_jump(c, skip);
    return 1;
}

/*
 *  a and: [b] is a conditional that answers a boolean rather than nil, so
 *  the untaken arm pushes the constant that short-circuited it.
 */
static int
compile_inline_and_or(st_compiler *c, const char *selector)
{
    int         is_and;
    unsigned    branch;
    unsigned    skip;

    if (strcmp(selector, "and:") == 0)
        is_and = 1;
    else if (strcmp(selector, "or:") == 0)
        is_and = 0;
    else
        return 0;
    if (!at_inlinable_block(c))
        return 0;

    /*  and: short-circuits when false; or: when true.  */
    branch = emit_jump_placeholder(c, is_and ? JUMP_IF_FALSE : JUMP_IF_TRUE);
    compile_inline_block(c);
    skip = emit_jump_placeholder(c, JUMP_ALWAYS);
    patch_jump(c, branch);
    emit(c, (uint8_t) (is_and ? 114 : 113));    /*  false, or true  */
    patch_jump(c, skip);
    return 1;
}

/*
 *  [cond] whileTrue: [body].
 *
 *  Unlike the conditionals, the receiver must NOT already have been emitted:
 *  its block is the loop's test and belongs at the top of the loop, to be
 *  re-executed each time round.  The caller therefore rewinds to before the
 *  receiver and calls this, which reads both blocks itself.
 */
static int
compile_inline_while(st_compiler *c)
{
    unsigned    loop_top;
    unsigned    exit_branch;
    int         while_true;
    char        selector[64];

    if (!at_inlinable_block(c))
        return 0;

    loop_top = c->out->length;
    compile_inline_block(c);            /*  the test  */

    if (!at(c, ST_TOK_KEYWORD) && !at(c, ST_TOK_IDENTIFIER))
        return 0;
    snprintf(selector, sizeof selector, "%.63s", c->token.text);
    if (strcmp(selector, "whileTrue:") == 0 || strcmp(selector, "whileTrue") == 0)
        while_true = 1;
    else if (strcmp(selector, "whileFalse:") == 0
          || strcmp(selector, "whileFalse") == 0)
        while_true = 0;
    else
        return 0;
    advance(c);

    /*  Leave when the test answers the opposite of what the loop wants.  */
    exit_branch = emit_jump_placeholder(c,
                        while_true ? JUMP_IF_FALSE : JUMP_IF_TRUE);

    if (selector[strlen(selector) - 1] == ':') {
        if (!at_inlinable_block(c))
            return 0;                   /*  an ordinary send after all  */
        compile_inline_block(c);
        emit(c, 135);                   /*  discard the body's value  */
    }
    emit_jump_back_to(c, loop_top);
    patch_jump(c, exit_branch);
    emit(c, 115);                       /*  a loop answers nil  */
    c->loop_nil_end = c->out->length;
    return 1;
}

/*
 *  Answers whether it emitted a send, which the caller needs: after any send
 *  the value on the stack is a result, not the original receiver, so it is no
 *  longer "super" for the message that follows.
 */
static int
compile_unary_sequence(st_compiler *c, int receiver_is_super)
{
    compiler_mark   receiver;
    int             sent = 0;

    while (at(c, ST_TOK_IDENTIFIER)) {
        char    selector[256];

        mark(c, &receiver);             /*  the code so far IS the receiver */
        snprintf(selector, sizeof selector, "%s", c->token.text);
        /*
         *  A unary selector beginning with an underscore is 1983's
         *  assignment arrow glued to the name after it.  The closure
         *  dialect's lexer reads `_maxAscii' as one identifier, because
         *  Pharo names can begin so, and the bootstrap reads the same text
         *  as Blue Book, where `_' is always the arrow: StrikeFont>>
         *  characterForm: stored maxAscii into ascii at bootstrap and sent
         *  #_maxAscii to an Integer the moment a Browser accepted its
         *  unchanged text, with nothing said until a character above
         *  maxAscii came along (Bugs6 COMP-8).  No Pharo selector begins
         *  with an underscore, so refusing the send loses nothing and says
         *  what happened.
         */
        if (c->dialect == ST_DIALECT_CLOSURES && selector[0] == '_') {
            fail(c, "'%s' is not a unary selector: an underscore followed "
                    "by a name is read as one name, so 1983's assignment "
                    "arrow needs a blank after it", selector);
            return sent;
        }
        {
            size_t  start = c->token.offset;

            advance(c);
            emit_send(c, selector, 0, receiver_is_super);
            note_source(c, start, c->last_end);
        }
        receiver_is_super = 0;
        sent = 1;
    }
    if (sent)
        c->receiver_mark = receiver;
    return sent;
}

/*
 *  Whether the primary about to be compiled is the bare pseudo-variable
 *  `super', so that the messages sent to it are super sends.
 *
 *  Asked of the TOKEN, before the primary is compiled, which is how the
 *  statement path in compile_expression has always asked it: compile_primary
 *  pushes the receiver either way and reports nothing about which word it
 *  read.  A parenthesised `(super bar)' is not super -- its own statement
 *  inside the parentheses makes the super send, and the result is an
 *  ordinary object.
 */
static int
at_super(st_compiler *c)
{
    return at(c, ST_TOK_IDENTIFIER) && strcmp(c->token.text, "super") == 0;
}

static int
compile_binary_sequence(st_compiler *c, int receiver_is_super)
{
    compiler_mark   receiver;
    int             binary_sent = 0;
    int             any_sent = 0;
    size_t          start;

    /*
     *  A binary message to super is a super send too.  This passed a hard
     *  zero, so "super >= aNumber" compiled to the ordinary one-byte send of
     *  >= -- to the receiver rather than to its superclass, which is the
     *  method that is running.  Float>>>= is exactly that, so comparing a
     *  Float with an Integer recursed until it ran out of bytecodes.  Unary
     *  and keyword sends to super were always right, which is why it took
     *  the 1983 library to find: our own kernel used neither.
     */
    /*
     *  Two answers are wanted here and they are not the same one.  The
     *  RETURN says whether anything at all was sent, because the caller uses
     *  it to decide that its own receiver is no longer super -- and a unary
     *  send is quite enough to make that so.  Reporting only binary sends
     *  compiled "super new compositionRectangle: ..." as a super send of the
     *  keyword message, which starts the lookup above the receiver's class
     *  and walks straight past the method it wanted.  The MARK, separately,
     *  belongs to the outermost send at THIS level, so it is only touched
     *  when a binary send actually happens.
     */
    if (compile_unary_sequence(c, receiver_is_super)) {
        receiver_is_super = 0;
        any_sent = 1;
    }
    while (at(c, ST_TOK_BINARY) || at(c, ST_TOK_BAR)) {
        char    selector[256];

        mark(c, &receiver);
        /*  A bar in operator position is the binary selector, not a
         *  temporaries separator; those only appear at the head of a
         *  method or block body.  */
        snprintf(selector, sizeof selector, "%s",
                 at(c, ST_TOK_BAR) ? "|" : c->token.text);
        start = c->token.offset;
        advance(c);
        /*
         *  The argument's own receiver may be super too: `x + super size'
         *  is a super send of size (Bugs08 KERNB-6; see
         *  compile_binary_expression).
         */
        {
            int     argument_is_super = at_super(c);

            compile_primary(c, NULL);
            compile_unary_sequence(c, argument_is_super);
        }
        emit_send(c, selector, 1, receiver_is_super);
        note_source(c, start, c->last_end);
        receiver_is_super = 0;
        binary_sent = 1;
        any_sent = 1;
    }
    if (binary_sent)
        c->receiver_mark = receiver;
    return any_sent;
}

/*
 *  A complete binary expression, primary included.  compile_binary_sequence
 *  continues from a receiver already on the stack, which is right for the
 *  receiver of a message but wrong for an argument -- an argument has to
 *  parse its own primary first.
 */
/*
 *  And an argument's primary can be super, which the hard zero here said it
 *  never was (Bugs08 KERNB-6).  The flag the statement path carries from
 *  its receiver into the messages after it was not carried into an
 *  argument at all, so in `x foo: super bar' the pseudo-variable pushed the
 *  receiver and bar was an ordinary send, looked up from the receiver's own
 *  class: `describe ^'derived from ', super describe' called itself until
 *  the stack ran out, and `^Array with: super who' answered the subclass's
 *  who.  Only an argument in parentheses compiled right, which is why
 *  nothing in the tree showed it.
 */
static void
compile_binary_expression(st_compiler *c)
{
    int     is_super = at_super(c);

    compile_primary(c, NULL);
    compile_binary_sequence(c, is_super);
}

static void
compile_keyword_message(st_compiler *c, int receiver_is_super)
{
    char            selector[256] = "";
    unsigned        argc = 0;
    compiler_mark   receiver;
    size_t          start;

    if (compile_binary_sequence(c, receiver_is_super))
        receiver_is_super = 0;
    if (!at(c, ST_TOK_KEYWORD))
        return;
    mark(c, &receiver);
    start = c->token.offset;

    /*
     *  The inlined forms, tried before building a send when the look-ahead
     *  has seen that the whole message is one of them; see
     *  keyword_message_inlines.  Each still rewinds if the shape is not the
     *  one it handles, and the ordinary keyword loop below picks it up.
     */
    if (!receiver_is_super && keyword_message_inlines(c)) {
        compiler_mark   here;
        char            first[64];

        snprintf(first, sizeof first, "%.63s", c->token.text);
        mark(c, &here);
        advance(c);
        /*
         *  The receiver mark is set as a send's is, so that a cascade can
         *  follow: it goes to the receiver of the conditional, which the
         *  cascade duplicates before the jump consumes it (Bugs08 COMP-2).
         *  It was left wherever it was, and `c ifTrue: [1] ifFalse: [2];
         *  yourself' was `unexpected token'.
         */
        if (compile_inline_conditional(c, first)
         || compile_inline_and_or(c, first)) {
            c->receiver_mark = receiver;
            return;
        }
        rewind_to(c, &here);
    }

    while (at(c, ST_TOK_KEYWORD)) {
        size_t  used = strlen(selector);

        /*
         *  Enough keyword parts to overflow this buffer would truncate the
         *  selector and send a DIFFERENT message, so it is refused instead.
         */
        if (used + c->token.text_length >= sizeof selector) {
            fail(c, "this selector is longer than the %u characters a "
                    "message may name", (unsigned) (sizeof selector - 1));
            return;
        }
        snprintf(selector + used, sizeof selector - used, "%s", c->token.text);
        advance(c);
        compile_binary_expression(c);
        ++argc;
    }
    emit_send(c, selector, argc, receiver_is_super);
    note_source(c, start, c->last_end);
    c->receiver_mark = receiver;
}

/*
 *  A cascade sends several messages to one receiver, evaluated once.
 *
 *      <receiver>
 *      dup ; <args> send msg1 ; pop
 *      dup ; <args> send msg2 ; pop
 *            <args> send msgN          "the last one consumes the receiver"
 *
 *  Whether a message needs the receiver kept is only known once the NEXT
 *  token has been read, by which point the message is compiled.  So each is
 *  compiled speculatively with the duplication in place, and the last one --
 *  the one no semicolon follows -- is rewound and compiled again without it.
 *
 *  The mark is taken after the receiver, not before: the receiver's code is
 *  correct and stays, and only the messages are reconsidered.
 */
/*
 *  to_super says the cascade's receiver is `super' itself, and then every
 *  part is a super send, as Pharo compiles it.  Each part used to be
 *  compiled as an ordinary send, so `^super foo; foo' sent the first foo to
 *  super only because it was compiled before the cascade was seen, and the
 *  second to self: answering the subclass's value with nothing said (Bugs5
 *  COMP-4).
 */
static void
compile_cascade(st_compiler *c, int to_super)
{
    compiler_mark   after_receiver = c->receiver_mark;

    if (!at(c, ST_TOK_SEMICOLON))
        return;

    /*  Redo the first message, this time keeping the receiver.  */
    rewind_to(c, &after_receiver);
    emit(c, 136);                       /*  duplicate the receiver  */
    compile_keyword_message(c, to_super);
    if (c->failed)
        return;

    while (at(c, ST_TOK_SEMICOLON)) {
        compiler_mark   before_message;

        advance(c);
        /*
         *  A message, and nothing else, follows a semicolon.  Nothing
         *  checked, so `3 + 4 ;' compiled as a cascade whose last part was
         *  empty and answered 3, and `3 + 4 ; ; - 1' answered 2 (Bugs5
         *  COMP-5); the 1983 Parser refuses both.
         */
        if (!at(c, ST_TOK_IDENTIFIER) && !at(c, ST_TOK_BINARY)
         && !at(c, ST_TOK_KEYWORD)) {
            fail(c, "a cascade needs a message after ';'");
            return;
        }
        emit(c, 135);                   /*  drop the previous answer  */
        mark(c, &before_message);
        emit(c, 136);
        compile_keyword_message(c, to_super);
        if (c->failed)
            return;
        if (!at(c, ST_TOK_SEMICOLON)) {
            /*  That was the last, so it should have consumed the receiver. */
            rewind_to(c, &before_message);
            compile_keyword_message(c, to_super);
            return;
        }
    }
}

static void compile_expression_body(st_compiler *c);

/*
 *  The depth guard around the whole expression grammar; see MAX_NESTING.
 *  Every recursion in this parser -- a parenthesis, a brace, a block's
 *  statements, an inlined conditional's arm, a keyword argument -- passes
 *  through here, so counting here bounds them all.  Bugs3 B2.
 */
static void
compile_expression(st_compiler *c)
{
    if (c->failed)
        return;
    if (c->depth >= MAX_NESTING) {
        fail(c, "expression nested too deeply; more than %d levels",
             MAX_NESTING);
        return;
    }
    ++c->depth;
    compile_expression_body(c);
    --c->depth;
}

static void
compile_expression_body(st_compiler *c)
{
    /*  An assignment is an identifier followed by the assignment arrow.  */
    if (at(c, ST_TOK_IDENTIFIER)) {
        st_token    look;

        LEX_peek(c->lx, &look);
        if (look.kind == ST_TOK_ASSIGN) {
            char        name[256];
            var_ref     v;
            unsigned    name_line = c->token.line;
            size_t      name_offset = c->token.offset;

            snprintf(name, sizeof name, "%s", c->token.text);
            advance(c);                 /*  past the name  */
            advance(c);                 /*  past :=        */
            compile_expression(c);
            /*
             *  Resolved as an ASSIGNMENT, which is what tells the closure
             *  analysis this name cannot be captured by value: two scopes
             *  that both see a store have to see each other's.
             */
            v = resolve_for(c, name, 1);
            switch (v.kind) {
            case VAR_TEMPORARY: emit_store_temporary(c, v.index, 0); break;
            case VAR_REMOTE:    emit_store_remote(c, v.index, v.vector, 0); break;
            case VAR_INSTANCE:  emit_store_receiver_variable(c, v.index, 0); break;
            case VAR_GLOBAL:    emit_store_literal_variable(c, v.association, 0); break;
            default:
                /*
                 *  Only a name that is UNDECLARED goes into `undeclared',
                 *  because the caller acts on that field: the image's
                 *  compileSource:for:noPattern:declaringUndeclared: puts
                 *  the name in Undeclared and compiles again.  `self',
                 *  `super', `thisContext', `nil', `true' and `false' are
                 *  not undeclared, they are unassignable, and copying them
                 *  here put `self' in Undeclared for the life of the image
                 *  every time somebody wrote `self := 5'.  Bugs3 B31.
                 */
                if (v.kind == VAR_NONE)
                    snprintf(c->out->undeclared, sizeof c->out->undeclared,
                             "%s", name);
                /*
                 *  Said as what it is, and where (Bugs5 GUI-2).  A name
                 *  nobody declared was `cannot assign to', which reads as
                 *  though the name were read-only, and the complaint was
                 *  placed at the token AFTER the right-hand side -- the
                 *  workspace put ` cannot assign to 'x'' after `3 + 4'.
                 *  `undeclared variable', as reading the name says, and at
                 *  the name.  A failure inside the right-hand side came
                 *  first and is the one reported; c->failed says so.
                 */
                if (!c->failed) {
                    fail(c, v.kind == VAR_NONE ? "undeclared variable '%s'"
                                               : "cannot assign to '%s'",
                         name);
                    c->out->error_line   = name_line;
                    c->out->error_offset = name_offset;
                }
                break;
            }
            return;
        }
    }
    {
        int             is_super = at(c, ST_TOK_IDENTIFIER)
                                && strcmp(c->token.text, "super") == 0;
        var_ref         v;
        compiler_mark   before_receiver;
        compiler_mark   after_receiver;

        /*
         *  Marked before anything is emitted.  whileTrue: needs its receiver
         *  block compiled as the loop's test rather than built as a block,
         *  and that is only known once the block has been read past.
         */
        mark(c, &before_receiver);
        /*
         *  A loop is inlined only when its whole shape says so; see
         *  loop_inlines.  An inlined unary loop goes on to the messages
         *  after it, sent to its value, as any receiver does: they were
         *  left standing, and `[...] whileTrue isNil' was `unexpected isNil
         *  after the end of the method' (Bugs08 COMP-2).
         */
        if (!(at_inlinable_block(c) && loop_inlines(c)
              && compile_inline_while(c))) {
            /*
             *  Not a loop, or one compile_inline_while gave up on: what
             *  the attempt emitted is given back, and the receiver is read
             *  the ordinary way.
             */
            rewind_to(c, &before_receiver);
            compile_primary(c, &v);
        }
        /*
         *  A cascade with no message at all before the semicolon is not
         *  legal -- refused below -- so the receiver mark only has to be
         *  sound when a message was sent, which is exactly when the message
         *  levels set it.
         */
        mark(c, &after_receiver);
        c->receiver_mark = after_receiver;
        compile_keyword_message(c, is_super);
        /*
         *  And a message before the first one: `3 ; + 4' had sent nothing
         *  to 3 and cascaded + 4 onto it, answering 7, and `self ; yourself'
         *  answered nil (Bugs5 COMP-5).  A message always emits a send, so
         *  nothing emitted since the receiver means there was none.
         */
        if (at(c, ST_TOK_SEMICOLON)
         && c->out->length == after_receiver.length) {
            fail(c, "a cascade needs a message before ';'");
            return;
        }
        /*
         *  The cascade goes to super only if its receiver is the bare
         *  `super': in `super foo bar; baz' it is the answer of `super foo',
         *  and the mark the message levels left says which.
         */
        compile_cascade(c, is_super
                        && c->receiver_mark.length == after_receiver.length);
    }
}

/*
 *  Drop the value of a statement nobody asked for.
 *
 *  Normally that is bytecode 135.  But when the statement was an inlined
 *  loop, the value being dropped is a nil this compiler pushed one byte ago
 *  for no other purpose, so the push is removed instead and no pop is
 *  emitted.  That is what LinkedList>>do: does in the 1983 image: the
 *  backward jump is followed immediately by returnSelf.
 *
 *  The test is positional, which is what makes it safe.  If the loop was
 *  nested inside a larger expression, something will have been emitted after
 *  the nil and the lengths will not match, so the push stays.  Deleting the
 *  byte cannot disturb a jump either: the only jump that targets it is the
 *  loop exit, and with nothing after it the same offset now lands on
 *  whatever follows -- which is precisely where the loop should exit to.
 */
static void
discard_statement_value(st_compiler *c)
{
    if (c->loop_nil_end == c->out->length && c->out->length > 0) {
        --c->out->length;
        c->loop_nil_end = NO_LOOP_NIL;
        return;
    }
    /*
     *  An assignment whose value nobody wanted: emit it again as the
     *  store-and-pop it should have been.  Same positional test as above,
     *  and cleared by patch_jump for the same reason -- a jump landing at
     *  the current end means these bytes are a target and must not move.
     */
    if (c->store_end == c->out->length && c->store_end != NO_STORE) {
        /*  store_at is a size_t and length is unsigned; a method's bytecodes
         *  do not approach 4 GB, so the cast is the narrowing said out loud
         *  rather than a bound being asserted.  MSVC C4267.  */
        c->out->length = (unsigned) c->store_at;
        c->store_end   = NO_STORE;
        switch (c->store_kind) {
        case STORE_TEMPORARY:
            emit_store_temporary(c, c->store_index, 1);
            break;
        case STORE_RECEIVER:
            emit_store_receiver_variable(c, c->store_index, 1);
            break;
        default:
            emit_store_literal_variable(c, c->store_association, 1);
            break;
        }
        return;
    }
    emit(c, 135);
}

/*
 *  Answers 1 when the sequence ended in an explicit return -- `^ expr' as
 *  its last statement -- and 0 otherwise.  The method's end needs to know,
 *  and it used to find out by looking at the last byte emitted: a 124 there
 *  was taken to be the return-stack-top of a `^'.  But the last byte is not
 *  always an opcode.  After a whileTrue: loop in statement position,
 *  discard_statement_value deletes the loop's push-nil and the method ends
 *  in the OPERAND of the backward jump, which is 124 whenever the distance
 *  back to the loop's top is 124 modulo 256 -- a body of 130, 386, 642 or
 *  898 bytes.  The method then got no returnSelf, ran off its bytecodes into
 *  the source-pointer trailer, and failed with "a literal index past the
 *  method's literal frame" (or, under the Blue Book, spun until the
 *  bytecode budget).  One method in 256 that ends in a loop.  Bugs6 COMP-1.
 *  Whether a return was compiled is a fact about the statements, so the
 *  statements report it; nothing is read back from the bytes.
 */
static int
compile_statements(st_compiler *c, int inside_block)
{
    int emitted = 0;

    for (;;) {
        if (c->failed)
            return 0;
        if (at(c, ST_TOK_END) || at(c, ST_TOK_RBRACKET))
            break;
        if (accept(c, ST_TOK_PERIOD))
            continue;

        if (at(c, ST_TOK_RETURN)) {
            size_t  start = c->token.offset;

            advance(c);
            compile_expression(c);
            emit(c, 124);               /*  return stack top from method  */
            note_source(c, start, c->last_end);
            emitted = 1;
            accept(c, ST_TOK_PERIOD);
            if (at(c, ST_TOK_END) || at(c, ST_TOK_RBRACKET))
                return 1;
            /*
             *  A return ends its statement sequence.  Anything after it
             *  can never run, and 1983 refuses it -- "Nothing more
             *  expected" in a method, "End of block expected" in a block
             *  -- where this compiler went on compiling dead code:
             *  `zzAfter2 ^ 1. self foo. 3' installed.  Bugs3 B31.
             */
            if (!c->failed)
                fail(c, "nothing more expected after a return");
            return 1;
        }
        compile_expression(c);
        emitted = 1;
        if (accept(c, ST_TOK_PERIOD)) {
            if (at(c, ST_TOK_END) || at(c, ST_TOK_RBRACKET)) {
                /*
                 *  A trailing period is a separator with nothing after it,
                 *  not an empty statement.  `[:x | x. ]' answers x, exactly
                 *  as `[:x | x]' does; discarding the value here made the
                 *  first of those answer nil, and the two forms are written
                 *  interchangeably -- Pharo's own tests have
                 *  `[:value | values add: value. ]' and expect the added
                 *  value back.  A method still drops it below, because a
                 *  method answers self.
                 */
                break;
            }
            discard_statement_value(c); /*  discard the statement's value  */
            emitted = 0;
            continue;
        }
        break;
    }
    /*
     *  What the last statement leaves behind is the one place a block and a
     *  method differ.  A block answers its last statement, so the value has
     *  to stay; a method answers self, so the value is dropped and the
     *  caller's returnSelf finds a clean stack.  An empty block still has to
     *  answer something.
     */
    if (!emitted) {
        if (inside_block)
            emit(c, 115);               /*  an empty block answers nil  */
    } else if (!inside_block) {
        discard_statement_value(c);     /*  a method answers self, not this */
    }
    return 0;
}

/*
 *  A super send reads the method class from the last literal, so it has to be
 *  the last literal.  It is appended here, after the body, and deliberately
 *  without going through literal_index: that would reuse an existing entry if
 *  the class had already been mentioned by name, and the whole requirement is
 *  positional.
 */
static int
needs_method_class(const st_compiler *c)
{
    /*
     *  A super send needs it to look up from.  So does any method with a
     *  header extension -- flag value 7, meaning a primitive or more than
     *  four arguments -- whether or not it uses super: Xerox's
     *  SmallInteger>>bitXor: and SmallInteger>>asFloat both carry it with no
     *  super send anywhere in them.  The extension then sits second to last
     *  and the class association last, which is the order the interpreter
     *  reads them in.
     */
    /*
     *  c->argument_count, not c->out->argument_count: the latter is copied
     *  across only after the body is compiled, which is after this runs.  It
     *  read zero, so a method with more than four arguments and no primitive
     *  lost its class literal -- and then COMPILE_method spliced the header
     *  extension in ahead of what it took to be that literal, shifting a real
     *  one down a place.  Every bytecode referring to it read the extension
     *  instead, which is a SmallInteger, so the send went out with a number
     *  for a selector.
     */
    return c->used_super
        || c->out->primitive != 0
        || c->argument_count > 4;
}

/*
 *  Put the method's pragmas in its literal frame, as an
 *  AdditionalMethodState, so the image can read them back.
 *
 *  Ahead of the class association, which has to stay last: a super send
 *  takes its lookup class from literal (count - 1) and would find this
 *  instead.
 */
static void
add_method_state_literal(st_compiler *c)
{
    literal_elements    entries;
    st_oop              pragmas;
    st_oop              state;
    unsigned            i;

    if (c->failed || c->pragma_count == 0 || !c->ctx->make_method_state)
        return;
    /*
     *  One Array per pragma, then the Array of them: each is held only
     *  here while the next is allocated, so they go through a rooted
     *  buffer like a literal array's elements do.  Bugs6 COMP-2.
     */
    elements_open(c, &entries);
    for (i = 0; i < c->pragma_count; ++i) {
        st_oop      parts[1 + MAX_PRAGMA_ARGS];
        unsigned    k;

        parts[0] = c->ctx->intern_symbol(c->pragmas[i].keyword, c->ctx->user);
        for (k = 0; k < c->pragmas[i].argc; ++k)
            parts[1 + k] = c->pragmas[i].args[k];
        if (!elements_add(&entries,
                          c->ctx->make_array(parts, 1 + c->pragmas[i].argc,
                                             c->ctx->user))) {
            fail(c, "out of memory building the method's pragmas");
            elements_close(c, &entries);
            return;
        }
    }
    pragmas = c->ctx->make_array(entries.elements, entries.count,
                                 c->ctx->user);
    /*
     *  The buffer stays open across this one allocation too: `pragmas' is
     *  in nothing the walk can see until the state holds it.
     */
    (void) elements_add(&entries, pragmas);
    state   = c->ctx->make_method_state(pragmas, c->ctx->user);
    elements_close(c, &entries);
    /*
     *  A profile with no AdditionalMethodState answers nil, and the method
     *  is compiled exactly as it was before pragmas were kept.
     */
    if (state == ST_NIL || state == ST_OOP_INVALID)
        return;
    literal_index(c, state);
}

static void
append_method_class_literal(st_compiler *c)
{
    if (c->failed || !needs_method_class(c))
        return;
    if (c->ctx->method_class_association == ST_OOP_INVALID) {
        fail(c, "this method needs its class as a literal, which the compile "
                "context does not supply");
        return;
    }
    if (c->out->literal_count >= ST_HEADER_LITERAL_MAX) {
        fail(c, "more than %u literals referenced; split this method",
             (unsigned) ST_HEADER_LITERAL_MAX);
        return;
    }
    c->out->literals[c->out->literal_count++] =
        c->ctx->method_class_association;
}

/*
 *  How deep the working stack gets.
 *
 *  A context has room for its temporaries and its stack together, and the
 *  method header says whether the small size or the large one is wanted.
 *  This decided that on the temporary count alone, which is only half the
 *  question: a method with two temporaries and a deeply nested expression
 *  overflows a small context and writes past the end of it.  BrowserView
 *  class>>openOn: is one -- a cascade of six keyword messages, each with a
 *  Rectangle built inline -- and it corrupted the heap rather than failing.
 *
 *  The depth is measured by walking the finished bytecodes and applying each
 *  one's effect on the stack.  Doing it afterwards rather than while emitting
 *  keeps the arithmetic in one place, where it can be read against Chapter 28
 *  instead of being spread over every emit site.
 *
 *  The walk follows the jumps.  It used to ignore them, on the premise
 *  that the compiler only generates branches whose arms leave the stack
 *  at the same depth, so a straight walk gives the true maximum -- and
 *  the premise is the wrong way round: because the arms leave the stack
 *  at the same depth, walking them one after the other counts the first
 *  arm's value and then the second's on top of it.  `x := c ifTrue: [1]
 *  ifFalse: [2]' is push c, jumpFalse L1, push 1, jump L2, L1: push 2,
 *  L2: popInto x, and the straight walk left the statement one higher
 *  than it began -- every inlined ifTrue:, ifFalse:, and: and or: left a
 *  phantom slot that nothing took back.  A method of 256 statements `a
 *  isNil ifTrue: [a := 1].', whose real depth is 2, was refused as
 *  needing 258 frame slots, and a method of n of them got a context of
 *  about n slots at every call (Bugs10 COMP-3; Bugs3 B29 had fixed the
 *  other half, the stores counted as pushes).  So the depth at each jump
 *  is carried to its target, the code after an unconditional jump or a
 *  return is entered at the depth some jump brought to it, and only code
 *  that no jump reaches goes on from where the walk was, which keeps the
 *  answer an upper bound wherever this reading of the flow is not the
 *  whole story.
 *
 *  Block bodies are walked too, and that is not obvious enough to leave
 *  unsaid.  A closure's body is emitted inside its home method's bytecodes
 *  and jumped over at run time, so it looks like somebody else's problem --
 *  and this walk used to skip it, on the stated grounds that a block's
 *  depth belongs to the block's own frame.  It does not: ST_closure_as_context
 *  sizes a block activation from the HOME METHOD'S header, because that
 *  header is the only frame size there is.  One number covers both, so it
 *  has to be the larger.
 *
 *  DateAndTime>>translateTo: is the method that proved it: a body of two
 *  sends around a block that sends year:month:day:hour:minute:second:
 *  nanoSecond:offset: with six of the nine arguments computed inline.  The
 *  method needed a frame of 3 and the block needed 19, the header said 3,
 *  and the block activation overflowed the context it was given.
 */
static unsigned
max_stack_depth_range(const st_compiled_code *code, unsigned from, unsigned to)
{
    int         depth = 0;
    int         highest = 0;
    unsigned    i;
    /*
     *  arriving[k]: one more than the deepest stack a jump brings to
     *  from + k, or 0 for none.  Without the memory for it the walk is
     *  the straight one it used to be, which over-counts and is safe.
     */
    int        *arriving = to > from
                         ? (int *) calloc((size_t) (to - from), sizeof (int))
                         : NULL;
    int         reachable = 1;

    for (i = from; i < to; ++i) {
        uint8_t     b = code->bytecodes[i];
        int         effect = 0;
        int         ends = 0;           /*  no fall-through after this  */
        long        target = -1;        /*  where a jump goes  */

        if (arriving && arriving[i - from]) {
            int there = arriving[i - from] - 1;

            if (!reachable || there > depth)
                depth = there;
            reachable = 1;
        }
        if (b >= 96 && b <= 111) {
            /*
             *  Pop and store into receiver variable or temporary 0..7.
             *  Tested FIRST, because 96..111 sit inside the 0..119 range
             *  the next branch takes for pushes, and this test used to
             *  come after it -- dead code, so every short assignment in
             *  statement position counted +1 instead of -1.  A method of
             *  125 assignments was refused as needing 503 frame slots when
             *  its real depth was 2, and every context in the system was
             *  two slots larger per assignment than it needed.  Bugs3 B29.
             */
            effect = -1;
        }  else if (b <= 119) {
            /*  0..119 are otherwise all pushes: receiver variables,
             *  temporaries, literals, and the constants self, true, false,
             *  nil, -1, 0, 1 and 2.  */
            effect = 1;
        }  else if (b <= 124) {
            effect = 0;                 /*  returns end the walk anyway  */
            ends   = 1;
        }  else if (b == 125) {
            effect = 0;                 /*  return from block            */
            ends   = 1;
        }  else if (b == 128) {
            ++i;                        /*  extended push                */
            effect = 1;
        }  else if (b == 129) {
            ++i;                        /*  extended store, keeps it     */
            effect = 0;
        }  else if (b == 130) {
            ++i;                        /*  extended pop and store       */
            effect = -1;
        }  else if (b == 131 || b == 133) {
            uint8_t desc = code->bytecodes[++i];

            effect = -(int) (desc >> 5); /*  send: argc off, result on   */
        }  else if (b == 132 || b == 134) {
            uint8_t argc = code->bytecodes[++i];

            ++i;
            effect = -(int) argc;
        }  else if (b == 135) {
            effect = -1;                /*  pop                          */
        }  else if (b == 136) {
            effect = 1;                 /*  duplicate                    */
        }  else if (b == 137) {
            effect = 1;                 /*  push active context          */
        }  else if (b == 138) {
            /*
             *  Push New Array.  The operand's top bit says the elements
             *  come off the stack, in which case n go away and the array
             *  arrives; otherwise nothing is consumed.
             */
            uint8_t size = code->bytecodes[++i];

            effect = (size & 128) ? 1 - (int) (size & 127) : 1;
        }  else if (b == 140) {
            i += 2;                     /*  push remote temp             */
            effect = 1;
        }  else if (b == 141) {
            i += 2;                     /*  store remote temp, keeps it  */
            effect = 0;
        }  else if (b == 142) {
            i += 2;                     /*  pop and store remote temp    */
            effect = -1;
        }  else if (b == 143) {
            /*
             *  Push Closure Copy.  The copied values are popped and the
             *  closure is pushed; the body is skipped rather than walked,
             *  because its depth belongs to its own frame and not to this
             *  one.
             */
            uint8_t     counts     = code->bytecodes[i + 1];
            unsigned    block_size = (unsigned) code->bytecodes[i + 2] * 256
                                   + code->bytecodes[i + 3];
            unsigned    body       = i + 4;
            unsigned    end        = body + block_size;
            /*
             *  The block's frame holds its arguments, its copied values and
             *  its own working stack, and shares the home method's size.
             */
            int         need;

            if (end > code->length)
                end = code->length;
            need = (int) (counts & 15) + (int) (counts >> 4)
                 + (int) max_stack_depth_range(code, body, end);
            if (need > highest)
                highest = need;
            effect = 1 - (int) (counts >> 4);
            i += 3 + block_size;
        }  else if (b >= 144 && b <= 175) {
            /*
             *  Blue Book offsets, from the instruction after the jump:
             *  144-151 jump 1-8, 152-159 pop and jump on false 1-8,
             *  160-167 jump (b - 164) * 256 + the next byte, 168-171 and
             *  172-175 pop and jump on true and on false (b & 3) * 256 +
             *  the next byte.
             */
            if (b < 152)
                target = (long) i + 1 + (b - 143);
            else if (b < 160)
                target = (long) i + 1 + (b - 151);
            else if (b < 168)
                target = (long) i + 2
                       + ((long) b - 164) * 256 + code->bytecodes[i + 1];
            else
                target = (long) i + 2
                       + (long) (b & 3) * 256 + code->bytecodes[i + 1];
            if (b >= 160)
                ++i;                    /*  long jumps carry a byte      */
            /*  A conditional jump pops its condition.  */
            effect = (b >= 152 && b <= 159) ? -1
                   : ((b >= 168 && b <= 175) ? -1 : 0);
            ends   = b < 152 || (b >= 160 && b < 168);
        }  else if (b >= 176) {
            /*  Arithmetic and special selectors: one argument except the
             *  unary ones, which take none.  */
            static const int special_args[16] = {
                1, 2, 0, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 0
            };

            effect = (b < 192) ? -1
                   : ((b < 208) ? -special_args[b - 192]
                                : -(int) ((b - 208) / 16));
        }
        depth += effect;
        if (depth > highest)
            highest = depth;
        if (depth < 0)
            depth = 0;
        /*
         *  A forward jump within the range carries its depth to its
         *  target; a backward one is a loop's, whose head the walk has
         *  already been through at the depth the fall-through gave it.
         */
        if (arriving && target > (long) i && target < (long) to
         && arriving[target - from] < depth + 1)
            arriving[target - from] = depth + 1;
        if (ends)
            reachable = 0;
    }
    free(arriving);
    return (unsigned) highest;
}

static unsigned
max_stack_depth(const st_compiled_code *code)
{
    return max_stack_depth_range(code, 0, code->length);
}

/*  ----------  The method pattern  ----------  */

static void
compile_pattern(st_compiler *c)
{
    if (at(c, ST_TOK_IDENTIFIER)) {
        snprintf(c->out->selector, sizeof c->out->selector, "%s",
                 c->token.text);
        /*
         *  Said before the advance, because the advance is what reads the
         *  first token of the body -- and `-1000' there is a negative
         *  literal, not a binary send to the selector just parsed.  See
         *  LEX_begin_statement.
         */
        LEX_begin_statement(c->lx);
        advance(c);
        return;
    }
    if (at(c, ST_TOK_BINARY) || at(c, ST_TOK_BAR)) {
        /*
         *  A vertical bar is a binary selector as well as the separator for
         *  temporaries.  Only the parser can tell them apart, and here we
         *  are plainly at a method pattern.
         */
        snprintf(c->out->selector, sizeof c->out->selector, "%s",
                 at(c, ST_TOK_BAR) ? "|" : c->token.text);
        advance(c);
        if (!at(c, ST_TOK_IDENTIFIER)) {
            fail(c, "expected an argument name");
            return;
        }
        if (!add_name(c, LEX_text(&c->token), 0, 1))
            return;
        if (c->dialect == ST_DIALECT_CLOSURES)
            declare(c, c->token.text, 1, 0);
        ++c->argument_count;
        LEX_begin_statement(c->lx);
        advance(c);
        return;
    }
    if (at(c, ST_TOK_KEYWORD)) {
        c->out->selector[0] = '\0';
        while (at(c, ST_TOK_KEYWORD)) {
            size_t  used = strlen(c->out->selector);

            if (used + c->token.text_length >= sizeof c->out->selector) {
                fail(c, "this selector is longer than the %u characters a "
                        "method may name",
                     (unsigned) (sizeof c->out->selector - 1));
                return;
            }
            snprintf(c->out->selector + used,
                     sizeof c->out->selector - used, "%s", c->token.text);
            advance(c);
            if (!at(c, ST_TOK_IDENTIFIER)) {
                fail(c, "expected an argument name");
                return;
            }
            if (!add_name(c, LEX_text(&c->token), 0, 1))
                return;
            /*
             *  A method's arguments are names in scope zero exactly as its
             *  temporaries are.  Missing them here was invisible in every
             *  doIt, because a doIt takes none -- so the first thing to
             *  notice was a class-side method answering "nil metres".
             */
            if (c->dialect == ST_DIALECT_CLOSURES)
                declare(c, c->token.text, 1, 0);
            ++c->argument_count;
            /*
             *  The header extension holds the argument count in five bits,
             *  and `& 31' at build time turned a 32-keyword method into one
             *  with numArgs 0 -- installed, and a segfault waiting in
             *  perform:withArguments:.  Bugs3 B24.
             */
            if (c->argument_count > MAX_METHOD_ARGS) {
                fail(c, "a method may have at most %d arguments; the "
                        "header holds five bits for the count",
                     MAX_METHOD_ARGS);
                return;
            }
            /*
             *  Harmless when another keyword follows -- that token is a
             *  keyword whatever the minus rule thinks -- and necessary when
             *  the body does.
             */
            LEX_begin_statement(c->lx);
            advance(c);
        }
        return;
    }
    fail(c, "expected a method pattern");
}

/*
 *  The selector a method's source declares, without compiling it.
 *
 *  Flattening a trait needs to know whether the using class already defines
 *  the selector BEFORE it compiles the trait's version, because the class's
 *  own method wins and compiling to find out would have installed it.
 *
 *  It runs the real pattern parser over the real lexer rather than a second
 *  little scanner, so a comment before the pattern, a keyword message split
 *  over lines and a selector like "|" are read exactly as the compiler
 *  reads them -- there is no second grammar here to drift out of step.
 */
int
COMPILE_selector_of(const char *source, char *out, size_t out_len)
{
    st_compiler         c;
    st_compiled_code    code;

    memset(&c, 0, sizeof c);
    memset(&code, 0, sizeof code);
    c.out     = &code;
    c.dialect = ST_DIALECT_BLUE_BOOK;   /*  the pattern is dialect-free  */
    c.lx      = LEX_open(source);
    if (!c.lx)
        return -1;
    LEX_set_dialect(c.lx, c.dialect);
    advance(&c);
    compile_pattern(&c);
    LEX_close(c.lx);
    if (c.failed || !code.selector[0])
        return -1;
    snprintf(out, out_len, "%s", code.selector);
    return 0;
}

int
COMPILE_to_bytecodes(const char *source, const st_compile_context *ctx,
                     st_compiled_code *out)
{
    return COMPILE_to_bytecodes_n(source, strlen(source), ctx, out);
}

/*
 *  ----------  A compile in flight is a root  ----------
 *
 *  What a compile holds in C and nothing else does: the literal frame it
 *  is filling (out->literals), the literal-array buffers it has open, the
 *  pragma arguments it parsed before the body, and -- once the parser is
 *  done and the CompiledMethod is being allocated -- the finished frame
 *  waiting to be stored into it.  Every one of those is an object the
 *  collector would free, because the collector rebuilds every count from
 *  the root walk and a C array is not in the walk (doc/CONCURRENCY.md,
 *  "Roots are the walk, not the count").  A collection runs whenever an
 *  allocation asks for one, and a compile allocates on every literal: the
 *  bootstrap of one method with a 150,000-string literal collected
 *  mid-compile and came out with `'s106605'' as the array's first element,
 *  and under -serve a compile of more than the 256 literals the old guard
 *  Array held was freed under it by another worker's allocation.  Bugs6
 *  COMP-2.
 *
 *  So each compile links one of these onto the running interpreter's
 *  st_vm.compile_roots for as long as it holds anything, and the root walk
 *  (interp.c provide_roots) visits the chain of every interpreter through
 *  COMPILE_visit_roots.  Thread-local and lock-free for the same reason the
 *  active context is: only this thread writes the chain, and the walk reads
 *  it at a safepoint with this thread parked, or from this thread itself.
 *  It is a chain rather than one pointer because a compile can nest --
 *  COMPILE_method_n holds the finished frame while COMPILE_to_bytecodes_n
 *  held the parser's -- and nothing is lost if the same frame is visited
 *  twice.
 */
struct st_compile_roots {
    struct st_compile_roots    *outer;      /*  the compile this nests in  */
    const st_compiler          *compiler;   /*  while the parser runs  */
    const st_compiled_code     *code;       /*  while the method is built  */
};

static void
roots_enter(struct st_compile_roots *r)
{
    r->compiler = NULL;
    r->code     = NULL;
    r->outer    = st_vm.compile_roots;
    st_vm.compile_roots = r;
}

static void
roots_leave(struct st_compile_roots *r)
{
    st_vm.compile_roots = r->outer;
}

static void
visit_literal_frame(const st_compiled_code *code, void (*visit)(st_oop))
{
    unsigned    i;

    for (i = 0; i < code->literal_count && i < 256; ++i)
        visit(code->literals[i]);
}

void
COMPILE_visit_roots(const struct st_compile_roots *chain,
                    void (*visit)(st_oop object))
{
    for (; chain; chain = chain->outer) {
        const st_compiler          *c = chain->compiler;
        const literal_elements     *e;
        unsigned                    i;
        unsigned                    k;

        if (chain->code)
            visit_literal_frame(chain->code, visit);
        if (!c)
            continue;
        if (c->out)
            visit_literal_frame(c->out, visit);
        for (e = c->open_elements; e; e = e->outer) {
            for (i = 0; i < e->count; ++i)
                visit(e->elements[i]);
        }
        for (i = 0; i < c->pragma_count && i < MAX_PRAGMAS; ++i) {
            for (k = 0; k < c->pragmas[i].argc && k < MAX_PRAGMA_ARGS; ++k)
                visit(c->pragmas[i].args[k]);
        }
    }
}

static int to_bytecodes(st_compiler *c, const char *source, size_t length,
                        const st_compile_context *ctx, st_compiled_code *out);

int
COMPILE_to_bytecodes_n(const char *source, size_t length,
                       const st_compile_context *ctx, st_compiled_code *out)
{
    st_compiler             c;
    struct st_compile_roots roots;
    int                     status;

    roots_enter(&roots);
    roots.compiler = &c;
    status = to_bytecodes(&c, source, length, ctx, out);
    roots_leave(&roots);
    return status;
}

/*
 *  The parser proper.  Its several exits all return through the wrapper
 *  above, which owns the compiler state the root chain points at and is
 *  what takes the compile off the chain.
 */
static int
to_bytecodes(st_compiler *c, const char *source, size_t length,
             const st_compile_context *ctx, st_compiled_code *out)
{
    int         pass;
    int         returned = 0;   /*  did the body end in an explicit `^'?  */

    memset(out, 0, sizeof *out);
    memset(c, 0, sizeof *c);
    c->ctx     = ctx;
    c->out     = out;
    c->dialect = ctx->dialect;

    /*
     *  The Blue Book dialect runs once.  The closure dialect runs the same
     *  parser twice: numCopied, which names are shared, and every frame's
     *  index map are whole-method facts, and all three are needed before the
     *  first byte of the first block can be emitted.
     *
     *  Twice through the parser rather than an AST because the set of blocks
     *  that are real blocks -- as opposed to the bodies of inlined
     *  conditionals and loops -- is decided by this parser, with two
     *  rewind-and-retry sites in it.  An independent analysis would have to
     *  re-derive those decisions and agree with them forever; the same
     *  parser agrees by construction.
     */
    for (pass = 0; pass <= (c->dialect == ST_DIALECT_CLOSURES); ++pass) {
        c->pass          = pass;
        c->loop_nil_end  = NO_LOOP_NIL;
        c->store_end     = NO_STORE;
        c->max_names     = 0;
        c->name_count    = 0;
        c->argument_count = 0;
        c->used_super    = 0;
        c->failed        = 0;
        c->block_seen    = 0;
        c->inline_seen   = 0;
        c->current_scope = 0;
        c->pragma_count  = 0;
        c->primitives_read = 0;
        c->depth         = 0;
        out->length        = 0;
        out->literal_count = 0;
        out->error[0]      = '\0';
        out->source_map[0] = '\0';
        c->map_used        = 0;
        c->map_full        = 0;
        c->last_end        = 0;
        c->decl_visible = 0;
        c->decl_seen    = 0;
        if (pass == 0) {
            c->decl_count   = 0;
            c->need_count   = 0;
            c->vector_count = 0;
            c->scope_count  = 1;
            memset(&c->scopes[0], 0, sizeof c->scopes[0]);
        }

        c->lx = LEX_open_n(source, length);
        if (c->lx)
            LEX_set_dialect(c->lx, c->dialect);
        if (!c->lx) {
            snprintf(out->error, sizeof out->error, "out of memory");
            return -1;
        }
        if (ctx->no_pattern) {
            /*
             *  A doIt.  LEX_begin_statement before the first advance rather
             *  than after a pattern, because here the first token IS the
             *  first token of the body -- and `-4 foo' begins with a
             *  negative literal, which the lexer decides from what came
             *  before and there is nothing before it.
             */
            snprintf(c->out->selector, sizeof c->out->selector, "DoIt");
            LEX_begin_statement(c->lx);
            advance(c);
        }  else  {
            advance(c);
            compile_pattern(c);
        }

        /*
         *  Temporaries and pragmas, in either order and any number of
         *  times.
         *
         *  The Blue Book puts the temporaries first and has one pragma.
         *  Pharo writes the pragma first at least as often, and a reader
         *  that insists on one order rejects perfectly ordinary source for
         *  a reason that is about nothing.  Looping over both until neither
         *  matches accepts every arrangement and costs a few lines.
         */
        for (;;) {
            int progress = 0;

            if (accept_empty_declaration(c)) {
                progress = 1;           /*  `foo || ^1' (Bugs10 COMP-4)  */
            }  else if (at(c, ST_TOK_BAR)) {
                advance(c);
                while (at(c, ST_TOK_IDENTIFIER)) {
                    /*
                     *  From 0: a temporary that repeats an ARGUMENT's name
                     *  is a duplicate too, `foo: a | a |'.
                     */
                    if (!add_name(c, LEX_text(&c->token), 0, 0))
                        break;
                    if (c->dialect == ST_DIALECT_CLOSURES)
                        declare(c, c->token.text, 0, 0);
                    advance(c);
                }
                if (!accept_closing_bar(c))
                    fail(c, "expected | after temporaries");
                progress = 1;
            }
            /*
             *  A pragma is read speculatively, because '<' is also an
             *  ordinary binary selector and a method may begin with one --
             *  "x < 3 ifTrue: [...]" as the first statement of a method
             *  with no temporaries.  A parse that does not reach a closing
             *  '>' rewinds and the statement compiler gets the token back.
             */
            while (!c->failed && at(c, ST_TOK_BINARY)
                && strcmp(c->token.text, "<") == 0) {
                compiler_mark   before_pragma;

                mark(c, &before_pragma);
                if (!parse_pragma(c)) {
                    if (c->failed)
                        break;
                    rewind_to(c, &before_pragma);
                    goto done_prelude;
                }
                progress = 1;
            }
            if (!progress || c->failed)
                break;
        }
    done_prelude:

        /*
         *  The method's own frame, laid out once its names are known.  Its
         *  prologue builds the vector if any block shares a variable with
         *  it, and moves any shared argument into it.
         */
        if (c->dialect == ST_DIALECT_CLOSURES && pass == 1) {
            long        own = find_vector(c, 0, 0);
            unsigned    i;

            if (own >= 0) {
                emit(c, 138);
                emit(c, (uint8_t) c->vectors[own].size);
                emit_store_temporary(c, c->vectors[own].slot, 1);
            }
            for (i = 0; i < c->decl_count; ++i) {
                unsigned    k;
                unsigned    position = 0;

                if (c->decls[i].scope != 0 || !c->decls[i].is_argument
                 || !c->decls[i].remote)
                    continue;
                for (k = 0; k < i; ++k) {
                    if (c->decls[k].scope == 0 && c->decls[k].is_argument)
                        ++position;
                }
                emit_push_temporary(c, position);
                emit_store_remote(c, c->decls[i].slot,
                                  c->vectors[own].slot, 1);
            }
        }

        returned = compile_statements(c, ctx->no_pattern);

        /*
         *  And nothing may be left over.
         *
         *  compile_statements stops at anything it cannot continue with,
         *  and a method body is the whole text -- so a token still standing
         *  there is a mistake in the source, not the end of a method.  It
         *  used to be discarded in silence: `self foo: (1/2) max: 0.25)
         *  equals: (1/2)' compiled, as `self foo:max:', with the stray
         *  parenthesis and everything after it dropped.  A typo that
         *  compiles into a DIFFERENT message is the worst shape this can
         *  take, and the chunk reader already refused it -- only the Tonel
         *  and doit paths did not.
         */
        if (!c->failed && !at(c, ST_TOK_END))
            fail(c, "unexpected %s after the end of the method",
                 c->token.text[0] ? c->token.text : "token");

        /*
         *  A method with no explicit return answers the receiver, which the
         *  one-byte "return self" bytecode does directly.  A doIt answers
         *  its last statement, which compile_statements has left on the
         *  stack, so it returns the stack top instead.
         *
         *  Whether the body already returned is what compile_statements
         *  answered, not what the last byte looks like: that byte is a jump
         *  operand when the body ends in a loop, and an operand of 124 is
         *  not a return.  Bugs6 COMP-1; the account is on compile_statements.
         */
        if (!c->failed && !returned)
            emit(c, ctx->no_pattern ? 124 : 120);
        add_method_state_literal(c);
        append_method_class_literal(c);
        LEX_close(c->lx);

        if (c->failed)
            return -1;
        if (pass == 0)
            plan_frames(c);
        if (c->failed)
            return -1;
    }

    out->argument_count  = c->argument_count;
    if (c->dialect == ST_DIALECT_CLOSURES)
        describe_frames(c, out->frame_names);
    if (c->map_full)
        out->source_map[0] = '\0';     /*  none, rather than one with holes  */
    if (c->dialect == ST_DIALECT_CLOSURES) {
        /*
         *  The method's frame holds its arguments, whatever it copied (it
         *  copies nothing -- it is the outermost scope), its vector and its
         *  local temporaries.  A shared name is in the vector rather than a
         *  slot, so it is not counted twice.
         */
        out->temporary_count = c->scopes[0].frame_size;
    }  else  {
        if (c->name_count > c->max_names)
            c->max_names = c->name_count;
        out->temporary_count = c->max_names;
    }
    /*
     *  The header keeps the temporary count in five bits, and the
     *  interpreter starts the stack pointer from it.  build_header used to
     *  write `temps & 31', so a method of 32 temporaries claimed 0 and its
     *  stack began ON its first temporary: `t32 := 32. ^Array with: t1
     *  with: t2' answered (Array Array ...), the class the expression had
     *  pushed.  1983's MethodNode refuses "Too many temporary variables"
     *  at the same number, and counts the same things -- in the Blue Book
     *  dialect every block's names share the frame, and in the closure
     *  dialect the frame is the method's own arguments, vector and
     *  temporaries.  Bugs3 B22.
     */
    if (out->temporary_count > MAX_HEADER_TEMPS) {
        fail(c, "this method needs %u argument and temporary slots; the "
                 "method header holds at most %u",
             out->temporary_count, (unsigned) MAX_HEADER_TEMPS);
        return -1;
    }
    /*
     *  Temporaries and stack share the frame, so both count.  Twelve slots
     *  is what a small context has past its fixed fields; anything more
     *  needs the large one.
     */
    out->needs_large_context =
        (out->temporary_count + max_stack_depth(out) > 12);
    /*
     *  And the exact size, so the context can be made to fit.
     *
     *  max_stack_depth is an upper bound rather than the depth actually
     *  reached -- 47 methods of the 1983 library exceed 32 by it and have
     *  always run -- so this over-allocates a little for those.  Slots are
     *  cheap; writing past the end of the object is not.
     */
    {
        unsigned    need = out->temporary_count + max_stack_depth(out);

        if (need > ST_HEADER_FRAME_MAX) {
            fail(c, "method needs %u frame slots and the format holds %u",
                 need, (unsigned) ST_HEADER_FRAME_MAX);
            need = ST_HEADER_FRAME_MAX;
        }
        out->frame_slots = need;
    }

    return c->failed ? -1 : 0;
}

/*  ----------  Building the CompiledMethod  ----------  */

/*
 *  The method header is a SmallInteger whose fields the interpreter reads
 *  with Blue Book bit numbering, so the shifts here are the mirror image of
 *  the accessors in interp.h:
 *
 *      flag value      bits 0..2   ->  (p >> 13) & 7
 *      temp count      bits 3..7   ->  (p >>  8) & 31
 *      large context   bit  8      ->  (p >>  7) & 1
 *      literal count   bits 9..14  ->  (p >>  1) & 63
 *
 *  Flag 7 means a header extension follows in the next-to-last literal,
 *  carrying the argument count and the primitive index.  Anything with a
 *  primitive needs it; so does a method of more than four arguments.
 */
static st_oop
build_header(unsigned flag, unsigned temps, unsigned large, unsigned literals,
             unsigned frame)
{
    uint64_t    bits = 0;

    /*
     *  The exact frame, in bits the Blue Book never used.  See
     *  ST_header_frame_size in interp.h for why this exists; in short, the
     *  small/large bit could only say 12 or 32, and a method needing more
     *  than 32 silently corrupted the heap.
     */
    bits |= (uint64_t) (frame & 0xFF) << 16;
    bits |= (uint64_t) (flag & 7) << 13;
    bits |= (uint64_t) (temps & 31) << 8;
    bits |= (uint64_t) (large & 1) << 7;
    bits |= (uint64_t) (literals & 63) << 1;
    bits |= 1;                          /*  the SmallInteger tag  */
    return (st_oop) bits;
}

int
COMPILE_method(const char *source, const st_compile_context *ctx,
               st_compile_result *out)
{
    return COMPILE_method_n(source, strlen(source), ctx, out);
}

int
COMPILE_method_n(const char *source, size_t length,
                 const st_compile_context *ctx, st_compile_result *out)
{
    st_compiled_code    code;
    st_oop              method;
    unsigned            literals;
    unsigned            flag;
    unsigned            i;
    unsigned            byte_start;
    unsigned            total_bytes;
    struct st_compile_roots roots;

    memset(out, 0, sizeof *out);
    if (COMPILE_to_bytecodes_n(source, length, ctx, &code) != 0) {
        snprintf(out->error, sizeof out->error, "%s", code.error);
        out->error_line   = code.error_line;
        out->error_offset = code.error_offset;
        snprintf(out->undeclared, sizeof out->undeclared, "%s",
                 code.undeclared);
        out->method       = ST_OOP_INVALID;
        return -1;
    }
    snprintf(out->selector, sizeof out->selector, "%s", code.selector);
    memcpy(out->frame_names, code.frame_names, sizeof out->frame_names);
    memcpy(out->source_map, code.source_map, sizeof out->source_map);
    out->argument_count  = code.argument_count;
    out->temporary_count = code.temporary_count;
    out->primitive       = code.primitive;

    literals = code.literal_count;
    if (!code.primitive_encodable)
        code.primitive = 0;             /*  kept in out->primitive below  */
    if (code.primitive != 0 || code.argument_count > 4) {
        flag = 7;
        ++literals;                     /*  room for the header extension  */
    }  else  {
        flag = code.argument_count;
    }
    /*
     *  The backstop for that ++.
     *
     *  literal_index refuses past ST_HEADER_LITERAL_MAX, so the body cannot
     *  overrun the field on its own; the header extension is added here,
     *  after compilation, and can take a method that was exactly at the
     *  ceiling one past it.  Masking it away is what made this class of bug
     *  silent, so it is an error instead.
     */
    if (literals > ST_HEADER_LITERAL_MAX) {
        snprintf(out->error, sizeof out->error,
                 "more than %u literals referenced: %u, and the header "
                 "extension this method needs is one of them; split it",
                 (unsigned) ST_HEADER_LITERAL_MAX, literals);
        out->error_line   = 0;
        out->error_offset = 0;
        out->method       = ST_OOP_INVALID;
        return -1;
    }

    /*
     *  A CompiledMethod is a byte object whose leading words are the header
     *  and the literal frame.  The object memory stores those words at the
     *  same addresses either way, so the layout is identical in both builds.
     */
    byte_start  = (literals + 1) * (unsigned) sizeof(st_oop);
    /*
     *  Three bytes past the bytecodes: the source pointer.
     *
     *  Chapter 27 keeps it in the method's trailer -- the last three bytes
     *  hold a position into the sources, and the top two bits of the last
     *  say which file.  Zero means "no source", which is what these are
     *  until something fills them in.  The interpreter never reads them
     *  because it stops at a return long before.
     */
    total_bytes = byte_start + code.length + 3;

    /*
     *  The frame is held in `code' alone until it is stored below, and
     *  this allocation can run a collection: on the chain for the span.
     *  Bugs6 COMP-2.
     */
    roots_enter(&roots);
    roots.code = &code;
    method = OM_instantiate_bytes(ST_CLASS_COMPILED_METHOD, total_bytes);
    if (!OM_is_object(method)) {
        roots_leave(&roots);
        snprintf(out->error, sizeof out->error, "out of memory");
        out->method = ST_OOP_INVALID;
        return -1;
    }
    OM_store_pointer(0, method,
                     build_header(flag, code.temporary_count,
                                  code.needs_large_context, literals,
                                  code.frame_slots));
    if (flag == 7) {
        /*
         *  The frame is [ ...the method's own literals, extension, class ].
         *
         *  The extension is the next-to-last literal: argument count in bits
         *  2..6, primitive index in bits 7..14, in Blue Book numbering.  The
         *  compiler has already made the class association the last of its
         *  literals, so the extension is spliced in ahead of it -- writing it
         *  at the end instead simply overwrites the class, which costs
         *  nothing until a super send goes looking for it and finds a Symbol.
         */
        uint64_t    extension = 1;
        unsigned    n = code.literal_count;

        extension |= (uint64_t) (code.argument_count & 31) << 9;
        extension |= (uint64_t) (code.primitive & 255) << 1;

        for (i = 0; i + 1 < n; ++i)
            OM_store_pointer(1 + i, method, code.literals[i]);
        OM_store_pointer(n, method, (st_oop) extension);
        if (n > 0)
            OM_store_pointer(n + 1, method, code.literals[n - 1]);
    }  else  {
        for (i = 0; i < code.literal_count; ++i)
            OM_store_pointer(1 + i, method, code.literals[i]);
    }
    for (i = 0; i < code.length; ++i)
        OM_store_byte(byte_start + i, method, code.bytecodes[i]);
    roots_leave(&roots);            /*  the method holds its frame now  */

    out->method = method;
    return 0;
}
