/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The image bootstrap.  See bootstrap.h for the shape of the problem.
 */

#include "bootstrap.h"
#include "chunk.h"
#include "source.h"
#include "profile.h"
#include "compiler.h"
#include "interp.h"
#include "prim.h"
#include "census.h"
#include "gfx.h"
#include "font.h"
#include "st_sched.h"
#include "st_port.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define MAX_IVARS       256
/*
 *  Initial sizes, not ceilings.  Every table below this line grows; the
 *  names say "first guess" rather than "limit" because the difference is
 *  what stops a Pharo-scale library hitting a wall the 1983 one never
 *  approached.
 */
#define SYMBOLS_FIRST   8192

/*  ----------  Names  ----------  */

/*
 *  A growable list of names.
 *
 *  This used to be char[64][64] inline in boot_class, six times over, which
 *  made one class 25 KB and the fixed table of 512 of them twelve megabytes
 *  of BSS.  That is survivable for a 226-class library and is not survivable
 *  for a Pharo-scale one: the same shape at 8192 classes is two hundred
 *  megabytes, all of it resident, nearly all of it empty.
 *
 *  Separately allocated strings rather than one arena of offsets, because an
 *  arena has to be reallocated as it grows and reallocation moves it -- and
 *  the whole point of `items` is that it can be handed to the compiler as
 *  `const char *const *` with no copy.  A pointer that moves under the
 *  compiler would be a fine way to spend a week.
 */
/*  Shared with the source readers; see src/compiler/source.h.  */
typedef st_names name_list;

#define name_list_add   SRC_names_add
#define name_list_free  SRC_names_free

/*  ----------  Bootstrap state  ----------  */

typedef struct {
    char        name[64];
    char        superclass[64];
    name_list   ivars;
    name_list   class_ivars;
    int         indexable;
    int         bytes;              /*  byte-indexable rather than pointer  */
    int         words;
    int         weak;               /*  indexed fields are weak  */
    int         ephemeron;          /*  first field is a weakly held key  */

    st_oop      class_oop;
    st_oop      metaclass_oop;

    /*
     *  Class variables.  Shared by the class, its metaclass and every
     *  subclass of both, so they are looked up by walking the superclass
     *  chain.  Each is an Association, because that is what a compiled
     *  method's literal frame holds.
     */
    /*  nil -> the metaclass, for super sends in class methods.  */
    st_oop      metaclass_association;
    int         reserved_pointer;

    char        category[64];

    /*  Pool dictionaries this class shares, by name.  */
    name_list   pools;

    /*  Class variables, and the Association each one is bound to.  */
    name_list   cvars;
    st_oop     *cvar_assoc;             /*  cvars.capacity entries  */

    /*
     *  Whether a package format defined this class, rather than the 1983
     *  chunk files.  It decides one thing: whether the loader may
     *  synthesize "new ^super new initialize" for it.  The 1983 classes
     *  that want that idiom already write it out by hand, and adding a
     *  second one would run initialize twice.
     */
    int         from_package;

    /*
     *  The trait composition this class declared, verbatim -- "TA + TB".
     *  Empty when it declared none.  Kept as written so a report can quote
     *  it, and applied only after every method has been compiled.
     */
    /*
     *  1024, not 256.  Pharo's collection tests compose a dozen traits at a
     *  time -- BagTest's #traits is 329 characters and its #classTraits is
     *  471 -- and a composition that is silently truncated does not fail
     *  loudly, it fails as "a #classTraits of its own is not supported",
     *  which sends you looking at the wrong thing entirely.
     */
    char        traits[1024];

    /*  Instance variables including every inherited one, in frame order.  */
    name_list   all_ivars;
    /*  The same for the metaclass side, which has its own parallel chain.  */
    name_list   all_class_ivars;
    int         resolved;
} boot_class;

/*
 *  ----------  Traits  ----------
 *
 *  A trait is a named bag of methods with no instances and no place in the
 *  superclass chain, and it is applied by FLATTENING: every method it
 *  provides is compiled into each class that names it.
 *
 *  Flattening copies SOURCE and compiles it once per using class, rather
 *  than compiling once and copying the CompiledMethod.  That is not an
 *  implementation detail: a Blue Book method names an instance variable by
 *  its index in the frame and holds its own class binding in the literal
 *  frame, so the same method object in two classes would read whichever
 *  field happened to sit at that index.  Recompiling per class is what makes
 *  a trait method mean the same thing in every class that takes it.
 *
 *  Only "+" is implemented.  Exclusion ("-") and aliasing ("@") are refused
 *  by name, with the expression quoted, because a composition silently
 *  losing its exclusion would load and then behave differently.
 */
typedef struct {
    char       *source;
    char       *file;
    st_source_lines lines;          /*  where its lines are in the file  */
    char        category[64];
    int         class_side;
    int         dialect;
} trait_method;

typedef struct {
    char            name[64];
    char            composition[1024];  /*  traits this trait itself uses  */
    trait_method   *methods;
    unsigned        method_count;
    unsigned        method_capacity;
} boot_trait;

static boot_trait  *traits;
static unsigned     trait_count;
static unsigned     trait_capacity;

/*
 *  Classes whose SHAPE this system cannot build, remembered by name.
 *
 *  Refusing the definition was only half of it.  The methods arrive in the
 *  next pass and asked for a class that was never made, which came out as
 *  "methods for unknown class" and stopped the build -- so "reject loudly
 *  and keep going" rejected loudly and then did not keep going.  The first
 *  real Pharo package found it on its first load: WeakKeyAssociation is an
 *  ephemeron, which is refused by name, and its four methods then killed
 *  the bootstrap.
 */
static st_names     refused_classes;

static int
class_was_refused(const char *name)
{
    unsigned    i;

    for (i = 0; i < refused_classes.count; ++i) {
        if (strcmp(refused_classes.items[i], name) == 0)
            return 1;
    }
    return 0;
}

/*
 *  The class table, grown on demand rather than reserved.  There is no
 *  MAX_CLASSES any more; the ceiling is memory.
 */
static boot_class  *classes;
static unsigned     class_count;
static unsigned     class_capacity;

/*
 *  Add a class variable and its (initially unbound) Association slot.  The
 *  two arrays must grow together or the binding belongs to the wrong name.
 */
static int
add_cvar(boot_class *c, const char *name)
{
    unsigned    was = c->cvars.capacity;

    if (!name_list_add(&c->cvars, name))
        return 0;
    if (c->cvars.capacity != was) {
        st_oop *grown = (st_oop *) realloc(c->cvar_assoc,
                                           c->cvars.capacity * sizeof *grown);

        if (!grown)
            return 0;
        c->cvar_assoc = grown;
    }
    c->cvar_assoc[c->cvars.count - 1] = 0;
    return 1;
}

static boot_class *
new_class_entry(void)
{
    if (class_count == class_capacity) {
        unsigned    want = class_capacity ? class_capacity * 2 : 256;
        boot_class *grown = (boot_class *) realloc(classes,
                                                   want * sizeof *grown);

        if (!grown)
            return NULL;
        memset(grown + class_capacity, 0,
               (want - class_capacity) * sizeof *grown);
        classes        = grown;
        class_capacity = want;
    }
    return &classes[class_count++];
}

/*
 *  Whether the library's symbol table exists yet.  Until it does there is
 *  nowhere to put a symbol; afterwards every symbol interned has to go in,
 *  or "#foo == 'foo' asSymbol" answers false -- the compiler would hold one
 *  Symbol and the image would make itself another.
 */
static int          symbol_table_ready;
static int          string_hash_kind;   /*  see BOOT_string_hash  */
static st_oop       symbol_table;

/*
 *  The ASSOCIATION whose value is that table, when there is one.
 *
 *  The table used to be remembered as an object pointer and nothing else,
 *  which was correct only while it could never be replaced.  It can be now:
 *  Symbol class>>basicIntern: grows USTable and rehashes into a NEW Array
 *  when its buckets get long (Bugs4 COLL-1), and a C side holding the old
 *  Array would look a name up in a table the image has stopped using --
 *  miss, make a second Symbol with the same characters, and install a
 *  method under a selector nothing can send.  That is the very failure the
 *  table exists to prevent.  So the association is kept instead and the
 *  value read out of it each time; the association object itself is the one
 *  thing about USTable that never changes.
 */
static st_oop       symbol_table_assoc = ST_OOP_INVALID;

/*
 *  Every Symbol this side has made, and an index over them.
 *
 *  The array alone was scanned linearly on every intern, comparing the text
 *  against each Symbol's own bytes.  For a 3,549-symbol library that is a
 *  few million comparisons and unnoticeable; for the forty thousand a Pharo
 *  library interns it is most of a billion, because the cost is quadratic in
 *  a number that is about to grow by an order of magnitude.
 *
 *  So there is an open-addressed index beside it, holding indices rather
 *  than pointers so that growing the array does not invalidate it.  The
 *  index is a lookup aid and nothing else: the answer always comes from the
 *  Symbol's own bytes, which is the rule the linear scan was already
 *  following and the reason it was correct where a cached copy of the text
 *  had not been.
 */
static st_oop      *symbols;
static unsigned     symbol_count;
static unsigned     symbol_capacity;

static uint32_t    *symbol_index;       /*  slot -> position + 1, 0 empty  */
static unsigned     symbol_index_size;  /*  a power of two                 */

/*
 *  Whether the array above is a root -- which it is only in a process that
 *  built its image, where BOOT_build_dialects installs BOOT_provide_roots.
 *
 *  Bugs07 X-3.  A loaded image (-serve, -run) never installs it, and its
 *  compiles intern through here all the same: IMGC_compile and the
 *  compile primitive.  So the array went on caching Symbols nothing
 *  counted it for.  A selector whose method was removed is held by USTable
 *  alone, `Symbol rehash' drops what only USTable holds, and the entry is
 *  freed and handed out again -- and symbol_is, which reads only the
 *  bytes, took a String with the same characters in that entry for the
 *  Symbol.  The next compile of that selector installed its method under
 *  the String, which no send can find.  In a loaded image USTable is the
 *  only table: it is what the image's own asSymbol reads, and it is
 *  searched below on every miss anyway.
 */
static int          symbol_cache_rooted;

/*
 *  The index hashes with ST_string_hash_text directly, NOT with
 *  BOOT_string_hash_of_text below.  That one answers whatever the image's
 *  own String>>hash answers, and which method that is cannot be known until
 *  the library is compiled -- by which time this index has been in use for
 *  every selector the compiler interned.  An index whose hash changed
 *  underneath it would go on holding every symbol and finding none of
 *  them, and the compiler would mint a second Symbol for each.  This one
 *  is private to C and compared with nothing in the image, so it can use
 *  the same function whatever the image does.
 */

/*  Does the Symbol at `position` spell `text`?  */
static int
symbol_is(unsigned position, const char *text, size_t n)
{
    size_t  k;

    if (OM_fetch_byte_length(symbols[position]) != n)
        return 0;
    for (k = 0; k < n; ++k) {
        if (OM_fetch_byte((uint32_t) k, symbols[position]) != (uint8_t) text[k])
            return 0;
    }
    return 1;
}

static void symbol_index_insert(unsigned position);

static int
symbol_index_rebuild(unsigned want)
{
    unsigned    i;

    free(symbol_index);
    symbol_index_size = want;
    symbol_index = (uint32_t *) calloc(want, sizeof *symbol_index);
    if (!symbol_index) {
        symbol_index_size = 0;
        return 0;
    }
    for (i = 0; i < symbol_count; ++i)
        symbol_index_insert(i);
    return 1;
}

static void
symbol_index_insert(unsigned position)
{
    uint32_t    n = (uint32_t) OM_fetch_byte_length(symbols[position]);
    char        text[512];
    uint32_t    slot;
    uint32_t    i;

    if (n >= sizeof text)
        return;                     /*  found by the scan below instead  */
    for (i = 0; i < n; ++i)
        text[i] = (char) OM_fetch_byte(i, symbols[position]);
    slot = ST_string_hash_text(text, n) & (symbol_index_size - 1);
    while (symbol_index[slot] != 0)
        slot = (slot + 1) & (symbol_index_size - 1);
    symbol_index[slot] = position + 1;
}

/*  The position of the Symbol spelling `text`, or -1.  */
static long
symbol_find(const char *text, size_t n)
{
    uint32_t    slot;

    if (symbol_index_size == 0 || n >= 512) {
        unsigned    i;              /*  the long ones, and before the index */

        for (i = 0; i < symbol_count; ++i) {
            if (symbol_is(i, text, n))
                return (long) i;
        }
        return -1;
    }
    slot = ST_string_hash_text(text, n) & (symbol_index_size - 1);
    while (symbol_index[slot] != 0) {
        unsigned    position = symbol_index[slot] - 1;

        if (symbol_is(position, text, n))
            return (long) position;
        slot = (slot + 1) & (symbol_index_size - 1);
    }
    return -1;
}

/*  Remember a Symbol, growing both the array and the index as needed.  */
static int
symbol_remember(st_oop s)
{
    if (symbol_count == symbol_capacity) {
        unsigned    want = symbol_capacity ? symbol_capacity * 2 : SYMBOLS_FIRST;
        st_oop     *grown = (st_oop *) realloc(symbols, want * sizeof *grown);

        if (!grown)
            return 0;
        symbols         = grown;
        symbol_capacity = want;
    }
    symbols[symbol_count++] = s;
    /*  Keep the index under half full, which is what keeps probes short.  */
    if (symbol_count * 2 >= symbol_index_size) {
        unsigned    want = symbol_index_size ? symbol_index_size * 2 : 8192;

        if (!symbol_index_rebuild(want))
            return 1;               /*  the scan still answers correctly  */
    }  else  {
        symbol_index_insert(symbol_count - 1);
    }
    return 1;
}

static st_oop       smalltalk;          /*  the SystemDictionary  */
static st_oop       globals_values;
static unsigned     global_count;
#define GLOBALS_FIRST 1024

static st_bootstrap_result *result;

/*
 *  Classes the interpreter names by fixed pointer.  They are allocated
 *  before any global exists, so the mapping is kept here rather than looked
 *  up; without it the fixed pointers would end up naming empty placeholders
 *  while the real classes lived elsewhere.
 */
static struct {
    const char *name;
    st_oop      oop;
} reserved_classes[32];
static unsigned reserved_class_count;

static st_oop
reserved_class(const char *name)
{
    unsigned    i;

    for (i = 0; i < reserved_class_count; ++i) {
        if (strcmp(reserved_classes[i].name, name) == 0)
            return reserved_classes[i].oop;
    }
    return ST_OOP_INVALID;
}

static void
boot_fail(const char *fmt, ...)
{
    va_list ap;

    if (!result || result->error[0])
        return;
    va_start(ap, fmt);
    vsnprintf(result->error, sizeof result->error, fmt, ap);
    va_end(ap);
}

/*
 *  Something the build could not act on, which is not a reason to stop.
 *
 *  A porting effort needs the whole list rather than the first item, so
 *  these go to stderr as they happen and are counted; boot_fail is for the
 *  things that end the build.
 */
