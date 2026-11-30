"
The form editor's menu of tools, modes and colours, with button pictures
drawn here rather than read from files (Bugs10 SIDE-63).

1983's class>>initialize reads its twenty-one button pictures and the two
frames that mark the colour chosen with Form class>>readFrom:, from Xerox
.form files -- 'select.form.', 'singlecopy.form.' and the rest -- that are
not shipped and are not ours to ship (doc/LICENSING.md), so the bootstrap
skips it (never_initialize in src/boot/bootstrap.c) and FormButtons, the
class variable that holds the pictures, stayed nil.  makeFormEditorMenu,
which FormEditor class>>createOnForm: sends, indexes it, so `FormEditor
createOnForm: aForm', `openOnForm:', `aForm edit' and every example of
FormEditor raised SubscriptOutOfBounds in makeButton: -- nil is not
indexable -- and the form editor could not be opened at all.

Nothing about the pictures needs the files.  Each is a 31 by 31 Form, so
that a button with its one-pixel border fills the 32 pixels 1983's
offsets give it, drawn by makeButtonForms with fills of rectangles: a
dashed frame for select, one square for a single copy and a trail of
them for repeated copies, a line, an arch for a curve, a filled block,
two overlapping squares in each of the four ways a mode combines them, a
checkerboard of magnified bits, a swatch of each of the five tones, lines
for the x and y grids and both for setting them, and an arrow into or out
of a tray for filing a form in or out.  The frames are a three-pixel
border that shows in the white margin round a swatch.  The offsets, the
keys and the buttons that start on are 1983's.  The pictures are this
system's own, not copies of Xerox's.

