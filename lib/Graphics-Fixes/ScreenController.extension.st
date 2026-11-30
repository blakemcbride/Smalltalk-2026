"
The desktop's menu is opened for a click of yellow on the desktop, as for
a press of it held there (Bugs10 SIDE-67; InputSensor's comment in this
package has the fault).  1983's ScreenController wants control and keeps
it only while it sees yellow held, and a click -- a press and its release
in one instant, which nothing sees held -- held none when it looked, so a
quick click of yellow on the desktop opened no menu.  A click of yellow no
controller has taken counts as the button held here, and
MouseMenuController>>controlActivity acts on it as on a press.
"
Extension { #name : 'ScreenController' }

{ #category : '*Graphics-Fixes' }
ScreenController >> isControlActive [
	"Answer whether the desktop keeps control: as a Controller does, and
	 while yellow is held or has made a click no controller has taken.

	 1983's, with the click (Bugs10 SIDE-67; the comment above)."

	^super isControlActive and: [sensor yellowButtonPressed
		or: [(sensor pendingClick: #yellowButton) notNil]]
]

{ #category : '*Graphics-Fixes' }
ScreenController >> isControlWanted [
	"Answer whether the desktop wants control: as a Controller does, and
	 while yellow is held or has made a click no controller has taken.

	 1983's, with the click (Bugs10 SIDE-67; the comment above)."

	^super isControlWanted and: [sensor yellowButtonPressed
		or: [(sensor pendingClick: #yellowButton) notNil]]
]
