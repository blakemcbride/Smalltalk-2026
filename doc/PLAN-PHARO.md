# Smalltalk-2026 → a multi-threaded Pharo

## Context

Smalltalk-2026 is a complete Smalltalk-80 in C: two object memories, one interpreter,
byte-exact against Xerox's own `trace2`, a C compiler and bootstrap, BitBlt and SDL3,
the 1983 MVC interface, and — uniquely — real parallel bytecode execution over a shared
mutable heap, TSAN-clean at 31 threads. All nine phases of `doc/PLAN.md` are complete.

Pharo does everything Blake wants except use more than one core. Making Pharo itself
multi-threaded means rewriting Spur, Cog and Morphic and auditing 10,000 classes inside
a fast-moving upstream that has publicly declined the design (Miranda et al., PX/24).
The alternative — the one this plan takes — is to move the *other* way: grow this VM
until Pharo's source runs on it, then adapt that source for genuine parallelism. The two
systems fork at that point, deliberately.

**Decisions taken (Blake, this session):**

| | |
|---|---|
| Compatibility scope | **Load Pharo's kernel**, not merely Pharo-flavoured application code |
| Closures | **Commit to full closures now** — Squeak V3PlusClosures |
| UI | **Keep MVC**, confine it to one worker, add modern tools on top over time — *revised: see `PLAN-TO-PHARO.md`, which schedules the tools rather than leaving them "over time"* |
| Sequencing | **Library before the parallel runtime**, except where forced otherwise |
| **Compatibility direction** | **Neither binary nor source compatibility with Pharo is a goal.** Pharo's source is an *input*: take it, change it as multi-threading requires, and build a **superset** of Pharo's functionality |

### What the compatibility decision dissolves

Pharo's source being an input rather than a contract removes constraints this plan was
written around. Recorded explicitly, because several phases were shaped by them:

- **Primitive numbers need not match Pharo's.** Tier 2 below says they must; they do not.
  The 240/242/249/254 collision with our parallel primitives stops being a problem, and
  the remaining Kernel primitives become a *functionality* question rather than a
  compatibility obligation.
- **Field layouts need not match**, for the same reason.
- **The method header's 8-bit primitive index, and the 32-entry special-selector table
  bound to bytecodes 176–207, are ours to extend** — in the `OM=mt` dialect.

**What it does not dissolve, and the distinction matters:** none of those constraints
came from Pharo in the first place. They come from `OM=bb` loading the real Xerox image
and reproducing `trace2` byte-for-byte. That oracle is independent of Pharo and stays
exactly as it is. The compiler already carries a dialect flag for precisely this split;
anything widened here is widened on the `mt` side only.

### The discipline that replaces compatibility

Being *allowed* to edit imported source does not make it cheap. Pharo moves, and every
local edit is a merge burden that recurs at every re-import, for ever — whereas a VM-side
accommodation is paid once. So the rule is not "edit freely" but:

> **Prefer a VM or load-time accommodation to an edit of imported source.**

A primitive-number alias applied by the loader costs one table and leaves the imported
file byte-for-byte upstream's. Editing two hundred methods to renumber their pragmas
costs those two hundred edits again on the next import. Same outcome, very different
carrying cost. `PROVENANCE.md` records every edit per package for exactly this reason —
its length is the running measure of how expensive the next re-import will be.

**Standing constraints:** never create a git branch without explicit permission — commit on
`master`. `oracle/` is never committed or redistributed. `sources/` (markbush, MIT) is
frozen and never edited. Pharo is MIT *with parts under Apache-2.0*; every imported file
retains its notice.

**The load-bearing constraint, and its retirement.** The `OM=bb` build loads the real
1983 Xerox image and reproduces `trace2` byte-for-byte. It was written here as
never-negotiable. It is not, any more: **the original Smalltalk-80 system is no longer a
goal of this project** (Blake). What follows is how that is spent without spending it
twice.

*Stop treating it as a constraint now.* No design decision below is to be shaped by
keeping the Blue Book path green. The rule is a policy rather than a date: **the moment a
change would require a dialect branch for no reason but `trace2`, take the change and
retire the branch** — do not accumulate compatibility scaffolding for a target that no
longer matters.

*Do not delete it yet, and be clear-eyed about why.* `trace2` is the only check on this
interpreter that somebody else wrote. Everything else — 12 suites, ~2,500 checks — tests
what we believed was correct, which is exactly the class of test that agreed with every
wrong diagnosis recorded in `doc/SCALING.md`. Its replacement is Pharo's own SUnit
suites, which are external in the same sense; so the honest moment to delete `OM=bb`,
`oracle/` and the trace tests is **when the ratchet has turned far enough that Pharo's
suites run**, not before. Until then it is nearly free: it is a separate object memory
behind a macro, and it costs nothing but the seconds it takes to run.

*What this does not unlock.* The object table is not a Blue Book artifact — see
`om_mt.h`: it is retained for threading (`become:` as one atomic swap, free pinning,
compaction, a natural home for per-object metadata), at the price of one indirection.
Dropping Smalltalk-80 is not an argument for dropping the table.

*What cannot be retired at all yet.* `sources/` is not a museum exhibit here, it is the
**current library** — 226 classes and 4,521 methods, the substrate every test and the
benchmark runs on. It goes when Pharo's kernel replaces it, which is Phase M, which is
the unbounded one.

---

## Two findings that shape everything

**1. Squeak's closure bytecodes fit exactly.** The dispatch switch leaves 126, 127,
138–143 unassigned (`src/interp/interp.c:1120-1131`). Squeak's V3PlusClosures set occupies
138 `pushNewArray`, 140 `pushRemoteTemp`, 141 `storeRemoteTemp`, 142 `popIntoRemoteTemp`,
143 `pushClosureCopy` — leaving 126, 127, 139 spare in Squeak too. Verified against
`opensmalltalk-vm/src/v3.stack/interp.c`.

Better: Squeak's unified `MethodContext` layout `sender pc stackp method closureOrNil
receiver` maps onto fields 0–5 of the existing layout with **one repurposed slot**.
`MethodContext.stClass:2` declares field 4 as `receiverMap`, and its own class comment says
*"unused (we expect to use it later for multiple inheritance)"*. It is never assigned
anywhere in `sources/`. `ST_CTX_TEMP_FRAME_START = 6` is preserved, and
`fetch_context_registers` (`interp.c:218-235`) already sets `home_context = ctx` for
anything that is not a `BlockContext` — so closure activations get correct temp addressing
with **zero interpreter changes**.

**2. A live parallelism bug exists today.** `ST_activate_block` (`interp.c:528-548`) mutates
the very `BlockContext` it activates — storing IP, SP, caller and arguments into it. So
recursive blocks corrupt their own frame (a faithful Blue Book limitation), and **two
workers cannot evaluate the same block object concurrently**. `forkParallel:` would hit
this immediately. A ~30-line copy-on-activate fix closes it before closures land.

---

## The three gaps

| Gap | Size | Nature |
|---|---|---|
| **Language** — closures, `{ }`, `#[ ]`, block temps, general pragmas, named primitives | ~1,200 lines of C | Bounded. Four of six are clean syntax errors today, so adding them can break nothing |
| **Object model** — weak refs/ephemerons, Slots, `Pragma`/`AdditionalMethodState`, immediates, traits, Pharo's primitive numbers | ~3,000 lines of C | The real cost of "load Pharo's kernel". Each item is individually tractable; together they are the multi-year part |
| **Library** — exceptions, `BlockClosure` protocol, modern Collection/Stream/String protocol, `new`→`initialize` | ~2,000 methods | Mostly Smalltalk. The exception system is the one with an uncertain estimate |

---

## Architecture

### The tree

```
sources/          1983 Smalltalk-80, markbush, MIT.  FROZEN.  Never edited.
lib/              OURS.  BSD-2.  Tonel.  Written by hand; the fork lives here.
pharo/            Imported Pharo packages.  Tonel.  MIT, attributed per package.
  <Package>/PROVENANCE.md    upstream repo, commit SHA, license, every local edit
profiles/         which packages compose an image
bench/parallel/   the scaling benchmark
doc/CONCURRENCY.md           the audit ledger: "The audit, and what it found"
```

**`sources/` is never edited. Every divergence is a new file in `lib/` or `pharo/`.**
This buys four things: `bluebook.profile` boots forever so the trace oracle and the three
existing parallel tests keep working; "how far have we drifted" has a mechanical answer;
class extensions are the only tool needed; and the eventual fork is a directory boundary
rather than an archaeology problem.

### Profiles replace MANIFEST

The Tonel reader brings a STON subset anyway, so reuse it:

```
Profile { #name : 'st2026-mvc', #requires : [ 'st2026' ],
          #packages : [ 'lib/Kernel-Exceptions', 'pharo/Collections-Abstract' ],
          #files : [ 'sources/Kernel-Objects/Object/Object.stClass' ],
          #exclude : [ 'FormMenuView' ] }
```

`#files` keeps `sources/MANIFEST` expressible without converting it.

### The substitution ratchet — how "load Pharo's kernel" is made tractable

Pharo's `Kernel` package cannot be loaded as an atomic unit: it fails on the first
unimplemented dependency and yields no signal. Instead every class has exactly one
provider, declared in the profile, and the port is a **ratchet** that moves classes from
ours to Pharo's one at a time. Progress is a number: *N of M Pharo kernel classes load and
pass their tests.*

Order the ratchet by VM entanglement, not by package:

| Tier | Classes | When |
|---|---|---|
| **1 — free** | Exceptions, Chronology, Announcements, most Collections and Streams, SUnit, STON | As soon as the protocol they need exists. No VM contract |
| **2 — contract** | `Object`, `Boolean`, `Character`, `SmallInteger`, `Float`, `Fraction`, `Array`, `String`, `Symbol`, `Association`, `Point`, `Semaphore`, `Process`, `ProcessorScheduler` | Needs the VM's field layout and primitive numbers to *agree* with the imported source — no longer "match Pharo's", since either side may move. Prefer moving the VM or aliasing at load time; see the discipline above |
| **3 — metamodel** | `Behavior`, `ClassDescription`, `Class`, `Metaclass`, `CompiledMethod`, `Context`, `BlockClosure`, `Slot`, `Pragma`, `Trait` | Last. These *define* the contract the VM must satisfy |

**Never portable, and the plan does not try:** Morphic / Bloc / Spec / Athens (Cairo vector
graphics, single-threaded by construction); Opal / RB-AST / IRBuilder (assume SistaV1
bytecodes and Spur literals — we have a C compiler and the 1983 in-image compiler);
UFFI and plugin-heavy code; Iceberg / Metacello / Monticello (the C Tonel reader removes
the need); Fuel (serializes Spur object formats).

**Bytecode set:** we compile Pharo's source ourselves, so we choose the encoding —
V3PlusClosures, not SistaV1. Only Pharo code that *inspects* bytecodes would care, and
that code is on the not-portable list.

---

## Phases

Lettered to avoid colliding with `doc/PLAN.md`'s 0–9. Each has a gate that can fail.

### A — Syntax extensions *(done)*
`{ expr. expr }`, `#[1 2 3]`, block-local temporaries, general pragmas (several per method),
named primitives (`<primitive: 'name' module: 'M'>` → primitive 117, descriptor as literal 0).

Delete the lexer's `<primitive: N>` special case (`lexer.c:462-492`) and move pragma
recognition into the parser, where the grammatical context is known — this removes a
special case rather than adding one, and `a < b` keeps working. Add `ST_TOK_LBRACE`/
`RBRACE`/`BYTE_ARRAY_OPEN` to `lexer.h:37-58`; new cases in `compile_primary`
(`compiler.c:679-840`). Add `make_byte_array` to `st_compile_context` and update its seven
initialisation sites.