static void
boot_note(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    fprintf(stderr, "st2026: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

/*  ----------  Literals the compiler asks us to make  ----------  */

static st_oop
make_string_object_n(const char *bytes, size_t n)
{
    st_oop  s = OM_instantiate_bytes(BOOT_global("String"), (uint32_t) n);
    size_t  i;

    if (!OM_is_object(s))
        return ST_NIL;
    for (i = 0; i < n; ++i)
        OM_store_byte((uint32_t) i, s, (uint8_t) bytes[i]);
    return s;
}

static st_oop
make_string_object(const char *text)
{
    return make_string_object_n(text, strlen(text));
}

static int place_in_symbol_table(st_oop sym);
static int remember_source(const char *text, unsigned *file_index,
                           size_t *position);
static void install_closure_support(void);

/*
 *  Which language the file being read is written in.
 *
 *  A property of the package rather than of the system: sources/ is Blue
 *  Book and always will be, lib/ is closures, and one image is made of
 *  both.  The profile says which is which; this is where it lands.
 */
static const int   *path_dialects;
static int          current_dialect;
static uint32_t BOOT_string_hash_of_text(const char *text, size_t length);
static int adopt_symbols(void);
static int adopt_associations(void);

/*
 *  Behavior's fields, repeated here because the class-layout defines below
 *  come after this point in the file and moving them would move a block of
 *  comment that belongs with the class construction.
 */
#define BOOT_CLASS_POOL_FIELD   7

/*
 *  Attach to a LOADED image's symbol table.
 *
 *  seed_symbol_table sets these while an image is being built.  A process
 *  that loaded one instead has never run it, so the table has to be found:
 *  it is Symbol's class variable USTable, and Symbol is a global.  Done
 *  once, lazily, because the only thing that needs it in a loaded image is
 *  a compile, and most runs do not compile.
 */
static void
ensure_symbol_table(void)
{
    st_oop  symbol_class;
    st_oop  assoc;

    if (symbol_table_ready)
        return;
    symbol_class = BOOT_global("Symbol");
    if (!OM_is_object(symbol_class)
     || OM_fetch_word_length(symbol_class) <= BOOT_CLASS_POOL_FIELD)
        return;
    assoc = BOOT_image_association(
                OM_fetch_pointer(BOOT_CLASS_POOL_FIELD, symbol_class),
                "USTable");
    if (assoc == ST_OOP_INVALID)
        return;
    symbol_table_assoc = assoc;
    symbol_table = OM_fetch_pointer(ST_ASSOCIATION_VALUE, assoc);
    if (!OM_is_object(symbol_table))
        return;
    /*
     *  Which String>>hash the image runs decides which bucket a name is in,
     *  and this has to be read from the IMAGE.  string_hash_is_primitive
     *  asks the bootstrap's own class table, which is empty here, so it
     *  answered `no' and every lookup went to the wrong bucket -- missed,
     *  made a second Symbol with the same characters, and installed the
     *  method under a selector nothing could send.
     */
    {
        st_oop      string_class = BOOT_global("String");
        st_oop      dict;
        uint32_t    capacity;
        uint32_t    slot;

        string_hash_kind = 0;
        if (!OM_is_object(string_class))
            return;
        dict = OM_fetch_pointer(ST_CLASS_METHOD_DICT, string_class);
        if (!OM_is_present(dict))
            return;
        /*
         *  Scanned by the key's BYTES rather than by interning `hash' and
         *  comparing identity, which is what method_in_dictionary does.
         *  Interning is what is being made to work here, so asking it now
         *  is a recursion -- and it was one: ensure_symbol_table called
         *  method_in_dictionary called BOOT_intern_symbol called
         *  ensure_symbol_table, until the stack ran out.
         */
        capacity = OM_method_dict_capacity(dict);
        for (slot = 0; slot < capacity; ++slot) {
            st_oop      key = OM_method_dict_key(dict, slot);
            uint32_t    n;

            if (!OM_is_object(key) || OM_pointer_bit(key))
                continue;
            n = OM_fetch_byte_length(key);
            if (n != 4
             || OM_fetch_byte(0, key) != 'h' || OM_fetch_byte(1, key) != 'a'
             || OM_fetch_byte(2, key) != 's' || OM_fetch_byte(3, key) != 'h')
                continue;
            string_hash_kind =
                ST_method_primitive_index(OM_method_dict_value(dict, slot))
                    == ST_PRIMITIVE_STRING_HASH ? 1 : 0;
            break;
        }
    }
    symbol_table_ready = 1;
}

/*
 *  The symbol table as the IMAGE has it right now, and how many buckets it
 *  has.
 *
 *  Not a cached pointer and not USTABLE_BUCKETS.  Symbol class>>basicIntern:
 *  grows USTable when its buckets get long and rehashes every symbol into a
 *  bigger Array (Bugs4 COLL-1: interning was quadratic because 512 buckets
 *  never grew and each new symbol copied its whole bucket).  Both the object
 *  and the bucket count therefore change under this side while it is
 *  running, and both have to be read rather than remembered -- a stale
 *  modulus is worse than a stale pointer, since it silently sends every
 *  lookup to the wrong bucket.
 *
 *  Growing is done with the image's Symbol lock held, and every caller here
 *  holds it too (IMGC_compile and primitive 227 both say so in as many
 *  words), so the read is never of a half-built table.
 */
static st_oop
live_symbol_table(uint32_t *buckets)
{
    st_oop  table;

    if (OM_is_present(symbol_table_assoc)) {
        table = OM_fetch_pointer(ST_ASSOCIATION_VALUE, symbol_table_assoc);
        if (OM_is_object(table))
            symbol_table = table;
    }
    *buckets = OM_is_present(symbol_table)
                   ? OM_fetch_word_length(symbol_table) : 0;
    return symbol_table;
}

st_oop
BOOT_intern_symbol(const char *text, void *user)
{
    return BOOT_intern_symbol_n(text, strlen(text), user);
}

/*
 *  The same, for text of a given length -- a Symbol may hold a NUL.  The
 *  128 single-character Symbols are interned this way: as C strings, the
 *  NUL character's was the empty string, so `(String with: (Character
 *  value: 0)) asSymbol' was #'' (Bugs6 KERNA-11).
 */
st_oop
BOOT_intern_symbol_n(const char *text, size_t n, void *user)
{
    unsigned    i;
    st_oop      s = ST_NIL;
    st_held     held;

    (void) user;
    ensure_symbol_table();
    /*
     *  Compare against the Symbol's own bytes, not a copy.
     *
     *  This kept a parallel C array of the text, 64 bytes per entry, and
     *  compared against that -- so a selector longer than 63 characters never
     *  matched itself, and every mention of it made a NEW Symbol.  The method
     *  was then installed under one Symbol and sent with another, and a
     *  dictionary keyed by identity could not find it.  Fourteen selectors in
     *  the 1983 library are that long, including
     *  subclass:instanceVariableNames:classVariableNames:poolDictionaries:category:
     *  and the whole of BitBlt's setDestForm:...clipRect:, so neither
     *  defining a class from inside the image nor drawing anything worked.
     *
     *  The copy is gone rather than widened.  A second representation of the
     *  same text is a thing to keep in step, and this one had already
     *  drifted; the Symbol itself cannot.
     */
    if (symbol_cache_rooted) {
        long    found = symbol_find(text, n);

        if (found >= 0)
            return symbols[found];
    }
    /*
     *  Then the library's own table, if it exists yet.
     *
     *  The scan above only sees symbols this side made.  Once the image is
     *  running it interns symbols too -- classify:under: sends asSymbol to
     *  every category name -- and those never reach the C table.  Creating
     *  another Symbol with the same characters gives two, and Symbol>>= is
     *  identity, so they are not even equal: a category the image stored
     *  could not be found by a name the compiler read.
     */
    if (symbol_table_ready) {
        uint32_t    buckets;
        st_oop      table  = live_symbol_table(&buckets);
        uint32_t    index;
        st_oop      bucket;
        uint32_t    count;
        uint32_t    b;

        if (buckets == 0)
            goto make_it;
        index  = BOOT_string_hash_of_text(text, n) % buckets;
        bucket = OM_fetch_pointer(index, table);
        count  = OM_is_present(bucket) ? OM_fetch_word_length(bucket) : 0;

        for (b = 0; b < count; ++b) {
            st_oop      candidate = OM_fetch_pointer(b, bucket);
            size_t      k;

            if (!OM_is_present(candidate)
             || OM_fetch_byte_length(candidate) != n)
                continue;
            for (k = 0; k < n; ++k) {
                if (OM_fetch_byte((uint32_t) k, candidate)
                        != (uint8_t) text[k])
                    break;
            }
            if (k == n) {
                /*  Remember it so the next lookup is the quick one.  */
                if (symbol_cache_rooted)
                    symbol_remember(candidate);
                return candidate;
            }
        }
    }

make_it:
    /*
     *  Held until the symbol table has it.  Placing it copies its bucket
     *  into an Array one longer, and that allocation can collect; in a
     *  loaded image nothing else holds the new Symbol -- the C table
     *  below is a root only while an image is being built -- so the
     *  collection freed it and the bucket was given a dead entry.  It is
     *  the compile primitive's window: under a collection forced at every
     *  Array, `Object compile:' of a new selector answered a random object
     *  as the selector and installed the method under it (Bugs07 OM-5, the
     *  `Object compile:' finding).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &s);
    s = OM_instantiate_bytes(BOOT_global("Symbol"), (uint32_t) n);
    if (!OM_is_object(s)) {
        ST_hold_leave(&held);
        return ST_NIL;
    }
    for (i = 0; i < n; ++i)
        OM_store_byte(i, s, (uint8_t) text[i]);
    if (symbol_cache_rooted && symbol_remember(s) && result)
        ++result->symbols_interned;
    /*  Symbols are permanent; nothing else keeps the table alive.  */
    OM_increase_ref(s);
    /*
     *  Once the library has a symbol table, a symbol that is not in it is a
     *  second Symbol with the same characters waiting to happen.
     */
    place_in_symbol_table(s);
    ST_hold_leave(&held);
    return s;
}

st_oop
BOOT_make_string(const char *text, void *user)
{
    (void) user;
    return make_string_object(text);
}

st_oop
BOOT_make_string_n(const char *bytes, size_t length, void *user)
{
    (void) user;
    return make_string_object_n(bytes, length);
}

st_oop
BOOT_make_float(double value, void *user)
{
    /*
     *  A literal Float must be the same shape the interpreter computes, and
     *  in this memory that is IEEE 754 DOUBLE precision: four 16-bit words,
     *  most significant first.  Chapter 30 specifies single, and the Blue
     *  Book build still makes single for that reason -- it loads Xerox's own
     *  image and answers trace2 byte for byte.  This bootstrap builds its own
     *  image and is under no such obligation; see make_float in prim.c for
     *  what twenty-four bits of mantissa was costing the date arithmetic.

     *  What has NOT changed is that the two must agree.  This used to store
     *  the host's double in native word order, which was wrong twice over:
     *  the size disagreed, so a literal and a computed value of the same
     *  number were different shapes; and the order disagreed with the
     *  reader, which takes the words most significant first.  The visible
     *  effect was that 3.5 exponent answered -1060.
     */
    union { double d; uint64_t u; } bits;
    st_oop  p = OM_instantiate_words(BOOT_global("Float"), 4);
    int     i;

    (void) user;
    if (!OM_is_object(p))
        return ST_NIL;
    bits.d = value;
    for (i = 0; i < 4; ++i)
        OM_store_word((uint32_t) i, p,
                      (uint16_t) ((bits.u >> (16 * (3 - i))) & 0xFFFF));
    return p;
}

st_oop
BOOT_make_large_integer(int64_t value, void *user)
{
    /*
     *  A 64-bit object memory has room for these as SmallIntegers, so the
     *  path only matters once a literal exceeds 62 bits.
     */
    uint64_t    magnitude = (value < 0) ? (uint64_t) -value : (uint64_t) value;
    st_oop      big;
    unsigned    bytes = 0;
    unsigned    i;
    uint64_t    scan = magnitude;

    (void) user;
    while (scan) {
        ++bytes;
        scan >>= 8;
    }
    if (bytes == 0)
        bytes = 1;
    /*
     *  The sign is the CLASS, not a bit in the magnitude: 1983 keeps the
     *  bytes unsigned and says which of the two classes it is.  Building a
     *  LargePositiveInteger whatever the sign made `-4611686018427387905'
     *  evaluate to its own negation -- a literal that means the opposite of
     *  what it says, with nothing to see anywhere.  Only literals were
     *  affected, since 0 - n goes through the arithmetic and gets it right.
     */
    big = OM_instantiate_bytes(BOOT_global(value < 0 ? "LargeNegativeInteger"
                                                     : "LargePositiveInteger"),
                               bytes);
    if (!OM_is_object(big))
        return ST_NIL;
    for (i = 0; i < bytes; ++i)
        OM_store_byte(i, big, (uint8_t) ((magnitude >> (i * 8)) & 0xFF));
    return big;
}

/*
 *  A LargeInteger from the literal's own digits.
 *
 *  Multiply-accumulate, and then stored in base 256, which is how 1983
 *  stores them: the bytes are the unsigned magnitude, little end first, and
 *  the sign is the class.  This exists because int64_t is not wide enough to
 *  carry a literal, and silently wrapping one is how `18446744073709551616'
 *  came to answer 0.
 *
 *  The accumulator is sized from the literal rather than fixed.  It was 512
 *  bytes on the stack, and a literal that needed more -- 1,234 decimal
 *  digits and up -- answered nil, which integer_literal handed on as the
 *  literal's value: `1111...1' of 1,300 digits evaluated to nil, under -eval
 *  and under `Compiler evaluate:' alike, with nothing said (found alongside
 *  Bugs5 KERN-6).  Number class>>readFrom: of the same text answered the
 *  right number, so the one reader that disagreed was the compiler's.  A
 *  digit is at most log2 36 = 5.2 bits, so one 32-bit limb per digit is
 *  more than enough room and no literal can run out of it.
 *
 *  The limbs are 32 bits wide and each pass takes as many digits as keep
 *  radix^k within 32 bits -- nine decimal digits a pass instead of one, on
 *  a quarter as many limbs -- because this is quadratic in the length of
 *  the literal and a ten-thousand-digit one is not absurd in a test.
 *
 *  Nil still means failure -- out of memory, or a radix past 36 -- and
 *  integer_literal now says so instead of compiling it as the value.
 */
st_oop
BOOT_make_large_integer_digits(const char *digits, unsigned radix,
                               int negative, void *user)
{
    size_t      n = strlen(digits);
    uint32_t   *limbs;
    size_t      used = 1;
    size_t      bytes;
    size_t      i;
    st_oop      big;

    (void) user;
    if (radix < 2 || radix > 36)
        return ST_NIL;
    limbs = (uint32_t *) calloc(n + 1, sizeof *limbs);
    if (!limbs)
        return ST_NIL;
    while (*digits) {
        uint64_t    multiplier = 1;
        uint64_t    carry = 0;
        int         taken = 0;

        /*  As many digits as fit: radix^k * (2^32 - 1) + carry < 2^64.  */
        while (*digits && multiplier * radix <= 0xFFFFFFFFu) {
            int     d;

            if (*digits >= '0' && *digits <= '9')       d = *digits - '0';
            else if (*digits >= 'A' && *digits <= 'Z')  d = *digits - 'A' + 10;
            else if (*digits >= 'a' && *digits <= 'z')  d = *digits - 'a' + 10;
            else                                        d = -1;
            if (d < 0 || (unsigned) d >= radix)
                break;
            multiplier *= radix;
            carry = carry * radix + (unsigned) d;
            ++digits;
            ++taken;
        }
        if (taken == 0)
            break;
        for (i = 0; i < used; ++i) {
            uint64_t    v = (uint64_t) limbs[i] * multiplier + carry;

            limbs[i] = (uint32_t) v;
            carry    = v >> 32;
        }
        while (carry && used <= n) {
            limbs[used++] = (uint32_t) carry;
            carry >>= 32;
        }
    }
    while (used > 1 && limbs[used - 1] == 0)
        --used;
    bytes = used * 4;
    while (bytes > 1 && ((limbs[(bytes - 1) / 4] >> (((bytes - 1) % 4) * 8))
                         & 0xFF) == 0)
        --bytes;
    big = OM_instantiate_bytes(BOOT_global(negative ? "LargeNegativeInteger"
                                                    : "LargePositiveInteger"),
                               (unsigned) bytes);
    if (OM_is_object(big)) {
        for (i = 0; i < bytes; ++i)
            OM_store_byte((unsigned) i, big,
                          (uint8_t) (limbs[i / 4] >> ((i % 4) * 8)));
    } else {
        big = ST_NIL;
    }
    free(limbs);
    return big;
}

st_oop
BOOT_make_array(st_oop *elements, unsigned count, void *user)
{
    st_oop      array = OM_instantiate_pointers(BOOT_global("Array"), count);
    unsigned    i;

    (void) user;
    if (!OM_is_object(array))
        return ST_NIL;
    for (i = 0; i < count; ++i)
        OM_store_pointer(i, array, elements[i]);
    return array;
}

/*
 *  A literal ByteArray, for #[1 2 3].
 *
 *  ByteArray is an ordinary class in the 1983 library rather than one the
 *  interpreter names, so this looks it up like any other global; a profile
 *  that has not loaded it gets nil and a compile-time complaint rather than
 *  a byte array full of nothing.
 */
st_oop
BOOT_make_byte_array(const uint8_t *bytes, unsigned count, void *user)
{
    st_oop      class_oop = BOOT_global("ByteArray");
    st_oop      array;
    unsigned    i;

    (void) user;
    if (!OM_is_object(class_oop))
        return ST_NIL;
    array = OM_instantiate_bytes(class_oop, count);
    if (!OM_is_object(array))
        return ST_NIL;
    for (i = 0; i < count; ++i)
        OM_store_byte(i, array, bytes[i]);
    return array;
}

/*
 *  An AdditionalMethodState holding a method's pragmas.
 *
 *  Answers nil when the profile has not loaded the class, and the compiler
 *  then leaves the method exactly as it was -- which is the Blue Book case
 *  and keeps its image unchanged.
 */
st_oop
BOOT_make_method_state(st_oop pragmas, void *user)
{
    st_oop  class_oop = BOOT_global("AdditionalMethodState");
    st_oop  state;

    (void) user;
    if (!OM_is_object(class_oop))
        return ST_NIL;
    state = OM_instantiate_pointers(class_oop, 1);
    if (!OM_is_object(state))
        return ST_NIL;
    OM_store_pointer(0, state, pragmas);
    return state;
}

/*  Characters are unique per code point, which is what makes == work.  */
st_oop
BOOT_make_character(unsigned code, void *user)
{
    (void) user;
    return OM_fetch_pointer(code, ST_CHARACTER_TABLE);
}

/*  ----------  Globals  ----------  */

st_oop
BOOT_smalltalk(void)
{
    return smalltalk;
}

/*
 *  Answers ST_OOP_INVALID when the name is unknown -- deliberately not nil.
 *  nil is a perfectly good object, so a caller testing the result with
 *  OM_is_object would take "not found" for "found", which is exactly the
 *  mistake that left every global undefined: define_global saw nil, believed
 *  the binding already existed, and quietly overwrote a field of nil instead
 *  of making one.
 */
/*
 *  The globals live in the image, hanging off Smalltalk, and are searched
 *  there rather than in a table beside it.  A C-side table would go stale
 *  the moment an image was written and read back, since the reload replaces
 *  every object; keeping them in the graph means a reloaded image is as
 *  usable as the one that was built.
 */
static st_oop
global_association(const char *name)
{
    st_oop      associations;
    uint32_t    n;
    uint32_t    i;
    char        text[64];

    /*
     *  Read the bootstrap's own array, not field 0 of Smalltalk.
     *
     *  Smalltalk starts as a placeholder whose first field is this array, and
     *  it is tempting to go through it -- but once install_system_dictionary
     *  turns Smalltalk into a real SystemDictionary, field 0 is the tally and
     *  every global lookup silently answers nothing.  The two views share the
     *  same Association objects, so either sees the other's changes; only the
     *  route to them differs.
     */
    associations = globals_values;
    if (!OM_is_present(associations))
        return ST_OOP_INVALID;
    n = OM_fetch_word_length(associations);
    for (i = 0; i < n; ++i) {
        st_oop  association = OM_fetch_pointer(i, associations);

        if (!OM_is_present(association))
            continue;
        OM_string_of(OM_fetch_pointer(ST_ASSOCIATION_KEY, association),
                     text, sizeof text);
        if (strcmp(text, name) == 0)
            return association;
    }
    return ST_OOP_INVALID;
}

/*
 *  An Association in that Dictionary whose key spells `name'.
 *
 *  Scanned rather than probed by hash, deliberately: probing would mean
 *  writing the image's hash policy a second time in C and keeping it in
 *  step with String>>hash forever.  A SystemDictionary holds a few hundred
 *  entries and this is asked a few dozen times per compile, so the scan is
 *  not something a compile notices.
 *
 *  Comparing BYTES rather than interning the name first matters: this is
 *  reached from interning, and it must not need what it is looking for.
 */
static st_oop
association_in_slots(st_oop object, const char *name, size_t length)
{
    uint32_t    slots;
    uint32_t    i;

    if (!OM_is_object(object) || !OM_pointer_bit(object))
        return ST_OOP_INVALID;
    slots = OM_fetch_word_length(object);
    for (i = 0; i < slots; ++i) {
        st_oop      slot = OM_fetch_pointer(i, object);
        st_oop      key;
        uint32_t    n;
        uint32_t    k;

        if (!OM_is_object(slot) || !OM_pointer_bit(slot)
         || OM_fetch_word_length(slot) < 2)
            continue;
        key = OM_fetch_pointer(ST_ASSOCIATION_KEY, slot);
        if (!OM_is_object(key) || OM_pointer_bit(key))
            continue;
        n = OM_fetch_byte_length(key);
        if (n != (uint32_t) length)
            continue;
        for (k = 0; k < n; ++k) {
            if (OM_fetch_byte(k, key) != (uint8_t) name[k])
                break;
        }
        if (k == n)
            return slot;
    }
    return ST_OOP_INVALID;
}

st_oop
BOOT_image_association(st_oop dictionary, const char *name)
{
    size_t      length = strlen(name);
    st_oop      found;
    uint32_t    slots;
    uint32_t    i;

    found = association_in_slots(dictionary, name, length);
    if (found != ST_OOP_INVALID)
        return found;

    /*
     *  And one level in, because a Dictionary is not one shape.
     *
     *  1983's HashedCollection keeps its entries in its OWN indexed slots,
     *  which is what the scan above walks.  Pharo's keeps them in an `array'
     *  instance variable -- and profiles/pharo-collections.profile
     *  substitutes Pharo's Dictionary, which SystemDictionary inherits from,
     *  so in that image Smalltalk itself is the second shape.  Looking one
     *  slot deeper reads both without knowing which is which: every global
     *  in that profile came back `undeclared', including String.
     *
     *  One level only.  The entries are Associations, which are two fields
     *  and not collections, so there is nothing below them to look at.
     */
    if (!OM_is_object(dictionary) || !OM_pointer_bit(dictionary))
        return ST_OOP_INVALID;
    slots = OM_fetch_word_length(dictionary);
    for (i = 0; i < slots; ++i) {
        found = association_in_slots(OM_fetch_pointer(i, dictionary),
                                     name, length);
        if (found != ST_OOP_INVALID)
            return found;
    }
    return ST_OOP_INVALID;
}

/*
 *  The VALUE of a global, by name, from the image.  A convenience over
 *  BOOT_image_association for the callers that want the object rather than
 *  the binding.
 */
st_oop
BOOT_global_value_named(const char *name)
{
    st_oop  association = BOOT_image_association(ST_SMALLTALK, name);

    if (association == ST_OOP_INVALID)
        return ST_NIL;
    return OM_fetch_pointer(ST_ASSOCIATION_VALUE, association);
}

st_oop
BOOT_global(const char *name)
{
    st_oop  association = global_association(name);

    /*
     *  Not in the bootstrap's array, which means this process LOADED an
     *  image rather than building one: globals_values is the table this
     *  side filled while making an image and there is none here.
     *
     *  Everything under BOOT_ that makes an object asks this for the class
     *  to make it of -- BOOT_make_string, BOOT_make_float, the Symbol in
     *  BOOT_intern_symbol -- so without the fallback they answered objects
     *  whose class is nil, which print as a bare oop and understand
     *  nothing.  It went unnoticed for as long as nothing compiled in a
     *  loaded image, which is exactly what routing the image's compiler
     *  through this one changes.
     */
    if (association == ST_OOP_INVALID)
        association = BOOT_image_association(ST_SMALLTALK, name);

    if (association == ST_OOP_INVALID)
        return ST_NIL;
    return OM_fetch_pointer(ST_ASSOCIATION_VALUE, association);
}

/*  Defined with the pool bindings, below.  */
#define NO_POOL_BINDING ((unsigned) -1)
static unsigned     unadopted_pool_binding(const char *name);
static st_oop       enter_pool_binding(unsigned j, st_oop value);

/*
 *  Globals live in an Association each, because that is what a compiled
 *  method's literal frame holds: the method points at the binding, not the
 *  value, so reassigning a global is visible to code already compiled.
 *
 *  A name a pooled class's method met first is bound already, but not as a
 *  global (Bugs08 COMP-17: see pool_bindings).  When the global is then
 *  defined -- the pool itself by install_pools, DefaultTextStyle by
 *  install_text_style, or by a method outside every pool naming it as the
 *  compiler goes -- that binding becomes the global, because the methods
 *  compiled against it must see the value.  A fresh Association beside it
 *  left them reading nil: Text class>>initialize says `TextConstants at:
 *  #Space put:' in a class that shares TextConstants, and with the global
 *  TextConstants made separately by a method elsewhere it sent at:put: to
 *  nil and nine initializers after it failed.  So a name both sides use is
 *  one binding, in the pool and in Smalltalk, as it always was; a name only
 *  a pool's classes use is the pool's alone.
 */
static st_oop
define_global(const char *name, st_oop value)
{
    st_oop      association = global_association(name);
    st_oop      key;
    st_held     held;
    unsigned    pending = unadopted_pool_binding(name);

    if (association != ST_OOP_INVALID) {
        OM_store_pointer(ST_ASSOCIATION_VALUE, association, value);
        return association;
    }
    /*
     *  The value is often the caller's fresh object -- the Display, the
     *  Processor, a pool the image just answered -- and the binding array's
     *  growth, the name's Symbol and the Association are all allocations
     *  made before it is stored (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &value);
    /*
     *  Grow the binding array when it fills.
     *
     *  It starts at GLOBALS_FIRST and doubles, rather than starting small and
     *  growing, because its size is visible: it is an object IN the image,
     *  and a Blue Book build must produce the same image it always has.  The
     *  1983 library needs about three hundred bindings, so it never grows at
     *  all and nothing moves; a Pharo-scale one grows and the image is a
     *  different image anyway.
     */
    if (global_count >= OM_fetch_word_length(globals_values)) {
        uint32_t    have = OM_fetch_word_length(globals_values);
        st_oop      grown = OM_instantiate_pointers(ST_NIL, have * 2);
        uint32_t    i;

        if (!OM_is_object(grown)) {
            boot_fail("out of memory for global number %u", global_count + 1);
            ST_hold_leave(&held);
            return ST_NIL;
        }
        for (i = 0; i < have; ++i)
            OM_store_pointer(i, grown, OM_fetch_pointer(i, globals_values));
        OM_increase_ref(grown);
        /*
         *  Republish through Smalltalk while it is still the placeholder
         *  whose field 0 is this array.  Once install_system_dictionary has
         *  swapped in a real SystemDictionary that field means something
         *  else, and this array is the bootstrap's private view.
         */
        if (OM_is_present(smalltalk)
         && OM_fetch_pointer(0, smalltalk) == globals_values)
            OM_store_pointer(0, smalltalk, grown);
        OM_decrease_ref(globals_values);
        globals_values = grown;
    }
    if (pending != NO_POOL_BINDING) {
        ST_hold_leave(&held);
        return enter_pool_binding(pending, value);
    }
    key         = BOOT_intern_symbol(name, NULL);
    /*
     *  Association itself may not exist yet during the earliest steps, so a
     *  binding made then carries a nil class, and adopt_associations gives
     *  it one once there is one to give.
     */
    association = OM_instantiate_pointers(BOOT_global("Association"), 2);
    ST_hold_leave(&held);
    if (!OM_is_object(association))
        return ST_OOP_INVALID;
    OM_increase_ref(association);
    OM_store_pointer(ST_ASSOCIATION_KEY, association, key);
    OM_store_pointer(ST_ASSOCIATION_VALUE, association, value);
    OM_store_pointer(global_count, globals_values, association);
    ++global_count;
    return association;
}

/*
 *  Names the library used before anything defined them.  A real Smalltalk
 *  fileIn does the same thing: an unknown capitalised identifier becomes a
 *  binding in Undeclared, so the method compiles and the reference is live
 *  the moment something assigns to the name.  Without it the 1983 library
 *  cannot load at all -- Sensor, Display, Transcript and Processor are all
 *  built when an image is made, long after the code that uses them.
 *
 *  They are counted and can be listed, because "undeclared" is a fact worth
 *  seeing.  A typo becomes a global here exactly as it would in 1983.
 *
 *  Each name once, and every one of them.  A name was recorded at every
 *  reference that reached the end of the lookup, and a name bound for a
 *  pool rather than made a global reaches it again from the next class
 *  that does not share the pool -- the st2026 profile listed Transcript
 *  three times and TextConstants twice, and before Bugs08 COMP-17 put the
 *  pools first a Pharo pool's variables were most of the list, 160 of
 *  pharo-time's 243 (Bugs08 COMP-27, COMP-31).  And the list stopped
 *  growing at 256, so a larger package's count was short as well.  The
 *  line the manual explains as "names referenced but never defined" is
 *  only worth reading if a typo in it is one name among the real ones.
 */
static char       (*undeclared_names)[64];
static unsigned     undeclared_capacity;
static unsigned     undeclared_count;
static unsigned     undeclared_lowercase;

/*  Record NAME as undeclared, unless it is already.  */
static void
note_undeclared(const char *name)
{
    unsigned    i;

    for (i = 0; i < undeclared_count; ++i)
        if (strncmp(undeclared_names[i], name, 63) == 0)
            return;
    if (undeclared_count == undeclared_capacity) {
        unsigned    want  = undeclared_capacity ? undeclared_capacity * 2 : 128;
        void       *grown = realloc(undeclared_names,
                                    want * sizeof *undeclared_names);

        if (!grown)
            return;                 /*  the report is short; the build is not  */
        undeclared_names    = grown;
        undeclared_capacity = want;
    }
    snprintf(undeclared_names[undeclared_count], sizeof undeclared_names[0],
             "%.63s", name);
    ++undeclared_count;
    if (!(name[0] >= 'A' && name[0] <= 'Z'))
        ++undeclared_lowercase;
}

/*
 *  Bindings that belong in a pool dictionary.
 *
 *  A pool's names are referenced by methods compiled long before anything
 *  puts values in the pool -- TextConstants is filled by Text class>>
 *  initialize, which cannot run until every class exists.  So the binding is
 *  created when the name is first seen and the SAME Association is put into
 *  the pool afterwards.  Dictionary>>at:put: updates an existing element's
 *  value in place rather than replacing it, so when the initializer finally
 *  runs, the methods are already pointing at the binding it sets.
 *
 *  Creating a second Association instead -- which is what happens if the
 *  pool is simply left empty -- leaves every compiled reference reading nil
 *  for ever, and nothing says so.
 */
static struct {
    st_oop          association;
    char            pool[64];
    char            name[64];
    unsigned char   adopted;        /*  a global too: see define_global  */
    unsigned char   claimed;        /*  its pool's initializer set it  */
    unsigned char   referenced;     /*  a method still holds it  */
} pool_bindings[512];
static unsigned     pool_binding_count;

/*  The references repoint_to_pools moved, for its note; see there.  */
static unsigned     rebound_references;
static char         rebound_list[256];

/*
 *  NOT GLOBALS (Bugs08 COMP-17).
 *
 *  Such a binding used to be made with define_global, so every name a
 *  pooled class met first -- Space, Tab, CR, Bold, Cut, Paste, Read, Write
 *  and seventy-odd more -- was a Smalltalk global as well as a pool
 *  variable, the two sharing one Association.  `Smalltalk includesKey:
 *  #Space' was true, a class called Space could not be defined at run time
 *  (`Space already exists!  Proceed will store over it', and proceeding
 *  stored over the pool variable for the whole system), and a package that
 *  defined one at bootstrap made it what every TextConstants method's
 *  `Space' meant: paragraph composition raised and no file could be
 *  written.  In 1983 and in Pharo a pool variable lives in its pool only.
 *
 *  So the binding is made here and kept out of the globals.  It becomes a
 *  global only when something defines that global -- install_pools making
 *  the pool itself, install_text_style the default style, a method outside
 *  every pool naming it -- or when, the initializers done, no pool has
 *  claimed it and a method still holds it.  See define_global and
 *  settle_pool_bindings.
 */
static int          system_dictionary_installed;

static st_oop       lookup_in_chain(st_oop class_oop, const char *selector);
static int          run_method_with(st_oop method, st_oop receiver,
                                    st_oop *args, unsigned argc,
                                    uint64_t budget);

/*
 *  The first binding of that name neither the globals nor a pool has, or
 *  NO_POOL_BINDING.
 */
static unsigned
unadopted_pool_binding(const char *name)
{
    unsigned    j;

    for (j = 0; j < pool_binding_count; ++j)
        if (!pool_bindings[j].adopted && !pool_bindings[j].claimed
         && strcmp(pool_bindings[j].name, name) == 0)
            return j;
    return NO_POOL_BINDING;
}

/*
 *  Make pool binding j a global with the value given, in the slot
 *  define_global has made room for.  Once Smalltalk is a real
 *  SystemDictionary that array is only the bootstrap's view of it, so the
 *  image is told as well: its add: files the very Association given it.
 */
static st_oop
enter_pool_binding(unsigned j, st_oop value)
{
    st_oop      association = pool_bindings[j].association;

    pool_bindings[j].adopted = 1;
    OM_store_pointer(ST_ASSOCIATION_VALUE, association, value);
    OM_store_pointer(global_count, globals_values, association);
    ++global_count;
    if (system_dictionary_installed) {
        st_oop  add_to = lookup_in_chain(OM_fetch_class(ST_SMALLTALK), "add:");

        if (OM_is_present(add_to))
            run_method_with(add_to, ST_SMALLTALK, &association, 1, 2000000);
    }
    return association;
}

/*
 *  Which protocol each method belongs to.
 *
 *  The Browser's third pane is the protocol list, and it comes from the
 *  class's organization -- an object every class has and none of ours had.
 *  The information is in the sources, in the "methodsFor:" that introduces
 *  each run of methods, and it went past unread until now.
 */
static struct {
    unsigned    class_index;
    int         class_side;
    st_oop      selector;
    char        protocol[64];
} *method_protocols;
static unsigned     method_protocol_count;
static unsigned     method_protocol_capacity;

/*
 *  What each class says about itself.
 *
 *  Collected while the sources are read and installed at the end, once the
 *  organizations exist -- a comment lives in the class's ClassOrganizer, so
 *  there is nowhere to put one until install_class_organization has run.
 *
 *  Nothing installed them at all until now: `Set comment' answered '' in an
 *  image whose Set.stClass plainly holds `Set comment: ''I am an unordered
 *  collection of elements that are not duplicated in me.'''', and 0 of the
 *  373 classes had one.  Both readers deliver the text here -- see
 *  chunk_class_comment and TONEL_read in src/compiler -- and only the store
 *  was missing.
 */
static struct {
    char       *class_name;
    int         class_side;
    char       *text;
} *class_comments;
static unsigned     class_comment_count;
static unsigned     class_comment_capacity;

/*
 *  Every method's source, in one buffer, in chunk format.
 *
 *  Smalltalk-80 does not keep source in the image: a CompiledMethod carries
 *  a position into a sources file, and the Browser reads the chunk there.
 *  Nothing says the stream has to be a file -- RemoteString asks it only to
 *  position: and nextChunk, which any PositionableStream does -- so the
 *  sources live in a String and the image reads them the ordinary way.
 */
/*
 *  Where method source is kept, and why there is more than one of it.
 *
 *  Chapter 27 puts a method's source location in the last three bytes of
 *  the CompiledMethod: twenty-two bits of position and, above them, two
 *  bits naming one of four files.  Convention gives 1 to .sources and 2 to
 *  .changes, so a build that outgrows one file spills into 3 and then 4.
 *
 *  Two things about that trailer are load-bearing and were not respected.
 *
 *  Twenty-two bits is 4,194,303, and beyond it the position simply would
 *  not fit -- so the old code STORED NOTHING and said nothing, which is the
 *  worst of the available behaviours: every method past the boundary loses
 *  its source and the Browser shows an empty pane with no explanation.  The
 *  1983 library is 1.4 MB and never came near it; a Pharo-scale one does.
 *  It is now reported, and there are three files rather than one.
 *
 *  And position ZERO means "no source" to CompiledMethod>>getSource, so
 *  whatever landed at offset 0 was invisible.  Exactly one method did --
 *  the first one compiled, ArrayedCollection class>>new -- and it has been
 *  sourceless since the bootstrap was written.  A single filler byte at the
 *  front of each file means nothing starts at zero.
 */
#define SOURCE_FILES        4
#define SOURCE_CHANGES      1       /*  index 2 to the image; stays empty  */
/*
 *  62 << 16 rather than the full 22 bits: setSourcePosition:inFile: warns
 *  on the Transcript above that, and a build that prints "Source file is
 *  getting full" thousands of times has told nobody anything.
 */
#define SOURCE_FILE_LIMIT   (62u << 16)

typedef struct {
    char       *text;
    size_t      length;
    size_t      capacity;
} source_file;

static source_file  source_files[SOURCE_FILES];
static unsigned     source_current;     /*  which file is being filled  */
static unsigned     source_overflowed;  /*  methods that lost their source */

/*  Kept for the code that reports on the whole of it.  */
#define source_text     (source_files[0].text)
#define source_length   (source_files[0].length)

unsigned
BOOT_undeclared(const char **names, unsigned max)
{
    unsigned    i;

    for (i = 0; i < undeclared_count && i < max; ++i)
        names[i] = undeclared_names[i];
    return undeclared_count;
}

/*  Defined below, once the class table and method_sends are in scope.  */
static unsigned readers_of_literal(st_oop literal, char *out, size_t out_len);

static boot_class *find_class(const char *name);

/*
 *  A class variable is shared by a class, its metaclass and all their
 *  subclasses, so it is found by walking the superclass chain.  It shadows a
 *  global of the same name, which is the point: several classes in the 1983
 *  library have a class variable spelled like something in Smalltalk.
 */
static st_oop
class_variable_association(boot_class *c, const char *name, unsigned depth)
{
    unsigned    i;

    if (!c || depth > 64)
        return ST_OOP_INVALID;
    for (i = 0; i < c->cvars.count; ++i) {
        if (strcmp(c->cvars.items[i], name) != 0)
            continue;
        if (c->cvar_assoc[i] == 0) {
            st_oop  key = BOOT_intern_symbol(name, NULL);
            st_oop  assoc = OM_instantiate_pointers(BOOT_global("Association"),
                                                    2);

            if (!OM_is_object(assoc))
                return ST_OOP_INVALID;
            OM_increase_ref(assoc);
            OM_store_pointer(ST_ASSOCIATION_KEY, assoc, key);
            OM_store_pointer(ST_ASSOCIATION_VALUE, assoc, ST_NIL);
            c->cvar_assoc[i] = assoc;
        }
        return c->cvar_assoc[i];
    }
    if (!c->superclass[0] || strcmp(c->superclass, "nil") == 0)
        return ST_OOP_INVALID;
    return class_variable_association(find_class(c->superclass), name,
                                      depth + 1);
}

/*
 *  The pools c and its superclasses share, nearest first, each given to
 *  visit with the boot_class that is a Pharo pool (a SharedPool subclass
 *  whose class variables are the pool) or NULL for a 1983 Dictionary pool.
 *  Stops at the first visit that answers a binding, and answers it.
 */
typedef st_oop (*pool_visitor)(const char *pool, boot_class *pool_class,
                               const char *name, void *data);

static st_oop
visit_pools(boot_class *c, const char *name, pool_visitor visit, void *data)
{
    unsigned    depth = 0;

    while (c && depth++ < 64) {
        unsigned    p;

        for (p = 0; p < c->pools.count; ++p) {
            st_oop  found = visit(c->pools.items[p],
                                  find_class(c->pools.items[p]), name, data);

            if (found != ST_OOP_INVALID)
                return found;
        }
        if (!c->superclass[0] || strcmp(c->superclass, "nil") == 0)
            break;
        c = find_class(c->superclass);
    }
    return ST_OOP_INVALID;
}

/*  A Pharo pool's class variable of that name.  */
static st_oop
pool_class_variable(const char *pool, boot_class *pool_class,
                    const char *name, void *data)
{
    (void) pool;
    (void) data;
    if (!pool_class)
        return ST_OOP_INVALID;
    return class_variable_association(pool_class, name, 0);
}

/*  A binding already made for that name and that Dictionary pool.  */
static st_oop
pending_pool_binding(const char *pool, boot_class *pool_class,
                     const char *name, void *data)
{
    unsigned    j;

    (void) data;
    if (pool_class)
        return ST_OOP_INVALID;
    for (j = 0; j < pool_binding_count; ++j)
        if (strcmp(pool_bindings[j].pool, pool) == 0
         && strcmp(pool_bindings[j].name, name) == 0)
            return pool_bindings[j].association;
    return ST_OOP_INVALID;
}

/*
 *  What a pool holds for name while methods are being compiled: a Pharo
 *  pool's class variable, or for a 1983 Dictionary pool, which is empty
 *  until its initializer runs, the binding made for an earlier method.
 */
static st_oop
pool_binding_now(const char *pool, boot_class *pool_class,
                 const char *name, void *data)
{
    if (pool_class)
        return pool_class_variable(pool, pool_class, name, data);
    return pending_pool_binding(pool, pool_class, name, data);
}

/*
 *  Whether c or a superclass shares a pool.  Most classes do not, and
 *  every global a method names asks, so the last answer is kept: the
 *  compiler asks about one class many times running.
 */
static int
class_shares_pools(boot_class *c)
{
    static boot_class  *asked;
    static int          answer;
    boot_class         *k = c;
    unsigned            depth = 0;

    if (c == asked)
        return answer;
    answer = 0;
    while (k && depth++ < 64) {
        if (k->pools.count > 0) {
            answer = 1;
            break;
        }
        if (!k->superclass[0] || strcmp(k->superclass, "nil") == 0)
            break;
        k = find_class(k->superclass);
    }
    asked = c;
    return answer;
}

/*
 *  The nearest 1983 Dictionary pool c shares, as an Association whose key
 *  is never read -- only whether there is one, and its name, matter.
 */
static st_oop
first_dictionary_pool(const char *pool, boot_class *pool_class,
                      const char *name, void *data)
{
    (void) name;
    if (pool_class)
        return ST_OOP_INVALID;
    *(const char **) data = pool;
    return ST_NIL;
}

st_oop
BOOT_lookup_global(const char *name, void *user)
{
    st_oop      association;
    boot_class *c = (boot_class *) user;

    /*
     *  user is the class whose method is being compiled, when there is one.
     *  Class variables are in scope there and nowhere else, which is why the
     *  compiler asks through this one hook rather than being told up front.
     */
    association = class_variable_association(c, name, 0);
    if (association != ST_OOP_INVALID)
        return association;

    /*
     *  Then the class's pools, and only then Smalltalk -- the order of the
     *  image's own compiler (image_compile.c) and of 1983's Encoder.  It
     *  was the other way round, and with a binding for every pool name in
     *  Smalltalk too, the two orders agreed; now that a pool variable is
     *  not a global (Bugs08 COMP-17), a name already bound for a pool has
     *  to be found before a global of the same name.
     *
     *  A Pharo pool is a CLASS, not a Dictionary.
     *
     *  1983 pools are Dictionary globals -- TextConstants is one -- and the
     *  machinery below was built for those.  Pharo declares
     *  `#pools : ['ChronologyConstants']' where ChronologyConstants is a
     *  SharedPool subclass whose CLASS VARIABLES are the pool, so its names
     *  have to resolve to that class's class variables and not to fresh
     *  globals.
     *
     *  Resolving them as globals left every one of them nil: Epoch,
     *  SecondsInDay and the rest.  The pool class's own initializer then
     *  assigned to its class variables, which nothing was reading, and
     *  `DateAndTime now' arrived at `nil * 1000' -- reported as
     *  "Message not understood: generality", two layers from the cause.
     *
     *  A Dictionary pool is empty until its initializer runs, so all there
     *  is to find in one now is a binding made for an earlier method.
     */
    if (c && class_shares_pools(c)) {
        association = visit_pools(c, name, pool_binding_now, NULL);
        if (association != ST_OOP_INVALID)
            return association;
    }

    association = global_association(name);
    if (association != ST_OOP_INVALID)
        return association;
    /*
     *  Lower-case names get the same treatment, because the 1983 sources
     *  need it.  FillInTheBlank class>>request:initialAnswer: ends
     *
     *      action: [:response | response]
     *      initialAnswer: aString.
     *      ^response
     *
     *  where response is a block argument being read from the method that
     *  encloses it -- so the method always answers nil.  That text is in
     *  Xerox's own Smalltalk-80.sources verbatim, so it shipped: their
     *  compiler put the name in Undeclared and carried on, and refusing it
     *  here would mean refusing to load the library Xerox actually released.
     *  They are counted apart from the capitalised ones, which are ordinary
     *  forward references to globals an image build creates.
     */
    note_undeclared(name);
    /*
     *  A capitalised name first seen while compiling a class that shares a
     *  Dictionary pool is probably one of that pool's.  Bind it, remember
     *  the binding so install_pools can put it where the pool's own
     *  initializer will find it, and keep it out of Smalltalk (Bugs08
     *  COMP-17): settle_pool_bindings makes it a global afterwards if no
     *  pool turns out to hold it.
     */
    {
        const char *pool = NULL;

        if (c && (name[0] >= 'A' && name[0] <= 'Z')
         && pool_binding_count < 512 && class_shares_pools(c)
         && visit_pools(c, name, first_dictionary_pool, &pool)
                != ST_OOP_INVALID) {
            st_oop  key = BOOT_intern_symbol(name, NULL);
            st_oop  assoc = OM_instantiate_pointers(BOOT_global("Association"),
                                                    2);

            if (!OM_is_object(assoc))
                return ST_OOP_INVALID;
            OM_increase_ref(assoc);
            OM_store_pointer(ST_ASSOCIATION_KEY, assoc, key);
            OM_store_pointer(ST_ASSOCIATION_VALUE, assoc, ST_NIL);
            memset(&pool_bindings[pool_binding_count], 0,
                   sizeof pool_bindings[0]);
            pool_bindings[pool_binding_count].association = assoc;
            snprintf(pool_bindings[pool_binding_count].pool, 64, "%.63s",
                     pool);
            snprintf(pool_bindings[pool_binding_count].name, 64, "%.63s",
                     name);
            ++pool_binding_count;
            return assoc;
        }
    }
    return define_global(name, ST_NIL);
}

/*  ----------  Class construction  ----------  */

static boot_class *
find_class(const char *name)
{
    unsigned    i;

    for (i = 0; i < class_count; ++i) {
        if (strcmp(classes[i].name, name) == 0)
            return &classes[i];
    }
    return NULL;
}

static boot_trait *
find_trait(const char *name)
{
    unsigned    i;

    for (i = 0; i < trait_count; ++i) {
        if (strcmp(traits[i].name, name) == 0)
            return &traits[i];
    }
    return NULL;
}

static boot_trait *
new_trait_entry(void)
{
    if (trait_count == trait_capacity) {
        unsigned    want  = trait_capacity ? trait_capacity * 2 : 16;
        void       *grown = realloc(traits, want * sizeof *traits);

        if (!grown)
            return NULL;
        traits = grown;
        memset(traits + trait_capacity, 0,
               (want - trait_capacity) * sizeof *traits);
        trait_capacity = want;
    }
    return &traits[trait_count++];
}

static int
trait_add_method(boot_trait *t, int class_side, const char *category,
                 const char *source, const char *file,
                 const st_source_lines *lines, int dialect)
{
    trait_method   *m;

    if (t->method_count == t->method_capacity) {
        unsigned    want  = t->method_capacity ? t->method_capacity * 2 : 16;
        void       *grown = realloc(t->methods, want * sizeof *t->methods);

        if (!grown)
            return 0;
        t->methods = grown;
        memset(t->methods + t->method_capacity, 0,
               (want - t->method_capacity) * sizeof *t->methods);
        t->method_capacity = want;
    }
    m = &t->methods[t->method_count];
    m->source = strdup(source);
    m->file   = strdup(file ? file : "");
    if (!m->source || !m->file) {
        free(m->source);
        free(m->file);
        memset(m, 0, sizeof *m);
        return 0;
    }
    m->lines      = *lines;
    m->class_side = class_side;
    m->dialect    = dialect;
    snprintf(m->category, sizeof m->category, "%.63s",
             category ? category : "");
    ++t->method_count;
    return 1;
}

static void
free_traits(void)
{
    unsigned    i;
    unsigned    k;

    for (i = 0; i < trait_count; ++i) {
        for (k = 0; k < traits[i].method_count; ++k) {
            free(traits[i].methods[k].source);
            free(traits[i].methods[k].file);
        }
        free(traits[i].methods);
    }
    free(traits);
    traits         = NULL;
    trait_count    = 0;
    trait_capacity = 0;
}

/*
 *  The format word, in the layout derived from the 1983 image itself:
 *  bit 15 pointers, bit 14 not-bytes, bit 13 indexable, bits 1..11 the count
 *  of named instance variables.  It is a SmallInteger, so the low bit is the
 *  tag and every field sits one place higher than its nominal position.
 */
static st_oop
make_format(unsigned fixed, int pointers, int indexable, int bytes, int weak,
            int ephemeron)
{
    uint64_t    bits = 1;               /*  SmallInteger tag  */

    if (pointers)
        bits |= (uint64_t) 1 << 15;
    if (!bytes)
        bits |= (uint64_t) 1 << 14;
    if (indexable)
        bits |= (uint64_t) 1 << 13;
    /*
     *  Bit 12 is the one the Blue Book leaves between the indexable flag
     *  and the instance size, and it is where "weak" goes -- so a weak
     *  class is an ordinary class to everything that does not ask.
     */
    if (weak)
        bits |= (uint64_t) 1 << 12;
    /*
     *  Bit 16 is above the whole Blue Book layout, which is where an
     *  ephemeron has to go: 13, 14 and 15 are taken and 12 is weak's.  A
     *  1983 format word never sets it, so an old class reads as ordinary.
     */
    if (ephemeron)
        bits |= (uint64_t) 1 << 16;
    bits |= (uint64_t) (fixed & 0x7FF) << 1;
    return (st_oop) bits;
}

/*  Behavior's own instance variables, which every class object begins with. */
#define CLASS_SUPERCLASS        0
#define CLASS_METHOD_DICT       1
#define CLASS_FORMAT            2
#define CLASS_SUBCLASSES        3
#define CLASS_INSTANCE_VARS     4
#define CLASS_ORGANIZATION      5
#define CLASS_ORGANIZATION      5
#define CLASS_NAME              6
#define CLASS_POOL              7
#define CLASS_SHARED_POOLS      8
#define CLASS_FIXED_FIELDS      9
/*
 *  Slack in the classes the interpreter names by fixed pointer, for their
 *  class-side instance variables.  The most any class in the 1983 library
 *  declares is six.
 */
#define CLASS_PLACEHOLDER_EXTRA 16

#define METACLASS_THIS_CLASS    6
#define METACLASS_FIXED_FIELDS  7

/*
 *  Whether the names a class declares are names it may declare (Bugs08
 *  COMP-13): each one a name, none of the six the language defines, none
 *  inherited and none declared twice.  `names' are the class's own, and
 *  the first `inherited' of `all' are what its superclasses declare.
 *
 *  The image refuses all of these when a class is defined at run time --
 *  `x is reserved (maybe in a superclass)' -- and the bootstrap took them
 *  as given.  A package built a class with two slots called x, where the
 *  second is dead weight no method can reach, or a slot called self, or
 *  '3x', laid out and unusable.  So the class is refused, by name, as a
 *  superclass cycle and a class defined twice are.
 */
static int
declared_names_are_new(const boot_class *c, const name_list *names,
                       const name_list *all, unsigned inherited,
                       const char *what)
{
    unsigned    i;
    unsigned    j;

    for (i = 0; i < names->count; ++i) {
        const char *name = names->items[i];
        const char *p    = name;

        if (!isalpha((unsigned char) *p) && *p != '_') {
            boot_fail("class %s declares the %s '%s', which is not a name",
                      c->name, what, name);
            return 0;
        }
        for (; *p; ++p) {
            if (!isalnum((unsigned char) *p) && *p != '_') {
                boot_fail("class %s declares the %s '%s', which is not a "
                          "name", c->name, what, name);
                return 0;
            }
        }
        if (strcmp(name, "self") == 0 || strcmp(name, "super") == 0
         || strcmp(name, "thisContext") == 0 || strcmp(name, "nil") == 0
         || strcmp(name, "true") == 0 || strcmp(name, "false") == 0) {
            boot_fail("class %s declares the %s %s, which is reserved",
                      c->name, what, name);
            return 0;
        }
        for (j = 0; j < inherited && j < all->count; ++j) {
            if (strcmp(all->items[j], name) == 0) {
                boot_fail("class %s declares the %s %s, which it inherits",
                          c->name, what, name);
                return 0;
            }
        }
        for (j = 0; j < i; ++j) {
            if (strcmp(names->items[j], name) == 0) {
                boot_fail("class %s declares the %s %s twice",
                          c->name, what, name);
                return 0;
            }
        }
    }
    return 1;
}

/*
 *  Resolve a class's full instance-variable list by walking to the root and
 *  concatenating on the way back down.  The order is what the compiler
 *  assigns indices from, so it has to match what the interpreter expects:
 *  inherited variables first, in superclass order.
 */
static int
resolve_ivars(boot_class *c, unsigned depth)
{
    boot_class *super;
    unsigned    i;

    if (c->resolved)
        return 1;
    if (depth > 64) {
        boot_fail("class %s has a cycle in its superclass chain", c->name);
        return 0;
    }
    c->all_ivars.count = 0;
    if (c->superclass[0] && strcmp(c->superclass, "nil") != 0) {
        super = find_class(c->superclass);
        if (!super) {
            boot_fail("class %s has an unknown superclass %s", c->name,
                      c->superclass);
            return 0;
        }
        if (!resolve_ivars(super, depth + 1))
            return 0;
        for (i = 0; i < super->all_ivars.count; ++i) {
            name_list_add(&c->all_ivars, super->all_ivars.items[i]);
        }
        /*
         *  Metaclasses form their own chain, parallel to the classes': the
         *  metaclass of a subclass inherits from the metaclass of its
         *  superclass.  So a class method of Form sees the class-side
         *  instance variables of DisplayMedium, Object and so on.
         */
        for (i = 0; i < super->all_class_ivars.count; ++i) {
            name_list_add(&c->all_class_ivars,
                          super->all_class_ivars.items[i]);
        }
        /*
         *  Shape is inherited unless the subclass declares its own -- and
         *  with it the weak and ephemeron bits, which are as much a part
         *  of the shape as the indexed words beside them (Bugs08
         *  KERNB-17).  Only the three words were copied, so a Tonel class
         *  under WeakArray with no #type of its own was a strong variable
         *  class, and one under an ephemeron class an ordinary object:
         *  the whole reason for subclassing either, letting the referents
         *  go, silently stopped.  Pharo's class builder takes the
         *  superclass's layout when a definition names none, and the
         *  image's own subclass: now gives the bit (ClassDescription>>
         *  subclassOf:oldClass:...); TonelReader reads such a header the
         *  same way.  A subclass that declares a shape -- `#type :
         *  'variable'' under WeakArray -- has that shape and no bit.
         */
        /*
         *  A shape the subclass declares has to be one its superclass's
         *  indexed part can be extended to, by the rules 1983's
         *  variableSubclass:, variableByteSubclass: and
         *  variableWordSubclass: apply, which TonelReader goes through at
         *  run time (Bugs11 COMP-4).  The bootstrap took the declared
         *  `#type' as given, so a package could ship a class every
         *  bootstrap built and `TonelReader loadFile:' of the same file
         *  refused -- and what was built was broken far from its
         *  definition: a pointer-indexed subclass of String inherited
         *  methods written for bytes, and printString, hash and copy
         *  raised `+ sent to nil'.  The other half of 1983's rule, no
         *  bytes or words under named fields, is the check below that
         *  Bugs10 KERNB-10 put in.  The sentences are 1983's, with the
         *  class and its superclass named.
         */
        if (c->indexable && super->indexable) {
            const char *refused = NULL;

            if (c->bytes && super->words)
                refused = "a byte subclass of a class with word fields";
            else if (c->bytes && !super->bytes)
                refused = "a byte subclass of a class with pointer fields";
            else if (c->words && super->bytes)
                refused = "a word subclass of a class with byte fields";
            else if (c->words && !super->words)
                refused = "a word subclass of a class with pointer fields";
            else if (!c->bytes && !c->words && (super->bytes || super->words))
                refused = "a pointer subclass of a class with non-pointer "
                          "fields";
            if (refused) {
                boot_fail("class %s: cannot make %s (%s)", c->name, refused,
                          super->name);
                return 0;
            }
        }
        if (!c->indexable && super->indexable) {
            c->indexable = super->indexable;
            c->bytes     = super->bytes;
            c->words     = super->words;
            c->weak      = super->weak;
        }  else if (!c->indexable && !c->ephemeron && super->ephemeron) {
            c->ephemeron = 1;
        }
    }
    if (!declared_names_are_new(c, &c->ivars, &c->all_ivars,
                                c->all_ivars.count, "instance variable")
     || !declared_names_are_new(c, &c->class_ivars, &c->all_class_ivars,
                                c->all_class_ivars.count,
                                "class-side instance variable"))
        return 0;
    for (i = 0; i < c->ivars.count && c->all_ivars.count < MAX_IVARS; ++i)
        name_list_add(&c->all_ivars, c->ivars.items[i]);
    for (i = 0; i < c->class_ivars.count
             && c->all_class_ivars.count < MAX_IVARS; ++i)
        name_list_add(&c->all_class_ivars, c->class_ivars.items[i]);
    /*
     *  The bytecode set addresses sixty-four instance variables and no
     *  more: the extended push and store carry a six-bit index.  The
     *  compiler now refuses a reference past that (Bugs3 B23), but a
     *  class that DECLARES more would still build, with its far fields
     *  unreachable from any method and its accessors refused one by one
     *  with a message about a variable rather than about the class.  The
     *  class is the thing that is wrong, so the class is what is refused.
     *  The image-side definition message refuses at the same number.
     */
    if (c->all_ivars.count > 64) {
        boot_fail("class %s has %u instance variables, its superclasses' "
                  "included; the bytecode set addresses 64",
                  c->name, c->all_ivars.count);
        return 0;
    }
    /*
     *  A byte or word object has no named fields: its whole body is
     *  indexed, and the object memory lays it out that way whatever the
     *  format's count says.  A class that declares names over such a body
     *  -- `#type : #bytes' with `#instVars : [ 'tag' ]', or one under
     *  String -- was built with an instance size its instances have no
     *  room for, and every accessor compiled against it was refused at
     *  its first run as a CorruptMethod (Bugs10 KERNB-10).  The image's
     *  definition messages refuse it at the definition, and so does this.
     */
    if ((c->bytes || c->words) && c->all_ivars.count > 0) {
        boot_fail("class %s holds %s, which have no room for named instance "
                  "variables (%s)", c->name, c->bytes ? "bytes" : "words",
                  c->all_ivars.items[0]);
        return 0;
    }
    c->resolved = 1;
    return 1;
}

/*  ----------  Method dictionaries  ----------  */

/*
 *  A MethodDictionary is a Set with a parallel value array: field 0 is the
 *  tally, field 1 the values, and the indexed part from field 2 holds the
 *  selectors.  Method lookup walks exactly this, and it was validated
 *  against Xerox's method.oops before any of it was written.
 */
static st_oop
make_method_dictionary(unsigned capacity)
{
    st_oop  dict = ST_NIL;
    st_oop  values;
    st_held held;

    if (capacity < 4)
        capacity = 4;
    /*
     *  The dictionary is held while its value Array is made, which can
     *  collect it; the Array is stored the moment it exists.  The caller
     *  is answered an object nothing holds yet and stores it before it
     *  allocates again (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &dict);
    dict = OM_instantiate_pointers(BOOT_global("MethodDictionary"),
                                   ST_MD_FIRST_KEY + capacity);
    values = OM_is_object(dict)
                 ? OM_instantiate_pointers(BOOT_global("Array"), capacity)
                 : ST_OOP_INVALID;
    ST_hold_leave(&held);
    if (!OM_is_object(dict) || !OM_is_object(values))
        return ST_NIL;
    OM_store_pointer(ST_MD_TALLY, dict, OM_int_oop(0));
    OM_store_pointer(ST_MD_VALUE_ARRAY, dict, values);
    return dict;
}

static int
method_dictionary_at_put(st_oop dict, st_oop selector, st_oop method)
{
    uint32_t    capacity;

    if (dict == ST_NIL || !OM_is_object(dict))
        return 0;
    capacity = OM_method_dict_capacity(dict);
    uint32_t    probe;
    uint32_t    start;
    st_oop      values = OM_fetch_pointer(ST_MD_VALUE_ARRAY, dict);
    st_oop      tally;

    if (values == ST_NIL || !OM_is_object(values) || capacity == 0)
        return 0;

    /*
     *  Placed where the image will look for it.
     *
     *  IdentityDictionary>>findKeyOrNil: begins at "key asOop \\ length + 1"
     *  and probes forward, wrapping.  Filling from slot zero instead is
     *  invisible to the interpreter, which scans the whole dictionary, and
     *  wrong for everything in the image, which does not: includesSelector:,
     *  compiledMethodAt: and sourceCodeAt: all go through the hash.
     *
     *  Sends therefore worked while the Browser did not.  Selecting a
     *  message showed "key not found" for three selectors in five -- the
     *  ones whose slot happened not to lie on the probe path from their own
     *  hash.  The other two in five worked, which made it look like
     *  particular methods were broken rather than every one of them.
     */
    start = (uint32_t) OM_identity_hash(selector) % capacity;
    for (probe = 0; probe < capacity; ++probe) {
        uint32_t    slot = (start + probe) % capacity;
        st_oop      key = OM_fetch_pointer(ST_MD_FIRST_KEY + slot, dict);

        if (key == selector) {
            OM_store_pointer(slot, values, method);
            return 1;
        }
        if (key == ST_NIL) {
            tally = OM_fetch_pointer(ST_MD_TALLY, dict);
            /*
             *  Room to spare, as HashedCollection>>fullCheck keeps.  A
             *  dictionary with no nil in it never ends the image's probe on
             *  a selector it does not hold.
             */
            if (OM_is_int(tally)
             && (OM_int_value(tally) + 1) * 4 > (st_int) capacity * 3)
                return 0;       /*  too full; the caller grows and retries  */
            OM_store_pointer(ST_MD_FIRST_KEY + slot, dict, selector);
            OM_store_pointer(slot, values, method);
            if (OM_is_int(tally))
                OM_store_pointer(ST_MD_TALLY, dict,
                                 OM_int_oop(OM_int_value(tally) + 1));
            return 1;
        }
    }
    return 0;                   /*  full; the caller grows and retries  */
}

/*  ----------  Parsing the source  ----------  */



/*
 *  A class definition chunk:
 *
 *      Object subclass: #Point
 *          instanceVariableNames: 'x y'
 *          classVariableNames: ''
 *          poolDictionaries: ''
 *          category: 'Kernel-Objects'
 *
 *  variableSubclass:, variableByteSubclass: and variableWordSubclass: say
 *  the instances are indexable and how.
 */

/*
 *  The metaclass side of a class definition:
 *
 *      Form class
 *          instanceVariableNames: 'whiteMask blackMask'
 *
 *  These are instance variables of the metaclass, so they are in scope in
 *  class methods and nowhere else.  Form class>>initialize assigns to them.
 */

/*
 *  A methods-for chunk introduces a run of method chunks:
 *
 *      !Point methodsFor: 'accessing'!
 *      x
 *          ^x! !
 *
 *  "Point class methodsFor:" puts them on the metaclass instead.
 */

/*  ----------  The three passes  ----------  */

/*
 *  Pass one: allocate a class and a metaclass object for every definition,
 *  with the class field left nil.  Nothing reads it yet, and leaving it
 *  empty is what breaks the circularity.
 */
/*
 *  Instance-variable layout has to be settled BEFORE the class objects are
 *  allocated: a class object is an instance of its metaclass, so its size
 *  includes the class-side instance variables, and those are only known once
 *  the superclass chains have been walked.
 */
static int
resolve_all_ivars(void)
{
    unsigned    i;

    for (i = 0; i < class_count; ++i) {
        if (!resolve_ivars(&classes[i], 0))
            return 0;
    }
    return 1;
}

/*  How many fields a class object needs: Class's own, plus the class-side. */
static unsigned
class_object_size(const boot_class *c)
{
    return CLASS_FIXED_FIELDS + c->all_class_ivars.count;
}

static int
allocate_class_objects(void)
{
    unsigned    i;

    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];

        c->metaclass_oop = OM_instantiate_pointers(ST_NIL,
                                                   METACLASS_FIXED_FIELDS);
        if (!OM_is_object(c->metaclass_oop)) {
            boot_fail("out of memory allocating metaclass for %s", c->name);
            return 0;
        }
        OM_increase_ref(c->metaclass_oop);

        /*
         *  A class that the interpreter names by fixed pointer must land on
         *  that pointer, so it was pre-allocated and is adopted here.
         */
        {
            st_oop  reserved = reserved_class(c->name);

            if (reserved != ST_OOP_INVALID)
                c->class_oop = reserved;
            else
                c->class_oop = OM_instantiate_pointers(ST_NIL,
                                                       class_object_size(c));
            c->reserved_pointer = (reserved != ST_OOP_INVALID);
        }
        /*
         *  A class the interpreter names by fixed pointer was allocated
         *  before any source was read, so its size is whatever the
         *  placeholder got.  If the class turns out to declare class-side
         *  instance variables that do not fit, say so: the alternative is a
         *  store past the end of a class object, which corrupts the heap
         *  somewhere else entirely.
         */
        if (c->reserved_pointer
         && OM_fetch_word_length(c->class_oop) < class_object_size(c)) {
            boot_fail("%s needs %u fields but its reserved pointer has %u"
                      " -- raise CLASS_PLACEHOLDER_EXTRA", c->name,
                      class_object_size(c),
                      (unsigned) OM_fetch_word_length(c->class_oop));
            return 0;
        }
        if (!OM_is_object(c->class_oop)) {
            boot_fail("out of memory allocating class %s", c->name);
            return 0;
        }
        OM_increase_ref(c->class_oop);
    }
    return 1;
}

