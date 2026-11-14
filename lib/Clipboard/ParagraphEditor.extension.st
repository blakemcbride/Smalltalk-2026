"
The three editor commands that touch the clipboard, made to touch the
system's as well as the image's.

copySelection and cut are 1983's bodies with one line added: the selection
goes to Clipboard as well as into CurrentSelection.  paste is 1983's body
with one question in the middle: if the system's clipboard holds text, that
is what pastes -- the image's own copy, emphasis and all, when it is still
there, else what somebody copied elsewhere since (Clipboard pasteText) --
and otherwise CurrentSelection is.  So copying inside the image and pasting
inside it keeps its bold and italic, and copying outside and pasting inside
brings the outside text; and the image never pastes something older than
what the desktop has.

These supersede the 1983 methods of the same names, as Keyboard-Map and
Scroll-Wheel supersede theirs; the class variables they use are
ParagraphEditor's own.
"
Extension { #name : 'ParagraphEditor' }

{ #category : '*Clipboard' }
ParagraphEditor >> copySelection [
	"Copy the current selection into the shared buffer, and onto the
	 system's clipboard."

	CurrentSelection := UndoSelection := self selection.
	Clipboard text: CurrentSelection
]

{ #category : '*Clipboard' }
ParagraphEditor >> cut [
	"Cut out the current selection, redisplay the paragraph if necessary,
	 and put what was cut on the system's clipboard."

	self deselect.
	self closeTypeIn.
	self replaceSelectionWith: Text new.
	self selectAndScroll.
	self updateMarker.
	CurrentSelection := UndoSelection copy.
	Clipboard text: CurrentSelection
]

{ #category : '*Clipboard' }
ParagraphEditor >> paste [
	"Paste over the current selection -- at the caret, straight after
	 typing -- what the system's clipboard holds, else the shared buffer.
	 Redisplay if necessary.

	 THE TYPE-IN IS CLOSED FIRST, AND THE CLIPBOARD ASKED AFTER (Bugs08
	 GUI-6).  This chose the clipboard's text into CurrentSelection and
	 only then sent closeTypeIn, which is 1983's end of a run of typing:
	 it makes the characters just typed the shared buffer -- over what
	 had been chosen -- and moves the selection back over them, so that
	 `again' can repeat them.  So text copied in a terminal, a word typed
	 in a workspace, and paste: the word was replaced by itself and left
	 selected, and a second paste, now seeing a clipboard unlike the
	 buffer, replaced the word with the clipboard.  What was typed was
	 lost, and the class comment of Clipboard promises the last thing
	 copied anywhere.

	 Now the type-in is closed before anything is decided, and when the
	 clipboard's text is taken after typing it goes in at the caret, not
	 over the characters closeTypeIn has just selected: startBlock goes
	 back to stopBlock, where the caret was.  Clipboard pasteText tells
	 the image's own copy from another without CurrentSelection, which
	 the typing has just rewritten.  With no clipboard -- no window, or
	 -serve -- it is 1983's paste, type-in and all."

	| caret outside |
	self deselect.
	caret := startBlock stringIndex.
	self closeTypeIn.
	outside := Clipboard pasteText.
	outside notNil ifTrue: [
		CurrentSelection := outside.
		startBlock stringIndex < caret ifTrue: [startBlock := stopBlock copy]].
	self replaceSelectionWith: CurrentSelection.
	self selectAndScroll.
	self updateMarker
]
