# Building on Windows

`nmake /f Makefile.msvc` is the native build. It wants Visual Studio 2022
version 17.8 or later, an SDL3 development package, and nothing else — no
Python, no pkg-config, no vendored dependency to fetch. The font is
rasterised into `src/gfx/font_face.c` and checked in; the class library is
plain text in `sources/`, `lib/` and `pharo/`.

**Read this first.** This built, linked, ran, bootstrapped an image and
opened its desktop on Windows, all of it confirmed on a real MSVC, and the
Windows binary distribution is made there by `nmake /f Makefile.msvc dist`
— a build that links ODBC and OpenSSL and bootstraps the distribution's
image with the binary it has just built. What remains untested is
narrower than it was and named exactly in the last section — chiefly
`nmake test`, the server listening for clients, and the Win32 half of the
file primitives under sustained use.

## The short version

In an **x64 Native Tools Command Prompt for VS 2022**:

```bat
cd \path\to\Smalltalk-2026
nmake /f Makefile.msvc SDL3=C:\SDL3-3.2.20
copy C:\SDL3-3.2.20\lib\x64\SDL3.dll .
st2026.exe -bootstrap -profile profiles/st2026.profile -o st2026.image
st2026.exe -run st2026.image
```

Backslashes work too — `profiles\st2026.profile` is the same thing.

## 1. The compiler

Install **Visual Studio 2022 17.8 or later** with the *Desktop development
with C++* workload, or the smaller *Build Tools for Visual Studio 2022* if
you want no IDE. Both give you `cl`, `nmake` and the Developer Command
Prompts.

17.8 is a floor, not a preference. C11 atomics arrived in 17.5 and the rest
of the C11 support this code leans on settled in 17.8. `src/port/st_atomic.h`
includes `<stdatomic.h>` directly and `_Atomic int64_t` appears in it, so
there is no path through this build that avoids the question.

Newer is fine and does not change the flag below: this has been run
against MSVC 14.50 under Visual Studio 18, which still keeps C11 atomics
behind `/experimental:c11atomics`.

**Use the x64 prompt.** The Start menu offers several; the one you want is
*x64 Native Tools Command Prompt for VS 2022*. The plain *Developer Command
Prompt* targets x86, and since the build links `lib\x64\SDL3.lib` the link
ends in

```
LNK1112: module machine type 'x64' conflicts with target machine type 'x86'
```

which names the symptom and not the wrong shortcut that caused it.

**`/experimental:c11atomics`.** `cl` still keeps C11 atomics behind that
flag, which is not what "MSVC has supported C11 atomics since 17.5" leads
anyone to expect. Without it the build stops on the first file that
includes `st_atomic.h`:

```
vcruntime_c11_stdatomic.h(12): fatal error C1189: #error:
    "C atomic support is not enabled"
```

`Makefile.msvc` sets it for `cl` and not for anything else. If `cl` ever
answers `D9002: ignoring unknown option` for it and then fails the same
way, the flag has been renamed and this is the line to change.

**clang-cl** works and is what most portable C projects reach for on Windows,
since it brings the full GCC and Clang atomics with it. It ships inside the
same Visual Studio installer under *C++ Clang tools for Windows*:

```bat
nmake /f Makefile.msvc CC=clang-cl SDL3=C:\SDL3-3.2.20
```

Any `CC` other than `cl` drops `/experimental:c11atomics`, which clang-cl
rejects.

## 2. SDL3

st2026 draws its display through SDL3 and needs the development package —
headers and an import library, not just the runtime DLL.

Take **`SDL3-devel-<version>-VC.zip`** from
<https://github.com/libsdl-org/SDL/releases> and unzip it anywhere. Point
`SDL3=` at the directory holding `include\` and `lib\`:

```
C:\SDL3-3.2.20\
    include\SDL3\SDL.h ...
    lib\x64\SDL3.lib          <- linked against
    lib\x64\SDL3.dll          <- needed at run time
