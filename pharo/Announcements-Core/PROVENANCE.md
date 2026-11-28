# Announcements-Core

| | |
|---|---|
| upstream | https://github.com/pharo-project/pharo |
| commit | `490f37c591f644c78cbe22c6b6a5845fc0f81fc7` |
| path | `src/Announcements-Core` |
| licence | MIT, with parts under Apache-2.0 — see `../LICENSE.pharo` |
| imported | 2026-08-12 |

## Files taken

All 13 `.st` files, byte for byte, but for the edit below.

## Local edits

**`Announcer.class.st` -- its own state under a lock of its own (Bugs10
KERNB-4).**  An Announcer is shared by design: every worker announces
through it, and its registry is guarded by a Semaphore.  Its other three
pieces of state were kept right by Pharo only because no process of its own
priority runs between a read and the store after it, which is false here
(doc/CONCURRENCY.md, "the semantic break"):

- `suspendAllWhile:` counted with `suspendedCount := suspendedCount + 1`,
  and eight workers making 5,000 balanced calls each left the count at 79:
  `isSuspended` answered true for good and every later `announce:` went to
  nobody.
- `prevent:during:` took a copy of the prevented set, added the class to the
  set in place, and put the copy back at the end -- right only while
  preventions nest; across workers one ending put back a copy taken before
  another began, and that class stayed prevented for good.
- `suspendAllWhileStoring:` asked `storedAnnouncements isNotNil` and stored
  after it, and `announce:` added to the collection from every worker.

The edit, every change marked `Smalltalk-2026:` in a comment:

- three instance variables, `lock` (a Mutex), `preventions` (the prevention
  in force for each `prevent:during:` still running) and `storingDepth`
  (how many `suspendAllWhileStoring:` are), made in `initialize` with
  `preventedAnnouncements`;
- `suspendAllWhile:` changes the count under the lock, and gives it back
  only if it took it;
- `prevent:during:` adds to and removes from `preventions` under the lock
  and puts a fresh `AnnouncementSet` made from them in
  `preventedAnnouncements`, never changed once it is there, so `announce:`
  still reads it without the lock; it marks the class as added as soon as
  it is in `preventions`, before the set is made, so that an error the VM
  raises in the making still takes it out again (Bugs10 SIDE-5);
- `suspendAllWhileStoring:` makes the collection on the first call in force
  and drops it on the last, counted under the lock, and answers the
  collection it stored into;
- `announce:` adds a stored announcement under the lock.

The lock is held for the read-modify-write alone, never across the caller's
block or a delivery.  Held by `bugs10_kernb4` in
`tests/unit/test_serve_faults.c`; the package's own suite passes unchanged.

Every edit recorded here is one that must be made again at the next
re-import, for ever; the VM or the loader is the cheaper place to
accommodate Pharo wherever that is possible.  See the discipline note in
`doc/PLAN-PHARO.md`.

## Why this package first

The plan's Tier 1 -- no VM contract, nothing that needs the object model
work of Phase F.  It has its own SUnit suite in `Announcements-Core-Tests`,
which is the point: the ratchet's unit of progress is a package whose own
tests pass, and those tests were written by somebody else.
