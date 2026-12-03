# Collections-Weak

| | |
|---|---|
| upstream | https://github.com/pharo-project/pharo |
| commit | `490f37c591f644c78cbe22c6b6a5845fc0f81fc7` |
| path | `src/Collections-Weak` |
| licence | MIT, with parts under Apache-2.0 — see `../LICENSE.pharo` |
| imported | 2026-08-10 |

## Files taken

`package.st`, `WeakArray`, `WeakIdentityKeyDictionary`, `WeakIdentitySet`,
`WeakIdentityValueDictionary`, `WeakKeyAssociation`, `WeakKeyDictionary`,
`WeakOrderedCollection`, `WeakSet`, `WeakValueDictionary`.

## Files deliberately not taken

`ManifestCollectionsWeak.class.st` — a `PackageManifest` subclass carrying Pharo's own
code-critic annotations. It is tooling metadata about the package rather than part of
it, and `PackageManifest` is not a class this system has.

## Local edits

**None to the files.** They are byte-for-byte as upstream.  What this
repository changes in how they behave it changes from `lib/Collections-Weak-Compat`,
which both profiles that load this package load after it, and every such change is
listed here with the fault that forced it (Bugs11 BB-2: this section once named only
the last two items below).

- **`WeakOrderedCollection` is replaced whole**, by
  `lib/Collections-Weak-Compat/WeakOrderedCollection.class.st`, which supersedes it
  in both profiles that load this package (8f7cc66, the change that took pharo-weak
  to 32 of 32).
  Pharo's is one method, `arrayType ^WeakArray`, and works because Pharo's
  `OrderedCollection` keeps its elements in a separate storage array; 1983's keeps
  them in its own indexed part, so there is no storage to give a type to, and the
  collection itself has to be weak.
- **`WeakKeyAssociation>>mourn`** sends its dictionary `removeMourned:` where
  Pharo's sent `removeKey:ifAbsent:`, the owner's own removal, which edited the
  table in place under the owner's readers on another worker (Bugs07 FIXES-4).
- **`WeakKeyDictionary>>at:put:` and `WeakIdentityKeyDictionary>>at:put:`**, Pharo's
  methods of those classes, are replaced.  Each writes under
  `LibraryLocks holdingMourning:`, the lock the Finalizer's removal holds, because
  the owner and the Finalizer lost each other's updates and a dead key stayed in the
  table, held strongly, for good (Bugs6 OM-6, a8bb292); and a key put again while
  its old entry waits to be mourned gets an entry of its own (Bugs07 FIXES-2).
- **What the two weak-keyed dictionaries inherit from Pharo's `Dictionary` and
  `HashedCollection`** is overridden in each one's extension file, some forty
  methods (a8bb292, ea89ed0 and the fixes after them):
  - the other writers, under the same lock: `at:update:initial:` (Pharo's wrote the
    table outside the lock, with a plain `Association`, which holds its key
    strongly), `removeKey:ifAbsent:`, `removeAll`, `rehash` and `compact` (Bugs6
    OM-6, Bugs07 FIXES-2);
  - the Finalizer's removal, which marks a dead entry and takes every marked entry
    out at the end of the drain by one rebuild of the table, put in place by one
    store: `removeMourned:` and `finishMourning`, with `homesOf:stillIn:`,
    `rebuild:from:` and `emptySlotFrom:in:` in `WeakKeyDictionary`,
    `emptySlotFor:in:` in `WeakIdentityKeyDictionary`, and `homeOf:in:`,
    `associationOf:in:` and `vacate:in:` in both (Bugs07 FIXES-2 and FIXES-4;
    Bugs10 SIDE-103, SIDE-105 and SIDE-108 -- the keys' hashes asked outside the
    lock, a hash that raises, a hash that writes the dictionary; Bugs10 SIDE-26 and
    SIDE-34 for the gap `vacate:in:` closes);
  - the readers, which read the table once into a temporary and probe and index
    that one, so that a table the Finalizer puts in place between the two is never
    mixed with the one before it: `at:ifAbsent:`, `at:ifPresent:`,
    `associationAt:ifAbsent:`, `associationAt:ifPresent:`, `includesKey:`,
    `valuesDo:`, `select:thenCollect:` and `reject:thenCollect:` (Bugs07 FIXES-4).
- **`WeakIdentityValueDictionary>>homeSlotOf:` and `homeSlotsMatchScanFor`**, so
  that the removal `lib/Collections-Compat` gives Pharo's `Dictionary`, homes found
  before the slot is emptied, is its removal too (Bugs10 SIDE-26; see
  `../Collections-Unordered/PROVENANCE.md`).
- **`WeakSet>>remove:ifAbsent:`** is replaced, and `closeGapAt:`, `homeSlotOf:` and
  `homeSlotsMatchScanFor` are added to `WeakSet` and the last two to
  `WeakIdentitySet` (Bugs10 SIDE-34): Pharo's marked the slot with `flag` and then
  sent `fixCollisionsFrom:`, which re-probes the cluster after it with `scanFor:`,
  so an `OutOfMemory` or `RecursionDepthExceeded` the VM raised at one of those
  sends left the cluster cut and an element behind the cut unfindable.  The
  replacement finds every home first, keeps `flag` for the empty slot, and leaves a
  slot the collector has emptied where it stands.  `fixCollisionsFrom:` itself is
  untouched, and is still what a subclass whose `scanFor:` is its own is given.
- **`WeakSet>>growTo:`** is replaced (Bugs11 KERNA-4).  Pharo's put a new
  `WeakArray` of flags in place and then refilled it, so an error at one of the
  refill's hashes left the set holding only what had been moved: the table is
  filled aside, in a shallow copy that has this set's flag, and put in place whole,
  as `lib/Collections-Compat` does for `HashedCollection` and `Set`.

That is the point of the directory: this package is the first real test of whether
Pharo's source runs here *unmodified*. Anything that has to change to make it load is
a defect in this system, recorded and fixed here rather than patched there — and if a
local edit ever does become necessary, it is listed in this section before it is made,
as every replacement made from `lib/` is.