```

Other sources put it elsewhere. vcpkg and an SDL3 you built and installed
yourself both use a flat `lib\`, so name the import library directly:

```bat
nmake /f Makefile.msvc SDL3=C:\vcpkg\installed\x64-windows SDL3LIB=C:\vcpkg\installed\x64-windows\lib\SDL3.lib
```

**`SDL3.dll` must be findable at run time.** Copy it next to `st2026.exe`, or
put its directory on `PATH`. This is the one that bites: the link succeeds,
and then the program refuses to start with *"The code execution cannot
proceed because SDL3.dll was not found"* — or, if you copied the 32-bit one,
with `0xc000007b`.

You do not need SDL's own `SDL3.lib` for `main`. SDL3's `SDL_main.h` is
header-only and `src/main.c` includes it, so SDL stands up the entry point
itself and there is no `SDL3main.lib` to hunt for.

### No display at all

If the machine is meant to have no display, say so and the graphics layer
compiles to a stub. `-bootstrap`, `-eval` and `-doctests` all still work,
the test suites still run, and `st2026.exe -run` refuses to open a window and
says why.

```bat
nmake /f Makefile.msvc HEADLESS=1
```

`HEADLESS=1` wins over `SDL3=` if both are given. A flag that asks for the
stub and quietly builds the window instead cannot be used to reproduce
anything.

Without `SDL3=` and without `HEADLESS=1` the build stops before it compiles
anything and tells you both. It used to build the stub silently, so a
mistyped path and a missing library produced the same result: an `st2026.exe`
that opened no window, and only said why a day later.

## 3. Build

```bat
nmake /f Makefile.msvc SDL3=C:\SDL3-3.2.20
```

Objects go to `build\<om>-msvc\`; the binary is `st2026.exe` in the top of the
tree.

| Variable | Meaning |
|---|---|
| `OM=mt` | 64-bit threaded object memory — the real system, and the default |
| `OM=bb` | 16-bit Blue Book memory — the validation harness. It loads the 1983 Xerox image and reproduces its traces; it cannot bootstrap an image, and says so if asked to |
| `SDL3=` | root of an SDL3 development package: the directory holding `include\` and `lib\` |
| `SDL3LIB=` | the import library itself, when it is not at `lib\x64\SDL3.lib` |
| `HEADLESS=1` | no display; the graphics layer becomes a stub and the build stops asking for SDL3 |
| `NODB=1` | no database: build without ODBC (it is on otherwise — see below) |
| `OPENSSL=` | root of an OpenSSL 3.2 or later development package, for `https`; not needed when it is where winget installs it |
| `OPENSSLLIB=` | the directory holding `libssl.lib`, when it is not `$(OPENSSL)\lib\VC\x64\MD` |
| `NOTLS=1` | no `https`: build without OpenSSL even when one is installed |
| `CC=clang-cl` | build with clang-cl instead of cl |

Each `OM` gets its own build directory, so an `mt` object can never be
linked against a `bb` one; so does a build without ODBC or without
OpenSSL, whose objects are not the objects of one with them.

### ODBC and OpenSSL

**ODBC is part of Windows** — `sql.h` in the SDK, `odbc32.dll` in System32
— so an ordinary build links `odbc32.lib` and has the Database package,
with nothing to install. `NODB=1` leaves it out. A database is reached
through its own 64-bit ODBC driver, registered in *ODBC Data Sources
(64-bit)*.

**OpenSSL is not part of Windows**, and it is what `https` — the HTTP
client, and the language-model clients on top of it — needs. 3.2 or later,
because the client checks servers against Windows' own certificate store
through OpenSSL's `org.openssl.winstore:` URI, which 3.2 introduced:
OpenSSL's default verify paths name a directory nobody fills on Windows,
and against those every server fails verification.

```bat
winget install ShiningLight.OpenSSL.Dev
nmake /f Makefile.msvc SDL3=C:\SDL3-3.2.20
```

That package installs to `C:\Program Files\OpenSSL-Win64`, and the
makefile looks there when `OPENSSL=` is not given, so an ordinary install
needs nothing said; with OpenSSL elsewhere, name it with `OPENSSL=`. With
none found, the build is a valid one without `https`; `NOTLS=1` asks for
that outright.

**OpenSSL's two DLLs must be findable at run time**, exactly like
`SDL3.dll`: `libssl-3-x64.dll` and `libcrypto-3-x64.dll` (`-4-` for
OpenSSL 4) from the package's `bin\`, beside `st2026.exe` or on `PATH`.
Without them the program does not start, with *"The code execution cannot
proceed because libssl-3-x64.dll was not found"* — whether or not anything
asks for `https`. `st2026.exe -version` says what the build has:

```
  database      : ODBC
  TLS           : OpenSSL
