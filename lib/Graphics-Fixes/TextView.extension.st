"
TextView>>updateRequest, asking for its inset display box rather than
reading the instance variable (Bugs10 SIDE-84).

It was the one method outside View that read View's insetDisplayBox
directly, to grey the text it asks the user about, and the variable is a
cache: nil after the view is unlocked, until something asks for the box,
and, since SIDE-84, the mark of a computation while another process
computes it (View's comment in this package says why).  Either one sent
insetBy: or went to Display reverse:mask: and failed there.  Asked for, it
is computed when it is not there, as every other reader of it already
had it.
"
Extension { #name : 'TextView' }

{ #category : '*Graphics-Fixes' }
TextView >> updateRequest [
	"Answer whether the receiver's text may be replaced: true if it is
	 unchanged, and otherwise what the user answers when asked whether to
	 discard the changes, the text greyed while the question is up.

	 1983's, asking for the inset display box rather than reading the
	 variable, which can be nil or the mark of a computation (Bugs10
	 SIDE-84; the comment above)."

	| cancel box |
	self controller textHasChanged ifFalse: [^true].
	self superView isCollapsed
		ifFalse:
			[box := self insetDisplayBox.
			Display reverse: box mask: Form gray.
			Display reverse: (box insetBy: 4) mask: Form gray].
	cancel := self confirm: 'The text showing has been altered.
Do you wish to discard those changes?'.
	self superView isCollapsed
		ifFalse:
			[box := self insetDisplayBox.
			Display reverse: box mask: Form gray.
			Display reverse: (box insetBy: 4) mask: Form gray].
	^cancel
]
