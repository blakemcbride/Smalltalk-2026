"
The demo's login: a user is a row in `users' whose password matches, and
a session is checked against that row again every two minutes.

This is Kiss's Login.groovy, with the same three tiers a stored password
can be in: the current form, PBKDF2 (PasswordHash isHashed:), which is how
Users adds one; a 64-character SHA-256 hex from before salting; and plain
text from before hashing.  The old forms are still accepted so that an
account made under them keeps working until its password is next changed,
which is exactly what Kiss does.

login:... answers a RestUserData from the server's user cache, or nil for
any reason at all -- no such user, inactive, wrong password -- and the
dispatcher answers `Invalid login' in every case, because which of those
it was is not the caller's business.  checkLogin:request: is asked every
two minutes whether the session is still welcome, which is how a user
disabled in the Users screen is logged out without a restart.

Both run inside a transaction on request db, taken from the pool by the
dispatcher and given back after.
"
Class {
	#name : 'Login',
	#superclass : 'Object',
	#category : 'Web-Demo'
}

{ #category : 'login' }
Login class >> login: username password: password outjson: outjson request: request [
	"Validate a user's name and password; answer their RestUserData, or nil.

	 A PASSWORD THAT IS NOT TEXT IS REFUSED BEFORE ANYTHING IS LOOKED UP,
	 at the cost of a verify.  The password is whatever the client put in
	 the document -- null, a number, an object, or nothing at all -- and
	 PasswordHash>>verify:against: answers false for anything but a
	 String before it derives anything, so for a name that exists such a
	 login took four milliseconds, and for one that does not the full
	 verify spendAVerifyOn: spends, two hundred: one request a name said
	 which accounts exist (Bugs07 NET-6).  Refused here, every such login
	 costs the same verify whoever it names, and the database is asked
	 nothing, for any name.

	 SO IS A NAME THAT IS NOT TEXT (Bugs08 NET-9).  A `username' that was
	 a JSON array or object went to the query as it came, would not bind,
	 and the DbError left the dispatcher as an HTTP 500 in five
	 milliseconds -- the one failed login that cost nothing.  Refused
	 here, it is `Invalid login.' after a verify like any other."
	| rec stored |
	request db isNil ifTrue: [^nil].
	(password isString and: [username isString])
		ifFalse: [self spendAVerifyOn: password. ^nil].
	rec := request db
		fetchOne: 'select user_id, user_password from users where user_name = ? and user_active = ''Y'''
		with: (Array with: username).
	stored := rec isNil ifTrue: [nil] ifFalse: [rec stringAt: 'user_password'].
	stored isNil ifTrue: [self spendAVerifyOn: password. ^nil].
	(self password: password matches: stored) ifFalse: [^nil].
	"ud at: 'abc' put: 5      -- anything to keep beside the user on the back end"
	"outjson at: 'user_type' put: 'xxx'      -- anything to send back to the front end"
	^request server userCache newUser: username password: password userId: (rec integerAt: 'user_id')
]

{ #category : 'login' }
Login class >> checkLogin: aUser request: request [
	"Whether the user is still allowed in: asked about every two minutes,
	 so that a login disabled while the user is in is logged out."
	| rec stored |
	rec := request db
		fetchOne: 'select user_password from users where user_name = ? and user_active = ''Y'''
		with: (Array with: aUser username).
	rec isNil ifTrue: [^false].
	stored := rec stringAt: 'user_password'.
	stored isNil ifTrue: [^false].
	^self password: aUser password matches: stored
]

{ #category : 'private' }
Login class >> spendAVerifyOn: entered [
	"Spend what checking entered against a real stored hash would have, and
	 throw the answer away: the login of a user who is not there.

	 A NAME THAT IS NOT THERE MUST COST WHAT ONE THAT IS COSTS.  The login
	 answered nil the moment the row was missing, and a name that had a
	 row paid for PBKDF2 first -- two hundred milliseconds of it at the
	 iterations PasswordHash uses -- so the time an `Invalid login' took
	 said which user names exist, to anybody who asked a few times (Bugs5
	 NET-15).  The reply was already the same in every case, as the class
	 comment says; now the time is too.  The derivation is the one verify:
	 runs, at PasswordHash's own iterations, over a fixed salt: there is
	 nothing to keep, so nothing shared between workers and no random
	 bytes spent.  A row stored in one of the two old forms is cheaper to
	 check than this, which says only that the account is old."
	Crypto pbkdf2: (entered isString ifTrue: [entered] ifFalse: [''])
		salt: 'st2026 no such user'
		iterations: PasswordHash iterations
]

{ #category : 'private' }
Login class >> password: entered matches: stored [
	"The three tiers: PBKDF2, a legacy SHA-256 hex, legacy plain text."
	(PasswordHash isHashed: stored)
		ifTrue: [^PasswordHash verify: entered against: stored].
	stored size = 64
		ifTrue: [^stored asLowercase = (Crypto hex: (Crypto sha256: entered))].
	^stored = entered
]
