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

And the choice holds the mouse and the keyboard while it is up (Bugs11
GUI-5; ModalInput's comment), so that the click that answers it, made in
one instant or slowly, answers it and nothing else.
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
	 desktop (Bugs10 SIDE-107 and SIDE-113; the comment above), and with
	 the choice drawn, run and put away holding the mouse and the
	 keyboard (Bugs11 GUI-5; ModalInput's comment): asked by a process
	 beside the desktop's, a click made in one instant on yes or no was
	 taken by the desktop's search as a click no window wanted, and a slow
	 one reached the window under the choice as well.

	 A question, so asked beside the desktop it waits for any button held
	 to come up before it draws (Bugs11 SIDE-10; ModalInput class>>
	 holdQuestionWhile:)."

	| newChoice |
	newChoice := self new initialize.
	newChoice trueAction: trueAlternative.
	newChoice falseAction: falseAlternative.
	self canAskUser ifFalse: [
		(Warning new signal: messageString) == true
			ifTrue: [newChoice selectTrue]
			ifFalse: [newChoice selectFalse].
		^self].
	ModalInput holdQuestionWhile: [
		BinaryChoiceView openOn: newChoice message: messageString displayAt: aPoint centered: centered]
]