*Do not add scaled decimals.* `1.23s2` already parses as `1.23 s2`, a unary send — the only
one of the six with an existing meaning to take away.

**Gate:** `./st2026 -syntax sources/...` reports the same failure count as today; `make test`
under both `OM=bb` and `OM=mt` green; trace2 byte-identical; new unit tests for each form.

### B — Block re-entrancy *(done; scope corrected in contact)*
`primitive_value` allocates a fresh `BlockContext` copying `initialIP`, `numArgs` and
`home`, and activates the copy. ~30 lines, no bytecode or compiler change.

**This phase was planned against a wrong diagnosis and the correction is worth keeping.**
The plan assumed copying the context would make blocks re-entrant and named `fib 25` as
the gate. It does not, and could not. A `BlockContext` being both closure and activation
record is only *half* the reason Blue Book blocks are not re-entrant; the other half is
that a block's **arguments and temporaries live in the home method's frame**, not the
block's. Two activations of one block therefore share the variable, and so do two
*different* blocks in the same method, which the compiler may hand the same slot:

```
| b c | c := [:m | m * 10]. b := [:n | (c value: 99). n]. b value: 7   "answers 99"
```

No amount of copying reaches that. It is what closures exist to fix, so **`fib 25` moves
to Phase D**, and Phase D is now load-bearing rather than merely desirable.

What the copy does buy, and what it is worth: each activation gets its own instruction
pointer, stack pointer and caller. That makes **two workers able to evaluate one shared
block object** — the bug `forkParallel:` would have met on its first day — and it fixes
recursion wherever the outer activation's values are already on the stack before the
inner call, which is most single recursions (`factorial` works, `fib` does not).

**Gate, as met:** `test_parallel_mvc` binds one block object into a global and has all 31
workers send `value` to it, 2,480 times per run; reverting the copy makes that fail with
~106 wrong answers, so the test fails for the right reason. `test_image` asserts the
recursions that now work *and* asserts the aliasing case above, so the boundary is
recorded rather than left to be rediscovered — when Phase D lands, that assertion changes
with the behaviour it describes. trace2 and trace3 stay byte-exact.

### C — Tonel loader and the source pipeline *(done)*
Extract the event dispatch currently inline in `read_source` (`bootstrap.c:1380-1438`) into
`src/compiler/source.h` — a sink with `class_def` / `class_side_def` / `comment` / `method` /
`diagnostic` callbacks — and give it two producers: the existing chunk reader and a new
`src/compiler/tonel.c`. `SRC_read` dispatches on suffix. The three-pass structure in
`boot_build_locked` (`bootstrap.c:1654-1740`) is unchanged, and it already solves Tonel's
hardest problem: pass zero reads definitions only, so **load order is already irrelevant**.

Class *extensions* need almost no new machinery — an `Extension { #name : 'Object' }` file
produces zero `class_def` events and N `method` events with `class_name = "Object"`, which
is byte-for-byte what a second chunk file with `!Object methodsFor: 'x'!` already does.
Keep the leading `*` on extension-method categories verbatim.

Raise the capacity limits, which all fail at Pharo scale: `MAX_CLASSES 512`
(`bootstrap.c:23`), `MAX_IVARS 64`, `MAX_SYMBOLS 8192`, `MAX_GLOBALS 1024`,
`method_protocols[6000]`, `USTABLE_BUCKETS 512`. **First** convert `boot_class`'s four
`[64][64]` char arrays to offsets into a string arena and make `classes[]` `realloc`-grown —
at 9 KB per entry, 8192 entries is 72 MB of BSS otherwise.

The 22-bit source pointer (`bootstrap.c:1355`, 4.19 MB, currently *silently* skipped when
exceeded) becomes per-package source files: 22 bits indexes within a file and the 2 high
bits of byte 3 select one of four — which is what the 1983 scheme was for.

Reject loudly, and keep going, on `#type : 'immediate' | 'weak' | 'ephemeron'`, `#slots`,
`#traits` — with a total at the end. A porting effort needs the whole list, not the first item.

**Gate, as met:** `bluebook.profile` produced a **byte-identical image** to
`-manifest sources/MANIFEST` at every step of C1–C5, which is the only way to know a
refactor of this size changed nothing. The same class written both ways produces
identical selectors, identical bytecodes and identical object pointers. `lib/Probe` is
five classes, a chain three deep, class variables, class-side instance variables and an
extension to `Object`, loaded through `profiles/st2026.profile`.

C6 deliberately changes the image, which is the point of it: **the first method compiled
had no source at all**, because `getSource` reads position zero as "none" and that is
where the first method landed. One filler byte fixes it, and the sources file is one byte
longer. The 22-bit ceiling that used to drop a method's source silently now spills into
files 3 and 4 and reports when it runs out — verified by forcing the per-file limit to
600 KB, where `SystemDictionary>>install` lands in file 3 and reads back through the
image's own `RemoteString`.

Two things nothing reset between builds turned up here: the symbol index, which would
have answered a lookup with a confident wrong Symbol, and the source text, which
accumulated.

### D — Full closures *(done)*
The largest VM change, and after Phase B's correction the only thing that can make blocks
genuinely re-entrant: block arguments and temporaries have to live in the activation's own
frame, which is what `pushClosureCopy` and the remote-temp bytecodes are for.

Before writing any of it, add to `tests/unit/test_trace.c` an
assertion over the loaded Xerox image that **every live `MethodContext` has field 4 nil**
and **no method has primitive index 198 or 199**. The whole design rests on those two facts;
static evidence is strong but the shipped `VirtualImage` was built by Xerox.

- `BlockClosure` as `Object variableSubclass:` with `outerContext startpc numArgs` — matches
  `shape_of_class` (`prim.c:279-296`), so `new:`/`at:`/`size` work unmodified.
- Reach it from C through `st_om_vm_state[]` (`om.h:67-71`), **not** a new guaranteed oop —
  the table ends at 56 and `OM=bb` loads a real image where 58+ are ordinary objects. Add
  `ST_VM_CLASS_BLOCK_CLOSURE` and `ST_VM_SELECTOR_ABOUT_TO_RETURN`; bump `IMAGE_VERSION`
  2→3 (`image_mt.c:32`); visit them in `provide_roots` (`interp.c:288-311`). In an `OM=bb`
  build these are nil, so every closure primitive fails and closures are unreachable —
  **this is the coexistence mechanism.**
- Bytecodes 138/140/141/142/143 with the verified operand encodings; `ST_activate_closure`
  beside `ST_activate_block`; primitives 201–206, 221–222, and 82 (`valueWithArguments:`,
  missing today although `BlockContext.stClass:116` declares it and its Smalltalk fallback
  has an inverted test).
**Done.** `fib 25` answers 75025 as a recursive block; each iteration of
`(1 to: 3) do: [:i | a add: [i]]` captures its own `i`; a block outlives the method that
made it; and Phase B's aliasing case is asserted **both ways** in one test — 99 as Blue
Book blocks, 7 as closures. The two assumptions D0 measured against the shipped 1983
image held: 35 contexts, none using field 4; 4505 methods, highest primitive 135.

The dialect is a field in the compile context and defaults to Blue Book, so the 1983
library, `test_self_hosting` and the trace oracle never meet any of it. `trace2` and
`trace3` stayed byte-exact through every step, including the rewrite of `return_value`.

Two things were left open as Phase F/G work rather than D's, and both are now closed:

- **A package could not declare its dialect** — `-closures` was a developer switch on
  `-eval`. The answer was a `#dialect` key in a profile (`profile.c:498-505`), which
  governs the packages a profile loads and the doit `-eval`, `-startup` and each doctest
  are compiled into alike. The switch was removed once it could only disagree with the
  image it was building.
- **`cannotReturn:` could not be exercised end to end** until closures could be compiled
  into methods rather than only doIts, because in a doIt every `^` targets the doIt
  itself, which is always alive. `lib/Kernel-Exceptions/ContextPart.extension.st`
  implements it, `Unwind escapingBlock` in `lib/Probe` is a real method that answers a
  block whose home has returned, and `test_image.c` asserts the `Error` it signals.

- **The compiler needs two passes.** `numCopied`, which names are remote, and each frame's
  index map are whole-method properties known before the first byte of a block is emitted.
  Run *the same recursive-descent parser twice* — pass 0 records variable uses, pass 1 emits.
  Not an independent AST: the set of blocks that are real blocks (versus inlined
  `ifTrue:`/`and:`/`whileTrue:` bodies) is decided by `at_inlinable_block` (`compiler.c:888-898`)
  plus two rewind-and-retry sites, and any independent analysis must re-derive those
  decisions and stay in sync forever. Running the same parser makes them identical by
  construction. `mark`/`rewind_to` (`compiler.c:859-881`) gain three lines to save and
  restore the use list, exactly as they already do for `literal_count`.
- A `dialect` field in `st_compile_context` defaults to Blue Book; closure opcodes are
  emitted only in `ST_DIALECT_CLOSURES`. The block-argument slot-sharing rule
  (`compiler.c:755-785`) is a Blue Book artifact and must be dead in closure mode.
- Frame ceiling: `numArgs + numCopied + numLocals + stackDepth ≤ 32`. Emit a compiler
  **error**, not the silent heap corruption documented at `compiler.c:1459-1476`.
- **The part with the real bookkeeping in it**, written down because it is what makes D5
  a project rather than an afternoon. Each scope's frame is `[args][copied][locals]`, and
  a scope that has any captured-and-assigned variable needs a *vector* — an `Array` in a
  frame slot — so that copying it into a closure shares the variable rather than its
  value. A block nested two deep that reads a grandparent's boxed variable needs the
  grandparent's vector, which means its parent must copy that vector too even though the
  parent never mentions it: the copied sets propagate up the scope tree. Simplifying by
  giving the whole method one vector is wrong, and wrong in a way that hides — an outer
  block's own captured temporaries would then be shared between its own activations.
- Reserve three stack slots in `max_stack_depth` for any method with a `^` inside a
  non-inlined block: `cannotReturn:` and `aboutToReturn:through:` push onto the returning
  frame, which was sized for its own maximum depth. Getting this wrong reproduces the
  silent corruption at `compiler.c:1459-1476`, on the error path only.

**Gate:** trace2 and trace3 byte-identical; `test_self_hosting` (`test_image.c:1055-1106`)
still passes in Blue Book dialect — it compares against the image's *own* 1983 compiler, so
any unconditional change to block emission fails there loudly; closure bytecode tests match
the verified tables.

### E — Non-local return, unwinding, exceptions *(done)*
Rewrite `return_value` (`interp.c:598-606`) so the `ST_CLASS_BLOCK_CONTEXT` arm is *literally
the three lines it is today* and everything new is in the `else`. **Do not touch `do_return`** —
the nil-sender bottom-of-the-world stop is what `-eval` depends on (`main.c:504-530`).

Walk `closureOrNil`→`outerContext` to the home; a dead home sends `cannotReturn:`; an
unwind-marked context between (a method whose primitive index is **198**) sends
`aboutToReturn:through:`. Primitives 198 and 199 need **no code in `prim.c`** — unknown
primitives already fail (`prim.c:1235`), and they are tags, not operations. Reserve 3 stack
slots for the error-path sends. `cannotReturn:` must be looked up before being sent: the
1983 library does not implement it, and a blind send lands in `doesNotUnderstand:` →
`NotifierView` → the reporting recursion at `interp.c:412-421`.

Then the exception system, in Smalltalk: `Exception`, `Error`, `Warning`, `ZeroDivide`,
`MessageNotUnderstood`, with `signal`, `on:do:`, `ensure:`, `ifCurtailed:`, `return:`,
`retry`, `resume:`, `pass`, `outer`. Handler search is `^method primitive = 199` up the
sender chain — pure library. Target ANSI/early-Squeak semantics, not Pharo's modern
`runUntilErrorOrReturnFrom:`, which drags in process machinery.