makeFormEditorMenu, 1983's otherwise, builds them the first time a menu is
made, and makeButtonForms builds every picture and both frames into
temporaries and assigns FormButtons last, so a process that finds it set
finds the frames set too.  Two processes that find it nil at once build
two equal sets and the later assignment stands, the race the GUI's lazily
built state is allowed (doc/CONCURRENCY.md); neither ever sees half a set.
"
Extension { #name : 'FormMenuView' }

{ #category : '*Graphics-Fixes' }
FormMenuView class >> buttonForm: index [
	"Answer the picture of the form editor's button at index, 1 to 21 in
	 the order of 1983's file names (Bugs10 SIDE-63; the comment above)."

	| form fill box line squares tone |
	form := Form extent: 31 @ 31.
	fill := [:origin :extent | form fill: (origin extent: extent) mask: Form black].
	box := [:origin :extent |
		fill value: origin value: extent x @ 1.
		fill value: origin value: 1 @ extent y.
		fill value: origin + (0 @ (extent y - 1)) value: extent x @ 1.
		fill value: origin + ((extent x - 1) @ 0) value: 1 @ extent y].
	line := [:from :to |
		0 to: 40 do: [:t | fill value: from + ((to - from) * t // 40) value: 2 @ 2]].
	squares := [:rule |
		rule = #over ifTrue: [box value: 5 @ 5 value: 14 @ 14. fill value: 12 @ 12 value: 14 @ 14].
		rule = #under ifTrue: [
			fill value: 12 @ 12 value: 14 @ 14.
			form fill: (6 @ 6 extent: 12 @ 12) mask: Form white.
			box value: 5 @ 5 value: 14 @ 14].
		rule = #reverse ifTrue: [
			fill value: 5 @ 5 value: 14 @ 14.
			form fill: (12 @ 12 extent: 14 @ 14) rule: Form reverse mask: Form black].
		rule = #erase ifTrue: [
			fill value: 5 @ 5 value: 14 @ 14.
			form fill: (12 @ 12 extent: 14 @ 14) mask: Form white]].
	tone := [:mask |
		box value: 6 @ 6 value: 19 @ 19.
		form fill: (7 @ 7 extent: 17 @ 17) mask: mask].
	index = 1 ifTrue: [
		5 to: 25 by: 4 do: [:x | fill value: x @ 7 value: 2 @ 1. fill value: x @ 24 value: 2 @ 1].
		7 to: 23 by: 4 do: [:y | fill value: 5 @ y value: 1 @ 2. fill value: 25 @ y value: 1 @ 2]].
	index = 2 ifTrue: [fill value: 11 @ 11 value: 9 @ 9].
	index = 3 ifTrue: [#(5 11 17) do: [:k | fill value: k @ k value: 8 @ 8]].
	index = 4 ifTrue: [line value: 5 @ 24 value: 24 @ 5].
	index = 5 ifTrue: [
		0 to: 19 do: [:t |
			line
				value: (5 + t) @ (5 + ((t - 10) squared // 5))
				value: (6 + t) @ (5 + ((t - 9) squared // 5))]].
	index = 6 ifTrue: [fill value: 6 @ 9 value: 19 @ 13].
	index = 7 ifTrue: [squares value: #over].
	index = 8 ifTrue: [squares value: #under].
	index = 9 ifTrue: [squares value: #reverse].
	index = 10 ifTrue: [squares value: #erase].
	(index = 11 or: [index = 21]) ifTrue: [
		fill value: 5 @ 24 value: 21 @ 2.
		fill value: 5 @ 18 value: 2 @ 6.
		fill value: 24 @ 18 value: 2 @ 6].
	index = 11 ifTrue: [
		fill value: 14 @ 3 value: 3 @ 11.
		0 to: 5 do: [:i | fill value: (10 + i) @ (14 + i) value: (11 - (2 * i)) @ 1]].
	index = 21 ifTrue: [
		fill value: 14 @ 9 value: 3 @ 12.
		0 to: 5 do: [:i | fill value: (10 + i) @ (9 - i) value: (11 - (2 * i)) @ 1]].
	index = 12 ifTrue: [
		box value: 5 @ 5 value: 21 @ 21.
		0 to: 2 do: [:i | 0 to: 2 do: [:j |
			(i + j) odd ifTrue: [fill value: (5 + (7 * i)) @ (5 + (7 * j)) value: 7 @ 7]]]].
	(index between: 13 and: 17) ifTrue: [
		tone value: (Form perform: (#(white lightGray gray darkGray black) at: index - 12))].
	(index = 18 or: [index = 20]) ifTrue: [
		5 to: 25 by: 5 do: [:x | fill value: x @ 5 value: 1 @ 21]].
	(index = 19 or: [index = 20]) ifTrue: [
		5 to: 25 by: 5 do: [:y | fill value: 5 @ y value: 21 @ 1]].
	^form
]

{ #category : '*Graphics-Fixes' }
FormMenuView class >> makeButtonForms [
	"Make the pictures of the form editor's buttons and the frames that
	 mark the colour chosen, and keep them, FormButtons last (Bugs10
	 SIDE-63; the comment above).  The offsets, keys and starting states
	 are 1983's class>>initialize's; the pictures are drawn, not read."

	| offsets keys buttons cache frame |
	offsets := OrderedCollection new: 21.
	#(0 64 96 128 160 192 256 288 320 352 420) do: [:i | offsets addLast: i @ 0].
	#(0 64 96 128 160 192 256 304 352 420) do: [:i | offsets addLast: i @ 48].
	keys := #($a $s $d $f $g $h $j $k $l $; $' $z $x $c $v $b $n $m $, $. $/).
	buttons := OrderedCollection new.
	1 to: 21 do: [:index |
		cache := FormButtonCache new.
		cache form: (self buttonForm: index).
		cache offset: (offsets at: index).
		cache value: (keys at: index).
		"1983's states are the Symbols #true and #false, which is what
		 makeConnections: and makeColorConnections: compare with."
		cache initialState: ((#(3 7 17) includes: index) ifTrue: [#true] ifFalse: [#false]).
		buttons addLast: cache].
	frame := Form extent: 31 @ 31.
	frame fill: (0 @ 0 extent: 31 @ 3) mask: Form black.
	frame fill: (0 @ 28 extent: 31 @ 3) mask: Form black.
	frame fill: (0 @ 0 extent: 3 @ 31) mask: Form black.
	frame fill: (28 @ 0 extent: 3 @ 31) mask: Form black.
	BorderForm := frame.
	SpecialBorderForm := frame deepCopy.
	FormButtons := buttons
]

{ #category : '*Graphics-Fixes' }
FormMenuView >> makeFormEditorMenu [
	"Make the buttons of a form editor's menu.

	 1983's, with the pictures made first if they have not been (Bugs10
	 SIDE-63; the comment above)."

	FormButtons isNil ifTrue: [self class makeButtonForms].
	self makeButton: 1.					"form source"
	self makeConnections: (2 to: 6).		"tools"
	self makeConnections: (7 to: 10).		"modes"
	self makeButton: 11.					"filing in"
	self makeButton: 12.					"bit editing"
	self makeColorConnections: (13 to: 17).		"colors"
	self makeGridSwitch: 18.				"toggle x"
	self makeGridSwitch: 19.				"toggle y"
	self makeButton: 20.					"setting grid"
	self makeButton: 21					"filing out"
]
