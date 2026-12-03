/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Reading source files, in both formats.
 *
 *  These drive SRC_read with a recording sink rather than through a
 *  bootstrap, so they need no object memory and run under either build.
 *  What they are for is the property Phase C is gated on: the same class
 *  written as a 1983 chunk file and as a Pharo Tonel file has to arrive as
 *  the same events, because that is what makes the two formats produce the
 *  same image.
 *
 *  The bracket cases matter more than they look.  A method body ends at the
 *  ']' balancing its '[', and a scanner that miscounts one inside a string,
 *  a comment, a character literal or a literal array does not report an
 *  error -- it silently swallows the next method.  So each of those is a
 *  test rather than a comment.
 */

#include "st_test.h"

#include "source.h"
#include "profile.h"
#include "doctest.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*  ----------  A sink that records  ----------  */

#define MAX_EVENTS  64

typedef struct {
    char        class_name[128];
    int         class_side;
    char        category[128];
    char        source[2048];
    st_source_lines lines;
} rec_method;

typedef struct {
    char        name[128];
    char        superclass[128];
    char        category[128];
    char        ivars[512];
    char        class_ivars[512];
    char        cvars[512];
    int         indexable, bytes, words, weak, ephemeron, is_trait;
    char        unsupported[64];
    char        traits[128];
} rec_class;

typedef struct {
    rec_class   classes[MAX_EVENTS];
    unsigned    class_count;
    rec_method  methods[MAX_EVENTS];
    unsigned    method_count;
    unsigned    comments;
    unsigned    diagnostics;
    char        last_diagnostic[256];
} recorder;

static void
join(const st_names *l, char *out, size_t out_len)
{
    unsigned    i;

    out[0] = '\0';
    for (i = 0; l && i < l->count; ++i) {
        if (i)
            strncat(out, " ", out_len - strlen(out) - 1);
        strncat(out, l->items[i], out_len - strlen(out) - 1);
    }
}

static int
rec_class_def(const st_source_class_def *def, void *user)
{
    recorder   *r = (recorder *) user;
    rec_class  *c;

    if (r->class_count >= MAX_EVENTS)
        return 1;
    c = &r->classes[r->class_count++];
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", def->name ? def->name : "");
    snprintf(c->superclass, sizeof c->superclass, "%s",
             def->superclass ? def->superclass : "");
    snprintf(c->category, sizeof c->category, "%s",
             def->category ? def->category : "");
    join(def->ivars, c->ivars, sizeof c->ivars);
    join(def->class_ivars, c->class_ivars, sizeof c->class_ivars);
    join(def->cvars, c->cvars, sizeof c->cvars);
    c->indexable = def->indexable;
    c->bytes     = def->bytes;
    c->words     = def->words;
    c->weak      = def->weak;
    c->ephemeron = def->ephemeron;
    snprintf(c->unsupported, sizeof c->unsupported, "%s",
             def->unsupported_shape ? def->unsupported_shape : "");
    snprintf(c->traits, sizeof c->traits, "%s",
             def->traits ? def->traits : "");
    c->is_trait = def->is_trait;
    return 1;
}

static int
rec_class_side_def(const char *name, const st_names *ivars, void *user)
{
    recorder   *r = (recorder *) user;
    unsigned    i;

    /*  The chunk format states these separately; Tonel folds them in.  */
    for (i = 0; i < r->class_count; ++i) {
        if (strcmp(r->classes[i].name, name) == 0) {
            join(ivars, r->classes[i].class_ivars,
                 sizeof r->classes[i].class_ivars);
            return 1;
        }
    }
    return 1;
}

static int
rec_comment(const char *class_name, int class_side, const char *text,
            void *user)
{
    recorder   *r = (recorder *) user;

    (void) class_name;
    (void) class_side;
    (void) text;
    ++r->comments;
    return 1;
}

static int
rec_method_event(const char *class_name, int class_side, const char *category,
                 const char *source, const char *file,
                 const st_source_lines *lines, void *user)
{
    recorder   *r = (recorder *) user;
    rec_method *m;

    (void) file;
    if (r->method_count >= MAX_EVENTS)
        return 1;
    m = &r->methods[r->method_count++];
    memset(m, 0, sizeof *m);
    snprintf(m->class_name, sizeof m->class_name, "%s", class_name);
    m->class_side = class_side;
    snprintf(m->category, sizeof m->category, "%s", category ? category : "");
    snprintf(m->source, sizeof m->source, "%s", source);
    m->lines = *lines;
    return 1;
}

static void
rec_diagnostic(const char *file, unsigned line, const char *message,
               void *user)
{
    recorder   *r = (recorder *) user;

    (void) file;
    (void) line;
    ++r->diagnostics;
    snprintf(r->last_diagnostic, sizeof r->last_diagnostic, "%s", message);
}

static const st_source_sink recording_sink = {
    rec_class_def, rec_class_side_def, rec_comment, rec_method_event,
    rec_diagnostic
};

/*  ----------  Reading a string as a file  ----------  */

static int
read_text(const char *name, const char *text, recorder *out, char *error,
          size_t error_len)
{
    char    path[512];
    FILE   *f;
    int     ok;

    snprintf(path, sizeof path, "%s/%ld-tonel-%s",
             st_test_dir(), st_test_pid(), name);
    f = fopen(path, "wb");
    if (!f) {
        printf("  cannot write %s\n", path);
        return 0;
    }
    fwrite(text, 1, strlen(text), f);
    fclose(f);

    memset(out, 0, sizeof *out);
    ok = SRC_read(path, &recording_sink, out, error, error_len);
    remove(path);
    return ok;
}

/*  Collapse a method's source so the two formats can be compared.  */
static void
squeeze(const char *in, char *out, size_t out_len)
{
    size_t  n = 0;
    int     was_space = 1;

    for (; *in && n + 1 < out_len; ++in) {
        int is_space = (*in == ' ' || *in == '\t' || *in == '\r'
                     || *in == '\n');

        if (is_space) {
            if (!was_space)
                out[n++] = ' ';
        }  else  {
            out[n++] = *in;
        }
        was_space = is_space;
    }
    while (n > 0 && out[n - 1] == ' ')
        --n;
    out[n] = '\0';
}

