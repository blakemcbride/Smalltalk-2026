"
The ratchet's first real turn: a Pharo package, byte for byte from
upstream, loaded onto our system.

Announcements-Core is Tier 1 -- no VM contract, nothing that waits on the
object model work of Phase F -- and it brings its own SUnit suite, which is
what makes it a turn of the ratchet rather than a file that happens to
parse.  Progress here is a number: N of M Pharo classes load and pass the
tests their own authors wrote.

ManifestAnnouncementsCore is excluded rather than deleted.  It is Pharo
tooling metadata -- lint rules for the package browser, with
PackageManifest as its superclass and no behaviour -- so it is the
loader's business to skip it, not ours to edit the file.  Every package
imported will carry one.

WeakAnnouncerTest runs, and with it the weak half of the package: a
subscription that does not keep its subscriber alive, made by `anAnnouncer
weak when:send:to:', by `aSubscription makeWeak' or by `anAnnouncer weak
when:do:for:', and taken out of the announcer once the subscriber has been
collected.  All three are built from things that live in Pharo's Kernel
rather than in Announcements -- WeakMessageSend, MessageSend>>
asWeakMessageSend and Object>>finalizationRegistry -- and the library has
them: lib/Kernel-Methods and lib/Kernel-Finalization, the registry made of
ephemerons that the Finalizer process mourns.

It also says `self timeLimit: 60 seconds', which wants Number>>seconds and
so Chronology; System-Time is loaded here for that, superseding Date and
Time exactly as pharo-time does, whose run proves the rest of the system
on them.  And testNoWeakBlock is marked <expectedFailure> -- there is no
such thing as a weak block, since a block holds its receiver -- which
lib/SUnit counts as passed while it fails.

The class was excluded until Bugs08 BB-1, on the ground that weak
references were work the object memory had not done.  That stopped being
true long before the exclusion did; what was missing was the three Kernel
pieces above, and nothing said so.
"
Profile {
	#name     : 'pharo-announcements',
	#requires : [ 'st2026' ],
	#dialect  : 'closures',
	#exclude  : [ 'ManifestAnnouncementsCore',
	              'ManifestAnnouncementsCoreTests',
	              'ManifestSystemTime', 'VirtualMachine' ],
	#supersede : [ 'Date', 'Time' ],
	#packages : [ '../pharo/System-Time', '../lib/Chronology-Compat',
	              '../pharo/Announcements-Core',
	              '../pharo/Announcements-Core-Tests' ]
}