/*
 *  Pass two: fill in every field, including the class-of links that close
 *  the loops.  After this the graph is complete and consistent.
 */
static int
link_class_objects(void)
{
    unsigned    i;
    st_oop      metaclass_class;
    boot_class *metaclass_entry = find_class("Metaclass");

    if (!metaclass_entry) {
        boot_fail("the kernel must define Metaclass");
        return 0;
    }
    metaclass_class = metaclass_entry->class_oop;

    /*
     *  Every class is named before any of them is furnished.
     *
     *  The loop below builds each class an Array of its instance variable
     *  names, whose elements are Strings, and it used to name the class only
     *  at the END of its own iteration.  So a class that came before Array
     *  in the file order -- ArrayedCollection, Collection,
     *  SequenceableCollection, and Array itself -- got an Array with no
     *  class, built at a moment when nothing was called Array yet.
     *
     *  An object with no class answers no messages.  Nothing noticed,
     *  because the interpreter never asks a class for its instance variable
     *  names; only the image does, and only when something wants to see
     *  inside an object.  Behavior>>allInstVarNames walks the superclass
     *  chain adding each class's names to the last, so asking ANY collection
     *  what its fields are called failed -- and that is the first thing an
     *  Inspector does.
     */
    for (i = 0; i < class_count; ++i) {
        if (OM_is_present(classes[i].class_oop))
            define_global(classes[i].name, classes[i].class_oop);
    }

    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];
        boot_class *super;
        st_oop      ivar_array = ST_NIL;
        st_held     held;
        unsigned    v;

        if (!resolve_ivars(c, 0))
            return 0;
        /*
         *  Each Array of names is held while its Strings are made: it is
         *  stored into the class only once it is full, and every String is
         *  an allocation that can collect it.  This was the first window
         *  ST_GC_AT_CLASS=14 found in the bootstrap -- a freed Array stored
         *  into every class and heap corruption at the next malloc (Bugs6
         *  COMP-2, found alongside; Bugs07 OM-5).
         */
        ST_hold_enter(&held);
        ST_hold(&held, &ivar_array);

        super = c->superclass[0] && strcmp(c->superclass, "nil") != 0
                    ? find_class(c->superclass) : NULL;

        /*  The class itself.  */
        OM_store_pointer(CLASS_SUPERCLASS, c->class_oop,
                         super ? super->class_oop : ST_NIL);
        OM_store_pointer(CLASS_FORMAT, c->class_oop,
                         make_format(c->all_ivars.count, !c->bytes && !c->words,
                                     c->indexable, c->bytes, c->weak,
                                     c->ephemeron));
        OM_store_pointer(CLASS_NAME, c->class_oop,
                         BOOT_intern_symbol(c->name, NULL));
        OM_set_class_of_object(c->class_oop, c->metaclass_oop);

        ivar_array = OM_instantiate_pointers(BOOT_global("Array"),
                                             c->ivars.count);
        for (v = 0; v < c->ivars.count; ++v)
            OM_store_pointer(v, ivar_array,
                             make_string_object(c->ivars.items[v]));
        OM_store_pointer(CLASS_INSTANCE_VARS, c->class_oop, ivar_array);

        /*
         *  The metaclass.  Its superclass is the superclass's metaclass, so
         *  class-side inheritance parallels the instance side; the root's
         *  metaclass inherits from Class, which is what makes "Object new"
         *  reach Behavior's methods.
         */
        OM_store_pointer(CLASS_SUPERCLASS, c->metaclass_oop,
                         super ? super->metaclass_oop
                               : BOOT_global("Class"));
        OM_store_pointer(CLASS_FORMAT, c->metaclass_oop,
                         make_format(class_object_size(c), 1, 0, 0, 0, 0));
        OM_store_pointer(METACLASS_THIS_CLASS, c->metaclass_oop, c->class_oop);
        OM_set_class_of_object(c->metaclass_oop, metaclass_class);

        /*
         *  And the metaclass's OWN instance variable names, which are the
         *  class-side ones -- `SmallInteger class instanceVariableNames:
         *  ''minVal maxVal maxBits maxBytes'''.
         *
         *  The slots were always there; the metaclass's format counts them,
         *  and SmallInteger class instSize has answered 13 all along.  Only
         *  the NAMES were never stored, so Behavior>>instVarNames answered
         *  an empty Array for every metaclass in the image.
         *
         *  That is not cosmetic, because it is what a COMPILER reads.  The
         *  image's own Encoder builds its scope table from
         *  `class allInstVarNames', so re-compiling a class-side method that
         *  mentions one of these -- SmallInteger class>>maxVal is `^maxVal',
         *  Form class>>black is `^blackMask' -- found no such variable and
         *  either asked the requestor about an undeclared name or quietly
         *  declared a GLOBAL of that name and bound the method to it.  Every
         *  such method is one the C compiler here had just compiled
         *  correctly, and the two compilers disagreeing about the same source
         *  is what Bugs1.md's census of 86 unreparseable methods was
         *  measuring.
         */
        ivar_array = OM_instantiate_pointers(BOOT_global("Array"),
                                             c->class_ivars.count);
        for (v = 0; v < c->class_ivars.count; ++v)
            OM_store_pointer(v, ivar_array,
                             make_string_object(c->class_ivars.items[v]));
        OM_store_pointer(CLASS_INSTANCE_VARS, c->metaclass_oop, ivar_array);
        ST_hold_leave(&held);

        define_global(c->name, c->class_oop);
    }
    return 1;
}

/*  ----------  Compiling  ----------  */

static int
compile_into(boot_class *c, int class_side, const char *source,
             const char *file, const st_source_lines *lines,
             const char *protocol)
{
    st_compile_context  ctx;
    st_compile_result   res;
    const char         *ivar_pointers[MAX_IVARS];
    unsigned            i;
    st_oop              target = class_side ? c->metaclass_oop : c->class_oop;
    st_oop              dict;
    st_oop              selector;
    st_held             held;

    memset(&ctx, 0, sizeof ctx);
    /*
     *  A class method sees the metaclass's instance variables, not the
     *  class's.  Form class>>initialize assigns whiteMask; Form>>displayOn:
     *  reads bits.  Neither can see the other's.
     */
    if (class_side) {
        /*
         *  A class method's receiver is the class OBJECT, whose first fields
         *  are Class's own instance variables -- superclass, methodDict,
         *  name and the rest.  The class-side ones follow.  Numbering the
         *  class-side variables from zero instead puts the first of them on
         *  top of superclass, and a store lands past the end of the object.
         */
        boot_class *shape = find_class("Class");
        unsigned    n = 0;

        if (shape) {
            for (i = 0; i < shape->all_ivars.count && n < MAX_IVARS; ++i)
                ivar_pointers[n++] = shape->all_ivars.items[i];
        }
        for (i = 0; i < c->all_class_ivars.count && n < MAX_IVARS; ++i)
            ivar_pointers[n++] = c->all_class_ivars.items[i];
        ctx.instance_variables      = ivar_pointers;
        ctx.instance_variable_count = n;
    }  else  {
        /*  No copy: name_list already holds exactly this shape.  */
        ctx.instance_variables      = (const char *const *) c->all_ivars.items;
        ctx.instance_variable_count = c->all_ivars.count;
    }
    ctx.user = c;

    /*
     *  What a super send looks up from.  On the instance side that is the
     *  class's own global binding, which is what Xerox used
     *  (#SmallInteger -> SmallInteger).  On the class side the method class
     *  is the metaclass, and there is no global naming it, so a keyless
     *  Association is made once per class -- again matching 1983, where
     *  IdentityDictionary class>>new: carries nil -> IdentityDictionary class.
     */
    if (class_side) {
        if (c->metaclass_association == 0) {
            st_oop  assoc = OM_instantiate_pointers(BOOT_global("Association"),
                                                    2);

            if (OM_is_object(assoc)) {
                OM_increase_ref(assoc);
                OM_store_pointer(ST_ASSOCIATION_KEY, assoc, ST_NIL);
                OM_store_pointer(ST_ASSOCIATION_VALUE, assoc,
                                 c->metaclass_oop);
                c->metaclass_association = assoc;
            }
        }
        ctx.method_class_association = c->metaclass_association;
    }  else  {
        ctx.method_class_association = global_association(c->name);
    }
    ctx.intern_symbol      = BOOT_intern_symbol;
    ctx.make_string        = BOOT_make_string;
    ctx.make_float         = BOOT_make_float;
    ctx.make_large_integer = BOOT_make_large_integer;
    ctx.make_large_integer_digits = BOOT_make_large_integer_digits;
    ctx.make_array         = BOOT_make_array;
    ctx.make_byte_array    = BOOT_make_byte_array;
    ctx.make_method_state  = BOOT_make_method_state;
    ctx.make_character     = BOOT_make_character;
    ctx.lookup_global      = BOOT_lookup_global;
    ctx.dialect            = current_dialect;

    if (COMPILE_method(source, &ctx, &res) != 0) {
        /*
         *  The compiler names a line of the source; the reader said where
         *  those lines are in the file.  This used to be the sum of the two
         *  with a Tonel adjustment that assumed `Foo >> bar [' on one line
         *  (Bugs6 COMP-9), which named a line early for every line between
         *  a pattern and its `[' (Bugs07 COMP-5).
         */
        unsigned    at = SRC_file_line(lines, res.error_line);

        boot_fail("%s:%u: in %s%s: %s", file, at,
                  c->name, class_side ? " class" : "", res.error);
        if (result) {
            snprintf(result->error_file, sizeof result->error_file, "%s", file);
            result->error_line = at;
        }
        return 0;
    }

    /*
     *  The method is held in C alone from here until the dictionary holds
     *  it, and in between are the dictionary's two allocations, a grown
     *  dictionary's two, and the selector's Symbol and its symbol-table
     *  bucket.  A collection in any of them freed the method: the first
     *  class-side method of ArrayedCollection had its entry handed to the
     *  MethodDictionary made for it, which then mapped #new to itself and
     *  had the source pointer written into its last fields -- and the next
     *  class-side method grew a dictionary with a corrupt capacity (Bugs07
     *  COMP-3).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &res.method);
    dict = OM_fetch_pointer(CLASS_METHOD_DICT, target);
    /*
     *  nil is a live object, so testing with OM_is_object alone would take
     *  an empty slot for a dictionary and index straight off the end of it.
     */
    if (dict == ST_NIL || !OM_is_object(dict)) {
        dict = make_method_dictionary(8);
        OM_store_pointer(CLASS_METHOD_DICT, target, dict);
    }
    selector = BOOT_intern_symbol(res.selector, NULL);
    if (!method_dictionary_at_put(dict, selector, res.method)) {
        /*  Grow: a new dictionary of twice the size, rehashed by copying.  */
        uint32_t    old_capacity = OM_method_dict_capacity(dict);
        st_oop      grown = make_method_dictionary(old_capacity * 2);
        uint32_t    slot;

        for (slot = 0; slot < old_capacity; ++slot) {
            st_oop  key = OM_method_dict_key(dict, slot);

            if (key != ST_NIL)
                method_dictionary_at_put(grown, key,
                                         OM_method_dict_value(dict, slot));
        }
        method_dictionary_at_put(grown, selector, res.method);
        OM_store_pointer(CLASS_METHOD_DICT, target, grown);
    }
    ST_hold_leave(&held);           /*  the dictionary holds it now  */
    /*
     *  The source pointer, in the three bytes the compiler left for it.
     *  Chapter 27 reads them from the end: the last holds the top six bits
     *  of the position and, above those, the file number.
     */
    {
        unsigned    file_index = 0;
        size_t      position = 0;
        uint32_t    size = OM_fetch_byte_length(res.method);

        if (!remember_source(source, &file_index, &position)) {
            /*
             *  Loud, and once.  Losing a method's source is invisible from
             *  inside -- the Browser simply shows an empty pane -- so the
             *  only place it can be reported is here.
             */
            if (source_overflowed == 1)
                boot_note("%s:%u: out of source-file room; methods from here "
                          "on will have no source", file,
                          lines ? lines->line : 0);
        }  else if (size >= 3) {
            OM_store_byte(size - 3, res.method, (uint8_t) (position & 0xFF));
            OM_store_byte(size - 2, res.method,
                          (uint8_t) ((position >> 8) & 0xFF));
            /*
             *  The top two bits name the file, one-relative to the image:
             *  CompiledMethod>>fileIndex is "self last // 64 + 1".
             */
            OM_store_byte(size - 1, res.method,
                          (uint8_t) (((file_index & 3) << 6)
                                     | ((position >> 16) & 0x3F)));
        }
    }

    /*  Remember where it belongs, so the class can be organized later.  */
    if (protocol && protocol[0]) {
        unsigned    slot;

        if (method_protocol_count == method_protocol_capacity) {
            unsigned    want = method_protocol_capacity
                                 ? method_protocol_capacity * 2 : 8192;
            void       *grown = realloc(method_protocols,
                                        want * sizeof *method_protocols);

            if (!grown)
                return 1;           /*  the method is in; only the Browser
                                        pane loses this entry  */
            method_protocols         = grown;
            method_protocol_capacity = want;
        }
        slot = method_protocol_count++;

        method_protocols[slot].class_index = (unsigned) (c - classes);
        method_protocols[slot].class_side  = class_side;
        method_protocols[slot].selector    = selector;
        snprintf(method_protocols[slot].protocol, 64, "%.63s", protocol);
    }
    if (result)
        ++result->methods_compiled;
    return 1;
}

/*  ----------  Reading a source file  ----------  */

/*
 *  The bootstrap as a sink for source events.  See src/compiler/source.h.
 *
 *  Which pass this is decides which events matter.  Pass zero takes class
 *  definitions and nothing else, so that every class name exists before any
 *  method is compiled and load order stops mattering; pass two takes methods
 *  and ignores definitions it has already seen.  That split is what lets a
 *  package format work at all, and it was already here -- it just used to be
 *  spelled `definitions_only` inside one function that also knew what a
 *  chunk was.
 */
typedef struct {
    int     definitions;            /*  pass zero rather than pass two  */
    int     rejected;               /*  shapes this system cannot build */
    int     package_format;         /*  Tonel rather than 1983 chunks    */
} boot_sink_state;

static int
sink_class_def(const st_source_class_def *def, void *user)
{
    boot_sink_state    *state = (boot_sink_state *) user;
    boot_class         *c;
    unsigned            i;

    if (!state->definitions)
        return 1;

    /*  Reported, and ignored as it always was (Bugs08 COMP-13).  */
    if (def->unknown_key)
        boot_note("%s: #%s is not a key a Tonel class header has, and is "
                  "ignored", def->name, def->unknown_key);
    if (def->unsupported_shape) {
        boot_note("%s: %s is not supported here", def->name,
                  def->unsupported_shape);
        SRC_names_add(&refused_classes, def->name);
        ++state->rejected;
        if (result)
            ++result->classes_rejected;
        return 1;
    }
    /*
     *  A trait defines no instances and takes no place in the superclass
     *  chain, so it is not a class entry at all: it is a named bag of
     *  method source that classes name in #traits.  Its methods arrive
     *  next, as ordinary method events naming it.
     */
    if (def->is_trait) {
        boot_trait *t;

        if (find_class(def->name)) {
            boot_fail("%s is defined as both a class and a trait", def->name);
            return 0;
        }
        if (find_trait(def->name)) {
            boot_fail("trait %s is defined twice", def->name);
            return 0;
        }
        t = new_trait_entry();
        if (!t) {
            boot_fail("out of memory for trait %s", def->name);
            return 0;
        }
        snprintf(t->name, sizeof t->name, "%.63s", def->name);
        /*
         *  No %.255s here.  The buffer is 1024 because compositions are
         *  long, and a precision left over from when it was 256 truncated
         *  them anyway -- silently, and in the middle of a trait name:
         *  BagTest's composition became "... + (TCreat", and the loader
         *  reported "unknown trait TCreat", which points at trait
         *  resolution rather than at a string length.
         */
        snprintf(t->composition, sizeof t->composition, "%s",
                 def->traits ? def->traits : "");
        if (result)
            ++result->traits_created;
        return 1;
    }
    if (find_class(def->name)) {
        /*
         *  Two packages defining one class.  Silent until now, because the
         *  entry was appended and find_class answered the first -- so the
         *  second definition's instance variables simply vanished.
         */
        boot_fail("class %s is defined twice", def->name);
        return 0;
    }

    c = new_class_entry();
    if (!c) {
        boot_fail("out of memory for class number %u", class_count + 1);
        return 0;
    }
    snprintf(c->name, sizeof c->name, "%.63s", def->name);
    snprintf(c->superclass, sizeof c->superclass, "%.63s", def->superclass);
    snprintf(c->category, sizeof c->category, "%.63s", def->category);
    /*  Likewise: the buffer is the limit, not a precision.  */
    snprintf(c->traits, sizeof c->traits, "%s",
             def->traits ? def->traits : "");
    c->from_package = state->package_format;
    c->indexable = def->indexable;
    c->bytes     = def->bytes;
    c->words     = def->words;
    c->weak      = def->weak;
    c->ephemeron = def->ephemeron;

    for (i = 0; def->ivars && i < def->ivars->count; ++i)
        name_list_add(&c->ivars, def->ivars->items[i]);
    for (i = 0; def->class_ivars && i < def->class_ivars->count; ++i)
        name_list_add(&c->class_ivars, def->class_ivars->items[i]);
    for (i = 0; def->cvars && i < def->cvars->count; ++i)
        add_cvar(c, def->cvars->items[i]);
    for (i = 0; def->pools && i < def->pools->count; ++i)
        name_list_add(&c->pools, def->pools->items[i]);

    if (result)
        ++result->classes_created;
    return 1;
}

static int
sink_class_side_def(const char *name, const st_names *ivars, void *user)
{
    boot_sink_state    *state = (boot_sink_state *) user;
    boot_class         *c;
    unsigned            i;

    if (!state->definitions)
        return 1;
    c = find_class(name);
    if (!c)
        return 1;                   /*  as before: not ours, not an error  */
    for (i = 0; i < ivars->count; ++i)
        name_list_add(&c->class_ivars, ivars->items[i]);
    return 1;
}

static int
sink_comment(const char *class_name, int class_side, const char *text,
             void *user)
{
    boot_sink_state    *state = (boot_sink_state *) user;
    unsigned            i;

    /*
     *  Recorded in the DEFINITIONS pass only, so that a file read twice --
     *  which is what the two passes are -- does not file its comment twice.
     */
    if (!state->definitions)
        return 1;
    if (!class_name || !text || !text[0])
        return 1;
    /*
     *  A class named twice keeps the LAST comment, which is what filing in
     *  a fresh comment over an old one means.
     */
    for (i = 0; i < class_comment_count; ++i) {
        if (class_comments[i].class_side == class_side
         && strcmp(class_comments[i].class_name, class_name) == 0) {
            char   *copy = strdup(text);

            if (copy) {
                free(class_comments[i].text);
                class_comments[i].text = copy;
            }
            return 1;
        }
    }
    if (class_comment_count == class_comment_capacity) {
        unsigned    want = class_comment_capacity ? class_comment_capacity * 2
                                                  : 256;
        void       *grown = realloc(class_comments,
                                    want * sizeof *class_comments);

        if (!grown)
            return 1;               /*  a comment is not worth failing over */
        class_comments         = grown;
        class_comment_capacity = want;
    }
    class_comments[class_comment_count].class_name = strdup(class_name);
    class_comments[class_comment_count].text       = strdup(text);
    class_comments[class_comment_count].class_side = class_side;
    if (!class_comments[class_comment_count].class_name
     || !class_comments[class_comment_count].text) {
        free(class_comments[class_comment_count].class_name);
        free(class_comments[class_comment_count].text);
        return 1;
    }
    ++class_comment_count;
    return 1;
}

static int
sink_method(const char *class_name, int class_side, const char *category,
            const char *source, const char *file,
            const st_source_lines *lines, void *user)
{
    boot_sink_state    *state = (boot_sink_state *) user;
    boot_class         *c;
    boot_trait         *t;

    /*
     *  A trait's methods are kept as source and compiled later, once per
     *  class that takes them.  They are captured in the DEFINITIONS pass,
     *  so that a class using a trait defined in a file read after it still
     *  finds the methods -- the same reason definitions are read first.
     */
    t = find_trait(class_name);
    if (t) {
        if (!state->definitions)
            return 1;               /*  captured already  */
        if (!trait_add_method(t, class_side, category, source, file, lines,
                              current_dialect)) {
            boot_fail("out of memory for a method of trait %s", class_name);
            return 0;
        }
        return 1;
    }
    if (state->definitions)
        return 1;
    /*
     *  A class this system refused is a class with no methods, quietly --
     *  the refusal was already reported by name, once, and repeating it
     *  per method would bury it.
     */
    if (class_was_refused(class_name))
        return 1;
    c = find_class(class_name);
    if (!c) {
        boot_fail("%s:%u: methods for unknown class %s", file, lines->line,
                  class_name);
        return 0;
    }
    return compile_into(c, class_side, source, file, lines, category);
}

static void
sink_diagnostic(const char *file, unsigned line, const char *message,
                void *user)
{
    boot_sink_state    *state = (boot_sink_state *) user;

    ++state->rejected;
    if (result)
        ++result->classes_rejected;
    boot_note("%s:%u: %s", file, line, message);
}

static const st_source_sink boot_sink = {
    sink_class_def,
    sink_class_side_def,
    sink_comment,
    sink_method,
    sink_diagnostic
};

static int
read_source(const char *path, int definitions_only)
{
    boot_sink_state state;
    char            err[512];

    memset(&state, 0, sizeof state);
    state.definitions    = definitions_only;
    state.package_format = strcmp(SRC_format_of(path), "tonel") == 0;
    if (!SRC_read(path, &boot_sink, &state, err, sizeof err)) {
        if (err[0])
            boot_fail("%s", err);
        return 0;
    }
    return 1;
}

/*  ----------  The fixed pointers  ----------  */

/*
 *  These must land on exactly the pointers the interpreter names, so they
 *  are created first and in order.  The table is the Blue Book's list of
 *  guaranteed pointers; anything not yet meaningful is a placeholder that
 *  later passes overwrite.
 */
