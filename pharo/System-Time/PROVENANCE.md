# System-Time

| | |
|---|---|
| upstream | https://github.com/pharo-project/pharo |
| commit | `490f37c591f644c78cbe22c6b6a5845fc0f81fc7` |
| path | `src/System-Time` |
| licence | MIT, with parts under Apache-2.0 — see `../LICENSE.pharo` |
| imported | 2026-08-12 |

## Files taken

All 28 `.st` files, byte for byte.

## Local edits

**None to the files.**  They are byte-for-byte as upstream.  What this
repository changes in how they behave it changes from `lib/Chronology-Compat`,
which every profile that loads this package loads after it, by extension, each
method with a comment that names the fault that forced it; and every such
change is listed here (Bugs11 SIDE-3: this section once named only the two
KERNA-6 items, as `../Collections-Weak/PROVENANCE.md` named two of its forty
before Bugs11 BB-2).  Thirty-six methods: twenty-nine of this package's
replaced, and seven added, two of those to `Object` for this package's sake.

Replaced, `ChronologyConstants`, `Duration`, `Time`, `BlockClosure`:

- **The unit ratios Pharo writes as `1e3`, `1e6` and `1e9`.**  In Pharo an integer
  mantissa with an exponent and no point is an Integer; here, as in the Blue Book
  grammar, it is a Float, so the package's exact arithmetic quietly became Float
  arithmetic: `MicrosecondsInDay` was `86400000000.0`, `(Duration milliSeconds:
  1500) totalSeconds` was `1.5` where Pharo answers `3/2`, and `wholeNanoseconds`
  answered `999.0` (Bugs08 KERNA-5).  Each is written again with the integer
  spelled out: `ChronologyConstants class>>initialize`, `Duration>>totalSeconds`,
  `wholeMicroseconds`, `wholeMilliseconds` and `wholeNanoseconds`, `Time
  class>>primUTCMillisecondsClock` and `primUTCSecondsClock`, and `BlockClosure>>
  millisecondsToRun`.
- **`Duration>>seconds:nanoSeconds:`** carries whole seconds out of the
  nanoseconds before Pharo's sign repair: a nanosecond count of a second or more
  was stored as it came, so `Duration seconds: 1 nanoSeconds: 1500000000` printed
  `0:00:00:01.15` and hashed differently from the 2.5 seconds it was `=` to
  (Bugs6 KERNA-4).
- **`Time>>=`** answers true only for another Time of the same ticks.  Pharo's
  compared ticks under a `MessageNotUnderstood` handler, so a Time equalled any
  Duration under a day of the same length while `Duration>>=` said no (Bugs6
  KERNA-28).
- **`Time class>>millisecondsToRun:`** is 1983's, the clock read before and after.
  Pharo's sends `timedBlock millisecondsToRun`, which did not answer when this
  package was first loaded -- one of the five 1983 sends to the superseded Date
  and Time found unanswered then (129b0c99) -- and MessageTally and every
  benchmark in the image go through it.
- **`BlockClosure>>valueWithinMilliseconds:onTimeout:`** decides the race between
  the receiver finishing and the watchdog firing once, by a compare-and-swap on a
  cell.  Pharo's relies on one processor; on a pool of workers the watchdog sent
  `signalException:` to nil, or raised TimedOut in the caller after it had left
  the `on: TimedOut do:` (Bugs07 KERNB-5); and the watchdog is started inside the
  block the `ensure:` protects, its own `ensure:` entered before the race is won
  (Bugs10 SIDE-5).

Replaced, `DateAndTime`:

- **`dayOfWeek`** is `\\`, floor modulus, where Pharo's `rem:` answered 0 or less
  for a date before 24 November 4714 BC (Bugs6 KERNA-26).
- **`asUnixTime`** and **`asSeconds`** answer the floor, where a negative Duration
  kept its seconds toward zero and every instant before the epoch with a
  fractional second reported the second after its own (Bugs6 KERNA-33).
- **`DateAndTime class>>basicYear:month:day:hour:minute:second:nanoSecond:offset:`
  and `year:month:day:hour:minute:second:nanoSecond:offset:`** take the day number
  from the added `julianDayNumberOfYear:month:day:`, Fliegel and Van Flandern's
  formula with the floor where Pharo writes `quo:`, which made every date before
  1 March 4801 BC a day or more early (Bugs08 KERNA-6).
- **`DateAndTime class>>readTimezoneOffsetFrom:default:`** refuses an offset whose
  hour is above 23 or whose minute or second is above 59, with a `TimeError`.
  Pharo's took any two digits, so `+25:00` was read as a day and an hour and
  printed `+01:00`, and `2020-01-01T00:00:00+25:00` read as 2019-12-30T23:00Z
  (Bugs11 KERNA-6).
- **`setJdn:seconds:nano:offset:`**, which every constructor and `offset:`
  reaches, refuses an offset of a day or more either way, which `printOn:` cannot
  write: `offset: (Duration hours: 30)` printed `+06:00` (Bugs11 KERNA-6).  Both
  are otherwise Pharo's.

Replaced, `Date`, `DateParser`, `ExtendedDatePrinter`, `Year`, `Timespan`,
`LocalTimeZone`:

- **`Date>>subtractDate:`** rounds the days between, where Pharo's truncated, so
  two Dates a zone offset apart were not whole days apart (Bugs6 KERNA-29).
- **`Date>>yyyymmdd`** writes a year before 1 as its sign and four digits: Pharo's
  padded to four characters sign included, `-016-06-19` (Bugs08 KERNA-4).
  **`ExtendedDatePrinter>>printDate:format:on:`** does the same for the year it
  writes, which was `5 March -016` (Bugs08 KERNA-26).
