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