/*  ----------  The tests  ----------  */

static const char *const tonel_twin =
"\"A class comment.\"\n"
"Class {\n"
"\t#name : 'Twin',\n"
"\t#superclass : 'Object',\n"
"\t#instVars : [ 'left', 'right' ],\n"
"\t#classVars : [ 'Tally' ],\n"
"\t#classInstVars : [ 'made' ],\n"
"\t#category : 'Probe-Core'\n"
"}\n"
"\n"
"{ #category : 'accessing' }\n"
"Twin >> left [\n"
"\t^left\n"
"]\n"
"\n"
"{ #category : 'accessing' }\n"
"Twin >> left: a right: b [\n"
"\tleft := a.\n"
"\tright := b\n"
"]\n"
"\n"
"{ #category : 'instance creation' }\n"
"Twin class >> withLeft: a right: b [\n"
"\t^self new left: a right: b; yourself\n"
"]\n";

static const char *const chunk_twin =
"Object subclass: #Twin\n"
"  instanceVariableNames: 'left right'\n"
"  classVariableNames: 'Tally'\n"
"  poolDictionaries: ''\n"
"  category: 'Probe-Core'!\n"
"\n"
"Twin class\n"
"  instanceVariableNames: 'made'!\n"
"\n"
"!Twin methodsFor: 'accessing'!\n"
"left\n"
"\t^left!\n"
"left: a right: b\n"
"\tleft := a.\n"
"\tright := b! !\n"
"\n"
"!Twin class methodsFor: 'instance creation'!\n"
"withLeft: a right: b\n"
"\t^self new left: a right: b; yourself! !\n";

static void
test_tonel_reads_a_class(void)
{
    recorder    r;
    char        error[512] = "";

    CHECK(read_text("twin.class.st", tonel_twin, &r, error, sizeof error));
    if (error[0])
        printf("  error: %s\n", error);

    CHECK_EQ_INT((int) r.class_count, 1);
    if (r.class_count != 1)
        return;
    CHECK_EQ_STR(r.classes[0].name, "Twin");
    CHECK_EQ_STR(r.classes[0].superclass, "Object");
    CHECK_EQ_STR(r.classes[0].category, "Probe-Core");
    CHECK_EQ_STR(r.classes[0].ivars, "left right");
    CHECK_EQ_STR(r.classes[0].cvars, "Tally");
    CHECK_EQ_STR(r.classes[0].class_ivars, "made");
    CHECK_EQ_INT(r.classes[0].indexable, 0);
    CHECK_EQ_INT((int) r.comments, 1);

    CHECK_EQ_INT((int) r.method_count, 3);
    if (r.method_count != 3)
        return;
    CHECK_EQ_STR(r.methods[0].class_name, "Twin");
    CHECK_EQ_INT(r.methods[0].class_side, 0);
    CHECK_EQ_STR(r.methods[0].category, "accessing");
    CHECK_EQ_INT(r.methods[2].class_side, 1);
    CHECK_EQ_STR(r.methods[2].category, "instance creation");
}

/*
 *  The property the phase is gated on.  Both formats describe one class;
 *  both must arrive as the same events, down to the method source once
 *  layout is normalised away.
 */
static void
test_the_two_formats_agree(void)
{
    recorder    tonel;
    recorder    chunk;
    char        error[512] = "";
    unsigned    i;

    CHECK(read_text("twin.class.st", tonel_twin, &tonel, error, sizeof error));
    CHECK(read_text("twin.stClass", chunk_twin, &chunk, error, sizeof error));

    CHECK_EQ_INT((int) tonel.class_count, (int) chunk.class_count);
    CHECK_EQ_INT((int) tonel.method_count, (int) chunk.method_count);
    if (tonel.class_count != chunk.class_count
     || tonel.method_count != chunk.method_count)
        return;

    CHECK_EQ_STR(tonel.classes[0].name,        chunk.classes[0].name);
    CHECK_EQ_STR(tonel.classes[0].superclass,  chunk.classes[0].superclass);
    CHECK_EQ_STR(tonel.classes[0].category,    chunk.classes[0].category);
    CHECK_EQ_STR(tonel.classes[0].ivars,       chunk.classes[0].ivars);
    CHECK_EQ_STR(tonel.classes[0].cvars,       chunk.classes[0].cvars);
    CHECK_EQ_STR(tonel.classes[0].class_ivars, chunk.classes[0].class_ivars);

    for (i = 0; i < tonel.method_count; ++i) {
        char    a[2048];
        char    b[2048];

        CHECK_EQ_STR(tonel.methods[i].class_name, chunk.methods[i].class_name);
        CHECK_EQ_INT(tonel.methods[i].class_side, chunk.methods[i].class_side);
        CHECK_EQ_STR(tonel.methods[i].category,   chunk.methods[i].category);
        squeeze(tonel.methods[i].source, a, sizeof a);
        squeeze(chunk.methods[i].source, b, sizeof b);
        CHECK_EQ_STR(a, b);
    }
}

/*
 *  Brackets the body scanner must not count.  A mistake here is silent: the
 *  method simply eats the one after it, so the count is the assertion.
 */
static void
test_brackets_that_are_not_brackets(void)
{
    static const char *const source =
    "Class { #name : 'B', #superclass : 'Object', #category : 'P' }\n"
    "B >> inAString [ ^'a ] string [ here' ]\n"
    "B >> inAComment [ \"a ] comment [ here\" ^1 ]\n"
    "B >> asACharacter [ ^$] ]\n"
    "B >> openAsACharacter [ ^$[ ]\n"
    "B >> inALiteralArray [ ^#($[ $] 'x ] y' #z) ]\n"
    "B >> aByteArray [ ^#[1 2 3] ]\n"
    "B >> nested [ ^[[1] value] value ]\n"
    "B >> doubledQuoteInAString [ ^'it''s ] fine' ]\n"
    "B >> last [ ^42 ]\n";
    recorder    r;
    char        error[512] = "";

    CHECK(read_text("brackets.class.st", source, &r, error, sizeof error));
    if (error[0])
        printf("  error: %s\n", error);
    /*  Nine methods, and the last one proves nothing was swallowed.  */
    CHECK_EQ_INT((int) r.method_count, 9);
    if (r.method_count == 9)
        CHECK_EQ_STR(r.methods[8].class_name, "B");
}