```

`nmake /f Makefile.msvc clean` removes `build\`, `st2026.exe`, and the `.pdb`
and `.ilk` beside it. It needs no SDL3 and no `HEADLESS=1`, which took a
second attempt to be true: the SDL3 check was a parse-time `!ERROR`, and
nmake evaluates the whole file before it knows what you asked of it, so
`clean` was refused for want of a display library. The check is a rule now,
and `clean` does not depend on it.

There is no `deps` target on this side. The GNU makefile's is
`tools/check-deps.sh`, which is a shell script and knows package managers
this platform does not have; on Windows the two external requirements are the
two named above and the build's own error messages carry them.

## 4. Make an image and run it

The binary is a virtual machine with a compiler in it. It has no image until
you build one:

```bat
st2026.exe -bootstrap -profile profiles/st2026.profile -o st2026.image
st2026.exe -run st2026.image
```

That is close to 400 classes and over 8,000 methods — the 1983 class library
plus closures, exceptions, concurrency, SUnit and the rest of `lib/`. Or
evaluate something without a window:

```bat
st2026.exe -bootstrap -profile profiles/st2026.profile -eval "(1 to: 10) inject: 0 into: [:a :b | a + b]"
```

Double quotes, not single: `cmd` does not treat `'` as a quote, so a
single-quoted expression arrives split on its spaces. Inside the expression,
Smalltalk's own string literals are single-quoted and stay that way.

`profiles/` says what each profile composes, and `#requires` chains them:
`st2026` builds on `bluebook`, and the `pharo-*` profiles build on `st2026`.
`profiles/bluebook.profile` is 1983 exactly, and is the only one that gives
you the museum piece.

`OM=bb` cannot bootstrap. It is the harness that loads the real Xerox image
and reproduces its traces; asked to build an image it refuses and says why.
Build the default `OM=mt` unless you are working on the oracle.

### Either separator works

`src/boot/profile.c` used to split paths on `/` and only `/`, on every
platform. It had a Win32 directory walk — `FindFirstFileA` where POSIX gets
`opendir` — but `directory_of` was `strrchr(path, '/')` regardless. So

```bat
st2026.exe -bootstrap -profile profiles\st2026.profile -o st2026.image
```

found no separator at all, concluded the profile lived in `.`, and looked
there for the profile that one requires:

```
st2026: cannot open ./bluebook.profile
```

— a file nobody wrote, in a directory nobody named, for a command spelled
the way the platform spells paths and the way tab completion produces them.

It now splits on `\` as well as `/` under `_WIN32`, takes whichever comes
last, and treats `C:\x`, `\x` and `\\host\share` as already anchored
alongside `/x`. Mixed separators are fine going out — `C:\proj\profiles` +
`bluebook.profile` becomes `C:\proj\profiles/bluebook.profile`, and every
Win32 file call takes that.

The `..` folding a manifest line gets keeps a UNC path's root whole:
`\\host\share\st\profiles/../sources/A.stClass` folds to
`\\host\share\st/sources/A.stClass`, and a `..` directly under the share
has nothing to cancel, as at `/`. It copied one of the two leading
backslashes and dropped the empty step after it, so a profile named by its
UNC path looked for every 1983 source under `\host/share/...`, the current
drive's root (Bugs11 COMP-5). `PROFILE_fold_dots` takes the path rules as
a parameter, so `tests/unit/test_tonel.c` checks the Windows fold on Linux.

**Only under `_WIN32`.** Backslash is a legal character in a POSIX filename,
so a Linux build that treated it as a separator would be breaking files that
are allowed to exist. The POSIX path through those functions is unchanged,
character for character.

### Environment

The display settings are environment variables; `set` them before running.

```bat
set ST_DISPLAY_THEME=dark
set ST_DISPLAY_SCALE=2
set ST_DISPLAY_WINDOW=1600x1200
st2026.exe -run st2026.image
```

`st2026.exe -help` lists the rest.

### Text is UTF-8

A String is bytes, and the system's text is UTF-8: the sources, JSON, a
decoded URL path. On Linux and macOS that is also what a file name is.
Windows names files in UTF-16, so every path is converted from UTF-8 in
`src/port` and goes to a `W` function — `_wfopen`, `_wopen`,
`GetFileAttributesW`, `FindFirstFileW`, `MoveFileExW`, `CreateFileW` — and
every name a directory lists comes back as UTF-8. `FileStream fileNamed:` of
a name holding `é` creates `café.txt`, and a name the directory lists can be
opened again, on every Windows. Where the process's code page is not UTF-8
the command line is read from its UTF-16 form too, so an image in a folder
named `日本` opens. A name that is not UTF-8 — a String holding Latin-1
bytes — is read in the *ANSI code page* instead, which is how the narrow
calls read every name, so it names the file it always named.

ODBC's ANSI calls and the environment are read in that code page — 1252 on a
Western install — so `st2026.exe` also declares UTF-8 as its code page, in
an application manifest the linker embeds (`src/st2026.manifest`,
`/MANIFESTINPUT` in `Makefile.msvc`). With it, the environment arrives as
UTF-8, and ODBC sends a statement's text and its `SQL_C_CHAR` values on as
UTF-8.

Windows 10 version 1903 and later honour the manifest; earlier versions
ignore it and use the code page, and then database text and environment
variables outside ASCII are not what the image holds. File names and the
command line are UTF-8 either way. `st2026.exe -version` says which:

```
  platform      : Windows
  text          : UTF-8