`Object>>error:` becomes `^Error new signal: aString` and the `NotifierView` moves **down**
into `Error>>defaultAction`; `doesNotUnderstand:` keeps its `tryCopyingCodeFor:` path and
then signals `MessageNotUnderstood`. Every existing caller is unchanged, unhandled errors
still open the same debugger, and `on:do:` now works.

**Gate, as met.** `[1/0] on: ZeroDivide do: [:e | e return: 42]` answers 42. A `^` out
through an `ensure:` runs the unwind block and not the statement after it; **two nested
`ensure:`s both run, innermost first** — the case these implementations usually get wrong.
`ifCurtailed:` runs its block only on the early exit. `nil foo` is a catchable
`MessageNotUnderstood` whose handler can read `e message selector`. `retry`, `pass` and
`resume:` work. Unhandled errors report as text *and* still reach `NotifierView`.
`test_compile_inspect_debug` and `test_browsing` pass; `trace2`/`trace3` byte-exact.

**Two bugs found on the way, both older than this phase.**

`ST_SELECTOR_DOES_NOT_UNDERSTAND` and its three companions were allocated as **empty
objects whose text was never filled in**, and never interned. The bootstrap table has
carried the spelling since the file was written and nothing read it — so the interpreter
looked up a blank symbol, matched nothing, and **`doesNotUnderstand:` had never once been
sent to the image**: every unhandled message went to the VM's own fallback report instead
of the 1983 `NotifierView` the library expects. `mustBeBoolean`, `cannotReturn:` and
`cannotInterpret` were in the same state. Filling them is only half the fix; they must
also be interned, or the next mention of the same characters makes a second Symbol and the
fixed pointer still finds nothing.

And a headless image had **no way to say anything**. `Transcript` is a `TextCollector`: it
draws, and drawing is exactly what is missing when there is no screen — so an unhandled
error could only be reported by the one means that was unavailable. Primitive 248 writes a
String to stderr, and respects the same reporting switch the VM's own diagnostics use, so
the bootstrap's deliberately-silent first initializer pass stays silent. It takes a String
and nothing else: it wrote any object's body as bytes, so `#(1 2 3)` put three bytes of
an oop on stderr (Bugs11 INTERP-6), and `reportOnStandardError:` prints what it refuses as
its `displayString`.

**Both loose ends closed, and each turned out to hide a real defect.**

Making the search faster meant reading a frame's primitive number in C, and that exposed
a latent crash in D4's `find_unwind_between`: a `BlockContext`'s field 3 is its **argument
count**, not a method — the two layouts share the slot — so walking past a Blue Book block
during a closure's non-local return took the body of a SmallInteger. One image holds both
kinds now, so such a frame is not a hypothesis. The walk is Squeak's primitives 195 and
197, both optimisations with the Smalltalk bodies kept behind them.

Making `resume:` safe meant asking what "still live" means, and the honest answer is
**reachability**, not a nil program counter: `do_return` nils the fields of the frame it
leaves, not of everything that frame called, so a returned context still looks perfectly
well formed. The check is in primitives 246, 247 and 249 rather than in Smalltalk, so
every jump is safe by construction.

The same pass found that **a handler was not disabled while it ran**, so anything it
signalled found the same frame again and the search that was meant to move outwards went
round for ever — an exception a handler could not deal with hung the image instead of
reaching the handler outside it. And `retry` re-sent `on:do:` rather than restarting its
frame, so a retry that never succeeded grew the stack until it dumped core; it restarts
now and loops, which is what a retry that never succeeds should do.

One more, older than any of this and reported by the class it lives in.
**`MethodContext>>restart` counted a frame's arguments twice** — it set the stack pointer
to `numArgs + numTemps`, and `numTemps` already counts the arguments. That is the
Debugger's restart button, and `restartWith:` after a method under debug is recompiled, so
a restarted frame came back believing it had two more values below its stack than it did.
The class contradicts itself about it, which is what made it findable:
`setSender:receiver:method:arguments:` — twenty lines further down, and the method that
*creates* a context — says `stackp := method numTemps`, and that one agrees with the
interpreter. `CompiledMethod>>numStack` had the same double count. Both are corrected in
`lib/Kernel-Methods/`, because `sources/` is frozen.

One compiler change came out of writing the package: **pragmas and temporaries are
accepted in either order and any number of times**. The Blue Book puts temporaries first
and has one pragma; Pharo writes the pragma first at least as often, and a reader that
insists on one order rejects ordinary source for a reason that is about nothing.

### F — The Pharo object model *(done; the gate met in part, and what it found)*
This is what "load Pharo's kernel" costs, and it is the phase most likely to be revised
in contact.

- **Weak references — done.** Bit 12 of the class format word, which the Blue Book leaves
  free between the indexable flag and the instance size, so a weak class is an ordinary
  class to everything that does not ask. The marker skips a weak object's *indexed* fields
  and keeps its named ones strong; between the mark and the sweep — the only moment when
  every count is exact and nothing has been freed yet — a slot pointing at a zero-count
  object is nilled. `WeakArray` is in `lib/Kernel/`.

  **Ephemerons — done, and the reason they were refused was the reason they work.** An
  ephemeron is not a weak object with another name: its first field is a *key*, and every
  field including the key is strong exactly as long as that key is reachable some other
  way. Deciding it needs the marker to reach a fixed point rather than run once, which was
  read here for a long time as needing a different collector. It needs a **loop around the
  same one**: mark, then repeatedly open any set-aside ephemeron whose key has since been
  counted and mark again, until a round opens nothing. Whatever is left has a key nothing
  else holds, and neither the key nor what only that ephemeron reaches is alive. Bit 16 of
  the format word — above the whole Blue Book layout, because 13, 14 and 15 are taken and
  12 is weak's — and `ST_FMT_EPHEMERON` in the header.

  The chain case is what makes the loop load bearing rather than tidy, and
  `test_om_mt.c` tests it directly: one ephemeron's value is the *key* of another, so a
  single pass would call the second one dead. Both must survive.

  **What is not done is finalization.** Pharo would queue each ephemeron whose key died and
  send it `mourn`, which is how a `WeakKeyAssociation` takes itself out of its dictionary.
  Here the key is nilled and the association stays until something asks the dictionary to
  tidy up. The reachability half is the half that decides whether memory is *correct*, and
  that half is in.

- **One-way become — done.** `Object>>becomeForward:`, over primitive **249**, which is the
  number Pharo names for the bulk form. It cannot be a table swap the way `become:` is: a
  swap moves two bodies between two identities and both stay usable, while forwarding has to
  leave `from` meaning what `to` means, and with an object table that is either two entries
  pointing at one body — which each try to free it — or finding and rewriting the
  references. It rewrites them: a sweep of the whole table at a safepoint, then a collection
  to rebuild the counts. Expensive on purpose; `MethodDictionary>>grow` is the caller that
  matters, and without it a method dictionary could not grow at all.

  The references *not* in the heap are the interesting half. An object a worker is executing
  in — its context, its home context, its method — is **refused**, because the interpreter
  caches an instruction pointer into that method's bytecodes and a stack limit from that
  context's length. The refusal fails the primitive, which is what a primitive failure is
  for.

  Two things had to be built before weakness could even be observed, and both were bugs.
  The 1983 library has **no `garbageCollect` anywhere in it** — the image cannot ask for a
  collection, so a weak slot could never be seen to clear. And asking for one found that
  **a collection during a doIt freed the doIt**: `ST_interp_register` is called from
  `ST_interp_init`, which the `-run` path calls and the doIt path does not, so the collector
  walked an empty interpreter table and the interpreter carried on reading bytecodes out of
  freed memory. `provide_roots` now visits the running thread unconditionally, which is the
  half a future caller cannot forget.

  **Contexts are marked precisely — done, and it was the limitation recorded here.** The
  marker used to walk every slot of a context rather than only those below its stack
  pointer, so a stale slot in a *running* frame kept its object alive and defeated a weak
  reference made in that same frame. Every worker now writes its registers back into its
  context on the way into the safepoint, so the stack pointer the collector reads is
  current rather than the one from the last context switch, and the slots above it are
  **nilled** as well as unmarked: `OM_deallocate` releases every field, so marking
  precisely while releasing imprecisely is the combination that would decrement a count
  belonging to whatever had since been given that table entry.

  Two of Pharo's `WeakSet` tests measure exactly this and now pass — an object dropped by
  the frame that made the weak reference is collected.
- **Slots — done.** `#slots : [ 'a', 'b' ]` is Tonel v3's spelling of `#instVars`, and for a
  plain slot the two say exactly the same thing, so a plain-slot class loads and behaves like
  any other. A slot with a *kind* — `#a => WeakSlot` — is refused **by the name of the kind**,
  which meant teaching the STON reader to read `=>` at all rather than letting the header fail
  to parse: a rejection that cannot say *what* was rejected tells a porting effort nothing.
  Full `Slot>>read:`/`write:to:` indirection would mean rewriting variable resolution in the
  compiler, and waits for a class that actually needs it.

- **Immediates — done, and narrower than the word suggests.** An immediate has no object
  header: the value *is* the pointer. There is one tag bit in this memory and `SmallInteger`
  has it, so a **new** immediate class cannot be made here at all. But the two classes Pharo
  declares immediate are already immediate here by other means — `SmallInteger` is the tagged
  one, and every `Character` is a unique entry in `CharacterTable`, which is what makes
  `$a == $a` true. So those two declarations load and any other is refused by name. That is
  the honest reading of the constraint: Pharo's own headers pass through, without pretending
  a third immediate class could work.
- **`Pragma` and `AdditionalMethodState` — done.** Phase A parsed pragmas and threw them
  away; they are objects now, so a framework can act on them — SUnit's `<test>`, and the
  `<shared: #serialize>` that Phase L's audit wants.

  Pharo's convention could not be borrowed as written. It puts the `AdditionalMethodState`
  next-to-last in the literal frame, and **next-to-last here is where the Blue Book header
  extension goes** when a method declares a primitive. So the state is found by its *class*
  instead: a frame holds a few dozen literals, nothing else instantiates that class, and
  the scan cannot be confused by position. A profile that has not loaded the class gets
  nil back from the compiler and its methods are compiled exactly as before, which is the
  Blue Book case.
- **Immediates.** Map `#type : 'immediate'` onto our tagging for `SmallInteger` and our
  `CharacterTable` for `Character`. `SmallFloat64` is Spur-only; Pharo's `Float` works boxed.
- **Traits — done, by flattening.** A trait is a named bag of methods with no instances and
  no place in the superclass chain, and it is applied by compiling its **source** into each
  class that names it — once per class, not once with the method object shared.

  That is not an implementation detail. A Blue Book method names an instance variable by its
  **index in the frame** and carries its own class binding in the literal frame, so one
  CompiledMethod installed in two classes would read whichever field happened to sit at that
  index. Recompiling per class is what makes a trait method mean the same thing everywhere it
  lands, and it is why flattening is the honest way to do traits on this VM rather than a
  shortcut.

  The rules, and each one is a way of refusing to be silently wrong:

  - **A method the class defines itself always wins.** That is why flattening runs after the
    whole compile pass — until then there is no way to know what the class says for itself.
  - **A selector provided by two sibling traits installs neither**, and both traits are named.
    A first-wins would make the answer depend on the order the names were written, which is
    the bug traits exist to avoid.
  - **Within one trait, its own methods override the ones it composes.** That is not a
    conflict; it is what composing means. A trait reached twice by different paths is one
    trait, not a conflict.
  - **`+` only.** `-` (exclusion) and `@` (aliasing) change *which* methods a class gets, so
    honouring the `+` and dropping the rest would load cleanly and put the wrong methods in
    the class. Refused by name, with the expression quoted.
  - **Class-side methods come across from `#traits` alone.** Pharo's mechanical companion
    `#classTraits : 'TFoo classTrait'` therefore says nothing new and is accepted and dropped;
    a `#classTraits` composed differently from `#traits` is refused, because that one *is* a
    statement this system would lose.
  - **A trait with instance variables is refused.** It would have to add a field to every
    class that takes it, changing instance shape from a direction nothing else here does.

  A composition that cannot be honoured is counted **apart from** a class definition that was
  skipped, and reported on its own line — the class was built, its own methods are in it, and
  what is missing is the trait's. Calling that "skipped" would misdescribe what is in the
  image. Each flattened method's protocol records where its source lives (`*trait:TGreeting`),
  which puts them together in the Browser under the convention that already means "defined
  elsewhere".

  Real trait reflection and update propagation remain out of scope: a trait is not an object
  in the image, and changing one does not re-flatten the classes that took it.