/*
 *  An extension defines no class and names one defined elsewhere, which is
 *  what a package needs and what the chunk format cannot say.
 */
static void
test_an_extension_defines_no_class(void)
{
    static const char *const source =
    "Extension { #name : 'Object' }\n"
    "\n"
    "{ #category : '*Probe-Core' }\n"
    "Object >> probeMe [ ^self ]\n"
    "\n"
    "{ #category : '*Probe-Core' }\n"
    "Object class >> probeClass [ ^self ]\n";
    recorder    r;
    char        error[512] = "";

    CHECK(read_text("ext.extension.st", source, &r, error, sizeof error));
    CHECK_EQ_INT((int) r.class_count, 0);
    CHECK_EQ_INT((int) r.method_count, 2);
    if (r.method_count == 2) {
        CHECK_EQ_STR(r.methods[0].class_name, "Object");
        CHECK_EQ_INT(r.methods[1].class_side, 1);
        /*  The leading * is kept: it is what says the method is on loan.  */
        CHECK_EQ_STR(r.methods[0].category, "*Probe-Core");
    }
}

/*
 *  Shapes this object memory cannot build are named rather than mis-built.
 *  Loading an immediate class as an ordinary one would succeed and then
 *  behave differently, which is worse than refusing.
 */
static void
test_shapes_we_cannot_build_are_reported(void)
{
    recorder    r;
    char        error[512] = "";

    CHECK(read_text("imm.class.st",
        "Class { #name : 'I', #superclass : 'Object', #type : 'immediate' }\n",
        &r, error, sizeof error));
    CHECK_EQ_INT((int) r.class_count, 1);
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported, "an immediate class");

    /*
     *  Weak is built now rather than refused: indexed, with the collector
     *  not following the indexed part.
     */
    CHECK(read_text("weak.class.st",
        "Class { #name : 'W', #superclass : 'Object', #type : 'weak' }\n",
        &r, error, sizeof error));
    if (r.class_count) {
        CHECK_EQ_STR(r.classes[0].unsupported, "");
        CHECK_EQ_INT(r.classes[0].indexable, 1);
        CHECK_EQ_INT(r.classes[0].weak, 1);
    }

    /*
     *  An ephemeron is built now too, and is not a weak object with another
     *  name: its first field is a key, and the whole object -- key included
     *  -- is strong exactly as long as that key is reachable some other
     *  way.  Deciding that needs the marker to reach a fixed point rather
     *  than run once, which was read for a long time as needing a different
     *  collector and is in fact a loop around the same one.
     *
     *  Nothing indexed is implied, which is what separates it from weak
     *  above: Pharo's WeakKeyAssociation has three named fields and no
     *  indexed part at all.
     */
    CHECK(read_text("eph.class.st",
        "Class { #name : 'E', #superclass : 'Object', #type : 'ephemeron' }\n",
        &r, error, sizeof error));
    if (r.class_count) {
        CHECK_EQ_STR(r.classes[0].unsupported, "");
        CHECK_EQ_INT(r.classes[0].ephemeron, 1);
        CHECK_EQ_INT(r.classes[0].indexable, 0);
        CHECK_EQ_INT(r.classes[0].weak, 0);
    }

    /*  The shapes we CAN build map onto the Blue Book subclass forms.  */
    CHECK(read_text("var.class.st",
        "Class { #name : 'V', #superclass : 'Object', #type : 'variable' }\n",
        &r, error, sizeof error));
    if (r.class_count) {
        CHECK_EQ_INT(r.classes[0].indexable, 1);
        CHECK_EQ_INT(r.classes[0].bytes, 0);
        CHECK_EQ_STR(r.classes[0].unsupported, "");
    }
    CHECK(read_text("bytes.class.st",
        "Class { #name : 'Y', #superclass : 'Object', #type : 'bytes' }\n",
        &r, error, sizeof error));
    if (r.class_count) {
        CHECK_EQ_INT(r.classes[0].indexable, 1);
        CHECK_EQ_INT(r.classes[0].bytes, 1);
    }

    /*
     *  #slots is Tonel v3's spelling of #instVars, and for a PLAIN slot the
     *  two say the same thing.
     */
    CHECK(read_text("slots.class.st",
        "Class { #name : 'S', #superclass : 'Object', "
        "#slots : [ 'a', 'b' ] }\n", &r, error, sizeof error));
    if (r.class_count) {
        CHECK_EQ_STR(r.classes[0].ivars, "a b");
        CHECK_EQ_STR(r.classes[0].unsupported, "");
    }

    /*
     *  A slot with a KIND is a metamodel feature this system does not have,
     *  where reading and writing the variable go through the slot object.
     *  It is refused by the name of the kind -- and it is worth reading the
     *  "=>" at all, because a header the reader cannot parse says nothing
     *  useful about why it was rejected.
     */
    CHECK(read_text("kinded.class.st",
        "Class { #name : 'K', #superclass : 'Object', "
        "#slots : [ 'a', #b => WeakSlot ] }\n", &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported, "a slot of kind WeakSlot");

    /*
     *  An immediate has no object header: the value IS the pointer.  There
     *  is one tag bit here and SmallInteger has it, so a new immediate
     *  class cannot be made -- but the two Pharo declares immediate are
     *  already immediate here by other means, so its own declarations load.
     */
    CHECK(read_text("imm-small.class.st",
        "Class { #name : 'SmallInteger', #superclass : 'Integer', "
        "#type : 'immediate' }\n", &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported, "");
    CHECK(read_text("imm-char.class.st",
        "Class { #name : 'Character', #superclass : 'Magnitude', "
        "#type : 'immediate' }\n", &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported, "");
    CHECK(read_text("imm-other.class.st",
        "Class { #name : 'Mine', #superclass : 'Object', "
        "#type : 'immediate' }\n", &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported, "an immediate class");

    /*
     *  A trait arrives as a definition like any other, flagged -- it has no
     *  superclass and defines no instances, and its methods follow it as
     *  ordinary method events naming it.  What the sink does with that is
     *  the sink's business; the reader's job is to say so.
     */
    CHECK(read_text("t.trait.st",
        "Trait { #name : 'TFoo', #category : 'P' }\n"
        "TFoo >> hello [ ^1 ]\n"
        "TFoo class >> greeting [ ^2 ]\n", &r, error, sizeof error));
    CHECK_EQ_INT((int) r.class_count, 1);
    if (r.class_count) {
        CHECK_EQ_INT(r.classes[0].is_trait, 1);
        CHECK_EQ_STR(r.classes[0].name, "TFoo");
        CHECK_EQ_STR(r.classes[0].unsupported, "");
    }
    CHECK_EQ_INT((int) r.method_count, 2);
    if (r.method_count == 2) {
        CHECK_EQ_STR(r.methods[0].class_name, "TFoo");
        CHECK_EQ_INT(r.methods[0].class_side, 0);
        CHECK_EQ_INT(r.methods[1].class_side, 1);
    }

    /*
     *  A trait with state would have to add a field to every class that
     *  takes it, so it is refused rather than loaded without its variable.
     */
    CHECK(read_text("tstate.trait.st",
        "Trait { #name : 'TState', #instVars : [ 'count' ] }\n",
        &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported,
                     "a trait with instance variables");

    /*
     *  #classTraits is written mechanically beside #traits and says nothing
     *  the other does not, because a trait here carries its class-side
     *  methods with it.  The companion form is accepted and dropped...
     */
    CHECK(read_text("uses.class.st",
        "Class { #name : 'U', #superclass : 'Object', "
        "#traits : 'TA + TB', #classTraits : 'TA classTrait + TB classTrait' }\n",
        &r, error, sizeof error));
    if (r.class_count) {
        CHECK_EQ_STR(r.classes[0].traits, "TA + TB");
        CHECK_EQ_STR(r.classes[0].unsupported, "");
    }
    /*  ...and anything else is a statement that would be silently lost.  */
    CHECK(read_text("own.class.st",
        "Class { #name : 'V', #superclass : 'Object', "
        "#traits : 'TA', #classTraits : 'TB classTrait' }\n",
        &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].unsupported, "a #classTraits of its own");
}

/*
 *  Tonel v1 spells names as symbols and v3 as strings, and v3 splits the
 *  category into a package and a tag.  Both have to read.
 */
static void
test_both_tonel_spellings(void)
{
    recorder    r;
    char        error[512] = "";

    CHECK(read_text("v1.class.st",
        "Class { #name : #Old, #superclass : #Object, "
        "#instVars : [ #a, #b ], #category : #'Some-Where' }\n",
        &r, error, sizeof error));
    CHECK_EQ_INT((int) r.class_count, 1);
    if (r.class_count) {
        CHECK_EQ_STR(r.classes[0].name, "Old");
        CHECK_EQ_STR(r.classes[0].superclass, "Object");
        CHECK_EQ_STR(r.classes[0].ivars, "a b");
        CHECK_EQ_STR(r.classes[0].category, "Some-Where");
    }

    /*  No #category, only #package: the package answers for it.  */
    CHECK(read_text("v3.class.st",
        "Class { #name : 'New', #superclass : 'Object', "
        "#package : 'Pack-Age', #tag : 'Tag' }\n",
        &r, error, sizeof error));
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].category, "Pack-Age");
}

/*
 *  A UTF-8 byte-order mark in front of the file is not a type word.
 *
 *  Three bytes that Windows editors and some exports put first; the type
 *  word was read from the first byte, found no letters, and the file was
 *  "not a Tonel file" -- with the bootstrap stopping on it (Bugs3 B63).
 *  Before a comment too, since a file that begins with its class comment
 *  has the mark in front of the quote.
 */
static void
test_a_byte_order_mark_is_skipped(void)
{
    recorder    r;
    char        error[512] = "";

    /*  Two literals: a hex escape swallows every hex digit after it, and
     *  the C of "Class" is one, so "\xBFClass" is not the byte wanted.  */
    CHECK(read_text("bom.class.st",
        "\xEF\xBB\xBF" "Class { #name : 'M', #superclass : 'Object' }\n"
        "M >> one [ ^1 ]\n", &r, error, sizeof error));
    if (error[0])
        printf("  error: %s\n", error);
    CHECK_EQ_INT((int) r.class_count, 1);
    if (r.class_count)
        CHECK_EQ_STR(r.classes[0].name, "M");
    CHECK_EQ_INT((int) r.method_count, 1);

    CHECK(read_text("bom-comment.class.st",
        "\xEF\xBB\xBF" "\"A comment first.\"\n"
        "Class { #name : 'N', #superclass : 'Object' }\n", &r, error,
        sizeof error));
    CHECK_EQ_INT((int) r.class_count, 1);
    CHECK_EQ_INT((int) r.comments, 1);
}

static void
test_a_package_file_defines_nothing(void)
{
    recorder    r;
    char        error[512] = "";

    CHECK(read_text("package.st", "Package { #name : 'Probe-Core' }\n",
                    &r, error, sizeof error));
    CHECK_EQ_INT((int) r.class_count, 0);
    CHECK_EQ_INT((int) r.method_count, 0);
}

static void
test_the_format_is_chosen_by_suffix(void)
{
    CHECK_EQ_STR(SRC_format_of("a/b/Foo.class.st"), "tonel");
    CHECK_EQ_STR(SRC_format_of("a/b/Foo.extension.st"), "tonel");
    CHECK_EQ_STR(SRC_format_of("a/b/TFoo.trait.st"), "tonel");
    CHECK_EQ_STR(SRC_format_of("a/b/package.st"), "tonel");
    CHECK_EQ_STR(SRC_format_of("a/b/Foo.stClass"), "chunk");
    CHECK_EQ_STR(SRC_format_of("kernel/Kernel.st"), "chunk");
}

/*
 *  Profiles: which files make an image.
 *
 *  Run from the top of the tree, so the profiles and the library are where
 *  the repository puts them; skipped rather than failed otherwise.
 */
static void
test_profiles(void)
{
    st_names    files;
    char        error[512] = "";
    int        *dialects = NULL;
    unsigned    bluebook_count;
    unsigned    i;
    int         saw_probe = 0;
    int         saw_sources = 0;

    if (!PROFILE_expand("profiles/bluebook.profile", &files, NULL, error,
                        sizeof error)) {
        printf("  skipped profiles: %s\n", error);
        return;
    }
    /*  The 1983 manifest, entry for entry.  */
    CHECK(files.count > 200);
    bluebook_count = files.count;
    for (i = 0; i < files.count; ++i) {
        if (strncmp(files.items[i], "sources/", 8) == 0
         || strstr(files.items[i], "/sources/"))
            saw_sources = 1;
    }
    CHECK(saw_sources);
    SRC_names_free(&files);

    /*  st2026 requires bluebook and adds the lib package on top.  */
    CHECK(PROFILE_expand("profiles/st2026.profile", &files, &dialects, error,
                         sizeof error));
    CHECK(files.count > bluebook_count);
    for (i = 0; i < files.count; ++i) {
        if (strstr(files.items[i], "lib/Probe/"))
            saw_probe = 1;
    }
    CHECK(saw_probe);
    /*
     *  A required profile's files come first, which is what "requires"
     *  has to mean if a package is to extend what it sits on.
     */
    CHECK(strstr(files.items[0], "sources/") != NULL);
    /*
     *  And the dialect follows the profile that named the file: the 1983
     *  library required from bluebook.profile stays Blue Book, and lib/,
     *  which st2026.profile names itself, is closures.  One image, two
     *  languages, which is what on:do: needs -- it takes blocks that have
     *  to be real closures.
     */
    if (dialects) {
        for (i = 0; i < files.count; ++i) {
            if (strstr(files.items[i], "sources/"))
                CHECK_EQ_INT(dialects[i], ST_DIALECT_BLUE_BOOK);
            if (strstr(files.items[i], "lib/"))
                CHECK_EQ_INT(dialects[i], ST_DIALECT_CLOSURES);
        }
    }
    free(dialects);
    /*  And a directory is taken in sorted order, so a build repeats.  */
    for (i = 1; i < files.count; ++i) {
        if (strstr(files.items[i - 1], "lib/Probe/")
         && strstr(files.items[i], "lib/Probe/"))
            CHECK(strcmp(files.items[i - 1], files.items[i]) < 0);
    }
    SRC_names_free(&files);
}

/*
 *  Bugs07 COMP-5: where a method's lines are in its file.
 *
 *  Tonel allows line ends between the class name, `>>', the pattern and
 *  the `['.  The reader handed its sink the class name's line alone, and
 *  the sinks assumed `Foo >> bar [' on that one line, so a `[' on a line
 *  of its own, a blank line before it, or a class name on a line above
 *  `class >>' named every compile error and every doctest a line early per
 *  line skipped.  Now the reader says where the pattern starts, which
 *  source line the body begins on and which file line that is, and
 *  SRC_file_line turns any source line into the file's.
 */
static int
write_text(const char *name, const char *text, char *path, size_t path_len)
{
    FILE   *f;

    snprintf(path, path_len, "%s/%ld-tonel-%s",
             st_test_dir(), st_test_pid(), name);
    f = fopen(path, "wb");
    if (!f) {
        printf("  cannot write %s\n", path);
        return 0;
    }
    fwrite(text, 1, strlen(text), f);
    fclose(f);
    return 1;
}

static void
test_bugs7f_comp(void)
{
    static const char header[] =
        "Class {\n\t#name : 'LnA',\n\t#superclass : 'Object',\n"
        "\t#category : 'Ln'\n}\n\n";                /*  lines 1-6  */
    char        text[2048];
    char        path[512];
    char        error[512] = "";
    recorder    r;
    st_doctest_list examples;
    unsigned    i;

    /*
     *  Five layouts, one method each, in this order (file lines):
     *    8  LnA >> allman      9  [            10  ^1
     *   14  LnA >> blank      15  (blank)      16  [       17  ^2
     *   21  LnA               22  class >> own [           23  ^3
     *   27  LnA >> wrap: a    28  with: b [    29  ^a
     *   33  LnA >> same [ ^1 ]                 -- Pharo's own layout
     */
    snprintf(text, sizeof text, "%s"
        "{ #category : 'x' }\nLnA >> allman\n[\n\t^1\n]\n\n"
        "{ #category : 'x' }\nLnA >> blank\n\n[\n\t^2\n]\n\n"
        "{ #category : 'x' }\nLnA\n  class >> own [\n\t^3\n]\n\n"
        "{ #category : 'x' }\nLnA >> wrap: a\n\twith: b [\n\t^a\n]\n\n"
        "{ #category : 'x' }\nLnA >> same [ ^1 ]\n", header);
    CHECK(read_text("lines.class.st", text, &r, error, sizeof error));
    if (error[0])
        printf("  error: %s\n", error);
    CHECK_EQ_INT((int) r.method_count, 5);
    if (r.method_count == 5) {
        /*
         *  A method's source is its pattern, the reader's carriage return,
         *  and the body from just after the `[': so source line 1 is the
         *  pattern's first, and the line after the pattern's last is the
         *  rest of the `[' line.
         */
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[0].lines, 1), 8);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[0].lines, 2), 9);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[0].lines, 3), 10);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[1].lines, 1), 14);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[1].lines, 2), 16);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[1].lines, 3), 17);
        /*  The pattern starts on 22, not on the class name's 21.  */
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[2].lines, 1), 22);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[2].lines, 2), 22);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[2].lines, 3), 23);
        /*  The pattern is source lines 1 and 2; ^a is source line 4.  */
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[3].lines, 1), 27);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[3].lines, 2), 28);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[3].lines, 3), 28);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[3].lines, 4), 29);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[4].lines, 1), 33);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[4].lines, 2), 33);
        /*  0, a compiler that named no line: the method's first  */
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[0].lines, 0), 8);
    }

    /*
     *  The doctests, through DOCTEST_scan: the audit's two layouts, whose
     *  examples are on lines 10 and 17 and were reported as 9 and 16.
     */
    if (write_text("LdA.class.st",
            "Class {\n\t#name : 'LdA',\n\t#superclass : 'Object',\n"
            "\t#category : 'Ln'\n}\n\n{ #category : 'x' }\nLdA class >> m1\n"
            "[\n\t\"3 + 4 >>> 8\"\n\t^1\n]\n\n{ #category : 'x' }\nLdA\n"
            "  class >> m3 [\n\t\"3 + 4 >>> 10\"\n\t^1\n]\n",
            path, sizeof path)) {
        memset(&examples, 0, sizeof examples);
        CHECK(DOCTEST_scan(path, &examples, error, sizeof error));
        CHECK_EQ_INT((int) examples.count, 2);
        for (i = 0; i < examples.count && i < 2; ++i)
            CHECK_EQ_INT((int) examples.items[i].line, i == 0 ? 10 : 17);
        DOCTEST_free(&examples);
        remove(path);
    }

    /*
     *  COMP-6.  A pattern written over two lines keeps its line end as the
     *  image's carriage return, as the body's are kept and as the image's
     *  own TonelReader keeps it; the line feed was copied as it stood.  A
     *  CR LF pair is one carriage return.
     */
    CHECK(read_text("wrap.class.st",
        "Class { #name : 'LnM', #superclass : 'Object' }\n"
        "LnM >> m1: a\n\twith: b [\n\t^a + b\n]\n"
        "LnM >> m2: a\r\n\twith: b [\r\n\t^a\r\n]\r\n", &r, error, sizeof error));
    CHECK_EQ_INT((int) r.method_count, 2);
    if (r.method_count == 2) {
        CHECK_EQ_STR(r.methods[0].source, "m1: a\r\twith: b\r\r\t^a + b\r");
        CHECK_EQ_STR(r.methods[1].source, "m2: a\r\twith: b\r\r\t^a\r");
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[1].lines, 2), 7);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[1].lines, 4), 8);
    }

    /*
     *  And a file whose lines end in carriage returns alone is counted
     *  line by line: every line was line 1.  The method's pattern is on
     *  line 3 and its `^' on 5.
     */
    CHECK(read_text("cr.class.st",
        "Class { #name : 'Cr1', #superclass : 'Object' }\r\r"
        "Cr1 >> m1\r[\r\t^1\r]\r", &r, error, sizeof error));
    CHECK_EQ_INT((int) r.method_count, 1);
    if (r.method_count == 1) {
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[0].lines, 1), 3);
        CHECK_EQ_INT((int) SRC_file_line(&r.methods[0].lines, 3), 5);
    }

    /*
     *  COMP-7.  An expected value over two lines, `#(3' and `2 1).': its
     *  line end was counted by neither example, so the two after it were
     *  reported on 13 and 14.  They are on 14 and 15; the first is on 12.
     */
    if (write_text("Dw.class.st",
            "\"\nx\n\"\nClass {\n\t#name : #Dw,\n\t#superclass : #Object,\n"
            "\t#category : #Dw\n}\n\n{ #category : #x }\nDw class >> one [\n"
            "\t\"#(1 2 3) reversed >>> #(3\n\t  2 1).\n\t 2 + 2 >>> 5.\n"
            "\t 3 + 3 >>> 7\"\n\t^1\n]\n", path, sizeof path)) {
        memset(&examples, 0, sizeof examples);
        CHECK(DOCTEST_scan(path, &examples, error, sizeof error));
        CHECK_EQ_INT((int) examples.count, 3);
        if (examples.count == 3) {
            CHECK_EQ_INT((int) examples.items[0].line, 12);
            CHECK_EQ_INT((int) examples.items[1].line, 14);
            CHECK_EQ_INT((int) examples.items[2].line, 15);
            CHECK_EQ_STR(examples.items[0].expected, "#(3\r\t  2 1)");
        }
        DOCTEST_free(&examples);
        remove(path);
    }
}

