/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  Source files to events.  See source.h.
 *
 *  This file holds the shared name-list helper and the chunk producer --
 *  the 1983 bang format, whose class-definition parsing moved here from the
 *  bootstrap unchanged.  The Tonel producer is in tonel.c and is reached
 *  through the same SRC_read.
 */

#include "source.h"
#include "chunk.h"
#include "tonel.h"
#include "st_port.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*  ----------  Names  ----------  */

int
SRC_names_add(st_names *l, const char *text)
{
    if (l->count == l->capacity) {
        unsigned    want = l->capacity ? l->capacity * 2 : 8;
        char      **grown = (char **) realloc(l->items, want * sizeof *grown);

        if (!grown)
            return 0;
        l->items    = grown;
        l->capacity = want;
    }
    l->items[l->count] = strdup(text);
    if (!l->items[l->count])
        return 0;
    ++l->count;
    return 1;
}

void
SRC_names_free(st_names *l)
{
    unsigned    i;

    for (i = 0; i < l->count; ++i)
        free(l->items[i]);
    free(l->items);
    l->items    = NULL;
    l->count    = 0;
    l->capacity = 0;
}

/*  ----------  Files  ----------  */

char *
SRC_slurp(const char *path, size_t *length, char *error, size_t error_len)
{
    FILE   *f = ST_fopen(path, "rb");
    long    size;
    char   *text;

    if (length)
        *length = 0;
    if (!f) {
        snprintf(error, error_len, "cannot open %s", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0) {
        fclose(f);
        snprintf(error, error_len, "cannot size %s", path);
        return NULL;
    }
    text = (char *) malloc((size_t) size + 1);
    if (!text) {
        fclose(f);
        snprintf(error, error_len, "out of memory reading %s", path);
        return NULL;
    }
    if (fread(text, 1, (size_t) size, f) != (size_t) size) {
        fclose(f);
        free(text);
        snprintf(error, error_len, "cannot read %s", path);
        return NULL;
    }
    fclose(f);
    text[size] = '\0';
    if (length)
        *length = (size_t) size;
    return text;
}

/*  ----------  A very small STON  ----------  */

static int  cur_at_end(const st_cursor *c) { return c->pos >= c->length; }
static char cur_here(const st_cursor *c)
{ return c->pos < c->length ? c->text[c->pos] : '\0'; }

/*
 *  A line ends on LF, on CR, and on a CR LF pair once.  LF alone was
 *  counted, and the Tonel reader steps through its separators and headers
 *  here, so a file whose lines end in CR alone was all line 1 (Bugs07
 *  COMP-6).
 */
static void
cur_advance(st_cursor *c)
{
    if (c->pos < c->length
     && (c->text[c->pos] == '\n'
      || (c->text[c->pos] == '\r'
       && (c->pos + 1 >= c->length || c->text[c->pos + 1] != '\n'))))
        ++c->line;
    ++c->pos;
}

/*
 *  Skip whitespace and comments, keeping the LAST comment seen when asked
 *  for it -- as a string the caller owns, of whatever length it turns out
 *  to be.
 *
 *  It used to write into a caller's fixed buffer, and Tonel's was 4096
 *  bytes: a ceiling on how much a class may say about itself, silently
 *  applied, in a system whose own class comments regularly run to a page.
 *  Nothing here has a ceiling now.
 */
static char *
skip_separators_taking(st_cursor *c, int want_text)
{
    char   *text = NULL;
    size_t  capacity = 0;

    for (;;) {
        size_t      n = 0;
        unsigned    opened;
        int         closed = 0;

        while (!cur_at_end(c) && isspace((unsigned char) cur_here(c)))
            cur_advance(c);
        if (cur_here(c) != '"')
            return text;
        opened = c->line;
        cur_advance(c);
        while (!cur_at_end(c)) {
            if (cur_here(c) == '"') {
                cur_advance(c);
                if (cur_here(c) != '"') {
                    closed = 1;
                    break;          /*  the comment ends  */
                }
            }
            if (want_text) {
                if (n + 2 > capacity) {
                    size_t  want  = capacity ? capacity * 2 : 256;
                    char   *grown = (char *) realloc(text, want);

                    if (!grown) {
                        want_text = 0;      /*  keep skipping, keep nothing */
                        free(text);
                        text = NULL;
                        capacity = 0;
                    }  else  {
                        text = grown;
                        capacity = want;
                    }
                }
                if (want_text)
                    text[n++] = cur_here(c);
            }
            cur_advance(c);
        }
        /*
         *  A comment with no closing quote is the rest of the text, and to
         *  a caller the end of the text is where its file stops -- tonel.c
         *  took it for the last method and dropped every one after the
         *  stray quote without a word (Bugs08 COMP-33).  Noted on the
         *  cursor, so a reader that meets the end can tell the two apart.
         */
        if (!closed)
            c->unclosed_comment = opened;
        if (want_text && text)
            text[n] = '\0';        /*  the last comment wins  */
    }
}

void
SRC_skip_separators(st_cursor *c, char *comment, size_t comment_len)
{
    char   *taken = skip_separators_taking(c, comment != NULL
                                              && comment_len != 0);

    if (comment && comment_len) {
        comment[0] = '\0';
        if (taken)
            snprintf(comment, comment_len, "%s", taken);
    }
    free(taken);
}

char *
SRC_take_comment(st_cursor *c)
{
    return skip_separators_taking(c, 1);
}

static int
ston_scalar(st_cursor *c, char *out, size_t out_len, int *is_nil)
{
    size_t  n = 0;

    *is_nil = 0;
    if (cur_here(c) == '\'' || cur_here(c) == '"') {
        char    quote = cur_here(c);

        cur_advance(c);
        while (!cur_at_end(c)) {
            if (cur_here(c) == quote) {
                cur_advance(c);
                if (cur_here(c) != quote)
                    break;
            }
            if (n + 1 < out_len)
                out[n++] = cur_here(c);
            cur_advance(c);
        }
        out[n] = '\0';
        return 1;
    }
    if (cur_here(c) == '#') {
        cur_advance(c);
        if (cur_here(c) == '\'')
            return ston_scalar(c, out, out_len, is_nil);
    }
    while (!cur_at_end(c)
        && (isalnum((unsigned char) cur_here(c)) || cur_here(c) == '_'
         || cur_here(c) == ':' || cur_here(c) == '-' || cur_here(c) == '.'
         || cur_here(c) == '+' || cur_here(c) == '*' || cur_here(c) == '@'
         || cur_here(c) == '/')) {
        if (n + 1 < out_len)
            out[n++] = cur_here(c);
        cur_advance(c);
    }
    out[n] = '\0';
    if (strcmp(out, "nil") == 0)
        *is_nil = 1;
    return n > 0;
}

int
SRC_ston_object(st_cursor *c, st_ston_pair *pairs, unsigned *count,
                unsigned max, char *error, size_t error_len)
{
    *count = 0;
    if (cur_here(c) != '{') {
        snprintf(error, error_len, "line %u: expected { to open a header",
                 c->line);
        return 0;
    }
    cur_advance(c);
    for (;;) {
        st_ston_pair   *p;
        int             ignored;

        SRC_skip_separators(c, NULL, 0);
        if (cur_here(c) == '}') {
            cur_advance(c);
            return 1;
        }
        if (cur_at_end(c)) {
            snprintf(error, error_len, "line %u: a header is not closed",
                     c->line);
            return 0;
        }
        if (cur_here(c) == ',') {
            cur_advance(c);
            continue;
        }
        p = (*count < max) ? &pairs[(*count)++] : NULL;
        {
            char    key[64];

            if (!ston_scalar(c, key, sizeof key, &ignored)) {
                snprintf(error, error_len, "line %u: expected a key", c->line);
                return 0;
            }
            if (p)
                snprintf(p->key, sizeof p->key, "%s", key);
        }
        SRC_skip_separators(c, NULL, 0);
        if (cur_here(c) != ':') {
            snprintf(error, error_len, "line %u: expected : after a key",
                     c->line);
            return 0;
        }
        cur_advance(c);
        SRC_skip_separators(c, NULL, 0);

        if (cur_here(c) == '[') {
            cur_advance(c);
            for (;;) {
                char    item[256];
                int     item_nil;

                SRC_skip_separators(c, NULL, 0);
                if (cur_here(c) == ']') {
                    cur_advance(c);
                    break;
                }
                if (cur_at_end(c)) {
                    snprintf(error, error_len, "line %u: a list is not closed",
                             c->line);
                    return 0;
                }
                if (cur_here(c) == ',') {
                    cur_advance(c);
                    continue;
                }
                if (!ston_scalar(c, item, sizeof item, &item_nil)) {
                    snprintf(error, error_len, "line %u: expected a name",
                             c->line);
                    return 0;
                }
                if (p && item[0])
                    SRC_names_add(&p->list, item);
                /*
                 *  "#a => WeakSlot".  Pharo writes this in #slots when a
                 *  slot is more than an instance variable.  Reading it and
                 *  remembering the kind lets a class be refused by name;
                 *  not reading it at all makes the header a parse error,
                 *  which says nothing useful about why.
                 */
                SRC_skip_separators(c, NULL, 0);
                if (cur_here(c) == '=' && c->pos + 1 < c->length
                 && c->text[c->pos + 1] == '>') {
                    char    kind[64];
                    int     kind_nil;

                    cur_advance(c);
                    cur_advance(c);
                    SRC_skip_separators(c, NULL, 0);
                    if (!ston_scalar(c, kind, sizeof kind, &kind_nil)) {
                        snprintf(error, error_len,
                                 "line %u: expected a slot kind after =>",
                                 c->line);
                        return 0;
                    }
                    if (p && !p->is_qualified) {
                        p->is_qualified = 1;
                        snprintf(p->qualifier, sizeof p->qualifier, "%s",
                                 kind);
                    }
                }
            }
            if (p)
                p->is_list = 1;
        }  else  {
            /*
             *  Sized to match st_ston_pair's own field, and both are 1024
             *  because a trait composition is a scalar and can be long:
             *  Pharo's BagTest writes 471 characters of #classTraits.
             *  Widening the destination and leaving this staging buffer at
             *  256 changed nothing, which is exactly how it looked -- the
             *  value was already cut before it got here.
             */
            char    value[1024];
            int     value_nil;

            if (!ston_scalar(c, value, sizeof value, &value_nil)) {
                snprintf(error, error_len, "line %u: expected a value",
                         c->line);
                return 0;
            }
            if (p) {
                snprintf(p->value, sizeof p->value, "%s", value);
                p->is_nil = value_nil;
            }
        }
    }
}

void
SRC_ston_free(st_ston_pair *pairs, unsigned count)
{
    unsigned    i;

    for (i = 0; i < count; ++i)
        SRC_names_free(&pairs[i].list);
}

const st_ston_pair *
SRC_ston_pair_named(const st_ston_pair *pairs, unsigned count, const char *key)
{
    unsigned    i;

    for (i = 0; i < count; ++i) {
        if (strcmp(pairs[i].key, key) == 0)
            return &pairs[i];
    }
    return NULL;
}

const char *
SRC_ston_value(const st_ston_pair *pairs, unsigned count, const char *key)
{
    const st_ston_pair *p = SRC_ston_pair_named(pairs, count, key);

    return (p && !p->is_nil && !p->is_list) ? p->value : NULL;
}

const st_names *
SRC_ston_list(const st_ston_pair *pairs, unsigned count, const char *key)
{
    const st_ston_pair *p = SRC_ston_pair_named(pairs, count, key);

    return (p && p->is_list) ? &p->list : NULL;
}

/*  ----------  Scraping chunk text  ----------  */

/*
 *  The first string literal after `keyword' in a chunk, read as Smalltalk
 *  reads one: two apostrophes inside it are one, and it is as long as it is.
 *
 *  It was copied into a 512-byte buffer up to the first apostrophe, and
 *  stopped there or when the buffer was full, without a word (Bugs08
 *  COMP-12).  So a class with more than 511 characters of instance
 *  variable names was built with what fitted -- the tail of the list gone,
 *  the name across byte 511 become a shorter one, and the methods that
 *  named the rest compiled against undeclared globals -- and a category or
 *  protocol holding a doubled apostrophe, which is how a file-out writes
 *  one, came back cut at it: `category: 'Chk-It''s'' was Chk-It.
 *
 *  *out is a malloc'd copy, NULL when the keyword or a string after it is
 *  not there at all.  Answers 0 when the string is never closed, or memory
 *  ran out: a header that cannot be read whole is refused, not guessed at.
 */
static int
quoted_after(const char *text, const char *keyword, char **out)
{
    const char *p = strstr(text, keyword);
    const char *q;
    char       *copy;
    size_t      n = 0;

    *out = NULL;
    if (!p)
        return 1;
    p += strlen(keyword);
    q = strchr(p, '\'');
    if (!q)
        return 1;
    ++q;
    copy = (char *) malloc(strlen(q) + 1);
    if (!copy)
        return 0;
    for (;;) {
        if (!*q) {
            free(copy);
            return 0;
        }
        if (*q == '\'') {
            if (q[1] != '\'')
                break;
            ++q;
        }
        copy[n++] = *q++;
    }
    copy[n] = '\0';
    *out = copy;
    return 1;
}

/*
 *  The words of a name list, each whole: a name was cut at 255 characters
 *  and a list at 256 names (four for the pools), the rest dropped in
 *  silence, which is the same fault again one level down (Bugs08
 *  COMP-12).  Answers 0 when memory ran out.
 */
static int
split_words(const char *text, st_names *out)
{
    const char *p = text;

    while (*p) {
        const char *start;
        char       *word;
        size_t      n;
        int         added;

        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            ++p;
        if (!*p)
            break;
        start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
            ++p;
        n = (size_t) (p - start);
        word = (char *) malloc(n + 1);
        if (!word)
            return 0;
        memcpy(word, start, n);
        word[n] = '\0';
        added = SRC_names_add(out, word);
        free(word);
        if (!added)
            return 0;
    }
    return 1;
}

/*
 *  A class header's string, or the reason it is refused, said with the
 *  class's name and the file's line: the build stops there, as it does
 *  for a superclass nothing defines.
 */
static int
header_string(const char *text, const char *keyword, char **out,
              const char *class_name, const char *path,
              const st_chunk_reader *reader, char *error, size_t error_len)
{
    if (quoted_after(text, keyword, out))
        return 1;
    if (error && error_len)
        snprintf(error, error_len, "%s: line %u: the string after %s in "
                                   "%s's definition does not end, or there "
                                   "was no memory to read it",
                 path, CHUNK_line(reader), keyword, class_name);
    return 0;
}

static int
header_names(const char *text, const char *keyword, st_names *out,
             const char *class_name, const char *path,
             const st_chunk_reader *reader, char *error, size_t error_len)
{
    char   *words;
    int     ok;

    if (!header_string(text, keyword, &words, class_name, path, reader,
                       error, error_len))
        return 0;
    ok = !words || split_words(words, out);
    free(words);
    if (!ok && error && error_len)
        snprintf(error, error_len, "%s: line %u: no memory to read the "
                                   "names after %s in %s's definition", path,
                 CHUNK_line(reader), keyword, class_name);
    return ok;
}

/*
 *  "Foo class instanceVariableNames: 'a b'" -- the metaclass side.  Tried
 *  before the class-definition form because both mention
 *  instanceVariableNames:.
 */
static int
chunk_class_side_definition(const char *text, const st_source_sink *sink,
                            void *user, int *stopped, const char *path,
                            const st_chunk_reader *reader,
                            char *error, size_t error_len)
{
    const char *at = strstr(text, " class");
    const char *p;
    char        name[256];
    size_t      n = 0;
    st_names    list;
    int         ok;

    if (!at || !strstr(text, "instanceVariableNames:"))
        return 0;
    /*  Anything else on the line means this is not a bare "Foo class".  */
    if (strstr(text, "subclass:"))
        return 0;

    p = text;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        ++p;
    while (p < at && (isalnum((unsigned char) *p) || *p == '_')
        && n + 1 < sizeof name)
        name[n++] = *p++;
    name[n] = '\0';
    if (!name[0] || p != at)
        return 0;

    memset(&list, 0, sizeof list);
    if (!header_names(text, "instanceVariableNames:", &list, name, path,
                      reader, error, error_len)) {
        SRC_names_free(&list);
        *stopped = 1;
        return 1;
    }
    ok = sink->class_side_def ? sink->class_side_def(name, &list, user) : 1;
    SRC_names_free(&list);
    if (!ok)
        *stopped = 1;
    return 1;
}

/*
 *  "Set comment: 'I am an unordered collection ...'" -- a whole chunk, and
 *  nothing else in it.
 *
 *  1983 files a class comment as an expression chunk of exactly this shape,
 *  which this reader used to skip: the class-definition and method-category
 *  recognisers below did not match it and nothing else looked.  So no class
 *  in an image built from sources/ had a comment -- 0 of 373 -- although the
 *  text was sitting in the file three lines under the class definition, and
 *  the Browser's comment pane, which is the class-side half of a Smalltalk's
 *  documentation, was empty for every one of them.
 *
 *  Strict on purpose, and tried BEFORE the two recognisers below.  It reads
 *  a name, an optional `class', the keyword, one string literal and nothing
 *  after it; a chunk that is anything else is left for them.  The other way
 *  round, a comment whose text happened to contain `instanceVariableNames:'
 *  -- ClassDescription's does, near enough -- would be read as a class-side
 *  definition.
 */
static int
chunk_class_comment(const char *text, const st_source_sink *sink,
                    void *user, int *stopped)
{
    const char *p = text;
    char        name[256];
    size_t      n = 0;
    size_t      length = 0;
    size_t      capacity = 0;
    char       *body = NULL;
    int         class_side = 0;
    int         ok;

    while (isspace((unsigned char) *p))
        ++p;
    if (!isupper((unsigned char) *p))
        return 0;                   /*  a class name begins with a capital */
    while ((isalnum((unsigned char) *p) || *p == '_') && n + 1 < sizeof name)
        name[n++] = *p++;
    name[n] = '\0';
    while (*p == ' ' || *p == '\t')
        ++p;
    if (strncmp(p, "class", 5) == 0 && isspace((unsigned char) p[5])) {
        class_side = 1;
        p += 5;
        while (isspace((unsigned char) *p))
            ++p;
    }
    if (strncmp(p, "comment:", 8) != 0)
        return 0;
    p += 8;
    while (isspace((unsigned char) *p))
        ++p;
    if (*p != '\'')
        return 0;
    ++p;
    for (;;) {
        if (!*p) {                  /*  unterminated: not ours after all  */
            free(body);
            return 0;
        }
        if (*p == '\'') {
            ++p;
            if (*p != '\'')
                break;              /*  the literal ends  */
        }
        if (length + 2 > capacity) {
            size_t  want  = capacity ? capacity * 2 : 256;
            char   *grown = (char *) realloc(body, want);

            if (!grown) {
                free(body);
                return 0;
            }
            body = grown;
            capacity = want;
        }
        body[length++] = *p++;
    }
    if (body)
        body[length] = '\0';
    while (isspace((unsigned char) *p))
        ++p;
    if (*p) {                       /*  more code after it: not a comment  */
        free(body);
        return 0;
    }
    ok = sink->comment ? sink->comment(name, class_side, body ? body : "",
                                       user) : 1;
    free(body);
    if (!ok)
        *stopped = 1;
    return 1;
}

static int
chunk_class_definition(const char *text, const st_source_sink *sink,
                       void *user, int *stopped, const char *path,
                       const st_chunk_reader *reader,
                       char *error, size_t error_len)
{
    static const struct {
        const char *keyword;
        int         indexable;
        int         bytes;
        int         words;
    } forms[] = {
        { " variableByteSubclass: #", 1, 1, 0 },
        { " variableWordSubclass: #", 1, 0, 1 },
        { " variableSubclass: #",     1, 0, 0 },
        { " subclass: #",             0, 0, 0 }
    };
    unsigned            f;
    const char         *at = NULL;
    unsigned            form = 0;
    const char         *p;
    size_t              n;
    char                name[256];
    char                superclass[256];
    char               *category = NULL;
    st_names            ivars, cvars, pools;
    st_source_class_def def;
    int                 ok;

    for (f = 0; f < sizeof forms / sizeof forms[0]; ++f) {
        at = strstr(text, forms[f].keyword);
        if (at) {
            form = f;
            break;
        }
    }
    if (!at)
        return 0;

    /*  The superclass name is the word before the keyword.  */
    p = at;
    while (p > text && (p[-1] == ' ' || p[-1] == '\n' || p[-1] == '\r'
                     || p[-1] == '\t'))
        --p;
    {
        const char *end = p;

        while (p > text && (isalnum((unsigned char) p[-1]) || p[-1] == '_'))
            --p;
        n = (size_t) (end - p);
        if (n >= sizeof superclass)
            n = sizeof superclass - 1;
        memcpy(superclass, p, n);
        superclass[n] = '\0';
    }

    p = at + strlen(forms[form].keyword);
    n = 0;
    while (*p && (isalnum((unsigned char) *p) || *p == '_')
        && n + 1 < sizeof name)
        name[n++] = *p++;
    name[n] = '\0';
    if (!name[0])
        return 0;

    memset(&ivars, 0, sizeof ivars);
    memset(&cvars, 0, sizeof cvars);
    memset(&pools, 0, sizeof pools);
    if (!header_names(text, "instanceVariableNames:", &ivars, name, path,
                      reader, error, error_len)
     || !header_names(text, "classVariableNames:", &cvars, name, path,
                      reader, error, error_len)
     || !header_names(text, "poolDictionaries:", &pools, name, path,
                      reader, error, error_len)
     || !header_string(text, "category:", &category, name, path,
                       reader, error, error_len)) {
        SRC_names_free(&ivars);
        SRC_names_free(&cvars);
        SRC_names_free(&pools);
        *stopped = 1;
        return 1;
    }

    memset(&def, 0, sizeof def);
    def.name        = name;
    def.superclass  = superclass;
    def.category    = category ? category : "";
    def.ivars       = &ivars;
    def.cvars       = &cvars;
    def.pools       = &pools;
    def.indexable   = forms[form].indexable;
    def.bytes       = forms[form].bytes;
    def.words       = forms[form].words;

    ok = sink->class_def ? sink->class_def(&def, user) : 1;
    SRC_names_free(&ivars);
    SRC_names_free(&cvars);
    SRC_names_free(&pools);
    free(category);
    if (!ok)
        *stopped = 1;
    return 1;
}

/*
 *  "!Foo methodsFor: 'accessing'!" or "!Foo class methodsFor: '...'!".
 *  Answers 1 for one, 0 for a chunk that is not one, and -1 for one whose
 *  protocol string does not end (*protocol is then NULL).
 */
static int
chunk_methods_for(const char *text, char *name, size_t name_len,
                  int *class_side, char **protocol)
{
    const char *p = text;
    const char *at = strstr(text, "methodsFor:");
    size_t      n = 0;

    *class_side = 0;
    *protocol = NULL;
    if (!at)
        return 0;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        ++p;
    while (*p && (isalnum((unsigned char) *p) || *p == '_')
        && n + 1 < name_len)
        name[n++] = *p++;
    name[n] = '\0';
    if (!name[0])
        return 0;
    while (*p == ' ')
        ++p;
    if (strncmp(p, "class", 5) == 0)
        *class_side = 1;
    /*  The protocol this run of methods belongs to, for the Browser.  */
    if (!quoted_after(at, "methodsFor:", protocol))
        return -1;
    return 1;
}

/*  ----------  The chunk producer  ----------  */

static int
read_chunks(const char *path, const st_source_sink *sink, void *user,
            char *error, size_t error_len)
{
    st_chunk_reader    *reader;
    st_chunk            chunk;
    char                class_name[256];
    char               *protocol = NULL;
    int                 class_side = 0;
    int                 in_methods = 0;
    int                 have_class = 0;
    int                 stopped = 0;

    reader = CHUNK_open(path, error, error_len);
    if (!reader)
        return 0;

    while (!stopped && CHUNK_next(reader, &chunk)) {
        /*
         *  A chunk with nothing to compile closes the method category.  That
         *  is the empty chunk of the "! !" idiom, and equally the comment
         *  the markbush sources use in its place.
         */
        if (!chunk.has_code) {
            in_methods = 0;
            have_class = 0;
            continue;
        }
        if (chunk.is_reader) {
            char   *read_protocol;
            int     found = chunk_methods_for(chunk.text, class_name,
                                              sizeof class_name, &class_side,
                                              &read_protocol);

            if (found < 0) {
                if (error && error_len)
                    snprintf(error, error_len, "%s: line %u: the protocol "
                             "string of `%s methodsFor:' does not end, or "
                             "there was no memory to read it",
                             path, CHUNK_line(reader), class_name);
                stopped = 1;
                break;
            }
            if (found) {
                free(protocol);
                protocol   = read_protocol;
                in_methods = 1;
                have_class = 1;
                continue;
            }
            /*
             *  Not a methodsFor:.  The chunk after an empty one is READ as
             *  a reader expression, but 1983's fileIn evaluates whatever
             *  is there, so a `Foo comment: '...'!' written after a method
             *  category -- the `! !' that closes the category leaves the
             *  empty chunk -- was dropped here while the same line before
             *  the methods was kept (Bugs6 COMP-15).  It falls through to
             *  the three recognisers, as every other chunk does.
             */
        }
        if (in_methods) {
            /*  One run of the file's own lines: no body of its own.  */
            st_source_lines lines;

            lines.line      = CHUNK_line(reader);
            lines.body      = 0;
            lines.body_line = 0;
            if (have_class && sink->method
             && !sink->method(class_name, class_side,
                              protocol ? protocol : "", chunk.text,
                              path, &lines, user))
                stopped = 1;
            continue;
        }
        if (!chunk_class_comment(chunk.text, sink, user, &stopped)
         && !chunk_class_side_definition(chunk.text, sink, user, &stopped,
                                         path, reader, error, error_len))
            chunk_class_definition(chunk.text, sink, user, &stopped,
                                   path, reader, error, error_len);
    }
    free(protocol);
    CHUNK_close(reader);
    return !stopped;
}

/*  ----------  Lines  ----------  */

unsigned
SRC_file_line(const st_source_lines *at, unsigned source_line)
{
    if (!at)
        return 0;
    if (source_line == 0)
        return at->line;
    if (at->body && source_line >= at->body)
        return at->body_line + (source_line - at->body);
    return at->line + source_line - 1;
}

/*  ----------  Dispatch  ----------  */

static int
ends_with(const char *path, const char *suffix)
{
    size_t  n = strlen(path);
    size_t  m = strlen(suffix);

    return n >= m && strcmp(path + n - m, suffix) == 0;
}

const char *
SRC_format_of(const char *path)
{
    if (ends_with(path, ".class.st") || ends_with(path, ".extension.st")
     || ends_with(path, ".trait.st") || ends_with(path, "package.st"))
        return "tonel";
    return "chunk";
}

int
SRC_read(const char *path, const st_source_sink *sink, void *user,
         char *error, size_t error_len)
{
    if (error && error_len)
        error[0] = '\0';
    if (strcmp(SRC_format_of(path), "tonel") == 0)
        return TONEL_read(path, sink, user, error, error_len);
    return read_chunks(path, sink, user, error, error_len);
}