- **The primitive set — the tool is done; the Pharo corpus it is aimed at is not here yet.**
  `st2026 -primitives <files|-profile p>` compiles every method in a body of source and reports
  every primitive it asks the VM for, against what this VM does with it. It reads both source
  formats, because it goes through the same reader everything else does.

  The report has **four** outcomes rather than two, and the extra two are the point:

  | | |
  |---|---|
  | **implemented** | the VM answers it |
  | **accepted, and does nothing** | succeeds without doing anything, so the method's Smalltalk fallback — usually where the real work is — never runs. Not the same as implemented, and a silent failure rather than a loud one. Four of them: 89, 92, 94, 116 (91 moves the pointer, and is implemented; Bugs10 SIDE-73) |
  | **deliberately absent** | 198 and 199 are *marks*, read by a walk up the sender chain. They must keep failing; implementing either would break `ensure:` and `on:do:` |
  | **not implemented** | the work |

  Primitive **117 is a doorway, not a primitive**: a named primitive gets one row per
  `(module, function)`, because a report that folded every plugin callout into a single row
  saying "117" would answer nothing at all. That needed the compiler to carry the two strings
  on `st_compiled_code`, since the number alone does not have them.

  Against the 1983 library the answer is 109 distinct primitives, 32 to implement — chiefly
  `LargePositiveInteger` arithmetic (21–37), the stream primitives (65–67), snapshot (97) and
  the Alto/Posix file primitives. Against `st2026.profile` it is 126, of which 87 are
  implemented, and 198/199 appear under *deliberately absent* pointing at `BlockClosure>>ensure:`
  and `on:do:` — which is the report describing the exception system correctly.

  The table it reads lives in `prim.c` immediately after the dispatch switch, because the only
  thing keeping the two in step is that they are impossible to read apart.

**Gate:** *partly met.* The extraction report exists, runs over both formats, and gives a
number that can shrink. The other half of the gate — a Pharo kernel class that uses weak
references, pragmas and a trait, loading and passing its own SUnit tests — **cannot be
claimed, because no Pharo source is vendored under `pharo/` yet.** Every mechanism it needs
is now in place and tested against hand-written equivalents in `lib/Probe/`; what is missing
is a provenance decision, not code. See *Before F can be closed* below.

#### F's second gate: what happened when real Pharo source was loaded

`pharo/Collections-Weak` and `pharo/Collections-Weak-Tests` are vendored — **byte-for-byte
as upstream, no local edits** — from `pharo-project/pharo` at `490f37c591f6`, MIT with
parts under Apache-2.0, with `PROVENANCE.md` per package and `doc/LICENSING.md` for the
repository. `profiles/pharo-weak.profile` builds an image with them in it.

**It loads.** 262 classes, 4,937 methods, and every Phase F mechanism is exercised by real
Pharo code rather than by a fixture written to suit it:

- `WeakArray`, `WeakSet`, `WeakIdentitySet`, `WeakValueDictionary` and the rest **build as
  weak classes**.
- `WeakKeyAssociation` is an **ephemeron** and is refused **by name** — F1 said ephemerons
  are a different collector, and here is the first real class that wanted one.
- `WeakSetTest` declares `#traits : 'TIterateTest'`, and the trait is reported by name as
  missing rather than silently dropped.
- **Pharo's own SUnit tests run.** 20 of them.

**None of the 20 pass**, and the reason is worth more than a pass would have been.
Eighteen fail with `division by 0` and two with `Message not understood: seconds:`. The
first eighteen are one cause: **Pharo's `WeakSet` inherits from Pharo's `Set`, which keeps
its elements in an `array` instance variable, and the 1983 `Set` keeps them in indexed
fields with only `tally`.** The class loads onto a superclass of a different shape.

So the plan's own tier table is **wrong about this package**. `Collections-Weak` is not
Tier 1 — it does not stand on the VM plus a protocol, it stands on Pharo's collection
hierarchy, which is Tier 2 because its field layout is the contract. Discovering that is
what the gate was for, and it could not have been discovered by reading.

**One defect of ours, found by the first real package.** A class whose *shape* was refused
still had its methods read in the next pass, and those failed fatally with "methods for
unknown class" — so "reject loudly and keep going" rejected loudly and then did not keep
going. Refused classes are remembered by name now and their methods are skipped quietly,
the refusal already having been reported once.

**And one gap it named:** `Object>>identityHash`. 1983 has the primitive — 75, which
`Object>>hash` declares — and never gave it that name, because in a system where hash *is*
identity the distinction has nowhere to show. Pharo's identity collections send it, and
they are right to.

### Delay, and the four faults between a suite and its number *(done)*

`TestCase allTests run` on the Chronology profile reported nothing at all: four test classes
waited on a `Delay`, deadlocked the image, and took 559 passing tests down with them. The
package was declared done on the strength of per-class runs, which is exactly the kind of
judgement the ratchet count exists to replace.

Four faults, each hiding the next, and each worth keeping because each is a *shape* of
mistake rather than a typo:

1. **The primitive that was implemented was not the one being sent.** Squeak's `Delay` uses
   primitive 136; 1983's sends `ProcessorScheduler>>signal:atMilliseconds:`, **primitive
   100**, with a four-byte little-endian `ByteArray`. Implementing 136 alone changed
   nothing — the timer was correct, complete, and never once armed. Both are implemented now.
2. **Two clocks with one name.** Primitive 99 answered monotonic milliseconds since boot;
   primitive 135 answered milliseconds since 1901. Both called themselves the millisecond
   clock, and they were eight hours apart. The image computed a delay's resumption time on
   one and the VM compared it against the other, so every delay was already in the past and
   fired instantly — which looks exactly like a delay that works, right up until something
   measures it. My own isolated probe passed for that reason before the timing was checked.
   `ST_time_ms_clock` is now the single source: monotonic, thirty bits, used by 99, 135 and
   the timer alike.
3. **"Pending" ended before delivery began.** The timer cleared `timer_armed` and *then*
   posted its signal. A waiter asking "is a timer still pending?" got `false` in the
   microseconds between, and gave up a moment before the thing it waited for arrived.
   `timer_delivering` closes it: a timer that has fired but not yet delivered is still
   pending, because to everyone waiting it has not happened.
4. **An empty ready list is not a deadlock.** `SCHED_resume` does not queue a process that
   outranks the running one — it *nominates* it, leaving the ready lists deliberately empty
   so the switch happens at the top of the interpreter's loop. `Delay`'s timing process runs
   at priority 8 and every delay is awaited from below it, so **every** delay took that path:
   the semaphore was signalled, the right process was chosen, and `SCHED_suspend_active`
   looked at the empty lists and announced the image was wedged.

The timer thread is Phase L's design as written: dedicated, over `ST_monotonic_ns`. It cannot
be a poll in the idle loop, because a delay expiring while nothing runs is the whole point —
with every process waiting on one, there is no worker left to notice.

The fourth fault also unblocked `max_stack_depth`, which skipped block bodies on the stated
grounds that "a block's depth belongs to its own frame". It does not: `ST_closure_as_context`
sizes a block activation from the **home method's** header, because that header is the only
frame size there is. `DateAndTime>>translateTo:` needed 3 slots for its body and 19 for its
block, and the header said 3.

A fifth thing, found only because the fix came with a test that waits: TSAN
reported two races in the async signal queue, both older than the timer and both
invisible until it existed — an unlocked read of `async_count`, and a lazy
`pthread_mutex_init` that a foreign producer could run while a worker held the
lock. Fixed, and recorded in `CONCURRENCY.md`. The general point is worth more
than the two fixes: **a sanitiser only sees code that runs**, and for the whole
life of this system no test had ever waited on a delay.

**Result: 0 tests executed → 633 run, 275 passed, 16 failed, 354 errors.** The errors were then
missing protocol rather than deadlocks, and the next pass took them out — see below.

### The errors were protocol 1983 has no name for *(done)*

354 errors → **6**, and 275 passing → **582** of 633, by adding what Pharo assumes and the
1983 library never grew a name for. Almost none of it is Chronology; it is Collections,
Streams and Integer protocol, which is why one package's suites were the thing that found it.

The distribution mattered more than the total. Two selectors were 308 of the 354, and the
rest arrived in a long tail of ones and twos — so the work was: measure, fix the head, measure
again, and let each round tell you what the next one is. Six rounds:

| after | passing | errors | what it took |
|---|---|---|---|
| — | 275 | 354 | |
| 1 | 318 | 309 | `readStream`, `writeStream`, `readWriteStream` |
| 2 | 434 | 192 | `second`, `third`, `fourth` |
| 3 | 537 | 85 | `nextMatchAll:`, `readFrom:ifFail:`, `sign:`, `environment` |
| 4 | 561 | 34 | `printOn:base:length:padded:`, `new:streamContents:`, `Delay>>delaySemaphore`, `TimedOut`, `Process>>signalException:`, `repeat` |
| 5 | 574 | 15 | `flag:`, `printStringPadded:`, `numberOfDigits`, `printWithCommasOn:`, `from:to:do:`, `padLeftTo:with:`, SUnit's `assertEmpty:` and `defaultTestError` |
| 6 | 582 | 6 | `<<`, `>>`, `&`, `|`, `**`, `==>`, `className`, `asPluralBasedOn:` |
| 7 | **588** | **0** | the last six, each a different fault — see below |

Two of those are not one-liners and are worth naming. `Process>>signalException:` is how a
watchdog reports a timeout into the process it is watching: an exception only searches the
stack it was raised on, so the signal has to happen over there. It splices a frame built from
`[...] newProcess suspendedContext` onto the sleeping process's stack, which is the only way
this system makes a runnable context from Smalltalk. And `Delay>>delaySemaphore` — an
accessor 1983 never needed, because in 1983 nothing released a Delay early except `disable`.

Adding that accessor made things briefly WORSE, which is worth recording: it let
`valueWithin:onTimeout:` get past a `doesNotUnderstand` and into `[[] repeat]`, where without
a working interrupt it spun forever and took the whole run down. A fix that removes the error
a test hits first can expose the one it was hiding.

The last six were not missing protocol and each had its own cause, which is why they were
left for last and why guessing from the selector name would have got every one of them wrong:

- **`'+7' asInteger` answered nil.** Our reader took a leading minus and not a leading plus,
  so every signed Duration in ANSI's `+0:01:02:55` form was unparseable while the negative
  form worked.
- **`(t1 = t2) & (t2 = t3) ==> (t1 = t3)`** passes a *Boolean*, not a block. `==>` now takes
  either. Adding `Boolean>>value` would have been tidier and puts a method on every true and
  false in the image to serve a caller that already has its answer.
- **`'3' readStream next: 5` failed inside `at:put:`.** 1983 builds the answer at full size
  and fills it with `self next`, which is nil past the end — so a short read on a String
  stream dies with "Strings only store Characters", an error that names nothing about the
  cause. It now answers short, which is what makes the shortfall *detectable*: `DateParser`
  reads a fixed-width field and compares the size it got against the size it asked for, a
  test that cannot be written against a reader that raises.
