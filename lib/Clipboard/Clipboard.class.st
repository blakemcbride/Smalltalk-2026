"
The system's clipboard, from the image's side: what the rest of the desktop
has copied, and what this image puts there for the rest of the desktop to
paste.

    Clipboard text            a String, or nil when there is nothing or no window
    Clipboard text: aString   true when it went, false when there is no window
    Clipboard isAvailable     whether there is a window at all

1983's text editor had a clipboard of its own -- CurrentSelection, a class
variable of ParagraphEditor -- and nothing outside the image could see it
or fill it.  That was the whole of the world then.  Now a workspace sits
beside a terminal and a browser, and a selection has to cross: copy and
cut in any text pane put the selection here as well (ParagraphEditor's
copySelection and cut, in this package), and paste takes what is here when
there is anything, so the last thing copied anywhere is what pastes,
whichever side of the window it was copied on.

Line ends are translated: the image ends a line with CR, the rest of the
world with LF (or CR LF), and text going out gets LF while text coming in
gets CR, so a method pasted from an editor compiles and a method copied out
reads as lines.  Nothing else is translated.  The image's strings are
bytes, and the system's clipboard is UTF-8, so a character outside ASCII
pasted in arrives as the bytes of its encoding; a curly quote is three of
them.  Turning those into something the compiler accepts is the author's
job, as it was the reader's.

Under -serve there is no window, and under a headless build no SDL, and
then text answers nil and text: answers false, and the editor is left with
its own buffer -- which is 1983's behaviour, unchanged.  Primitive 210 is
the whole of the VM's side.

LastPut is the text the image itself put here last, emphasis and all, so
that paste can tell the image's own copy from one made elsewhere without
asking ParagraphEditor's CurrentSelection, which typing rewrites (Bugs08
GUI-6; see pasteText) -- held as a pair, the text and the characters the
clipboard gives back for it once the line ends have gone out and come in
again (Bugs09 GUI-3).  One pointer, stored and read whole: two processes
copying at once leave one of their pairs there, and a paste matches the
pair against the clipboard, so it never answers one copy's text for the
other's characters.
"
Class {
	#name : 'Clipboard',
	#superclass : 'Object',
	#classVars : [ 'LastPut' ],
	#category : 'Clipboard'
}

{ #category : 'private' }
Clipboard class >> primCommand: commandInteger with: anObject [
	"The one primitive: 0 is there a window, 1 the text or nil, 2 put a
	 String.  A failed primitive -- an argument of the wrong kind -- is
	 nil, which every sender reads as `not available'.  Its 3, whether a
	 window can ever open in this run, is InputSensor>>canHaveUser's and
	 not the clipboard's (Bugs10 SIDE-117)."

	<primitive: 210>
	^nil
]

{ #category : 'testing' }
Clipboard class >> isAvailable [
	"Whether there is a window, and so a clipboard behind it."

	^(self primCommand: 0 with: nil) == true
]

{ #category : 'accessing' }
Clipboard class >> text [
	"What is on the system's clipboard, with its line ends made the
	 image's; nil when there is nothing, or no window."

	| outside |
	outside := self primCommand: 1 with: nil.
	outside isNil ifTrue: [^nil].
	^self fromOutside: outside
]

{ #category : 'accessing' }
Clipboard class >> text: aStringOrText [
	"Put the text on the system's clipboard, with its line ends made the
	 world's.  Answer whether it went: false when there is no window, and
	 false for text holding a NUL.

	 The system's clipboard is a C string and cannot hold a NUL, so the
	 primitive refuses such text -- it used to cut it short at the NUL,
	 and paste then took the stub for something copied elsewhere and
	 pasted it in place of the whole selection the image had copied
	 (Bugs5 GUI-4).  Refused is not enough by itself: whatever was on the
	 clipboard before would still be there, newer-looking than the
	 selection, and paste would bring that back instead.  So the clipboard
	 is emptied, which is what paste reads as `nothing from outside', and
	 the editor's own buffer is what pastes, NUL and all."

	| outside |
	outside := self toOutside: aStringOrText asString.
	(outside includes: (Character value: 0)) ifTrue:
		[LastPut := nil.
		 self primCommand: 2 with: ''.
		 ^false].
	(self primCommand: 2 with: outside) == true ifFalse: [^false].
	LastPut := Array with: aStringOrText with: (self fromOutside: outside).
	^true
]

{ #category : 'accessing' }
Clipboard class >> pasteText [
	"What paste should paste from here, as a Text: nil when there is
	 nothing, or no window; the text the image put here itself, emphasis
	 and all, when the system's clipboard still holds those characters;
	 and otherwise what somebody copied elsewhere since (Bugs08 GUI-6).

	 The clipboard's text is matched against what the image's copy comes
	 back as, not against the copy.  Line ends are translated both ways
	 -- CR out as LF, LF and CR LF in as CR -- and the two are inverses
	 only for text whose lines end in CR alone, so a copy holding a CR LF
	 came back as CR CR and one holding a bare LF as CR, neither matched,
	 and paste took the clipboard's text for something copied elsewhere:
	 not the characters copied, and none of their emphasis.  Text from
	 outside -- a file read whole, an HTTP reply's headers, a JSON string
	 -- holds those line ends, and copying one from a print-it into a
	 workspace pasted a header block with a blank line after every header
	 (Bugs09 GUI-3).  Matching the translated form on both sides also
	 holds where the system adds CRs of its own on the way, as Windows
	 may."

	| outside mine |
	outside := self text.
	(outside isNil or: [outside isEmpty]) ifTrue: [^nil].
	mine := LastPut.
	(mine notNil and: [(mine at: 2) = outside]) ifTrue: [^(mine at: 1) asText].
	^outside asText
]

{ #category : 'translating' }
Clipboard class >> fromOutside: aString [
	"LF, and CR LF, become CR: the image's line end."

	| out cr lf i c |
	cr := Character value: 13.
	lf := Character value: 10.
	out := WriteStream on: (String new: aString size).
	i := 1.
	[i <= aString size] whileTrue: [
		c := aString at: i.
		c = cr
			ifTrue: [
				out nextPut: cr.
				(i < aString size and: [(aString at: i + 1) = lf]) ifTrue: [i := i + 1]]
			ifFalse: [out nextPut: (c = lf ifTrue: [cr] ifFalse: [c])].
		i := i + 1].
	^out contents
]

{ #category : 'translating' }
Clipboard class >> toOutside: aString [
	"CR becomes LF: what every editor and terminal outside expects."

	| cr lf |
	cr := Character value: 13.
	lf := Character value: 10.
	^aString asString collect: [:c | c = cr ifTrue: [lf] ifFalse: [c]]
]
