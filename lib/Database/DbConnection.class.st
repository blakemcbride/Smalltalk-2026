"
A connection to an SQL database.

ONE PER PROCESS.  That is not a limitation of this implementation, it is the
design, and it is the design that makes this system's database access
genuinely parallel rather than merely concurrent.  Every other Smalltalk
schedules its processes green, so N processes share one connection and take
turns at one socket; here N workers hold N connections on N cores and the
database sees N clients.  Sharing one connection between two processes is a
program error -- the driver has one result set per statement and no notion of
whose turn it is -- and this class does not try to make it work.

WHAT IS SHARED, AND HOW IT IS PROTECTED.  The caches below -- primary keys,
column descriptions, whether a table exists -- are read far more often than
written and are pure functions of the schema.  They are guarded by a Mutex
anyway, because `one per process' is a convention a caller can break and a
corrupted Dictionary is a far worse way to find out than a slow one.

TRANSACTIONS ARE OFF BY DEFAULT, meaning autocommit is OFF: a connection
opens inside a transaction and nothing is durable until commit.  This is
Kiss's behaviour and it is the safe direction -- a program that forgets to
commit loses work it did not mean to keep, where autocommit loses the ability
to undo work it did not mean to do.

A CATALOGUE READ DOES NOT OPEN THE CALLER'S TRANSACTION (Bugs10 NET-13).  With
autocommit off, a read of the catalogue -- the columns a record checks its
names against before its first insert into a table, the primary keys, whether
a table exists -- runs in the transaction the statements after it write in,
and on SQLite a read takes a lock that is held to the transaction's end: two
connections each reading the catalogue and then inserting were two readers
that both wanted to write, and one was refused `database is locked' after the
busy timeout.  So the connection notes whether its open transaction has run a
statement yet (working), and a catalogue read made while it has not ends that
transaction, with a rollback that has nothing to undo, when the read is done.
"
Class {
	#name : 'DbConnection',
	#superclass : 'Object',
	#instVars : [ 'handle', 'kind', 'lock', 'primaryKeyCache', 'columnCache',
	              'tableCache', 'commands', 'schemaGraph', 'working',
	              'tableSpellings', 'identifierQuote' ],
	#category : 'Database'
}

{ #category : 'instance creation' }
DbConnection class >> open: connectionString [
	"Open a connection.  The string is ODBC's -- `DSN=name;UID=u;PWD=p', or
	 the driver-specific form for a driver that needs no DSN."

	| handle |
	"Turning autocommit off raises when the driver refuses it (Bugs07
	 FILES-1), and the handle is nobody's yet: disconnected here, or it
	 is a server-side connection nothing in this image can close.

	 And the connect is made INSIDE the protected block, its answer
	 stored as connect: returns, with no send between (Bugs10 SIDE-24).
	 The handle was taken first and the ifCurtailed: entered after, and
	 the blocks it is given and its own activation are an allocation and
	 an activation, where the VM raises OutOfMemory and RecursionDepth-
	 Exceeded: raised there, the connection stayed open in the VM and
	 known to nothing in the image, one of the VM's sixty-four for good
	 -- at two depths of 91 around a ceiling of 2000, with connect:'s own
	 window, which connect: now closes itself."
	^[handle := Odbc connect: connectionString.
	  self new setHandle: handle]
		ifCurtailed: [handle == nil ifFalse: [Odbc disconnect: handle]]
]