- **`Collection>>contents`**, answering a copy.
- **`SubscriptOutOfBounds`.** 1983 reports a bad index with `self error:`, which raises a
  plain `Error` carrying a sentence — fine for a person reading a debugger, useless to a
  handler, which must then either catch every `Error` or match on the text. Every indexed
  access funnels through `Object>>errorSubscriptBounds:`, so overriding that one method gives
  the whole system a catchable index error without touching the frozen sources.

That last one is also the round's lesson. The first version carried the index in a slot and
built its text in a `messageText` override, and **the bootstrap hung** — an exception raised
out of the method every indexed access funnels through must not do anything that could land
back in that method. The version that works is deliberately the same shape as `Object>>error:`
directly above it, differing only in the class raised.

### And then the failures: 633 of 633 *(done)*

The 45 that remained were assertions — the code ran and answered wrongly — so each was a real
disagreement between this kernel and Pharo's, not absent protocol. Seven of them, and the two
that were worth the most were both *my own earlier work*:

- **`Symbol>>=` was identity-only**, as Chapter 30 has it. Our `String>>=` already answered
  true for a Symbol with the same characters, so `=` was asymmetric: `'Friday' = #Friday` and
  `#Friday = 'Friday'` disagreed, and which you got depended on which side you wrote first.
  `Week indexOfDay: 'Friday'` searches a table of Symbols and answered 0.
- **Floats were IEEE single precision** — two 16-bit words, faithful to Chapter 30 and not
  nearly enough for date arithmetic. `(Duration weeks: 1) asDays` came out 6.99999952, which
  *prints* as 7.0 and compares unequal to 7. The Blue Book memory still makes singles, because
  it loads Xerox's image and answers trace2 byte for byte; the 64-bit memory makes doubles.
  The reader already handled both widths, which is what made it a small change.
- **`SequenceableCollection>>writeStream` streamed into a fresh collection** instead of into
  the receiver. That was mine, added a round earlier, and it broke the idiom ported code uses
  constantly: write over a buffer, then read *the buffer*. `fuzzyReadFrom:` does it once per
  field, so every fractional second and every timezone offset in the suite parsed as zero —
  ten tests, and not one failed in a way that pointed at the stream.
- **`lib/Chronology-Compat` defined `Time class>>readFrom:`**, on a comment I had written
  saying Pharo "does not answer this selector". Pharo answers it at `Time.class.st:233`, with
  nanosecond and am/pm support mine never had — and because the compat package loads *after*
  `System-Time`, the shim did not fill a gap, it **shadowed** the better implementation. A
  compatibility shim for a gap that is not really there is worse than none.
- **1983's `WriteStream` grows in place.** `pastEndPut:` sends `collection grow`, and
  `Object>>grow` mutates the receiver — one atomic swap, which the object table makes cheap.
  Every dialect since grows by replacement, and ported code depends on that silently: reading
  picoseconds is *supposed* to leave nine digits in the buffer and let the extra three fall
  into a copy nobody reads.
- **`Set` had Object's identity `=`**, so two Sets built the same way were never equal and the
  failure read `expected Set (1 7 ) but got Set (1 7 )`.
- **`Object>>size` answers 0 for anything not indexable**, so `'January' beginsWith: 1` took
  the empty-prefix shortcut and answered *true* — which made `indexOfMonth:` accept the
  integer 1 as a month name instead of refusing it.

The last four failures needed `Process>>signalException:` to do more than splice a frame: a
process waiting on a Semaphore executes nothing until that semaphore is signalled, so the
exception sat on its stack until the very wait being cut short finished on its own. It now
also takes the process off whatever list it is parked on and resumes it — the same
remove-then-resume `Process>>terminate` has used since 1983, whose own comment says it should
be a primitive and races with a process that might run at any moment. That is still true and
is not made truer here.

**633 run, 633 passed, 0 failed, 0 errors.** `LIB_METHODS` 352 → 396 across the two rounds.

### `=` and `hash` have to arrive together *(done)*

Making `Symbol>>=` symmetric above left a contract broken: `#foo = 'foo'` answered true and
`#foo hash = 'foo' hash` answered false, so a `Set` containing `#foo` answered *false* to
`includes: 'foo'`, and a `Dictionary at: #foo put: 1` could not be read with `'foo'`. That is
the collection working exactly as designed on a contract its elements were breaking.

Half of it predates the Chronology work — `String>>=` has always accepted a Symbol — so the
invariant was already broken in one direction and became reachable from both. `Symbol>>hash`
now answers what a String with the same characters answers.

The reason this was worth doing *before* the next ratchet turn: that turn is
`Collections-Unordered`, Pharo's `HashedCollection`, `Set` and `Dictionary`. Landing a new
hashed-collection implementation on top of an equality contract that does not hold means
debugging both at once, and the symptom — a key that is present and not found — looks exactly
like a bug in the new collections.

The same pairing was owed one level up, and asking the question found it: `Set` had been
given value equality in the round before and left with the inherited identity hash, so two
equal Sets hashed differently and a Set of Sets could not find one by another. `Set>>hash`
now folds its elements with `bitXor:`, which is commutative because a Set has no order.
**Defining `=` without `hash` does not leave things as they were — it breaks them in a new
place, one indirection further away.**

Three things it could have disturbed, each checked rather than assumed:

- **Interning.** The image's Symbol table is keyed by `aString stringhash`, and
  `Symbol>>stringhash` is `^super hash` — the same text hash under another name. Primitive 75
  was never involved.
- **Method dictionaries.** They are `IdentityDictionary`s, and `findKeyOrNil:` probes by
  `key asOop`, not by hash — which is also what the VM's own `lookup_method` uses, so the C
  and Smalltalk sides still agree about where a selector lives.
- **Globals.** The C bootstrap finds them by a linear scan over the association array,
  comparing text, so it has no opinion about this at all.

It also exposed something worse than the bug. `test_image` builds its image from a
hand-written file list whose comment claims it is what `st2026.profile` names; it is not, and
`Symbol.extension.st` was among the 22 missing. So `test_image` asserted `#foo = 'foo'` is
**false** and went on passing for a whole round after `lib/` had made it true. Four files are
added here and the invariant is asserted directly; the remaining drift is task #70.

### The supersession guard *(done)*

A `#supersede` is the only thing the loader does that removes behaviour without anything
going wrong at the time. An `#exclude` leaves a hole the first sender falls into; a
supersession leaves a class that is still there, still answers most of what it used to, and
answers nothing at all to the handful of selectors its replacement never had.

This was not hypothetical. Superseding 1983's `Date` and `Time` with Pharo's Chronology lost
`Time millisecondsToRun:`, `Time dateAndTimeNow`, `Time readFrom:`, `Date leapYear:` and
`Date readFrom:`. They were found by predicting them and grepping — which is not a method,
and every future turn of the ratchet has the same hazard.

So the loader now asks the question mechanically. `PROFILE_expand` records each file a
`#supersede` dropped; after the image is built, `check_supersessions` re-reads those files
and asks, of every method they defined, whether the class that replaced it still answers
that selector. Re-reading the dropped file is the whole trick: it is the only surviving
record of what the class used to be, and it costs one pass over a few files.

Gaps are split by whether the image still spells the name anywhere, which is free — a
dropped file was never compiled, so its selectors reached the symbol table only if something
that *was* loaded names them. Most of what a supersession drops is the old implementation's
own scaffolding (`makeRoomAtEnd` served an array the new class does not have) and belongs in
the quiet half.

Two rules the first version got wrong, both worth keeping:

- **Ask the symbol table before looking the selector up.** `method_in_dictionary` interns,
  so the lookup that tests a gap creates the symbol that decides whether it is live. The
  first version therefore reported every gap as live, each having been made so by the check
  before it — and grew the image by one symbol per gap. Asking in the right order makes the
  guard read-only and its answer true at once.
- **`COMPILE_selector_of` answers 0 on success.** Reading it as a predicate makes the guard
  skip every method it parses correctly and report nothing, ever, in a way that looks exactly
  like a clean bill of health.

It reports and does not fail the build: a replacement is allowed to drop protocol nobody
wants, and the loader cannot know which. What it can do is make the list short enough to read
and name each entry, so that a gap is a decision somebody took rather than one that took
itself.

On the two live supersessions it finds 13, of which the filter promotes 5. Two were real and
neither had been predicted: `Time class>>timeWords`, which `AltoFile` sends, and
`SharedQueue>>peek`, which `InputState>>keyboardPeek` sends on the desktop's keyboard path —
`peek` has been added to `lib/Concurrency/SharedQueue`. The rest are 1983's own private
helpers. `Date class>>dateAndTimeNow` is the documented false positive: the name is live
because `Time dateAndTimeNow` has senders, and the filter cannot tell the two receivers
apart. It errs toward showing too much, which is the only direction a guard may err in.

### The ratchet is a number `make test` holds *(done)*

Phase M's stated progress metric is the ratchet count, and until now it was a number somebody
had to run a profile by hand to see. `make test` now runs every profile's own SUnit suites and
holds each to `tests/profiles.expected`:

```
st2026                  12   12
pharo-announcements     48   43
pharo-time              633  633
pharo-weak              32   12
```

The comparison matters more than the run, and three failure modes are checked rather than one:

- **Fewer passing** — the obvious regression.
- **Fewer RUN** — tests that stopped being *found*. This looks like success and is worse, and
  it is not hypothetical: the Chronology suites reported nothing at all for weeks because four
  classes deadlocked the runner, while every per-class run looked fine.
- **More of either** — an unrecorded improvement, which nothing is protecting; the next
  regression silently spends it. Update the file in the commit that earns it.

Two profiles are recorded below 100% rather than excluded, because a number that is wrong and
visible is worth more than a suite nobody runs: `pharo-announcements` at 43/48 (task #68, five
`Number>>seconds` errors from a package it does not load) and `pharo-weak` at 12/32 (weak
references and finalization, which is Phase F).

Skipped under `OM=bb`, where the bootstrap refuses before reaching a test — the same way
`test_trace` skips under `mt`.

### Collections-Unordered: the first Tier 2 turn *(done)*

`profiles/pharo-collections.profile` builds an image whose `Set`, `Dictionary`,
`IdentityDictionary`, `IdentitySet`, `Bag` and `MethodDictionary` are **Pharo's** — 272
classes, 5263 methods, 43 initializers run, none unfinished, not one `doesNotUnderstand` —
and the `st2026` suites pass on it, 12 of 12. That is the same score the unsubstituted
profile gets, which is the whole point: the substitution is invisible to everything that
was already working. It is in `tests/profiles.expected` and `make test` holds it there.

Every symptom — 179715 `nil generality`, eleven unfinished initializers, `Smalltalk at:
#Object` **dumping core** — was one fault with a very long reach.
`HashTableSizes class>>initialize` searches for primes with good hashing properties, and
under this interpreter that search does not finish in two hundred million bytecodes. So
`sizes` stayed nil, `sizeFor:` answered nil, and *every collection made through `new:` was
built with a nil capacity* — including the `SystemDictionary` holding every global. A
half-made dictionary is what dumped core; the nil storm was that same nil arriving somewhere
far away and being sent something. `lib/Collections-Compat` writes the table down as a
literal, because a constant that takes forty seconds to recompute per image build is a
constant and not a computation.

Three smaller faults were real: `SystemDictionary>>at:put:`, the one 1983 method that reaches
inside a Dictionary, rewritten against Pharo's protocol and still reusing an existing
Association rather than replacing it (a compiled method holds the Association, not the
dictionary); and `Integer>>isPrime` and `SequenceableCollection>>at:ifAbsent:`, simply absent.
And one that was mine: `asCollectionElement` and `enclosedElement` are **one mechanism**, and
I added the first without the second, so a Set could store elements and not read them back.
Adding either alone is worse than adding neither.

