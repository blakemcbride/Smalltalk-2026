"
Collections-Unordered: the first Tier 2 substitution, and the one the plan
warns about.

Announcements and Chronology were Tier 1 -- they added classes the 1983
library had never heard of, so nothing could be broken by their arrival.
This replaces HashedCollection, Set, Dictionary and their kin, which the
whole 1983 library and the C bootstrap both stand on.  Three things make it
a different kind of turn:

The shapes differ.  1983's Set is `Collection variableSubclass:' and keeps
its elements in the INDEXED part; Pharo's keeps them in an `array' instance
variable.  1983's Dictionary is a Set subclass holding Associations in the
indexed part; Pharo's is a HashedCollection subclass holding them in array.
Anything that reaches inside -- and the C bootstrap does, at four sites --
is reaching for a different place afterwards.

The hierarchy differs.  1983 runs HashedCollection-less: Collection -> Set ->
Dictionary -> IdentityDictionary -> MethodDictionary.  Pharo has
HashedCollection under Collection, with Set and Dictionary as siblings.
SystemDictionary and LiteralDictionary are 1983 classes that inherit from
Dictionary and are frozen, so they inherit whatever this profile provides.

MethodDictionary is the exception that makes the turn thinkable at all.  The
VM reads method dictionaries from C -- tally at instance variable 0, the
value array at 1, keys in the indexed part from word 2 -- and Pharo's
MethodDictionary has exactly that shape, for exactly the reason 1983 did:
one array of selectors and one of methods, rather than thousands of
Associations.  So the one class the interpreter cannot afford to have
change is the one that does not.

HashTableSizesTest runs.  lib/Collections-Compat answers capacities from a
literal table, because the search that builds Pharo's does not finish in a
class initializer's budget, and the test compares the literal's atLeast:
with the search's basicAtLeast: -- which is the check that the literal is
the search's answer.  It was excluded, on the ground that the search does
not finish at all, which it does under -tests' budget in seconds; put back,
it failed, since the literal was not the search's answer, and the literal
is now (Bugs10 TESTS-3).  KeyedTreeTest is excluded because KeyedTree is,
and a test whose subject is absent reports ten failures that say nothing.

Collections-Weak and one file of Collections-Support are loaded here, and
they are the reason the last test passes.
DictionaryTest>>testOtherDictionaryEquality compares Dictionary against every
other dictionary class in the image and names eight of them, three weak.  Its
chain of dependencies was three deep and each link was a real absence rather
than a test to excuse:

  WeakKeyDictionary needs WeakKeyAssociation, which is declared
  `#type : 'ephemeron'' and which the loader refused -- on the ground that a
  single marking pass cannot decide an ephemeron, which was true and was the
  wrong conclusion.  The answer is a fixed point, and a fixed point is a loop
  around the pass rather than a different collector.  It is in om_mt.c now.

  WeakValueDictionary needs WeakValueAssociation, which lives in Pharo's
  Collections-Support and so was missing from our Collections-Weak import.
  One file of that package is imported; see its PROVENANCE.

  WeakArray is superseded here, as in pharo-weak: Pharo's, from
  Collections-Weak, replaces lib/Kernel's.  It was EXCLUDED, and #exclude
  drops a class wherever it comes from, so both providers went and the
  global was nil: WeakSet new, WeakIdentitySet new and WeakArray new: all
  failed with `new:' sent to nil, and WeakOrderedCollection arrayType
  answered nil.  None of this profile's tests uses a WeakSet, so nothing
  said so (Bugs08 BB-7).  #supersede is the mechanism that means `use the
  other one'.

testOtherDictionaryEquality passes.

The package's own tests are loaded here too, Collections-Abstract-Tests
(CollectionRootTest and its kin, which they root on) and
Collections-Unordered-Tests, so the profile proves both that the st2026
suites pass against Pharo's collections and that Pharo's collections pass
their own.  The recorded score is in tests/profiles.expected.

A suite runs its superclasses' tests where Pharo's runs them -- below an
abstract superclass, or when a class asks to, as IdentitySetTest,
SmallDictionaryTest and their kin ask so as to run the whole of SetTest or
DictionaryTest on another class -- and those pass too.  115 of them did not
when they were first run, and each asked for collection protocol every
collection is expected to have: detect:ifFound: and detect:ifFound:ifNone:,
isEmptyOrNil, copyWithAll:, copyWithoutFirst:,
copyWithoutFirstOccurrenceOf:, asMultilineString, a class's protocolNames,
SortedCollection>>addNoSort:, and a `,' and a union: that a SmallDictionary
-- keyed, and not a Dictionary -- could take.  They are in
lib/Collections-Protocol and lib/Kernel-Protocol, the general library,
because they are ordinary collection protocol and not Pharo's alone.
"
Profile {
	#name     : 'pharo-collections',
	#requires : [ 'st2026' ],
	#dialect  : 'closures',
	#exclude   : [ 'ManifestCollectionsUnordered',
	               'OrderedDictionary', 'OrderedIdentityDictionary',
	               'KeyedTree', 'KeyedTreeTest' ],
	#supersede : [ 'Set', 'Dictionary', 'IdentityDictionary', 'IdentitySet',
	               'Bag', 'MethodDictionary', 'WeakArray',
	               'WeakOrderedCollection' ],
	#packages : [ '../pharo/Collections-Unordered',
	              '../pharo/Collections-Weak',
	              '../lib/Collections-Weak-Compat',
	              '../pharo/Collections-Support',
	              '../pharo/Kernel-CodeModel-MethodDictionary',
	              '../lib/Collections-Compat',
	              '../pharo/Collections-Abstract-Tests',
	              '../pharo/Collections-Unordered-Tests',
	              '../lib/Collections-Compat-Tests' ]
}