/*
 *  Bugs08, the lows of Tonel, the bootstrap, profiles and doctests (worker
 *  4a): the C readers' halves.  The image's are test_bugs8l_4a in
 *  test_image.c.
 */
static void
test_bugs8l_4a(void)
{
    char            path[512];
    char            error[512];
    st_doctest_list examples;

    /*
     *  COMP-22.  An apostrophe in a comment's prose -- "it's" -- does not
     *  hide the examples after it: all three are found, the one after the
     *  prose of the first comment and both of the second.  Before: one was
     *  found, the two after an apostrophe were not there at all, and
     *  -doctests passed the file.
     */
    if (write_text("Dq.class.st",
            "Class { #name : 'Dq', #superclass : 'Object', #category : 'Dq' }\n"
            "\n{ #category : 'x' }\nDq >> a [\n"
            "\t\"The sum; it's commutative.\n\t3 + 4 >>> 8\"\n\t^1\n]\n"
            "\n{ #category : 'x' }\nDq >> b [\n"
            "\t\"3 + 4 >>> 7.\n\tNote that it's the same either way.\n"
            "\t4 + 3 >>> 8\"\n\t^2\n]\n"
            "\n{ #category : 'x' }\nDq >> c [\n"
            "\t\"('a>>>b' , 'it''s') size >>> 11\"\n\t^3\n]\n",
            path, sizeof path)) {
        memset(&examples, 0, sizeof examples);
        error[0] = '\0';
        CHECK(DOCTEST_scan(path, &examples, error, sizeof error));
        CHECK_EQ_INT((int) examples.count, 4);
        if (examples.count == 4) {
            CHECK_EQ_STR(examples.items[0].expected, "8");
            CHECK_EQ_INT((int) examples.items[0].line, 6);
            CHECK_EQ_STR(examples.items[1].expression, "3 + 4");
            CHECK_EQ_STR(examples.items[1].expected, "7");
            CHECK_EQ_STR(examples.items[2].expected, "8");
            CHECK_EQ_INT((int) examples.items[2].line, 14);
            /*  A string in an example is still a string.  */
            CHECK_EQ_STR(examples.items[3].expression,
                         "('a>>>b' , 'it''s') size");
            CHECK_EQ_STR(examples.items[3].expected, "11");
        }
        DOCTEST_free(&examples);
        remove(path);
    }

    /*
     *  COMP-25.  A profile key the reader does not know, a list key given
     *  one string, a single-valued key given a list and a key given twice
     *  are each refused, naming the file and the key.  Before: each was
     *  dropped and the profile expanded, without the package.  A profile
     *  that says what it means still expands, and a list key may be nil.
     */
    {
        static const struct {
            const char *body;
            const char *refusal;
        } cases[] = {
            { "#package : [ 'x' ]", "unknown key '#package'" },
            { "#packages : 'x'", "#packages must be a list" },
            { "#dialect : [ 'closures' ]", "#dialect must be one value" },
            { "#packages : [ ], #packages : [ 'x' ]",
              "#packages is given twice" },
            { "#dialect : 'closures', #packages : [ ], #exclude : nil",
              NULL }
        };
        unsigned    k;

        for (k = 0; k < sizeof cases / sizeof *cases; ++k) {
            char        text[256];
            st_names    files;
            int        *dialects = NULL;
            int         ok;

            snprintf(text, sizeof text, "Profile { #name : 'p', %s }\n",
                     cases[k].body);
            if (!write_text("p.profile", text, path, sizeof path))
                continue;
            memset(&files, 0, sizeof files);
            ok = PROFILE_expand(path, &files, &dialects, error, sizeof error);
            if (cases[k].refusal) {
                CHECK(!ok);
                CHECK(strstr(error, cases[k].refusal) != NULL);
                CHECK(strstr(error, path) != NULL);
                if (!strstr(error, cases[k].refusal))
                    printf("  COMP-25 case %u: %s\n", k, error);
            }  else  {
                CHECK(ok);
                SRC_names_free(&files);
                free(dialects);
            }
            remove(path);
        }
    }
}

