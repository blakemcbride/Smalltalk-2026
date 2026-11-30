"
A press belongs to the pane where it was made (Bugs10 SIDE-55;
Controller's comment in this package has the fault and the fix).

controlActivity sends redButtonActivity for a click in the view, as for a
red press there (Bugs10 SIDE-62).  1983's sends it only while it sees red
held, and a click -- a press of red and its release in one instant, which
nothing sees held -- is never held when it looks, so a quick click on a
list item selected nothing: a probe that clicked so on the third item of
a list, in a window not in control, selected none.  redButtonActivity is
the list's selection (ListController's and SelectionInListController's,
which select the item where red came up, the click's own release) and,
in a window or any controller without a red menu, 1983's hand-down to the
pane under the place, which a click needs as much as a press: the pane
asks about the click where it went down, as about a press (InputSensor>>
controlPoint), and acts on it.  The click is marked taken once that has
run, so that no later pass, here or in a pane, takes it again -- a list
that selected the item twice would take the second for a click on the
item selected and deselect it.  A bit editor, whose red button is its
controlActivity and not its redButtonActivity, writes this out rather
than sending it (BitEditor>>controlActivity).

A red press that redButtonActivity has run for is marked taken as it
returns, for the same reason.  A press is a click once it comes up
untaken, and Controller>>controlLoop marks the press a pass knew of only
once the pass is over; a press that came while the pass ran was not
noted by it, so a list that took such a press and let it go inside its
activity left it pending as a click, and the next pass selected again --
deselecting what the press had just selected.  A press that anything
saw held is not a click when it comes up (EdgeInputState>>mouseButtons),
and the list's activity sees it held, mouseButtons taking back a press
it answers held whose release was taken as it asked (Bugs10 SIDE-66);
the mark stays, since the press is the activity's to let go of.
The click is the press, the same object, so marking the press takes the
click with it; and the press is read with controlPress, which answers it
as the click once it has come up, so that one let go between the
button's question and this read is marked all the same.  ParagraphEditor>>processMouseButtons, the
scroll loop (ScrollController>>scroll) and BitEditor>>controlActivity
read and mark the press they act on in the same way.

And a click of yellow or blue in the view is that button's activity, as
a press of it held there is (Bugs10 SIDE-67; InputSensor's comment in
this package has the fault).  The activity runs inside InputSensor>>
actOnClick:by:during:, so that the menu it opens takes the click, and a
pass sent from inside it -- a window with no yellow menu passing control
to its pane, a list with none flashing and passing it on -- finds it
acted on here already and does not act on it again.  And a controller
acts on such a click only while it keeps control for it: a pane gives
control up for a click of blue, so that its window opens its menu, and
one that came in during the pane's pass, after the question that would
have sent it back, was taken by the pane's empty blue activity and lost,
where a press held there is let alone by it and seen by the window on
the next pass.
"
Extension { #name : 'MouseMenuController' }

{ #category : '*Graphics-Fixes' }
MouseMenuController >> controlActivity [
	"Offer the menu of the button pressed in the view, or the activity of
	 the button that made a click in the view; otherwise pass control on.

	 1983's, with the click, and with a red press marked taken once its
	 activity has run (Bugs10 SIDE-62; the comment above); and with the
	 clicks of yellow and blue (Bugs10 SIDE-67; the comment above)."

	| press click |
	sensor redButtonPressed & self viewHasCursor ifTrue: [
		press := sensor controlPress.
		self redButtonActivity.
		^sensor pressTaken: press].
	sensor yellowButtonPressed & self viewHasCursor
		ifTrue: [^self yellowButtonActivity].
	sensor blueButtonPressed & self viewHasCursor
		ifTrue: [^self blueButtonActivity].
	click := sensor pendingClick.
	(click notNil and: [view containsPoint: click key]) ifTrue: [
		self redButtonActivity.
		^sensor pressTaken: click].
	click := sensor clickToActOn: #yellowButton by: self.
	(click notNil and: [(view containsPoint: click key) and: [self isControlActive]]) ifTrue: [
		^sensor actOnClick: click by: self during: [self yellowButtonActivity]].
	click := sensor clickToActOn: #blueButton by: self.
	(click notNil and: [(view containsPoint: click key) and: [self isControlActive]]) ifTrue: [
		^sensor actOnClick: click by: self during: [self blueButtonActivity]].
	super controlActivity
]

{ #category : '*Graphics-Fixes' }
MouseMenuController >> isControlActive [
	"Answer whether the receiver keeps control: while the place a press is
	 decided by is inside its view.

	 1983's, asking about the place of a press not yet taken rather than
	 the pointer as it is (Bugs10 SIDE-55; Controller's comment)."

	^view containsPoint: sensor controlPoint
]