typedef enum {
    FIX_INSTANCE,       /*  a plain object with no fields  */
    FIX_CLASS,          /*  a class object, filled in later  */
    FIX_SYMBOL,
    FIX_ARRAY,
    FIX_ASSOCIATION,
    FIX_SYSTEM_DICT
} fix_kind;

static int
allocate_fixed_objects(void)
{
    static const struct {
        st_oop      expected;
        fix_kind    kind;
        const char *text;
        unsigned    size;
    } fixed[] = {
        { ST_NIL,                          FIX_INSTANCE,    "nil",    0 },
        { ST_FALSE,                        FIX_INSTANCE,    "false",  0 },
        { ST_TRUE,                         FIX_INSTANCE,    "true",   0 },
        { ST_SCHEDULER_ASSOCIATION,        FIX_ASSOCIATION, NULL,     2 },
        { 10,                              FIX_INSTANCE,    NULL,     0 },
        { ST_CLASS_SMALL_INTEGER,          FIX_CLASS, "SmallInteger", 0 },
        { ST_CLASS_STRING,                 FIX_CLASS, "String",       0 },
        { ST_CLASS_ARRAY,                  FIX_CLASS, "Array",        0 },
        { ST_SMALLTALK,                    FIX_SYSTEM_DICT, NULL,     1 },
        { ST_CLASS_FLOAT,                  FIX_CLASS, "Float",        0 },
        { ST_CLASS_METHOD_CONTEXT,         FIX_CLASS, "MethodContext",0 },
        { ST_CLASS_BLOCK_CONTEXT,          FIX_CLASS, "BlockContext", 0 },
        { ST_CLASS_POINT,                  FIX_CLASS, "Point",        0 },
        { ST_CLASS_LARGE_POSITIVE_INTEGER, FIX_CLASS,
          "LargePositiveInteger", 0 },
        { ST_CLASS_DISPLAY_BITMAP,         FIX_CLASS, "DisplayBitmap",0 },
        { ST_CLASS_MESSAGE,                FIX_CLASS, "Message",      0 },
        { ST_CLASS_COMPILED_METHOD,        FIX_CLASS, "CompiledMethod",0 },
        { ST_THE_INTERPRETER,              FIX_INSTANCE,    NULL,     0 },
        { ST_CLASS_SEMAPHORE,              FIX_CLASS, "Semaphore",    0 },
        { ST_CLASS_CHARACTER,              FIX_CLASS, "Character",    0 },
        { ST_SELECTOR_DOES_NOT_UNDERSTAND, FIX_SYMBOL,
          "doesNotUnderstand:", 0 },
        { ST_SELECTOR_CANNOT_RETURN,       FIX_SYMBOL, "cannotReturn:", 0 },
        { ST_PROCESS_SIGNALING_LOW_SPACE,  FIX_INSTANCE,    NULL,     0 },
        { ST_SPECIAL_SELECTORS,            FIX_ARRAY,       NULL,    64 },
        { ST_CHARACTER_TABLE,              FIX_ARRAY,       NULL,   256 },
        { ST_SELECTOR_MUST_BE_BOOLEAN,     FIX_SYMBOL, "mustBeBoolean", 0 },
        { ST_CLASS_DISPLAY_SCREEN,         FIX_CLASS, "DisplayScreen", 0 },
        /*
         *  With its colon: the interpreter sends it with the Message the
         *  receiver could not be given a doesNotUnderstand: for (Bugs3
         *  B7), as Squeak does and as the Blue Book's SystemTracer spells
         *  it.  It was `cannotInterpret' for as long as nothing sent it.
         */
        { ST_SELECTOR_CANNOT_INTERPRET,    FIX_SYMBOL, "cannotInterpret:", 0 }
    };
    unsigned    i;

    for (i = 0; i < sizeof fixed / sizeof fixed[0]; ++i) {
        st_oop  p = ST_OOP_INVALID;

        switch (fixed[i].kind) {
        case FIX_INSTANCE:
            p = OM_instantiate_pointers(ST_NIL, 0);
            break;
        case FIX_CLASS:
            p = OM_instantiate_pointers(ST_NIL, CLASS_FIXED_FIELDS
                                                + CLASS_PLACEHOLDER_EXTRA);
            break;
        case FIX_SYMBOL: {
            /*
             *  A selector the interpreter sends by fixed pointer, and it has
             *  to spell something.
             *
             *  These were allocated empty and left empty -- the table has
             *  carried the text since the file was written and nothing read
             *  it.  So the VM looked up a BLANK symbol, matched nothing, and
             *  doesNotUnderstand: was never once sent to the image in the
             *  history of this bootstrap: every unhandled message went to
             *  the VM's own fallback report instead of to the 1983
             *  NotifierView the library expects.  mustBeBoolean,
             *  cannotReturn: and cannotInterpret were in the same state.
             *
             *  Filling them is only half of it.  They must also be INTERNED,
             *  or the next mention of the same characters makes a second
             *  Symbol, the method is installed under that one, and the
             *  interpreter looking up the fixed pointer still finds nothing.
             */
            size_t  n = fixed[i].text ? strlen(fixed[i].text) : 0;
            size_t  k;

            p = OM_instantiate_bytes(ST_NIL, (uint32_t) n);
            if (!OM_is_object(p))
                break;
            for (k = 0; k < n; ++k)
                OM_store_byte((uint32_t) k, p, (uint8_t) fixed[i].text[k]);
            OM_increase_ref(p);
            symbol_remember(p);
            break;
        }
        case FIX_SYSTEM_DICT:
        case FIX_ASSOCIATION:
        case FIX_ARRAY:
            p = OM_instantiate_pointers(ST_NIL, fixed[i].size);
            break;
        }
        if (fixed[i].kind == FIX_CLASS && fixed[i].text
         && reserved_class_count < 32) {
            reserved_classes[reserved_class_count].name = fixed[i].text;
            reserved_classes[reserved_class_count].oop  = p;
            ++reserved_class_count;
        }
        if (p != fixed[i].expected) {
            boot_fail("fixed object %u landed on pointer %llu, expected %llu"
                      " -- the table is out of step with the interpreter",
                      i, (unsigned long long) p,
                      (unsigned long long) fixed[i].expected);
            return 0;
        }
        OM_increase_ref(p);
    }
    return 1;
}

/*
 *  Once the classes exist, the fixed objects that are instances get their
 *  classes, and the ones that are placeholders get their real contents.
 */
static int
finish_fixed_objects(void)
{
    static const struct { st_oop oop; const char *class_name; } instances[] = {
        { ST_NIL,   "UndefinedObject" },
        { ST_FALSE, "False" },
        { ST_TRUE,  "True" }
    };
    unsigned    i;
    st_oop      character_class = BOOT_global("Character");

    for (i = 0; i < sizeof instances / sizeof instances[0]; ++i) {
        st_oop  cls = BOOT_global(instances[i].class_name);

        if (!OM_is_object(cls)) {
            boot_fail("the kernel must define %s", instances[i].class_name);
            return 0;
        }
        OM_set_class_of_object(instances[i].oop, cls);
    }

    /*
     *  Character class>>value: reads the class variable CharacterTable, so
     *  the table the VM owns has to BE that class variable.  Otherwise every
     *  Character creation reads nil, and "nil at: n" walks into
     *  Object>>at:'s failure path, which reports an error by building a
     *  message that needs a Character.
     *
     *  This is the first of the class variables an image build is expected
     *  to fill in -- 62 classes in the library define a class-side
     *  initialize that has never been run here.  See doc/PLAN.md; the rest
     *  belong to Phase 8, which needs Display and Sensor to exist first.
     */
    {
        boot_class *character = find_class("Character");

        if (character) {
            st_oop  assoc = class_variable_association(character,
                                                       "CharacterTable", 0);

            if (assoc != ST_OOP_INVALID)
                OM_store_pointer(ST_ASSOCIATION_VALUE, assoc,
                                 ST_CHARACTER_TABLE);
        }
    }

    /*
     *  The character table.  Characters are unique per code point, which is
     *  what makes "$a == $a" answer true, so they are made once here.
     */
    if (OM_is_object(character_class)) {
        OM_set_class_of_object(ST_CHARACTER_TABLE, BOOT_global("Array"));
        for (i = 0; i < 256; ++i) {
            st_oop  ch = OM_instantiate_pointers(character_class, 1);

            OM_store_pointer(0, ch, OM_int_oop((st_int) i));
            OM_store_pointer(i, ST_CHARACTER_TABLE, ch);
        }
    }

    /*
     *  The special selectors array: thirty-two selector and argument-count
     *  pairs, sixty-four elements in all.  The interpreter reads it when an
     *  arithmetic or special-selector bytecode cannot be answered by a
     *  primitive and has to become a real send -- bytecode 204, "new",
     *  indexes element 56, so an array of thirty-two runs off the end and
     *  the VM executes whatever follows as a method.
     */
    {
        static const struct { const char *selector; int argc; } special[32] = {
            /*  176..191, the arithmetic group: all binary.  */
            { "+", 1 }, { "-", 1 }, { "<", 1 }, { ">", 1 },
            { "<=", 1 }, { ">=", 1 }, { "=", 1 }, { "~=", 1 },
            { "*", 1 }, { "/", 1 }, { "\\\\", 1 }, { "@", 1 },
            { "bitShift:", 1 }, { "//", 1 }, { "bitAnd:", 1 }, { "bitOr:", 1 },
            /*  192..207, the special group, whose arities vary.  */
            { "at:", 1 }, { "at:put:", 2 }, { "size", 0 }, { "next", 0 },
            { "nextPut:", 1 }, { "atEnd", 0 }, { "==", 1 }, { "class", 0 },
            { "blockCopy:", 1 }, { "value", 0 }, { "value:", 1 },
            { "do:", 1 }, { "new", 0 }, { "new:", 1 }, { "x", 0 }, { "y", 0 }
        };

        OM_set_class_of_object(ST_SPECIAL_SELECTORS, BOOT_global("Array"));
        for (i = 0; i < 32; ++i) {
            OM_store_pointer(i * 2, ST_SPECIAL_SELECTORS,
                             BOOT_intern_symbol(special[i].selector, NULL));
            OM_store_pointer(i * 2 + 1, ST_SPECIAL_SELECTORS,
                             OM_int_oop(special[i].argc));
        }
    }

    OM_set_class_of_object(ST_SMALLTALK, BOOT_global("SystemDictionary"));

    /*
     *  The globals that are not classes.  CharacterTable in particular has
     *  to be reachable by name, because that is how Character class>>value:
     *  finds the unique instance for a code point -- which is what makes
     *  "$a == $a" answer true.
     */
    define_global("Smalltalk",      ST_SMALLTALK);
    define_global("CharacterTable", ST_CHARACTER_TABLE);
    define_global("Display",        ST_NIL);
    define_global("Processor",      ST_NIL);
    return 1;
}

/*  ----------  Driver  ----------  */

/*
 *  Forget everything from a previous build.
 *
 *  Zeroing the counts was enough while every table was a fixed array.  It is
 *  not now: the class entries own strdup'd names, and the symbol index holds
 *  POSITIONS into an array that is about to be refilled with entirely
 *  different Symbols -- so a stale index would answer a lookup with a
 *  confident wrong Symbol rather than with nothing.
 */
static void
reset_bootstrap_state(void)
{
    unsigned    i;

    for (i = 0; i < class_count; ++i) {
        name_list_free(&classes[i].ivars);
        name_list_free(&classes[i].class_ivars);
        name_list_free(&classes[i].cvars);
        name_list_free(&classes[i].pools);
        name_list_free(&classes[i].all_ivars);
        name_list_free(&classes[i].all_class_ivars);
        free(classes[i].cvar_assoc);
        classes[i].cvar_assoc = NULL;
    }
    if (classes)
        memset(classes, 0, class_capacity * sizeof *classes);
    class_count = 0;

    symbol_count = 0;
    free(symbol_index);
    symbol_index      = NULL;
    symbol_index_size = 0;

    method_protocol_count = 0;
    free_traits();
    SRC_names_free(&refused_classes);

    /*
     *  The source files, which nothing used to reset -- so a second build
     *  in one process appended to the first one's text and carried its
     *  length forward.  Harmless while the positions were still monotonic
     *  and fatal once there is a per-file limit to run into.
     */
    for (i = 0; i < SOURCE_FILES; ++i) {
        free(source_files[i].text);
        source_files[i].text     = NULL;
        source_files[i].length   = 0;
        source_files[i].capacity = 0;
    }
    source_current    = 0;
    source_overflowed = 0;

    /*
     *  And what the build learns as it goes, which nothing reset either: a
     *  second build in one process listed the first one's undeclared names
     *  as its own, could answer a pool binding the first one made -- an
     *  oop of the object memory OM_init has since made afresh -- took the
     *  symbol table of that memory for ready and the SystemDictionary for
     *  installed before either existed, and counted the first build's
     *  rebound references in its own note (Bugs08 COMP-35).
     */
    undeclared_count     = 0;
    undeclared_lowercase = 0;
    memset(pool_bindings, 0, sizeof pool_bindings);
    pool_binding_count   = 0;
    symbol_table_ready          = 0;
    system_dictionary_installed = 0;
    rebound_references = 0;
    rebound_list[0]    = '\0';
}

/*  ----------  Applying a trait  ----------  */

static st_oop   method_in_dictionary(st_oop dict, const char *selector);

/*
 *  One method a composition provides, with the trait it came from.
 *
 *  The origin is carried because a conflict has to be reported by naming
 *  both sides, and because the protocol the method lands in records where
 *  its source lives.
 */
typedef struct {
    const trait_method  *method;
    const boot_trait    *origin;
    char                 selector[256];
    int                  conflicted;
} flat_method;

typedef struct {
    flat_method    *items;
    unsigned        count;
    unsigned        capacity;
} flat_list;

static void
flat_free(flat_list *l)
{
    free(l->items);
    l->items    = NULL;
    l->count    = 0;
    l->capacity = 0;
}

static flat_method *
flat_find(flat_list *l, const char *selector, int class_side)
{
    unsigned    i;

    for (i = 0; i < l->count; ++i) {
        if (l->items[i].method->class_side == class_side
         && strcmp(l->items[i].selector, selector) == 0)
            return &l->items[i];
    }
    return NULL;
}

static int
flat_add(flat_list *l, const flat_method *item)
{
    if (l->count == l->capacity) {
        unsigned    want  = l->capacity ? l->capacity * 2 : 32;
        void       *grown = realloc(l->items, want * sizeof *l->items);

        if (!grown)
            return 0;
        l->items    = grown;
        l->capacity = want;
    }
    l->items[l->count++] = *item;
    return 1;
}

/*
 *  Split "TA + TB" into its terms.
 *
 *  Two of the three trait operators are understood.
 *
 *  "+" composes.  "-" excludes: `(TCreationWithTest - {#testOfSize})' takes
 *  everything that trait provides except those selectors, and Pharo's
 *  collection tests are full of it -- a suite shared by twelve collection
 *  classes, minus the two assertions that do not hold for this one.  Without
 *  it BagTest cannot load, and without BagTest neither can IdentityBagTest,
 *  so a single unimplemented operator costs a whole package.
 *
 *  "@" aliases, and is still refused.  Exclusion narrows what a class gets
 *  and can be honoured exactly; aliasing INVENTS a selector, and a class
 *  that loaded cleanly with a method under the wrong name is worse than one
 *  that refused to load.
 *
 *  Each term's exclusions are written into `excludes' at the same index as
 *  the term itself, space separated, empty when there are none -- parallel
 *  arrays rather than a struct because st_names is what every caller here
 *  already speaks.
 */
static int
split_composition(const char *composition, const char *who,
                  st_names *terms, st_names *excludes)
{
    const char *p = composition;

    while (*p) {
        char        term[128];
        char        drop[512];
        size_t      n = 0;
        size_t      d = 0;
        int         parenthesised = 0;

        drop[0] = '\0';
        while (*p && isspace((unsigned char) *p))
            ++p;
        if (*p == '(') {
            parenthesised = 1;
            ++p;
            while (*p && isspace((unsigned char) *p))
                ++p;
        }
        while (*p && *p != '+' && *p != '-' && *p != '@' && *p != ')'
            && !isspace((unsigned char) *p)) {
            if (n + 1 < sizeof term)
                term[n++] = *p;
            ++p;
        }
        term[n] = '\0';
        while (*p && isspace((unsigned char) *p))
            ++p;

        if (*p == '@') {
            boot_note("%s: trait composition '%s' uses '@', which this "
                      "system does not implement", who, composition);
            return 0;
        }
        if (*p == '-') {
            ++p;
            while (*p && isspace((unsigned char) *p))
                ++p;
            if (*p != '{') {
                boot_note("%s: trait composition '%s': expected { after -",
                          who, composition);
                return 0;
            }
            ++p;
            while (*p && *p != '}') {
                char    sel[128];
                size_t  m = 0;

                while (*p && (isspace((unsigned char) *p) || *p == '.'
                           || *p == '#'))
                    ++p;
                while (*p && *p != '}' && *p != '.'
                    && !isspace((unsigned char) *p)) {
                    if (m + 1 < sizeof sel)
                        sel[m++] = *p;
                    ++p;
                }
                sel[m] = '\0';
                if (m && d + m + 2 < sizeof drop)
                    d += (size_t) snprintf(drop + d, sizeof drop - d, "%s%s",
                                           d ? " " : "", sel);
            }
            if (*p == '}')
                ++p;
        }
        while (*p && isspace((unsigned char) *p))
            ++p;
        if (parenthesised && *p == ')')
            ++p;

        if (n) {
            SRC_names_add(terms, term);
            SRC_names_add(excludes, drop);
        }
        while (*p && (isspace((unsigned char) *p) || *p == '+'))
            ++p;
    }
    return 1;
}

/*  Is `selector' one of the space-separated names in `list'?  */
static int
composition_excludes(const char *list, const char *selector)
{
    const char *p = list;
    size_t      n = strlen(selector);

    if (!list || !list[0])
        return 0;
    while (*p) {
        while (*p == ' ')
            ++p;
        if (strncmp(p, selector, n) == 0 && (p[n] == ' ' || p[n] == '\0'))
            return 1;
        while (*p && *p != ' ')
            ++p;
    }
    return 0;
}

/*
 *  Everything a composition provides, flattened.
 *
 *  Within one trait, its own methods override the ones it takes from the
 *  traits it composes -- that is not a conflict, it is what composing means.
 *  BETWEEN two traits at the same level it is a conflict, and neither is
 *  installed: a silent first-wins would make the answer depend on the order
 *  the names were written, which is exactly the bug traits exist to avoid.
 *  A trait reached twice by different paths is one trait, not a conflict.
 */
static int
gather_trait(const char *name, const char *who, flat_list *out,
             st_names *visiting, const char *excluding)
{
    boot_trait *t = find_trait(name);
    unsigned    i;
    st_names    terms;
    st_names    drops;
    int         ok = 1;

    if (!t) {
        boot_note("%s: unknown trait %s", who, name);
        return 0;
    }
    for (i = 0; i < visiting->count; ++i) {
        if (strcmp(visiting->items[i], name) == 0)
            return 1;               /*  a cycle, or a diamond; once is enough */
    }
    SRC_names_add(visiting, name);

    memset(&terms, 0, sizeof terms);
    memset(&drops, 0, sizeof drops);
    if (!split_composition(t->composition, t->name, &terms, &drops)) {
        SRC_names_free(&terms);
        SRC_names_free(&drops);
        return 0;
    }
    for (i = 0; ok && i < terms.count; ++i)
        ok = gather_trait(terms.items[i], who, out, visiting,
                          i < drops.count ? drops.items[i] : NULL);
    SRC_names_free(&terms);
    SRC_names_free(&drops);
    if (!ok)
        return 0;

    /*  Its own methods, which override anything it composed.  */
    for (i = 0; i < t->method_count; ++i) {
        flat_method  item;
        flat_method *existing;

        memset(&item, 0, sizeof item);
        item.method = &t->methods[i];
        item.origin = t;
        if (COMPILE_selector_of(t->methods[i].source, item.selector,
                                sizeof item.selector) != 0) {
            boot_note("%s:%u: in trait %s: not a method pattern",
                      t->methods[i].file, t->methods[i].lines.line, t->name);
            return 0;
        }
        /*
         *  An excluded selector is dropped HERE, after the composition this
         *  trait made of others has been gathered -- so `(T - {#x})' removes
         *  T's own #x and leaves whatever T composed from elsewhere, which
         *  is what the operator means.
         */
        if (composition_excludes(excluding, item.selector))
            continue;
        existing = flat_find(out, item.selector, t->methods[i].class_side);
        if (existing)
            *existing = item;       /*  the composing trait wins  */
        else if (!flat_add(out, &item))
            return 0;
    }
    return 1;
}

/*
 *  Merge one trait's flattened methods into a class's, detecting conflicts
 *  between siblings in the class's own composition.
 */
static int
merge_sibling(flat_list *into, flat_list *from, const char *who)
{
    unsigned    i;

    for (i = 0; i < from->count; ++i) {
        flat_method *existing = flat_find(into, from->items[i].selector,
                                          from->items[i].method->class_side);

        if (!existing) {
            if (!flat_add(into, &from->items[i]))
                return 0;
            continue;
        }
        if (existing->origin == from->items[i].origin)
            continue;               /*  one trait reached twice  */
        if (!existing->conflicted) {
            boot_note("%s: %s%s is provided by both %s and %s; neither is "
                      "installed", who,
                      from->items[i].method->class_side ? "class>>" : "",
                      from->items[i].selector,
                      existing->origin->name, from->items[i].origin->name);
            existing->conflicted = 1;
        }
    }
    return 1;
}

/*
 *  Apply every class's trait composition, after all of its own methods are
 *  compiled -- a method the class defines itself always wins, and it can
 *  only be known to be there once the compile pass has run.
 */
static int
flatten_traits(void)
{
    unsigned    ci;

    for (ci = 0; ci < class_count; ++ci) {
        boot_class *c = &classes[ci];
        st_names    terms;
        st_names    drops;
        flat_list   all;
        unsigned    i;
        int         ok = 1;

        if (!c->traits[0])
            continue;

        memset(&terms, 0, sizeof terms);
        memset(&drops, 0, sizeof drops);
        memset(&all, 0, sizeof all);
        if (!split_composition(c->traits, c->name, &terms, &drops)) {
            SRC_names_free(&terms);
            SRC_names_free(&drops);
            if (result)
                ++result->traits_rejected;
            continue;
        }
        for (i = 0; ok && i < terms.count; ++i) {
            flat_list   one;
            st_names    visiting;

            memset(&one, 0, sizeof one);
            memset(&visiting, 0, sizeof visiting);
            ok = gather_trait(terms.items[i], c->name, &one, &visiting,
                              i < drops.count ? drops.items[i] : NULL);
            SRC_names_free(&visiting);
            if (ok)
                ok = merge_sibling(&all, &one, c->name);
            flat_free(&one);
        }
        SRC_names_free(&terms);
        SRC_names_free(&drops);
        if (!ok) {
            flat_free(&all);
            if (result)
                ++result->traits_rejected;
            continue;
        }

        for (i = 0; i < all.count; ++i) {
            const trait_method *m = all.items[i].method;
            st_oop              target;
            char                protocol[64];
            int                 saved;

            if (all.items[i].conflicted)
                continue;
            target = m->class_side ? c->metaclass_oop : c->class_oop;
            if (OM_is_present(method_in_dictionary(
                    OM_fetch_pointer(CLASS_METHOD_DICT, target),
                    all.items[i].selector)))
                continue;           /*  the class says it itself  */

            /*
             *  The protocol says where the source lives.  A leading star is
             *  the convention for "defined elsewhere", which is exactly
             *  true here -- and it puts every flattened method together in
             *  the Browser, where the trait's file is the place to edit it.
             *
             *  The spelling is relied on: TonelWriter leaves every method
             *  whose protocol begins with a star out of a class file, so
             *  a class that takes a trait is written back naming the trait
             *  (from TraitCompositions, below) and not owning its methods.
             */
            snprintf(protocol, sizeof protocol, "*trait:%.40s",
                     all.items[i].origin->name);
            saved = current_dialect;
            current_dialect = m->dialect;
            if (!compile_into(c, m->class_side, m->source, m->file,
                              &m->lines, protocol)) {
                current_dialect = saved;
                flat_free(&all);
                return 0;
            }
            current_dialect = saved;
            if (result)
                ++result->methods_flattened;
        }
        flat_free(&all);
    }
    return 1;
}

/*  ----------  "new" that runs "initialize"  ----------  */

/*
 *  Pharo-flavoured code writes an initialize method and expects "new" to
 *  call it.  The 1983 system does not: Behavior>>new is primitive 70 and
 *  nothing else, and the ~34 classes that want initialization write
 *  "^super new initialize" out by hand.
 *
 *  Changing Behavior>>new globally would run initialize TWICE for every one
 *  of those thirty-four, and a per-class flag read at allocation time would
 *  tax the hottest path in the system.  So the loader writes the 1983 idiom
 *  instead -- the same method those thirty-four already have, for the
 *  classes that need it and did not say it.
 *
 *  Only for classes a package format defined.  A chunk file is 1983 source
 *  and already means what it says.
 *
 *  The rule that keeps it correct is the one about the chain: a class gets
 *  the synthesized "new" only when the "new" it would otherwise inherit
 *  does not send initialize already.  Give it to both a class and its
 *  subclass and the subclass's initialize runs twice -- the subclass's
 *  "super new" finds the superclass's "new", which sends initialize, which
 *  dispatches back down to the subclass, and then the subclass's own "new"
 *  sends it again.  That is the same double-initialization the global
 *  change would have caused, arrived at from the other direction.
 *
 *  The rule is NOT "nothing between it and Behavior has a class-side new"
 *  (f3d23c9): 1983's HashedCollection class>>new goes to new: and init:
 *  and never sends initialize, and a Pharo class under Set that declined
 *  because of it was left half-built.  inherited_new_initializes, below,
 *  asks the question that matters.
 */

/*  The loaded chain, nearest first, as boot_class entries.  */
static boot_class *
superclass_of(const boot_class *c)
{
    if (!c->superclass[0] || strcmp(c->superclass, "nil") == 0)
        return NULL;
    return find_class(c->superclass);
}

static int
chain_defines(const boot_class *c, int class_side, const char *selector)
{
    const boot_class   *p;

    for (p = c; p; p = superclass_of(p)) {
        st_oop  target = class_side ? p->metaclass_oop : p->class_oop;

        if (!OM_is_present(target))
            continue;
        if (OM_is_present(method_in_dictionary(
                OM_fetch_pointer(CLASS_METHOD_DICT, target), selector)))
            return 1;
    }
    return 0;
}

/*  Whether a compiled method's literal frame holds the Symbol `name`.  */
static int
method_names_symbol(st_oop method, const char *name)
{
    st_oop      wanted = BOOT_intern_symbol(name, NULL);
    unsigned    count;
    unsigned    i;

    if (!OM_is_object(method))
        return 0;
    count = ST_header_literal_count(OM_fetch_pointer(0, method));
    for (i = 1; i <= count; ++i) {
        if (OM_fetch_pointer(i, method) == wanted)
            return 1;
    }
    return 0;
}

/*
 *  Whether the class-side `new' c inherits already sends initialize: the
 *  nearest ancestor's `new' names #initialize (the loader's synthesized
 *  one, a package's own `^self basicNew initialize', or one of 1983's
 *  hand-written `^super new initialize' -- View, Controller, StringHolder,
 *  Quadrangle), or names #new and so goes on to the `new' above it, which
 *  does.  A `new' that names neither ends the walk with no: 1983's
 *  HashedCollection class>>new is `^self new: 10', and a Pharo class under
 *  Set needs the synthesized one to be initialized at all (f3d23c9).
 *  `new' is a special selector, so only `super new' puts #new among the
 *  literals; `self new: n' and `self basicNew' do not.
 *
 *  Before this the walk was not made (Bugs08 COMP-8): the loader asked only
 *  whether c's OWN metaclass had a `new', and since Object>>initialize
 *  makes every package class "define initialize", every package class got
 *  one -- so `new' sent initialize once per level of package classes,
 *  three times for ZeroDivide, four for RestUserError.
 */
static int
inherited_new_initializes(const boot_class *c)
{
    const boot_class   *p;
    unsigned            n = 0;

    for (p = superclass_of(c); p && n < 1000; p = superclass_of(p), ++n) {
        st_oop  meta = p->metaclass_oop;
        st_oop  m;

        if (!OM_is_present(meta))
            continue;
        m = method_in_dictionary(OM_fetch_pointer(CLASS_METHOD_DICT, meta),
                                 "new");
        if (!OM_is_present(m))
            continue;
        if (method_names_symbol(m, "initialize"))
            return 1;
        if (!method_names_symbol(m, "new"))
            return 0;
    }
    return 0;
}

/*  How far below the root a class sits, so parents are decided first.  */
static unsigned
chain_depth(const boot_class *c)
{
    unsigned            n = 0;
    const boot_class   *p;

    for (p = superclass_of(c); p && n < 1000; p = superclass_of(p))
        ++n;
    return n;
}

static int
synthesize_initializing_new(void)
{
    /*
     *  The comment is a marker as well as an explanation: TonelWriter
     *  recognises a class-side `new' whose source says "Synthesized by the
     *  loader" and leaves it out of the file, because the file never had
     *  it and a write-back that added it would not read back byte for
     *  byte.  Change the words here and there together -- and in
     *  TonelReader class>>synthesizedNewSource, which gives a class read
     *  at run time the same method by the same rule (Bugs09 COMP-1).
     *
     *  And the lines end in carriage returns, as every other source in the
     *  image does (Bugs07 COMP-2).  They were line feeds, and since Bugs5
     *  FILES-5 TextFileStream>>nextChunkPut: refuses a chunk holding a line
     *  feed -- fileIn would read it back as a carriage return -- so `file
     *  out' of any class given this method (over 150 in the st2026 image:
     *  TestSuite, HttpResponse, DbRecord, every Tonel class with initialize
     *  and no new) raised partway through the class, with advice about a
     *  string literal the method does not have.  The image's sources hold
     *  CR because the C Tonel reader and the chunk reader turn the file's
     *  line ends into CR; a source written here is written as they would
     *  have left it.
     */
    static const char   source[] = "new\r\t\"Synthesized by the loader: this "
                                   "class defines initialize and no "
                                   "new.\"\r\t^super new initialize";
    unsigned            depth;
    unsigned            deepest = 0;
    unsigned            i;
    unsigned            made = 0;
    char                names[512] = "";

    for (i = 0; i < class_count; ++i) {
        unsigned    d = chain_depth(&classes[i]);

        if (d > deepest)
            deepest = d;
    }

    /*
     *  Shallowest first, so that when a subclass asks whether the new it
     *  inherits sends initialize the answer includes what this pass just
     *  wrote.
     */
    for (depth = 0; depth <= deepest; ++depth) {
        for (i = 0; i < class_count; ++i) {
            boot_class *c = &classes[i];

            if (!c->from_package || chain_depth(c) != depth)
                continue;
            if (!OM_is_present(c->class_oop)
             || !OM_is_present(c->metaclass_oop))
                continue;
            if (!chain_defines(c, 0, "initialize"))
                continue;
            /*
             *  Only a `new' this class defines ITSELF, not one anywhere up
             *  the chain.
             *
             *  Asking the whole chain declines for every Pharo class that
             *  subclasses a 1983 collection, because HashedCollection
             *  class>>new exists -- and 1983's route is new -> new: ->
             *  init:, which never sends #initialize.  So
             *  AnnouncementSetWithExclusions, whose initialize builds its
             *  exclusions collection, got a new that did not call it and
             *  every method touching exclusions failed on nil.
             *
             *  Overriding an inherited `new' with `^super new initialize'
             *  is exactly what the class wanted; declining because an
             *  ancestor had one is what left it half-built.
             */
            {
                st_oop  meta = c->metaclass_oop;

                if (OM_is_present(meta)
                 && OM_is_present(method_in_dictionary(
                        OM_fetch_pointer(CLASS_METHOD_DICT, meta), "new")))
                    continue;
            }
            /*
             *  But not when the new it inherits already sends initialize
             *  -- an ancestor given this same method earlier in the pass,
             *  or one that wrote it.  Wrapping that new again runs
             *  initialize once more per level (Bugs08 COMP-8).
             */
            if (inherited_new_initializes(c))
                continue;
            if (!compile_into(c, 1, source, "<the loader>", NULL,
                              "instance creation"))
                return 0;
            ++made;
            if (result)
                ++result->news_synthesized;
            if (made <= 12) {
                size_t  used = strlen(names);

                snprintf(names + used, sizeof names - used, "%s%s",
                         used ? " " : "", c->name);
            }
        }
    }
    if (made)
        boot_note("%u class%s given \"new ^super new initialize\": %s%s",
                  made, made == 1 ? " was" : "es were", names,
                  made > 12 ? " ... and more" : "");
    return 1;
}

/*  ----------  The supersession guard  ----------
 *
 *  A profile's #supersede says "my version of that class, not the one you
 *  inherited".  It is the only thing the loader does that can remove
 *  behaviour without anything going wrong at the time.  An #exclude leaves
 *  a hole a sender falls into immediately; a supersession leaves a class
 *  that is still there, still answers most of what it used to, and answers
 *  nothing at all to the handful of selectors its replacement never had.
 *  Those show up much later, in whatever happened to send one.
 *
 *  This is not hypothetical.  Superseding 1983's Date and Time with Pharo's
 *  Chronology lost `Time millisecondsToRun:', `Time dateAndTimeNow',
 *  `Time readFrom:', `Date leapYear:' and `Date readFrom:' -- five methods
 *  the remaining 1983 sources still send.  They were found by predicting
 *  them and grepping.  Nothing would have caught them, and every future
 *  turn of the ratchet has the same hazard.
 *
 *  So ask the question mechanically: re-read each file the profile dropped,
 *  and for every method it defined, ask the built image whether the class
 *  that replaced it still answers that selector.  Reading the dropped file
 *  a second time is the whole trick -- it is the only remaining record of
 *  what the class used to be, and it costs one pass over a few files.
 *
 *  A gap is reported, not fatal.  Some are deliberate: a replacement is
 *  allowed to drop protocol nobody wants any more, and the loader is not
 *  in a position to know which.  What it can do is make the list short,
 *  visible and countable, so that a gap is a decision somebody took rather
 *  than one that took itself.
 */

