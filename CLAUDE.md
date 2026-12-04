# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A Smalltalk-80 virtual machine in C11 that runs Smalltalk bytecodes on every
core at once, validated byte-for-byte against Xerox's 1983 execution traces.
Dependencies: SDL3 (window), and optionally ODBC (database) and OpenSSL
(https client). The binary is `st2026`.

## Commands

```sh
make                 # build ./st2026 (a copy of build/mt/st2026)
make test            # unit-test + suite-test + snapshot-test
make unit-test       # the C suites in tests/unit/
make suite-test      # each profile's SUnit suites, held to tests/profiles.expected
make OM=bb           # the Blue Book object memory; must still build
make OM=bb test      # ... and pass (trace checks need the untracked oracle/)
make deps            # what this machine has and lacks
make help            # every target and variable
cd manual && make verify   # run every example in the manual; NOT part of make test
```

Variables: `OM=mt|bb`, `HEADLESS=1`, `NODB=1`, `NOTLS=1`, `TSAN=1`, `ASAN=1`.
Each combination builds in its own `build/<variant>/` directory, because a
flag that changes compiled code must never link against another variant's
objects. A new such flag has to be added to `BUILD_VARIANT` in the Makefile.

One C suite (plain `make` does not relink test binaries, so name the target):

```sh
make build/mt/tests/test_parallel_json   # build/<variant>/tests/<name of a tests/unit/*.c>
ST2026_BIN=build/mt/st2026 ST_TEST_DIR=build/mt/tests build/mt/tests/test_parallel_json
```

test_image takes tens of minutes whole; `ST_TEST_ONLY` runs only its tests
whose function names contain one of the comma-separated words (seconds, and
it says the run was partial; see `tests/st_test.h`):

```sh
ST_TEST_ONLY=bugs11_kerna,test_bugs10_side41 ST2026_BIN=build/mt/st2026 \
    ST_TEST_DIR=build/mt/tests build/mt/tests/test_image
```

One SUnit class, or all of them, with no window:

```sh
./st2026 -bootstrap -profile profiles/st2026.profile -eval 'JSONObjectTest suite run'
./st2026 -bootstrap -profile profiles/st2026.profile -tests
./st2026 -bootstrap -profile profiles/st2026.profile -doctests path/to/File.class.st
```

Build an image and run it:

```sh
./st2026 -bootstrap -profile profiles/st2026.profile -o st2026.image
./st2026 -run st2026.image            # the desktop
./st2026 -serve image [-workers n] [args...]   # worker pool, no window
```

`./st2026 -help` lists the rest (`-disasm`, `-inspect`, `-syntax`, `-trace2`,
`-inject`, `-screenshot`, and the `ST_*` environment variables).

`-eval` text is compiled as a method body: temporaries and several statements
work, and an unhandled Error exits 1. Globals created at run time are not
visible to it.

Sanitizer runs (`make TSAN=1 unit-test`, `make ASAN=1`) are gates but take
hours; do not start one without asking.

## Architecture

**One interpreter, two object memories.** `src/om/om.h` defines the
object-memory operations as macros and exactly one implementation is compiled
in. `om_bb.c` is Blue Book chapter 30 verbatim (16-bit oops, reference
counting); it exists only so the same interpreter can load the 1983 Xerox
image and reproduce its traces (`tests/unit/test_trace.c`), and it cannot
bootstrap an image. `om_mt.c` is the real system: a 64-bit object table,
tagged SmallIntegers, per-worker allocation, a marking collector at a
safepoint. A change to `src/interp/` has to hold under both.

**The image is built from source, not shipped.** `-bootstrap` (`src/boot/`)
compiles Smalltalk source with the C compiler in `src/compiler/` (which also
reads chunk and Tonel formats) into a fresh image. A *profile*
(`profiles/*.profile`) names the packages that compose it; `#requires` chains
them: `bluebook` ← `st2026` ← `pharo-*`. Use a profile, not
`-manifest sources/MANIFEST`, which gives 1983 with no closures or exceptions.
There are two compilers — the C one at bootstrap and the image's own
(`sources/System-Compiler` plus `lib/Compiler-Fixes`) at run time — and they
must accept the same language.

**Where Smalltalk code lives.**
- `sources/` — the 1983 class library, vendored. Never edited for behaviour;
  every divergence is a new file elsewhere.
- `lib/` — ours, in Tonel format (`Foo.class.st`, `Foo.extension.st`,
  `package.st`), one directory per package, tests in a sibling `*-Tests`
  package. `*-Live-Tests` need a database, the internet or API keys and
  belong to their own profiles (`database-live`, `internet-live`,
  `llm-live`), outside the ratchet.
- `pharo/` — imported Pharo packages, each with a `PROVENANCE.md` recording
  the upstream commit and every local edit.
- `demo/` — the Kiss demo application: Tonel services under `demo/backend`,
  the copied front end, `server.json`.

**Threads.** Thread 0 owns SDL and is the only one that reads events or
presents pixels; under `-run` it also runs the desktop's interpreter in
slices. Under `-serve`, threads 1..N are Smalltalk workers. One VM thread
polls every armed socket and signals a Semaphore, so no worker blocks on I/O;
blocking ODBC calls park the worker so a safepoint is not held up
(`src/sched/`, `src/net/`, `src/db/`).

**The semantic break.** Smalltalk-80 guarantees a process is never preempted
by another of the same priority, and the 1983 library leans on that as a
lock. Here it is false. Every class must be safe on real workers: class
variables and globals mutated at run time need a `Mutex` or a redesign.
`doc/CONCURRENCY.md` is normative — read it before writing Smalltalk or
scheduler code. The `tests/unit/test_parallel_*.c` suites are the gates.

## Conventions that are not obvious

**Ratchets fail in both directions.** `tests/profiles.expected` and the
`#define`s in `tests/unit/test_image.c` (`LIB_CLASSES`, `LIB_METHODS`,
`LIB_CATEGORIES`, and more) fail when a number rises as well as when it
falls. Adding a test, method, class or package means updating them in the
same change — every row of `profiles.expected`, since every profile inherits
`st2026` — with a comment there saying what moved it.

**A test that cannot pass is recorded failing, not dropped**, with its
reason in the profile beside it.

**Comments explain why, at length**, and name the fault that forced the
decision. Match the register of the surrounding code; source comments may
tell history. The manual (`manual/`, LaTeX) is the opposite: present tense
only, never how things used to be, and listings at most 92 columns.

**Optional dependencies are absent, not compiled out.** A build without ODBC
or OpenSSL keeps every class and method; `Odbc isAvailable` or
`Socket isTlsAvailable` answers false and the attempt raises with a sentence.

**Never committed:** `oracle/` (the Xerox image and traces carry no licence
grant; suites skip without it), screenshots of that image, and built images.
See `doc/LICENSING.md`.

**Other platforms:** `Makefile.msvc` and `Windows.md`; `macOS.md`. Shell
helpers go through `tools/timeout.sh`, not `timeout(1)`, which stock macOS
lacks.

## Further reading

`README.md` indexes `doc/` — one design document per subsystem (CONCURRENCY,
MultiThreading, SCALING, Display, LanguageExtensions, DATABASE, JSON, NETWORK,
REST-SERVER, HTTP-CLIENT, LLM, PHARO-INTAKE).
