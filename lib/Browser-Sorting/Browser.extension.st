"
The two browser panes that were in creation order are in alphabetical order.

Of the browser's four list panes only two were ever out of alphabetical
order, and the reason is one method in Categorizer.  classify:under: walks
the elements of a category and inserts the new one where it belongs, so the
classes in a system category and the selectors in a protocol come out sorted
and have since 1983.  Categories themselves are appended:
addCategory:before: puts a new one at the end unless somebody names the one
it goes in front of.  That is why the system category list reads
Kernel-Objects, Kernel-Classes, ... Interface-Browser, and why a class's
protocols read initialization, accessing, ... private.

That order is deliberate, and it is also the order a file out is written in
-- fileOutOn: walks `self organization categories' and writes a
`methodsFor:' chunk for each -- so it stays where it is.  What changes is
what the two panes display: the list is sorted on its way to the view and
nothing else is touched, which means an existing file out is byte for byte
what it was.

Sorting only the display is safe because a SelectionInListView finds its
highlighted row by matching what the model answers against the list rather
than by index -- `itemList findFirst: [:x | x = item]' in list: -- so the
selection follows the row it is on rather than the position it was at.

classList is not sorted.  Its ordinary answer is already sorted, and its
other one, the list a spawned hierarchy browser shows, is in superclass
order on purpose; that one is overridden here for another reason, given in
the method.
"
Extension { #name : 'Browser' }

{ #category : '*Browser-Sorting' }
Browser >> categoryList [
	"The system categories, alphabetically.  1983 answers `organization
	 categories', which is the order they were created in."

	^organization categories asSortedCollection asArray
]

{ #category : '*Browser-Sorting' }
Browser >> protocolList [
	"The selected class's protocols, alphabetically.  1983's method with the
	 list sorted on the way out."

	className == nil ifTrue: [^nil].
	^self selectedClass organization categories asSortedCollection asArray
]

{ #category : '*Browser-Sorting' }
Browser >> classList [
	"1983's, with a hierarchy made of classes only.

	 A spawned hierarchy browser lists, by name, the selected class's
	 superclasses and its allSubclasses.  For Object, Behavior,
	 ClassDescription and Class, allSubclasses holds every metaclass too
	 -- `Object class superclass' is Class, and the subclass graph has
	 that link (Bugs08 FILES-14) -- and a metaclass's name, `Foo class',
	 is not a global: choosing one sent `Smalltalk at:' a name it does
	 not hold.  So the list is classes only, as it is for every other
	 class, and the browser's class switch reaches each metaclass.  The
	 hierarchy is the class's even when its class side is showing; 1983
	 walked the metaclass chain then, which lists Class, ClassDescription
	 and Behavior among the superclasses and metaclass names below."
	| class |
	category == nil ifTrue: [^nil].
	category = '**Hierarchy**' ifTrue: [
		class := self selectedClass.
		class isMeta ifTrue: [class := class soleInstance].
		^((class withAllSuperclasses reverse , class allSubclasses)
			reject: [:each | each isMeta])
				collect: [:each | each name]].
	^organization listAtCategoryNamed: category
]