/*
 *  Bugs08 COMP-28: no file under lib/ defines one method twice.
 *
 *  Both readers take the later of two definitions of a method in one file
 *  without a word, so the earlier is dead text -- the one a reader finds
 *  first, and edits.  Five such pairs had collected in two files, three
 *  of them different code (printElementsOn: kept its comment in the dead
 *  copy, and flatCollect: answered a different class), and TonelWriter
 *  drops the dead one on the next write-back, so even the text changed
 *  without anyone choosing it.  The loaders still take the later one --
 *  a file that loads today keeps loading -- and this is what stops the
 *  tree collecting another.
 */
typedef struct {
    char      **keys;               /*  "Class side selector" per method  */
    unsigned    count;
    unsigned    capacity;
    const char *path;
    unsigned    duplicates;
} method_census;

/*  The selector of a method pattern: its keywords run together, or its
 *  first word.  The pattern is the source's first `lines' lines, since a
 *  long one wraps.  */
static void
pattern_selector(const char *source, unsigned lines, char *out,
                 size_t out_len)
{
    const char *p = source;
    size_t      n = 0;
    int         keyword = 0;
    const char *end = source;

    while (lines-- > 0) {
        end += strcspn(end, "\r");
        if (lines > 0 && *end)
            ++end;
    }

    out[0] = '\0';
    while (p < end) {
        const char *word = p;

        while (p < end && (isalnum((unsigned char) *p) || *p == '_'))
            ++p;
        if (p > word && p < end && *p == ':') {
            ++p;
            if (n + (size_t) (p - word) < out_len) {
                memcpy(out + n, word, (size_t) (p - word));
                n += (size_t) (p - word);
                out[n] = '\0';
            }
            keyword = 1;
        }  else if (!keyword && !out[0]) {
            if (p == word)              /*  a binary selector  */
                while (p < end && !isspace((unsigned char) *p))
                    ++p;
            snprintf(out, out_len, "%.*s", (int) (p - word), word);
        }  else if (p == word)  {
            ++p;
        }
        while (p < end && isspace((unsigned char) *p))
            ++p;
    }
}

