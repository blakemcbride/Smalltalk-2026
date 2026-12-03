"
The 1983 Encoder's literal frame on Pharo's Dictionary.

LiteralDictionary keeps two literals apart unless they are the same class
and the same bits (Bugs09 COMP-3), and under these two profiles its
Dictionary is Pharo's, which probes with scanFor: and matches by =, so a
doIt compiled in a context -- by 1983's Encoder -- pushed 2.0 as the
standard literal 2 and 3.0 as an earlier 3 (Bugs11 KERNA-1).
lib/Collections-Compat gives LiteralDictionary a scanFor: with its own
rule.  Loaded by pharo-collections and pharo-weak, the two profiles that
load Collections-Compat, and scored with them in tests/profiles.expected.
"
Class {
	#name : 'LiteralDictionaryCompatTest',
	#superclass : 'TestCase',
	#category : 'Collections-Compat-Tests'
}

{ #category : 'private' }
LiteralDictionaryCompatTest >> evaluateInAContext: aString [
	"aString as a doIt with a context, which 1983's Encoder compiles, as
	 the Debugger's code pane does."
	^Compiler new
		evaluate: aString
		in: thisContext
		to: nil
		notifying: nil
		ifFail: [#failed]
]

{ #category : 'tests' }
LiteralDictionaryCompatTest >> testADoItInAContextKeepsItsLiterals [
	"Each was the SmallInteger, or the literal before it, under these
	 profiles; Compiler evaluate: was right throughout (Bugs11 KERNA-1)."
	| v |
	v := self evaluateInAContext: '2.0'.
	self assert: v class equals: Float.
	self assert: v equals: 2.0.
	v := self evaluateInAContext: '0.0'.
	self assert: v class equals: Float.
	self assert: v printString equals: '0.0'.
	self assert: (self evaluateInAContext: '-0.0') printString equals: '-0.0'.
	v := self evaluateInAContext: '2.0 / 4'.
	self assert: v class equals: Float.
	self assert: v equals: 0.5.
	v := self evaluateInAContext: '{3. 3.0}'.
	self assert: (v collect: [:each | each class]) equals: {SmallInteger. Float}.
	v := self evaluateInAContext: '{#(1). #(1.0)}'.
	self assert: v last first class equals: Float.
	v := self evaluateInAContext: '{0.0. -0.0}'.
	self assert: (v collect: [:each | each printString]) equals: #('0.0' '-0.0').
	self assert: (self evaluateInAContext: '{1.0 class. 2.0 class. -1.0 class}')
		equals: {Float. Float. Float}
]

{ #category : 'tests' }
LiteralDictionaryCompatTest >> testTwoLiteralsThatAreEqualAreTwoKeys [
	"The class rule in the dictionary itself: 2 and 2.0, 0.0 and -0.0,
	 #(1) and #(1.0) are each two keys; 2 and 2 are one (Bugs11
	 KERNA-1)."
	| d |
	d := LiteralDictionary new.
	d at: 2 put: #integer.
	d at: 2.0 put: #float.
	d at: 0.0 put: #zero.
	d at: -0.0 put: #negativeZero.
	d at: #(1) put: #integers.
	d at: #(1.0) put: #floats.
	d at: 2 put: #integerAgain.
	self assert: d size equals: 6.
	self assert: (d at: 2) equals: #integerAgain.
	self assert: (d at: 2.0) equals: #float.
	self assert: (d at: 0.0) equals: #zero.
	self assert: (d at: -0.0) equals: #negativeZero.
	self assert: (d at: #(1.0)) equals: #floats.
	self assert: (d includesKey: 3.0) not.
	d removeKey: 2.
	self assert: (d at: 2.0) equals: #float.
	self deny: (d includesKey: 2)
]
