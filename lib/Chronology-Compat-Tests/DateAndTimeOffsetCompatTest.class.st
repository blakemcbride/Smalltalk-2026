"
A DateAndTime's offset from UTC, held to less than a day.

Pharo's reader took any two digits for the offset's hour and minute, and
its constructors any Duration, while its printer writes only the offset's
hours and minutes: `2020-01-01T00:00:00+25:00' read as 2019-12-30T23:00Z
and printed `+01:00', a string that reads back a day later (Bugs11
KERNA-6).  lib/Chronology-Compat refuses the offset instead, as the time of
day beside it is refused.  Loaded by pharo-time and scored with it in
tests/profiles.expected.
"
Class {
	#name : 'DateAndTimeOffsetCompatTest',
	#superclass : 'TestCase',
	#category : 'Chronology-Compat-Tests'
}

{ #category : 'tests' }
DateAndTimeOffsetCompatTest >> testAnOffsetOutOfRangeIsNotRead [
	"An hour above 23 or a minute above 59, either sign (Bugs11
	 KERNA-6)."
	#('2020-01-01T00:00:00+25:00' '2020-01-01T00:00:00+99:99'
	  '2020-01-01T00:00:00+05:75' '2020-01-01T00:00:00-24:00'
	  '2020-01-01T00:00:00+24') do: [:each |
		self should: [DateAndTime fromString: each] raise: TimeError]
]

{ #category : 'tests' }
DateAndTimeOffsetCompatTest >> testTheOffsetsThatAreReadPrintAsThemselves [
	"From -23:59 to +23:59 the instant read is the instant printed."
	#('2020-01-01T00:00:00+23:59' '2020-01-01T00:00:00-23:59'
	  '2020-01-01T00:00:00+14:00' '2020-01-01T00:00:00-12:00'
	  '2020-01-01T00:00:00+05:45' '2020-01-01T00:00:00Z') do: [:each | | t |
		t := DateAndTime fromString: each.
		self assert: (DateAndTime fromString: t printString) equals: t.
		self assert: t offset asSeconds abs < 86400]
]

{ #category : 'tests' }
DateAndTimeOffsetCompatTest >> testAnOffsetOfADayIsNotMade [
	"Made from a Duration of a day or more, it printed modulo a day
	 (Bugs11 KERNA-6): `offset: 30 hours' printed +06:00."
	| t |
	self
		should: [DateAndTime year: 2020 month: 1 day: 1 hour: 0 minute: 0
			second: 0 offset: (Duration hours: 30)]
		raise: TimeError.
	self should: [DateAndTime now offset: (Duration days: 1)] raise: TimeError.
	self should: [DateAndTime now offset: (Duration days: -1)] raise: TimeError.
	t := DateAndTime year: 2020 month: 1 day: 1 hour: 0 minute: 0 second: 0
		offset: (Duration hours: 23) + (Duration minutes: 59).
	self assert: (DateAndTime fromString: t printString) equals: t
]