static int
census_method(const char *class_name, int class_side, const char *category,
              const char *source, const char *file,
              const st_source_lines *lines, void *user)
{
    method_census  *m = (method_census *) user;
    char            selector[512];
    char            key[768];
    unsigned        i;

    (void) category;
    (void) file;
    pattern_selector(source, lines->body > 1 ? lines->body - 1 : 1,
                     selector, sizeof selector);
    snprintf(key, sizeof key, "%s%s >> %s", class_name,
             class_side ? " class" : "", selector);
    for (i = 0; i < m->count; ++i) {
        if (strcmp(m->keys[i], key) == 0) {
            printf("  COMP-28 %s defines %s twice (the second at line %u)\n",
                   m->path, key, lines->line);
            ++m->duplicates;
            return 1;
        }
    }
    if (m->count == m->capacity) {
        unsigned    want = m->capacity ? m->capacity * 2 : 64;
        char      **grown = (char **) realloc(m->keys, want * sizeof *grown);

        if (!grown)
            return 0;
        m->keys     = grown;
        m->capacity = want;
    }
    m->keys[m->count] = (char *) malloc(strlen(key) + 1);
    if (!m->keys[m->count])
        return 0;
    strcpy(m->keys[m->count++], key);
    return 1;
}

static void
test_no_method_twice(void)
{
    static const st_source_sink census_sink = {
        NULL, NULL, NULL, census_method, NULL
    };
    st_names    files;
    char        error[512];
    unsigned    i;
    unsigned    duplicates = 0;
    unsigned    read = 0;

    memset(&files, 0, sizeof files);
    if (!PROFILE_expand_tree("lib", &files, error, sizeof error)) {
        printf("  skipped the lib/ census: %s\n", error);
        return;
    }
    for (i = 0; i < files.count; ++i) {
        method_census   m;
        unsigned        k;

        memset(&m, 0, sizeof m);
        m.path = files.items[i];
        if (SRC_read(files.items[i], &census_sink, &m, error, sizeof error))
            ++read;
        duplicates += m.duplicates;
        for (k = 0; k < m.count; ++k)
            free(m.keys[k]);
        free(m.keys);
    }
    CHECK(read > 300);
    CHECK_EQ_INT(duplicates, 0);
    SRC_names_free(&files);

    /*  And the census sees one: the check is not vacuous.  */
    {
        method_census   m;
        char            path[512];
        unsigned        k;

        if (write_text("Twice.class.st",
                       "Class { #name : 'Twice', #superclass : 'Object' }\n\n"
                       "Twice >> a: x b: y [ ^x ]\n\n"
                       "Twice >> + other [ ^other ]\n\n"
                       "Twice class >> a: x b: y [ ^y ]\n\n"
                       "Twice >> a: p\n\tb: q [ ^q ]\n\n"
                       "Twice >> + x [ ^x ]\n", path, sizeof path)) {
            memset(&m, 0, sizeof m);
            m.path = path;
            CHECK(SRC_read(path, &census_sink, &m, error, sizeof error));
            CHECK_EQ_INT(m.count, 3);
            CHECK_EQ_INT(m.duplicates, 2);
            for (k = 0; k < m.count; ++k)
                free(m.keys[k]);
            free(m.keys);
            remove(path);
        }
    }
}

