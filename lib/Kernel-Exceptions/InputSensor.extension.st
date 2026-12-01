"
What the VM knows about this run's window, for Object>>canOpenUserInterface
and canAskUser: whether a window is open, and whether one can ever be.

Here and not in Graphics-Fixes, where hasWindow was put first (Bugs10
SIDE-113), because the two Object methods are this package's and are asked
in every image that has it: canOpenUserInterface by every error nobody
handles, through Error>>canOpenNotifier, and canAskUser by confirm:.  A
profile with this package and without Graphics-Fixes -- test_image's KERNB-4
check builds one on the Blue Book with the kernel packages and SUnit -- had
confirm: send hasWindow to an InputSensor that did not understand it, and
once canOpenUserInterface asked canHaveUser every unhandled error there was
a second one, raised in the reporting of the first, without end (Bugs10
SIDE-117).
"
Extension { #name : 'InputSensor' }

{ #category : '*Kernel-Exceptions' }
InputSensor >> hasWindow [
	"Whether this run shows a window a person can work: -run's, and not a
	 bootstrap's, an -eval's or a -serve worker's, which open none, nor a
	 build with no SDL (Bugs10 SIDE-113; Object>>canAskUser).  The VM
	 answers it, as it answers Clipboard class>>isAvailable, which asks
	 the same primitive the same question: the clipboard is the window's."

	^(self primWindowCommand: 0 with: nil) == true
]

{ #category : '*Kernel-Exceptions' }
InputSensor >> canHaveUser [
	"Whether a person can ever be at this run: not at a -serve worker's
	 nor at a bootstrap's, which never open a window nor read input, and
	 at -run's even before its window is open (Bugs10 SIDE-117;
	 Object>>canOpenUserInterface).  An image saved from a running desktop
	 brings the desktop's process with it, recorded as the desktop's, and
	 under -serve that process is resumed into its loop, as a desktop
	 image's own startup is there: the image took itself for a desktop
	 with nobody at it.  The desktop's loop asks this too, at each pass,
	 and suspends the desktop's process where the answer is no: the loop
	 went round with nobody at it for the life of the server (Bugs10
	 SIDE-120; ControlManager>>suspendWhileNobodyCanBeHere).

	 Only a no from the VM is believed: a failed primitive is nil, which
	 reads as yes, so that -run's desktop is never taken away by a
	 primitive that is missing."

	^(self primWindowCommand: 3 with: nil) ~~ false
]

{ #category : '*Kernel-Exceptions' }
InputSensor >> primWindowCommand: commandInteger with: anObject [
	"Primitive 210, Clipboard class>>primCommand:with:'s, which hasWindow
	 asks for its command 0: whether the window is open; and canHaveUser
	 for its command 3: whether a window can ever open in this run (Bugs10
	 SIDE-117); and Graphics-Fixes' mayWaitForInput for its command 4:
	 whether the desktop's loops may wait for input between passes (Bugs10
	 SIDE-121).  A failed primitive is nil, which hasWindow reads as no
	 window, canHaveUser as a run a person can be at, and mayWaitForInput
	 as a run whose loops do not wait."

	<primitive: 210>
	^nil
]
