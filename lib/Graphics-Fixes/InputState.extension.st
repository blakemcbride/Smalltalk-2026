"
What a plain InputState knows of where a button changed, or of a press
or a click not yet taken: nothing.

The one the system installs is an EdgeInputState, which notes the place
of every mouse button's edge as it takes it in (Bugs10 SIDE-42; its class
comment has the reason).  This answers for any other, so that
InputSensor>>buttonEdgePoint can ask whichever is installed.
"
Extension { #name : 'InputState' }

{ #category : '*Graphics-Fixes' }
InputState >> buttonEdgePoint [
	"Answer the cursor point where a mouse button last changed, or nil if
	 that is not known, which for a plain InputState it never is."

	^nil
]

{ #category : '*Graphics-Fixes' }
InputState >> pendingPress [
	"Answer the press a mouse button made that no controller has taken
	 yet, or nil if none is known, which for a plain InputState none ever
	 is, so that the controllers ask where the pointer is, as in 1983
	 (Bugs10 SIDE-55; EdgeInputState's class comment)."

	^nil
]

{ #category : '*Graphics-Fixes' }
InputState >> pendingClick [
	"Answer the click the red button made that no controller has taken,
	 or nil if none is known, which for a plain InputState none ever is,
	 so that a click means nothing, as in 1983 (Bugs10 SIDE-61 and
	 SIDE-62; EdgeInputState's class comment)."

	^nil
]

{ #category : '*Graphics-Fixes' }
InputState >> pendingClick: aMask [
	"Answer the click of a button aMask names that no controller has
	 taken, or nil if none is known, which for a plain InputState none
	 ever is (Bugs10 SIDE-67; EdgeInputState's class comment)."

	^nil
]

{ #category : '*Graphics-Fixes' }
InputState >> lastClick: aMask [
	"Answer the click last made by a button aMask names, taken or not, or
	 nil if none is known, which for a plain InputState none ever is
	 (Bugs10 SIDE-69; EdgeInputState's class comment)."

	^nil
]

{ #category : '*Graphics-Fixes' }
InputState >> acting [
	"Answer the click controllers are acting on, or nil, which for a plain
	 InputState, which keeps no clicks, it always is (Bugs10 SIDE-67)."

	^nil
]

{ #category : '*Graphics-Fixes' }
InputState >> acting: anAssociation [
	"Note the click controllers are acting on: nothing to note for a plain
	 InputState, which keeps no clicks (Bugs10 SIDE-67)."

	^self
]

{ #category : '*Graphics-Fixes' }
InputState >> wordsTaken [
	"Answer how many input words I have taken, or nil if I do not count
	 them, which a plain InputState does not: it wakes nobody when it
	 takes one, so InputSensor>>waitForInputSince: does not wait on it,
	 and the desktop's loops go round as in 1983 (Bugs10 SIDE-121;
	 EdgeInputState's class comment)."

	^nil
]