/*
 *  Bugs08, the side-finds of the low-medium and low pass (2026-11-17).
 */
static void
test_bugs8l_8(void)
{
    recorder    r;
    char        error[512];

    /*
     *  COMP-33.  A stray quote between two methods opens a comment that
     *  runs to the end of the file: the file is refused, naming the line
     *  the comment opened on.  Before: it read, with the one method before
     *  the quote, and the build went on without the other two.  A comment
     *  that does close, in the same place, still reads all three.
     */
    error[0] = '\0';
    CHECK(!read_text("Tq.class.st",
        "Class { #name : 'Tq', #superclass : 'Object', #category : 'Tq' }\n"
        "\n{ #category : 'x' }\nTq >> one [ ^1 ]\n"
        "\n\"a comment that is not closed\n"
        "\n{ #category : 'x' }\nTq >> two [ ^2 ]\n"
        "\n{ #category : 'x' }\nTq >> three [ ^3 ]\n",
        &r, error, sizeof error));
    CHECK(strstr(error, ":6: a comment is not closed") != NULL);
    if (!strstr(error, ":6: a comment is not closed"))
        printf("  COMP-33: the refusal was \"%s\"\n", error);
    error[0] = '\0';
    CHECK(!read_text("Tq.class.st",
        "Class { #name : 'Tq', #superclass : 'Object', #category : 'Tq' }\n"
        "\n{ #category : 'x' }\nTq >> one [ ^1 ]\n"
        "\n{ #category : 'x' }\n\"not closed either\n"
        "Tq >> two [ ^2 ]\n",
        &r, error, sizeof error));
    CHECK(strstr(error, ":7: a comment is not closed") != NULL);
    error[0] = '\0';
    CHECK(read_text("Tq.class.st",
        "Class { #name : 'Tq', #superclass : 'Object', #category : 'Tq' }\n"
        "\n{ #category : 'x' }\nTq >> one [ ^1 ]\n"
        "\n\"a comment that is \"\"closed\"\"\"\n"
        "\n{ #category : 'x' }\nTq >> two [ ^2 ]\n"
        "\n{ #category : 'x' }\nTq >> three [ ^3 ]\n\"and one at the end\"\n",
        &r, error, sizeof error));
    CHECK_EQ_INT((int) r.method_count, 3);
    CHECK_EQ_STR(error, "");
}

