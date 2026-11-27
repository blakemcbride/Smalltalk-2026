"
What the 1983 image still asks of Time after Pharo's replaced it.

pharo/System-Time supersedes the 1983 Date and Time, because the rest of
Chronology is built on Pharo's.  Supersession is not free: the 1983 library
is still there and still sends what it always sent, and a replaced class
that quietly stops answering is worse than one that is missing, because
nothing announces it.

These were found by enumerating every `Time <selector>' and
`Date <selector>' in sources/ and trying all fourteen against the loaded
image, rather than by waiting for something to break.  Five did not answer;
three of them are here and two on Date.

A method that was here and is not: Time class>>readFrom:.

It was added because the 1983 sources send it and it looked missing, on a
comment written here that said Pharo `does not answer this selector'.  Pharo
answers it perfectly well -- Time.class.st line 233 -- and does so with
nanosecond and am/pm support this version never had.  Because this package
loads AFTER System-Time, the shim did not fill a gap, it SHADOWED the real
one, and every fractional second in the suite parsed as zero.

The lesson is about compatibility shims generally, not about Time: one added
to fill a gap that is not really there is worse than nothing, because it
silently replaces something better.  Check that the selector is actually
unanswered in the built image before writing one.
"
Extension { #name : 'Time' }

{ #category : '*Chronology-Compat' }
Time class >> millisecondsToRun: timedBlock [
	"How many milliseconds timedBlock takes to answer.

	 1983's own words, and its own arithmetic: the clock is read before and
	 after and the difference answered.  MessageTally and every benchmark in
	 the image go through this."
	| started |
	started := self millisecondClockValue.
	timedBlock value.
	^self millisecondClockValue - started
]

{ #category : '*Chronology-Compat' }
Time class >> dateAndTimeNow [
	"An Array of (Date today, Time now) from one reading of the clock,
	 which is what 1983 means by it.

	 This was `Array with: Date today with: Time now', two readings --
	 Date today asks DateAndTime now and Time now asks the microsecond
	 clock itself -- and a call that straddled midnight paired the day
	 before with a time just after 00:00, a stamp 24 hours early: with the
	 clock made to answer one microsecond before local midnight and then
	 one after, it answered (27 November 2026 12:00:00.000001 am) for an
	 instant on the 28th (Bugs10 KERNA-14).  1983's divides one second
	 count into the two halves, and the st2026 profile's currentTime:
	 does the same; here one DateAndTime is split into its Date and its
	 Time."
	| now |
	now := DateAndTime now.
	^Array with: now asDate with: now asTime
]

{ #category : '*Chronology-Compat' }
Time class >> timeWords [
	"The seconds in GMT since 1 January 1901 as a four-byte ByteArray, most
	 significant byte FIRST.

	 That byte order is backwards from every other time message here and
	 from the primitives, and 1983 says so in its own comment: it is the
	 order the Alto file system wants, and AltoFile>>updateLeader: is the
	 one sender.  Kept because it is a live send and answering it is three
	 lines; the Alto disk it writes to is not something this system has, so
	 what this really buys is that the method fails for the honest reason
	 -- no disk -- rather than for a missing selector.

	 1983 builds it by asking secondClockInto: for four little-endian bytes
	 and reversing them.  Taken from Time class>>totalSeconds and shifted
	 into place instead, which says the same thing without a second array."
	| seconds bytes |
	seconds := self totalSeconds.
	bytes := ByteArray new: 4.
	1 to: 4 do: [:i |
		bytes at: i put: ((seconds bitShift: (i - 4) * 8) bitAnd: 255)].
	^bytes
]

{ #category : '*Chronology-Compat' }
Time >> = aTime [
	"Equal to another Time of the same ticks, and to nothing else.  Pharo's
	 compared ticks under a MessageNotUnderstood handler, so a Time equalled
	 any Duration under a day of the same length while Duration>>= said no
	 -- an asymmetric = that confused a Set holding both (Bugs6 KERNA-28)."
	^self class == aTime class and: [self ticks = aTime ticks]
]

{ #category : '*Chronology-Compat' }
Time class >> primUTCMillisecondsClock [
	"Whole milliseconds since midnight on 1 January 1901 UTC: Pharo's,
	 dividing by the Integer 1000 where it writes 1e3, which is a Float
	 here.  See ChronologyConstants.extension.st (Bugs08 KERNA-5)."

	^self primUTCMicrosecondsClock // 1000
]

{ #category : '*Chronology-Compat' }
Time class >> primUTCSecondsClock [
	"Whole seconds since midnight on 1 January 1901 UTC.  See
	 primUTCMillisecondsClock (Bugs08 KERNA-5)."

	^self primUTCMicrosecondsClock // 1000000
]