/*  One selector a supersession dropped, and who might miss it.  */
typedef struct {
    char        class_name[128];
    char        selector[128];
    int         class_side;
    /*
     *  2  something sends it and NOTHING in the image implements it -- a
     *     hole, and the only list worth acting on.
     *  1  something sends it and another class implements it: the name is
     *     shared, and the send almost certainly means the other one.
     *  0  nothing sends it at all -- the old implementation's own.
     */
    int         known;
    /*
     *  The methods that send it, named.  This is the whole value of the
     *  report: a bare list of dropped selectors says how bad and not which,
     *  and every one of them then has to be grepped for by hand.  With the
     *  senders in front of you, `Dictionary>>declare:from:, sent by
     *  Class>>declare:' is obviously real and `Set>>swap:with:, no sender'
     *  is obviously not.
     */
    char        senders[192];
    char        elsewhere[128];         /*  who else implements the name  */
} supersede_gap;

typedef struct {
    supersede_gap   gaps[256];
    unsigned        count;              /*  gaps recorded, capped         */
    unsigned        found;              /*  gaps seen, uncapped           */
} supersede_scan;

/*
 *  Whether that method sends that selector.
 *
 *  A send names its selector in the method's literal frame, and the frame is
 *  the leading `literal count' words of the method after the header -- the
 *  same decoding the collector does when it walks a CompiledMethod.  The
 *  thirty-two special selectors are encoded in bytecodes instead and are not
 *  in the frame, which costs nothing here: none of them can be superseded,
 *  because they are the Blue Book's own and every one is implemented by a
 *  class this system cannot replace.
 */
static int
method_sends(st_oop method, st_oop selector_oop)
{
    uint32_t    slots;
    uint32_t    literals;
    uint32_t    i;

    if (!OM_is_present(method) || !OM_is_present(selector_oop))
        return 0;
    slots = OM_fetch_byte_length(method) / (uint32_t) sizeof(st_oop);
    if (slots == 0)
        return 0;
    literals = (uint32_t) ((OM_fetch_pointer(0, method) >> 1) & 63);
    for (i = 1; i <= literals && i < slots; ++i) {
        if (OM_fetch_pointer(i, method) == selector_oop)
            return 1;
    }
    return 0;
}

/*
 *  Every loaded method whose literal frame still names that object.
 *
 *  A global reference is compiled as a literal variable -- the Association
 *  itself sits in the frame -- so the test a send needs is the test a
 *  binding needs, and method_sends already is it.  What differs is why one
 *  asks: a superseded method is gone from its dictionary, and with it every
 *  name it read, so scanning the finished image is how a fault that has
 *  been corrected stops being reported as one.
 */
static unsigned
readers_of_literal(st_oop literal, char *out, size_t out_len)
{
    unsigned    found = 0;
    unsigned    named = 0;
    unsigned    ci;

    out[0] = '\0';
    for (ci = 0; ci < class_count; ++ci) {
        int     side;

        for (side = 0; side < 2; ++side) {
            st_oop      target = side ? classes[ci].metaclass_oop
                                      : classes[ci].class_oop;
            st_oop      dict;
            uint32_t    capacity;
            uint32_t    slot;

            if (!OM_is_present(target))
                continue;
            dict = OM_fetch_pointer(CLASS_METHOD_DICT, target);
            if (!OM_is_present(dict))
                continue;
            capacity = OM_method_dict_capacity(dict);
            for (slot = 0; slot < capacity; ++slot) {
                st_oop  key    = OM_method_dict_key(dict, slot);
                st_oop  method = OM_method_dict_value(dict, slot);

                if (!OM_is_present(method))
                    continue;
                if (!method_sends(method, literal))
                    continue;
                ++found;
                if (named >= 3)
                    continue;
                {
                    char    selector[128];
                    char    name[300];

                    OM_string_of(key, selector, sizeof selector);
                    snprintf(name, sizeof name, "%s%s%s>>%s",
                             named ? ", " : "", classes[ci].name,
                             side ? " class" : "", selector);
                    if (strlen(out) + strlen(name) + 1 < out_len) {
                        strcat(out, name);
                        ++named;
                    }
                }
            }
        }
    }
    if (found > named && strlen(out) + 16 < out_len)
        snprintf(out + strlen(out), out_len - strlen(out), " and %u more",
                 found - named);
    return found;
}

unsigned
BOOT_undeclared_still_read(st_undeclared_use *out, unsigned max)
{
    unsigned    n = 0;
    unsigned    i;

    for (i = 0; i < undeclared_count && n < max; ++i) {
        const char *name = undeclared_names[i];
        st_oop      binding;
        char        readers[256];

        if (name[0] >= 'A' && name[0] <= 'Z')
            continue;
        binding = global_association(name);
        if (!OM_is_present(binding))
            continue;
        /*  Something gave it a value after all; then it is not the fault.  */
        if (OM_fetch_pointer(ST_ASSOCIATION_VALUE, binding) != ST_NIL)
            continue;
        if (readers_of_literal(binding, readers, sizeof readers) == 0)
            continue;
        out[n].name = name;
        snprintf(out[n].readers, sizeof out[n].readers, "%s", readers);
        ++n;
    }
    return n;
}

/*
 *  Every loaded method that sends that selector, and every class other than
 *  this one that implements it.
 *
 *  Both questions, because they are the two ways a dropped name can still be
 *  spelled in the image and only one of them is a problem.  A name with
 *  senders is protocol something will ask for; a name with no senders and an
 *  implementor elsewhere is a collision -- `init:' is Parser's and
 *  `swap:with:' is SequenceableCollection's, and neither has anything to do
 *  with the class that lost its own.
 *
 *  Read-only: the selector arrives as an oop that was already interned, so
 *  nothing here can add to the symbol table the guard is reading.
 */
static unsigned
senders_of(st_oop selector_oop, const boot_class *skip, int skip_side,
           char *out, size_t out_len, char *elsewhere, size_t elsewhere_len)
{
    unsigned    found = 0;
    unsigned    named = 0;
    unsigned    ci;

    out[0] = '\0';
    elsewhere[0] = '\0';
    for (ci = 0; ci < class_count; ++ci) {
        int     side;

        for (side = 0; side < 2; ++side) {
            st_oop      target = side ? classes[ci].metaclass_oop
                                      : classes[ci].class_oop;
            st_oop      dict;
            uint32_t    capacity;
            uint32_t    slot;

            if (!OM_is_present(target))
                continue;
            dict = OM_fetch_pointer(CLASS_METHOD_DICT, target);
            if (!OM_is_present(dict))
                continue;
            capacity = OM_method_dict_capacity(dict);
            for (slot = 0; slot < capacity; ++slot) {
                st_oop  key    = OM_method_dict_key(dict, slot);
                st_oop  method = OM_method_dict_value(dict, slot);
                char    name[300];

                if (!OM_is_present(method))
                    continue;
                if (key == selector_oop
                 && !(&classes[ci] == skip && side == skip_side)
                 && elsewhere[0] == '\0')
                    snprintf(elsewhere, elsewhere_len, "%s%s",
                             classes[ci].name, side ? " class" : "");
                if (!method_sends(method, selector_oop))
                    continue;
                ++found;
                if (named >= 3)
                    continue;
                {
                    char    selector[128];

                    OM_string_of(key, selector, sizeof selector);
                    snprintf(name, sizeof name, "%s%s%s>>%s",
                             named ? ", " : "", classes[ci].name,
                             side ? " class" : "", selector);
                }
                if (strlen(out) + strlen(name) + 1 < out_len) {
                    strcat(out, name);
                    ++named;
                }
            }
        }
    }
    if (found > named && strlen(out) + 16 < out_len)
        snprintf(out + strlen(out), out_len - strlen(out), " and %u more",
                 found - named);
    return found;
}

static int
supersede_saw_method(const char *class_name, int class_side,
                     const char *category, const char *source,
                     const char *file, const st_source_lines *lines,
                     void *user)
{
    supersede_scan *scan = user;
    boot_class     *c;
    supersede_gap  *gap;
    char            selector[128];
    long            position;

    (void) category;
    (void) file;
    (void) lines;

    if (COMPILE_selector_of(source, selector, sizeof selector) != 0)
        return 1;                       /*  no pattern: not our question  */
    c = find_class(class_name);
    if (!c || !OM_is_present(c->class_oop))
        return 1;                       /*  the class went away entirely   */

    /*
     *  The symbol table is asked FIRST, and it decides both questions.
     *
     *  If nothing in the image spells this name, no method dictionary can
     *  be keyed by it, so the selector is certainly not answered -- and
     *  chain_defines must not be called, because looking a selector up
     *  interns it, which would add the symbol to the image the guard is
     *  supposed to be reading.  That is not a stylistic point: the first
     *  version grew the symbol table by one per gap, so the report claimed
     *  every gap was live, each having been made live by the check before
     *  it.  Asking in this order makes the guard read-only and the answer
     *  true at the same time.
     */
    position = symbol_find(selector, strlen(selector));
    if (position >= 0 && chain_defines(c, class_side, selector))
        return 1;

    ++scan->found;
    if (result)
        ++result->supersession_gaps;
    if (scan->count == sizeof scan->gaps / sizeof scan->gaps[0])
        return 1;
    gap = &scan->gaps[scan->count++];
    snprintf(gap->class_name, sizeof gap->class_name, "%s", class_name);
    snprintf(gap->selector, sizeof gap->selector, "%s", selector);
    gap->class_side = class_side;
    /*
     *  Most of what a supersession drops is the old implementation's own
     *  scaffolding: `makeRoomAtEnd' existed to serve an array the new class
     *  does not have, and losing it costs nothing.  Separating that from
     *  protocol something still wants is what keeps the list short enough
     *  to read.
     *
     *  The name EXISTING is not that question, and asking it that way put
     *  `init:' and `swap:with:' at the top of the list -- Parser implements
     *  the first and SequenceableCollection the second, and neither has
     *  anything to do with the class that lost its own.  Twelve of the
     *  fourteen names reported that way were collisions.  The question is
     *  whether a loaded method SENDS it, and the answer comes with the
     *  senders named, because that is what turns the report into work
     *  somebody can do.
     *
     *  Still a filter and not a proof: a send is untyped, so
     *  `SortedCollection>>sort:' sending `swap:with:' to itself would count
     *  for Set>>swap:with: too if anything sent it at all.  It errs toward
     *  showing too much, which is the only direction a guard may err in.
     */
    gap->senders[0]   = '\0';
    gap->elsewhere[0] = '\0';
    if (position >= 0
     && senders_of(symbols[position], c, class_side,
                   gap->senders, sizeof gap->senders,
                   gap->elsewhere, sizeof gap->elsewhere) > 0)
        gap->known = gap->elsewhere[0] ? 1 : 2;
    else
        gap->known = 0;
    return 1;
}

static void
report_gaps(const supersede_scan *scan, int known, const char *heading)
{
    unsigned    shown = 0;
    unsigned    i;

    for (i = 0; i < scan->count; ++i) {
        const supersede_gap *g = &scan->gaps[i];

        if (g->known != known)
            continue;
        if (shown++ == 0)
            fprintf(stderr, "st2026: %s\n", heading);
        /*
         *  Named one per line rather than tallied.  A count answers "how
         *  bad", which is what one asks after already knowing which -- and
         *  not knowing which is the entire failure this guards against.
         */
        if (shown <= 30) {
            char    what[512];

            snprintf(what, sizeof what, "%s%s>>%s", g->class_name,
                     g->class_side ? " class" : "", g->selector);
            if (g->senders[0] && g->elsewhere[0])
                fprintf(stderr, "  %-40s sent by %s -- answered by %s\n",
                        what, g->senders, g->elsewhere);
            else if (g->senders[0])
                fprintf(stderr, "  %-40s sent by %s\n", what, g->senders);
            else if (g->elsewhere[0])
                fprintf(stderr, "  %-40s the name is %s's\n",
                        what, g->elsewhere);
            else
                fprintf(stderr, "  %s\n", what);
        }  else if (shown == 31) {
            fprintf(stderr, "  ... and more\n");
        }
    }
}

static int
check_supersessions(void)
{
    static const st_source_sink sink = { NULL, NULL, NULL,
                                         supersede_saw_method, NULL };
    const st_names *dropped = PROFILE_superseded_files();
    supersede_scan *scan;
    unsigned        i;

    if (dropped->count == 0)
        return 1;
    scan = (supersede_scan *) calloc(1, sizeof *scan);
    if (!scan) {
        boot_fail("out of memory checking supersessions");
        return 0;
    }
    for (i = 0; i < dropped->count; ++i) {
        char    error[256];

        /*
         *  A file that cannot be re-read is not a load failure -- it was
         *  deliberately not loaded.  It means only that this file's
         *  protocol went unchecked, which is worth one line and no more.
         */
        if (!SRC_read(dropped->items[i], &sink, scan, error, sizeof error))
            fprintf(stderr, "st2026: cannot re-read superseded %s: %s\n",
                    dropped->items[i], error);
    }
    report_gaps(scan, 2,
                "superseded protocol that is GONE, still sent, and answered "
                "by nothing -- these are holes:");
    report_gaps(scan, 1,
                "superseded protocol whose name another class answers "
                "(so the senders below probably mean that one):");
    report_gaps(scan, 0,
                "superseded protocol that nothing sends at all "
                "(the old implementation's own scaffolding):");
    if (scan->found)
        fprintf(stderr,
                "st2026: %u selector%s lost to supersession across %u file%s\n",
                scan->found, scan->found == 1 ? "" : "s",
                dropped->count, dropped->count == 1 ? "" : "s");
    free(scan);
    return 1;
}

static int
boot_build_locked(const char *const *paths, const int *dialects,
                  unsigned path_count, st_bootstrap_result *out)
{
    unsigned    i;

    result = out;
    memset(out, 0, sizeof *out);
    reset_bootstrap_state();
    reserved_class_count = 0;
    global_count = 0;

    /*
     *  A heap of its own: whatever this thread's registers name -- a build
     *  before this one in the same process, and the runs on it -- is in
     *  the heap OM_init replaces, so they are forgotten, not released.
     *  run_method_with's clear lets go of what they hold (Bugs11
     *  SIDE-13), and released in the new heap they would take a count
     *  from whatever it keeps at the entries they name; test_bootstrap
     *  builds twice.
     */
    ST_interp_forget_registers();
    if (OM_init() != 0) {
        boot_fail("cannot initialize the object memory");
        return -1;
    }
    if (!allocate_fixed_objects())
        return -1;

    smalltalk      = ST_SMALLTALK;
    globals_values = OM_instantiate_pointers(ST_NIL, GLOBALS_FIRST);
    OM_increase_ref(globals_values);
    /*
     *  Published immediately, so that a lookup during the bootstrap finds
     *  what has been defined so far and a reload finds all of it.
     */
    OM_store_pointer(0, ST_SMALLTALK, globals_values);

    path_dialects = dialects;
    string_hash_kind = -1;      /*  which String>>hash: not known yet  */

    /*  Pass zero: read every definition, so forward references resolve.  */
    for (i = 0; i < path_count; ++i) {
        current_dialect = dialects ? dialects[i] : ST_DIALECT_BLUE_BOOK;
        if (!read_source(paths[i], 1))
            return -1;
    }
    if (class_count == 0) {
        boot_fail("no class definitions found");
        return -1;
    }
    if (ST_env_switch("ST_BOOT_LOG")) {
        unsigned    k;

        fprintf(stderr, "  %u class definitions:\n", class_count);
        for (k = 0; k < class_count; ++k)
            fprintf(stderr, "    %-24s super=%-20s ivars=%u%s\n",
                    classes[k].name, classes[k].superclass,
                    classes[k].ivars.count,
                    classes[k].indexable
                        ? (classes[k].bytes ? " bytes"
                            : (classes[k].words ? " words" : " pointers"))
                        : "");
    }
    if (!resolve_all_ivars())
        return -1;
    if (!allocate_class_objects())
        return -1;
    if (!link_class_objects())
        return -1;
    if (!adopt_symbols())
        return -1;
    if (!adopt_associations())
        return -1;
    if (!finish_fixed_objects())
        return -1;

    if (ST_env_switch("ST_BOOT_LOG")) {
        unsigned    k;

        fprintf(stderr, "  %u globals defined\n", global_count);
        for (k = 0; k < global_count && k < 8; ++k) {
            char    text[64];

            OM_string_of(OM_fetch_pointer(ST_ASSOCIATION_KEY,
                             OM_fetch_pointer(k, globals_values)),
                         text, sizeof text);
            fprintf(stderr, "    [%u] '%s'\n", k, text);
        }
        fprintf(stderr, "  lookup Character -> %llu\n",
                (unsigned long long) global_association("Character"));
    }

    /*  Pass two: compile, now that every name resolves.  */
    for (i = 0; i < path_count; ++i) {
        current_dialect = dialects ? dialects[i] : ST_DIALECT_BLUE_BOOK;
        if (!read_source(paths[i], 0))
            return -1;
    }

    if (!flatten_traits())
        return -1;
    /*
     *  After flattening, because a trait can be where initialize comes
     *  from -- and after the compile pass, because "does this class say
     *  new itself" cannot be answered before its methods are in.
     */
    if (!synthesize_initializing_new())
        return -1;
    /*
     *  Last, because the question is about the finished image: a selector
     *  can arrive from a trait, from an extension file loaded later, or
     *  from the synthesized `new' just above.
     */
    if (!check_supersessions())
        return -1;

    install_closure_support();
    return 0;
}


/*
 *  Tell the VM where BlockClosure is, if the profile loaded one.
 *
 *  Not a guaranteed object pointer: the Blue Book's table ends at 56 and a
 *  bb build reads a real 1983 image where the numbers above that are
 *  ordinary objects.  The VM-state slots are the right home, and they carry
 *  through a snapshot, which a C static would not.
 *
 *  A profile without BlockClosure leaves the slot nil, and then every
 *  closure primitive fails and the closure bytecodes are unreachable.  That
 *  is not a degraded mode, it is the Blue Book, and it is what the bb build
 *  runs.
 */
static void
install_closure_support(void)
{
    st_oop  closure_class = BOOT_global("BlockClosure");

    if (OM_is_present(closure_class)) {
        st_om_vm_state[ST_VM_CLASS_BLOCK_CLOSURE] = closure_class;
        OM_increase_ref(closure_class);
    }
    {
        st_oop  selector = BOOT_intern_symbol("aboutToReturn:through:", NULL);

        if (OM_is_present(selector)) {
            st_om_vm_state[ST_VM_SELECTOR_ABOUT_TO_RETURN] = selector;
            OM_increase_ref(selector);
        }
    }
    /*
     *  And #outOfMemory, which the interpreter sends when it cannot allocate
     *  a context for a method it has already found.
     *
     *  Bound here and CHECKED there: the interpreter looks the selector up
     *  in the receiver's class before sending, exactly as send_cannot_return
     *  does, so a profile in which nothing implements it stops the way it
     *  always did rather than sending into a doesNotUnderstand while it is
     *  out of room.
     */
    {
        st_oop  selector = BOOT_intern_symbol("outOfMemory", NULL);

        if (OM_is_present(selector)) {
            st_om_vm_state[ST_VM_SELECTOR_OUT_OF_MEMORY] = selector;
            OM_increase_ref(selector);
        }
    }
    /*
     *  And #recursionDepthExceeded, sent when a stack reaches
     *  ST_MAX_CALL_DEPTH frames.  Bound and checked exactly as the one
     *  above is, so a profile in which nothing implements it -- the Blue
     *  Book one -- keeps 1983's behaviour of running until the table is
     *  gone.
     */
    {
        st_oop  selector = BOOT_intern_symbol("recursionDepthExceeded", NULL);

        if (OM_is_present(selector)) {
            st_om_vm_state[ST_VM_SELECTOR_DEPTH_EXCEEDED] = selector;
            OM_increase_ref(selector);
        }
    }
    /*
     *  And #corruptMethod, sent when a method's bytes or a context's
     *  registers turn out not to be executable (Bugs3 B11).  Bound and
     *  checked exactly as the two above are: a profile in which nothing
     *  implements it gets the abandoned activation's nil and a line on
     *  stderr, which is what the interpreter can do on its own.
     */
    {
        st_oop  selector = BOOT_intern_symbol("corruptMethod", NULL);

        if (OM_is_present(selector)) {
            st_om_vm_state[ST_VM_SELECTOR_CORRUPT_METHOD] = selector;
            OM_increase_ref(selector);
        }
    }
}

/*
 *  BOOT_build kept the caller's result pointer in a static so that later
 *  steps could count what they did.  Everything that runs AFTER it -- a doIt
 *  compiled against the finished image, say -- still interns symbols, and
 *  BOOT_intern_symbol still incremented through that pointer.  By then the
 *  caller's st_bootstrap_result is usually a dead stack frame, which is a
 *  write to a returned function's locals: harmless for years, then not.
 *
 *  The pointer is dropped here, where the counting ends.
 */
int
BOOT_build_dialects(const char *const *paths, const int *dialects,
                    unsigned path_count, st_bootstrap_result *out)
{
    int status;

    /*
     *  Nothing C holds survives a collection unless the walk can see it --
     *  and that includes everything this file holds WHILE IT BUILDS.  The
     *  roots used to be installed after boot_build_locked returned, so a
     *  collection during the build walked the fixed classes alone: the
     *  first one freed the symbol table, every class not at a fixed oop,
     *  and every literal of the method being compiled, and the rest of
     *  the build allocated into their slots.  No shipped profile collected
     *  mid-build, by a margin of about fifteen percent; one method with a
     *  150,000-element literal did, and its array's first element came
     *  out as the 106,605th string (Bugs6 COMP-2).  Installed first, the
     *  walk sees the builder's tables from the start -- they are empty
     *  until filled, and the walk ignores what is not an object -- and the
     *  compiler's own chain (COMPILE_visit_roots) covers the method in
     *  flight.
     */
    ST_interp_install_roots(BOOT_provide_roots);
    symbol_cache_rooted = 1;            /*  Bugs07 X-3  */
    status = boot_build_locked(paths, dialects, path_count, out);

    result = NULL;
    path_dialects = NULL;
    return status;
}

int
BOOT_build(const char *const *paths, unsigned path_count,
           st_bootstrap_result *out)
{
    return BOOT_build_dialects(paths, NULL, path_count, out);
}

/*
 *  Give every symbol its class.
 *
 *  Symbols are interned from the first moment a name is needed, which is
 *  long before the class named Symbol exists -- the class objects are built
 *  in the order the sources were read, and the first of them has a name that
 *  must be interned to be stored.  Those early symbols were created with a
 *  nil class and stayed that way.
 *
 *  The effect was beautifully arbitrary: whether a class could print its own
 *  name depended on where its source file sorted relative to
 *  Collections-Text/Symbol.  Set printed, OrderedCollection did not, and the
 *  reason was alphabetical.
 */
static int
adopt_symbols(void)
{
    st_oop      symbol_class = BOOT_global("Symbol");
    unsigned    i;

    if (!OM_is_present(symbol_class)) {
        boot_fail("the kernel must define Symbol");
        return 0;
    }
    for (i = 0; i < symbol_count; ++i) {
        if (OM_fetch_class(symbols[i]) != symbol_class)
            OM_set_class_of_object(symbols[i], symbol_class);
    }
    return 1;
}

/*
 *  Give every global binding its class.
 *
 *  The same problem as the symbols above, and it went unnoticed for longer
 *  because it hid so much better.  A binding is made the first time a name
 *  is needed, which for the first seventeen of them is before the class
 *  named Association exists -- Association is itself the seventeenth.  Those
 *  carried a nil class.
 *
 *  Nothing about the classes they name stopped working, because a compiled
 *  method holds the binding itself and reads its value field directly; the
 *  interpreter never asks a binding what class it is.  Only ONE thing does,
 *  and it is Dictionary>>add:, which sends #key to what it is given.  So the
 *  seventeen were silently refused by the system dictionary, and
 *  "Smalltalk includesKey: #Array" answered false in a system where Array
 *  worked perfectly -- as did OrderedCollection, Stream, Interval and every
 *  other collection and stream in the kernel.
 *
 *  It cost seventeen doesNotUnderstand lines during the bootstrap, which is
 *  the whole of what it looked like from outside.
 */
static int
adopt_associations(void)
{
    st_oop      association_class = BOOT_global("Association");
    unsigned    i;

    if (!OM_is_present(association_class)) {
        boot_fail("the kernel must define Association");
        return 0;
    }
    for (i = 0; i < global_count; ++i) {
        st_oop  binding = OM_fetch_pointer(i, globals_values);

        if (OM_is_present(binding)
         && OM_fetch_class(binding) != association_class)
            OM_set_class_of_object(binding, association_class);
    }
    return 1;
}

/*
 *  Append one method's source in chunk format, answering which file it went
 *  in and where it started.
 *
 *  A bang inside the text is doubled, which is the chunk format's own escape
 *  and what nextChunk undoes on the way back out.  Answers 0 when there is
 *  nowhere left to put it, which the caller reports.
 */
static int
remember_source(const char *text, unsigned *file_index, size_t *position)
{
    size_t          n = strlen(text);
    size_t          doubled = 0;
    size_t          i;
    source_file    *f;

    for (i = 0; i < n; ++i) {
        if (text[i] == '!')
            ++doubled;
    }
    /*  The text, its doubled bangs, the terminating bang, and the filler.  */
    {
        size_t  want = n + doubled + 2;

        while (source_current < SOURCE_FILES) {
            size_t  have = source_files[source_current].length;

            if (source_current == SOURCE_CHANGES) {
                ++source_current;       /*  reserved for the changes file  */
                continue;
            }
            if (have + want <= SOURCE_FILE_LIMIT)
                break;
            ++source_current;
        }
        if (source_current >= SOURCE_FILES) {
            ++source_overflowed;
            return 0;
        }
        f = &source_files[source_current];
        if (f->length + want > f->capacity) {
            size_t  grow = f->capacity ? f->capacity * 2 : 65536;

            while (grow < f->length + want)
                grow *= 2;
            {
                char *grown = (char *) realloc(f->text, grow);

                if (!grown)
                    return 0;
                f->text     = grown;
                f->capacity = grow;
            }
        }
    }
    /*
     *  The filler.  Position zero is how a CompiledMethod says it has no
     *  source at all, so nothing real may start there.
     */
    if (f->length == 0)
        f->text[f->length++] = '!';

    *file_index = source_current;
    *position   = f->length;
    for (i = 0; i <= n; ++i) {
        char    c = (i < n) ? text[i] : '!';

        f->text[f->length++] = c;
        if (i < n && c == '!')
            f->text[f->length++] = c;
    }
    return 1;
}


/*  ----------  Roots  ----------  */

/*
 *  Everything the bootstrap holds in C.
 *
 *  A marking collection rebuilds every reference count from this walk, so
 *  the OM_increase_ref calls scattered through this file protect nothing on
 *  their own -- interp.h says so in as many words, and the bootstrap was
 *  ignoring it.  The symptom was a symbol being freed and its table slot
 *  reused while C still held the pointer, which then read as a different
 *  string entirely: the same text hashed to two different values depending
 *  on whether a collection had happened in between.
 */
void
BOOT_provide_roots(om_visit_fn visit)
{
    unsigned    i;
    unsigned    k;

    visit(smalltalk);
    visit(globals_values);
    visit(symbol_table);
    visit(symbol_table_assoc);
    for (i = 0; i < symbol_count; ++i)
        visit(symbols[i]);
    for (i = 0; i < class_count; ++i) {
        visit(classes[i].class_oop);
        visit(classes[i].metaclass_oop);
        visit(classes[i].metaclass_association);
        for (k = 0; k < classes[i].cvars.count; ++k)
            visit(classes[i].cvar_assoc[k]);
    }
}

/*  ----------  The display  ----------  */

/*
 *  Give the image a screen to draw on.
 *
 *  In a 1983 image Display is a DisplayScreen that was made when the image
 *  was built and has been carried forward by every snapshot since.  Building
 *  from nothing, someone has to make the first one, and it cannot be
 *  Smalltalk code: DisplayScreen class>>new would need a Display to ask how
 *  big the screen is.
 *
 *  The bits are a WordArray of whole words per scan line, which is what
 *  Form>>setExtent:fromArray:setOffset: would allocate and what BitBlt
 *  assumes.  Telling the graphics layer which Form is the screen is what
 *  primitive 102 does when Smalltalk sends beDisplay; doing it here means an
 *  image can draw before it has run any code of its own.
 */
int
BOOT_install_display(unsigned width, unsigned height)
{
    st_oop      screen_class = BOOT_global("DisplayScreen");
    st_oop      word_array   = BOOT_global("WordArray");
    st_oop      screen = ST_NIL;
    st_oop      bits   = ST_NIL;
    st_oop      origin;
    uint32_t    raster = (width + 15) / 16;
    st_held     held;
    int         made = 0;

    if (!OM_is_present(screen_class) || !OM_is_present(word_array)) {
        boot_fail("the sources must define DisplayScreen and WordArray");
        return 0;
    }
    /*
     *  The bits are held while the screen is made, and the screen while
     *  its origin is: the collection run for the origin Point freed the
     *  DisplayScreen, the Point was given its entry, and the stores below
     *  went into a 24-byte body that BitBlt then wrote 38 KB into (Bugs07
     *  OM-5).  define_global holds the screen from there.
     */
    ST_hold_enter(&held);
    ST_hold(&held, &bits);
    ST_hold(&held, &screen);
    bits = OM_instantiate_words(word_array, raster * height);
    if (!OM_is_present(bits))
        goto out;
    screen = OM_instantiate_pointers(screen_class, 4);
    if (!OM_is_present(screen))
        goto out;
    OM_increase_ref(screen);
    OM_store_pointer(ST_FORM_BITS, screen, bits);

    origin = OM_instantiate_pointers(ST_CLASS_POINT, 2);
    if (!OM_is_present(origin))
        goto out;
    OM_store_pointer(0, origin, OM_int_oop(0));
    OM_store_pointer(1, origin, OM_int_oop(0));

    OM_store_pointer(ST_FORM_WIDTH,  screen, OM_int_oop((st_int) width));
    OM_store_pointer(ST_FORM_HEIGHT, screen, OM_int_oop((st_int) height));
    OM_store_pointer(ST_FORM_OFFSET, screen, origin);

    define_global("Display", screen);
    GFX_set_display(screen);
    made = 1;
out:
    ST_hold_leave(&held);
    return made;
}

/*  ----------  Class-side initialisers  ----------  */

/*
 *  Look a selector up in one method dictionary, without walking superclasses.
 *
 *  Not walking is the point: Object class>>initialize would otherwise be
 *  found for every class in the image and run 226 times.  Only a class that
 *  DEFINES an initializer should get one.
 */
static st_oop
method_in_dictionary(st_oop dict, const char *selector)
{
    uint32_t    capacity;
    uint32_t    slot;
    st_oop      wanted;

    if (!OM_is_present(dict))
        return ST_OOP_INVALID;
    wanted   = BOOT_intern_symbol(selector, NULL);
    capacity = OM_method_dict_capacity(dict);
    for (slot = 0; slot < capacity; ++slot) {
        if (OM_method_dict_key(dict, slot) == wanted)
            return OM_method_dict_value(dict, slot);
    }
    return ST_OOP_INVALID;
}

/*
 *  The same, but walking the superclass chain -- an ordinary method lookup.
 *
 *  method_in_dictionary deliberately does not inherit, because an
 *  initializer must belong to the class that defines it.  Calling a method
 *  is the opposite case: Dictionary class does not define new:, it inherits
 *  it, and refusing to look up the chain simply fails to find it.
 */
static st_oop
lookup_in_chain(st_oop class_oop, const char *selector)
{
    unsigned    depth = 0;

    while (OM_is_present(class_oop) && depth++ < 64) {
        st_oop  found = method_in_dictionary(
                            OM_fetch_pointer(CLASS_METHOD_DICT, class_oop),
                            selector);

        if (OM_is_present(found))
            return found;
        class_oop = OM_fetch_pointer(CLASS_SUPERCLASS, class_oop);
    }
    return ST_OOP_INVALID;
}

/*
 *  Activate one method on one receiver and run it to completion.
 *
 *  A context whose sender is nil, exactly as the drivers build for a doIt,
 *  so a return with no sender simply stops the interpreter.
 */
static int
run_method_with(st_oop method, st_oop receiver, st_oop *args,
                unsigned argc, uint64_t budget)
{
    st_held     held;
    st_oop      context;
    unsigned    i;
    uint32_t    slots;

    /*
     *  The method, the receiver and the arguments are the caller's, and are
     *  often fresh: install_class_organization makes the protocol String
     *  in args[1] the moment before it calls.  Until they are in the
     *  context nothing the walk can see holds them, and the context is an
     *  allocation -- one that runs a collection often enough (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &method);
    ST_hold(&held, &receiver);
    if (argc)
        ST_hold_n(&held, args, argc);
    /*
     *  Sixty-four slots, or the method's own frame when that is larger:
     *  a class initializer is ordinary source, and one whose stack goes
     *  deeper than a fixed context overflowed it (Bugs07 X-11, found with
     *  -eval's and -startup's).
     */
    slots = ST_context_slots_for(
                OM_fetch_pointer(ST_METHOD_HEADER_INDEX, method));
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      slots > 64 ? slots : 64);
    if (!OM_is_present(context)) {
        ST_hold_leave(&held);
        return 0;
    }
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, method);
    OM_store_pointer(ST_CTX_RECEIVER, context, receiver);
    /*  Arguments are the first temporaries, which is where the frame keeps
     *  them and where the compiler numbers them from.  */
    for (i = 0; i < argc; ++i)
        OM_store_pointer(ST_CTX_TEMP_FRAME_START + i, context, args[i]);
    OM_store_pointer(ST_CTX_IP, context,
                     OM_int_oop((st_int)
                        (BOOT_method_initial_ip(method) + 1)));
    /*  The stack begins ABOVE the temporaries, not at zero.  */
    OM_store_pointer(ST_CTX_SP, context,
                     OM_int_oop((st_int) ST_header_temporary_count(
                                    OM_fetch_pointer(0, method))));
    ST_hold_leave(&held);           /*  the context holds them now  */

    /*
     *  Every register, but not the chains of what C holds: the caller is
     *  in the middle of a function and may be holding the very objects it
     *  sends this to (see ST_interp_clear_registers).  And the last run's
     *  context and processes let go of, its answer kept until a
     *  collection: a caller may still be reading it (Bugs11 SIDE-13).
     */
    ST_interp_clear_registers();
    st_vm.active_context = ST_NIL;
    ST_set_active_context(context);
    st_vm.running      = 1;
    st_vm.return_value = ST_NIL;
    ST_interp_run(budget);
    return !st_vm.running;
}

static int
run_method_on(st_oop method, st_oop receiver, uint64_t budget)
{
    return run_method_with(method, receiver, NULL, 0, budget);
}

/*
 *  Give the library a symbol table holding the symbols we already interned.
 *
 *  Symbol class>>initialize cannot run in a new image: it interns 128
 *  one-character symbols, interning consults hasInterned:ifTrue:, and that
 *  reads the very table being built.  In a real 1983 image build the
 *  circularity never arises because the image is MUTATED from an older one
 *  that already had a table.  Building from nothing, we have to close the
 *  loop ourselves.
 *
 *  The tables are created here, but the entries are placed by sending the
 *  image's own intern: -- so the bucket is chosen by the library's
 *  String>>hash rather than by a copy of it in C that could drift.  intern:
 *  answers an argument that is already a Symbol unchanged, so the symbols
 *  the compiler put in the literal frames stay the identical objects and
 *  #foo == 'foo' asSymbol holds.
 */
