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

**None.** The files are byte-for-byte as upstream.

(`lib/Collections-Weak-Compat` answers `WeakIdentityValueDictionary>>homeSlotOf:`,
so that the removal `lib/Collections-Compat` gives Pharo's `Dictionary`, homes
found before the slot is emptied, is its removal too (Bugs10 SIDE-26; see
`../Collections-Unordered/PROVENANCE.md`).  And it replaces `WeakSet>>remove:ifAbsent:`
by extension, adding `closeGapAt:`, `homeSlotOf:` and `homeSlotsMatchScanFor` to
`WeakSet` and the last two to `WeakIdentitySet` (Bugs10 SIDE-34): Pharo's marked the
slot with `flag` and then sent `fixCollisionsFrom:`, which re-probes the cluster after
it with `scanFor:`, so an `OutOfMemory` or `RecursionDepthExceeded` the VM raised at
one of those sends left the cluster cut and an element behind the cut unfindable.
The replacement finds every home first, keeps `flag` for the empty slot, and leaves
a slot the collector has emptied where it stands.  `fixCollisionsFrom:` itself is
untouched, and is still what a subclass whose `scanFor:` is its own is given.
And it replaces `WeakSet>>growTo:` (Bugs11 KERNA-4), which put a new `WeakArray`
of flags in place and then refilled it, so an error at one of the refill's hashes
left the set holding only what had been moved: the table is filled aside, in a
shallow copy that has this set's flag, and put in place whole, as
`lib/Collections-Compat` does for `HashedCollection` and `Set`.)

That is the point of the directory: this package is the first real test of whether
Pharo's source runs here *unmodified*. Anything that has to change to make it load is
a defect in this system, recorded and fixed here rather than patched there — and if a
local edit ever does become necessary, it is listed in this section before it is made.