```

The console is another matter: it shows output in its own code page, so
`chcp 65001` before running is what makes UTF-8 output legible there.

### One st2026 per image

Two `st2026.exe` on one image would both write its changes file, each with
its own idea of where the file ends, and lose each other's method source. So
the second is refused, as on Linux and macOS:

```
st2026: demo.image.changes is already open by another st2026; two of them writing
st2026: one changes file lose each other's method source.  Copy
st2026: the image (copy demo.image other.im) and serve the copy.
```

On Windows the lock is held on a file of its own beside the changes file,
`demo.image.changes.lock`, because a Windows lock on the changes file itself
would stop the image's own reads and writes of it. The `.lock` file is left
behind when `st2026.exe` ends; the lock goes with the process, and the file
can be deleted whenever no `st2026.exe` has the image open.

Saving the image under a new name from the desktop makes `<name>.changes` the
running image's changes file, and the lock is taken on it as well, so a second
`st2026.exe` on the saved image is refused. On Windows the lock on the file the
process started with is kept until the process ends, so the image saved from
cannot be opened by another `st2026.exe` meanwhile either; on Linux and macOS
that lock is let go at the save.

### Two habits of the interface

Menus are press-and-hold, and a new window is placed by dragging out its
rectangle. Neither is a bug and both will read as one.
[`doc/Display.md`](doc/Display.md) covers them, and the display generally.

## 5. Tests

```bat
nmake /f Makefile.msvc test
```

That builds and runs every unit suite in `tests/unit/` -- twenty-six, the
same list the GNU makefile finds by wildcard. Each is
wrapped in `#ifdef ST_OM_MT` or `#ifdef ST_OM_BB` and reports itself skipped
under the other memory, so the same list is right for both builds. nmake
stops at the first suite that fails, at the suite that failed. Several
suites — `test_image`, `test_parallel_shared`, `test_parallel_net`,
`test_parallel_rest` and `test_serve_faults` — include `<unistd.h>` or the
BSD socket headers, which MSVC lacks; expect the run to stop at the first of
them until they are given a Win32 branch.

Two things do not run here:

**The Xerox oracle.** `test_trace` and the reference-dump checks run against
the 1983 tape, which carries no licence grant from anyone and is not
distributed with this repository. They skip when it is absent, and say so.
See [`doc/LICENSING.md`](doc/LICENSING.md).

**The imported packages' own suites.** The GNU makefile's `suite-test`
bootstraps each profile and runs Pharo's tests inside it, holding the score
to `tests/profiles.expected`. It is `tests/run_profiles.sh`, a POSIX shell
script, and it has no nmake equivalent. Run it from Git Bash, MSYS2 or WSL
against the `st2026.exe` you just built:

```sh
sh tests/run_profiles.sh ./st2026.exe tests/profiles.expected
```

Or run one profile by hand, which is all the script does with a comparison
around it:

```bat
st2026.exe -bootstrap -profile profiles/pharo-collections.profile -tests
```

## Two other ways to build on Windows

The MSVC build above is the one `Makefile.msvc` exists for. Neither of these
needs it.

### WSL2 — the build that is actually verified

Everything in this project is developed and tested on Linux. Under WSL2 you
get that build, unmodified, including `make test`, `make deps` and
`make bench`:

```sh
sudo apt install build-essential libsdl3-dev pkg-config
make
make test
./st2026 -bootstrap -profile profiles/st2026.profile -o st2026.image
./st2026 -run st2026.image
```

The window comes up through WSLg, which is present by default on Windows 11
and on Windows 10 builds from 19044 with an updated WSL. If `libsdl3-dev` is
not in your distribution's archive yet — it is new enough that some releases
predate it — either build SDL3 from source or use `make HEADLESS=1`, which
gives up the window and nothing else.

This is the path to take if you want to *run* the system on Windows rather
than *port* it. It is the only one whose test results mean anything today.

### MSYS2 — the GNU makefile, natively

MSYS2's UCRT64 environment has gcc, GNU make, pkg-config and
`mingw-w64-ucrt-x86_64-sdl3`, and MinGW defines `_WIN32`, so
`src/port/st_port.h` takes the same Win32 branch MSVC does — SRWLOCK,
CONDITION_VARIABLE, fibre-local storage. In principle `make` then works as
it does on Linux and you get the targets `Makefile.msvc` has no answer for.