**What found it was making the VM say more, not reasoning harder.** Two predictions —
the C bootstrap's four `Dictionary` sites, and `MethodDictionary` — were plausible and both
wrong, and are recorded as wrong in the package's `PROVENANCE.md`. What worked was two small
diagnostics, both of which now apply everywhere: the loader names *every* unfinished
initializer rather than only the first, and `MessageNotUnderstood` names the receiver's class
as well as the selector. `Message not understood: at:ifAbsent:` became
`(sent to a UndefinedObject)`, and that one word turned a wall of failures into a single
question — *what is answering nil?*

The supersession guard earned its keep here too: 19 selectors lost across 7 files, 8 promoted
as still named. This is the first turn big enough to need it.

**The package's own tests now run: 297 of them, 115 passing**, held by `make test`. Loading
them needed nothing about collections and three things about the loader:

- **Trait exclusion.** `BagTest` composes `(TCreationWithTest - {#testOfSize})`. The loader
  implemented `+` and refused `-` and `@`. `-` is now implemented — it narrows what a class
  takes and can be honoured exactly. `@` is still refused: aliasing *invents* a selector, and
  a class that loads with a method under the wrong name is worse than one that refuses. One
  operator was costing the whole package, since `IdentityBagTest` needs `BagTest`.
- **Three buffers, all 256**, on the path a trait composition travels — `BagTest` writes 329
  characters of `#traits` and 471 of `#classTraits`. Widening two of the three changed
  nothing, which is exactly how it looked from outside.
- **A negative literal opening a method body.** `testAtLeast` begins `-1000 to: 1000 do:`,
  and the lexer decides `-` from the preceding token, which here is the pattern's own
  identifier. The parser knows it is at a statement start, so it now says so.

The 182 that do not pass are Collection and Stream protocol Pharo assumes and 1983 has no
name for — the same grind that took Chronology from 275 to 633.

### A Float can survive its own printed form *(done)*

Widening Floats to double precision for the Chronology work left the printer at 1983's six
significant digits — right for a twenty-four bit mantissa, and throwing away most of a
fifty-three bit one. `(1.0 / 3.0) printString` answered `'0.333333'`, and
`x printString asNumber = x` answered **false**. That is worse than untidy: printing is not
only for looking at, and a literal written into a method's source and read back was a
different number with nothing to say so.

The obvious fix is to ask `absPrintOn:digits:` for sixteen instead of six. It was tried and
**measured, and it does not work**: that method builds its digits with Float arithmetic, which
was accurate enough for the mantissa it was written for and is not for this one. Asked for
seventeen digits of `3.0/13.0` it answers `0.23076923076923074`, which neither this system's
compiler nor its own `Number>>readFrom:` reads back as the number that produced it — seven of
forty test values failed that way.

So the digits come from the VM. Primitive 255 formats with the C library, whose `%.*g` is
correctly rounded and whose `strtod` is its exact inverse, and tries fifteen digits before
sixteen before seventeen — the shortest that round-trips, which is why `0.1` prints as `0.1`
and not `0.10000000000000001`. The output now matches a reference implementation exactly.

Two things learned the hard way, both in the code:

- **A primitive reads its receiver from the top of the stack**, so attaching this to
  `printOn: aStream` put the *stream* there. The primitive failed quietly, `printOn:` fell
  through to its 1983 fallback, and every Float printed six digits exactly as before — a fix
  that changed nothing and said nothing. It lives on a unary method now.
- **`%g` drops a trailing `.0`**, so `1.0` formatted as `1`, which reads back as an Integer.
  A Float's printed form has to say it is one.

The Blue Book build never reaches any of this: it loads `sources/` alone and never `lib/`, so
its Floats stay single precision and print the way Chapter 30 says and trace2 expects.

What this did *not* fix, and is now visible because the printer is correct: `Number>>readFrom:`
builds a float as `value asFloat + (fraction asFloat / 10 raisedTo: n)`, which rounds twice
and is not correctly rounded. Six of forty values still fail `x printString asNumber = x`,
entirely on the reader's side — the same strings survive the compiler's lexer. Task #74.

### A test that builds its own subject can agree with itself forever *(done)*

`test_image` — 550 checks, the broadest thing in the tree — built its image from
`sources/MANIFEST` plus a list of `lib/` paths written out by hand, under a comment saying
they were what `profiles/st2026.profile` names. They were not. The profile loaded 82 files;
the list had 60, and the gap grew every time `lib/` did.

What that cost is the whole argument for fixing it. When `lib/` gave `Symbol` a value-based
`=`, this test went on asserting that `#foo = 'foo'` is **false** — and went on **passing** —
for a full round of work after the system it claims to measure had changed. It was not
wrong about the image it built. It built the wrong image.

It now calls `PROFILE_expand` on `st2026.profile`, which answers the files and their dialects
together, so the Blue Book / closures split is no longer a hand-maintained index into a
hand-maintained array either. **Zero hand-written `lib/` paths remain**, and the test and
`st2026 -bootstrap -profile profiles/st2026.profile` now report the same 263 classes, 5042
methods and 3789 symbols. Parity is structural rather than remembered; the drift cannot
recur, because there is no second list to drift from.

Seven assertions moved, and not one of them because anything was added to `lib/`. They are
the drift, made visible: 24 → 37 classes, 420 → 521 methods, 6 → 9 categories, 23 → 37
synthesized `new`s, and `ClassTestCase` appearing among `TestCase`'s subclasses for the first
time. The twenty-two missing files included the whole of `lib/Concurrency`.

### The ratchet from here

The turn in progress is `Collections-Unordered`: Pharo's `HashedCollection`, `Set` and `Dictionary`.
That is a Tier 2 substitution — it replaces classes the whole 1983 library stands on — and
it is where the two systems start to fork in earnest rather than coexist.

### G — Kernel protocol and the first ratchet turns *(done, less the Pharo corpus)*

Four new packages in `lib/`: `Kernel-Protocol`, `Collections-Protocol`, `Streams-Protocol`,
`Strings-Protocol`. Roughly 120 methods, all extensions — `sources/` is untouched, as always.

`new` → `initialize` — **done, and the rule is about the chain, not the class.** When a class
a *package format* defined has `initialize` reachable in its loaded superclass chain and
**nothing between it and `Behavior` defines a class-side `new`**, the loader compiles
`^super new initialize` into it — the same 1983 idiom the ~34 classes that want
initialization already write by hand.

The chain part is load-bearing. Give the method to both a class and its subclass and the
subclass's `initialize` runs **twice**: the subclass's `super new` finds the superclass's
`new`, which sends `initialize`, which dispatches back down. That is precisely the
double-initialization a global `Behavior>>new` change would have caused, arrived at from the
other direction. It runs after the compile pass (until then there is no way to know what a
class says for itself) and after trait flattening (a trait can be where `initialize` comes
from), and every class it touches is named in one line of output.

**Three gaps in the existing system surfaced by writing library code against it**, each of
which would have bitten the first person to port anything:

- **`BlockContext` has no `numArgs`.** The field is there — `nargs`, in the 1983 class
  definition — but Xerox gave it no accessor, because the only thing that ever needed it was
  the interpreter, which reads the field directly. `BlockClosure` answers `numArgs`, so
  every piece of protocol written against "a block" broke the moment it met a Blue Book one.
- **`on:do:`, `ensure:` and `ifCurtailed:` existed only on `BlockClosure`.** So the exception
  system was reachable only from code compiled in the closure dialect: the 4,500 methods of
  the 1983 library could *signal* an `Error` — `Object>>error:` does, since Phase E — and
  could not catch one. The fix is a copy, word for word, because nothing in those three
  methods is about closures: the mechanism is a walk up the sender chain looking for a frame
  whose method declares primitive 199 or 198, and a frame is a frame whichever kind of block
  made it.
- **`BlockClosure` could not answer `fixTemps`,** which `SortedCollection>>sortBlock:` sends —
  so every `asSortedCollection:` in the image failed the moment its argument was a closure.
  For a closure the answer is the receiver: it copied its values when it was made, which is
  the whole difference between the two kinds of block.

**And one real compiler bug**, found the same way — by writing `| ch |` inside a `whileTrue:`:

> **Temporaries declared inside an *inlined* block did not parse at all.** They have nowhere
> of their own to live (the point of inlining is that there is no frame), so they are hoisted
> into the enclosing method's frame, which is what every Smalltalk that inlines these does.
>
> The subtle half is that hoisting must keep the **lexical extent**, and getting that wrong
> is silent. Two sibling inlined blocks each declaring `t` put two declarations named `t` in
> one scope; searching the declaration array backwards, **pass zero finds the first and pass
> one finds the second** — so everything is *computed* about one declaration and *emitted*
> about the other. If a real closure inside the first block captures `t`, pass zero makes the
> first `t` remote and pass one emits a plain frame access to the second: a wrong answer with
> nothing to see. A visibility cursor that advances on every declaration in **both** passes,
> and is saved and restored around an inlined block, makes the two passes agree and gives
> correct shadowing for free — `x ifTrue: [| t | t := 1. y ifTrue: [| t | t := 2]. ^t]`
> answers 1.

trace2 and trace3 stayed byte-identical through the compiler change, which is the only
evidence that would have been worth anything.

**SUnit — done, written here rather than imported**, since Pharo's is not vendored and SUnit
is small enough that writing it is cheaper than the provenance decision. `TestCase`,
`TestSuite`, `TestResult`, `TestFailure` in `lib/SUnit/`, with `lib/SUnit-Tests/` testing
them — including a fixture whose tests **fail and blow up on purpose**, because a runner that
quietly reports every failure as a pass is worse than no runner, and nothing but a deliberate
failure catches that. `st2026 -bootstrap … -tests` runs every test in the image and exits
non-zero if any did not pass, which is what makes the ratchet a number a build script can
read.

The distinction SUnit rests on is between a **failure** — the test worked and the answer was
no — and an **error** — something nobody predicted broke. `TestFailure` is a subclass of
`Error`, so telling them apart depends entirely on the order the two handlers are nested in
`TestResult>>runCase:`; get it backwards and every failure is reported as an error, silently.

**Writing it found two more things**, and the first is serious:

- **`ensure:` did not run when an exception unwound past it.** `Exception>>return:` jumped
  straight to the handler's frame and discarded everything in between without looking at it,
  so `[[Error signal] ensure: [flag := true]] on: Error do: […]` answered the handler's value
  and never set the flag. A file left open, a lock left held, and nothing to say so — the
  exact failure mode `ensure:` exists to prevent, arriving through the one path nobody had
  tested. `ensure:` on a *normal* return worked, and so did the non-local-return path through
  `aboutToReturn:through:`, which is why it survived Phase E. The unwind walk now runs before
  the jump in `return:`, `retry` and `retryUsing:`, and `runUnwindBlock` disarms itself so a
  frame that more than one path passes through still runs its block exactly once.
  SUnit found it as *"tearDown did not run after a failing test"*.
- **The bootstrap never filled any class's `subclasses`.** `Behavior` has four instance
  variables — `superclass methodDict format subclasses` — and only three were being written,
  so `Object subclasses` answered an empty `Set` for every class in the image, and with it
  `allSubclasses`, `withAllSubclasses`, and everything that walks *down* the hierarchy rather
  than up. It answered **empty rather than failing**, which is why nothing had noticed: the
  same shape as the method dictionaries that were filled where the image does not look. It is
  wired now by sending `addSubclass:` rather than building `Set`s in C — Behavior's own method
  makes the Set, checks the relationship and hashes the entry the way the image hashes it,
  three things that would each have been a place to get it subtly wrong.

