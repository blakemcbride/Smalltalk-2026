# Smalltalk-2026 for Windows (x64)

A Smalltalk-80 that runs on every core of the machine at once.
Source, documentation and issues: <https://github.com/blakemcbride/Smalltalk-2026>

## What is in this folder

| File | What it is |
|---|---|
| `st2026.exe` | the virtual machine |
| `SDL3.dll` | the graphics library, bundled so you need not install it |
| `libssl-*-x64.dll`, `libcrypto-*-x64.dll` | OpenSSL, for `https`, bundled likewise |
| `st2026.image`, `st2026.image.changes` | a ready-to-run image: the class library, its source, and the desktop |
| `smalltalk-2026-manual.pdf` | the manual |
| `LICENSE`, `LICENSING.md`, `licenses/` | the licence; what in this directory is other people's and under what terms; and their licence texts, with `licenses/BUNDLED.md` listing the bundled libraries |

## Requirements

### 1. 64-bit Windows 10 or Windows 11

Check in **Settings → System → About**: *System type* must say
"64-bit operating system, x64-based processor". (Windows 11 on ARM runs it
too, through its built-in x64 emulation.)

### 2. The Microsoft Visual C++ Redistributable (x64)

`st2026.exe` needs Microsoft's C runtime, `VCRUNTIME140.dll`. Many machines
already have it, because other programs install it. If yours does not,
`st2026.exe` stops with *"The code execution cannot proceed because
VCRUNTIME140.dll was not found"*. Install it either way:

- download and run <https://aka.ms/vs/17/release/vc_redist.x64.exe>, or
- in a Command Prompt: `winget install Microsoft.VCRedist.2015+.x64`

Running the installer when it is already present does no harm.

### 3. Optional: an ODBC driver, for the Database package

Windows has ODBC built in. To reach a particular database, install that
database's 64-bit ODBC driver (PostgreSQL's psqlODBC, SQLite ODBC, and so
on) and, if you use a DSN, define it in **ODBC Data Sources (64-bit)**.

Nothing else is needed. SDL3 and OpenSSL do not have to be installed
separately; `https` checks servers against Windows' own certificate store.

## Install

1. If Windows marked the zip as downloaded, unblock it first, *before*
   unzipping: right-click the zip → **Properties** → tick **Unblock** →
   **OK**.
2. Unzip it into a folder **you can write to** — the image records your
   work beside itself — such as your user folder, `C:\Users\<you>`. Not
   `C:\Program Files`, which ordinary programs cannot write to. (Started
   from such a folder, `st2026` still runs: it says once that the image's
   changes file cannot be written, and keeps the source of what that run
   compiles in memory, which saving the image somewhere writable keeps.)
   Move or copy an image with its changes file, `st2026.image.changes`
   beside `st2026.image`: the source of every method accepted since the
   image was built is in that file, and an image started without it says
   so and shows those methods with no source. The zip
   holds one folder, `windows-x86_64`; rename it to `st2026`. In a Command
   Prompt, with the zip in your Downloads folder:

   ```bat
   cd %USERPROFILE%
   tar -xf Downloads\windows-x86_64.zip
   ren windows-x86_64 st2026
   ```

   Explorer's **Extract All…** works too, but it proposes a folder named
   after the zip and puts the zip's own `windows-x86_64` folder inside
   that: extract to `C:\Users\<you>` instead, then rename the
   `windows-x86_64` folder to `st2026`. Either way `st2026.exe` ends up in
   `C:\Users\<you>\st2026`, where the commands below look for it.
3. Keep the `.dll` files in the same folder as `st2026.exe`.

## Run

Open a Command Prompt in the folder and run:

```bat
cd %USERPROFILE%\st2026
st2026.exe -run st2026.image
```

To check the installation without opening a window:

```bat
st2026.exe -version
```

If SmartScreen says *"Windows protected your PC"*, choose **More info →
Run anyway**; the program is not signed.

Menus are press-and-hold, and a new window is placed by dragging out its
rectangle. Saving from the desktop writes a new image in the current
folder. The display is set by environment variables:

```bat
set ST_DISPLAY_THEME=dark
set ST_DISPLAY_SCALE=2
st2026.exe -run st2026.image
```

`st2026.exe -help` lists every option and variable. The manual is
`smalltalk-2026-manual.pdf`.

## If it does not start

| Message | Cause and fix |
|---|---|
| `VCRUNTIME140.dll was not found` | install requirement 2 |
| `SDL3.dll` or `libssl-…-x64.dll was not found` | the `.dll` files are not beside `st2026.exe` |
| `0xc000007b` | a 32-bit `SDL3.dll` replaced the bundled one — unzip again |

## Uninstall

Delete the folder.