/*
 *  Bugs11 COMP-5.  A manifest line is folded, `profiles/../sources' to
 *  `sources', by the platform's path rules -- and by Windows's, a UNC
 *  path's `\\server\share\' lost one of its two leading separators: a
 *  profile named by its UNC path resolved every 1983 source under the
 *  current drive's root.  The rules are a parameter now, so this runs the
 *  Windows fold on any platform.  Before: `\server/share/st/sources/...'.
 *
 *  And a drive's `C:\' is a root as well (Bugs11 SIDE-1): the letter and
 *  colon were the first component, which a `..' cancelled, so `C:\..\x'
 *  folded to the relative `x'.  A `..' above a drive root stays at it;
 *  a drive-relative `C:..\x' keeps its `..'; and by POSIX's rules `C:'
 *  is a directory's name like any other.  Before: `x', `x', `b', `../x'
 *  and `x'.
 */
static void
test_bugs11_comp5(void)
{
    static const struct { const char *in; int windows; const char *want; }
    cases[] = {
        { "\\\\server\\share\\st\\profiles/../sources/Kernel/A.stClass", 1,
          "\\\\server\\share\\st/sources/Kernel/A.stClass" },
        { "\\\\server\\share\\..\\st\\A.stClass", 1,
          "\\\\server\\share\\st/A.stClass" },
        { "C:\\st\\profiles/../sources/A.stClass", 1,
          "C:/st/sources/A.stClass" },
        { "profiles/../sources/A.stClass", 1, "sources/A.stClass" },
        { "\\st\\profiles\\..\\x", 1, "\\st/x" },
        { "C:\\..\\x", 1, "C:/x" },
        { "C:\\st\\..\\..\\x", 1, "C:/x" },
        { "c:/a/../../b", 1, "c:/b" },
        { "C:a\\..\\..\\x", 1, "C:../x" },
        /*  And POSIX's, as they were: one leading separator, `//x' is `/x'.  */
        { "C:/../x", 0, "x" },
        { "//x/profiles/../y", 0, "/x/y" },
        { "/profiles/../../y", 0, "/y" },
        { "../a/./b/../c", 0, "../a/c" },
        { "a\\b/../c", 0, "c" }
    };
    unsigned    i;

    for (i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        char    path[256];

        snprintf(path, sizeof path, "%s", cases[i].in);
        PROFILE_fold_dots(path, cases[i].windows);
        if (strcmp(path, cases[i].want) != 0) {
            printf("  COMP-5 (Bugs11): %s by %s's rules folded to %s, not %s\n",
                   cases[i].in, cases[i].windows ? "Windows" : "POSIX", path,
                   cases[i].want);
            CHECK(0);
        }  else
            CHECK(1);
    }
}

int
main(void)
{
    ST_TEST_BEGIN("source formats");

    test_the_format_is_chosen_by_suffix();
    test_tonel_reads_a_class();
    test_the_two_formats_agree();
    test_brackets_that_are_not_brackets();
    test_an_extension_defines_no_class();
    test_shapes_we_cannot_build_are_reported();
    test_both_tonel_spellings();
    test_a_package_file_defines_nothing();
    test_a_byte_order_mark_is_skipped();
    test_profiles();
    test_bugs7f_comp();
    test_bugs8l_4a();
    test_bugs8l_8();
    test_no_method_twice();
    test_bugs11_comp5();

    return ST_TEST_END();
}