/*
 *  How many buckets the library's symbol table is SEEDED with: the smallest
 *  power of two that holds every symbol the build has made, and never
 *  fewer than USTABLE_MIN_BUCKETS.
 *
 *  That is the size Symbol class>>growTable would choose for those symbols,
 *  so the table starts at the size its first grow would give it and the
 *  build is left no grow to do.  It was 512 whatever the count -- eleven
 *  deep for a fresh image -- and the first symbol the image interned for
 *  itself grew it: inside classify:under:, under the Symbol lock, in one
 *  of the bootstrap's budgeted sends.  Up to 8,192 symbols that grow fitted
 *  the budget.  One symbol more and the new table was 16,384
 *  OrderedCollections to make, fill and turn into Arrays, the budget ran
 *  out in the middle, nothing unwound, and the lock stayed held for good:
 *  every classify after it raised, no method was filed, and in the image
 *  that was written every process but the first waited for ever at its
 *  first compile (Bugs08 FIXES-4).  The shipped profiles hold six to seven
 *  thousand symbols, so one application was enough to cross it.
 *
 *  Growing while the image runs is still Symbol's business (Bugs4 COLL-1),
 *  and nothing on this side may take a modulus from this number:
 *  live_symbol_table answers the Array's own length, which is the only
 *  thing that stays true.
 */
#define USTABLE_MIN_BUCKETS 512

static uint32_t
symbol_table_buckets(uint32_t symbols)
{
    uint32_t    buckets = USTABLE_MIN_BUCKETS;

    while (buckets < symbols && buckets < (UINT32_C(1) << 30))
        buckets *= 2;
    return buckets;
}


/*
 *  String>>hash, as the IMAGE computes it -- and there are two images.
 *
 *  The bluebook profile runs 1983's method:
 *
 *      hash
 *          | l m |
 *          (l _ m _ self size) <= 2
 *            ifTrue: [l = 2 ifTrue: [m _ 3]
 *                     ifFalse: [l = 1
 *                                 ifTrue: [^((self at: 1) asciiValue
 *                                             bitAnd: 127) * 106].
 *                               ^21845]].
 *          ^(self at: 1) asciiValue * 48 + ((self at: (m - 1)) asciiValue + l)
 *
 *  three bytes of the string, chosen to keep the answer a 16-bit
 *  SmallInteger.  Smalltalk indexes from one, so "self at: (m - 1)" is byte
 *  m - 2 here.
 *
 *  Every other profile loads lib/Collections-Protocol, whose String>>hash
 *  is primitive 223 and reads the whole string: the 1983 formula gives
 *  'key1'..'key200' eleven distinct values, and a Dictionary of a thousand
 *  such keys was quadratic to fill (doc/JSON.md, where it was found).
 *
 *  Which one the image has is a fact about the compiled String>>hash and
 *  is read from the method (string_hash_is_primitive), not from the
 *  profile's name: the profile says what was loaded and the method says
 *  what will RUN.  It matters because the library's Symbol table is filled
 *  by this function and read by the image's own stringhash, so the two
 *  must be one function or a symbol placed here is one the image cannot
 *  find.  tests/unit/test_image.c holds them equal for both kinds.
 */
static uint32_t
string_hash_1983_of_text(const char *text, size_t length)
{
    size_t  m;

    if (length == 0)
        return 21845;
    if (length == 1)
        return (uint32_t) (text[0] & 127) * 106;
    m = (length == 2) ? 3 : length;
    return (uint32_t) (unsigned char) text[0] * 48
         + (uint32_t) (unsigned char) text[m - 2] + (uint32_t) length;
}

static uint32_t
string_hash_1983(st_oop string)
{
    uint32_t    length = OM_fetch_byte_length(string);
    uint32_t    m;

    if (length == 0)
        return 21845;
    if (length == 1)
        return (uint32_t) (OM_fetch_byte(0, string) & 127) * 106;
    m = (length == 2) ? 3 : length;
    return (uint32_t) OM_fetch_byte(0, string) * 48
         + (uint32_t) OM_fetch_byte(m - 2, string) + length;
}

/*
 *  Does the image's String>>hash declare primitive 223?  Read from the
 *  method dictionary each time until seed_symbol_table has fixed the
 *  answer in string_hash_kind -- fixed there and not earlier because
 *  until the library is compiled the method in the dictionary is 1983's,
 *  and an answer cached from that moment would be wrong for the rest of
 *  the image's life.  Nothing consults the library's table through this
 *  before the table exists, and the C index above has its own hash, so
 *  the lookup is cheap and the window is harmless.
 */
static int
string_hash_is_primitive(void)
{
    boot_class *string;
    st_oop      method;

    if (string_hash_kind >= 0)
        return string_hash_kind;
    string = find_class("String");
    if (!string || !OM_is_present(string->class_oop))
        return 0;
    method = method_in_dictionary(
                 OM_fetch_pointer(CLASS_METHOD_DICT, string->class_oop),
                 "hash");
    if (!OM_is_present(method))
        return 0;
    return ST_method_primitive_index(method) == ST_PRIMITIVE_STRING_HASH;
}

/*  The same formula on plain text, for interning a name not yet a Symbol. */
static uint32_t
BOOT_string_hash_of_text(const char *text, size_t length)
{
    return string_hash_is_primitive()
         ? ST_string_hash_text(text, length)
         : string_hash_1983_of_text(text, length);
}

uint32_t
BOOT_string_hash(st_oop string)
{
    if (!OM_is_present(string))
        return 0;
    return string_hash_is_primitive()
         ? ST_string_hash_object(string)
         : string_hash_1983(string);
}

/*
 *  Add one symbol to the library's hash table, in the bucket the image's own
 *  String>>hash chooses.  Buckets are Arrays grown by copying, which is what
 *  Symbol class>>intern: does; the table is seeded with a bucket per symbol
 *  or more, so the copies are of an element or two and the shape stays
 *  what the library expects rather than something faster that it cannot
 *  read.
 */
static int
place_in_symbol_table(st_oop sym)
{
    uint32_t    index;
    st_oop      table;
    uint32_t    buckets;
    st_oop      bucket;
    uint32_t    n;
    st_oop      grown;
    uint32_t    k;

    if (!symbol_table_ready || !OM_is_present(sym))
        return 0;
    table = live_symbol_table(&buckets);
    if (buckets == 0)
        return 0;
    index  = BOOT_string_hash(sym) % buckets;
    bucket = OM_fetch_pointer(index, table);
    n      = OM_is_present(bucket) ? OM_fetch_word_length(bucket) : 0;
    for (k = 0; k < n; ++k) {
        if (OM_fetch_pointer(k, bucket) == sym)
            return 0;           /*  already there  */
    }
    grown = OM_instantiate_pointers(ST_CLASS_ARRAY, n + 1);
    if (!OM_is_present(grown))
        return 0;
    for (k = 0; k < n; ++k)
        OM_store_pointer(k, grown, OM_fetch_pointer(k, bucket));
    OM_store_pointer(n, grown, sym);
    OM_store_pointer(index, table, grown);
    return 1;
}

static int
seed_symbol_table(st_boot_init_report *out)
{
    boot_class *symbol = find_class("Symbol");
    st_oop      single = ST_NIL;
    st_oop      table  = ST_NIL;
    st_oop      assoc;
    st_oop      intern;
    unsigned    i;
    st_held     held;
    /*  The 128 one-character symbols made below are counted in advance.  */
    uint32_t    buckets = symbol_table_buckets(symbol_count + 128);

    if (!symbol || !OM_is_present(symbol->metaclass_oop))
        return 1;               /*  a kernel without Symbol: nothing to do */

    /*
     *  Both Arrays are held until the class variables have them: 128
     *  Symbols and the buckets are made in between, and the collection the
     *  second Array alone could run freed the first -- the check below then
     *  failed and every initializer was silently skipped, or, past it, the
     *  table was filled into freed bodies (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &single);
    ST_hold(&held, &table);
    single = OM_instantiate_pointers(ST_CLASS_ARRAY, 128);
    table  = OM_instantiate_pointers(ST_CLASS_ARRAY, buckets);
    if (!OM_is_present(single) || !OM_is_present(table)) {
        ST_hold_leave(&held);
        return 0;
    }
    OM_increase_ref(single);
    OM_increase_ref(table);

    for (i = 0; i < 128; ++i) {
        char    text[2];

        text[0] = (char) i;
        text[1] = '\0';
        OM_store_pointer(i, single, BOOT_intern_symbol_n(text, 1, NULL));
    }
    for (i = 0; i < buckets; ++i) {
        st_oop  bucket = OM_instantiate_pointers(ST_CLASS_ARRAY, 0);

        if (!OM_is_present(bucket)) {
            ST_hold_leave(&held);
            return 0;
        }
        OM_store_pointer(i, table, bucket);
    }

    assoc = class_variable_association(symbol, "SingleCharSymbols", 0);
    if (assoc != ST_OOP_INVALID)
        OM_store_pointer(ST_ASSOCIATION_VALUE, assoc, single);
    assoc = class_variable_association(symbol, "USTable", 0);
    if (assoc != ST_OOP_INVALID) {
        OM_store_pointer(ST_ASSOCIATION_VALUE, assoc, table);
        symbol_table_assoc = assoc;
    }
    symbol_table = table;
    ST_hold_leave(&held);           /*  BOOT_provide_roots visits it now  */

    /*  Now hand every symbol we interned to the library's own intern:.  */
    intern = method_in_dictionary(
                 OM_fetch_pointer(CLASS_METHOD_DICT, symbol->metaclass_oop),
                 "intern:");
    if (!OM_is_present(intern))
        return 1;
    out->symbols_total = symbol_count;

    /*
     *  The library is compiled, so which String>>hash the image runs is now
     *  settled; settle it here, before the first bucket is chosen by it.
     */
    string_hash_kind = string_hash_is_primitive();
    symbol_table_ready = 1;
    /*
     *  Place every symbol directly, computing the bucket in C.
     *
     *  The obvious alternative -- sending the image's own intern: 3601 times
     *  -- was tried and abandoned: it added two and a half seconds to every
     *  bootstrap and still placed only a sixth of them.  So the hash is
     *  computed here instead.  For the library's String>>hash that is the
     *  very function the primitive runs; for 1983's it is a duplicate in C,
     *  which is exactly the sort of copy that drifts.  What makes it safe
     *  is that the copy is CHECKED: tests/unit/test_image.c asks the image
     *  for the hash of a sample of symbols and fails if this disagrees with
     *  any of them.  A duplicate that is asserted equal is a cache; one
     *  that is trusted is a bug waiting for a rainy day.
     */
    for (i = 0; i < symbol_count; ++i) {
        if (place_in_symbol_table(symbols[i]))
            ++out->symbols_seeded;
    }
    return 1;
}

/*
 *  Make Smalltalk a real SystemDictionary holding the globals.
 *
 *  Until now Smalltalk has been a placeholder: the globals live in a C array
 *  and an Array of Associations, which the compiler can search but the image
 *  cannot.  A great deal of the library asks -- "Smalltalk at: #Foo put:",
 *  "Smalltalk includes:", "Smalltalk associationAt:" -- and Text class>>
 *  initialize is the first to be caught by it: finding no TextConstants in
 *  Smalltalk, it makes a fresh Dictionary and throws away the bindings every
 *  method compiled against.
 *
 *  The dictionary is built by the image, filled with the SAME Association
 *  objects the compiler handed out, and then swapped into the reserved
 *  pointer with become:.  Swapping is what become: is for, and it is why the
 *  object table earns its indirection: the interpreter names Smalltalk by a
 *  fixed pointer, and that pointer now names a real dictionary without
 *  anything else in the image having to be told.
 */
static int
install_system_dictionary(void)
{
    st_oop      cls = BOOT_global("SystemDictionary");
    st_oop      new_with;
    st_oop      add_to;
    st_oop      dict = ST_NIL;
    st_oop      arg;
    unsigned    i;
    st_held     held;

    if (!OM_is_present(cls))
        cls = BOOT_global("Dictionary");
    if (!OM_is_present(cls))
        return 1;               /*  a kernel without either: nothing to do  */

    new_with = lookup_in_chain(OM_fetch_class(cls), "new:");
    add_to   = lookup_in_chain(cls, "add:");
    if (!OM_is_present(new_with) || !OM_is_present(add_to))
        return 1;

    /*  Room to spare: a hashed collection that fills up stops working.  */
    arg = OM_int_oop((st_int) (global_count * 4 + 64));
    if (!run_method_with(new_with, cls, &arg, 1, 2000000))
        return 1;
    /*
     *  Held in C alone until the swap below makes it Smalltalk, across a
     *  send of add: for every global -- each one a context and whatever
     *  the dictionary's growth allocates (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &dict);
    dict = st_vm.return_value;
    if (!OM_is_present(dict)) {
        ST_hold_leave(&held);
        return 1;
    }
    OM_increase_ref(dict);

    for (i = 0; i < global_count; ++i) {
        arg = OM_fetch_pointer(i, globals_values);
        if (OM_is_present(arg)) {
            if (ST_env_switch("ST_GLOBAL_LOG")) {
                char    cname[64];

                char    kname[64];

                OM_class_name_of(OM_fetch_class(arg), cname, sizeof cname);
                OM_string_of(OM_fetch_pointer(ST_ASSOCIATION_KEY, arg),
                             kname, sizeof kname);
                if (strcmp(cname, "Association") != 0)
                    fprintf(stderr, "  global %u \"%s\" has class %s\n",
                            i, kname, cname);
            }
            run_method_with(add_to, dict, &arg, 1, 2000000);
        }
    }

    /*
     *  The reserved pointer must end up naming the real dictionary, so the
     *  two identities are exchanged rather than the contents copied.
     */
    if (ST_env_switch("ST_BOOT_LOG"))
        fprintf(stderr, "  Smalltalk: %u globals into a %u-slot dictionary\n",
                global_count, (unsigned) OM_fetch_word_length(dict));
    OM_swap_identities_at_boot(ST_SMALLTALK, dict);
    ST_hold_leave(&held);
    smalltalk = ST_SMALLTALK;
    system_dictionary_installed = 1;
    define_global("Smalltalk", ST_SMALLTALK);
    if (ST_env_switch("ST_BOOT_LOG")) {
        char name[64];

        OM_class_name_of(OM_fetch_class(ST_SMALLTALK), name, sizeof name);
        fprintf(stderr, "  Smalltalk: now a %s of %u slots; global = %llu,"
                        " ST_SMALLTALK = %llu, nil = %llu\n",
                name, (unsigned) OM_fetch_word_length(ST_SMALLTALK),
                (unsigned long long) BOOT_global("Smalltalk"),
                (unsigned long long) ST_SMALLTALK,
                (unsigned long long) ST_NIL);
    }
    return 1;
}

/*
 *  Give the image its Sensor and its window scheduler.
 *
 *  Both are made once when an image is built and carried forward by every
 *  snapshot after: InputSensor class>>initSensor assigns Sensor, and
 *  ControlManager is what ScheduledControllers holds.  Neither exists in an
 *  image built from sources, so a great deal of the interface asks nil for
 *  the cursor position or for the active controller and stops there.
 *
 *  They are created by sending the library's own constructors, so whatever
 *  those do to set an object up is done.
 */
static int
install_user_interface(void)
{
    /*
     *  Initialisers that BOOT_run_initializers cannot reach.
     *
     *  Object class>>initialize asks the user to confirm before resetting
     *  every dependency in the system, which is sensible in a running image
     *  and impossible in one being built -- there is nobody to ask.  Its two
     *  halves are separate methods, so they are called directly.  Without
     *  DependentsFields, addDependent: sends at:ifAbsent: to nil, and
     *  nothing in MVC can register interest in a model.
     */
    static const struct { const char *class_name; const char *selector; }
    directly[] = {
        { "Object",      "initializeDependentsFields" },
        { "Object",      "initializeErrorRecursion" },
        { "InputSensor", "initMap" },
        /*
         *  Behavior class>>init, not initialize, so BOOT_run_initializers
         *  never finds it.  It makes the three dictionaries addSelector:
         *  consults on every method installed -- so compiling anything
         *  inside the image asks nil for a selector without them.
         */
        { "Behavior",    "init" }
    };
    static const struct {
        const char *class_name;
        const char *constructor;
        const char *global;
    } wanted[] = {
        { "InputSensor",    "new",  "Sensor" },
        { "ControlManager", "new",  "ScheduledControllers" },
        /*
         *  Where the compiler puts a name it does not know.  Compiling
         *  anything inside the image reaches Encoder>>declareUndeclared:,
         *  which asks Undeclared for the name -- and asks nil, if nothing
         *  has made one.
         */
        { "Dictionary",     "new",  "Undeclared" },
        /*  And where it records what it has changed.  */
        { "ChangeSet",      "new",  "SystemChanges" },
        /*
         *  The directory every file operation goes through.
         *
         *  FileDirectory class>>directoryFromName:setFileName: is the door
         *  into the file system for FileList, FileModel, FileStream and the
         *  FormEditor, and its entire body is `directory _ Disk'.  With Disk
         *  nil the File List opens, draws its three panes and can never list
         *  anything -- the pattern reaches filesMatching:, which asks nil.
         *  Another of the globals 1983 made once and carried in the image.
         */
        { "PosixFileDirectory", "new", "Disk" }
    };
    unsigned    i;

    for (i = 0; i < sizeof directly / sizeof directly[0]; ++i) {
        st_oop  cls = BOOT_global(directly[i].class_name);
        st_oop  m;

        if (!OM_is_present(cls))
            continue;
        m = lookup_in_chain(OM_fetch_class(cls), directly[i].selector);
        if (OM_is_present(m))
            run_method_on(m, cls, 4000000);
    }

    /*
     *  A Transcript to report into.
     *
     *  Everything that wants to say something says it here -- the compiler
     *  reports its errors to Transcript, so with none there a compile error
     *  becomes "nil does not understand #show" and the real message is lost.
     *
     *  Made by SENDING new, not by allocating three fields and filling one.
     *  The hand-built one had an entryStream and nothing else, so its
     *  inherited `contents' and `isLocked' stayed nil -- which is invisible
     *  until something asks, and the thing that asks is the Transcript
     *  WINDOW: StringHolderView>>model: does `self editString: self
     *  getContents', getContents is `^model contents', and nil does not
     *  understand #asText.  Choosing `system transcript' from the desktop
     *  menu was a notifier every time.
     *
     *  TextCollector>>initialize does super initialize -- isLocked false,
     *  contents the empty string -- and then beginEntry, which makes its own
     *  WriteStream on a String.  That is all three fields, set the way the
     *  image expects them, by the image's own code.
     */
    {
        st_oop  collector_class = BOOT_global("TextCollector");

        if (OM_is_present(collector_class)) {
            st_oop  make = lookup_in_chain(OM_fetch_class(collector_class),
                                           "new");

            if (OM_is_present(make)
             && run_method_on(make, collector_class, 4000000)
             && OM_is_present(st_vm.return_value)
             && st_vm.return_value != ST_NIL) {
                OM_increase_ref(st_vm.return_value);
                define_global("Transcript", st_vm.return_value);
            }
        }
    }

    for (i = 0; i < sizeof wanted / sizeof wanted[0]; ++i) {
        st_oop  cls = BOOT_global(wanted[i].class_name);
        st_oop  make;


        if (!OM_is_present(cls))
            continue;
        make = lookup_in_chain(OM_fetch_class(cls), wanted[i].constructor);
        if (!OM_is_present(make))
            continue;
        if (!run_method_on(make, cls, 4000000))
            continue;
        if (OM_is_present(st_vm.return_value)) {
            OM_increase_ref(st_vm.return_value);
            define_global(wanted[i].global, st_vm.return_value);
        }
    }

    /*
     *  Prime the Sensor's idea of the current cursor.
     *
     *  InputSensor and Cursor each declare a class variable called
     *  CurrentCursor -- they are different bindings, which is what the 1983
     *  sources say and not a mistake -- and InputSensor's begins nil.  The
     *  first thing currentCursor: does is ask the old cursor for its offset,
     *  so showing any cursor at all fails until one is already shown.  In an
     *  image built in 1983 that knot was tied when the image was made; here.
     */
    {
        boot_class *sensor = find_class("InputSensor");
        st_oop      cursor_class = BOOT_global("Cursor");

        if (sensor && OM_is_present(cursor_class)) {
            st_oop  normal = lookup_in_chain(OM_fetch_class(cursor_class),
                                             "normal");

            if (OM_is_present(normal)
             && run_method_on(normal, cursor_class, 2000000)
             && OM_is_present(st_vm.return_value)) {
                st_oop  binding = class_variable_association(sensor,
                                      "CurrentCursor", 0);

                if (binding != ST_OOP_INVALID)
                    OM_store_pointer(ST_ASSOCIATION_VALUE, binding,
                                     st_vm.return_value);
            }
        }
    }

    /*
     *  The System Workspace, which nothing in the sources ever creates.
     *
     *  StringHolder class>>workspace answers the class variable Workspace,
     *  and StringHolder class>>initialize -- the only method that mentions
     *  it -- is ENTIRELY a comment:
     *
     *      "The class variables were initialized once, and subsequently
     *      filled with information.  Re-executing this method is therefore
     *      dangerous.
     *
     *      workSpace  _ StringHolder new."
     *
     *  So it was filled by hand in 1983 and carried by every snapshot after,
     *  and an image built from these sources has it nil.  Choosing `system
     *  workspace' from the desktop menu then hands nil to StringHolderView
     *  and the notifier says "Message not understood: contents", which names
     *  the symptom and not one word of the cause.  Same family as Sensor,
     *  ScheduledControllers, Transcript and the top Project.
     *
     *  The text is OURS.  1983's System Workspace is a page of Xerox's prose
     *  and example expressions, and that is exactly the thing in this project
     *  that carries no licence -- so this one says what is true of THIS
     *  system instead, which is more use anyway.
     */
    {
        boot_class *holder = find_class("StringHolder");
        st_oop      cls = BOOT_global("StringHolder");
        st_oop      binding = holder ? class_variable_association(holder,
                                           "Workspace", 0) : ST_OOP_INVALID;
        st_oop      make;

        if (OM_is_present(cls) && binding != ST_OOP_INVALID) {
            make = lookup_in_chain(OM_fetch_class(cls), "new");
            if (OM_is_present(make) && run_method_on(make, cls, 4000000)
             && OM_is_present(st_vm.return_value)) {
                st_held held;
                st_oop  workspace = st_vm.return_value;
                st_oop  text;

                /*  In C alone until the binding has it (Bugs07 OM-5).  */
                ST_hold_enter(&held);
                ST_hold(&held, &workspace);
                text = BOOT_make_string(
        /*
         *  Carriage returns, not newlines.  A Smalltalk-80 line ends with
         *  Character cr, which is 13, and the composition scanner breaks on
         *  that and on nothing else -- a 10 is just another character with no
         *  glyph, so the whole thing composes as one long paragraph.
         */
        "Smalltalk-2026.\r"
        "\r"
        "Select an expression and choose `do it' or `print it' from the\r"
        "yellow button menu.\r"
        "\r"
        "3 + 4 factorial\r"
        "(1 to: 10) inject: 0 into: [:a :b | a + b]\r"
        "Smalltalk at: #Transcript\r"
        "\r"
        "Display extent\r"
        "Display fill: (40@40 corner: 200@120) rule: 3 mask: Form black\r"
        "ScheduledControllers restore\r"
        "\r"
        "BrowserView openOn: SystemOrganization\r"
        "StringHolderView open\r"
        "\r"
        "This system runs bytecodes on every core.  Read doc/CONCURRENCY.md\r"
        "before writing anything that forks:\r"
        "\r"
        "Processor activeProcess\r"
        "[Transcript show: 'from a process'; cr] fork\r", NULL);

                if (OM_is_present(text)) {
                    st_oop  setter = lookup_in_chain(OM_fetch_class(workspace),
                                                     "contents:");

                    if (OM_is_present(setter))
                        run_method_with(setter, workspace, &text, 1, 2000000);
                }
                OM_increase_ref(workspace);
                OM_store_pointer(ST_ASSOCIATION_VALUE, binding, workspace);
                ST_hold_leave(&held);
            }
        }
    }

    /*
     *  The top project, made AFTER the things it is supposed to hold.
     *
     *  Project class>>initialize runs with the other class initializers, and
     *  the method it calls captures
     *
     *      projectWindows _ ScheduledControllers
     *
     *  -- which at that point is nil, because ScheduledControllers is made a
     *  few lines above here and not before.  Project>>initialProject also
     *  never assigns projectTranscript at all: 1983 left the top project's
     *  transcript nil, there being no way to have entered it from anywhere.
     *
     *  Both bite the instant somebody chooses `exit project' from the
     *  desktop menu.  Project>>exit is `projectHolder enter', the top
     *  project holds ITSELF, and Project>>enter does
     *
     *      TextCollector newTranscript: projectTranscript.
     *      ControlManager newScheduler: projectWindows.
     *
     *  So exiting installs nil as the Transcript and nil as
     *  ScheduledControllers, and every process that then asks
     *  `ScheduledControllers activeController' or `Transcript cr' answers
     *  doesNotUnderstand -- for ever, several hundred times a second, with
     *  no way back.  The session is over, from one menu item.
     *
     *  So run the initializer again now that both exist, and fill in the
     *  transcript the 1983 method leaves out.  Exiting the top project then
     *  re-enters it, which is exactly what `projectHolder _ self' says it
     *  should do.
     */
    {
        boot_class *project = find_class("Project");
        st_oop      cls = BOOT_global("Project");

        if (project && OM_is_present(cls)) {
            st_oop  init = lookup_in_chain(OM_fetch_class(cls), "initialize");
            st_oop  current;

            if (OM_is_present(init))
                run_method_on(init, cls, 4000000);
            current = lookup_in_chain(OM_fetch_class(cls), "current");
            if (OM_is_present(current)
             && run_method_on(current, cls, 2000000)
             && OM_is_present(st_vm.return_value)
             && st_vm.return_value != ST_NIL) {
                st_oop      top = st_vm.return_value;
                st_oop      transcript = BOOT_global("Transcript");
                unsigned    i;

                for (i = 0; i < project->all_ivars.count; ++i) {
                    if (strcmp(project->all_ivars.items[i],
                               "projectTranscript") != 0)
                        continue;
                    if (OM_is_present(transcript))
                        OM_store_pointer(i, top, transcript);
                    break;
                }
            }
        }
    }
    return 1;
}

/*
 *  Wire the subclass graph.
 *
 *  Behavior has four instance variables -- superclass, methodDict, format,
 *  subclasses -- and the bootstrap filled the first three.  The fourth was
 *  left nil for every class in the image, so "Object subclasses" answered
 *  an empty Set, and with it allSubclasses, withAllSubclasses, and every
 *  piece of reflection that walks DOWN the hierarchy rather than up.
 *
 *  It is the same shape as the method-dictionary bug: the image looks
 *  somewhere the bootstrap never filled, and answers something empty rather
 *  than failing.  "TestCase allSubclasses" answering nothing at all, in an
 *  image with three TestCase subclasses in it, is what found this.
 *
 *  Done by sending addSubclass:, not by building Sets in C.  Behavior's own
 *  method makes the Set, checks the relationship, and hashes the entry the
 *  way the image hashes it -- three things that would each have to be
 *  reproduced here, and would each be a place to get it subtly wrong.
 */
static int
install_subclass_graph(void)
{
    st_oop      behavior = BOOT_global("Behavior");
    st_oop      class_class = BOOT_global("Class");
    st_oop      add;
    unsigned    i;

    if (!OM_is_present(behavior))
        return 1;
    add = lookup_in_chain(behavior, "addSubclass:");
    if (!OM_is_present(add))
        return 1;

    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];
        boot_class *super;
        st_oop      args[1];

        if (!OM_is_present(c->class_oop))
            continue;
        super = superclass_of(c);
        /*
         *  A root class -- Object, with no superclass -- has a metaclass
         *  that DOES have one: `Object class superclass' is Class.  That
         *  is the one link that hangs the whole metaclass tree off the
         *  class tree, and it was the one link never made, because the
         *  loop below needs a superclass to send addSubclass: to and a
         *  root has none.  So `Class subclasses' was an empty Set, and
         *  SystemDictionary>>allBehaviorsDo: -- `aBlock value: Object.
         *  Object allSubclassesDo: aBlock', which in Smalltalk-80 reaches
         *  every metaclass through Class -- visited 383 behaviors and not
         *  one metaclass.  condenseChanges is built on it, and left every
         *  class-side method pointing into the changes file it had just
         *  replaced; allImplementorsOf:, allCallsOn: and
         *  recompileCallsOn: (the Browser's implementors and senders)
         *  never saw a class-side method (Bugs08 FILES-14).  Metaclass>>
         *  subclasses answers its own from its class's, so this one Set
         *  entry is all the graph lacked.
         */
        if (!super) {
            if (OM_is_present(c->metaclass_oop) && OM_is_present(class_class)) {
                args[0] = c->metaclass_oop;
                run_method_with(add, class_class, args, 1, 2000000);
            }
            continue;
        }
        if (!OM_is_present(super->class_oop))
            continue;
        args[0] = c->class_oop;
        run_method_with(add, super->class_oop, args, 1, 2000000);
        /*
         *  And the metaclass side, which has its own parallel chain:
         *  Foo class's superclass is Superclass class.
         */
        if (OM_is_present(c->metaclass_oop)
         && OM_is_present(super->metaclass_oop)) {
            args[0] = c->metaclass_oop;
            run_method_with(add, super->metaclass_oop, args, 1, 2000000);
        }
    }
    return 1;
}

/*
 *  One send of the bootstrap's filing -- a method under its protocol, a
 *  class under its category -- and whether it did what it was sent to do.
 *
 *  Each runs under a budget, and the answer used to be dropped.  A send
 *  that runs out of budget stops wherever it is, with nothing unwound: a
 *  lock it took is held for good, and the next send that wants the lock
 *  raises.  That is how a Symbol table grow that did not fit left the
 *  Symbol lock held, ten thousand classify:under: sends after it each
 *  printed `Mutex is already held by this process', and the build said
 *  `0 unfinished', wrote an image every process of which but the first
 *  hung, and exited 0 (Bugs08 FIXES-4).  So a send that did not finish,
 *  or that raised an Error nobody caught, fails the filing, and the
 *  filing fails the build: what was written is named in `failure', the
 *  rest is not attempted, and the caller writes no image (the rule Bugs07
 *  X-12 made for the symbol table, applied to what comes after it).
 */
static int
file_one(st_oop method, st_oop receiver, st_oop *args, unsigned argc,
         st_boot_init_report *out, const char *what)
{
    unsigned    errors = st_vm.unhandled_errors;
    int         finished = run_method_with(method, receiver, args, argc,
                                           2000000);

    if (finished && st_vm.unhandled_errors == errors)
        return 1;
    snprintf(out->filing_failure, sizeof out->filing_failure,
             "%s %s", what,
             finished ? "raised an error nothing handled"
                      : "did not finish within its budget");
    return 0;
}

/*
 *  Give every class an organization: its methods grouped by protocol.
 *
 *  The Browser's third pane lists them, and its fourth lists the selectors
 *  in the one chosen, so a class with no organization browses as empty however
 *  many methods it has.  Each class gets a ClassOrganizer and every selector
 *  is classified under the protocol its "methodsFor:" named.
 */
static int
install_class_organization(st_boot_init_report *out)
{
    st_oop      org_class = BOOT_global("ClassOrganizer");
    st_oop      make;
    st_oop      classify;
    unsigned    i;

    if (!OM_is_present(org_class))
        return 1;
    make     = lookup_in_chain(OM_fetch_class(org_class), "new");
    classify = lookup_in_chain(org_class, "classify:under:");
    if (!OM_is_present(make) || !OM_is_present(classify))
        return 1;

    /*  One organizer per class and per metaclass, made on first use.  */
    for (i = 0; i < method_protocol_count; ++i) {
        boot_class *c = &classes[method_protocols[i].class_index];
        st_oop      target = method_protocols[i].class_side ? c->metaclass_oop
                                                            : c->class_oop;
        st_oop      organization;
        st_oop      args[2];

        if (!OM_is_present(target))
            continue;
        organization = OM_fetch_pointer(CLASS_ORGANIZATION, target);
        if (!OM_is_present(organization) || organization == ST_NIL) {
            if (!run_method_on(make, org_class, 2000000))
                continue;
            organization = st_vm.return_value;
            if (!OM_is_present(organization))
                continue;
            OM_store_pointer(CLASS_ORGANIZATION, target, organization);
        }
        args[0] = method_protocols[i].selector;
        args[1] = BOOT_make_string(method_protocols[i].protocol, NULL);
        if (!file_one(classify, organization, args, 2, out,
                      "classify:under: of a method")) {
            st_oop      name = method_protocols[i].selector;
            char        selector[128];
            size_t      used = strlen(out->filing_failure);
            uint32_t    k;
            uint32_t    n = OM_is_object(name)
                            ? (uint32_t) OM_fetch_byte_length(name) : 0;

            for (k = 0; k < n && k + 1 < sizeof selector; ++k)
                selector[k] = (char) OM_fetch_byte(k, name);
            selector[k] = '\0';
            snprintf(out->filing_failure + used,
                     sizeof out->filing_failure - used,
                     " (%s%s>>%s under '%s')", c->name,
                     method_protocols[i].class_side ? " class" : "",
                     selector, method_protocols[i].protocol);
            return 0;
        }
    }
    return 1;
}

/*
 *  File each class's comment where the Browser reads it.
 *
 *  Through the image's own `comment:', which writes the chunk form -- the
 *  class name, `comment:', and the text as a store string -- into the
 *  class's organization, exactly as accepting one in a Browser does.  Doing
 *  it in C would mean a second encoding of the same thing, and
 *  ClassDescription>>comment reads it back with `String readFromString:',
 *  so the two would have to agree for ever.
 *
 *  After install_class_organization, because `comment:' sends
 *  `self organization' and a class with none makes one -- which is fine,
 *  and then the organization pass would find one already there and skip
 *  classifying its selectors into it.
 */
static void
forget_class_comments(void)
{
    unsigned    i;

    for (i = 0; i < class_comment_count; ++i) {
        free(class_comments[i].class_name);
        free(class_comments[i].text);
    }
    free(class_comments);
    class_comments         = NULL;
    class_comment_count    = 0;
    class_comment_capacity = 0;
}

