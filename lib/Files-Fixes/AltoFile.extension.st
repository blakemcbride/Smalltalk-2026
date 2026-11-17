"
The Alto's four disk-command words, one key each.

AltoFile's class initializer stores CRR, CCR, CCW and CWW with
`AltoFilePool at: #(CRR CCR CCW CWW ) put: #(18496 18512 18520 18536 )',
which is one key -- the Array -- and one value.  The four names were never
in the pool, so the methods that send `doCommand: CCR' read nil, and the
bootstrap made each of them an undeclared global (Bugs08 COMP-30).
Nothing on this system drives an Alto disk, so nothing failed; the pool
says what 1983 meant now.
"
Extension { #name : 'AltoFile' }

{ #category : '*Files-Fixes' }
AltoFile class >> initialize [
	"1983's own initializer, with the disk-command words stored one key
	 each where it stored the Array of their names as a single key
	 (Bugs08 COMP-30)."
	| readStream |
	#(CRR CCR CCW CWW) with: #(18496 18512 18520 18536)
		do: [:name :word | AltoFilePool at: name put: word].
	readStream := ReadStream on: #(1024 32 'SysDir.').
	#(Dfmask Boffset Dirname) do:
		[:each | AltoFilePool at: each put: readStream next].
	readStream := ReadStream on: #(1 2 3 4 5 6 7 8).
	#(Nextp Backp Unused Numch Pagen Vn Sn1 Sn2) do:
		[:each | AltoFilePool at: each put: readStream next]
]
