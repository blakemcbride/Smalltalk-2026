"
The join graph, asserted from what a join path has to be rather than from
what this implementation happens to produce.

None of these need a database.  The graph is built by hand, which is the
whole point of it being buildable by hand: the pathfinding is the part most
likely to be wrong and the part a database contributes nothing to testing.
"
Class {
	#name : 'DbSchemaGraphTest',
	#superclass : 'TestCase',
	#category : 'Database-Tests'
}

{ #category : 'private' }
DbSchemaGraphTest >> chain [
	"employee -> department, employee -> assignment -> project.

	 Deliberately NOT a star: reaching project from department has to go
	 through two other tables, which is the case a one-hop implementation
	 passes by accident."

	^DbSchemaGraph new
		from: 'employee' column: 'department_id' to: 'department' column: 'department_id';
		from: 'employee' column: 'employee_id' to: 'assignment' column: 'employee_id';
		from: 'assignment' column: 'project_id' to: 'project' column: 'project_id';
		yourself
]

{ #category : 'tests' }
DbSchemaGraphTest >> testOneTableNeedsNoJoins [
	self assert: (self chain joinPathFor: (Array with: 'employee') root: 'employee')
		isEmpty
]

{ #category : 'tests' }
DbSchemaGraphTest >> testAdjacentTables [
	| path |
	path := self chain joinPathFor: #('employee' 'department') root: 'employee'.
	self assert: path size equals: 1.
	self assert: path first fromTable equals: 'employee'.
	self assert: path first toTable equals: 'department'
]

{ #category : 'tests' }
DbSchemaGraphTest >> testPathThroughAnUnnamedTable [
	"employee and project are two hops apart and assignment is neither of
	 them.  The path has to include it, which is the whole reason a graph
	 is better than a list of joins somebody wrote down."

	| path tables |
	path := self chain joinPathFor: #('employee' 'project') root: 'employee'.
	self assert: path size equals: 2.
	tables := Set new.
	path do: [:each | tables add: each fromTable; add: each toTable].
	self assert: (tables includes: 'assignment')
]

{ #category : 'tests' }
DbSchemaGraphTest >> testUnreachableTableRaises [
	| graph |
	graph := self chain.
	graph from: 'planet' column: 'star_id' to: 'star' column: 'star_id'.
	self should: [graph joinPathFor: #('employee' 'star') root: 'employee']
		raise: DbError
]

{ #category : 'tests' }
DbSchemaGraphTest >> testEdgeIsWalkableBothWays [
	"A key declared on employee is as much a way of reaching employee from
	 department as the reverse.  A graph that recorded only the declaring
	 end would find half the joins that exist."

	| path |
	path := self chain joinPathFor: #('department' 'project') root: 'department'.
	self assert: path size equals: 3
]

{ #category : 'tests' }
DbSchemaGraphTest >> testCompositeKey [
	| graph key |
	graph := DbSchemaGraph new
		from: 'order_line' columns: #('order_id' 'product_id')
		to: 'order_product' columns: #('order_id' 'product_id');
		yourself.
	key := (graph joinPathFor: #('order_line' 'order_product') root: 'order_line')
		first.
	self assert: key isComposite.
	self assert: (key onConditionFrom: nil to: nil) equals:
		'order_line.order_id = order_product.order_id AND order_line.product_id = order_product.product_id'
]

{ #category : 'tests' }
DbSchemaGraphTest >> testMismatchedCompositeKeyRefused [
	self should:
		[DbForeignKey from: 'a' columns: #('x' 'y') to: 'b' columns: #('x')]
		raise: DbError
]

{ #category : 'tests' }
DbSchemaGraphTest >> testNamesAreFoldedOnce [
	"A graph half of whose names came from a driver that upper-cases and
	 half from a program that did not would have two nodes for one table."

	| graph |
	graph := DbSchemaGraph new
		from: 'EMPLOYEE' column: 'DEPARTMENT_ID' to: 'Department' column: 'department_id';
		yourself.
	self assert: (graph includesTable: 'employee').
	self assert: (graph includesTable: 'DEPARTMENT').
	self assert: (graph joinPathFor: #('employee' 'department') root: 'employee')
		size equals: 1
]

{ #category : 'tests' }
DbSchemaGraphTest >> testSelfJoin [
	| graph key |
	graph := DbSchemaGraph new
		from: 'employee' column: 'manager_id' to: 'employee' column: 'employee_id';
		yourself.
	key := (graph foreignKeysOf: 'employee') first.
	self assert: (key otherTable: 'employee') equals: 'employee'.
	"Recorded once and not twice: both ends are the same table, and adding
	 it to its own adjacency list twice would walk it twice."
	self assert: (graph foreignKeysOf: 'employee') size equals: 1
]

{ #category : 'tests' }
DbSchemaGraphTest >> testStoreAndReadBack [
	| written read |
	written := WriteStream on: (String new: 100).
	self chain storeOn: written.
	read := DbSchemaGraph readFrom: (ReadStream on: written contents).
	self assert: (read joinPathFor: #('employee' 'project') root: 'employee')
		size equals: 2
]

{ #category : 'tests' }
DbSchemaGraphTest >> testAliasedOnCondition [
	| key |
	key := DbForeignKey from: 'employee' column: 'manager_id'
		to: 'employee' column: 'employee_id'.
	self assert: (key onConditionFrom: 'e' to: 'm') equals:
		'e.manager_id = m.employee_id'
]

{ #category : 'private' }
DbSchemaGraphTest >> row: fromTable column: fromColumn to: toTable column: toColumn seq: anInteger name: aNameOrNil [
	"One row of SQLForeignKeys, as fromConnection: hands it to addRow:.
	 FK_NAME nil is SQLite's answer, which names no key."
	^Dictionary new
		at: 'FKTABLE_NAME' put: fromTable;
		at: 'FKCOLUMN_NAME' put: fromColumn;
		at: 'PKTABLE_NAME' put: toTable;
		at: 'PKCOLUMN_NAME' put: toColumn;
		at: 'KEY_SEQ' put: anInteger;
		at: 'FK_NAME' put: aNameOrNil;
		yourself
]

{ #category : 'tests' }
DbSchemaGraphTest >> testTwoKeysBetweenOnePairAreTwoEdges [
	"Bugs10 FILES-12: flight's origin_id and dest_id, both to airport, the
	 rows SQLite answers for them.  Every row was merged into whatever edge
	 already joined the two tables, and the two keys became one of both
	 columns."
	| graph keys |
	graph := DbSchemaGraph new.
	graph addRow: (self row: 'flight' column: 'dest_id' to: 'airport' column: 'airport_id' seq: 1 name: nil).
	graph addRow: (self row: 'flight' column: 'origin_id' to: 'airport' column: 'airport_id' seq: 1 name: nil).
	keys := graph foreignKeysOf: 'flight'.
	self assert: keys size equals: 2.
	self deny: (keys anySatisfy: [:each | each isComposite]).
	self assert: (keys collect: [:each | each fromColumns first]) asSet
		equals: #('dest_id' 'origin_id') asSet
]

{ #category : 'tests' }
DbSchemaGraphTest >> testTwoCompositeKeysBetweenOnePairAreTwoEdges [
	"Two two-column keys from shipment to region, each key's rows together
	 and KEY_SEQ starting again at 1, as SQLite answers them.  They became
	 one four-column key, which matches nothing unless both ends are the
	 same region."
	| graph keys |
	graph := DbSchemaGraph new.
	graph addRow: (self row: 'shipment' column: 'to_country' to: 'region' column: 'country' seq: 1 name: nil).
	graph addRow: (self row: 'shipment' column: 'to_code' to: 'region' column: 'code' seq: 2 name: nil).
	graph addRow: (self row: 'shipment' column: 'from_country' to: 'region' column: 'country' seq: 1 name: nil).
	graph addRow: (self row: 'shipment' column: 'from_code' to: 'region' column: 'code' seq: 2 name: nil).
	keys := graph foreignKeysOf: 'shipment'.
	self assert: keys size equals: 2.
	self assert: (keys collect: [:each | each fromColumns]) asSet
		equals: (Set with: #('to_country' 'to_code') with: #('from_country' 'from_code')).
	self assert: (keys allSatisfy: [:each | each toColumns = #('country' 'code')])
]

{ #category : 'tests' }
DbSchemaGraphTest >> testInterleavedKeysAreToldApartByName [
	"ODBC orders SQLForeignKeys by KEY_SEQ, which lets a driver answer the
	 first column of every key before the second of any; FK_NAME is what
	 says which key a row belongs to."
	| graph keys |
	graph := DbSchemaGraph new.
	graph addRow: (self row: 'shipment' column: 'from_country' to: 'region' column: 'country' seq: 1 name: 'fk_from').
	graph addRow: (self row: 'shipment' column: 'to_country' to: 'region' column: 'country' seq: 1 name: 'fk_to').
	graph addRow: (self row: 'shipment' column: 'from_code' to: 'region' column: 'code' seq: 2 name: 'fk_from').
	graph addRow: (self row: 'shipment' column: 'to_code' to: 'region' column: 'code' seq: 2 name: 'fk_to').
	keys := graph foreignKeysOf: 'shipment'.
	self assert: (keys collect: [:each | each fromColumns]) asSet
		equals: (Set with: #('to_country' 'to_code') with: #('from_country' 'from_code'))
]

{ #category : 'tests' }
DbSchemaGraphTest >> testTwoKeysBetweenOnePairMakeTheJoinAmbiguous [
	"Two keys between flight and airport are two different joins; the path
	 raises rather than take one of them, and the same key declared twice
	 is one join."
	| graph |
	graph := DbSchemaGraph new
		from: 'flight' column: 'origin_id' to: 'airport' column: 'airport_id';
		yourself.
	graph from: 'flight' column: 'origin_id' to: 'airport' column: 'airport_id'.
	self assert: (graph joinPathFor: #('flight' 'airport') root: 'flight') size equals: 1.
	graph from: 'flight' column: 'dest_id' to: 'airport' column: 'airport_id'.
	self should: [graph joinPathFor: #('flight' 'airport') root: 'flight'] raise: DbError
]
