"
One prepared statement, and the cursors made from it.

A DbCommand is what you get from DbConnection>>newCommand, and it exists so
that SQL sent many times is PREPARED once.  Preparing is a round trip and a
parse on the server; a loop that inserts ten thousand rows through a command
pays for that once rather than ten thousand times, and the difference is not
subtle.

ONE CURSOR AT A TIME, because ODBC gives one result set per statement handle.
Opening a second closes the first, and the class says so rather than letting
the driver produce a diagnostic about a statement in the wrong state.  A
caller who wants two open at once wants two commands, which is what
newCommand is for.

THE SQL IS REMEMBERED so that running the same text again reuses the plan and
running different text re-prepares.  That is Kiss's `prevsql' check and it is
what makes a command usable as a general-purpose executor without the caller
having to know whether the statement it is holding matches what it is about
to ask.
"
Class {
	#name : 'DbCommand',
	#superclass : 'Object',
	#instVars : [ 'connection', 'statement', 'sql', 'cursor' ],
	#category : 'Database'
}

{ #category : 'instance creation' }
DbCommand class >> on: aConnection [
	^self new setConnection: aConnection
]

{ #category : 'private' }
DbCommand >> setConnection: aConnection [
	connection := aConnection
]

{ #category : 'accessing' }
DbCommand >> connection [
	^connection
]

{ #category : 'accessing' }
DbCommand >> sql [
	^sql
]

{ #category : 'private' }
DbCommand >> prepare: sqlString [
	"Answer a statement for this SQL, preparing only if it is new.

	 Comparing the text rather than trusting the caller: a command is often
	 held by code that runs several different statements through it, and
	 reusing a plan for the wrong SQL is not an error the database can
	 catch -- the parameters would simply go to the wrong places."

	connection isNil ifTrue: [
		"After close, as every other use-after-close here is answered
		 (Bugs6 FILES-10); it was `handle' sent to nil."
		^DbError signal: 'this command has been closed'].
	self closeCursor.
	(statement notNil and: [sql = sqlString]) ifTrue:
		[Odbc clearParameters: statement.
		 ^statement].
	self closeStatement.
	sql := sqlString.
	statement := Odbc connection: connection handle prepare: sqlString.
	^statement
]

{ #category : 'private' }
DbCommand >> bindAll: anArrayOfValues [
	"Bind the arguments, one-relative, in the order the ?s appear.

	 Dates and times are told apart HERE, by their class, rather than in the
	 primitive.  The primitive sees an Array of three integers and cannot
	 know whether it is a date; a Date knows perfectly well that it is one."

	anArrayOfValues keysAndValuesDo:
		[:i :value | self bind: i to: value].
	^self
]

{ #category : 'private' }
DbCommand >> bind: index to: value [
	(value isKindOf: Date) ifTrue:
		[^Odbc statement: statement bind: index toDate: value].
	(value isKindOf: Time) ifTrue:
		[^Odbc statement: statement bind: index toTime: value].
	(value isKindOf: DbTimestamp) ifTrue:
		[^Odbc statement: statement bind: index toTimestamp: value].
	"A Fraction is an exact number the database has no exact form for in a
	 parameter, so it goes as its digits -- which every database will read
	 back into its own DECIMAL without going through a binary float on the
	 way.  Every digit, whenever it has a decimal form; see digitsOf:."
	(value isKindOf: Fraction) ifTrue:
		[^Odbc statement: statement bind: index to: (self digitsOf: value)].
	^Odbc statement: statement bind: index to: value
]

{ #category : 'private' }
DbCommand >> digitsOf: aFraction [
	"A Fraction as the characters a DECIMAL column will accept: exactly,
	 whenever it has an exact decimal form, and rounded to 38 places when
	 it has none.

	 EXACT WHEN IT CAN BE (Bugs08 FILES-17).  This multiplied every
	 Fraction by 10^12 and rounded, on the grounds that twelve places was
	 past every scale a column declares -- which it is not: PostgreSQL's
	 NUMERIC takes a scale up to a thousand, SQL Server's DECIMAL 38,
	 MySQL's 30, Oracle's NUMBER 127, and eighteen places is the everyday
	 scale of token amounts and of rate and conversion columns.  So a
	 value read exactly from a NUMERIC(38,18) and written back stored a
	 different number, 1/10^18 and -1/10^13 were bound as 0, and nothing
	 said so -- the failure the package's exact decimals exist to
	 prevent.  A Fraction whose denominator has no prime factor but 2 and
	 5, which is every one Odbc class>>numberFromDigits: makes, has a
	 terminating decimal expansion with as many places as the larger of
	 the two exponents, and it is written with exactly those places and
	 no rounding.

	 ONLY A FRACTION WITH NO SUCH FORM IS ROUNDED.  One third has no
	 decimal form at any length, so it is rounded half away from zero to
	 38 places: the largest precision SQL Server and Oracle declare, and
	 more than DB2's or MySQL's largest scale, so a column of any of them
	 rounds it again to its own scale from digits it could not have held
	 anyway.  A caller who wants a column's own rounding rule rounds
	 first -- (x roundTo: 1/100) is exact again."

	| denominator twos fives places scaled digits point |
	denominator := aFraction denominator.
	twos := 0.
	[denominator even] whileTrue: [denominator := denominator // 2. twos := twos + 1].
	fives := 0.
	[denominator \\ 5 = 0] whileTrue: [denominator := denominator // 5. fives := fives + 1].
	places := denominator = 1 ifTrue: [twos max: fives] ifFalse: [38].
	scaled := (aFraction * (10 raisedTo: places)) rounded.
	digits := scaled abs printString.
	[digits size <= places] whileTrue: [digits := '0', digits].
	point := digits size - places.
	digits := (digits copyFrom: 1 to: point), '.',
		(digits copyFrom: point + 1 to: digits size).
	[digits last = $0] whileTrue: [digits := digits copyFrom: 1 to: digits size - 1].
	digits last = $. ifTrue: [digits := digits copyFrom: 1 to: digits size - 1].
	^scaled < 0 ifTrue: ['-', digits] ifFalse: [digits]
]

{ #category : 'executing' }
DbCommand >> execute: sqlString [
	"Run SQL that answers no rows, and answer how many it changed."

	^self execute: sqlString with: #()
]

{ #category : 'executing' }
DbCommand >> execute: sqlString with: anArrayOfValues [
	"The connection is told a statement runs, so that a catalogue read
	 after it leaves the transaction alone (Bugs10 NET-13); query:with:
	 tells it the same."
	self prepare: sqlString.
	self bindAll: anArrayOfValues.
	connection noteStatement.
	Odbc execute: statement.
	^Odbc rowCount: statement
]

{ #category : 'querying' }
DbCommand >> query: sqlString [
	^self query: sqlString with: #()
]

{ #category : 'querying' }
DbCommand >> query: sqlString with: anArrayOfValues [
	"Run SQL that answers rows, and answer a cursor over them."

	self prepare: sqlString.
	self bindAll: anArrayOfValues.
	connection noteStatement.
	Odbc execute: statement.
	cursor := DbCursor on: statement command: self.
	cursor tableName: (self tableNameIn: sqlString).
	^cursor
]

{ #category : 'querying' }
DbCommand >> query: sqlString max: maxRows with: anArrayOfValues [
	| answer |
	answer := self query: sqlString with: anArrayOfValues.
	answer maxRows: maxRows.
	^answer
]

{ #category : 'querying' }
DbCommand >> fetchOne: sqlString with: anArrayOfValues [
	^(self query: sqlString with: anArrayOfValues) fetchOne
]

{ #category : 'querying' }
DbCommand >> fetchAll: sqlString with: anArrayOfValues [
	^(self query: sqlString with: anArrayOfValues) fetchAll
]

{ #category : 'private' }
DbCommand >> tableNameIn: sqlString [
	"The single table this SQL selects from, or nil.

	 Nil for anything with a join, a comma, or a subquery in the FROM, for
	 a statement that opens with WITH, and for a UNION, INTERSECT, EXCEPT or
	 MINUS anywhere.  That is the point: a
	 Record knows which table to write itself back to only when there is
	 exactly one candidate, and a guess here would produce an UPDATE against
	 the wrong one.  Answering nil makes DbRecord>>update refuse with a
	 sentence instead.

	 THE SET OPERATIONS ARE LOOKED FOR IN THE WHOLE STATEMENT (Bugs07
	 FILES-6).  Only the word after the table was looked at, and UNION was
	 one of the words allowed there, so every row of `select ... from a
	 union all select ... from b' was stamped with table a: a row that came
	 from b, changed and sent update, became `UPDATE a ... WHERE id = <the
	 id in b>', which overwrote whichever row of a shared the key, left b
	 as it was, and raised nothing.  A set operation can come after a
	 WHERE, an ORDER BY or a closing parenthesis, so no one position will
	 do.  Text in quotes is left out of the search -- a note that says
	 `union dues' is not a set operation -- and a word is compared without
	 the parentheses that may be stuck to it.

	 THE FROM IS THE ONE OUTSIDE EVERY PARENTHESIS (Bugs07 FILES-6b).  The
	 first FROM in the text was taken, so `select (select max(x) from b
	 where b.k = a.k) as m, id from a' -- a row of a, with one computed
	 column -- was stamped with table b, the table of a subquery in its
	 select list, and its update went to b by a's key.  The words are now
	 read from the statement with everything inside parentheses taken out
	 (topLevelTextOf:), so a subquery or a function's arguments anywhere --
	 the select list, `extract(year from d)', the WHERE -- cannot supply the
	 FROM, and a subquery IN the FROM still shows as a parenthesis where the
	 table should be.  A statement that opens with WITH is refused as well:
	 its outer FROM may name one of its own common table expressions, which
	 is no table at all, and finding which real table stands behind one is
	 more than this can promise."

	| words fromIndex table |
	((self wordsOf: (self withoutQuotedText: sqlString)) anySatisfy: [:each |
		#('UNION' 'INTERSECT' 'EXCEPT' 'MINUS') includes:
			(each reject: [:c | c = $( or: [c = $)]]) asUppercase])
		ifTrue: [^nil].
	words := self wordsOf: (self topLevelTextOf: sqlString).
	(words notEmpty and: [words first asUppercase = 'WITH']) ifTrue: [^nil].
	fromIndex := nil.
	words keysAndValuesDo:
		[:i :word |
		(fromIndex isNil and: [word asUppercase = 'FROM']) ifTrue: [fromIndex := i]].
	fromIndex isNil ifTrue: [^nil].
	fromIndex + 1 > words size ifTrue: [^nil].
	table := words at: fromIndex + 1.
	(table includes: $,) ifTrue: [^nil].
	(table includes: $() ifTrue: [^nil].
	"A word after the table that is not a clause keyword is an alias or a
	 join, and either way the plain name is no longer the only candidate."
	fromIndex + 2 <= words size ifTrue:
		[| next |
		 next := (words at: fromIndex + 2) asUppercase.
		 (#('WHERE' 'ORDER' 'GROUP' 'HAVING' 'LIMIT' 'FETCH' 'FOR' 'OFFSET')
			includes: next) ifFalse: [^nil]].
	^table
]

{ #category : 'private' }
DbCommand >> topLevelTextOf: aString [
	"aString with everything inside parentheses taken out, for
	 tableNameIn:.  The outermost parentheses themselves are kept, so that
	 `from (select ...) t' still shows a parenthesis where a table name
	 should be, and `count(*)' becomes `count()'.  Quoted text is not
	 searched for parentheses: a string literal at the top level becomes a
	 space, as withoutQuotedText: does it, and a double-quoted identifier is
	 kept as it is written.  An unmatched closing parenthesis is ignored;
	 an unmatched opening one takes out the rest of the text, which leaves
	 no FROM to find and so no table."

	| out quote depth |
	out := WriteStream on: (String new: aString size).
	quote := nil.
	depth := 0.
	aString do:
		[:each |
		quote isNil
			ifTrue:
				[each = $(
					ifTrue:
						[depth = 0 ifTrue: [out nextPut: each].
						 depth := depth + 1]
					ifFalse:
						[each = $)
							ifTrue:
								[depth > 0 ifTrue:
									[depth := depth - 1.
									 depth = 0 ifTrue: [out nextPut: each]]]
							ifFalse:
								[(each = $' or: [each = $"])
									ifTrue:
										[quote := each.
										 depth = 0 ifTrue:
											[each = $' ifTrue: [out space] ifFalse: [out nextPut: each]]]
									ifFalse: [depth = 0 ifTrue: [out nextPut: each]]]]]
			ifFalse:
				[(depth = 0 and: [quote = $"]) ifTrue: [out nextPut: each].
				 each = quote ifTrue: [quote := nil]]].
	^out contents
]

{ #category : 'private' }
DbCommand >> withoutQuotedText: aString [
	"aString with whatever is between single or double quotes taken out
	 and a space left in its place, for tableNameIn:.  A doubled quote
	 inside a literal closes it and opens it again, which takes out the
	 same characters."

	| out quote |
	out := WriteStream on: (String new: aString size).
	quote := nil.
	aString do:
		[:each |
		quote isNil
			ifTrue:
				[(each = $' or: [each = $"])
					ifTrue: [quote := each. out space]
					ifFalse: [out nextPut: each]]
			ifFalse: [each = quote ifTrue: [quote := nil]]].
	^out contents
]

{ #category : 'private' }
DbCommand >> wordsOf: aString [
	"Split on white space, keeping commas and parentheses attached so that
	 tableNameIn: can see them."

	| words stream character |
	words := OrderedCollection new.
	stream := WriteStream on: (String new: 16).
	aString do:
		[:each |
		character := each.
		character isSeparator
			ifTrue: [stream contents isEmpty ifFalse:
					[words add: stream contents.
					 stream := WriteStream on: (String new: 16)]]
			ifFalse: [stream nextPut: character]].
	stream contents isEmpty ifFalse: [words add: stream contents].
	^words asArray
]

{ #category : 'closing' }
DbCommand >> cursorClosed [
	"Told by a cursor that it is done.  The statement stays prepared, which
	 is the whole reason a command exists."

	cursor := nil
]

{ #category : 'closing' }
DbCommand >> closeCursor [
	cursor isNil ifTrue: [^self].
	cursor close.
	cursor := nil
]

{ #category : 'closing' }
DbCommand >> closeStatement [
	statement isNil ifTrue: [^self].
	Odbc closeStatement: statement.
	statement := nil.
	sql := nil
]

{ #category : 'closing' }
DbCommand >> close [
	self closeCursor.
	self closeStatement.
	connection notNil ifTrue: [connection commandClosed: self].
	connection := nil
]

{ #category : 'printing' }
DbCommand >> printOn: aStream [
	aStream nextPutAll: 'a DbCommand('.
	aStream nextPutAll: (sql isNil ifTrue: ['unprepared'] ifFalse: [sql]).
	aStream nextPut: $)
]
