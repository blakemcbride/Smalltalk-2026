"
I am the main implementation of the Announcement Design Pattern, equivalent to the Observer Design Pattern in other languages.

This design pattern allows the creation of a subscription mechanism to notify subscribing objects about event happening to the system and allows them to react to it.

Users can create subclasses of Announcement, then objects can register to an announcer declaring that they want to react of the announcer is announcing this specific announcement. When the announcer will annouce it, it will notify all listeners of the announcement.

The implementation uses a threadsafe subscription registry, in the sense that registering, unregistering, and announcing from an announcer at the same time in different threads should never cause failures.

The method #prevent:during: allows one to prevent the firing of some announcements during the execution of a block wile letting the other announcements go throuht.

It is also possible to suspend the announcements during the execution of a block (either to prevent all announcements, or to announce them as a bulk after the bloc execution). This feature was originaly implemented using a boolean, but we are now using a counter because it is possible to do concurent calls to the announcer. See #testConcurrentSuspendAllWhile for an example.
"
Class {
	#name : 'Announcer',
	#superclass : 'Object',
	#instVars : [
		'registry',
		'preventedAnnouncements',
		'storedAnnouncements',
		'suspendedCount',
		'lock',
		'preventions',
		'storingDepth'
	],
	#category : 'Announcements-Core-Base',
	#package : 'Announcements-Core',
	#tag : 'Base'
}