{ #category : 'instance creation' }
DbConnection class >> open: connectionString do: aBlock [
	"Open, run the block with the connection, and close -- even if the block
	 raises.  The form to prefer: a connection left open by a method that
	 returned early is a server-side resource nothing in this image will
	 ever free."

	| connection |
	"The open is made inside the ensure: (Bugs10 SIDE-24), its answer
	 stored as open: returns: opened first, the connection was nobody's
	 while the blocks and the ensure: were made, and an error the VM
	 raised there left it open.  An open that fails closes its own."
	^[connection := self open: connectionString.
	  aBlock value: connection]
		ensure: [connection == nil ifFalse: [connection close]]
]

{ #category : 'private' }
DbConnection >> setHandle: aHandle [
	handle := aHandle.
	lock := Mutex new.
	primaryKeyCache := Dictionary new.
	columnCache := Dictionary new.
	tableCache := Dictionary new.
	tableSpellings := Dictionary new.
	commands := OrderedCollection new.
	working := false.
	Odbc connection: handle autoCommit: false
]

{ #category : 'accessing' }
DbConnection >> handle [
	^handle
]

{ #category : 'accessing' }
DbConnection >> isOpen [
	^handle notNil and: [Odbc isConnected: handle]
]

{ #category : 'accessing' }
DbConnection >> isAlive [
	"Whether the server is still at the other end.  isOpen says only that
	 my handle is one of this process's, which stays true of a connection
	 the server has dropped for as long as I live; this asks the driver,
	 without sending anything down the connection, and is what a pool
	 asks before handing me to the next request (Bugs6 FILES-8).  A
	 driver that cannot say answers true, and the next statement finds
	 out."
	^handle notNil and: [Odbc isAlive: handle]
]

{ #category : 'accessing' }
DbConnection >> kind [
	"Which database this is, as a Symbol: #PostgreSQL, #MySQL, #SQLite,
	 #Oracle, #SQLServer, or #unknown.

	 Asked of the driver rather than declared by the caller, and cached: it
	 cannot change while the connection is open, and the SQL this package
	 generates differs by it in a handful of places -- LIMIT against
	 FETCH FIRST, and how a generated key is read back."

	| name |
	kind notNil ifTrue: [^kind].
	name := Odbc connection: handle info: 17.
	kind := name isNil
		ifTrue: [#unknown]
		ifFalse: [self kindFromName: name].
	^kind
]

{ #category : 'private' }
DbConnection >> kindFromName: aString [
	"Matched on a SUBSTRING, because the name a driver reports is not a
	 fixed string.  `PostgreSQL' arrives as itself from one driver and as
	 `PostgreSQL 16.2' from another, and MariaDB reports a MySQL-compatible
	 name that is not the word MySQL.  Equality here would answer #unknown
	 on a perfectly well identified database."

	| name |
	name := aString asUppercase.
	(self name: name includes: 'POSTGRE') ifTrue: [^#PostgreSQL].
	(self name: name includes: 'MYSQL') ifTrue: [^#MySQL].
	(self name: name includes: 'MARIA') ifTrue: [^#MySQL].
	(self name: name includes: 'SQLITE') ifTrue: [^#SQLite].
	(self name: name includes: 'ORACLE') ifTrue: [^#Oracle].
	(self name: name includes: 'SQL SERVER') ifTrue: [^#SQLServer].
	^#unknown
]

{ #category : 'private' }
DbConnection >> name: aString includes: aSubstring [
	^(aString indexOfSubCollection: aSubstring startingAt: 1) > 0
]

{ #category : 'transactions' }
DbConnection >> commit [
	"Make the open transaction's work durable -- or raise DbError, with
	 the driver's words, and leave no transaction open.

	 A COMMIT is the one statement whose refusal is routine: a deferred
	 constraint checked only now, a serialization failure PostgreSQL
	 reports only now, SQLITE_BUSY, a connection that has gone.  This
	 ignored the refusal (Bugs07 FILES-1): the caller was told the work
	 was kept, the transaction stayed open, and the next one on this
	 connection ran inside it -- its own commit refused for the same
	 reason, silently, and so on until something rolled back or closed,
	 losing every write in between.  Through RestServer that was a client
	 told its call succeeded, and a pooled connection handed to the next
	 request still inside the failed transaction.

	 So a refusal now raises, and before it does the transaction is
	 ended the only way left, by rolling it back (see
	 abandonTransaction): the work is gone either way, and saying so
	 while leaving it pending would let the next commit -- anybody's, on
	 this connection -- make it durable after all."
	| refused closed |
	handle isNil ifTrue: [^DbError signal: 'commit on a closed connection'].
	refused := nil.
	[Odbc commit: handle] on: DbError do: [:e | refused := e messageText. e return: nil].
	working := false.
	refused isNil ifTrue: [^self].
	closed := self abandonTransaction.
	^DbError signal: refused, (closed
		ifTrue: ['; the rollback was refused too, and the connection has been closed']
		ifFalse: ['; the transaction has been rolled back'])
]

{ #category : 'transactions' }
DbConnection >> rollback [
	"Undo the open transaction's work -- or, when the database refuses
	 even that, close the connection and raise DbError with the driver's
	 words.

	 Closed, because a refused rollback leaves the work pending, and the
	 next commit on this connection would keep it (Bugs07 FILES-1): a
	 REST request that raised handed its connection back to the pool with
	 its work still there for the next request's commit.  Closing is the
	 one step that is sure to discard it -- the VM rolls back before it
	 disconnects, and a server discards what a session it has lost left
	 uncommitted -- and a pool replaces a closed connection.  A closed
	 connection has nothing to roll back, and that is not an error."
	| refused |
	handle isNil ifTrue: [^self].
	refused := nil.
	[Odbc rollback: handle] on: DbError do: [:e | refused := e messageText. e return: nil].
	working := false.
	refused isNil ifTrue: [^self].
	self closeQuietly.
	^DbError signal: refused, '; the connection has been closed'
]

{ #category : 'transactions' }
DbConnection >> transact: aBlock [
	"Run the block and commit, or roll back if it raises.

	 The form to prefer over commit and rollback by hand.  An exception
	 through a half-finished transaction leaves the connection holding locks
	 the server will not release until somebody decides; this decides.

	 A commit the database refuses raises from here, with the transaction
	 already rolled back (see commit), so a transact: that returns is one
	 whose work is in the database (Bugs07 FILES-1).  The roll-back on the
	 way out of a block that raised never raises itself: it runs while
	 the block's own error is unwinding, and one raised there would take
	 that error's place.

	 A ^ out of the block rolls back too.  The block did not finish, and
	 an exit that is not the block's own end is the one thing ifCurtailed:
	 sees: `db transact: [record insert. found ifTrue: [^x]]' discards
	 the insert and the method answers x with nothing raised (Bugs08
	 FILES-19).  That is the convention of the transaction blocks this
	 follows -- Glorp's inTransactionDo: is the same -- and it is kept on
	 purpose: an early exit is as likely to mean `abandon this' as `done',
	 and only the roll-back can be undone by trying again.  To keep the
	 work, let the block answer and return after: `x := db transact:
	 [record insert. found]'."
	| answer |
	answer := [aBlock value] ifCurtailed: [self abandonTransaction].
	self commit.
	^answer
]

{ #category : 'private' }
DbConnection >> abandonTransaction [
	"End the open transaction without keeping its work, and never raise:
	 roll it back, or, when the database refuses that, close the
	 connection, which ends it as surely (see rollback).  Answer whether
	 the connection was closed."
	handle isNil ifTrue: [^true].
	working := false.
	[Odbc rollback: handle] on: DbError do: [:e |
		self closeQuietly.
		^true].
	^false
]

{ #category : 'private' }
DbConnection >> noteStatement [
	"A statement is about to run in the open transaction: from now until
	 it ends, a catalogue read is part of the caller's work and leaves the
	 transaction alone (Bugs10 NET-13).  Sent by DbCommand before every
	 execution, and by executeImmediate: and importedKeysOf:."
	working := true
]

{ #category : 'private' }
DbConnection >> readingCatalogue: aBlock [
	"Answer aBlock's value, a read of the catalogue that reads its cursor
	 to the end, and then -- when the open transaction had run no
	 statement before it -- end that transaction (Bugs10 NET-13).

	 With autocommit off the read opened the transaction the caller's
	 statements then ran in, and on SQLite a read holds a SHARED lock to
	 the transaction's end: DbRecord>>insert checks its column names
	 against the catalogue the first time a connection inserts into a
	 table, so two such first inserts at once, on two pooled connections,
	 were two readers that both wanted to write, and one was refused
	 `database is locked' after the busy timeout -- two users pressing
	 Add at once after a start, 6 of 90 adds from six sessions.  A
	 rollback ends a transaction that holds nothing but this read, with
	 nothing to undo, and the INSERT after it starts holding no lock and
	 waits for the other writer's commit and no longer, as two one-statement
	 updates do.  A transaction that has run a statement is left alone:
	 its reads are the caller's, and ending it would throw away work or a
	 read the caller relies on.  A refused rollback is let pass: the read
	 was made, and the lock it holds is what there was before."
	| idle answer |
	idle := working not.
	answer := aBlock value.
	(idle and: [handle notNil]) ifTrue: [
		[Odbc rollback: handle] on: DbError do: [:e | e return: nil]].
	^answer
]

{ #category : 'private' }
DbConnection >> closeQuietly [
	"close, for a connection already known to be in trouble: whatever the
	 driver says while it goes is not what the caller is about to be
	 told."
	[self close] on: Error do: [:e | handle := nil. e return: nil]
]

{ #category : 'transactions' }
DbConnection >> autoCommit: aBoolean [
	"Switching autocommit on commits what is open, and off begins nothing,
	 so either way no statement is pending (Bugs10 NET-13)."
	Odbc connection: handle autoCommit: aBoolean.
	working := false
]

{ #category : 'transactions' }
DbConnection >> readOnly: aBoolean [
	Odbc connection: handle readOnly: aBoolean
]

{ #category : 'schema' }
DbConnection >> schema [
	^Odbc schemaOf: handle
]

{ #category : 'schema' }
DbConnection >> schema: aString [
	"Change the current schema, and forget everything cached about the old
	 one.  A cache keyed by table name means something different after this."

	Odbc connection: handle schema: aString.
	lock critical:
		[primaryKeyCache := Dictionary new.
		 columnCache := Dictionary new.
		 tableCache := Dictionary new.
		 schemaGraph := nil]
]

{ #category : 'commands' }
DbConnection >> newCommand [
	"A command of your own, for SQL you will run more than once."

	| command |
	command := DbCommand on: self.
	lock critical: [commands add: command].
	^command
]

{ #category : 'commands' }
DbConnection >> commandClosed: aCommand [
	lock critical: [commands remove: aCommand ifAbsent: [nil]]
]

{ #category : 'commands' }
DbConnection >> newQueryBuilder: tableName [
	^DbQueryBuilder on: self table: tableName
]

{ #category : 'executing' }
DbConnection >> execute: sqlString [
	^self execute: sqlString with: #()
]

{ #category : 'executing' }
DbConnection >> execute: sqlString with: anArrayOfValues [
	"Run SQL that answers no rows, and answer how many it changed.

	 A command made and closed around one statement.  Use newCommand when
	 the same SQL will run again: this prepares every time."

	| command |
	command := self newCommand.
	^[command execute: sqlString with: anArrayOfValues] ensure: [command close]
]

{ #category : 'executing' }
DbConnection >> executeImmediate: sqlString [
	"Run one statement with no prepare at all -- DDL, and anything the
	 driver will not let you prepare."

	self noteStatement.
	^Odbc connection: handle executeDirect: sqlString
]

{ #category : 'querying' }
DbConnection >> query: sqlString [
	^self query: sqlString with: #()
]

{ #category : 'querying' }
DbConnection >> query: sqlString with: anArrayOfValues [
	"A cursor over the rows.  The cursor owns a command of its own and
	 closes it when the cursor closes.

	 Until there is a cursor, nothing owns the command but this method, so
	 a query that fails -- in the prepare, a bind or the execute -- closes
	 it here.  It did not: every failed query left a prepared statement in
	 the process-wide table and a command in this connection's list, and
	 after 1,024 of them every connection in the process answered `too many
	 open statements' (Bugs5 FILES-6)."

	| command |
	command := self newCommand.
	^[(command query: sqlString with: anArrayOfValues) ownCommand]
		ifCurtailed: [command close]
]

{ #category : 'querying' }
DbConnection >> fetchOne: sqlString [
	^self fetchOne: sqlString with: #()
]

{ #category : 'querying' }
DbConnection >> fetchOne: sqlString with: anArrayOfValues [
	^(self query: sqlString with: anArrayOfValues) fetchOne
]

{ #category : 'querying' }
DbConnection >> fetchAll: sqlString [
	^self fetchAll: sqlString with: #()
]

{ #category : 'querying' }
DbConnection >> fetchAll: sqlString with: anArrayOfValues [
	^(self query: sqlString with: anArrayOfValues) fetchAll
]

{ #category : 'querying' }
DbConnection >> exists: sqlString with: anArrayOfValues [
	^(self fetchOne: sqlString with: anArrayOfValues) notNil
]

{ #category : 'records' }
DbConnection >> newRecord: tableName [
	"An empty record to fill in and add to a table."

	^DbRecord newOn: self table: tableName
]

{ #category : 'catalogue' }
DbConnection >> tableExists: tableName [
	| key answer |
	key := tableName asUppercase.
	lock critical: [answer := tableCache at: key ifAbsent: [nil]].
	answer notNil ifTrue: [^answer].
	"The name goes to SQLTables as a search pattern, where `_' is any one
	 character and `%' any run of them, so the rows are those of every table
	 the name matches as a pattern, and only one whose own name is the name
	 asked about answers true: see rowsOf:namingTable: (Bugs10 FILES-8)."
	answer := self readingCatalogue: [
		(self
			rowsOf: (DbCursor on: (Odbc connection: handle tablesIn: nil
				like: tableName types: nil)) fetchAll
			namingTable: tableName) notEmpty].
	lock critical: [tableCache at: key put: answer].
	^answer
]

{ #category : 'private' }
DbConnection >> rowsOf: aCollection namingTable: tableName [
	"The rows of a catalogue answer -- SQLTables' or SQLColumns' -- that are
	 about the table called tableName, and not about another table its name
	 matched as a pattern.

	 The table-name argument of both calls is a pattern value argument in
	 ODBC: `_' matches any one character and `%' any run, unless the
	 statement's SQL_ATTR_METADATA_ID is set or the caller escapes them
	 with the driver's search-pattern escape.  tableExists: and columnsOf:
	 passed a name unchanged, and `_' is in most table names, so
	 `tableExists: 'user_log'' answered true where only `userslog' existed
	 -- and a schema set-up that creates a table when it is missing skipped
	 the create -- and `columnsOf: 'a_b'' answered the columns of a_b and
	 axb together, which DbRecord>>checkColumns: then accepted for an
	 INSERT into a_b (Bugs10 FILES-8).  Filtering the rows here works with
	 every driver and needs nothing from the primitive; the pattern still
	 narrows what the driver sends.

	 By name, exactly if any row has the name exactly, and otherwise
	 ignoring case: a database that keeps unquoted names in upper case
	 answers EMPLOYEE for employee, which is the same table, and the caches
	 here are keyed without case for the same reason; only when two tables
	 differ by case alone does the exact one win."

	| same exact |
	same := aCollection select:
		[:each | (each at: 'TABLE_NAME') asString sameAs: tableName asString].
	exact := same select:
		[:each | (each at: 'TABLE_NAME') asString = tableName asString].
	^exact isEmpty ifTrue: [same] ifFalse: [exact]
]

{ #category : 'catalogue' }
DbConnection >> tableNames [
	"Every ordinary table in the current schema, as an Array of Strings.

	 TABLE only, and not views, system tables or synonyms.  SQLTables
	 answers all of them and a schema graph built over a system catalogue is
	 hundreds of round trips producing edges nobody will ever join on."

	| names |
	names := OrderedCollection new.
	self readingCatalogue: [
		(DbCursor on: (Odbc connection: handle tablesIn: nil like: nil
				types: 'TABLE')) do:
			[:each | names add: (each at: 'TABLE_NAME')]].
	^names asArray
]

{ #category : 'catalogue' }
DbConnection >> primaryKeysOf: tableName [
	"The primary key columns of a table, in key order, as an Array of Strings.

	 In KEY order and not in the order the driver answered them.  SQLPrimaryKeys
	 answers a KEY_SEQ column for exactly this reason, and a composite key
	 whose columns are used in the wrong order builds a WHERE clause that
	 matches the wrong row -- or, worse, the right one until the day two rows
	 share the first column."

	| key answer rows |
	key := tableName asUppercase.
	lock critical: [answer := primaryKeyCache at: key ifAbsent: [nil]].
	answer notNil ifTrue: [^answer].
	rows := self readingCatalogue: [
		(DbCursor on: (Odbc connection: handle primaryKeysIn: nil
			table: tableName)) fetchAll].
	answer := ((rows asSortedCollection:
			[:a :b | (a at: 'KEY_SEQ') <= (b at: 'KEY_SEQ')])
		collect: [:each | each at: 'COLUMN_NAME']) asArray.
	lock critical: [primaryKeyCache at: key put: answer].
	^answer
]

{ #category : 'catalogue' }
DbConnection >> columnsOf: tableName [
	"Every column of a table, as a Dictionary from upper-case name to
	 DbColumnInfo.  From the catalogue, so it works on a table nothing has
	 selected from yet."

	| key answer info spelling |
	key := tableName asUppercase.
	lock critical: [answer := columnCache at: key ifAbsent: [nil]].
	answer notNil ifTrue: [^answer].
	answer := Dictionary new.
	"And the table's own spelling, as the catalogue gave it, for
	 sqlTableName: (Bugs11 FILES-5)."
	spelling := nil.
	"Before a record's first insert into the table on this connection,
	 and so the read that held SQLite's lock into the INSERT: see
	 readingCatalogue: (Bugs10 NET-13)."
	"Only the rows of the table itself, and not of every table its name
	 matches as a pattern: see rowsOf:namingTable: (Bugs10 FILES-8)."
	self readingCatalogue: [
		(self
			rowsOf: (DbCursor on: (Odbc connection: handle columnsIn: nil
				table: tableName like: nil)) fetchAll
			namingTable: tableName) do:
			[:each |
			"SQLColumns names its own columns: COLUMN_NAME, DATA_TYPE,
			 COLUMN_SIZE, DECIMAL_DIGITS, NULLABLE -- the same five, and in the
			 same meanings, that describing a result set answers."
			info := DbColumnInfo fromArray: (Array
				with: (each at: 'COLUMN_NAME')
				with: (each at: 'DATA_TYPE')
				with: (each at: 'COLUMN_SIZE' ifAbsent: [0])
				with: ((each at: 'DECIMAL_DIGITS' ifAbsent: [0]) ifNil: [0])
				with: (each at: 'NULLABLE' ifAbsent: [1])).
			answer at: info name asUppercase put: info.
			spelling isNil ifTrue: [spelling := (each at: 'TABLE_NAME') asString]]].
	lock critical: [
		columnCache at: key put: answer.
		spelling isNil ifFalse: [tableSpellings at: key put: spelling]].
	^answer
]

{ #category : 'catalogue' }
DbConnection >> forgetColumnsOf: tableName [
	"Drop what is cached about a table's columns, so that the next
	 columnsOf: asks the catalogue.  For a table whose columns this
	 connection has just changed; see DbRecord>>checkColumns:."

	lock critical: [
		columnCache removeKey: tableName asUppercase ifAbsent: [nil].
		tableSpellings removeKey: tableName asUppercase ifAbsent: [nil]]
]

{ #category : 'catalogue' }
DbConnection >> identifierQuote [
	"The String this driver delimits an identifier with --
	 SQLGetInfo(SQL_IDENTIFIER_QUOTE_CHAR), information type 29: a double
	 quote for the standard and most databases, a backquote for MySQL's
	 driver -- or an empty String for a driver that says it delimits
	 none, which answers a blank, or that cannot say.  Asked once, since
	 it cannot change while the connection is open (Bugs11 FILES-5)."
	| quote |
	identifierQuote notNil ifTrue: [^identifierQuote].
	quote := [Odbc connection: handle info: 29] on: DbError do: [:e | e return: nil].
	(quote isString and: [quote notEmpty and: [(quote anySatisfy: [:c | c isSeparator]) not]])
		ifFalse: [quote := ''].
	^identifierQuote := quote
]

{ #category : 'catalogue' }
DbConnection >> quoteIdentifier: aString [
	"aString delimited as a name, so that a statement reads it as written
	 -- a keyword, a blank, the case it was made in -- with the quote
	 itself doubled inside it, as SQL escapes one; as it is when the
	 driver delimits nothing."
	| quote |
	quote := self identifierQuote.
	quote isEmpty ifTrue: [^aString].
	^quote, (aString copyReplaceAll: quote with: quote, quote), quote
]

{ #category : 'catalogue' }
DbConnection >> sqlTableName: tableName [
	"tableName as a statement this package writes names it: the catalogue's
	 own spelling, delimited (quoteIdentifier:), or tableName as it is
	 when the catalogue has no table of that name, as before (Bugs11
	 FILES-5; see DbRecord>>mustHaveTable, which a name passes first).
	 The catalogue's spelling and not the caller's, because a delimited
	 name keeps its case: a database that keeps unquoted names in upper
	 case answers EMPLOYEE for employee (rowsOf:namingTable:), and
	 `employee' delimited would be another table."
	| spelling |
	self columnsOf: tableName.
	spelling := lock critical: [tableSpellings at: tableName asUppercase ifAbsent: [nil]].
	^spelling isNil
		ifTrue: [tableName]
		ifFalse: [self quoteIdentifier: spelling]
]

{ #category : 'catalogue' }
DbConnection >> sqlColumnName: columnName of: tableName [
	"columnName, a column of tableName, as a statement this package writes
	 names it: the catalogue's own spelling, delimited -- see
	 sqlTableName: -- or columnName as it is when the catalogue has no
	 such column (Bugs11 FILES-5)."
	| info |
	info := (self columnsOf: tableName) at: columnName asUppercase ifAbsent: [nil].
	^info isNil
		ifTrue: [columnName]
		ifFalse: [self quoteIdentifier: info name]
]

{ #category : 'catalogue' }
DbConnection >> columnSizeOf: tableName column: columnName [
	| info |
	info := (self columnsOf: tableName) at: columnName asUppercase ifAbsent: [nil].
	^info isNil ifTrue: [nil] ifFalse: [info size]
]

{ #category : 'catalogue' }
DbConnection >> schemaGraph [
	"The foreign keys of the whole schema, as a graph.  Read once.

	 NOT `schemaGraph isNil ifTrue: [schemaGraph := ...]', which is what this
	 was and which is check-then-act.  Two processes reaching it together --
	 and a connection handed out by a pool is reached by whoever has it --
	 each read the whole schema's metadata, which is the slowest thing this
	 class does, and one of the two graphs is then dropped.  Anything that
	 captured the dropped one goes on using a graph nothing else will ever
	 add an edge to, which is a wrong join found much later.

	 The build happens OUTSIDE the lock and has to: DbSchemaGraph class>>
	 fromConnection: asks this same connection for its tables and their
	 imported keys, and those take this same lock.  Mutex is not re-entrant,
	 so building inside it would report a deadlock rather than deadlock --
	 better, and still a bug.  So it is built unguarded and installed under
	 the lock, and whoever arrives second uses the one already installed.
	 Building twice wastes a schema read; using two graphs would not be a
	 waste but a fault."

	| built |
	lock critical: [built := schemaGraph].
	built notNil ifTrue: [^built].
	built := DbSchemaGraph fromConnection: self.
	^lock critical: [
		schemaGraph isNil ifTrue: [schemaGraph := built].
		schemaGraph]
]

{ #category : 'catalogue' }
DbConnection >> schemaGraph: aGraph [
	"Use a graph that was built elsewhere -- read from a file, or declared by
	 hand.  Reading a large schema's metadata is slow enough that an
	 application is entitled to do it once and keep the answer."

	lock critical: [schemaGraph := aGraph]
]

{ #category : 'catalogue' }
DbConnection >> importedKeysOf: tableName [
	"A cursor over the foreign keys pointing out of one table.

	 Counted as a statement (Bugs10 NET-13): the cursor is the caller's
	 to read, and a catalogue read made while it is open must not end
	 the transaction it is reading in."

	self noteStatement.
	^DbCursor on: (Odbc connection: handle importedKeysIn: nil table: tableName)
]

{ #category : 'closing' }
DbConnection >> close [
	"Close every command this connection made, then the connection.

	 Closing the commands first rather than leaving them to the driver: a
	 driver handed a connection with live statements is entitled to refuse,
	 and the ones that do not refuse leak the handles instead."

	| open |
	handle isNil ifTrue: [^self].
	lock critical: [open := commands asArray. commands := OrderedCollection new].
	open do: [:each | each closeCursor. each closeStatement].
	Odbc disconnect: handle.
	handle := nil
]

{ #category : 'printing' }
DbConnection >> printOn: aStream [
	aStream nextPutAll: 'a DbConnection('.
	handle isNil
		ifTrue: [aStream nextPutAll: 'closed']
		ifFalse: [aStream nextPutAll: self kind].
	aStream nextPut: $)
]
