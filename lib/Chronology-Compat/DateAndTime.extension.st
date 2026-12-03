"
Three answers of Pharo's DateAndTime put right for instants before an epoch,
and the two constructors that turn a year, month and day into a Julian day
number, for dates before March of 4801 BC.

Pharo writes Fliegel and Van Flandern's formula with quo:, which truncates
toward zero, and the formula needs the floor once `year + 4800' goes below
zero: for every date before 1 March 4801 BC the day number came out one too
small, and more further back.  `DateAndTime year: -5000 month: 3 day: 1'
printed as -5000-02-28, `-4800-02-29' collided with `-4800-03-01', and
everything that goes from a year, month and day and back -- asDate,
midnight, daysInMonth, `DateAndTime fromString:' of an instant's own
printString -- answered a different day from the one it was given.  The
reader the other way, dayMonthYearDo:, uses // and was right for every day
number; Bugs6 KERNA-26 and KERNA-33 put right the three other readers below
(Bugs08 KERNA-6).
"
Extension { #name : 'DateAndTime' }

{ #category : '*Chronology-Compat' }
DateAndTime >> dayOfWeek [
	"Sunday=1, ... , Saturday=7 -- for a negative Julian day number too.
	 rem: keeps the sign, so a date before 24 November 4714 BC answered 0
	 or less and dayOfWeekName indexed below the table (Bugs6 KERNA-26);
	 \\ is floor modulus."
	^(self julianDayNumber + 1 \\ 7) + 1
]

{ #category : '*Chronology-Compat' }
DateAndTime >> asUnixTime [
	"The number of seconds since the Unix epoch (midnight 1 January 1970,
	 UTC) -- the FLOOR, which is what Unix time means and what
	 fromUnixTime: inverts.  A negative Duration keeps its seconds toward
	 zero and its nanoseconds negative, so the whole-second count of half
	 a second before the epoch was 0, and every instant before 1970 with a
	 fractional second reported the second after its own (Bugs6
	 KERNA-33)."
	^((self offset: Duration zero) - self class unixEpoch) asNanoSeconds
		// 1000000000
]

{ #category : '*Chronology-Compat' }
DateAndTime >> asSeconds [
	"The number of seconds since the epoch, 1 January 1901: the floor, for
	 the reason asUnixTime gives."
	^(self - self class epoch) asNanoSeconds // 1000000000
]

{ #category : '*Chronology-Compat' }
DateAndTime class >> julianDayNumberOfYear: year month: monthIndex day: day [
	"The Julian day number of that day of the proleptic Gregorian
	 calendar, year 0 being 1 BC: Fliegel and Van Flandern's formula as
	 Pharo's two constructors below write it, with // for the floor where
	 they write quo:.  See the comment above (Bugs08 KERNA-6).

	 p stays quo:, and must: it is -1 for January and February and 0
	 otherwise, which is what truncating (month - 14) / 12 gives, and the
	 floor would make it -2 for January.  The other three divisions are of
	 numbers that go negative before 4801 BC, and want the floor."

	| p q r s |
	p := (monthIndex - 14) quo: 12.
	q := year + 4800 + p.
	r := monthIndex - 2 - (12 * p).
	s := (year + 4900 + p) // 100.
	^(1461 * q // 4) + (367 * r // 12) - (3 * s // 4) + (day - 32075)
]

{ #category : '*Chronology-Compat' }
DateAndTime class >> basicYear: year month: month day: day hour: hour minute: minute second: second nanoSecond: nanoCount offset: utcOffset [
	"Return a DateAndTime with the values in the given TimeZone (UTCOffset).
	 Pharo's, with the day number from julianDayNumberOfYear:month:day:,
	 which is right before 4801 BC (Bugs08 KERNA-6)."

	| localSeconds utcSeconds |
	localSeconds := hour * 60 + minute * 60 + second.
	utcSeconds := localSeconds - utcOffset asSeconds.
	^self basicNew
		setJdn: (self julianDayNumberOfYear: year month: month day: day)
		seconds: utcSeconds
		nano: nanoCount
		offset: utcOffset;
		yourself
]

{ #category : '*Chronology-Compat' }
DateAndTime class >> year: year month: month day: day hour: hour minute: minute second: second nanoSecond: nanoCount offset: utcOffset [
	"Return a DateAndTime with the values in the given TimeZone (UTCOffset).
	 Pharo's, the same checks in the same order, with the day number from
	 julianDayNumberOfYear:month:day:, which is right before 4801 BC
	 (Bugs08 KERNA-6)."

	| monthIndex daysInMonth localSeconds utcSeconds |
	monthIndex := month isInteger ifTrue: [month] ifFalse: [Month indexOfMonth: month].
	(monthIndex between: 1 and: 12) ifFalse: [
		DateError signal: 'There is no ', monthIndex printString, 'th month'].
	daysInMonth := Month daysInMonth: monthIndex forYear: year.
	day < 1 ifTrue: [DateError signal: 'day may not be zero or negative'].
	day > daysInMonth ifTrue: [DateError signal: 'day is after month ends'].
	localSeconds := hour * 60 + minute * 60 + second.
	utcSeconds := localSeconds - utcOffset asSeconds.
	^self basicNew
		setJdn: (self julianDayNumberOfYear: year month: monthIndex day: day)
		seconds: utcSeconds
		nano: nanoCount
		offset: utcOffset;
		yourself
]

{ #category : '*Chronology-Compat' }
DateAndTime class >> readTimezoneOffsetFrom: stream default: defaultOffset [
	"Read and return an optional timezone offset in the form of
	 [+|-]hh[[separator]mm[[separator]ss]] or Z from stream as a Duration;
	 if there is none, answer defaultOffset.

	 Pharo's, refusing an offset whose hour is above 23 or whose minute
	 or second is above 59, with the TimeError the time of day beside it
	 is refused with (Bugs11 KERNA-6).  ISO 8601 and RFC 3339 hold an
	 offset to 23:59, and Pharo's took any two digits: `+25:00' read as
	 an offset of a day and an hour, and the printer, which writes the
	 offset's hours and minutes and not its days, printed it `+01:00', so
	 `2020-01-01T00:00:00+25:00' was read as 2019-12-30T23:00Z and printed
	 as a time that reads back 24 hours later; `+99:99' printed `+04:39'
	 and `+05:75' `+06:15'.  A malformed timestamp from outside -- a REST
	 body, a JSON field -- was not refused but read as an instant a day
	 or more from what its own printString says."
	| sign hour minute second |
	(stream peekFor: $Z) ifTrue: [^Duration zero].
	('+-' includes: stream peek) ifFalse: [^defaultOffset].
	hour := minute := second := 0.
	sign := stream next = $- ifTrue: [-1] ifFalse: [1].
	hour := self readTwoDigitIntegerFrom: stream.
	(self readOptionalSeparatorFrom: stream) ifNotNil: [
		minute := self readTwoDigitIntegerFrom: stream.
		(self readOptionalSeparatorFrom: stream) ifNotNil: [
			second := Integer readFrom: stream]].
	hour > 23 ifTrue: [
		TimeError new signal: 'An offset''s hour must be 23 or less'].
	minute > 59 ifTrue: [
		TimeError new signal: 'An offset''s minute must be 59 or less'].
	second > 59 ifTrue: [
		TimeError new signal: 'An offset''s second must be 59 or less'].
	^Duration seconds: sign * (hour * 3600 + (minute * 60) + second)
]

{ #category : '*Chronology-Compat' }
DateAndTime >> setJdn: julDays seconds: secs nano: nanoSecs offset: anOffset [
	"Pharo's, refusing an offset of a day or more either way (Bugs11
	 KERNA-6).  Every constructor and offset: comes here.  The instant is
	 computed with the whole offset, and printOn: writes only the hours
	 and minutes of it, so `offset: (Duration hours: 30)' printed
	 `+06:00' and the printString of such a DateAndTime read back as
	 another instant.  No zone is a day from UTC; the readers refuse an
	 offset hour above 23 (readTimezoneOffsetFrom:default:), and this
	 refuses what is made from a Duration or from fuzzyReadFrom:, which
	 reads the offset with Duration fromString:."
	(anOffset notNil and: [anOffset asSeconds abs >= 86400]) ifTrue: [
		TimeError new signal: 'An offset from UTC must be less than a day, not '
			, anOffset printString].
	julianDayNumber := julDays.
	seconds := secs.
	nanos := nanoSecs.
	offset := anOffset.
	self normalizeSecondsAndNanos
]
