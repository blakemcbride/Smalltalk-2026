"
BinaryChoice's question, when there is nobody to answer it (Bugs10
SIDE-107).

Object>>confirm: asks whether there is a desktop before it comes here, and
with none signals its question as a resumable Warning; but BinaryChoice
is a class any program can ask directly -- `BinaryChoice message:
'ok?'', its example, the four message: methods that all come to
message:displayAt:centered:ifTrue:ifFalse: -- and that one showed the
choice and ran its controller's loop until a switch was pressed, which
with no desktop -- a bootstrap, an -eval, a -serve worker -- nothing can
press: under -serve it never answered and never raised.  It now asks as
confirm: asks, before it draws anything: a handler that resumes the
Warning with true has said yes and the true alternative is run, and
anything else -- an unhandled Warning resumes with nil -- is no, the
false alternative, which is confirm:'s false.  Each is run as a person's
press runs it, through BinaryChoice>>selectTrue and selectFalse.

`No desktop' is Object>>canAskUser's no, as it is confirm:'s (Bugs10
SIDE-113): the choice takes control itself and needs only a screen, so a
window open for -run is enough to ask on, before the desktop's first
searchForActiveController as after it.
"
Extension { #name : 'BinaryChoice' }

{ #category : '*Graphics-Fixes' }
BinaryChoice class >> message: messageString displayAt: aPoint centered: centered ifTrue: trueAlternative ifFalse: falseAlternative [
	"Answer an instance of me whose question is messageString.  If the
	 user answer is yes, then evaluate trueAlternative.  If the user
	 answer is no, evaluate falseAlternative. If centered, a Boolean, is
	 false, display the view of the instance at aPoint; otherwise display
	 it with its center at aPoint.

	 1983's, with the question asked as confirm: asks it when there is no
	 desktop (Bugs10 SIDE-107 and SIDE-113; the comment above)."

	| newChoice |
	newChoice := self new initialize.
	newChoice trueAction: trueAlternative.
	newChoice falseAction: falseAlternative.
	self canAskUser ifFalse: [
		(Warning new signal: messageString) == true
			ifTrue: [newChoice selectTrue]
			ifFalse: [newChoice selectFalse].
		^self].
	BinaryChoiceView openOn: newChoice message: messageString displayAt: aPoint centered: centered
]
