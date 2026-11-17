"
Pharo's unit ratios, as Pharo means them.

In Pharo an integer mantissa with an exponent and no point is an Integer:
`1e6 class' is SmallInteger.  Here, as in the Blue Book grammar, it is a
Float, 1000000.0 -- the dialect difference manual/chapters/C-differences.tex
lists first.  pharo/System-Time is imported byte for byte, and it writes its
unit ratios that way in eight places, relying on the other reading.  Where
the ratio is a divisor of quo: or // the answer is truncated back to an
Integer and nothing shows; in the rest the package's exact Integer and
Fraction arithmetic quietly became Float arithmetic.  `ChronologyConstants
MicrosecondsInDay' was 86400000000.0, so Time class>>nowUTC worked out its
microseconds in Floats; `(Duration milliSeconds: 1500) totalSeconds' was
1.5 where Pharo answers 3/2, and a Duration past 2^53 nanoseconds, 104
days, answered a ROUNDED total; and `wholeNanoseconds' answered 999.0.
The package's 1,200 tests passed through all of it, because 999.0 = 999
and 1.5 = (3/2) (Bugs08 KERNA-5).

So each of the eight is written again in this package with the integer
spelled out: the class initializer here, totalSeconds and the three
wholeX methods in Duration.extension.st, primUTCMillisecondsClock and
primUTCSecondsClock in Time.extension.st, and millisecondsToRun in
BlockClosure.extension.st.  The five that truncated anyway are included so
that no method of the package computes with a Float its author did not
write; a check in tests/unit/test_image.c lists System-Time's methods
whose literals hold an integral Float, and Duration>>asMinutes is the one
left, because 60000000000.0 is a Float in Pharo too.
"
Extension { #name : 'ChronologyConstants' }

{ #category : '*Chronology-Compat' }
ChronologyConstants class >> initialize [
	"Pharo's, with MicrosecondsInDay an Integer: SecondsInDay * 1000000
	 where Pharo writes `* 1e6'.  See the comment above (Bugs08 KERNA-5)."

	Epoch := 2415386. 		"Julian day number of 1 Jan 1901"
	SecondsInDay := 86400.
	MicrosecondsInDay := SecondsInDay * 1000000.
	SecondsInHour := 3600.
	SecondsInMinute := 60.
	MinutesInHour := 60.
	HoursInDay := 24.
	NanosInSecond := 10 raisedTo: 9.
	NanosInMillisecond := 10 raisedTo: 6.
	NanosInMicroSecond := 10 raisedTo: 3.
	DayNames := #(Sunday Monday Tuesday Wednesday Thursday Friday Saturday).

	MonthNames := #(January February March April May June July
 			August September October November December).
	DaysInMonth := #(31 28 31 30 31 30 31 31 30 31 30 31)
]
