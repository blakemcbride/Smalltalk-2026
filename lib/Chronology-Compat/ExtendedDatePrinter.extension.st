"
A year before 1 as a Date prints it.

Pharo's ExtendedDatePrinter writes the year with printOn:base:length:padded:
to four characters, and the minus sign of a year before 1 is one of the
four: 16 BC came out as `5 March -016' and 1 BC as `5 March -001', three
digits, where DateAndTime>>printOn: in the same package writes -0016 and
Date>>yyyymmdd does since Bugs08 KERNA-4 (Bugs08 KERNA-26).  This is the
one method again with the year written as yyyymmdd writes it: the sign,
then four digits.  The two-digit year (yearFmt 2) is Pharo's, year \\ 100,
which is already a two-digit number for every year.
"
Extension { #name : 'ExtendedDatePrinter' }

{ #category : '*Chronology-Compat' }
ExtendedDatePrinter >> printDate: aDate format: formatArray on: aStream [
	"Print a description of aDate on aStream using the format denoted by
	 formatArray, #(item item item sep monthFmt yearFmt twoDigits), as
	 Pharo's does: items 1=day 2=month 3=year in the order given,
	 separated by sep (an ASCII code or a character, 0 for none);
	 monthFmt 1=09 2=Sep 3=September; yearFmt 1=1996 2=96; twoDigits
	 (missing or) 1=9 2=09.  A year before 1 is its sign and four digits;
	 see the comment above."
	| day month year twoDigits element monthFormat |
	aDate dayMonthYearDo: [ :d :m :y | day := d. month := m. year := y ].
	twoDigits := formatArray size > 6 and: [ (formatArray at: 7) > 1 ].
	1 to: 3 do:  [ :i |
		element := formatArray at: i.
		element = 1
			ifTrue: [
				twoDigits
					ifTrue: [ day printOn: aStream base: 10 length: 2 padded: true ]
					ifFalse: [ day printOn: aStream ] ].
		element = 2
			ifTrue: [
				monthFormat := formatArray at: 5.
				monthFormat = 1
					ifTrue: [
						twoDigits
							ifTrue: [ month printOn: aStream base: 10 length: 2 padded: true ]
							ifFalse: [ month printOn: aStream]].
				monthFormat = 2
					ifTrue: [ (Month nameOfMonth: month) from: 1 to: 3 do: [ :each | aStream nextPut: each ] ].
				monthFormat = 3
					ifTrue: [ aStream nextPutAll: (Month nameOfMonth: month) ] ].
		element = 3
			ifTrue: [
				(formatArray at: 6) = 1
					ifTrue: [
						year negative ifTrue: [ aStream nextPut: $- ].
						year abs printOn: aStream base: 10 length: 4 padded: true ]
					ifFalse: [ (year \\ 100) printOn: aStream base: 10 length: 2 padded: true ] ].
		i < 3
			ifTrue: [
				(formatArray at: 4) ~= 0
					ifTrue: [ aStream nextPut: (formatArray at: 4) asCharacter ] ] ]
]