Then the ratchet proper: STON, Announcements, Zinc-Character-Encoding, and the Tier 1 kernel
packages — all of which wait on the same provenance decision Phase F's second gate does.

**Gate:** *half met, and the same half as Phase F.* SUnit's own suite passes — 12 tests, and
the whole image's suite is one command. The corpus of ~500 Pharo one-liners, extracted
mechanically from Pharo's own `>>>` doctest comments, **cannot be built until Pharo source is
vendored**; it remains the right oracle and the extractor is a small job the day it lands.
What stands in for it now is the C suite, which grew from 439 checks to 516 over this phase,
most of them one modern expression each.

### H — M:N scheduling and atomic semaphores *(H1 the race, H2 per-worker state, H3 the ready lists — done)*

**The race is closed.** It had been in `st_sched.c` since the file was written, and it is
Chapter 29's own algorithm — correct on one thread and wrong on several, in the quietest
possible way:

> `wait` reads `excessSignals`, sees zero, and **then** queues the process.
> `signal` finds the list empty, and so spends the signal as an excess.

A signal landing between the read and the queueing finds the list still empty, increments
`excessSignals`, and goes; the waiter then queues behind a signal already spent, and waits
for ever — holding whatever it was waiting to be handed. Two threads signalling likewise
lose increments to each other, because a read-modify-write is not one step. Nothing
crashes. A count is simply lower than it should be.

The test and the act are now **one critical section**, under a lock chosen by the
semaphore's identity hash — sixty-four stripes, so unrelated semaphores almost never
contend, no object gets wider and no header changes. The hash is already stable across a
collection and across a snapshot, which is what makes it usable as a key at all.

**The rule, written down once rather than rediscovered at each lock: never poll a safepoint
while holding a stripe lock.** A worker parked at a safepoint holding one would stop the
collector dead — the collector waits for the worker, the worker waits for the collector.
Same hazard `om_mt.c` already solved by dropping `table_lock` before it collects. So
everything under a stripe lock is field reads and writes on objects that already exist: no
allocation, no send, no poll. Waking a process and suspending one both happen *outside* the
lock, and the debug build counts held stripes so the rule can be asserted.

`tests/unit/test_parallel_processes.c` checks it by arithmetic rather than by hoping a
sanitizer noticed: 31 threads × 20,000 operations, and the totals have exactly one right
answer. **With the lock removed it fails 16 of 35 checks; with it, none** — which is the
only evidence a concurrency test is worth anything.

**H2: the scheduler's state, split three ways.** The plan called for exactly this and
the split held up:

- `new_process` and `new_process_waiting` **replicate** — one nomination per worker.
- `async_queue` **reorganizes** into a mutex-guarded queue drained into a local copy,
  so signalling happens outside the lock. Thread 0, which pumps the window system,
  holds it only for a memcpy of at most 64 words and no other lock.
- `input_semaphore` **stays global**, as one keyboard is one keyboard.

They live in `st_interp`, the per-thread interpreter struct, rather than in
`st_worker` — because that struct is already registered in a table the collector
walks, so a process held only by a nomination cannot be freed. That comes for free
rather than by remembering to add another root, and remembering is what fails.

`SCHED_active_process()` answers **this worker's** process, falling back to
`Processor`'s instance variable. The variable stays because a snapshot carries it and
a freshly loaded image has nothing else to say; it is no longer the authority, because
one field cannot answer a question with a different answer per thread.

**The primitive block had to be chosen twice.** The plan reserved 240–245. Pharo turns
out to use **240** and **242** for its clocks, **249** for a bulk `become:` and **254**
for VM parameters — so ported source names four of them and this system may not. The
header gives the primitive index eight bits, so there is nowhere else to go: every
number this VM will ever have is below 256. What is left is 241, 243, 244, 245, 252,
253, 255, and the four now in use are:

| | |
|---|---|
| **241** | `Processor activeProcess` — this worker's |
| **243** | `Processor activeWorkerIndex` |
| **244** | `Processor workerCount` |
| **245** | `Object compareAndSwapSlot:from:to:` |

`compareAndSwapSlot:from:to:` answers **whether the swap happened**, not the old value:
that is what every caller tests, and it leaves no room to forget the comparison. It
counts the new value up *before* the attempt and releases it again on failure — the
other order leaves a window in which the slot refers to an object whose count does not
know about it, and a collection landing there frees a live object. It exists in both
memories, trivially in the Blue Book one, so Smalltalk written against it loads in both
builds.

**H3: the ready lists are serialized, not split — and the plan was wrong about this.**

The plan called for per-worker ready `LinkedList`s per priority. Reading the 1983 source
talked me out of it: `quiescentProcessLists` is **not the VM's private data**.
`ProcessorScheduler>>remove:ifAbsent:` and `>>suspendFirstAt:ifNone:` walk it from
*Smalltalk*. Split the lists per worker and those two methods look in an array that no
longer holds the processes, and answer "not waiting" for a process that is — silently,
and only when more than one worker is running.

So the lists stay where the image can see them, and the VM's operations on them are
serialized under one lock. **The plan's own argument says the cost is affordable**: a green
process switch happens at a semaphore wait or a yield, not per bytecode, so this lock is
taken thousands of times a second rather than millions. Finding the highest non-empty list
and taking from it is now one step — two workers that both look, both see the same process
at the head, and both take it would run one process on two native threads through one
context.

The test drains 800 ready processes from 31 workers. **Unlocked it drains 286 to 412 of
them** — links lost between the look and the take — and never the same one twice, which is
worth knowing: the failure mode here is *losing* processes, not duplicating them, and a
process lost off a ready list is one that never runs again.

Recording that as a measured decision rather than a plan followed is the point: **the plan
said split, the source said don't.**

**H4: and then the prerequisite was built.** Those two methods now ask the VM —
primitives 252 and 253, under the same ready lock every other list operation takes. That
closes the hole (Smalltalk was walking the chain field by field with no lock while another
worker walked the same chain) *and* it removes the obstacle: while `remove:ifAbsent:` read
`quiescentProcessLists` directly, the ready processes had to be in that one array. They no
longer do.

Removing from the **middle** of a list is new — 1983 only ever took from the head, which is
why `removeFirstLink` was all there was — and it follows the same reference-counting
discipline for the same reason: the link is counted up and its own pointers cleared before
the list lets go, because the list may hold the only reference and a store into a body that
has just been released lands in freed memory.

`remove:ifAbsent:` still considers only the ready list at the process's own priority, as the
1983 method did. A process waiting on a **semaphore** is not waiting for the processor, and
quietly taking it off that list would lose the signal it is waiting for.

So per-worker queues and work stealing are now unblocked rather than merely wanted. What
remains is to do them, and to justify them with a benchmark first — which is Phase K's job,
not something to assume here.

Still to do in this phase:

Per-worker state in `struct st_worker` (`worker.h:57-75`): `active_process`, ready
`LinkedList`s per priority — the **existing Blue Book objects**, so the root walk and
`Processor` reflection work for free and `SCHED_add_last_link`/`remove_first_link`'s
hard-won reference-counting discipline (`st_sched.c:97-135`) is reused rather than rewritten.

The three C statics in `st_sched.c:24-29` split three ways: `new_process`/
`new_process_waiting` **replicate** into `st_worker`; `async_queue` **reorganizes** into a
mutex-guarded MPSC queue so thread 0 never blocks; `input_semaphore` stays global.

`Processor activeProcess` becomes primitive 240 answering the calling worker's process,
with the instance variable kept as the fallback a snapshot carries. Reserve primitives
**240–255** for Smalltalk-2026 parallel operations and document the table in
`CONCURRENCY.md`: 240 `activeProcess`, 241 `activeWorkerIndex`, 242 `workerCount`,
243 `forkParallel:`, 244 `pinToWorker:`, 245 `compareAndSwapSlot:from:to:`.

Work stealing — **which now waits on the per-worker queues above, and on the two Smalltalk
methods that read the ready lists directly**: own queue first, then a random victim's *tail*
under its lock, then park on a pool-wide idle condvar — spinning 31 cores on an idle desktop is unacceptable. Green
processes here are coarse, so a per-worker mutex is not the bottleneck; record Chase-Lev
deques as a later optimization to be justified by measurement, not adopted on reputation.

Atomic `Semaphore`: keep primitives **85/86** so the image source does not change, and guard
them with **stripe locks keyed on `OM_identity_hash`** (64 stripes) — no object gets wider,
no header format changes, and the hash is already stable across collection and snapshot.
The bug being closed: `SCHED_primitive_wait` (`st_sched.c:388-409`) tests `excessSignals`,
*then* adds to the list; a `signal` landing between spends itself on an empty list and the
waiter queues forever.

**Rule, written down once rather than rediscovered per lock: never poll a safepoint holding
a stripe lock.** Same class of hazard `om_mt.c` already solved by dropping `table_lock`
before collecting. Assert it in debug builds.

**Gate:** `test_parallel_processes` — N workers, 10N green processes, every process
completes and every semaphore handshake is accounted for, one hour TSAN-clean;
`Processor activeProcess` differs per worker.

### I — The concurrency classes
`Mutex`, `Monitor`, `SharedQueue`, `Promise`, `Processor>>forkParallel:` in
`lib/Concurrency/`, over primitives 85/86/240/243/245. **Every one needs `ensure:`**, which
is why E precedes this — building them first produces classes that leak locks on any
non-local exit. `Mutex` carries an `owner` slot so re-entry is *detected* rather than
deadlocking. `SharedQueue` is reimplemented over `Monitor`. `Promise` gets `signalError:`
from the start, so a failed producer does not hang every consumer forever.

**Gate:** 8 producers / 8 consumers move 10⁷ items through a `SharedQueue` with none lost or
duplicated; a `Mutex`-guarded counter equals exactly the number of increments.

### J — The multi-threaded desktop
Thread 0 pumps SDL and nothing else; workers run Smalltalk. Three things must be designed,
not discovered:

- **The display.** *Reorganize, don't serialize*: confine all `Display`-destined drawing to
  one designated UI worker (`pinned_only`), never a steal target. This also solves the next one.
- **`Sensor` / `Controller>>controlLoop`.** Pin the UI process to the UI worker (primitive 244).
- **Shutdown is a bug-in-waiting today.** `st_vm.running` is inside `_Thread_local st_interp`,
  so primitive 113 (`prim.c:1213-1215`) stops exactly one worker. Add a global
  `st_atomic_int st_shutdown_requested` polled beside `WORKER_poll()` at `interp.c:895`.

**Gate:** the desktop runs on N workers; a Browser is usable; a `forkParallel:`-ed
computation visibly runs while the UI stays responsive; 30 minutes of scripted input under
TSAN, clean.

### K — The scaling benchmark *(gate met; what it took, and what it cost to find out)*

**Met, with margin.** On eight physical performance cores:

| kernel | 8 workers | speedup | asked |
|---|---|---|---|
| `arithmetic` | 19.5 ms | 7.8× | the canary |
| `mandelbrot` | 46.8 ms | 7.7× | 4.0× |
| `intervals` | 27.7 ms | 4.2× | 3.0× |
| `collections` | 32.3 ms | 6.1× | reported, not gated |

All clean under `make OM=mt TSAN=1`, baselines checked in, and a run regressing more than
15% fails the build. `intervals` was 40.6 ms and 2.91× — under the line — until reference
counts moved out of the object headers.

Three things had to be true before any of that meant anything, and only one of them was
anticipated here.

**The gate had been silently off.** `make bench` declared every run on this machine
inconclusive and the canary was right to: eight workers means eight *cores*, and the first
eight logical CPUs of a hyperthreaded machine are **four** physical cores. `arithmetic` —
which allocates nothing and shares nothing — read 5.2× instead of 7.9×, so every number
under it was discarded. The benchmark now pins itself to one thread per physical core, and
only cores of the fastest kind: this is a hybrid part with eight P-cores at 5.7–6.0 GHz and
sixteen E-cores at 4.4, and a speedup is a ratio against one worker, which runs on a P-core.
`ST_cpu_count` also answers what the process is *allowed* to run on rather than what the
machine has, which is what `taskset`, a container cpuset and this benchmark all need.

