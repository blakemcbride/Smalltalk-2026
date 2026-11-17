"
What the 1983 image still asks of Date after Pharo's replaced it.
See Time.extension.st in this package for why these exist at all.

A method that was here and is not: Date class>>readFrom:.

It was a shim for the one form 1983 writes -- `1 January 2026' -- and it
read only that form: `4/5/82' came out as `4 January 0000', `13/13/2024' as
`13 January 0000', and `2024-01-02' as a DateError about the day.  It also
shadowed a better reader that was already installed on this class.  A
#supersede drops a class's DEFINITION and keeps every extension file on
it, so lib/Kernel-Protocol/Date.extension.st -- loaded before System-Time,
and written against nothing but newDay:month:year: with a month name,
which Pharo's Date takes as 1983's does -- was there under the shim the
whole time, reading all four of 1983's forms and refusing what is not a
date (Bugs3 B51).  The lesson is the one Time.extension.st already states:
check what the built image answers before writing a shim for it.
"
Extension { #name : 'Date' }

{ #category : '*Chronology-Compat' }
Date >> hash [
	"Timespan's: the start's hash plus the duration's.

	 lib/Kernel-Protocol gives 1983's Date `asSeconds hash' (Bugs3 B33), and
	 a #supersede keeps every extension file, so Pharo's Date had that one
	 too.  Pharo's Date has no = of its own; it inherits Timespan>>=, which
	 compares the species -- Timespan, for a Date -- the start and the
	 duration, so a Date is = to the one-day Timespan that starts where it
	 does, both ways.  With a hash of its own that the Timespan does not
	 share, equal objects hashed differently: a Set holding the Date did
	 not find the Timespan and a Dictionary kept both as two keys (Bugs08
	 KERNA-15).  The hash that goes with Timespan>>= is Timespan>>hash, which
	 is what Pharo's Date inherits; this package is loaded after
	 Kernel-Protocol, so this method is the one Pharo's Date keeps, and
	 1983's Date in the base profile keeps B33's.  Consecutive days still
	 spread: a start's hash is DateAndTime>>hash, whose day number goes
	 through hashMultiply."
	^super hash
]

{ #category : '*Chronology-Compat' }
Date class >> leapYear: yearInteger [
	"1 if it is a leap year, 0 if it is not.

	 An INTEGER, not a Boolean, and that is not a mistake: 1983's
	 daysInYear: is written `^365 + (self leapYear: yearInteger)'.  Pharo
	 spells the same question `isLeapYear' and answers a Boolean, which is
	 better and is not what the callers here expect."
	(yearInteger \\ 4 ~= 0
		or: [yearInteger \\ 100 = 0 and: [yearInteger \\ 400 ~= 0]])
			ifTrue: [^0].
	^1
]

{ #category : '*Chronology-Compat' }
Date >> subtractDate: aDate [
	"The number of days between self and aDate -- rounded, not truncated
	 toward zero, so two Dates a zone offset apart (one from a day count,
	 at UTC midnight; one by name, at local midnight) are still whole
	 days apart: 45,000 days minus five hours was 44999 (Bugs6 KERNA-29).

	 Only this much of KERNA-29.  fromDays: and fromSeconds: stay Pharo's
	 -- a Date at UTC midnight, and the local day an instant falls on --
	 because Pharo's own DateTest pins both, and that suite's recorded
	 score is the gate; so a Date from a day count and the same Date by
	 name are still not =, as they are not in Pharo."
	^((self start - aDate asDateAndTime) asNanoSeconds / 86400000000000) rounded
]

{ #category : '*Chronology-Compat' }
Date >> yyyymmdd [
	"Me as ISO 8601 writes a day, `2002-10-22', and a day before the year
	 1 as its expanded form writes it, `-0016-06-19': the sign, then four
	 digits.

	 Pharo's prints the year with printOn:base:length:padded: to four
	 characters SIGN INCLUDED, so 16 BC came out as `-016-06-19' -- three
	 digits, where DateAndTime>>printOn: in the same package writes
	 `-0016-06-19T00:00:00', and where Date class>>readFrom: took the minus
	 for a separator and answered 19 June AD 16 (Bugs08 KERNA-4).  This is
	 DateAndTime>>printYMDOn:'s layout.  A year of 10,000 or more has all
	 its digits, as there."

	| year |
	year := self year.
	^String new: 11 streamContents: [:aStream |
		year negative ifTrue: [aStream nextPut: $-].
		year abs printOn: aStream base: 10 length: 4 padded: true.
		aStream nextPut: $-.
		self monthIndex printOn: aStream base: 10 length: 2 padded: true.
		aStream nextPut: $-.
		self dayOfMonth printOn: aStream base: 10 length: 2 padded: true]
]
