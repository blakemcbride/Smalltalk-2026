"
What a plain InputState knows of where a button changed: nothing.

The one the system installs is an EdgeInputState, which notes the place
of every mouse button's edge as it takes it in (Bugs10 SIDE-42; its class
comment has the reason).  This answers for any other, so that
InputSensor>>buttonEdgePoint can ask whichever is installed.
"
Extension { #name : 'InputState' }

{ #category : '*Graphics-Fixes' }
InputState >> buttonEdgePoint [
	"Answer where the pointer was when a mouse button last changed, or nil
	 if that is not known, which for a plain InputState it never is."

	^nil
]