- **`DateParser>>convertTwoDigitsYear`**, **`parseTwoDigitYear`** and
  **`parseVariableDigitYear`** add the century only where a year is read from one
  or two digits.  Pharo's applied its shorthand to the parsed number, so
  `0050-01-02` under `yyyy-mm-dd` read as 2050 and the years 0 to 99 did not
  round-trip through `fromString:` (Bugs6 KERNA-24).
- **`Year class>>isLeapYear:`** applies the proleptic Gregorian rule to the year as
  given, as every other date computation here does; Pharo's mapped a year at or
  below 0 to `-(y + 1)`, so 29 February 0 was refused and 29 February -1 accepted
  (Bugs6 KERNA-25).
- **`Timespan>>workDatesDo:`** keeps Monday to Friday; Pharo's `dayOfWeek < 6`, on a
  Sunday-first week, kept Sunday to Thursday (Bugs6 KERNA-27).
- **`LocalTimeZone>>primOffset`** asks the host (primitive 219, through `Time
  localOffsetSeconds`), where Pharo's calls a LocalePlugin this system does not
  have and answered zero, so this profile kept UTC while st2026 kept the Alto's
  California (Bugs4 CHRON-3).
- **`LocalTimeZone>>abbreviation`** gives the sign to the whole offset: Pharo's
  printed `LT-2:-30` for a negative half-hour zone (Bugs6 KERNA-32), and a zone
  less than an hour west of UTC lost its sign (Bugs07 KERNA-12).

Added, none of them upstream:

- **`DateAndTime class>>julianDayNumberOfYear:month:day:`**, the helper above
  (Bugs08 KERNA-6).
- **`Date>>hash`** is Timespan's, as Pharo's Date inherits it: `lib/Kernel-Protocol`
  gives 1983's Date `asSeconds hash` (Bugs3 B33), a `#supersede` keeps every
  extension file, and Pharo's Date, `=` to the one-day Timespan that starts where
  it does, hashed differently from it (Bugs08 KERNA-15).
- **`Date class>>leapYear:`**, **`Time class>>dateAndTimeNow`** and **`Time
  class>>timeWords`**, 1983 protocol the 1983 library still sends to the classes
  this package supersedes.  `dateAndTimeNow` reads the clock once, where two
  readings paired the day before midnight with a time just after it (Bugs10
  KERNA-14).
- **`Object>>deprecated:`** and **`deprecated:transformWith:`**, Pharo's
  deprecation hooks, which `String>>asDuration`, `asDateAndTime`, `Number>>
  asDuration` and so `DateAndTime>>+` send before they work, and which nothing
  here implemented (Bugs6 KERNA-30).  They do nothing.

## Why this package

Chronology is Tier 1 in `doc/PLAN-PHARO.md`, and it is the concrete thing
standing between `Announcements-Core` and a completely green suite: five of
its tests fail on `Message not understood: seconds`, which is
`Integer>>seconds` answering a `Duration`.

It is a much larger bite than Announcements — twenty-eight classes, and
unlike Announcements it touches the outside world, since `DateAndTime now`
has to ask somebody what time it is.


## First load, 2026-08-12

It loads: 4,199 symbols, 46 class initializers. And the thing it was
imported for works —

    (3 seconds) class name        ->  Duration

Four gaps had to be closed to get that far, none by editing these files:

    SharedPool          ChronologyConstants subclasses it; nine of the
                        classes here declare `#pools : ['ChronologyConstants']`.
                        1983 has pool dictionaries but no class to subclass
                        for the purpose, so lib/Kernel/SharedPool.class.st
                        is ours.  Almost empty on purpose: the bootstrap
                        already resolves a pooled class's names and
                        remembers the binding (pool_bindings in
                        bootstrap.c); what was missing was something for the
                        pool class to BE.
    Date, Time          exist in 1983 too, and are SUPERSEDED rather than
                        excluded, because the rest of the package is built
                        on Pharo's.
    VirtualMachine      excluded: the extension describes a VM that is not
                        this one.  It is the only one of the five extension
                        files whose class we lack; the other four extend
                        Integer, Number, String and BlockClosure, which is
                        where `3 seconds` comes from.

### All of it was one bug, and it was in the loader

The three failures below turned out to be one, which the note deliberately
declined to assume and then checked:

A Pharo pool is a CLASS.  1983 pools are Dictionary globals -- TextConstants
is one -- and the bootstrap was built for those, so it resolved
`#pools : ['ChronologyConstants']' names to fresh globals and left every one
of them nil.  The pool class's own initializer then assigned to its class
VARIABLES, which nothing was reading.  `DateAndTime now' therefore reached
`nil * 1000' and reported "Message not understood: generality" -- two layers
from the cause, and in a class that has nothing to do with pools.

Pool names now resolve to the pool class's class variables:

    DateAndTime now class name   ->  DateAndTime
    3 seconds printString        ->  0:00:00:03
    Time now class name          ->  Time
    Date today class name        ->  Date

### Still broken (the superseding gap, as predicted)

Superseding Date and Time with Pharo's means the 1983 image's sends have to
still work, and three do not:

    Time millisecondsToRun: [...]     nil
    Date newDay: 1 month: 1 year: n   nil
    (Date today) printString          nil   -- though `Date today' itself works

These are protocol 1983 has and Pharo does not, on classes we replaced.  They
belong in lib/ as extensions to Pharo's classes.  Nothing in the suite covers
them, which is exactly why they were tested deliberately: a superseded class
that silently loses protocol is worse than a missing one.

This package is a much larger bite than Announcements-Core: 28 classes, and
the first import whose gaps include VM services rather than only missing
protocol.  The 1983 image still sends Time millisecondClockValue,
millisecondsToRun:, now, and Date today, newDay: — whether Pharo's
superseding classes answer those has not been tested yet and is the first
thing to check next.
