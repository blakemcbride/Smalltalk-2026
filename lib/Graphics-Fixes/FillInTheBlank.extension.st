"
FillInTheBlank's questions, when there is nobody to answer them (Bugs10
SIDE-107).

Every request: comes to request:displayAt:centered:action:initialAnswer:
useCRController:, which shows the prompt and runs its controller's loop
until the answer is accepted, and with no desktop -- a bootstrap, an
-eval, a -serve worker -- nothing can type one: `FillInTheBlank request:
'name?'' under -serve, Text fromUser, and every request: and request:
initialAnswer: never answered and never raised, the loop yielding for as
long as the server ran, where confirm: answers at once.  And message:
displayAt:centered:action:initialAnswer:, which opens the prompt as a
window and hands it to the desktop -- ControlManager>>scheduleActive:,
whose last act is to terminate the process that asked, the desktop's
own in 1983 -- ended the process that asked, with no answer, no error and
no word: under -eval, `every process is blocked'.

A prompt is a question with an answer that means `never mind', the empty
String, which every sender already tests for (Prompt-Cancel's comment
says why); so it is Object>>confirm:'s rule and not Sensor waitButton's
(InputSensor's comment in this package says where the two part).  With
no desktop both of these signal a resumable Warning whose text is the
question, before they draw anything; a handler that resumes it with a
String has typed that String, and the action is run with it as accept
runs it.  Unhandled, the Warning says so on standard error and resumes
with nil, and the action is run with the empty String, as cancel runs
it -- not with the initial answer, which a person would have had to
accept, and which an unanswered question has not.  Anything that is not
a String is the empty String too.

request: asks Object>>canAskUser (Bugs10 SIDE-113): its prompt runs its
own controller's loop until the answer is accepted and needs only a
screen, so a window open for -run is enough to ask on, and a request:
under -run before the desktop's first searchForActiveController -- by a
start-up before its control loop -- answered the empty String with a
Warning while the person sat at the window.  message:...  hands its
window to the desktop, and still asks canOpenUserInterface: before the
desktop runs there is nobody to hand it to.

1983's bodies follow the test unchanged, but for request:'s prompt, which
holds the mouse and the keyboard while it is up (Bugs11 GUI-7; ModalInput's
comment says why).
"
Extension { #name : 'FillInTheBlank' }

{ #category : '*Graphics-Fixes' }
FillInTheBlank class >> request: messageString displayAt: aPoint centered: centered action: aBlock initialAnswer: aString useCRController: useCRController [
	"Answer an instance of me whose question is messageString.  Once the
	 user provides an answer, then evaluate aBlock. If centered, a
	 Boolean, is false, display the view of the instance at aPoint;
	 otherwise display it with its center at aPoint.

	 1983's, after asking whether there is anybody to answer (Bugs10
	 SIDE-107 and SIDE-113; the comment above), and with the prompt
	 drawn, run and put away holding the mouse and the keyboard (Bugs11
	 GUI-7; ModalInput's comment): asked by a process beside the
	 desktop's, the keys typed for it were dealt out between it and the
	 window under it, whose loop read the same queue.

	 A question, so asked beside the desktop it waits for any button held
	 to come up before it draws (Bugs11 SIDE-10; ModalInput class>>
	 holdQuestionWhile:)."

	| newBlank fillInView savedArea |
	self canAskUser ifFalse: [
		^self answerWithoutUser: messageString action: aBlock].
	newBlank := self new initialize.
	newBlank action: aBlock.
	newBlank contents: aString.
	fillInView :=
		FillInTheBlankView
			on: newBlank
			message: messageString
			displayAt: aPoint
			centered: centered
			useCRController: useCRController.
	ModalInput holdQuestionWhile: [
		savedArea := Form fromDisplay: fillInView displayBox.
		fillInView display.
		fillInView controller centerCursorInView.
		fillInView controller startUp.
		fillInView release.
		savedArea displayOn: Display at: fillInView viewport topLeft]
]

{ #category : '*Graphics-Fixes' }
FillInTheBlank class >> message: messageString displayAt: aPoint centered: centered action: aBlock initialAnswer: aString [
	"Answer an instance of me whose question is messageString.  Once the
	 user provides an answer, then evaluate aBlock. If centered, a
	 Boolean, is false, display the view of the instance at aPoint;
	 otherwise display it with its center at aPoint.

	 1983's, after asking whether there is anybody to answer (Bugs10
	 SIDE-107; the comment above): with no desktop the window it opens
	 was handed to nobody and the process that asked was terminated."

	| newBlank |
	self canOpenUserInterface ifFalse: [
		^self answerWithoutUser: messageString action: aBlock].
	newBlank := self new initialize.
	newBlank action: aBlock.
	newBlank contents: aString.
	FillInTheBlankView
		openOn: newBlank
		message: messageString
		displayAt: aPoint
		centered: centered
]

{ #category : '*Graphics-Fixes' }
FillInTheBlank class >> answerWithoutUser: messageString action: aBlock [
	"Ask messageString with no desktop to ask it on, and run aBlock with
	 the answer (Bugs10 SIDE-107; the comment above): a resumable Warning
	 whose resumption, if a String, is the answer, and the empty String,
	 `never mind', otherwise -- an unhandled one among them.  Answers me,
	 as the two methods that send this do."

	| answer |
	answer := Warning new signal: messageString.
	answer isString ifFalse: [answer := ''].
	aBlock isNil ifFalse: [aBlock value: answer]
]
