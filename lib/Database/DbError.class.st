"
Something the database refused, or something this package asked of it wrongly.

One class and not a hierarchy, on purpose.  The useful distinction is not
between kinds of database error -- a caller almost never wants to handle a
constraint violation and not a deadlock -- but between the message the DRIVER
wrote and anything this image might invent instead.  So the driver's text is
carried through untouched, SQLSTATE and all, and there is nothing else to
know.

If a caller does want to tell one refusal from another, the driver already
told them: sqlState answers the five-character SQLSTATE -- '23000' for a
constraint, '40001' for a serialization failure worth retrying -- which is
the part that is the same across every database, and matching on it is more
reliable than any class hierarchy this package could guess at.  It is nil
for an error no driver described: one this package raised itself, or a
refusal the driver gave no diagnostic for.  The message carries the state
too, in brackets after the name of the ODBC call that failed and behind this
package's own sentence, so it is not something to match on the front of
(Bugs08 FILES-18).
"
Class {
	#name : 'DbError',
	#superclass : 'Error',
	#instVars : [
		'sqlState'
	],
	#category : 'Database'
}

{ #category : 'accessing' }
DbError >> sqlState [
	"The SQLSTATE the driver reported, as a five-character String, or nil."
	^sqlState
]

{ #category : 'accessing' }
DbError >> sqlState: aStringOrNil [
	sqlState := aStringOrNil
]

{ #category : 'accessing' }
DbError >> description [
	^'A database error has occurred'
]