**A speedup gate punishes a faster serial case**, so the ratchet is on *time* at eight
workers and the Phase 7 speedups are reported beside it. That was learnt the first time
hashing the method lookup improved the serial case and the ratio fell.

**Contention is not where it looks.** `perf c2c` names the hottest shared line exactly, and
in `intervals` it is one object header's reference count carrying 75% of all HITM. Four
attempts to act on that:

| | |
|---|---|
| Grow magazine entries to dodge the object table's lock | 51 → 108 ms. Moving a body costs more than an uncontended mutex |
| Defer decrements into per-worker tables | contention 75% → 21%, time unchanged: the gain was a 20% slower serial case |
| Skip counting CompiledMethods entirely | one wall-clock run said 7.1×; four cycle counts said 8–12% *slower* |
| **Move every count out of the object into an array beside the table** | **a fifth of the cycles at eight workers, 6% at one** |

The first three treated the *atomic* as the cost. It is not: the count shares a cache line
with fields every worker reads — a method's literal frame is read on every activation while
its count is written on every activation — so counting invalidates the line the interpreter
is reading, and the reading is what stalls. The measurement that showed it was padding the
header until the body started on a fresh line: 7% at eight workers and **nothing** at one.
A change that helps only when there are several workers is sharing, and that is the question
to ask of any of these.

Measure by **cycles**, not seconds, when the machine has other tenants, and alternate the two
binaries rather than trusting one reading. A single wall-clock run sent me to commit a change
that four controlled cycle counts then reversed.

*Original plan below.*

`doc/PLAN.md:335`'s Phase 7 exit criterion, never met. `bench/parallel/` driven by
`tests/bench/bench_parallel.c`, inheriting `test_parallel_mvc.c`'s discipline: every worker
computes something only it can check, so a fault arrives as a wrong answer rather than a
hope that a sanitizer noticed. `WORKER_start(n, ...)` already takes an explicit count, so
sweep 1, 2, 4, 8, 16, N.

Three kernels, because they measure different things: **Mandelbrot** (the ceiling — heavy
arithmetic, little allocation; also the direct comparison to RSqueak's STM attempt, which
*lost* to single-threaded on exactly this); **disjoint intervals** (pure interpretation, one
context per activation — measures `table_lock` contention); **collection churn** (heavy
allocation and collection — **this is the one that will not scale at first**, and its number
is the honest headline).

Instrument total safepoint pause in `WORKER_request_safepoint`/`release` — without it a
scaling failure cannot be attributed and you will guess.

**Gate, stated so it can fail:** on ≥ 8 physical cores, `mandelbrot` ≥ **4.0×** at 8 workers
versus 1 with identical answers; `intervals` ≥ **3.0×**; `collections` reported, not gated,
until TLABs land. All three clean under `make OM=mt TSAN=1`. Baseline checked in; a later
run regressing > 15% fails the build.

### L — The parallel-safety audit, as continuous practice
Pallas & Ungar's *serialize / replicate / reorganize*, plus the two buckets that keep the
audit finite: **immutable** (written once at build) and **thread-confined** (only ever
touched by one worker). If everything lands in *serialize*, the audit has failed and the
system will not scale.

Build **`st2026 -audit <Class|Package>`**: walk method dictionaries, decode bytecodes, report
every literal-variable store with its class and selector. The compiler already knows these
exactly — a store to a global or class variable is bytecode 129/130 with a
`storeLiteralVariable` descriptor. That converts "grep and hope" into a complete list;
`survey.c` and `-disasm` already establish the pattern. Record each decision as a pragma
(`<shared: #serialize>`) so it lives next to the code, and keep the ledger in
`doc/CONCURRENCY.md`, the section "The audit, and what it found". TSAN is
necessary and **not sufficient** — it reports only races that actually executed.

The named hazards and their decisions:

| Structure | Decision |
|---|---|
| **Symbol interning** (`Symbol.stClass:52-63`) | *Serialize* — the `hasInterned:` check and the insert must be **one** critical section; splitting them is the whole bug. One `Mutex` covering both the image's `USTable` and the C-side `symbols[]`. Later *reorganize* into a primitive over a CAS table |
| **`SystemDictionary` globals** | *Serialize writes, free reads.* A compiled method holds the `Association`, not the dictionary, and an Association's identity never changes — so reading an existing global needs no lock at all |
| **`methodDict` during live recompile** | *Reorganize* — **method dictionaries become immutable once published**; every change publishes a new one by a single atomic store. `compile_into` already does this by accident on its overflow path (`bootstrap.c:1330-1343`). Removes the hazard rather than locking it |
| **A future method cache** | Per-worker, with a global epoch bumped on publish. There is none today (primitive 89 is a no-op) — designing it now costs nothing, retrofitting costs a week of confusing bugs |
| **`Transcript`** | *Replicate* a per-worker buffer, *serialize* the flush at `cr`/`endEntry`. Removes contention **and** makes lines whole |
| **`Delay`** | *Reorganize* into a dedicated VM timer thread over `ST_monotonic_ns`. Serializing does not fix the second problem: with every worker parked on the idle condvar, nothing polls for expiry |
| **Lazy class-variable init** | *Forbidden.* `^Default ifNil: [Default := ...]` is check-then-act; two workers each build one. Initialize eagerly at build, which the bootstrap already does. `-audit` flags any class-variable store guarded by an `isNil` test on the same variable |
| **`SourceFiles`** (`bootstrap.c:2537-2580`) | *Reorganize.* One `ReadWriteStream` shared by every `getSource` — two workers browsing get each other's text. **The sharpest one on the list, because it produces wrong source rather than a crash**, in the Browser that Phase 8 declared working |
| **`Object>>dependents`** | *Serialize*, or replace with `Announcer` |
| **`ScheduledControllers`** | *Thread-confine* to the UI worker — one decision covering many structures |

### M — The ratchet continues
Tier 2 then Tier 3 kernel classes. Each turn: load Pharo's version, run its SUnit suite,
add its audit rows, record local edits in `PROVENANCE.md`. This is where the fork becomes
real and visible.

**This phase does not end.** Treat it as ongoing work and do not let the plan pretend
otherwise. Its progress metric is the ratchet count.

---

## Verification

Every phase, before it is called done:

```bash
make clean && make OM=bb && make OM=bb test        # trace2/trace3 oracle
make clean && make OM=mt && make OM=mt test        # the real system
make clean && make OM=mt ASAN=1 test
make clean && make OM=mt TSAN=1 test
./st2026 -bootstrap -manifest sources/MANIFEST -o st2026.image && ./st2026 -run st2026.image
```

Specific oracles, in decreasing order of how much they are worth:

1. **`trace2` byte-for-byte** — 611 lines. Xerox's own execution trace, and the only
   oracle here that somebody else wrote. No longer *never negotiable* — Smalltalk-80 is
   not a goal — but it is retired **when Pharo's SUnit suites replace it**, so that the
   project is never without an external check, rather than on the day it becomes
   inconvenient.
2. **`bluebook.profile` byte-identical image** — proves the loader refactor changed nothing.
3. **Tonel vs chunk produce identical method dictionaries** — `census.c` gives this free.
4. **`test_self_hosting`** — compares the C compiler against the image's own 1983 compiler.
   Any unconditional change to block emission fails here loudly.
5. **Pharo's `>>>` doctests**, extracted mechanically — a free oracle for the library port.
6. **Ported SUnit suites** — the ratchet's per-class gate.
7. **TSAN**, on every parallel test, understood as necessary and not sufficient.

New test files: `test_tonel.c`, `test_closures.c`, `test_exceptions.c`,
`test_parallel_processes.c`, `test_parallel_lib.c`, `bench/bench_parallel.c`.

---

## Honest sizing

Bottom-up, for a single developer: A 3wk · B 1wk · C 5wk · D 6wk · E 7wk · F 16wk ·
G 8wk · H 9wk · I 4wk · J 5wk · K 3wk · L continuous · M unbounded.

That is ~67 weeks of *scheduled* work before L and M, and it contains no time for the thing
that turns out to be wrong, no rework of a decision that does not survive contact, and no
reading. Projects of this shape run 1.7–2.5× their bottom-up estimate.

> **Phases A–K: 2–3 years full-time, or 4–6 at a serious part-time pace.
> Phases L and M do not finish; they are how the system is maintained.**

The three items most likely to break that estimate, named: **(E) `ensure:` ordering during
a non-local return**, the classic place a Smalltalk exception implementation sits 90% done
for months; **(F) the Pharo object model**, which is a research-shaped phase wearing an
engineering phase's clothes; and **(L) the audit**, unbounded in principle and bounded in
practice only by choosing to stop — audit `lib/` and `pharo/` completely, audit `sources/`
only for what the loaded profile actually executes under threads.

### Where the work banks value

This matters more than the schedule, because the real risk in a multi-year solo project is
stranding.

- **After C** — the loader exists, the 1983 system is untouched and still works, every
  future library change is cheap. Pure option value.
- **After E** — **the system has exceptions.** The difference between a museum piece and
  something you can write a program in. The strongest early stopping point.
- **After G** — Pharo-flavoured code runs. A small modern Smalltalk with a 1983 UI.
  Publishable as such.
- **After J** — it is a thing you can show someone in thirty seconds.
- **After K** — **the thesis is demonstrated and measured**: a Smalltalk that scales across
  cores, with numbers, against a literature that reports STM *losing*. The strongest
  stopping point for the concurrency half, worth reaching even if M never advances. This is
  also the paper.

---

## Critical files

| File | What changes |
|---|---|
| `src/compiler/lexer.c` | `{`/`}`/`#[` tokens (303-496); delete the `<primitive:` special case (462-492); minus-sign predecessor list (516-528) |
| `src/compiler/compiler.c` | Two-pass analysis; block emission (734-836); `resolve` (469-531); `mark`/`rewind_to` (859-881); `max_stack_depth` (1477-1547); pragma loop (1633-1637); frame sizing (1651-1661) |
| `src/compiler/tonel.c` | **New**, ~800 lines: bracket scanner with Tonel's exact escape set, STON subset, sink producer |
| `src/compiler/source.h` | **New**: the sink interface both readers feed |
| `src/interp/interp.c` | Closure bytecodes in the dispatch switch (905-1132); `ST_activate_closure` beside `ST_activate_block` (528-548); `return_value` (598-606) — **not `do_return`**; `provide_roots` (288-311); shutdown flag at the poll site (895) |
| `src/interp/prim.c` | Primitive 82; closure primitives 201-206, 221-222; parallel primitives 240-245; the per-thread quit bug (1213-1215) |
| `src/om/om.h`, `image_mt.c` | New VM-state slots; `IMAGE_VERSION` 2→3 (`image_mt.c:32`) |
| `src/om/om_mt.c` | Weak references and ephemerons in the collector |
| `src/boot/bootstrap.c` | Sink refactor of `read_source` (1380-1438); string arena and capacity limits (23-25, 90, 93, 489); per-package source files (1355) |
| `src/sched/st_sched.c` | Statics (24-29) become per-worker; stripe-locked semaphores (375-409) |
| `src/sched/worker.c`, `worker.h` | Per-worker ready queues, stealing, idle parking, pinning |
| `src/main.c` | `do_run` (267-350) becomes the thread-0 pump; `-audit` |
| `doc/` | `CONCURRENCY.md` (the contract, the thread map, and the audit ledger: its section "The audit, and what it found"), `MultiThreading.md` (status), `LICENSING.md` (Pharo MIT + Apache parts) |