{ #category : 'announce' }
Announcer >> announce: anAnnouncement [

	^ self isSuspended
		ifFalse: [
			| announcement |
			announcement := anAnnouncement asAnnouncement.

			"Stop if there isn't any subscriber"
			registry isEmpty ifTrue: [ ^ announcement ].

			"If the user required to prevent the current announcement, we stop here."
			(self preventedAnnouncements handlesAnnouncement: announcement)
				ifTrue: [ ^ announcement ].

			registry deliver: announcement.
			announcement ]
		ifTrue: [
			"Smalltalk-2026: under the lock, which suspendAllWhileStoring:
			 holds to make and drop the collection; two workers adding at
			 once lost one (Bugs10 KERNB-4).  See PROVENANCE.md."
			lock critical: [
				storedAnnouncements ifNotNil: [
					storedAnnouncements add: anAnnouncement ] ] ]
]

{ #category : 'private' }
Announcer >> basicSubscribe: subscription [
	^ registry add: subscription
]

{ #category : 'announce' }
Announcer >> delayAnnouncementsAfter: aBlock [
	"I will execute a block and store all the announcements I am making during the execution of this block.
	Once the execution is done, I will announce everything at once."

	(self suspendAllWhileStoring: aBlock) do: [ :announcement | self announce: announcement ]
]

{ #category : 'testing' }
Announcer >> handleSubscriberClass: eventClass [
	^ self subscriptions
		ifNil: [ false ]
		ifNotNil: [:subscriptions | subscriptions handleSubscriberClass: eventClass]
]

{ #category : 'testing' }
Announcer >> hasSubscriber: anObject [

	registry subscriptionsOf: anObject do: [:each | ^ true].
	^ false
]

{ #category : 'initialization' }
Announcer >> initialize [

	super initialize.
	registry := SubscriptionRegistry new.
	suspendedCount := 0.
	"Smalltalk-2026: the lock that suspendAllWhile:, prevent:during: and
	 suspendAllWhileStoring: hold for their read-modify-writes, and the
	 state they keep under it, made here rather than on first use, which
	 would be a race of its own (Bugs10 KERNB-4).  See PROVENANCE.md."
	lock := Mutex new.
	preventions := OrderedCollection new.
	preventedAnnouncements := AnnouncementSet new.
	storingDepth := 0
]

{ #category : 'testing' }
Announcer >> isSuspended [

	^ suspendedCount > 0
]

{ #category : 'statistics' }
Announcer >> numberOfSubscriptions [
	^ registry numberOfSubscriptions
]

{ #category : 'announce' }
Announcer >> prevent: anAnnouncementClass during: aBlock [
	"This method allows one to ensure that an Announcement class or an AnnouncementSet will never be announced during the execution of a block.
	One of the goal can be for example to allow to send messages that should announce something without doing the announcement multiple times while letting the other announcements pass throught."

	"Smalltalk-2026: every prevention in force is kept in preventions, a
	 class once for each prevent:during: still running, and
	 preventedAnnouncements is made from it afresh, under the lock, as
	 each one begins and ends.  Pharo's took a copy of the set, added
	 the class to the set in place, and put the copy back at the end:
	 right only while the preventions nest, which they do in one process
	 and not across workers -- one ending put back a copy taken before
	 another began, and that one's class stayed prevented for good, and
	 an announce: on a third worker walked the set while it grew (Bugs10
	 KERNB-4).  The set is never changed once it is in place, so announce:
	 reads it with no lock.  And entered is set as soon as the class is in
	 preventions, before the set is made (Bugs10 SIDE-5): set after, an
	 OutOfMemory or RecursionDepthExceeded the VM raised in the making --
	 an allocation and a send -- left the class in preventions with
	 nothing to take it out, prevented for good from the next set made.
	 See PROVENANCE.md."
	| entered |
	entered := false.
	[
	lock critical: [
		preventions add: anAnnouncementClass.
		entered := true.
		preventedAnnouncements := AnnouncementSet withAll: preventions ].
	aBlock value ] ensure: [
		entered ifTrue: [
			lock critical: [
				preventions remove: anAnnouncementClass ifAbsent: [ nil ].
				preventedAnnouncements := AnnouncementSet withAll: preventions ] ] ]
]

{ #category : 'accessing' }
Announcer >> preventedAnnouncements [

	^ preventedAnnouncements ifNil: [ preventedAnnouncements := AnnouncementSet new ]
]

{ #category : 'subscription' }
Announcer >> removeSubscription: subscription [
	"Remove the given subscription from the receiver"

	^ registry remove: subscription
]

{ #category : 'private' }
Announcer >> replace: subscription with: newOne [
	^ registry replace: subscription with: newOne
]

{ #category : 'accessing' }
Announcer >> subscriptions [

	^ registry
]

{ #category : 'accessing' }
Announcer >> subscriptionsForClass: subscriberClass [
	"Return the list of subscription for a given class"
	^ self subscriptions subscriptionsForClass: subscriberClass
]

{ #category : 'announce' }
Announcer >> suspendAllWhile: aBlock [
	"Returns the result of the block execution."

	"Smalltalk-2026: the count is changed under the lock, and given back
	 only by a call that took it.  Pharo's `suspendedCount :=
	 suspendedCount + 1' is a read and a store, and two workers between
	 the two lost one of them: 8 x 5,000 balanced calls left the count at
	 79, isSuspended true for the rest of the image's life, and every
	 later announce: delivered to nobody (Bugs10 KERNB-4).  See
	 PROVENANCE.md."
	| entered |
	entered := false.
	^ [
	lock critical: [
		suspendedCount := suspendedCount + 1.
		entered := true ].
	aBlock value ] ensure: [
		entered ifTrue: [
			lock critical: [ suspendedCount := suspendedCount - 1 ] ] ]
]

{ #category : 'announce' }
Announcer >> suspendAllWhileStoring: aBlock [
	" Suspend all the announcements, storing them in an OrderedCollection, then returns this collection"

	"Smalltalk-2026: the collection is made by the first of the calls in
	 force and dropped by the last, counted in storingDepth under the
	 lock.  Pharo's asked `storedAnnouncements isNotNil' and stored after
	 it, so two workers starting together each made one and the
	 announcements stored in the first were lost, and one finishing
	 dropped the collection another was still storing into, which then
	 answered nil (Bugs10 KERNB-4).  See PROVENANCE.md."
	| stored entered |
	entered := false.
	[
	lock critical: [
		storingDepth = 0 ifTrue: [ storedAnnouncements := OrderedCollection new ].
		storingDepth := storingDepth + 1.
		stored := storedAnnouncements.
		entered := true ].
	self suspendAllWhile: aBlock ] ensure: [
		entered ifTrue: [
			lock critical: [
				storingDepth := storingDepth - 1.
				storingDepth = 0 ifTrue: [ storedAnnouncements := nil ] ] ] ].
	^ stored
]

{ #category : 'accessing' }
Announcer >> suspendedCount [

	^ suspendedCount
]

{ #category : 'accessing' }
Announcer >> suspendedCount: anInteger [ 
	suspendedCount := anInteger
]

{ #category : 'subscription' }
Announcer >> unsubscribe: anObject [
	"Unsubscribe all subscriptions of anObject from the receiver"

	registry removeSubscriber: anObject
]

{ #category : 'weak' }
Announcer >> weak [
	"announcer weak subscribe: foo"
	^ WeakSubscriptionBuilder on: self
]

{ #category : 'subscription' }
Announcer >> when: anAnnouncementClass do: aValuable for: aSubscriber [
	"Subscribe aSubscriber to announcements of anAnnouncementClass class. 
	 When the announcement is raised, aValuable is executed."

	^ registry add: (AnnouncementSubscription new
			   announcer: self;
			   announcementClass: anAnnouncementClass;
			   action: aValuable;
			   subscriber: aSubscriber;
			   yourself)
]

{ #category : 'registration api' }
Announcer >> when: anAnnouncementClass send: aSelector to: anObject [
	"Declare that when anAnnouncementClass is raised, anObject should receive the message aSelector.
    When the message expects one argument (eg #fooAnnouncement:) the announcement is passed as argument.
    When the message expects two arguments (eg #fooAnnouncement:announcer:) both the announcement and
    the announcer are passed as argument"

	^ self
		when: anAnnouncementClass
		do: (MessageSend receiver: anObject selector: aSelector)
		for: anObject
]
