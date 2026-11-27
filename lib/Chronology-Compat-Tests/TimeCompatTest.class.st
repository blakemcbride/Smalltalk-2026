"
What lib/Chronology-Compat's Time extension answers on top of Pharo's Time:
the 1983 protocol the old library still sends.  Loaded by the pharo-time
profile, as DurationCompatTest is.
"
Class {
	#name : 'TimeCompatTest',
	#superclass : 'TestCase',
	#category : 'Chronology-Compat-Tests'
}

{ #category : 'tests' }
TimeCompatTest >> testDateAndTimeNowReadsTheClockOnce [
	"Time class>>dateAndTimeNow was `Array with: Date today with: Time
	 now', two readings of the clock, so a call that straddled midnight
	 paired the day before with a time just after 00:00 -- a stamp 24
	 hours early (Bugs10 KERNA-14).  The clock is made to answer one
	 microsecond before the next local midnight and then one after; the
	 pair has to be the one instant, the day and the time of the first
	 reading, and only one reading may be taken."
	| cls saved now today offset seconds midnight pair left |
	cls := Time class.
	saved := #(#microsecondClockValue #primUTCMicrosecondsClock) collect: [:selector |
		Array
			with: selector
			with: (cls compiledMethodAt: selector)
			with: (cls whichCategoryIncludesSelector: selector)].
	now := Time primUTCMicrosecondsClock.
	today := Date today.
	offset := DateAndTime localTimeZone offset asSeconds.
	seconds := (now // 1000000 + offset) \\ 86400.
	midnight := now - (seconds * 1000000) - (now \\ 1000000) + (86400 * 1000000).
	Smalltalk at: #TimeCompatTestClock put:
		(OrderedCollection withAll: {midnight - 1. midnight + 1. midnight + 2}).
	[saved do: [:each |
		cls
			compile: (each first, ' ^(Smalltalk at: #TimeCompatTestClock) removeFirst')
			classified: (each at: 3)].
	 pair := Time dateAndTimeNow]
		ensure: [
			saved do: [:each | cls addSelector: each first withMethod: (each at: 2)].
			left := (Smalltalk at: #TimeCompatTestClock) size.
			Smalltalk removeKey: #TimeCompatTestClock].
	self assert: left equals: 2.
	self assert: pair first = today
		description: 'the Date of the reading, not the one after it'.
	self assert: pair last asSeconds equals: 86399.
	self assert: (Time microsecondClockValue - now) abs < (3600 * 1000000)
		description: 'the clock is the real one again'
]
