"
Reading a run of elements by copying it, not by collecting it.

A ReadStream's collection IS the whole collection -- unlike a FileStream's,
which is one page of a file -- so `the next n elements' is a copyFrom:to:
of it and a move of the position, which is what Squeak's ReadStream does.
The inherited versions in PositionableStream build the answer one nextPut:
at a time into a WriteStream on `collection species new:', and for an
OrderedCollection that is an empty collection that refuses at:put:, so
upToEnd, next:, upTo: and nextLine all failed on a stream over one (Bugs3
B46).  WriteStream>>pastEndPut: now grows an OrderedCollection by addLast:,
which cures every one of those; upToEnd and next: are here because for the
common case they are also the right shape, and upTo: and through: because
over a Text the loop also dropped the emphasis, which a nextPut: into a
Text cannot carry (Bugs10 KERNA-7).  copyFrom:to: is index-aware for every
SequenceableCollection, an OrderedCollection's included, and it is one send
where the loop was one per element.

A ReadStream's size is its readLimit and it is empty when that is 0, as its
contents are (Bugs10 KERNA-9).
"
Extension { #name : 'ReadStream' }

{ #category : '*Streams-Protocol' }
ReadStream >> upToEnd [
	"Everything from here to the end, leaving me at the end."
	| result |
	result := collection copyFrom: position + 1 to: readLimit.
	position := readLimit.
	^result
]

{ #category : '*Streams-Protocol' }
ReadStream >> next: anInteger [
	"The next anInteger elements, or as many as are left -- short rather
	 than failing, for the reason PositionableStream>>next: gives.  A
	 request for none, or fewer, answers an empty collection of my kind
	 and moves nothing."
	| end result |
	end := (position + (anInteger max: 0)) min: readLimit.
	result := collection copyFrom: position + 1 to: end.
	position := end.
	^result
]

{ #category : '*Streams-Protocol' }
ReadStream >> upTo: anObject [
	"The elements from here to the next occurrence of anObject, not
	 including it, leaving me after it; everything that is left if it does
	 not occur.

	 PositionableStream's, 1983's, builds the answer one nextPut: at a time
	 into a WriteStream on `collection species new: 64', and for a Text
	 that is a Text whose at:put: stores the character and drops its
	 emphasis: `aText readStream upTo: $d' answered the characters with
	 every run 1, where next: over the same three answered them as they
	 were (Bugs10 KERNA-7).  This finds the occurrence and copies the run
	 before it, as next: and upToEnd do (see the head of this file)."
	| start end |
	start := position + 1.
	end := start.
	[end <= readLimit and: [((collection at: end) = anObject) not]]
		whileTrue: [end := end + 1].
	position := end min: readLimit.
	^collection copyFrom: start to: end - 1
]

{ #category : '*Streams-Protocol' }
ReadStream >> through: anObject [
	"The elements from here to the next occurrence of anObject, including
	 it, leaving me after it; everything that is left if it does not
	 occur.  A copy of the run, as upTo: is and for its reason (Bugs10
	 KERNA-7)."
	| start end |
	start := position + 1.
	end := start.
	[end <= readLimit and: [((collection at: end) = anObject) not]]
		whileTrue: [end := end + 1].
	position := end min: readLimit.
	^collection copyFrom: start to: position
]

{ #category : '*Streams-Protocol' }
ReadStream >> size [
	"How many elements I stream over: my readLimit, as Pharo answers.

	 Neither PositionableStream nor ReadStream had a size, so Object>>size
	 answered -- the number of indexed fields, which for a stream is 0 --
	 and `(ReadStream on: 'abc') size' was 0 where a WriteStream or a
	 ReadWriteStream over the same three characters answered 3: `aStream
	 size - aStream position', the usual how-much-is-left, was negative,
	 and `1 to: aStream size do:' ran no times (Bugs10 KERNA-9).  contents
	 is the elements up to readLimit, and size is how many that is."
	^readLimit
]

{ #category : '*Streams-Protocol' }
ReadStream >> isEmpty [
	"Whether I stream over no elements at all, read or not.

	 PositionableStream>>isEmpty is `position = 0', the question 1983's own
	 callers ask of a WriteStream -- has anything been put on it -- and for
	 a ReadStream the opposite of the truth: a full stream nobody had read
	 said it was empty, and one read to the end said it was not (Bugs10
	 KERNA-9).  Its comment says `Answer whether the receiver has no
	 elements', and a ReadStream's elements are its contents, readLimit of
	 them, whatever its position.  The write streams keep the inherited
	 one."
	^readLimit = 0
]