static int
install_class_comments(void)
{
    st_oop      remote_class = BOOT_global("RemoteString");
    st_oop      maker;
    unsigned    i;

    /*
     *  A profile with no RemoteString -- the bare kernel -- has nowhere to
     *  put a comment, and that is not an error: it is a system that does
     *  not have the class the Browser reads them through.
     */
    if (!OM_is_present(remote_class)) {
        forget_class_comments();
        return 1;
    }
    maker = lookup_in_chain(OM_fetch_class(remote_class),
                            "newFileNumber:position:");
    if (!OM_is_present(maker)) {
        forget_class_comments();
        return 1;
    }

    for (i = 0; i < class_comment_count; ++i) {
        boot_class *c = find_class(class_comments[i].class_name);
        st_oop      target;
        st_oop      organization;
        st_held     held;
        int         made;
        st_oop      args[2];
        unsigned    file_index = 0;
        size_t      position = 0;
        char       *chunk;
        size_t      n;
        size_t      j;
        size_t      k;

        if (!c)
            continue;               /*  a trait, or a class this profile has not */
        target = class_comments[i].class_side ? c->metaclass_oop
                                              : c->class_oop;
        if (!OM_is_present(target))
            continue;

        /*
         *  The text as ClassDescription>>comment: would have filed it: the
         *  class name, `comment:', a carriage return, and the comment as a
         *  string literal with its quotes doubled.  comment reads it back
         *  with `String readFromString:', which takes the first literal it
         *  finds, so the prefix is for a person reading the file.
         */
        {
            size_t  quotes = 0;

            n = strlen(class_comments[i].text);
            for (j = 0; j < n; ++j) {
                if (class_comments[i].text[j] == '\'')
                    ++quotes;
            }
            n += quotes;            /*  each quote is doubled  */
        }
        chunk = (char *) malloc(strlen(class_comments[i].class_name)
                                + strlen(" class comment:") + n + 4);
        if (!chunk)
            continue;
        k = 0;
        {
            const char *name = class_comments[i].class_name;

            while (*name)
                chunk[k++] = *name++;
        }
        if (class_comments[i].class_side) {
            memcpy(chunk + k, " class", 6);
            k += 6;
        }
        memcpy(chunk + k, " comment:", 9);
        k += 9;
        chunk[k++] = '\r';
        chunk[k++] = '\'';
        for (j = 0; j < strlen(class_comments[i].text); ++j) {
            chunk[k++] = class_comments[i].text[j];
            if (class_comments[i].text[j] == '\'')
                chunk[k++] = '\'';
        }
        chunk[k++] = '\'';
        chunk[k]   = '\0';

        /*
         *  Into the SOURCES file, beside every method's text, and not into
         *  the changes file -- which is where ClassOrganizer>>classComment:
         *  would put it, because in a running image a comment is a change.
         *  These are not changes: they came out of sources/ and lib/ with
         *  the rest of the system, and a bootstrap that wrote them to the
         *  changes file would grow it by a third of a megabyte on every
         *  build and leave a fresh image looking modified.
         */
        if (!remember_source(chunk, &file_index, &position)) {
            free(chunk);
            continue;
        }
        free(chunk);

        organization = OM_fetch_pointer(CLASS_ORGANIZATION, target);
        if (!OM_is_present(organization) || organization == ST_NIL) {
            st_oop  ask = lookup_in_chain(OM_fetch_class(target),
                                          "organization");

            if (!OM_is_present(ask))
                continue;
            if (!run_method_on(ask, target, 2000000))
                continue;
            organization = st_vm.return_value;
            if (!OM_is_present(organization) || organization == ST_NIL)
                continue;
        }

        /*  The file index is one-relative to the image; see remember_source. */
        /*
         *  The organization the image answered is held in C alone across
         *  the send that makes the RemoteString (Bugs07 OM-5).
         */
        ST_hold_enter(&held);
        ST_hold(&held, &organization);
        args[0] = OM_int_oop((st_int) file_index + 1);
        args[1] = OM_int_oop((st_int) position);
        made = run_method_with(maker, remote_class, args, 2, 2000000)
            && OM_is_present(st_vm.return_value)
            && st_vm.return_value != ST_NIL;
        /*  globalComment is ClassOrganizer's first instance variable.  */
        if (made)
            OM_store_pointer(0, organization, st_vm.return_value);
        ST_hold_leave(&held);
    }
    forget_class_comments();
    return 1;
}

/*
 *  Hand the collected sources to the image as SourceFiles.
 *
 *  CompiledMethod>>getSource reads a chunk from "SourceFiles at: n" at the
 *  position in its trailer, and RemoteString asks that stream only to
 *  position: and nextChunk.  A ReadWriteStream on a String answers both, so
 *  the sources need not be a file.
 *
 *  Index 2 is the changes stream, and it is different: it has to be a real
 *  FILE, because SystemDictionary>>copyChangesTo: asks it its `name' and an
 *  in-memory stream has none.  Saving an image goes straight through there
 *  --
 *
 *      saveAs: prefix thenQuit: q
 *          Disk == nil ifFalse: [(prefix sameAs: 'snapshot')
 *              ifFalse: [self copyChangesTo: prefix, '.changes']].
 *          ^self snapshotAs: prefix thenQuit: q
 *
 *  -- so `save' answered doesNotUnderstand inside the reporting machinery
 *  and hung, for every name but the literal `snapshot'.  1983's changes log
 *  is a file beside the image and is named after it, which is also what the
 *  message it prints while copying assumes.
 *
 *  Only when an image is actually being written.  A bootstrap that just
 *  evaluates something has nothing to name a changes file after, and should
 *  not leave one lying about.
 */
static char changes_path[1024];

void
BOOT_set_changes_file(const char *path)
{
    snprintf(changes_path, sizeof changes_path, "%s", path ? path : "");
}

static int
install_sources(void)
{
    st_oop      array_class = BOOT_global("Array");
    st_oop      stream_class = BOOT_global("ReadWriteStream");
    st_oop      string_class = BOOT_global("String");
    st_oop      files = ST_NIL;
    st_oop      text;
    st_oop      arg;
    size_t      i;
    st_held     held;
    int         answer = 1;

    if (!OM_is_present(array_class) || !OM_is_present(stream_class)
     || !OM_is_present(string_class) || source_length == 0)
        return 1;
    /*
     *  The Array of source streams is held in C alone until SourceFiles
     *  names it, across every String and stream made to fill it (Bugs07
     *  OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &files);

    /*
     *  Two entries unless a spill file was needed, which keeps the ordinary
     *  case exactly the shape the 1983 convention describes: 1 is .sources
     *  and 2 is .changes.
     */
    {
        unsigned    used = 2;
        unsigned    k;

        for (k = SOURCE_CHANGES + 1; k < SOURCE_FILES; ++k) {
            if (source_files[k].length)
                used = k + 1;
        }
        files = OM_instantiate_pointers(array_class, used);
    }
    if (!OM_is_present(files)) {
        answer = 0;
        goto out;
    }
    OM_increase_ref(files);

    text = OM_instantiate_bytes(string_class, (uint32_t) source_length);
    if (!OM_is_present(text)) {
        answer = 0;
        goto out;
    }
    for (i = 0; i < source_length; ++i)
        OM_store_byte((uint32_t) i, text, (uint8_t) source_text[i]);

    {
        /*
         *  "with:" rather than "on:": on: positions at the start and treats
         *  the collection as empty to be written over, which is right for
         *  the changes stream and wrong for one that already holds every
         *  method in the system.
         */
        st_oop  with = lookup_in_chain(OM_fetch_class(stream_class), "with:");
        st_oop  on = lookup_in_chain(OM_fetch_class(stream_class), "on:");
        st_oop  empty;

        if (!OM_is_present(on) || !OM_is_present(with))
            goto out;
        arg = text;
        if (!run_method_with(with, stream_class, &arg, 1, 4000000)
         || !OM_is_present(st_vm.return_value))
            goto out;
        OM_store_pointer(0, files, st_vm.return_value);

        empty = OM_instantiate_bytes(string_class, 0);
        arg = empty;
        if (run_method_with(on, stream_class, &arg, 1, 4000000)
         && OM_is_present(st_vm.return_value))
            OM_store_pointer(SOURCE_CHANGES, files, st_vm.return_value);

        /*  Any spill file gets a stream of its own, read the same way.  */
        {
            unsigned    k;

            for (k = SOURCE_CHANGES + 1; k < SOURCE_FILES; ++k) {
                st_oop      more;
                size_t      j;

                if (!source_files[k].length)
                    continue;
                more = OM_instantiate_bytes(string_class,
                                    (uint32_t) source_files[k].length);
                if (!OM_is_present(more)) {
                    answer = 0;
                    goto out;
                }
                for (j = 0; j < source_files[k].length; ++j)
                    OM_store_byte((uint32_t) j, more,
                                  (uint8_t) source_files[k].text[j]);
                arg = more;
                if (run_method_with(with, stream_class, &arg, 1, 4000000)
                 && OM_is_present(st_vm.return_value))
                    OM_store_pointer(k, files, st_vm.return_value);
            }
        }
    }
    /*
     *  And give the changes stream a file to be, if there is one to name.
     *  Made by the image's own FileStream so it is an ordinary open file
     *  with an ordinary name, which is all copyChangesTo: wants of it.
     */
    if (changes_path[0]) {
        st_oop  fs_class = BOOT_global("FileStream");
        st_oop  named = fs_class != ST_OOP_INVALID
                      ? lookup_in_chain(OM_fetch_class(fs_class), "fileNamed:")
                      : ST_OOP_INVALID;

        if (OM_is_present(fs_class) && OM_is_present(named)) {
            st_oop  arg = BOOT_make_string(changes_path, NULL);

            if (OM_is_present(arg)
             && run_method_with(named, fs_class, &arg, 1, 8000000)
             && OM_is_present(st_vm.return_value)
             && st_vm.return_value != ST_NIL)
                OM_store_pointer(1, files, st_vm.return_value);
        }
    }
    define_global("SourceFiles", files);
out:
    ST_hold_leave(&held);
    return answer;
}

/*
 *  Build SystemOrganization, the map from class categories to classes.
 *
 *  The Browser opens on it -- "BrowserView openOn: SystemOrganization" -- so
 *  without it there is nothing to browse.  Every class definition names its
 *  category, so the information has been going past all along; it is
 *  collected here and handed to the library's own organizer with
 *  classify:under:, which is how a class says where it belongs.
 */
static int
install_system_organization(st_boot_init_report *out)
{
    st_oop      org_class = BOOT_global("SystemOrganizer");
    st_oop      make;
    st_oop      classify;
    st_oop      organization = ST_NIL;
    unsigned    i;
    st_held     held;

    if (!OM_is_present(org_class))
        return 1;
    make = lookup_in_chain(OM_fetch_class(org_class), "new");
    if (!OM_is_present(make) || !run_method_on(make, org_class, 4000000))
        return 1;
    /*
     *  Held in C alone until SystemOrganization names it, across a Symbol,
     *  a String and a send for every class: forcing a collection there
     *  answered `categoryOfElement: sent to an Array' and then 381 index
     *  errors (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &organization);
    organization = st_vm.return_value;
    if (!OM_is_present(organization)) {
        ST_hold_leave(&held);
        return 1;
    }
    OM_increase_ref(organization);

    classify = lookup_in_chain(org_class, "classify:under:");
    if (OM_is_present(classify)) {
        for (i = 0; i < class_count; ++i) {
            st_oop  args[2];

            if (!classes[i].category[0])
                continue;
            args[0] = BOOT_intern_symbol(classes[i].name, NULL);
            args[1] = BOOT_make_string(classes[i].category, NULL);
            if (!file_one(classify, organization, args, 2, out,
                          "classify:under: of a class")) {
                size_t  used = strlen(out->filing_failure);

                snprintf(out->filing_failure + used,
                         sizeof out->filing_failure - used,
                         " (%s under '%s')", classes[i].name,
                         classes[i].category);
                OM_decrease_ref(organization);
                ST_hold_leave(&held);
                return 0;
            }
        }
    }
    define_global("SystemOrganization", organization);
    ST_hold_leave(&held);
    return 1;
}

/*
 *  Build the process scheduler and the process the image starts in.
 *
 *  ProcessorScheduler class>>new refuses on purpose -- "the integrity of the
 *  system depends on a unique scheduler" -- because in 1983 the one scheduler
 *  was made when the image was built and has been carried by every snapshot
 *  since.  Building from sources, this is where it is made.
 *
 *  The scheduler needs a list per priority and one runnable process.  That
 *  process's suspended context is a method compiled here from source, so what
 *  the image does when it starts is a string rather than something baked into
 *  C -- which is how a Smalltalk decides what to do on waking up.
 */
/*
 *  Hand the image the class variables the 1983 sources never assign.
 *
 *  SystemDictionary's SpecialSelectors is one, and it is not an oversight in
 *  the sources: a 1983 image was built from an older image that already had
 *  it, so nothing in the text ever needs to say what it is.  Built from
 *  nothing, it stays nil, and nothing complains -- it is read by
 *  "Smalltalk specialSelectorSize", which answers "nil size // 2" and
 *  therefore fails quietly wherever a size of zero is an acceptable answer.
 *
 *  What reads it is the compiler.  VariableNode class>>initialize builds
 *  StdSelectors from it, and StdSelectors is how the image decides that "+"
 *  is bytecode 176 rather than an ordinary send of a literal selector.  With
 *  it nil, every method compiled INSIDE the image came out in a different
 *  and larger dialect than the same source compiled in C -- which is exactly
 *  the disagreement the self-hosting check exists to catch.
 *
 *  The VM has the table already, because the interpreter needs it to run
 *  bytecodes 176 to 207 at all.  The image is given that same object rather
 *  than a copy, so the two cannot drift apart.
 */
static void
install_special_selectors(void)
{
    boot_class *dict = find_class("SystemDictionary");
    st_oop      assoc;

    if (!dict)
        return;
    assoc = class_variable_association(dict, "SpecialSelectors", 0);
    if (assoc == ST_OOP_INVALID || !OM_is_present(assoc))
        return;
    OM_store_pointer(ST_ASSOCIATION_VALUE, assoc, ST_SPECIAL_SELECTORS);
}

/*
 *  Give every class and metaclass a method dictionary, even an empty one.
 *
 *  One was made when the first method was installed, so a class with no
 *  methods on a side -- and most classes have no class-side methods at all
 *  -- was left with nil there.  The interpreter does not mind: lookup tests
 *  for a dictionary before walking it and moves on up the chain.
 *
 *  Everything in the image does mind.  Behavior>>selectors is
 *  "^methodDict keys", so it is a doesNotUnderstand on nil, and the Browser
 *  asks for exactly that as soon as the class side of such a class is
 *  selected.  An empty dictionary answers an empty set and the Browser shows
 *  an empty list, which is the truth.
 */
static void
install_empty_method_dictionaries(void)
{
    unsigned    i;

    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];
        unsigned    side;

        for (side = 0; side < 2; ++side) {
            st_oop  target = side ? c->metaclass_oop : c->class_oop;
            st_oop  dict;

            if (!OM_is_present(target))
                continue;
            dict = OM_fetch_pointer(CLASS_METHOD_DICT, target);
            if (dict == ST_NIL || !OM_is_object(dict))
                OM_store_pointer(CLASS_METHOD_DICT, target,
                                 make_method_dictionary(4));
        }
    }
}

/*
 *  Give every class a classPool holding its class variables.
 *
 *  A class variable is reached two ways.  A method already compiled holds
 *  the Association itself in its literal frame and reads its value field, so
 *  everything the C compiler built works whether or not any dictionary
 *  exists.  A method compiled LATER has to find the binding by name, and the
 *  only place to look is the class's classPool -- Encoder>>lookupInPools:
 *  asks each class up the chain for one.
 *
 *  Ours was nil on every class, so the image could compile a method that
 *  named a class variable and would quietly bind it to nil instead.  The
 *  method compiled, ran, and answered the wrong thing.  That is what the
 *  Browser does every time someone accepts a method, and roughly a third of
 *  the 1983 library names a class variable somewhere.
 *
 *  Filled here rather than as each binding is made, because the bindings are
 *  created lazily while methods compile and are only all present afterwards.
 *
 *  And every name the definition declares is given its binding here, whether
 *  or not a method compiled so far asked for it.  The pool held only the
 *  ones some bootstrapped method named, so a class variable kept for a doIt,
 *  for methods added later or for a reloaded file was not there at all:
 *  `classVarNames' left it out, a method compiled at run time bound the name
 *  in Undeclared -- one global shared by every class that made the same
 *  mistake -- and `definition', a file out and TonelWriter all wrote the
 *  class back without it.  String declares StringBlter and had none (Bugs08
 *  COMP-7).
 */
static void
install_class_pools(void)
{
    st_oop      dict_class = BOOT_global("Dictionary");
    st_oop      new_with;
    st_oop      add_to;
    unsigned    i;

    if (!OM_is_present(dict_class))
        return;
    new_with = lookup_in_chain(OM_fetch_class(dict_class), "new:");
    add_to   = lookup_in_chain(dict_class, "add:");
    if (!OM_is_present(new_with) || !OM_is_present(add_to))
        return;

    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];
        st_oop      pool = ST_NIL;
        st_oop      arg;
        unsigned    k;
        unsigned    present = 0;
        st_held     held;

        if (!OM_is_present(c->class_oop) || c->cvars.count == 0)
            continue;
        for (k = 0; k < c->cvars.count; ++k) {
            if (c->cvar_assoc[k] == 0)
                class_variable_association(c, c->cvars.items[k], 0);
            if (c->cvar_assoc[k] != 0)
                ++present;
        }
        if (present == 0)
            continue;

        /*  Room to spare: a hashed collection that fills up stops working. */
        arg = OM_int_oop((st_int) (c->cvars.count * 4 + 8));
        if (!run_method_with(new_with, dict_class, &arg, 1, 2000000))
            continue;
        pool = st_vm.return_value;
        if (!OM_is_present(pool))
            continue;

        /*  Held in C alone until the class has it (Bugs07 OM-5).  */
        ST_hold_enter(&held);
        ST_hold(&held, &pool);
        for (k = 0; k < c->cvars.count; ++k) {
            st_oop  arg2;

            if (c->cvar_assoc[k] == 0)
                continue;
            /*
             *  add:, so the dictionary holds the very Association the
             *  compiled methods already point at.  at:put: would make a
             *  SECOND binding of the same name, and then a method compiled
             *  now and a method compiled at bootstrap would be reading and
             *  writing two different variables that happened to be spelled
             *  alike.  Which is worse than not finding it at all.
             */
            arg2 = c->cvar_assoc[k];
            run_method_with(add_to, pool, &arg2, 1, 2000000);
        }
        OM_store_pointer(CLASS_POOL, c->class_oop, pool);
        ST_hold_leave(&held);
    }
}

/*
 *  Record each class's pool dictionaries in its sharedPools.
 *
 *  A class defined from source names its pools -- `poolDictionaries:
 *  'TextConstants'' in a 1983 chunk header, `#pools : [ 'TextConstants' ]'
 *  in a Tonel one -- and this loader read the clause, resolved the names
 *  the class uses against the pool, and then FORGOT it: nothing was ever
 *  stored in the class's sharedPools slot.  So `TextStyle sharedPools size'
 *  was 0, `TextStyle definition' printed `poolDictionaries: '''', and
 *  TonelWriter, which writes the #pools clause from sharedPools, wrote
 *  such a class back without it -- a class that came in sharing a pool
 *  went out sharing nothing, and the next load of that file compiled its
 *  pool names as undeclared (Bugs3 B34).
 *
 *  Built with the image's own Set, as Class>>sharing: builds it, so that
 *  what the image finds there is exactly what it would have made itself.
 *  The Set is filled by add:, which hashes the pool; a pool holds itself
 *  as a value (TextConstants at: #TextConstants), and Dictionary>>hash in
 *  lib/Collections-Protocol reads keys alone for that reason -- with 1983's
 *  identity hash, which the Blue Book profile keeps, there is nothing to
 *  recurse into either way.
 *
 *  A Pharo pool, which is a CLASS -- see the note in BOOT_lookup_global --
 *  is recorded as well as a Dictionary.  It was left out, for the reason
 *  that Behavior>>allVarNamesSelect: and Class>>poolHas:ifTrue: send keys
 *  and associationAt:ifAbsent: to whatever sharedPools holds, and the note
 *  here said the names such a pool supplies were bound to globals, which
 *  was what made those classes work.  They are not globals: since Bugs08
 *  COMP-17 they are bound to the pool class's own class-variable
 *  Associations, which only this loader's lookup could reach.  So every
 *  compile after the bootstrap -- a Browser accept, a Tonel reload, a
 *  decompile and recompile, a doIt in a context -- found the class sharing
 *  nothing and compiled the pool's names as undeclared nil: `Duration days:
 *  1' failed once Duration class>>days: was accepted from its own source,
 *  and TonelWriter wrote Duration back without its #pools (Bugs09 COMP-4).
 *  SharedPool's class side answers those Dictionary questions from its
 *  class variables, and the image compiler reads a class there from its
 *  class pool (image_compile.c, association_in_pool).
 *
 *  After install_pools, which is what creates the pool dictionaries that
 *  were only ever named, and before the initializers, which may already
 *  ask a class for its definition.
 */
static void
install_shared_pools(void)
{
    st_oop      set_class = BOOT_global("Set");
    st_oop      new_with;
    st_oop      add_to;
    unsigned    i;
    unsigned    recorded = 0;

    if (!OM_is_present(set_class))
        return;
    new_with = lookup_in_chain(OM_fetch_class(set_class), "new:");
    add_to   = lookup_in_chain(set_class, "add:");
    if (!OM_is_present(new_with) || !OM_is_present(add_to))
        return;

    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];
        st_oop      pools = ST_NIL;
        st_oop      arg;
        unsigned    p;
        unsigned    added = 0;
        st_held     held;

        if (!OM_is_present(c->class_oop) || c->pools.count == 0)
            continue;
        for (p = 0; p < c->pools.count; ++p)
            if (OM_is_present(BOOT_global(c->pools.items[p])))
                ++added;
        if (added == 0)
            continue;
        added = 0;

        /*  Room to spare: a hashed collection that fills up stops working. */
        arg = OM_int_oop((st_int) (c->pools.count * 4 + 4));
        if (!run_method_with(new_with, set_class, &arg, 1, 2000000))
            continue;
        pools = st_vm.return_value;
        if (!OM_is_present(pools))
            continue;
        /*
         *  Held in C alone, across an add: per pool, until the class has it
         *  -- `pools = st_vm.return_value' was one of the windows forced
         *  collections found: `value: sent to a MethodContext' (Bugs07
         *  OM-5).
         */
        ST_hold_enter(&held);
        ST_hold(&held, &pools);
        for (p = 0; p < c->pools.count; ++p) {
            st_oop  pool = BOOT_global(c->pools.items[p]);

            if (!OM_is_present(pool))
                continue;
            arg = pool;
            if (run_method_with(add_to, pools, &arg, 1, 2000000))
                ++added;
        }
        if (added != 0) {
            OM_store_pointer(CLASS_SHARED_POOLS, c->class_oop, pools);
            ++recorded;
        }
        ST_hold_leave(&held);
    }
    if (ST_env_switch("ST_BOOT_LOG"))
        fprintf(stderr, "  pools: %u class%s recorded sharing one\n",
                recorded, recorded == 1 ? "" : "es");
}

/*
 *  The scheduler object itself, and the name Processor for it.
 *
 *  Separated from the startup process because the class initializers need
 *  it: Delay class>>initialize forks its timing process at Processor
 *  timingPriority, so with no Processor it stopped there and the image was
 *  built with no timing process at all -- every Delay would have waited
 *  forever.  It asked nil for a priority and said so, which is the only
 *  sign there was.
 *
 *  Idempotent, because both the initializers and BOOT_install_scheduler ask
 *  for it and neither knows which of them is first.
 */
static st_oop
install_processor_object(void)
{
    st_oop      sched_class = BOOT_global("ProcessorScheduler");
    st_oop      process_class = BOOT_global("Process");
    st_oop      list_class = BOOT_global("LinkedList");
    st_oop      array_class = BOOT_global("Array");
    st_oop      existing = OM_fetch_pointer(ST_ASSOCIATION_VALUE,
                                            ST_SCHEDULER_ASSOCIATION);
    st_oop      scheduler = ST_NIL;
    st_oop      lists     = ST_NIL;
    st_oop      process;
    unsigned    i;
    st_held     held;

    if (OM_is_present(existing))
        return existing;
    if (!OM_is_present(sched_class) || !OM_is_present(process_class)
     || !OM_is_present(list_class) || !OM_is_present(array_class))
        return ST_NIL;

    /*
     *  The lists Array is held while its eight lists and the scheduler are
     *  made, and the scheduler while its process is, until the scheduler
     *  association has it: ST_GC_AT_CLASS at Process freed the scheduler
     *  and the store of the process went into a freed body (Bugs07 OM-5,
     *  COMP-3).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &lists);
    ST_hold(&held, &scheduler);

    /*  Eight priorities, 1 to 8, each with an empty list of waiters.  */
    lists = OM_instantiate_pointers(array_class, 8);
    if (!OM_is_present(lists))
        goto refused;
    for (i = 0; i < 8; ++i) {
        /*
         *  Built here rather than with LinkedList new.  An empty list is two
         *  nil fields, and going through the image for it means going
         *  through Behavior>>new and whatever else is not ready yet.
         */
        st_oop  list = OM_instantiate_pointers(list_class, 2);

        if (!OM_is_present(list))
            goto refused;
        OM_store_pointer(i, lists, list);
    }

    scheduler = OM_instantiate_pointers(sched_class, 2);
    if (!OM_is_present(scheduler))
        goto refused;
    OM_increase_ref(scheduler);
    OM_store_pointer(ST_SCHEDULER_PROCESS_LISTS, scheduler, lists);

    /*
     *  A process to be active, before there is anything for one to do.
     *
     *  Processor activePriority is activeProcess priority, and an initializer
     *  that forks asks for it.  At the top priority the forks can only queue,
     *  which is what an image being built wants: nothing runs until it is
     *  resumed with a real process in BOOT_install_scheduler.
     */
    process = OM_instantiate_pointers(process_class, 4);
    if (!OM_is_present(process))
        goto refused;
    OM_increase_ref(process);
    OM_store_pointer(ST_PROCESS_PRIORITY, process, OM_int_oop(8));
    OM_store_pointer(ST_PROCESS_MY_LIST, process, ST_NIL);
    OM_store_pointer(ST_SCHEDULER_ACTIVE_PROCESS, scheduler, process);

    OM_store_pointer(ST_ASSOCIATION_VALUE, ST_SCHEDULER_ASSOCIATION, scheduler);
    ST_hold_leave(&held);           /*  the association holds it all now  */
    define_global("Processor", scheduler);
    return scheduler;

refused:
    ST_hold_leave(&held);
    return ST_NIL;
}

int
BOOT_install_scheduler(const char *startup_source)
{
    return BOOT_install_scheduler_dialect(startup_source,
                                          ST_DIALECT_BLUE_BOOK);
}

int
BOOT_install_scheduler_dialect(const char *startup_source, int dialect)
{
    st_oop      process_class = BOOT_global("Process");
    st_oop      scheduler = install_processor_object();
    st_oop      process;
    st_oop      context = ST_NIL;
    st_compile_context  ctx;
    st_compile_result   res;
    char       *source;
    size_t      source_size;
    int         compiled;
    st_held     held;
    uint32_t    slots;

    if (!OM_is_present(scheduler) || !OM_is_present(process_class)) {
        fprintf(stderr, "st2026: no scheduler: Processor=%d Process=%d\n",
                (int) OM_is_present(scheduler),
                (int) OM_is_present(process_class));
        return 1;
    }

    /*  The startup method, compiled from source like any other.  */
    memset(&ctx, 0, sizeof ctx);
    ctx.intern_symbol      = BOOT_intern_symbol;
    ctx.make_string        = BOOT_make_string;
    ctx.make_float         = BOOT_make_float;
    ctx.make_large_integer = BOOT_make_large_integer;
    ctx.make_large_integer_digits = BOOT_make_large_integer_digits;
    ctx.make_array         = BOOT_make_array;
    ctx.make_byte_array    = BOOT_make_byte_array;
    ctx.make_method_state  = BOOT_make_method_state;
    ctx.make_character     = BOOT_make_character;
    ctx.lookup_global      = BOOT_lookup_global;
    /*
     *  The dialect is the caller's, and the buffer is the text's size
     *  (Bugs5 OM-11).  The context used to be left at zero, which is the
     *  Blue Book, so a -startup with block temporaries shared one slot
     *  across every iteration -- `[:i | | ms | ... bs add: [ms + s]]'
     *  answered (31 31 31) where -eval of the same text answers
     *  (11 21 31).  And the text went through `char source[2048]' and
     *  snprintf, which cut a longer startup off without a word and
     *  compiled what was left: a different program, or a syntax error
     *  pointing at a place that is not in the text anybody wrote.
     */
    ctx.dialect            = dialect;
    source_size = strlen(startup_source) + sizeof "startUp ";
    source = malloc(source_size);
    if (source == NULL) {
        fprintf(stderr, "st2026: out of memory compiling the startup\n");
        return 0;
    }
    snprintf(source, source_size, "startUp %s", startup_source);
    compiled = COMPILE_method(source, &ctx, &res);
    free(source);
    if (compiled != 0) {
        /*
         *  Said here as well as recorded, because by now nobody reads the
         *  record: boot_fail writes into the build's result, and the build
         *  finished before this ran.  `-startup "3 +"' printed only `no
         *  startup process installed', wrote the image and exited 0
         *  (Bugs3 B58); what was wrong with the startup was in a buffer
         *  nothing printed.
         */
        boot_fail("cannot compile the startup: %s", res.error);
        fprintf(stderr, "st2026: cannot compile the startup: %s\n", res.error);
        return 0;
    }
    OM_increase_ref(res.method);

    /*
     *  The method is held while its context is made, and the context while
     *  its Process is, until the Processor has the process: the same two
     *  windows as -eval's, and the -startup method was the third of the
     *  holes Bugs6 COMP-2 found alongside and left (Bugs07 OM-5, COMP-3).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &res.method);
    ST_hold(&held, &context);
    /*
     *  As large as the method's frame says, never smaller than the large
     *  context it always had: a startup whose stack went deeper than
     *  thirty-two overflowed it, as -eval's fixed context did (Bugs07
     *  X-11).
     */
    slots = ST_context_slots_for(
                OM_fetch_pointer(ST_METHOD_HEADER_INDEX, res.method));
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT,
                                      slots > ST_LARGE_CONTEXT_SLOTS
                                        ? slots : ST_LARGE_CONTEXT_SLOTS);
    if (!OM_is_present(context)) {
        ST_hold_leave(&held);
        return 0;
    }
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, res.method);
    OM_store_pointer(ST_CTX_RECEIVER, context, ST_NIL);
    OM_store_pointer(ST_CTX_IP, context,
                     OM_int_oop((st_int)
                        (BOOT_method_initial_ip(res.method) + 1)));
    OM_store_pointer(ST_CTX_SP, context,
                     OM_int_oop((st_int) ST_header_temporary_count(
                                    OM_fetch_pointer(0, res.method))));

    process = OM_instantiate_pointers(process_class, 4);
    if (!OM_is_present(process)) {
        ST_hold_leave(&held);
        return 0;
    }
    OM_increase_ref(process);
    OM_store_pointer(ST_PROCESS_SUSPENDED_CONTEXT, process, context);
    OM_store_pointer(ST_PROCESS_MY_LIST, process, ST_NIL);
    /*
     *  Highest priority for now, and its real one further down.
     *
     *  What follows resumes processes, and resuming one that outranks the
     *  active process transfers to it -- which here would nominate a process
     *  no interpreter is running to collect, and leave this one both active
     *  and on a run queue.  At the top priority every resume can only queue.
     */
    OM_store_pointer(ST_PROCESS_PRIORITY, process, OM_int_oop(8));
    OM_store_pointer(ST_SCHEDULER_ACTIVE_PROCESS, scheduler, process);
    ST_hold_leave(&held);           /*  the Processor holds them now  */

    /*
     *  InputSensor class>>install makes the InputState that reads the
     *  hardware, keeps it in a class variable, forks the process that drains
     *  the event queue, and hands the VM the semaphore to signal -- which is
     *  what primitive 93 is for, and the only way a key or a mouse button
     *  ever reaches the image.
     *
     *  It runs here, and not with the other initialisers, because all three
     *  of those steps need a scheduler: the process it forks takes its
     *  priority from Processor activePriority, so with no Processor -- or a
     *  Processor with no active process -- the method stops at its fourth
     *  line and the semaphore is never installed.  Nothing announces that;
     *  input simply never arrives, which is a hard thing to go looking for.
     */
    {
        st_oop  sensor_class = BOOT_global("InputSensor");

        if (OM_is_present(sensor_class)) {
            st_oop  m = lookup_in_chain(OM_fetch_class(sensor_class),
                                        "install");

            if (OM_is_present(m))
                run_method_on(m, sensor_class, 4000000);
        }
    }

    /*  Its real priority: the one user code runs at.  */
    OM_store_pointer(ST_PROCESS_PRIORITY, process, OM_int_oop(4));
    return 1;
}

/*
 *  Build the system font and text style.
 *
 *  A StrikeFont is one Form holding every glyph side by side, plus an xTable
 *  giving where each starts: the width of a character is the distance to the
 *  next one, which is why the table has an entry past the last glyph.  Every
 *  glyph here is the same width, so the table is arithmetic -- but the shape
 *  is the 1983 one, so the scanning primitive and CharacterScanner's own
 *  Smalltalk both read it without knowing that.
 *
 *  Slots are reserved for all 128 codes rather than only the printable ones,
 *  so an ascii out of range indexes a blank rather than off the end.
 */
#define FONT_CODES      ST_FONT_CODES
#define FONT_STRIKE_W   ST_FONT_STRIKE_WIDTH

