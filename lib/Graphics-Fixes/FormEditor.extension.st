"
FormEditor>>controlActivity, which takes a button only for a press made in
the editor's view (Bugs10 SIDE-60).

1983's asks viewHasCursor once and then reads the buttons under it.  A
press that comes between the question and the button it is read by -- the
input process takes it whenever it outranks the desktop's, which is at any
point of a pass, and a press noted as the pass began is the only one
Controller>>controlLoop asks about (Bugs10 SIDE-55) -- was decided by a
question asked before it existed, about where the pointer was then, and
was taken by the editor wherever it had been made: a press in another
window with a move into the editor in the same instant painted the
editor's brush at the pointer, into the picture the editor accepts.  A
probe that made such a press, at 40@300 with the pointer gone on to
160@160 inside an editor at 100@100, come just after that question had
sixteen pixels of the brush painted.  Each button is read first and then
viewHasCursor, as MouseMenuController>>controlActivity always has and as
ParagraphEditor>>processMouseButtons (Bugs10 SIDE-55) and BitEditor>>
controlActivity (Bugs10 SIDE-59) do, so that a press that comes between
the two is asked about by its own place; the next pass's isControlActive
sends one made elsewhere where it belongs.  dragForm, which moves the
brush with the pointer while no button is down, is sent as before when
the place is in the view, and it ends at once for a press that comes
after that question, leaving the press to the next pass.
"
Extension { #name : 'FormEditor' }

{ #category : '*Graphics-Fixes' }
FormEditor >> controlActivity [
	"Give control to the tool menu if it wants it; otherwise act on the
	 button pressed in the view, or move the brush with the pointer while
	 none is.

	 1983's, with each button read before viewHasCursor is asked about it
	 rather than after (Bugs10 SIDE-60; the comment above)."

	(toolMenu notNil "Galley compatibility" and: [toolMenu isControlWanted])
		ifTrue: [^toolMenu startUp].
	(sensor redButtonPressed and: [self viewHasCursor])
		ifTrue: [^self redButtonActivity].
	(sensor yellowButtonPressed and: [self viewHasCursor])
		ifTrue: [^self yellowButtonActivity].
	(sensor blueButtonPressed and: [self viewHasCursor])
		ifTrue: [^self blueButtonActivity].
	self viewHasCursor ifTrue: [self dragForm]
]