**Untried, with one thing to watch.** The GNU makefile has no notion of an
`.exe` suffix anywhere in it: it links to `build/mt/st2026` and copies that to
`./st2026`. MinGW's gcc appends `.exe` to an output name that has none, so the
file make asked for is not the file that appears. MSYS2's runtime makes
`stat("st2026")` find `st2026.exe`, which is very likely enough to paper over
it — but "very likely" is not a build instruction, and nobody has run it.
If it relinks on every invocation, or the final copy fails, that is what you
are looking at.

## What is Windows-specific in the code

Worth knowing before the first build error, because most of what could go
wrong is in this list.

| Where | What |
|---|---|
| `src/port/st_port.h`, `.c` | The whole threading layer forks here on `_WIN32`. Threads, mutexes and condition variables become `CreateThread`, `SRWLOCK` and `CONDITION_VARIABLE`. Thread-local storage is **fibre**-local: `FlsAlloc` is the only Win32 flavour that takes a destructor callback, which is what `pthread_key_create` provides on the other side. File names fork here too: `ST_fopen`, `ST_remove` and `ST_path_kind` are `fopen`, `remove` and `stat` on POSIX and the `W` calls on Windows, through `ST_wide_from_utf8` and `ST_utf8_from_wide`; `ST_utf8_arguments` rebuilds `argv` from the UTF-16 command line. |
| `src/boot/profile.c` | Directory walking forks on `_WIN32`: `FindFirstFileW`/`FindNextFileW`, each name converted to UTF-8, where POSIX gets `opendir`/`readdir`. Path *splitting* does not fork — see above. |
| `src/interp/prim.c` | The 1983 File and FilePage primitives — open, close, size, read a page, write a page, truncate, list a directory. POSIX answers all seven directly; Windows answers none of them under those names, so they go through a shim at the top of the file's primitive section. `pread`/`pwrite` become `ReadFile`/`WriteFile` with the offset in an `OVERLAPPED`, which is positional in the same way and is not the same thing as seeking first. A file is opened with `CreateFileW` sharing read, write *and delete*, and the handle handed to the C library with `_open_osfhandle`, so that, as on POSIX, a file can be renamed or removed while streams have it open: `aStream file rename:` and the File List's rename work on Windows as they do on Linux and macOS. A failure is reported with the errno nearest the Win32 error — a full disk is `No space left on device`, as on POSIX — and a short write is finished or fails with its reason. Every descriptor carries `_O_BINARY`: MSVC's defaults to text mode, and these primitives carry image pages. Every name reaches a `W` function — see *Text is UTF-8*. |
| `src/net/st_socket.c` | Sockets are Winsock on this side of `ST_WINDOWS` — `WSAPoll`, a loopback UDP socket to wake the I/O thread, `BCryptGenRandom`, `SO_EXCLUSIVEADDRUSE` — and the TLS client reads Windows' certificate store through OpenSSL 3.2's `org.openssl.winstore:`. `ws2_32.lib` and `bcrypt.lib` are linked for it. |
| `src/db/st_odbc.c` | The same source on every platform, against Windows' own driver manager (`odbc32.lib`). |
| `src/st2026.manifest` | The application manifest the linker embeds in `st2026.exe`: UTF-8 as the process's ANSI code page, so that ODBC text and the environment are the UTF-8 a String holds — see *Text is UTF-8* above. |
| `src/port/st_atomic.h` | `<stdatomic.h>` directly. Two self-imposed limits keep every operation lock-free everywhere: only naturally-aligned int-, bool- and pointer-sized types, and never `_Atomic` on a struct. |
| `src/main.c` | Includes `<SDL3/SDL_main.h>` so SDL can stand up the process entry point. Thread 0 is the only thread that calls SDL; under `-run` it also runs the interpreter between pumps, and under `-serve` threads 1..N are Smalltalk workers that never call SDL video. SDL3's main-thread rules force this shape. See [`doc/CONCURRENCY.md`](doc/CONCURRENCY.md). |
| everywhere | Every file that holds binary — images, `.st` sources, chunk files, Tonel files, screenshots — is opened `"rb"` or `"wb"`. The two text-mode opens are the manifest readers in `main.c` and `profile.c`, one path per line, and both strip CR themselves anyway. |

**No `<threads.h>`.** Apple ships no such header in any macOS SDK and macOS
is a required target, so the portability layer is a shim over pthreads and
Win32 rather than over C11 threads. Windows is not the reason it exists, but
Windows is why it has two halves. [`doc/PORTABILITY.md`](doc/PORTABILITY.md)
has the rest.

### Line endings

