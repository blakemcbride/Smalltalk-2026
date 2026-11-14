"
A Boolean is its own answer to mustBeBoolean.
"
Extension { #name : 'Boolean' }

{ #category : '*Kernel-Exceptions' }
Boolean >> mustBeBoolean [
	"Myself.  The interpreter never sends this to true or false -- a
	 conditional jump takes either without asking -- so it arrives only
	 forwarded: a conditional sends mustBeBoolean to a proxy whose class
	 does not reach Object, the proxy does not understand it, and its
	 doesNotUnderstand: hands it to the target (Bugs08 INTERP-6).
	 Object's version would raise NonBooleanReceiver about true; the
	 target answering itself lets the retested jump take its arm, which
	 is what forwarding a condition means."
	^self
]