static st_oop
build_strike_font(void)
{
    st_oop      font_class = BOOT_global("StrikeFont");
    st_oop      form_class = BOOT_global("Form");
    st_oop      word_array = BOOT_global("WordArray");
    st_oop      array_class = BOOT_global("Array");
    st_oop      glyphs = ST_NIL;
    st_oop      bits   = ST_NIL;
    st_oop      xtable = ST_NIL;
    st_oop      font   = ST_NIL;
    st_oop      origin = ST_NIL;
    st_oop      stops  = ST_NIL;
    uint32_t    raster = FONT_STRIKE_W / 16;
    unsigned    row;
    unsigned    i;
    st_held     held;

    if (!OM_is_present(font_class) || !OM_is_present(form_class)
     || !OM_is_present(word_array) || !OM_is_present(array_class))
        return ST_OOP_INVALID;

    /*
     *  Six objects, each made while the ones before it are held by nothing
     *  but these variables until the font holds them all: forcing a
     *  collection at String allocations from the second initializer pass
     *  on found `corrupted size vs. prev_size' here (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &bits);
    ST_hold(&held, &origin);
    ST_hold(&held, &glyphs);
    ST_hold(&held, &xtable);
    ST_hold(&held, &font);
    ST_hold(&held, &stops);

    bits = OM_instantiate_words(word_array, raster * ST_FONT_HEIGHT);
    if (!OM_is_present(bits))
        goto refused;

    /*
     *  The strike goes across as it is: two bytes to a word, the first of
     *  them the high half, because bit 15 of a word is its leftmost pixel
     *  and so is bit 7 of the byte the generator wrote.
     */
    for (row = 0; row < ST_FONT_HEIGHT; ++row)
        for (i = 0; i < raster; ++i)
            OM_store_word(row * raster + i, bits,
                          (uint16_t) ((ST_FONT_STRIKE[row][i * 2] << 8)
                                      | ST_FONT_STRIKE[row][i * 2 + 1]));

    origin = OM_instantiate_pointers(ST_CLASS_POINT, 2);
    if (!OM_is_present(origin))
        goto refused;
    OM_store_pointer(0, origin, OM_int_oop(0));
    OM_store_pointer(1, origin, OM_int_oop(0));

    glyphs = OM_instantiate_pointers(form_class, 4);
    if (!OM_is_present(glyphs))
        goto refused;
    OM_store_pointer(ST_FORM_BITS,   glyphs, bits);
    OM_store_pointer(ST_FORM_WIDTH,  glyphs, OM_int_oop(FONT_STRIKE_W));
    OM_store_pointer(ST_FORM_HEIGHT, glyphs, OM_int_oop(ST_FONT_HEIGHT));
    OM_store_pointer(ST_FORM_OFFSET, glyphs, origin);

    /*
     *  One entry per code and one past the end, which is what a proportional
     *  strike needs -- StrikeFont>>widthOf: answers
     *
     *      (xTable at: ascii + 2) - (xTable at: ascii + 1)
     *
     *  -- and then ONE more, because that method first does
     *  `ascii min: maxAscii + 1', so a character past the end asks for entry
     *  maxAscii + 3.  The generator's table stops at the honest end; the
     *  extra entry repeats it, which makes that character zero wide rather
     *  than a read off the end of the array.
     */
    xtable = OM_instantiate_pointers(array_class, ST_FONT_CODES + 2);
    if (!OM_is_present(xtable))
        goto refused;
    for (i = 0; i < ST_FONT_CODES + 2; ++i)
        OM_store_pointer(i, xtable,
                         OM_int_oop((st_int) ST_FONT_XTABLE[
                             i <= ST_FONT_CODES ? i : ST_FONT_CODES]));

    font = OM_instantiate_pointers(font_class, 16);
    if (!OM_is_present(font))
        goto refused;
    /*  xTable glyphs name stopConditions type minAscii maxAscii maxWidth
     *  strikeLength ascent descent xOffset raster subscript superscript
     *  emphasis  */
    OM_store_pointer(0,  font, xtable);
    OM_store_pointer(1,  font, glyphs);
    OM_store_pointer(2,  font, BOOT_make_string("Smalltalk2026", NULL));
    {
        /*
         *  The scanner's stop-condition table, indexed by character code and
         *  by two values past the end: EndOfRun is 257 and CrossedX is 258,
         *  which is why it is not merely 256 long.  CharacterScanner>>
         *  setStopConditions fills the codes it cares about; it only has to
         *  exist, and be big enough that filling it does not run off the end.
         *
         *  Every code this face cannot draw is marked here, because nothing
         *  else marks it.  CharacterScanner>>scanCharactersFrom:to:in:
         *  rightX:stopConditions:displaying: is the inner loop of all text
         *  layout, and it reads
         *
         *      (stopConditions at: ascii + 1) ~~ nil ifTrue: [^...].
         *      sourceX _ xTable at: ascii + 1.
         *
         *  -- the stop condition is the ONLY thing standing between a
         *  character code and the xTable index.  1983 needed nothing else:
         *  its fonts ran the whole way to 255, so every code was a code the
         *  font had.  This face has 128 and the xTable is 130 long, so any
         *  byte over 127 walks off the end of it -- and a byte over 127 is
         *  every em dash and arrow written since, which is to say most text
         *  files.  Reading one into a File List answered `subscript is out
         *  of bounds: 227' from Paragraph>>composeAll -- 227 being 226, the
         *  lead byte of a UTF-8 dash, plus one -- and the notifier came
         *  straight back when dismissed, because composing the text is what
         *  redisplaying it does.
         *
         *  #characterNotInFont is 1983's own answer and the scanner already
         *  implements it: it scans `(font maxAscii + 1) asCharacter' in
         *  place of the character it cannot draw.  So the substitute itself,
         *  code 128 here, must NOT be marked -- it would stop on itself for
         *  ever -- and the xTable's two spare entries above are what make it
         *  zero wide instead.  Marking therefore starts one past it, at 129.
         */
        st_oop      absent;
        unsigned    code;

        stops = OM_instantiate_pointers(array_class, 258);

        if (!OM_is_present(stops))
            goto refused;
        absent = BOOT_intern_symbol("characterNotInFont", NULL);
        if (!OM_is_present(absent))
            goto refused;
        /*  The array index is the code plus one, so 129 is the 130th.  */
        for (code = FONT_CODES + 1; code <= 255; ++code)
            OM_store_pointer(code, stops, absent);
        OM_store_pointer(3, font, stops);
    }
    OM_store_pointer(4,  font, OM_int_oop(0));  /*  type                      */
    OM_store_pointer(5,  font, OM_int_oop(0));  /*  minAscii                  */
    OM_store_pointer(6,  font, OM_int_oop(FONT_CODES - 1));
    OM_store_pointer(7,  font, OM_int_oop(ST_FONT_MAX_WIDTH));
    OM_store_pointer(8,  font, OM_int_oop(FONT_STRIKE_W));
    /*
     *  The face's own metrics, and the whole of the system's text layout:
     *  TextStyle>>gridForFont:withLead: answers `font height + lead' for the
     *  line grid and `font ascent' for the baseline, and Font>>height is
     *  ascent + descent.  Guessing them here is how text ends up squashed.
     */
    OM_store_pointer(9,  font, OM_int_oop(ST_FONT_ASCENT));
    OM_store_pointer(10, font, OM_int_oop(ST_FONT_DESCENT));
    OM_store_pointer(11, font, OM_int_oop(0));                   /*  xOffset  */
    OM_store_pointer(12, font, OM_int_oop((st_int) raster));
    OM_store_pointer(13, font, OM_int_oop(0));
    OM_store_pointer(14, font, OM_int_oop(0));
    OM_store_pointer(15, font, OM_int_oop(0));
    OM_increase_ref(font);
    ST_hold_leave(&held);
    return font;                    /*  stored by the caller before it allocates  */

refused:
    ST_hold_leave(&held);
    return ST_OOP_INVALID;
}

/*
 *  Give the image a font and a default text style.
 *
 *  TextStyle class>>fontArray: is the library's own constructor, so the
 *  style is built the way the library expects rather than field by field.
 */
static int
install_text_style(void)
{
    st_oop      font = build_strike_font();
    st_oop      style_class = BOOT_global("TextStyle");
    st_oop      array_class = BOOT_global("Array");
    st_oop      font_array = ST_NIL;
    unsigned    i;
    st_oop      make;
    st_oop      arg;
    st_oop      style;
    st_held     held;

    if (!OM_is_present(font) || !OM_is_present(style_class)
     || !OM_is_present(array_class))
        return 1;
    define_global("DefaultFont", font);

    /*
     *  Four faces: basal, bold, italic, bold italic.
     *
     *  They draw the same glyphs -- there is one face here, not four -- but
     *  they must be four distinct StrikeFonts whose emphasis fields differ,
     *  because that is how the library tells them apart.  Text>>
     *  makeSelectorBoldIn: asks the style for the bold face of the current
     *  one and gets nil if no font claims to be bold, and then sends it
     *  #name.  Sharing one object four times looks tidier and does not work.
     */
    /*
     *  The Array of faces is held while the three faces are made, until
     *  fontArray: has it as its argument (Bugs07 OM-5).
     */
    ST_hold_enter(&held);
    ST_hold(&held, &font_array);
    font_array = OM_instantiate_pointers(array_class, 4);
    if (!OM_is_present(font_array)) {
        ST_hold_leave(&held);
        return 1;
    }
    OM_store_pointer(0, font_array, font);
    for (i = 1; i < 4; ++i) {
        st_oop      face = OM_instantiate_pointers(OM_fetch_class(font), 16);
        unsigned    k;

        if (!OM_is_present(face)) {
            ST_hold_leave(&held);
            return 1;
        }
        for (k = 0; k < 16; ++k)
            OM_store_pointer(k, face, OM_fetch_pointer(k, font));
        OM_store_pointer(15, face, OM_int_oop((st_int) i));   /*  emphasis  */
        OM_increase_ref(face);
        OM_store_pointer(i, font_array, face);
    }
    ST_hold_leave(&held);           /*  run_method_with holds it as arg  */

    make = lookup_in_chain(OM_fetch_class(style_class), "fontArray:");
    if (!OM_is_present(make))
        return 1;
    arg = font_array;
    if (!run_method_with(make, style_class, &arg, 1, 4000000))
        return 1;
    style = st_vm.return_value;
    if (!OM_is_present(style))
        return 1;
    OM_increase_ref(style);
    define_global("DefaultTextStyle", style);

    /*
     *  And make the style fit the face.
     *
     *  TextStyle>>newFontArray: takes its line grid and baseline from
     *  TextConstants -- DefaultLineGrid 16 and DefaultBaseline 12, which
     *  Text class>>initialize sets and which are 1983's numbers for 1983's
     *  font.  Any face taller than sixteen rows is then CLIPPED by the
     *  default style, and the baseline lands six rows above where the glyphs
     *  were drawn: a bare `Hi' asParagraph lost the dot off its i and a row
     *  off its H, silently, because the strike is fine and only the frame
     *  around it is wrong.
     *
     *  Lists escaped it because TextList class>>initialize does this for
     *  itself.  So do it here, for the style everything else copies, with
     *  the image's own method rather than by assigning the two fields --
     *  gridForFont:withLead: is what a list does and what the numbers mean.
     */
    {
        st_oop  grid = lookup_in_chain(OM_fetch_class(style),
                                       "gridForFont:withLead:");
        st_oop  args[2];

        args[0] = OM_int_oop(1);
        args[1] = OM_int_oop(0);
        if (OM_is_present(grid))
            run_method_with(grid, style, args, 2, 2000000);
    }
    return 1;
}

/*
 *  Build the pool dictionaries and fill them with the bindings the compiler
 *  already handed out.
 *
 *  The dictionary is made by the image, with Dictionary new:, and each
 *  binding is put in with Dictionary>>add:, which stores the Association it
 *  is given rather than making one of its own.  Doing it through the image
 *  rather than by hand in C means the hashing is the library's, so the
 *  pool's own at: finds what we put there.
 */
/*
 *  ----------  Pool variables that were compiled before they existed  ----------
 *
 *  A pool dictionary is filled by a class initializer at RUN time, and every
 *  method that names one of its variables was compiled long before that.  In
 *  1983 the order was the other way round -- the image grew a piece at a
 *  time, so File class>>initialize had put Read, Write and Shorten into
 *  FilePool before anything that used them was typed in.  Here the whole
 *  library is compiled and only then initialised, so the compiler meets
 *  `Write' with FilePool empty, records it undeclared, and binds it to a
 *  global that stays nil for ever.
 *
 *  What that costs is not obvious until you meet it.  FileStream>>writing is
 *
 *      rwmode == nil ifTrue: [self readWriteShorten. ^true].
 *      ^(rwmode bitAnd: Write) = Write
 *
 *  and readWriteShorten is `self setMode: Read + Write + Shorten' -- three
 *  nils added together.  So asking a file stream its size did not answer
 *  wrongly, it raised doesNotUnderstand inside the machinery that reports
 *  doesNotUnderstand, and two hundred million bytecodes later there was
 *  still no answer.  The File List could list files and never open one.
 *
 *  install_pools puts the binding the compiler made into the pool before
 *  the initializers run, so the initializer's at:put: fills it in place;
 *  and after they have run, settle_pool_bindings points every compiled
 *  reference at the binding its pool settled on.  This is the
 *  reconciliation a growing image never needs and a bootstrap always does.
 *  It used to copy a pool's value into the stray global instead, and a
 *  pool variable was a global as well (Bugs08 COMP-17).
 *
 *  A pool is a Dictionary, and a profile may have superseded Dictionary.
 *  1983's keeps its Associations in its own indexed part; Pharo's keeps them
 *  one level down, in an Array held by an instance variable, and the indexed
 *  part is empty.  The first version of this looked only at the indexed
 *  part, so under pharo-weak and pharo-collections it resolved nothing and
 *  said nothing, and Read, Write and Shorten stayed nil: those profiles
 *  could not open a file, and no test of theirs opened one until the Tonel
 *  loader's did.  So the pool is searched with BOOT_image_association, which
 *  looks in an Array found in a slot too.
 */
/*
 *  The binding a method of c meant by name, as the image's compiler would
 *  choose it now that the pools are full: c's class variables and pools,
 *  then each superclass's, then Smalltalk -- image_compile.c's order.
 *  `unclaimed' says the method holds a pool binding no pool kept, which is
 *  the one case Smalltalk is asked; otherwise a global the method holds is
 *  already the global of that name.
 */
static st_oop
dictionary_pool_variable(const char *pool, boot_class *pool_class,
                         const char *name, void *data)
{
    st_oop  dict;

    (void) data;
    if (pool_class)
        return ST_OOP_INVALID;
    dict = BOOT_global(pool);
    if (!OM_is_present(dict) || dict == ST_NIL)
        return ST_OOP_INVALID;
    return BOOT_image_association(dict, name);
}

static st_oop
binding_meant(boot_class *c, const char *name, int unclaimed)
{
    unsigned    depth = 0;
    boot_class *k = c;
    st_oop      found;

    while (k && depth++ < 64) {
        unsigned    i;
        unsigned    p;

        for (i = 0; i < k->cvars.count; ++i)
            if (strcmp(k->cvars.items[i], name) == 0)
                return class_variable_association(k, name, 0);
        for (p = 0; p < k->pools.count; ++p) {
            boot_class *pool_class = find_class(k->pools.items[p]);

            found = pool_class
                ? pool_class_variable(k->pools.items[p], pool_class, name,
                                      NULL)
                : dictionary_pool_variable(k->pools.items[p], NULL, name,
                                           NULL);
            if (found != ST_OOP_INVALID)
                return found;
        }
        if (!k->superclass[0] || strcmp(k->superclass, "nil") == 0)
            break;
        k = find_class(k->superclass);
    }
    if (!unclaimed)
        return ST_OOP_INVALID;
    found = global_association(name);
    if (found == ST_OOP_INVALID && system_dictionary_installed)
        found = BOOT_image_association(ST_SMALLTALK, name);
    return found;
}

/*  Whether `names', words separated by single spaces, holds name.  */
static int
name_listed(const char *names, const char *name)
{
    size_t      n = strlen(name);
    const char *at = names;

    while ((at = strstr(at, name)) != NULL) {
        if ((at == names || at[-1] == ' ') && (at[n] == ' ' || at[n] == '\0'))
            return 1;
        at += n;
    }
    return 0;
}

static unsigned
pool_binding_index(st_oop association)
{
    unsigned    j;

    for (j = 0; j < pool_binding_count; ++j)
        if (pool_bindings[j].association == association)
            return j;
    return pool_binding_count;
}

/*
 *  Point every compiled reference in a pooled class at the binding the
 *  image's compiler would choose for it now (Bugs08 COMP-17).
 *
 *  Run after the initializer of each class that shares a Dictionary pool,
 *  since one of those is what fills a pool, and once more when all of them
 *  are done, with `settled' set: only then is a binding no pool kept known
 *  to be no pool's, and sent to the global of its name.
 *
 *  What it moves.  References a pool's initializer made its OWN Association
 *  for, because the name was first met in a class whose nearest pool is not
 *  the one that defines it -- the pass that used to run after the
 *  initializers copied the pool's value into the global such a reference
 *  held, which made the two agree until anything assigned either.  And
 *  references that bound a global a pool shadows: a class called Space in a
 *  package was bound by every TextConstants method that says Space, because
 *  when they were compiled the pool was empty and the class was there.  The
 *  image's compiler looks in the pools first, so this does too, and the
 *  class stays a class; moving them as soon as Text class>>initialize has
 *  filled TextConstants means the initializers after it, and the second
 *  pass of all of them, read the pool's Space as well.
 *
 *  Only a method's own literal frame is looked at: a block in the closure
 *  dialect reads its method's literals.  (Its count and names are defined
 *  above reset_bootstrap_state, which clears them.)
 */

static void
repoint_to_pools(int settled)
{
    st_oop      association_class = BOOT_global("Association");
    st_oop      symbol_class = BOOT_global("Symbol");
    unsigned    ci;

    for (ci = 0; ci < class_count; ++ci) {
        boot_class *c = &classes[ci];
        int         pooled = class_shares_pools(c);
        int         side;

        for (side = 0; side < 2; ++side) {
            st_oop      target = side ? c->metaclass_oop : c->class_oop;
            st_oop      dict;
            uint32_t    capacity;
            uint32_t    slot;

            if (!OM_is_present(target))
                continue;
            dict = OM_fetch_pointer(CLASS_METHOD_DICT, target);
            if (!OM_is_present(dict) || dict == ST_NIL)
                continue;
            capacity = OM_method_dict_capacity(dict);
            for (slot = 0; slot < capacity; ++slot) {
                st_oop      method = OM_method_dict_value(dict, slot);
                unsigned    count;
                unsigned    i;

                /*
                 *  A CompiledMethod with the literal frame its header
                 *  states, or nothing to look at (Bugs11 SIDE-6).  An
                 *  empty slot of the dictionary answers nil, which this
                 *  took for a method: it read a header from the one word
                 *  nil's body has, which counted a literal, and then that
                 *  literal from the word past the body -- an invalid read
                 *  under valgrind in each of the passes of a -bootstrap of
                 *  the st2026 profile, and whatever the heap held there
                 *  looked at as an Association to repoint.
                 *  ST_method_shaped is the interpreter's own test of what
                 *  a send may run: the class, and room for the literal
                 *  frame the header states.
                 */
                if (!ST_method_shaped(method))
                    continue;
                count = ST_header_literal_count(OM_fetch_pointer(0, method));
                for (i = 1; i <= count; ++i) {
                    st_oop      literal = OM_fetch_pointer(i, method);
                    st_oop      key;
                    st_oop      meant;
                    unsigned    pending;
                    char        text[64];

                    if (!OM_is_object(literal)
                     || OM_fetch_class(literal) != association_class)
                        continue;
                    pending = pool_binding_index(literal);
                    if (!pooled && pending == pool_binding_count)
                        continue;
                    key = OM_fetch_pointer(ST_ASSOCIATION_KEY, literal);
                    if (!OM_is_object(key)
                     || OM_fetch_class(key) != symbol_class)
                        continue;
                    OM_string_of(key, text, sizeof text);
                    meant = binding_meant(c, text,
                                          settled
                                          && pending < pool_binding_count
                                          && !pool_bindings[pending].adopted
                                          && !pool_bindings[pending].claimed);
                    if (meant != ST_OOP_INVALID && meant != literal) {
                        OM_store_pointer(i, method, meant);
                        ++rebound_references;
                        if (!name_listed(rebound_list, text)
                         && strlen(rebound_list) + strlen(text) + 2
                                < sizeof rebound_list) {
                            if (rebound_list[0])
                                strcat(rebound_list, " ");
                            strcat(rebound_list, text);
                        }
                        literal = meant;
                        pending = pool_binding_index(literal);
                    }
                    if (settled && pending < pool_binding_count)
                        pool_bindings[pending].referenced = 1;
                }
            }
        }
    }
}

/*  Whether c or a superclass shares a 1983 Dictionary pool.  */
static int
class_shares_dictionary_pool(boot_class *c)
{
    const char *pool = NULL;

    return class_shares_pools(c)
        && visit_pools(c, "", first_dictionary_pool, &pool)
               != ST_OOP_INVALID;
}

/*
 *  After the initializers: take the bindings no pool kept back out of the
 *  pools, point every compiled reference at its binding for the last time,
 *  and make globals of the bindings no pool kept that a method still holds
 *  (Bugs08 COMP-17).
 *
 *  Which of the bindings a pooled class's methods made are the pool's is
 *  only known now: its initializer gave them a value, in place, because
 *  install_pools put them there first.  The rest were never the pool's --
 *  a name the pool's classes use and nothing defines until later, or that
 *  1983 misspells -- and FilePool held Transcript before this.
 */
static void
settle_pool_bindings(void)
{
    unsigned    j;

    for (j = 0; j < pool_binding_count; ++j) {
        st_oop  assoc = pool_bindings[j].association;
        st_oop  pool;
        st_oop  remove;

        if (pool_bindings[j].adopted)
            continue;
        pool = BOOT_global(pool_bindings[j].pool);
        if (!OM_is_present(pool) || pool == ST_NIL
         || BOOT_image_association(pool, pool_bindings[j].name) != assoc)
            continue;
        if (OM_fetch_pointer(ST_ASSOCIATION_VALUE, assoc) != ST_NIL) {
            pool_bindings[j].claimed = 1;
            continue;
        }
        remove = lookup_in_chain(OM_fetch_class(pool), "removeKey:");
        if (OM_is_present(remove)) {
            st_oop  key = OM_fetch_pointer(ST_ASSOCIATION_KEY, assoc);

            run_method_with(remove, pool, &key, 1, 2000000);
        }
    }

    repoint_to_pools(1);

    /*
     *  A binding no pool kept and a method still holds is the global it
     *  would always have been; something may give it a value later, as
     *  install_user_interface gives Transcript one.
     */
    for (j = 0; j < pool_binding_count; ++j) {
        if (pool_bindings[j].adopted || pool_bindings[j].claimed
         || !pool_bindings[j].referenced)
            continue;
        if (global_association(pool_bindings[j].name) != ST_OOP_INVALID)
            continue;
        /*  Through define_global, which makes room for it first.  */
        define_global(pool_bindings[j].name,
                      OM_fetch_pointer(ST_ASSOCIATION_VALUE,
                                       pool_bindings[j].association));
    }
    if (rebound_references)
        boot_note("%u reference%s bound again once the pools were filled: %s",
                  rebound_references, rebound_references == 1 ? "" : "s",
                  rebound_list);
}

static int
install_pools(void)
{
    st_oop      dict_class = BOOT_global("Dictionary");
    st_oop      new_with;
    st_oop      add_to;
    unsigned    i;
    unsigned    k = 0;

    if (!OM_is_present(dict_class))
        return 1;               /*  a kernel without Dictionary: nothing to do */
    new_with = lookup_in_chain(OM_fetch_class(dict_class), "new:");
    add_to   = lookup_in_chain(dict_class, "add:");
    if (ST_env_switch("ST_BOOT_LOG"))
        fprintf(stderr, "  pools: %u bindings, new:=%d add:=%d\n",
                pool_binding_count, (int) OM_is_present(new_with),
                (int) OM_is_present(add_to));
    if (!OM_is_present(new_with) || !OM_is_present(add_to))
        return 1;

    for (i = 0; i < pool_binding_count; ++i) {
        const char *name = pool_bindings[i].pool;
        st_oop      pool = BOOT_global(name);
        st_oop      arg;

        /*  The pool itself is a global; make it the first time it is named. */
        if (!OM_is_present(pool)) {
            arg = OM_int_oop(64);
            if (!run_method_with(new_with, dict_class, &arg, 1, 2000000))
                continue;
            pool = st_vm.return_value;
            if (!OM_is_present(pool))
                continue;
            define_global(name, pool);
        }
        /*
         *  A binding the globals have adopted is not the pool's: the pool's
         *  own name, met in one of its classes, is the usual one.  It used
         *  to go in anyway, so TextConstants held TextConstants and FilePool
         *  FilePool (Bugs08 COMP-17).
         */
        if (pool_bindings[i].adopted)
            continue;
        arg = pool_bindings[i].association;
        if (run_method_with(add_to, pool, &arg, 1, 2000000))
            ++k;
    }
    if (ST_env_switch("ST_BOOT_LOG"))
        fprintf(stderr, "  pools: %u of %u bindings added\n", k,
                pool_binding_count);
    return 1;
}

/*
 *  Send #initialize to every class that defines one.
 *
 *  Called twice, with the text style built in between, because the order is
 *  forced from both ends: TextStyle cannot be built until Text class>>
 *  initialize has filled TextConstants, and TextList class>>initialize wants
 *  "DefaultTextStyle copy" -- so whichever runs first, something it needs is
 *  nil.  A second pass settles it, and these methods are written to be
 *  re-run: each carries its own "Text initialize" in a comment, which is an
 *  invitation to do exactly that.
 */
/*
 *  Initializers that must not be run, and why each one.
 *
 *  Every entry here was found by running it: each raised an error whose real
 *  cause was that the method cannot work in an image being built, and each
 *  is already served some other way.  Running them anyway achieved nothing
 *  and reported a fault in the wrong place -- two of them by way of
 *  Object>>error:, which draws its message at Sensor cursorPoint and so
 *  failed a second time on the way to complaining about the first.
 */
static const struct { const char *class_name; const char *why; }
never_initialize[] = {
    /*
     *  Asks the user to confirm resetting every dependency in the system.
     *  There is nobody to ask, so confirm: reaches a nil Sensor.  Its two
     *  halves -- initializeDependentsFields and initializeErrorRecursion --
     *  are called directly instead, which is the whole of what a yes does.
     */
    { "Object", "asks the user to confirm; its two halves are called directly" },
    /*
     *  Interns 128 one-character symbols, and interning reads the very table
     *  it is building.  seed_symbol_table closes that circle in C.  The
     *  method also cannot run as written: it does "a at: 1 put: i - 1" on a
     *  String, and String>>at:put: takes a Character, so the 1983 source is
     *  itself at fault here.
     */
    { "Symbol", "the symbol table is seeded in C; see seed_symbol_table" },
    /*
     *  Searches for primes with good hashing properties, and does not
     *  finish in the twenty million bytecodes an initializer is given here
     *  (it takes about seven seconds under -tests' budget), so `sizes'
     *  stayed nil, sizeFor: answered nil, and every collection made
     *  through new: was built with a nil capacity.  lib/Collections-Compat
     *  writes the table down instead -- the search's own answer, which
     *  HashTableSizesCompatTest compares with the search (Bugs10 TESTS-3);
     *  a constant that takes seconds to recompute on every image build is a
     *  constant, not a computation -- so nothing consults the search, and
     *  running it would only cost those seconds on every build.
     */
    { "HashTableSizes", "the size table is a literal in "
                        "lib/Collections-Compat; see sizeFor:" },
    /*
     *  Reads its button images from Xerox .form files with Form class>>
     *  readFrom:.  There is no file system here and those files are not
     *  ours to ship, so the read cannot succeed.  lib/Graphics-Fixes draws
     *  the pictures instead, the first time a form editor's menu is made
     *  (FormMenuView class>>makeButtonForms, Bugs10 SIDE-63); until it did,
     *  FormButtons stayed nil and no form editor could be opened.
     */
    { "FormMenuView", "reads Xerox .form files that are not shipped" }
};

static int
skip_initializer(const char *class_name, const char **why)
{
    unsigned    i;

    for (i = 0; i < sizeof never_initialize / sizeof never_initialize[0]; ++i) {
        if (strcmp(never_initialize[i].class_name, class_name) == 0) {
            *why = never_initialize[i].why;
            return 1;
        }
    }
    return 0;
}

static void
run_class_initializers(st_boot_init_report *out)
{
    unsigned    i;

    out->defined = 0;
    out->ran = 0;
    out->unfinished = 0;
    out->unfinished_names[0] = '\0';
    out->skipped = 0;
    for (i = 0; i < class_count; ++i) {
        boot_class *c = &classes[i];
        st_oop      dict;
        st_oop      method;
        const char *why;

        if (!OM_is_present(c->metaclass_oop))
            continue;
        dict   = OM_fetch_pointer(CLASS_METHOD_DICT, c->metaclass_oop);
        method = method_in_dictionary(dict, "initialize");
        if (!OM_is_present(method))
            continue;

        ++out->defined;
        if (skip_initializer(c->name, &why)) {
            ++out->skipped;
            if (ST_env_switch("ST_BOOT_LOG"))
                fprintf(stderr, "  %s class>>initialize skipped: %s\n",
                        c->name, why);
            continue;
        }
        if (run_method_on(method, c->class_oop, 20000000)) {
            ++out->ran;
            /*
             *  An initializer of a class that shares a 1983 pool may have
             *  just filled it; the methods that name its variables are
             *  pointed at what it holds before the next initializer reads
             *  them (Bugs08 COMP-17).
             */
            if (class_shares_dictionary_pool(c))
                repoint_to_pools(0);
        }  else  {
            if (!out->first_unfinished[0])
                snprintf(out->first_unfinished,
                         sizeof out->first_unfinished, "%.63s", c->name);
            {
                size_t  used = strlen(out->unfinished_names);

                if (used + strlen(c->name) + 2 < sizeof out->unfinished_names)
                    snprintf(out->unfinished_names + used,
                             sizeof out->unfinished_names - used, "%s%s",
                             used ? " " : "", c->name);
            }
            ++out->unfinished;
        }
        /*
         *  Each initializer's working objects are unreachable once it
         *  returns, and there are dozens of them.  Collecting between keeps
         *  a runaway from starving the ones that follow.
         */
        OM_collect();
    }
}

/*
 *  Hand the image each class's trait composition, as its header wrote it.
 *
 *  Flattening leaves the trait's methods in the class under `*trait:TName'
 *  protocols and nothing else: the composition text -- "TGreeting", or
 *  "TA + (TB - {#x})" -- lived only in the boot_class record, which is
 *  freed with the rest of this file's state.  So the image could not say
 *  which classes used a trait, and TonelWriter wrote Greeter back with no
 *  `#traits' line and with `greeting' as a method of its own; reading that
 *  file back makes a class that has stopped taking the trait without
 *  anything saying so (Bugs3 B61).
 *
 *  TraitCompositions is a Dictionary from class name to that text, made
 *  here the way Undeclared and SystemChanges are made above -- by sending
 *  new to the class -- and filled by sending at:put:, so that the image's
 *  own hashing puts the entries where the image's own lookup will find
 *  them.  Class>>traitComposition in lib/Kernel-Protocol reads it, and
 *  TonelWriter writes `#traits' and `#classTraits' from it and leaves the
 *  `*trait:' protocols out of the file.  Keyed by name rather than by the
 *  class object because a redefinition makes a new object and TonelSource
 *  follows the name for the same reason.
 *
 *  After install_user_interface, because Dictionary>>at:put: on a Symbol
 *  key needs the class initializers to have run, and that function is the
 *  first place a Dictionary is made by sending new.  Written once, on this
 *  thread, before any worker exists; never written again, so the readers
 *  need no lock (lib/Concurrency/LibraryLocks says why that is enough).
 *
 *  define_global at this point stores into a binding that already exists
 *  and makes a private one otherwise: install_system_dictionary has run,
 *  and a binding made after it is the bootstrap's view and not Smalltalk's.
 *  So the name has to have been declared by a method that mentions it --
 *  Class>>traitComposition does, by design, and says so -- exactly as Disk
 *  and Undeclared are declared by their senders and filled here.  A profile
 *  in which nothing mentions the name gets a binding nothing can reach,
 *  which is the same as not having one.
 *
 *  Not a failure when it cannot be done: a profile without Dictionary --
 *  the raw kernel -- has no traits to record either.
 */
static void
install_trait_compositions(void)
{
    st_oop      dictionary_class = BOOT_global("Dictionary");
    st_oop      make;
    st_oop      registry;
    st_oop      at_put;
    unsigned    i;

    if (!OM_is_present(dictionary_class))
        return;
    make = lookup_in_chain(OM_fetch_class(dictionary_class), "new");
    if (!OM_is_present(make) || !run_method_on(make, dictionary_class, 4000000))
        return;
    registry = st_vm.return_value;
    if (!OM_is_present(registry) || registry == ST_NIL)
        return;
    OM_increase_ref(registry);
    define_global("TraitCompositions", registry);

    at_put = lookup_in_chain(OM_fetch_class(registry), "at:put:");
    if (!OM_is_present(at_put))
        return;
    for (i = 0; i < class_count; ++i) {
        st_oop  args[2];

        if (!classes[i].traits[0])
            continue;
        args[0] = BOOT_intern_symbol(classes[i].name, NULL);
        args[1] = BOOT_make_string(classes[i].traits, NULL);
        if (!OM_is_present(args[0]) || !OM_is_present(args[1]))
            continue;
        run_method_with(at_put, registry, args, 2, 4000000);
    }
}

int
BOOT_run_initializers(st_boot_init_report *out)
{
    memset(out, 0, sizeof *out);
    if (!seed_symbol_table(out))
        return -1;
    if (!install_system_dictionary())
        return -1;
    if (!install_pools())
        return -1;
    install_shared_pools();

    /*
     *  The first pass is expected to fail in places, so it says nothing.
     *
     *  Roughly a third of the initializers want a text style, and the style
     *  cannot be built until Text class>>initialize has filled
     *  TextConstants -- which is itself one of the initializers.  So the
     *  first pass runs to fill the constants, the style is built, and the
     *  second pass runs with everything the first was missing.
     *
     *  Reporting the first pass meant printing ten failures that the second
     *  pass then fixed, which is worse than saying nothing: a real fault had
     *  to be picked out of a list of ten that did not matter, and the input
     *  semaphore hid in exactly that list for months.  Only failures that
     *  survive the last pass are printed now.
     */
    /*
     *  A Processor before anything asks for one -- Delay class>>initialize
     *  forks its timing process at Processor timingPriority.
     */
    install_processor_object();

    /*
     *  And the special selectors, before VariableNode class>>initialize
     *  builds the compiler's table out of them.
     */
    install_special_selectors();
    install_empty_method_dictionaries();
    install_class_pools();

    ST_set_error_reporting(0);
    run_class_initializers(out);
    install_text_style();
    ST_set_error_reporting(1);
    run_class_initializers(out);
    settle_pool_bindings();

    install_user_interface();
    install_trait_compositions();
    install_subclass_graph();
    if (!install_class_organization(out))
        return -2;
    install_class_comments();
    install_sources();
    if (!install_system_organization(out))
        return -2;
    return 0;
}

uint32_t
BOOT_method_initial_ip(st_oop method)
{
    /*  Header word plus the literal frame, in bytes.  */
    st_oop  header = OM_fetch_pointer(0, method);

    return (uint32_t) ((ST_header_literal_count(header) + 1)
                       * sizeof(st_oop));
}
