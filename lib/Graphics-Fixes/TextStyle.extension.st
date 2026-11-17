"
TextStyle's face look-ups take an emphasis code past the end of the font
array the way fontAt: does, as the font it displays as.

1983's default style had a dozen fonts and its editor's control-digit keys
pick any of twelve by number -- ParagraphEditor>>changeEmphasis: stores the
code with no upper check.  The style this system builds has four.
fontAt: clamps a code past the end to the last font, so text carrying
emphasis 5 to 12 composes and displays and nothing looks wrong; but the
face keys -- bold, italic, underline, plain, which emphasisDefault:keyedTo:
runs -- hand the code to fontFor:face:, underlinedFontFor: and
unUnderlinedFontFor:, which indexed fontArray directly.  So Ctrl-5, a
character, then Ctrl-b raised `subscript is out of bounds: 5' in a
notifier, in any text pane, and the character typed after it was lost with
the abandoned activation (Bugs08 GUI-8).

Here each of the three looks the code up through fontIndexFor:, which
clamps it as fontAt: does, so the face found is the face of the font the
user is looking at.  The digit keys still store the code they name: under
a style with twelve fonts it means the twelfth.
"
Extension { #name : 'TextStyle' }

{ #category : '*Graphics-Fixes' }
TextStyle >> fontIndexFor: fontIndex [
	"The index in fontArray of the font an emphasis code displays as: the
	 code itself when the array has it, the last font for a code past the
	 end, the first for one below 1 -- what fontAt: answers the font of.
	 See the comment above."
	fontIndex > fontArray size ifTrue: [^fontArray size].
	fontIndex < 1 ifTrue: [^1].
	^fontIndex
]

{ #category : '*Graphics-Fixes' }
TextStyle >> fontFor: emphasisCode face: face [
	"Answer the index of the font of the same family, size and non-face
	 emphasis as the one emphasisCode displays as, in the given face; that
	 font's own index when the style has no such face.  1983's indexed
	 fontArray with the code as it came; see the comment above."
	| fontIndex currentFont currentFamilySizeFace family size emphasis newFamilySizeFace |
	fontIndex := self fontIndexFor: emphasisCode.
	currentFamilySizeFace := (currentFont := fontArray at: fontIndex) familySizeFace.
	family := currentFamilySizeFace at: FamilyName.
	size := currentFamilySizeFace at: PointSize.
	emphasis := currentFont emphasis.
	1 to: fontArray size do: [:faceFontIndex |
		newFamilySizeFace := (currentFont := fontArray at: faceFontIndex) familySizeFace.
		((family = (newFamilySizeFace at: FamilyName)
			and: [size = (newFamilySizeFace at: PointSize)])
			and: [face = (newFamilySizeFace at: Face)
			and: [(emphasis bitAnd: NonFaceEmphasisMask) =
					(currentFont emphasis bitAnd: NonFaceEmphasisMask)]])
				ifTrue: [^faceFontIndex]].
	^fontIndex
]

{ #category : '*Graphics-Fixes' }
TextStyle >> underlinedFontFor: emphasisCode [
	"Answer the index of the underlined font of the same name and the same
	 sub- and superscripting as the one emphasisCode displays as; that
	 font's own index when there is none.  See the comment above."
	| fontIndex name thisFont underlinedFont |
	fontIndex := self fontIndexFor: emphasisCode.
	name := (thisFont := fontArray at: fontIndex) name.
	1 to: fontArray size do: [:underlinedFontIndex |
		(underlinedFont := fontArray at: underlinedFontIndex) name = name
			ifTrue: [
				((underlinedFont emphasis bitAt: UnderlinedBit) = 1
					and: [(thisFont emphasis bitAnd: SubSuperscriptMask) =
							(underlinedFont emphasis bitAnd: SubSuperscriptMask)])
					ifTrue: [^underlinedFontIndex]]].
	^fontIndex
]

{ #category : '*Graphics-Fixes' }
TextStyle >> unUnderlinedFontFor: emphasisCode [
	"Answer the index of the font without underlining of the same name and
	 the same sub- and superscripting as the one emphasisCode displays as;
	 that font's own index when there is none.  See the comment above."
	| fontIndex name thisFont unUnderlinedFont |
	fontIndex := self fontIndexFor: emphasisCode.
	name := (thisFont := fontArray at: fontIndex) name.
	1 to: fontArray size do: [:unUnderlinedFontIndex |
		(unUnderlinedFont := fontArray at: unUnderlinedFontIndex) name = name
			ifTrue: [
				((unUnderlinedFont emphasis bitAt: UnderlinedBit) = 0
					and: [(thisFont emphasis bitAnd: SubSuperscriptMask) =
							(unUnderlinedFont emphasis bitAnd: SubSuperscriptMask)])
					ifTrue: [^unUnderlinedFontIndex]]].
	^fontIndex
]