There is no `.gitattributes`, so a checkout with `core.autocrlf=true` gives
you CRLF in the `.st` sources. The readers handle it — `chunk.c`, `lexer.c`
and `tonel.c` all treat CR, LF and CRLF alike, and Tonel normalises to the
CR that Smalltalk strings use internally. Setting `git config core.autocrlf
input` is still the tidier choice, since it keeps the working tree matching
what every other platform compiles.

## Known rough edges

Listed rather than smoothed over, because a first Windows build should know
which surprises are already accounted for.

1. **The suites have not been run there.** `nmake /f Makefile.msvc test`
   builds and runs twenty-six executables and no one has watched it do so. That
   is now the largest untested claim in this file.
2. **Paths are the only thing `-bootstrap` has been seen to get wrong**, and
   that is fixed: `profile.c` now splits on either separator. It is listed
   here because the class of problem — POSIX assumptions in code that has
   a Win32 branch a few lines away — is the one this port keeps finding.
3. **The object list in `Makefile.msvc` is maintained by hand.** nmake has no
   wildcard, so the GNU makefile picks up a new `.c` under `src/` and this one
   does not. It had already drifted once: `src/boot/` was written after
   `Makefile.msvc` and nothing in it linked `bootstrap.c` or `profile.c`, so
   the build ended in unresolved externals from `main.obj` for as long as the
   file existed. It drifted again when `image_compile.c`, `migrate.c` and
   `finalize.c` were added. Add to both. Every object depends on every
   header, since `cl` writes no dependency files, and a `HEADLESS=1` build
   (or one with no `SDL3=`) goes to `build\<om>-headless-msvc`, apart from
   the SDL3 build's objects.
4. **`strdup`.** [`doc/PORTABILITY.md`](doc/PORTABILITY.md) says it appears
   nowhere under `src/`; three files call it. MSVC declares it and links it,
   deprecated in favour of `_strdup`, so the build sets
   `_CRT_NONSTDC_NO_WARNINGS` rather than leaving a run of C4996 under `/W4`.
5. **The CRT's POSIX names.** `strdup`, `struct stat` and `S_IFDIR` are
   used by `src/main.c` and `src/boot/profile.c` under those spellings,
   and the CRT hides them when `__STDC__` is 1 — which `/std:c11` is one
   way of causing. The build asks for them with
   `/D_CRT_DECLARE_NONSTDC_NAMES=1`, which is free where they were
   already declared. If a future CRT drops that switch, the answer is
   the underscore spellings, which is what the `prim.c` shim already
   uses for exactly this reason.
6. **`shell32.lib`.** If the link ever fails on `__imp_CommandLineToArgvW`,
   that is SDL3's `SDL_main.h` wanting it; add `shell32.lib` to the link
   line. It should not, on a console-subsystem build where `SDL_RunApp` lives
   in the DLL, but it is the one plausible missing default library.
7. **`/W4` noise that is not a defect.** Two shapes survive and both are
   the compiler being conservative rather than the code being wrong.
   C4701, "potentially uninitialized local variable 'receiver' used",
   in `compile_unary_sequence` and `compile_binary_sequence`: `receiver`
   is read only under `if (sent)`, and `sent` is set only after
   `mark(c, &receiver)` has run, which MSVC's flow analysis cannot
   correlate and gcc's can. C4456 and C4457, shadowed declarations, in
   `interp.c`, `bootstrap.c` and `main.c`. Neither is silenced, because
   the flag that would silence them would also silence the next one that
   matters.
8. **No sanitizer builds.** The GNU makefile's `TSAN=1` and `ASAN=1` have no
   nmake equivalent. MSVC has `/fsanitize=address`; it has no thread
   sanitizer, and the thread sanitizer is the one that matters here — the
   suite is a gate at 31 threads. Use Linux or WSL2 for that.

## What has been checked, and how

Honest accounting, because the alternative is a document that reads as
though someone ran it.

**Confirmed on Windows, by MSVC 14.50 under Visual Studio 18:**

- **`st2026.exe` builds, links and runs.** `st2026.exe -version` answers on
  Windows, reports `mt (64-bit threaded)`, counts the CPUs, and prints
  `platform : Windows`.
- **`SDL3.dll` beside the binary is what it takes.** Copied from the
  package's `lib\x64`, the program starts.
- **An image bootstraps, and its desktop opens.** `-bootstrap -profile` builds
  the 264-class image from source, `-run` loads it and SDL3 puts up the
  window. That is the compiler, the bootstrap, the object memory, the image
  writer, BitBlt and the SDL3 pump, all on Windows.
- **Backslash paths work.** `-profile profiles\st2026.profile` resolves its
  `#requires` and bootstraps. Before the separator fix that spelling answered
  `cannot open ./bluebook.profile`.
