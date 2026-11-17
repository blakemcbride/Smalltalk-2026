"
A SmallInteger's hash, mixed, where Pharo's hashed collections are the ones
in use.

Pharo's Set, Dictionary, IdentitySet, IdentityDictionary, Bag and the weak
collections built on them choose a slot as `anObject hash \\ array size + 1'
(identityHash for the identity ones) and probe linearly from there, and
SmallInteger>>hash and identityHash are the number itself.  So the integers
1 to n fill one unbroken run of slots, whatever the table's prime size, and
removing one walks the rest of the run through fixCollisionsFrom:, a scanFor:
per element: n removals in ascending order are n squared over two probes.
It is Pharo's own algorithm, and Pharo is quadratic here too -- but there the
walk is compiled and costs nanoseconds a step, and here it is interpreted at
about a microsecond and a half, so the sizes at which it is felt are a
hundred times smaller.  8,000 Set>>remove:s took 47 s, 8,000
Dictionary>>removeKey:s over a minute, `aSet difference:' of 8,000 integers
33 s, removeAllSuchThat: 22 s, and IdentitySet, IdentityDictionary, Bag,
WeakSet and WeakKeyDictionary the same (Bugs08 KERNA-9).  The base profile
was cured of exactly this by Bugs3 B33, which mixes the hash in
Set>>findElementOrNil: before it picks a bucket; the profiles that
substitute Pharo's collections put it back.

The mix is in the HASH here rather than in the probe, and that is not a
matter of taste.  Pharo's own tests pin the probe: DictionaryTest and every
class that runs it assert that scanFor: of an empty dictionary answers
`key hash \\ array size + 1', and WeakIdentityKeyDictionaryTest builds
objects whose `hash \\ capacity' lands at the end of the table and asserts
which slot each went to.  A probe that mixed would fail all of them, for a
change that was never about where a Symbol or an Object goes.  Mixing the
integer's hash leaves every probe exactly Pharo's and changes only the
numbers that were the trouble.

The arithmetic is Set>>findElementOrNil:'s in lib/Collections-Protocol, for
the reason given there: the high bits folded into the low thirty, the thirty
multiplied by 2^32 / phi, and the low sixteen bits of the product dropped, so
that a run of consecutive integers -- or of multiples of a power of two --
spreads over the whole table.  It stays SmallInteger arithmetic.

= between numbers still agrees with hash: an integral Float and a Fraction
hash through `self truncated hash' and asFloat's, which come here.  And
identityHash answers the same number, because a SmallInteger's identity is
its value; basicIdentityHash is left as the raw value, since MethodDictionary
probes with that and the virtual machine reads method dictionaries in C.

Only profiles/pharo-collections and pharo-weak load this package.  Every
other profile keeps the number itself as the hash, and its 1983 collections
mix it in the probe.
"
Extension { #name : 'SmallInteger' }

{ #category : '*Collections-Compat' }
SmallInteger >> hash [
	"Me, mixed so that consecutive numbers spread over a table.  See the
	 comment above (Bugs08 KERNA-9)."
	^((self + (self bitShift: -30) bitAnd: 16r3FFFFFFF) * 16r9E3779B1) bitShift: -16
]

{ #category : '*Collections-Compat' }
SmallInteger >> identityHash [
	"My hash: my identity is my value, and Pharo's IdentitySet and
	 IdentityDictionary choose a slot from this.  See the comment above."
	^self hash
]
