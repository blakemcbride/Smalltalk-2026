# Kernel-CodeModel-MethodDictionary

| | |
|---|---|
| upstream | https://github.com/pharo-project/pharo |
| commit | `490f37c591f644c78cbe22c6b6a5845fc0f81fc7` |
| path | `src/Kernel-CodeModel/MethodDictionary.class.st` |
| licence | MIT, with parts under Apache-2.0 — see `../LICENSE.pharo` |
| imported | 2026-08-13 |

## Files taken

`MethodDictionary.class.st`, byte for byte -- the one class of Pharo's
Kernel-CodeModel that the collection profiles need, since Pharo's Dictionary
is what its MethodDictionary is a subclass of.  `package.st` is this
repository's, naming the package for the loader.

## Local edits

None to the file here.  `lib/Collections-Compat/MethodDictionary.extension.st`,
loaded after it, replaces `removeKey:ifAbsent:`, `rehash`, `compact` and
`removeAll`: each ends here in `become:` where Pharo's ends in
`self copyFrom:`, which is one primitive on Pharo's VM and a field at a time
on this one, so that a lookup on another worker read half of each layout
(Bugs10 KERNB-5).

It replaces `MethodDictionary class>>compactAllInstances` too (Bugs11
KERNA-2), which made each compacted copy with `compactWithoutBecome`,
wrote it over the live dictionary with `copyFrom:` where the capacity came
out the same -- the shape KERNB-5 took out of the four above -- and
forwarded the rest to their copies with one `elementsForwardIdentityTo:`.
The replacement is `HashedCollection class>>compactAllInstances`' loop,
each instance compacted by its own `compact` under `LibraryLocks
holdingMethods:`, the lock every method dictionary is written under; and
`compact` puts the copy in place only if it holds every entry, so that an
error inside `compactWithoutBecome` -- answered nil under `-serve` -- can
never hand a class an empty or nil dictionary, as the forward once did to
all 858 of them.

And `sizeFor:` sends `asLargerPowerOfTwo`, which nothing defined -- the one
selector the imported Collections-Support, Collections-Unordered,
Collections-Weak and Kernel-CodeModel methods sent that no class answered
-- so `new:`, `newFrom:`, `compactWithoutBecome` and `compact` all raised
(Bugs11 KERNA-2).  `lib/Collections-Compat/Integer.extension.st` gives
`Integer` Pharo's `asLargerPowerOfTwo` and the `isPowerOfTwo` it is written
with.