- **The display is exact.** With `ST_DISPLAY_TRACE=1` the guest reported
  `form 640x480 at 1x, integer -- window 640x480, in pixels 640x480, render
  target 640x480, density 1.00, display scale 1.00`, and a screenshot of the
  desktop halftone autocorrelates to -1.00 at lag 1 and +1.00 at lag 2: an
  intact, exactly period-2 checkerboard. The banding visible in that
  screenshot was a VM display resampling the guest by 0.2% and is neither
  Windows' fault nor this program's — [`doc/Display.md`](doc/Display.md) has
  the working.
- `nmake /f Makefile.msvc` parses and runs. The inference rules fire, batch
  mode compiles, and the variables reach `cl` — the whole file was written
  without an nmake to try it on, so this was the open question.
- **Every translation unit compiles**, and the link step runs: `src/port`,
  `src/interp`, `src/sched`, `src/gfx`, `src/compiler`, `src/boot`, `src/om`
  and `src/main.c`. The Win32 halves of the portability layer — `SRWLOCK`,
  `CONDITION_VARIABLE`, `FlsAlloc` — and of `profile.c`'s `FindFirstFileA`
  walk were written from documentation and had never been compiled.
- `SDL3=` finds the import library where this file expects it. The link line
  carries `lib\x64\SDL3.lib` out of libsdl.org's `SDL3-devel-3.4.14-VC`
  package and the linker does not complain about it — so `SDL3LIB=` is for
  other layouts and not for that one.
- `/experimental:c11atomics` is required, and is enough. Without it the build
  stops at `vcruntime_c11_stdatomic.h(12)` with C1189.
- `shell32.lib` is not needed. The link resolves SDL3's `SDL_main.h` entry
  point without it.

**Five things it found, all now fixed:**

- **U1050 on `nmake /f Makefile.msvc clean`.** The SDL3 guard was a
  parse-time `!ERROR`, and nmake evaluates every directive before it knows
  the target — so a machine without SDL3 could not clean its own build
  tree. The GNU makefile keeps `clean` and `help` out of its probe and
  says why in a comment; this file was written from that file's shape and
  not from its rule. The check is a rule that `all` and `test` depend on
  now, and `clean` does not.

- **C1083, `dirent.h`.** `src/interp/prim.c`'s file primitives were written
  straight onto POSIX. They go through a shim now.
- **C4090, "different `_Atomic` qualifiers"**, five times across `om_mt.c`
  and `image_mt.c`. `st_om_table` and `st_om_refcounts` point at `_Atomic`
  objects, and C does not let a qualifier drop silently on the way to
  `void *` — `free`, `realloc` and `memset` each want the allocation rather
  than the atomics in it. gcc never mentioned it. Nothing was broken, but
  five silent qualifier discards in the object memory of a threaded system
  is not a line to learn to scroll past, so the casts are explicit.
- **C4244, `uint32_t` to `uint16_t`**, in `-inspect`. A real bug, if a small
  one: `OM_fetch_word_length` answers `uint32_t` and it was held in a
  `uint16_t`, which truncated *before* the `if (n > 16)` clamp. An object of
  exactly 65536 words became zero fields, so the diagnostic reported the one
  size of object it could not describe as empty. Under `OM=mt` an `Array`
  that big is ordinary.
- **C4333, the shift in `ST_header_frame_size`.** Real observation, wrong
  conclusion: a 16-bit `st_oop` shifted right by 16 does keep nothing, and
  nothing is what "frame size not stated" means under `OM=bb`. Widened
  before the shift rather than silenced.

Also **LNK4031**, "no subsystem specified; CONSOLE assumed" — correct guess,
now named outright, after `/link` because `cl` has no `/SUBSYSTEM` of its own.

**Checked, on Linux:**

- The object list in `Makefile.msvc` is complete. Exactly the set it names,
  plus `src/main.c`, compiles and links clean with gcc under both `OM=mt` and
  `OM=bb`. The list it named before this document was written produced 40
  undefined references.
- The `prim.c` shim is behaviour-identical to what it replaced. Both memories
  build warning-clean, all the unit suites and all five imported-package
  suites pass at their recorded scores, and the file primitives were driven
  end to end from inside the image: a 2000-byte file written across four
  pages through `pwrite` is byte-for-byte what Smalltalk was asked to write
  when read back from outside; the directory listing finds it; the size
  primitive answers 2000. Where behaviour looked odd — `newFileNamed:` not
  truncating, `doCommand: 2` not shortening a file — the committed code
  before the shim does exactly the same thing, so it is 1983's business and
  not the shim's.
