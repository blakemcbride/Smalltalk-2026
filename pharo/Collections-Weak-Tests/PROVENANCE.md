# Collections-Weak-Tests

| | |
|---|---|
| upstream | https://github.com/pharo-project/pharo |
| commit | `490f37c591f644c78cbe22c6b6a5845fc0f81fc7` |
| path | `src/Collections-Weak-Tests` |
| licence | MIT, with parts under Apache-2.0 — see `../LICENSE.pharo` |
| imported | 2026-08-10 |

Pharo's own tests for the package next door, taken whole. They are the reason the
package was imported: a class that loads proves the loader, and a class that passes
the tests its authors wrote proves the system underneath it.

## Local edits

**None to the files.**  One test is replaced from `lib/`, by
`lib/Collections-Weak-Compat-Tests/WeakKeyDictionaryTest.extension.st`, loaded
after this package (Bugs11 BB-2: this section once said there were none):

- **`WeakKeyDictionaryTest>>testClearing`** collects, then asserts on the next line
  that the dictionary is still full -- "keys are gone but not yet finalized" -- and
  on the line after that it is empty.  Both are true only if `#mourn` is sent to a
  thousand associations in the gap between two consecutive sends, which on Cog it is
  (the interrupt check falls on a method return) and here it is not
  (`SCHED_check_process_switch` runs once per bytecode, so the finalization process
  gets the processor before `size` is sent).  The replacement keeps what a weak
  dictionary promises -- the keys gone once collected, the size adjusted once they
  are mourned -- and drops the assertion about where a preemption lands.  It is how
  pharo-weak passes all of its tests (2800add); `profiles/pharo-weak.profile` says
  the same.