- The platform-specific claims above were read out of the source, not
  recalled: the `_WIN32` branches in `st_port.h`/`.c` and `profile.c`, the
  `/`-only path splitting, the `fopen` modes, the `#ifdef ST_OM_*` guard in
  every unit suite.

**Checked under Wine, on Linux:** a MinGW build of `st2026.exe`
(`zig cc -target x86_64-windows-gnu`, headless, no TLS) under Wine 11
bootstraps an image, serves a script, and refuses a second `-serve` of the
same image with the message above, before and after a `condenseChanges`;
the same build without the lock admitted the second. With
`src/st2026.manifest` linked in as a resource it reports `text : UTF-8`,
creates `café.txt` from a name holding `é`, and lists and opens a `日本.txt`
made beside it; without the manifest the same build reports code page 1252,
creates `cafÃ©.txt`, and lists the other as `??.txt`, which it cannot open.
`test_port.exe` built the same way passes, the lock's and the code page's
checks with it. Without the manifest, now that file names go to the `W`
calls, the same build still creates `café.txt` and lists and opens
`日本.txt`, sees a folder named `Ω` as a directory, renames a file to
`Ω-café.txt`, and runs, condenses and locks an image in a folder named
`日本Ω`; `test_port.exe` passes all but the code page's own check. Wine is
not Windows, and MinGW is not MSVC, so this is evidence and not
confirmation.

**Still not checked:**

- **A server listening on Windows.** The Winsock half of
  `src/net/st_socket.c` is in every `st2026.exe`, MSVC builds it with ODBC
  and OpenSSL linked, and the https client was carried as far as the
  certificate-store question above; but `st2026 -serve` taking a request
  from a client on Windows has not been recorded, nor has
  `SetConsoleCtrlHandler` in place of `SIGINT` stopping it. Under Wine,
  `-serve` has run a batch script (no listener).
- **Where `dist` finds the licence texts** it ships for SDL3 and OpenSSL —
  the SDL VC zip's `LICENSE.txt`, ShiningLight's `license.txt`, vcpkg's
  `copyright` — is taken from those packages' documented layouts and has
  not been seen on a Windows machine.
- **`nmake /f Makefile.msvc test` has not been run.** Twenty-six suites build
  and run from that target and nobody has watched them. It is the largest
  untested claim left in this file.
- **ODBC text outside ASCII.** Under the UTF-8 code page the Driver
  Manager converts a statement's text and its `SQL_C_CHAR` values from UTF-8
  for a Unicode driver; no driver has been run to see what it stores, and an
  ANSI driver, which gets the bytes unconverted, reads them as it reads
  them. Nor has `/MANIFESTINPUT` been run through `link`: the manifest has
  been embedded by `zig rc` and `lld` only.
- **ODBC before Windows 10 1903.** `src/db/st_odbc.c` uses the ANSI entry
  points and `SQL_C_CHAR`, so where the manifest is ignored its text is read
  in the code page. The `W` entry points and `SQL_C_WCHAR` would fix that
  for a Unicode driver, but Windows' Driver Manager converts a `W` call to
  the code page for an ANSI driver, which would take from an ANSI driver set
  to UTF-8 the bytes it reads correctly today; and Wine's `odbc32` passes
  calls to unixODBC, so it cannot show what Windows' Driver Manager does.
  So they are not used. Nor is `_wgetenv`: environment variables are read
  in the code page there too.
- **`nmake /f Makefile.msvc clean` has not been run** since it was changed
  from a parse-time `!ERROR` to a rule, which is what let a machine without
  SDL3 refuse to clean its own build tree.
- The display environment variables — `ST_DISPLAY_SCALE`, `ST_DISPLAY_WINDOW`,
  `ST_DISPLAY_PRESENTATION`, `ST_DISPLAY_THEME` — and the interface itself:
  menus, window framing, the keyboard. The desktop has been seen to draw, not
  to be used.
- The `prim.c` shim's Windows half specifically: `CreateFileW` with delete sharing and `_open_osfhandle`,
  `_chsize_s`, `_filelengthi64`, and `ReadFile`/`WriteFile` through an
  `OVERLAPPED`. The POSIX half is exercised by the whole test suite and by a
  direct end-to-end check; the Win32 half is exercised by nothing yet. If an
  image written on Windows reads back short, this is the first place to look.
- One parse-time `!ERROR` is deliberately left: `OM must be bb or mt`. That
  one fires on a value you just mistyped rather than on something absent
  from the machine, and the GNU makefile refuses the same way.

The next step will probably turn up something. If it does, that is the
document doing its job; please report it at
<https://github.com/blakemcbride/Smalltalk-2026>.
