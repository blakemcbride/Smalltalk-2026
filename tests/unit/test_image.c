/*
 *  Copyright (c) 2026 Blake McBride
 *  All rights reserved.
 *
 *  The 1983 class library, bootstrapped and running.
 *
 *  test_library.c proves the library PARSES.  This proves it runs: 226
 *  classes and 4517 methods are compiled into a live object memory and then
 *  asked to compute, with the answers checked.  Nothing of Xerox's is in the
 *  result -- the sources are the MIT ones in sources/ -- and nothing of ours
 *  is either beyond the VM: 3 factorial is answered by Number>>factorial as
 *  Xerox wrote it, not by anything in kernel/Kernel.st.
 *
 *  This is the prerequisite Phase 8 was waiting on.  MVC is 30-odd classes
 *  sitting on top of Collection, Stream, Rectangle and Form, and none of it
 *  could be attempted while the image held only the 36 kernel classes.
 */

#include "st_test.h"

#ifdef ST_OM_MT

#include "om.h"
#include "interp.h"
#include "compiler.h"
#include "bootstrap.h"
#include "profile.h"
#include "census.h"
#include "gfx.h"
#include "st_sched.h"
#include "finalize.h"
#include "source.h"
#include "tonel.h"
#include "st_port.h"
#include "prim.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#ifdef ST_HAVE_SDL3
#include <SDL3/SDL_keycode.h>     /*  the keycodes test_bugs7d_gui sends  */
#endif


/*
 *  The image these tests build is the 1983 library plus the one package
 *  lib/ adds for closures.  Both halves are named so that a count which
 *  moves says WHICH half moved: the Xerox numbers are what they have always
 *  been, and anything else is ours.
 */
#define BLUEBOOK_CLASSES        226
#define BLUEBOOK_METHODS        4521
#define BLUEBOOK_CATEGORIES     41
/*
 *  These moved when this test started building from the profile instead of
 *  from a list of its own: 24 -> 37 classes, 420 -> 519 methods, 6 -> 9
 *  categories.  Nothing was added to lib/ to cause it.  The difference IS
 *  the drift -- the twenty-two files the profile had been loading and this
 *  test had not, among them the whole of lib/Concurrency, ClassTestCase,
 *  MessageSend, SharedPool and the exception classes added this session.
 */
/*
 *  43 -> 58 is lib/Database and lib/Database-Tests: twelve classes for the
 *  database itself and three of tests.  It is the largest single addition
 *  lib/ has had, and every one of the twelve is a class this system did not
 *  previously have any spelling of -- there is nothing in the 1983 image
 *  between an SQL string and a result set.
 */
/*
 *  58 -> 67 is lib/Json and lib/Json-Tests: JSONObject, JSONArray, the
 *  parser, the writer and the one error class they all raise, and four
 *  classes of tests.  The 1983 image has no name for any of it -- JSON is
 *  fifteen years younger than the image is -- so every one of the nine is
 *  new here in the same way lib/Database's twelve were.
 *
 *  67 -> 69 is JSONFixture and DbFixture, which hold the objects
 *  test_parallel_json and test_parallel_db hand to every worker.  They are
 *  classes rather than expressions for the reason ConcurrencyFixture is:
 *  the compiler resolves a global to its Association at COMPILE time, so a
 *  name installed later with `Smalltalk at:put:' is not the name a method
 *  compiled afterwards refers to.
 */
/*
 *  69 -> 71 is LibraryLocks, which holds the locks the 1983 library never
 *  had -- for the Symbol table, Smalltalk, the dependents table, the open
 *  directories and the method dictionaries -- and DelayTest, for the Delay
 *  whose timing process was rewritten to survive a stale timer signal.
 */
/*
 *  71 -> 77 is lib/Network and its tests: Socket, the one class that
 *  knows primitive 208 exists; ServerSocket and SocketStream above it;
 *  NetError, which carries the operating system's own words; and two
 *  classes of tests over the loopback interface.  The 1983 image had no
 *  network -- the Alto talked to the Ethernet through a different machine
 *  -- so all six are new in the way the database's twelve were.
 */
/*
 *  77 -> 84 is lib/Tonel and its tests: TonelReader, which reads Pharo's
 *  package format into a running image the way src/compiler/tonel.c reads
 *  it into a bootstrap; TonelWriter, its inverse, exact on the round trip;
 *  TonelSource, the registry that reloads a class when its file changes
 *  and writes the file when the class does; TonelError; and three classes
 *  of tests.  A server loads its services through these on the first
 *  request for them.
 */
/*
 *  84 -> 95 is lib/JSON-RPC-Server and its tests: what Tomcat was to Kiss.
 *  HttpServer, HttpConnection, HttpRequest, HttpResponse, HttpPart,
 *  HttpStaticFileHandler, HttpCodec and HttpError -- eight -- and three
 *  classes of tests, one of them a client written on the raw socket so
 *  that what is tested is the wire.
 */
/*
 *  95 -> 111 is lib/Rest-Server and its test: Kiss's restServer package as
 *  fifteen classes -- the server, the dispatcher that speaks Kiss's wire
 *  format, the request a service sees, the service superclass, the loader
 *  that reads a service's Tonel file on first use, the session cache and
 *  its user records, the connection pool, five errors, the log and the
 *  uuid -- and RestServerTest, which drives the whole stack over the
 *  loopback interface against tests/rest-backend.
 */
/*
 *  111 -> 118 is lib/Crypto and its tests: what a stored password rests
 *  on.  Crypto, the face of primitive 209 (SHA-256, HMAC, PBKDF2, random
 *  bytes, a constant-time compare, all in src/crypto); Base64; PasswordHash,
 *  Kiss's stored format byte for byte; CryptoError; and three classes of
 *  tests, one of which verifies the hash Kiss's own demo database stores.
 */
/*
 *  118 -> 119 is lib/Web-Demo-Tests: WebDemoTest, which starts the demo
 *  application -- demo/backend and Kiss's front end under demo/frontend --
 *  on a port the system picks and drives it the way a browser does.  The
 *  demo's own classes are not counted: they are Tonel files the server
 *  loads on the first request for them, not packages in the image.
 */
/*
 *  119 -> 125 is lib/HTTP-Client and lib/LLM with their tests: HttpUrl,
 *  HttpClient and HttpClientResponse -- the other half of JSON-RPC-Server,
 *  as far as a program calling a service needs it -- Ollama, a local model
 *  server asked three things through that client, and the two test
 *  classes, whose replies come from a listener of their own on the
 *  loopback interface so that chunked bodies are tested on the wire.
 */
/*
 *  125 -> 127 is lib/Clipboard and its test: the system's clipboard, which
 *  the 1983 editor's copy, cut and paste now fill and read, so that text
 *  crosses between a workspace and the rest of the desktop; and the test
 *  of the one piece of logic in it, the line ends.
 */
/*
 *  127 -> 143 is lib/LLM built out, lib/HTTP-Client's fourth class, and
 *  their tests.  LLM is the abstract model -- the configuration, the HTTP,
 *  the tool loop, the conversation -- with Anthropic, OpenAI, OpenRouter
 *  and Ollama under it, each knowing only its service's wire; LLMTool,
 *  LLMToolCall, LLMConversation and LLMError beside it; Qdrant, where the
 *  embeddings go.  HttpBodyStream reads a reply as it comes, which a
 *  model's streamed answer needs.  And LLMTestCase, the listener that
 *  keeps every request so the tests check the wire, with a test class per
 *  service and one for the conversation.
 *
 *  143 -> 146 with the Bugs1 fixes: SyntaxErrorNotification, so a syntax
 *  error with no requestor signals instead of opening a window and
 *  suspending the process; NonBooleanReceiver, so a conditional given
 *  something that is not a Boolean is an error a handler can name rather
 *  than the end of the VM; BlockTemporaryNode, which is how the image's
 *  own Parser now carries `[:x | | t | ...]'; and OutOfMemory, which the
 *  interpreter raises where it used to print a line and stop.
 *
 *  147 -> 148 with the Bugs2 fixes: RecursionDepthExceeded, which the
 *  interpreter raises when a stack passes ST_MAX_CALL_DEPTH frames.  A
 *  method that does not stop calling itself used to reach five million
 *  frames, twelve gigabytes and the end of the process; it is now an Error
 *  one request can catch.
 *
 *  148 -> 149 with St80FileTest, in lib/Library-Tests: file names and the
 *  File List's pattern pane, which is where a person types a path.
 *
 *  149 -> 153 with the Bugs3 fixes: CorruptMethod, which the interpreter
 *  raises where a literal index, an instruction pointer or a stack pointer
 *  in a context points outside what it belongs to -- it used to trust all
 *  three and segfault; MonitorTest and ProcessTest in lib/Concurrency-Tests,
 *  for a Monitor that is finally reentrant and for terminate, suspend and
 *  signalException: reaching a process another worker is running; and
 *  St80ExceptionTest in lib/Library-Tests, for an ensure: block that used
 *  to run twice and a handler guard that is not a class.
 *
 *  153 -> 154 with the Bugs4 fixes: Finalizer, the process that drains the
 *  ephemerons the collector has fired and sends each one #mourn.  Nothing
 *  sent it before, so a WeakKeyDictionary held every key it had ever been
 *  given -- weak in name and strong in fact.
 *
 *  154 -> 155 with St80CompilerTest, which asks what a `do it' is given: a
 *  ReadStream positioned at the selection, and nothing above it.
 *
 *  155 -> 156 with Bugs07 SCHED-5: DeferredStop, the terminate or the
 *  exceptions put off to the end of a critical: section, kept in the
 *  section's unwind block in place of a block that raised or terminated
 *  wherever the section happened to be unwound.
 *
 *  156 -> 157 with Bugs07 KERNB-7: UnhandledError, which Error>>
 *  defaultAction offers an error as before it reports it, so that a
 *  handler for it takes exactly the errors no other handler takes.
 *
 *  157 -> 158 with Bugs08 KERNB-16: MessageSpy, one MessageTally spy's
 *  process, rate, block and timer, which 1983 kept in four class
 *  variables every spy in the image shared.
 *
 *  158 -> 161 with Bugs08 BB-1: WeakMessageSend in lib/Kernel-Methods,
 *  and FinalizationRegistry and its ephemeron FinalizationRegistryEntry
 *  in lib/Kernel-Finalization, which a weak Announcements subscription
 *  is made of.
 */
#define LIB_CLASSES             161
/*
 *  This number is a ratchet and is meant to move: lib/ is where every
 *  divergence from the frozen 1983 sources lives, so it grows whenever a
 *  ported package turns out to need protocol 1983 never had.
 *
 *  352 -> 396 is the Chronology suites being made to pass, and they now do:
 *  633 of 633, from 275.  Almost all of it is Collections, Streams and
 *  Integer protocol that Pharo assumes and 1983 does not have a name for --
 *  readStream, second, printOn:base:length:padded:, the bitwise << and & --
 *  plus TimedOut and Process>>signalException:, which is what a timeout
 *  needs to interrupt the process it is watching.
 */
/*
 *  604 with Graphics-Fixes, whose two are Paragraph class>>initialize --
 *  1983's one line, kept -- and repairCaretOffset, which turns the caret's
 *  offset into the hot spot it was always meant to be.
 *
 *  687 with Scroll-Wheel, whose five are the wheel: InputSensor>>wheelDelta
 *  reads the counter the window fills, ScrollController answers it in
 *  controlActivity through scrollByWheel and wheelScrollAmount, and
 *  ParagraphEditor repeats the first of those because it overrides
 *  controlActivity and does not send super -- which is every text view in
 *  the system.
 *
 *  678 with Files-Fixes, which is what it costs to let a directory hold a
 *  directory: directoryFromName:setFileName: splits the designator at its
 *  last separator, isDirectoryNamed: and directoryNamed: answer for a file
 *  system that has them and for 1983's that does not, and a
 *  PosixFileDirectory reads the directoryName 1983 gave it and never used
 *  -- fileNames, initFileName: and pathFor:.  Above that, FileList>>getFile
 *  enters a directory rather than reading it, FileList>>pattern answers
 *  text a text pane can compose, and FileModel>>text is left to files --
 *  translating the line ending on the way in and back again on the way out,
 *  since a Paragraph breaks on the carriage return of 1983 and a file on
 *  disk is as likely to be written in either of the other two.
 *
 *  700 when a FILE OUT was given the same treatment the viewed file already
 *  had.  1983 wrote carriage returns because the Alto did, and nothing now
 *  reads them: a filed-out class opens in an editor and in a diff as one
 *  line thousands of characters long.  TextFileStream is a FileStream that
 *  writes the host's ending instead -- FileStream class>>nativeLineEnd asks
 *  primitive 254 which that is -- reached through File>>asTextFileStream
 *  and FileDirectory>>textFile:, and the four methods that open a file out
 *  now open it that way.  PositionableStream>>nextChunk is the other half:
 *  it turns every ending back into a carriage return as source is read, so
 *  filing in what this system filed out does not fill the browser with
 *  methods that display as a single line.  Thirteen with the `new' the
 *  bootstrap synthesizes for the new class.
 *
 *  702 with lib/Browser-Sorting, which is two methods: the browser's
 *  category and protocol panes were in the order things were made in,
 *  because Categorizer appends a category and sorts only the elements
 *  inside one.
 *
 *  707 with lib/Keyboard-Map, which is five.  The arrow keys reached nothing
 *  at all -- every SDL keycode above 127 was dropped where it arrived -- and
 *  a key that reaches the image without a place in the keyboard map is not
 *  inert either: it decodes to 255, unassigned, which ParagraphEditor types.
 *
 *  708 with lib/Confirm-Nag, which is one: BinaryChoiceController>>
 *  isControlActive.  A confirm insisted on an answer by flashing its view
 *  until the pointer came back, and the same controller drives the View
 *  holding the yes and no switches, so the switches strobed whenever the
 *  pointer was anywhere else in the dialog.
 *
 *  708 -> 1077 is lib/Database and its tests: the ODBC gateway, connection,
 *  command, cursor, record, query builder and join graph, and the 43 tests
 *  that hold them.  A large number for one package, and most of it is the
 *  query builder, which is a code generator and generators are wide.
 */
/*
 *  1077 -> 1337 is lib/Json and its tests: 152 methods of package, 99 of
 *  tests, and the nine `new' the bootstrap synthesizes for the nine new
 *  classes.
 *
 *  94 of the 152 are JSONObject and JSONArray, which looks like a lot for
 *  two containers and is the whole point of the port: 28 of them are the
 *  typed accessors -- stringAt:, numberAt:, integerAt:, floatAt:,
 *  booleanAt:, objectAt: and arrayAt:, each with an ifAbsent: variant, on
 *  both classes.  That breadth is what org.kissweb.json has and what makes
 *  reading a document a line at a time instead of a type test at a time.
 *  The parser and the writer together are 44.
 *
 *  1337 -> 1358 with the locking: JSONObject and JSONArray each gained the
 *  private snapshot their enumerations are built on, DbSchemaGraph gained
 *  the four `basic' methods that do its work with the lock already held,
 *  and the two fixtures gained their accessors.  A guarded class needs a
 *  door and a room, and that is what the extra methods are.  1360 with the
 *  two tests that hold the snapshot rule in place.
 *
 *  1361 is one method REPLACED rather than added: lib/Concurrency's
 *  SmallInteger>>printOn:base:, which puts its digits on the stack where
 *  1983's put them in a class variable shared by every integer in the
 *  image.  A replacement still compiles, so it still counts.
 *
 *  1362 is another replacement: lib/Collections-Protocol's String>>hash,
 *  primitive 223 over every character, where 1983's read three of them
 *  and gave 'key1'..'key200' eleven distinct values.
 *
 *  1369: OrderedCollection>>removeIndex: now takes the index at: takes and
 *  answers the element, where 1983's took an index into the Array behind
 *  the collection and was private in all but name.  Three replaced
 *  (removeIndex:, remove:ifAbsent:, removeAllSuchThat:), two added
 *  (removeAt:, and removeBasicIndex: for the 1983 body), and two tests.
 *
 *  1418: the audit of what the 1983 library shares without a lock, and
 *  what cores did to it (doc/CONCURRENCY.md).  LibraryLocks and its six
 *  methods; Symbol class>>intern: and rehash serialized, with the 1983
 *  body as basicIntern:; Smalltalk's writers and readers under one lock,
 *  with lockedAt:put: for the body; Object's four dependents methods;
 *  CompiledMethod>>setTempNamesIfCached: reading its cache once;
 *  SystemDictionary>>classNames likewise; FileDirectory's five methods on
 *  ExternalReferences; Behavior's three method-dictionary writers;
 *  Compiler>>evaluate:in:to:notifying:ifFail: running the method through
 *  withArgs:executeMethod: instead of installing #DoIt; ProcessorScheduler
 *  activePriority, terminateActive and yield asking THIS worker; Delay's
 *  nine, for a timing process that tolerates a stale signal; and
 *  DelayTest's four.
 *
 *  1430: TextCollector's eleven writers under a Transcript lock, and the
 *  holdingTranscript: that gives it to them -- ThreadSanitizer watched
 *  eight workers write into one String while become: replaced it.
 *
 *  1526: lib/Network.  Socket's thirty-odd -- the primitive, the arm and
 *  wait loop that every read and write is built on, the timed wait,
 *  close that wakes a waiter -- ServerSocket's five, SocketStream's
 *  twenty over lines and counted reads and buffered writes, NetError's
 *  three, SystemDictionary>>arguments, and twenty-eight tests.
 *
 *  1629: lib/Tonel.  TonelReader's thirty, TonelWriter's dozen, TonelSource's
 *  fifteen, the two Browser paths -- compile:classified:notifying: and
 *  removeSelector: -- and the class-definition message, each kept as a
 *  basic... for the reader and hooked for the file; Scanner>>scanToken,
 *  so that the image's own compiler reads `:=' as assignment, which it
 *  never had to before a file written in that spelling was compiled here;
 *  ReadWriteStream>>setToEnd, without which every method compiled in a
 *  test run was logged over the last; PosixFile>>modificationTime; and
 *  twenty-four tests.
 *
 *  1797: lib/JSON-RPC-Server.  HttpRequest's thirty over the request line,
 *  the headers, the body and a multipart body; HttpServer's twenty-five;
 *  HttpResponse's twenty; HttpCodec's ten; the rest smaller; and
 *  twenty-nine tests, more than a third of them requests the parser must
 *  refuse.  SocketStream gained space, tab and cr, which a Stream that
 *  is not a WriteStream does not inherit.
 *
 *  1976: lib/Rest-Server.  RestServer's forty over configuration and the
 *  components; RestDispatcher's fifteen, the protocol; RestRequest's
 *  twenty-five; the loader, the cache, the pool and the user record; the
 *  five errors' handful; and sixteen tests.
 *
 *  2041: lib/Crypto.  Crypto's ten over primitive 209, Base64's seven,
 *  PasswordHash's ten, the error's one, and thirty across the three test
 *  classes -- fifty-eight -- plus the seven `new's the bootstrap
 *  synthesizes, one per class.
 *
 *  2047: the server's startup hook.  RestServer's initClass,
 *  withConnectionDo: and closePool, the loader's classFor:ifAbsent:, and
 *  two tests of an Init class told init: before the listener opens and
 *  init2: before the first request.
 *
 *  2066: lib/Web-Demo-Tests.  WebDemoTest's nine tests and the ten
 *  private methods under them -- a client on the raw socket that GETs a
 *  page and POSTs a request -- and the one `new' the bootstrap adds.
 *
 *  2071: a selector nobody has defined yet is interned, not put to a
 *  menu.  Parser>>makeNewSymbol:startingAt: superseded in lib/Tonel,
 *  TonelReader's editor and internsNewSelectors, and two tests -- one of
 *  which loads a method that sends a selector defined later in its file,
 *  which every test had passed and the server had refused.
 *
 *  2087: another origin.  HttpCodec's hostOf:, HttpRequest's origin,
 *  hostName and isPreflight, HttpServer's dispatch: split out of handle:
 *  and its allowsOrigin:, allow:for: and preflightFor:, and eight in the
 *  tests -- six of them tests, two of them a request written whole.
 *
 *  2170: lib/HTTP-Client and lib/LLM.  HttpUrl's eleven, HttpClient's
 *  eight, HttpClientResponse's fifteen (three ways a body ends), Ollama's
 *  seventeen with the four text substitutions on the class side,
 *  RestRequest's environmentAt: for a service reading its settings, and
 *  twenty-five across the three test classes -- plus the six `new's --
 *  and SocketTest's one for a name with two addresses, which the demo's
 *  Ollama found: `localhost' was ::1 first and the server was on
 *  127.0.0.1, and connectTo:port: now tries every address in turn.
 *
 *  2186: lib/Clipboard.  Clipboard's six over primitive 210 and the two
 *  line-end translations, ParagraphEditor's copySelection, cut and paste
 *  superseded to touch the system's clipboard, four tests, and the two
 *  `new's.
 */
/*
 *  2439: lib/LLM built out, and TLS.  Socket's startTls:, the timed form,
 *  isSecure, isTlsAvailable and environmentAt: over primitive 208's five
 *  new commands, with the two cross-direction waits; Smalltalk
 *  environmentAt:; HttpClient's do: forms, put and delete; HttpBodyStream;
 *  HttpClientResponse's body made lazy.  LLM's forty-odd -- the
 *  configuration, the loop, the HTTP, the images; the four services'
 *  wires; LLMConversation, LLMTool, LLMToolCall, LLMError; Qdrant.  And
 *  the tests: LLMTestCase's listener, thirty-three tests, four of them
 *  in HttpClientTest and SocketTest for the streaming and the TLS.
 *
 *  2439 -> 2515 is the Bugs1 audit worked through: lib/Compiler-Fixes, which
 *  teaches the image's own compiler the four constructs the C bootstrap
 *  compiler already accepted (86 of the image's own methods could not be
 *  re-parsed by the image holding them, and now none cannot); the four
 *  Object accessors and Number>>retry:coercing: rewritten so an unhandled
 *  error RETURNS instead of falling through and looping forever; the
 *  numeric tower's exact truncated, full-precision trig and a hash that
 *  agrees with = across Integer, Float and Fraction; and the small protocol
 *  the audit found missing.
 *
 *  2528 -> 2529 is InputSensor class>>shiftedKeys: the keyboard map 1983
 *  built is the Alto's, and three of its shifted punctuation keys are not
 *  what a keyboard made since answers.
 *
 *  2529 -> 2530 is File class>>initialize: 1983 put 3 in FilePool at #Shorten
 *  and every reader of it asks `rwmode bitAnd: Shorten', so the shorten bit
 *  was never set and no file written through a stream was ever truncated.
 *
 *  2530 -> 2577 is the Bugs2 fixes, and they are worth naming by what they
 *  repair rather than by count.  The hash contract: SequenceableCollection,
 *  Array and Interval hash over every element, so an OrderedCollection or a
 *  ByteArray can be a Set element or a Dictionary key at all, and a
 *  Dictionary keyed by Arrays stops being a linear scan -- 4,000 of them
 *  went from 26 seconds to 82 milliseconds.  LinkedList goes the other way,
 *  to identity =, because a Semaphore is one and its contents are whoever
 *  is waiting on it this instant.  Set, IdentitySet and CollectionElement,
 *  so `aSet add: nil' adds one.  Bag = and hash, and a Bag that refuses a
 *  negative number of occurrences.  ZeroDivide from Float>>/, Integer>>//,
 *  Fraction>>reciprocal and Number>>reciprocal, where only SmallInteger
 *  raised it before.  Object>>halt, halt:, notify:, confirm:, inspect and
 *  basicInspect, which opened a window a headless image can never dismiss.
 *  Time normalising its hours.  Float>>raisedTo: through the machine's pow.
 *  And the Blue Book protocol Bugs2 found missing: Behavior>>compile:,
 *  compile:notifying:, OrderedCollection>>removeFirst:, removeLast:,
 *  add:afterIndex:, String>>trimSeparators, PositionableStream>>collect:
 *  and a skip: that clamps.
 *
 *  2577 -> 2576 is a method REMOVED: lib/Kernel-Protocol's Object extension
 *  defined identityHash twice, and the two were not the same method.  Tonel
 *  loads a file in order, so the later one -- `^self basicIdentityHash' --
 *  had always won; the earlier was `<primitive: 75>' falling back on
 *  `^self hash', which is a VALUE hash for every class lib/ has given one,
 *  and it would have come back the day somebody reordered the file.
 *
 *  2576 -> 2583 is the rest of the keys a keyboard made since the Alto has.
 *  lib/Keyboard-Map had the four arrows; it now has home, end and the delete
 *  that goes forward, and control makes left and right step a word and home
 *  and end address the whole text.  Seven methods: InputSensor>>
 *  keyboardEventPeek, which answers the keystroke undecoded so that the
 *  editor can read the control bit as it was when the key was struck rather
 *  than as the hardware has it now; and six on ParagraphEditor --
 *  editingKey:typeIn:, deleteForward:, indexOfWordStartBefore:,
 *  indexOfWordStartAfter:, indexOfLineStartAt: and indexOfLineEndAt:.
 *  cursorKeyCodes became editingKeyCodes and cursorIndexFor: became
 *  cursorIndexFor:control:, which is a rename each and costs nothing.
 *
 *  2583 -> 2603: seven for the paths a person types into the File List's
 *  pattern pane -- a leading tilde, the dot segments, a directory name
 *  entered rather than matched, and a pattern matched against the local
 *  name it was cut from -- and thirteen in St80FileTest for them.
 *
 *  2603 -> 2609: four for `new' on the File List's list menu -- the menu
 *  itself, which now answers one command when nothing is selected; the
 *  command; where a bare name is taken; and the directory the pattern says
 *  the list is showing -- and two tests for the last two of them.
 *
 *  2609 -> 2613: the two openers and the list pane they now share, so that
 *  the pane is opened with a selector to ask the model which row to
 *  highlight, and a test that it keeps the selection when the rows are
 *  rebuilt.
 *
 *  2613 -> 2622: seven for the mark a directory carries in the list pane --
 *  the mark itself, the rows, the row one name is shown in, the name a row
 *  stands for, the selection reported as a row, and the one question about
 *  a designator that three methods each carried a copy of -- and two tests.
 *
 *  2622 -> 2627: three for the way up, which a directory listing holds so
 *  that going up is a row to select rather than a path to type -- the name
 *  of the place above, putting it in the list, and telling that name from
 *  the rest -- and two tests.
 *
 *  2627 -> 2920 is the Bugs3 fixes, sixty-four findings from a third
 *  outside-in audit, and the count is large because the audit reached
 *  every layer at once.  The hash functions: Float from all sixty-four
 *  bits, LargeInteger over every digit, Date from its seconds, Point and
 *  Rectangle without the cancelling xor, and Set, Dictionary, IdentitySet
 *  and LiteralDictionary mixing a hash before `\\ length' so a table whose
 *  size is a power of two stops putting every round number in one slot --
 *  a Set of 20,000 Floats went from 64 seconds to under one.  Exact
 *  comparison of an Integer or Fraction with a Float (asExactFraction),
 *  LargeInteger>>asFloat rounded once, Float>>rounded without the addition
 *  that rounded first, ln, sqrt and log of an Integer past 1e308, gcd: with
 *  zero, a printString: base refused outside 2..36.  Copies that copy:
 *  Dictionary, Bag and IdentityDictionary postCopy, SortedCollection
 *  refusing the positional adders and keeping its block through every copy,
 *  deepCopy answering self for blocks, contexts, classes, methods and
 *  processes.  Streams over an OrderedCollection, FileStream agreeing with
 *  ReadStream past the end, a file whose stat size is zero read to its end,
 *  Time reading noon as noon, Date refusing what is not a date in one
 *  sentence, a Random with 53 bits and a seed, a stable sort:, and the
 *  smaller protocol Bugs3 found missing -- copyFrom:, space:, tab:,
 *  subStrings:, valuesDo:, valueWithExit, display:, Number readFrom: a
 *  String.  The process protocol: terminate, suspend, resume and
 *  signalException: over primitives 231 and 232 so that they reach a
 *  process another worker holds, terminate running the unwind blocks, a
 *  reentrant Monitor, a Delay validated before it is published, ensure:
 *  disarming itself through runUnwindBlock, and a handler guard that is not
 *  a class raising instead of hanging.  The servers: percent-decoding of
 *  lowercase escapes, a digit cap and a linear conversion in JSONParser,
 *  header values refused with CR or LF in them, Symbol class>>lookup: so an
 *  unknown _class or _method is never interned, the RFC 7230 framing
 *  refusals, every ODBC bind checked, a body cap on the HTTP client, a
 *  realPathNamed: so a symlink cannot leave the doc root, and HEAD
 *  answering GET's length.  Tonel: an extension file written back as an
 *  extension, weak classes and trait compositions round-tripping, a file
 *  with a bad method loading nothing, a BOM skipped, and the 1983 body of
 *  Compiler>>evaluate:in:to:notifying:ifFail: kept under its own selector
 *  so a Debugger's do-it works.  And the tests for all of it: MonitorTest,
 *  ProcessTest, St80ExceptionTest, and additions to nine suites.
 *
 *  2920 -> 3074 with the Bugs4 fixes, which are almost all lib/ overrides
 *  of 1983 methods that were wrong rather than new protocol: a Delay whose
 *  arithmetic survives the millisecond clock's wrap, a Date that counts
 *  leap centuries, an OrderedCollection that appends instead of shifting
 *  the whole collection to insert at the end, an Integer that prints and
 *  parses in SmallInteger limbs rather than bytes, a recompile: that goes
 *  through the same compiler as a compile:, a read: that answers nil at
 *  the end of a file instead of raising, an accept loop that survives one
 *  failed accept, and an HTTP client that will not put a caller's line
 *  break on the wire.  With them the tests, in nine suites and one new
 *  package.
 *
 *  3078 -> 3080 with lib/Prompt-Cancel, which is two.  A FillInTheBlank
 *  holds control until its model answers actionTaken and only accept ever
 *  set it, while the type-in pane's menu is the code pane's and offers a
 *  `cancel' that restores the text and goes on editing -- the word for the
 *  way out, on the item that is not it.  FillInTheBlankController>>cancel
 *  empties the answer and ends the prompt, and selectCurrentTypeIn: gives
 *  the escape key the same meaning.
 *
 *  3080 -> 3089 with Compiler class>>sourceOffsetOf: and St80CompilerTest.
 *  A do it in a text pane compiled the pane from its first character down
 *  to the end of the selection, because the selection arrives as a
 *  ReadStream whose position says where it starts and `contents' answers
 *  from 1 whatever the position.  sourceTextOf: reads from the position
 *  now, and the new method says how far in that was -- which is what turns
 *  the C compiler's position inside the selection into a position in the
 *  pane the complaint is written into.  Seven of the nine are the tests,
 *  and the ninth is the `new' the loader synthesizes for the test class.
 *
 *  3089 -> 3095 with Bugs5 OM-5: Mutex>>waitFor: and
 *  >>noteOwner:stoppedIn:waiting:, so a process stopped between its wait
 *  and recording itself as owner is recognised, and four Process methods
 *  that let a process terminated inside an unwind block finish it.
 *
 *  3095 -> 3096 with Process>>signalFrameFor:over:, the frame
 *  signalException: splices in, which returns into the interrupted
 *  context instead of ending the process when a handler resumes.
 *
 *  3096 -> 3098 with Bugs5 OM-6: Monitor>>abandonWait: and >>dropWaiter:,
 *  which take a terminated waiter off the list, or pass on the wakeup it
 *  was given.
 *
 *  3098 -> 3101 with Bugs5 KERN-2: Semaphore>>critical:, which in 1983 had
 *  no ensure: at all, Semaphore>>waitAndMark:, and
 *  ContextPart>>isPastFirstSend, which both locks' terminate paths ask.
 *
 *  3101 -> 3103 with Bugs5 FILES-1: FileStream>>writing and >>close, so
 *  that only a write gives a stream its mode and a stream only read is
 *  not shortened when it closes.
 *
 *  3103 -> 3104 with Bugs5 KERN-7: Number>>to:by:do:, refusing a step of
 *  zero instead of looping for ever.
 *
 *  3104 -> 3129 with the rest of the Bugs5 high-severity fixes:
 *  Behavior>>sourceCodeForMethod:at: (COMP-2); Fraction
 *  class>>floatOfNumerator:denominator: and JSONParser's class initialize
 *  and tenTo: (NET-2, NET-3); LibraryLocks class>>holdingSources: and the
 *  seven source readers and writers that hold it (FILES-2); Socket>>send:
 *  timeout:, SocketStream>>writeTimeout: and >>sendRaw:, HttpServer's six
 *  limit accessors and crlf, and HttpServerTest's three tests (NET-1).
 *
 *  3129 -> 3171 with the Bugs5 medium findings: twenty in the Tonel,
 *  formatter and source-file fixes (COMP-3, COMP-6, FILES-3, FILES-4,
 *  FILES-5), sixteen in the HTTP client, REST server and Ollama with their
 *  five tests (NET-4 to NET-8), four for Lehmer's gcd: and the stream
 *  (KERN-5, KERN-6, KERN-8), and two in PosixFileDirectory (FILES-7,
 *  FILES-8).
 *
 *  3171 -> 3219 with the Bugs5 low findings: eighteen in the HTTP client,
 *  sockets, REST server and LLM with their twelve tests (NET-9 to NET-15),
 *  seventeen teaching the Decompiler the C compiler's code and two for the
 *  image prefix (COMP-7, GUI-3), eight in the numbers, dates and streams
 *  (KERN-9 to KERN-15), two for the Tonel writer's patterns (FILES-12),
 *  and TestCase>>unusedName:suffix:in: for per-run fixtures (DOCS-6).
 *
 *  3268 -> 3272 with Bugs6 KERNA-2 and KERNA-3: Interval>>do:,
 *  reverseDo: and collect: counting by index as size does, and
 *  SequenceableCollection>>replaceFrom:to:with:startingAt: copying a
 *  shift within itself from the top down.
 *
 *  3272 -> 3276 with Bugs6 KERNB-4 and KERNB-6: Exception>>resignalFrom:,
 *  SystemDictionary>>declare:from:, Dictionary>>declare:from: and
 *  Encoder>>declareUndeclared:.
 *
 *  3276 -> 3289 with Bugs6 FILES-3, FILES-5, FILES-7 and
 *  FILES-8: FileStream>>release, SystemDictionary>>copyChangesFileTo:,
 *  PosixFileDirectory>>removeOld:, the timed wait (Delay>>schedule and
 *  delaySemaphore:, Monitor>>waitForChangeWithin: and waitUntil:within:,
 *  SharedQueue>>nextWithin:ifNone:), DbConnection>>isAlive with Odbc
 *  class>>isAlive:, and the pool's waitSeconds, waitSeconds: and reopen.
 *
 *  3289 -> 3298 with Bugs6 GUI-5, KERNA-5 and COMP-13: Form>>extent:
 *  and WordArray class>>maxSize, <= and >= on Float, Integer and
 *  Fraction, and TonelSource>>unwritableRefusal.
 *
 *  3298 -> 3334 with the Bugs6 lows: Symbol>>isLiteral, SmallInteger>>*,
 *  Text>>replaceFrom:to:with:, String>>=, OrderedCollection>>at:, at:put:,
 *  do: and reverseDo:, Array>>storeOn:, SortedCollection>>storeOn: and
 *  hasDefaultSortBlock, PositionableStream>>through:, LinkedList's eight,
 *  Dictionary>>addAll:, MessageTally>>spyEvery:on:, continueSpying,
 *  defaultInterval and class>>spyOn:, FileStream>>next:into: and nextPutAll:,
 *  ExternalStream>>nextNumber: and nextWord, CRFillInTheBlankController>>cr:,
 *  Date>>printOn:, Symbol>>basicAt:put: and primReplaceFrom:to:with:startingAt:,
 *  and RestServer's three limit setters.
 *
 *  3335: Decompiler>>popIntoTemporaryVariable:, for the vector an inlined
 *  block makes (Bugs5 COMP-7's last three methods).
 *
 *  3335 -> 3341 with Bugs07 KERNB-2: SystemDictionary>>at:ifAbsentPut:,
 *  checkGlobalName:, associationsDo:, do: and valuesDo:, and LibraryLocks
 *  class>>readingGlobals:.
 *
 *  3341 -> 3343 with Bugs07 FILES-1: DbConnection>>abandonTransaction and
 *  closeQuietly.
 *
 *  3343 -> 3345 with Bugs07 NET-2: HttpRequest>>significantDigitsIn: and
 *  HttpBodyStream>>significantDigitsIn:.
 *
 *  3345 -> 3350 with Bugs07 SCHED-1: Process>>detachTakingFromSemaphore:
 *  gives way to stopTakingFromSemaphore:thenDo:, with detach:thenDo:,
 *  undoStop:, endStoppedAt:, waitUntilTerminated and deliver:stoppedAt:.
 *
 *  3350 -> 3361 with Bugs07 NET-1: JSONParser's allowance of number
 *  arithmetic (class>>workPerCharacter, maxNumberWork, maxNumberWork:,
 *  earn:, spend:, costToRead:, costOfProduct:and:, costOfTenTo:times:,
 *  digitsIn:) and RestDispatcher carrying it across a form's fields
 *  (decodeFormValue:named:work:, parse:or:work:; numberFrom: became
 *  numberFrom:work:).
 *
 *  3361 -> 3371 with Bugs07 SCHED-5: DeferredStop's eight and the `new'
 *  synthesized for it, and Process>>deferredStopIn:.
 *
 *  3371 -> 3372 with Bugs07 KERNB-3: Process>>runUnwindBlockOf:, each of
 *  a terminated process's unwind blocks run on its own.
 *
 *  3372 -> 3375 with Bugs07 SCHED-4: Process>>stopIfDeferred,
 *  DeferredStop>>takeEffect and Monitor>>isHeldBy:.
 *
 *  3375 -> 3382 with Bugs07 FIXES-3: a section is let finish for a grace
 *  only -- Process>>restoreStoppedAt:, waitAtMostGraceFor:,
 *  withdraw:from:, DeferredStop class>>graceMilliseconds and
 *  DeferredStop>>giveUp, hasGivenUp, isPending:, withdraw:; less
 *  Monitor>>isHeldBy:, which nothing asks any more.
 *
 *  3382 -> 3384 with Bugs07 FILES-5: DbRecord>>checkColumns: and
 *  DbConnection>>forgetColumnsOf:.
 *
 *  3384 -> 3385 with Bugs07 FILES-6: DbCommand>>withoutQuotedText:.
 *
 *  3385 -> 3390 with Bugs07 COMP-1: TonelSource>>owns:, noteHeldIn:,
 *  keyFor:meta:, lostRefusalWriting:of: and TonelWriter>>writeExtensionOf:
 *  selecting:comment:; noteType:prefix:comment: became
 *  noteType:prefix:categories:comment:.
 *
 *  3390 -> 3391 with Bugs07 FILES-3: FilePage>>asFileStream:, which clears
 *  a binary page's buffer past its data before a stream takes it.
 *
 *  3391 -> 3392 with Bugs07 FILES-6b: DbCommand>>topLevelTextOf:, the
 *  statement with everything inside parentheses taken out.
 *
 *  3392 -> 3393 with Bugs07 GUI-3: CharacterScanner>>setStopConditions,
 *  which fills a table of the scanner's own instead of the font's.
 *
 *  3393 -> 3394 with Bugs07 FILES-4: PosixFile>>write:, 1983's with a page
 *  written past the last one made the last one.
 *
 *  3394 -> 3402 with Bugs07 NET-5: a stop request lets the requests in
 *  flight finish -- Socket class>>stopGraceMilliseconds, HttpServer>>
 *  requestsInFlight, waitForRequestsAtMost:, requestBegun, requestEnded,
 *  HttpConnection>>beBusy, beIdle and RestServer>>stopWaitingAtMost:.
 *
 *  3402 -> 3404 with Bugs07 GUI-4: Form>>valueAt: and valueAt:put:, through
 *  a 1x1 Form of the call's own instead of the class variable.
 *
 *  3404 -> 3407 with Bugs07 NET-3: Socket class>>descriptorLimit, Socket>>
 *  isOverDescriptorLimit and HttpServer class>>defaultMaxConnections.
 *
 *  3402 -> 3408 with Bugs07 NET-4: JSONWriter class>>utf8LengthOf:then:,
 *  utf8SizeIn:at: and firstNonUtf8In:, JSONParser>>nextUtf8From:on: and
 *  notUtf8:, and RestDispatcher>>checkUtf8:.
 *
 *  3407 -> 3413 with Bugs07 NET-4: JSONWriter class>>utf8LengthOf:then:,
 *  utf8SizeIn:at: and firstNonUtf8In:, JSONParser>>nextUtf8From:on: and
 *  notUtf8:, and RestDispatcher>>checkUtf8:.
 *
 *  3413 -> 3437 with Bugs07 GUI-5: the simulator the Debugger steps with,
 *  taught closures -- InstructionStream>>interpretExtension:in:for:;
 *  fifteen in ContextPart (the five instructions, a closure's activation,
 *  doPrimitive:receiver:args:, tryPrimitiveFor:receiver:args:, the jump of
 *  return: and resume:, the three method returns and returnFromMethod:,
 *  runSimulated:contextAtEachStep:); MethodContext>>blockReturnTop;
 *  BlockClosure>>hasMethodReturn; and six in InstructionPrinter.
 *
 *  3437 -> 3439 with Bugs07 FIXES-2: Finalizer class>>afterMourning: and
 *  finishMourning, which let a weak dictionary take out every entry one
 *  drain mourned in one rebuild of its table.
 *
 *  3439 -> 3440 with Bugs07 COMP-2: FileDirectory>>replaceTextFile:using:,
 *  which every file out now writes through.
 *
 *  3440 -> 3445 with Bugs07 KERNA-2: OrderedCollection>>basicReplaceFrom:
 *  to:with:startingAt: (primitive 105 on the collection's own slots),
 *  moveBasicFrom:to:by: and makeRoomAtBothEnds, and 1983's makeRoomAtFirst
 *  and makeRoomAtLast moving through them.
 *
 *  3445 -> 3449 with Bugs07 GUI-6: MethodContext>>restartWith: and
 *  printOn:, which tell a block's frame from its method's, and the
 *  Debugger's restart and revertBlock.
 *
 *  3449 -> 3456 with Bugs07 NET-10: RestConnectionPool>>isClosed,
 *  lentCount, putBack:, close:, closedMark and refuseClosed, and
 *  RestServer class>>stopWaitMilliseconds.
 *  3456 -> 3461 with Bugs07 FILES-8: FileStream>>read:, which turns to the
 *  next page with FilePage>>writeTurning, File>>writeTurning:, and
 *  PosixFile>>writeTurning: and write:command:, so that a line written
 *  across a page boundary reaches the file as one append.
 *  3461 -> 3470 with Bugs07 KERNB-7: UnhandledError (class>>
 *  signalForException:, exception, exception:, description, defaultAction
 *  and its synthesized class-side new), Error>>unhandledErrorDefaultAction
 *  (the report defaultAction made before), and Exception>>detachedCopy
 *  and forgetFrames, the copy BlockClosure>>on:fork: hands its handler.
 *
 *  3470 -> 3471 with Bugs07 KERNA-4: Interval>>last, element size as
 *  at: and do: compute it.
 *
 *  3471 -> 3474 with Bugs07 COMP-4: Decompiler>>openInlinedScope,
 *  close:declaringIn: and inlinedBlockTo:, which declare an inlined
 *  block's vector in that block.
 *
 *  3474 -> 3479 with Bugs07 NET-8: JSONParser class>>defaultMaxDigits and
 *  maxExponent, and JSONWriter>>writeDigits:exponent:, twosIn: and
 *  fivesIn:.
 *
 *  3479 -> 3482 with Bugs07 NET-9: HttpRequest class>>readFrom:
 *  maxBodyBytes:continue:, HttpRequest>>expectsContinue and
 *  HttpConnection>>writeContinue, which answer Expect: 100-continue.
 *
 *  3482 -> 3483 with Bugs07 GUI-7: Form>>rotateBy:, which decides by the
 *  angle modulo four turns everywhere it computed it.
 *
 *  3483 -> 3485 with Bugs07 KERNA-6: Interval>>includes: and
 *  indexOf:ifAbsent:, which find an element by arithmetic.
 *
 *  3485 -> 3490 with Bugs07 KERNA-8: Float>>rem: and \\, the exact
 *  remainder of two doubles, and Number>>\\, Number>>rem: and Integer>>\\,
 *  which make an exact receiver a Float when the argument is one.
 *
 *  3490 -> 3492 with Bugs07 KERNB-9: SystemDictionary>>flushClassNameCache
 *  and newClassNames, 1983's replaced, so that a list computed across a
 *  flush is not kept.
 *
 *  3492 -> 3499 with Bugs07 FILES-13: DbQueryBuilder>>databaseKind and
 *  limitsAtFront (SQL Server's TOP), and DbQueryBuilderTest>>on:kind: and
 *  its four tests of the SQL Server and Oracle spellings.
 *
 *  3499 -> 3501 with Bugs07 KERNB-10: Measure class>>countMade and
 *  MeasureTable>>lock, lib/Probe's shared state made safe on workers.
 *
 *  3501 -> 3502 with Bugs07 X-14: Object>>instVarsInclude:, primitive 132
 *  with one argument, which the VM answered and nothing declared.
 *
 *  3502 -> 3505 with Bugs07 X-22: SystemDictionary>>rehash,
 *  removeAssociation:ifAbsent: and lockedRemoveKey:, the last writers to
 *  Smalltalk put under the globals lock.
 *
 *  3505 -> 3506 with Bugs07 X-5: Process>>isStoppingAnother, which suspend
 *  asks so as to let a stopper finish its stop first.
 *
 *  3506 -> 3509 with Bugs07 NET-12: HttpRequest>>addHeader:value: and
 *  refuseWithoutAHost, and HttpResponse>>hasNoBody.
 *
 *  3509 -> 3510 with Bugs07 KERNA-10: Text>>=, which answers false for
 *  anything that is not text instead of sending it string.
 *
 *  3510 -> 3513 with Bugs07 FILES-15: PosixFile>>size, characterSize and
 *  closingIfOpenedBy:, which close a File opened only to be measured.
 *
 *  3513 -> 3517 with Bugs07 X-27: MethodContext>>tempNames and
 *  frameSlotWords, which name a frame's slots as the C compiler laid them
 *  out; Encoder>>init:context:notifying: and MessageNode>>store:from:,
 *  which bind and assign the names inside a vector in the Debugger's code
 *  pane.
 *
 *  3517 -> 3523 with Bugs07 KERNA-11: Integer>>raisedTo:modulo:, and the
 *  Montgomery multiplication isPrime and it are built on:
 *  Integer>>montgomeryLimbs: and montgomeryContext, and Integer
 *  class>>fromMontgomeryLimbs:, montgomery:times:context: and
 *  montgomeryPower:to:context:.
 *
 *  3523 -> 3525 with Bugs07 X-28: PosixFileDirectory>>findOrAdd: and
 *  addNew:ifPresent:, so that an add finding the file another process has
 *  just made answers it.
 *
 *  3525 -> 3528 with Bugs07 X-26: CompiledMethod>>recompiledFrom:in:, and
 *  Debugger>>computeSourceMap and pcRange, which select the message a frame
 *  is at from the C compiler's map of the method.
 *
 *  3528 -> 3529 with Bugs07 X-7: Delay class>>runTimingLoopOn:, the timing
 *  process's loop, which arms a retry before every pass.
 *
 *  3529 -> 3533 with Bugs07 X-26: ContextPart>>simulateRestartOf: and
 *  completeCallee:, Debugger>>step and reachedBy:, for a retry under
 *  simulation and a step that unwinds past the frame stepped.
 *
 *  3533 -> 3534 with Bugs07 X-29: ProcessorScheduler>>forkParallel:
 *  reportingErrors:, so that forkParallel: reports what its block does not
 *  handle and parallelCollect: leaves it to the asker.
 *
 *  3534 -> 3537 with Bugs07 NET-13: HttpConnection>>markBusy, isBusy and
 *  closeSocket, so that stop closes the connections waiting for their next
 *  request; HttpServer>>requestBegun became requestBegun:.
 *
 *  3537 -> 3539 with Bugs07 X-21: Integer class>>magnitudeOfDigits:radix:,
 *  primitive 238, and limbMagnitudeOfDigits:radix:, its fallback.
 *
 *  3539 -> 3546 with Bugs07 NET-11: LLM>>isEventStream, nextEventFrom: and
 *  streamedTextOfEvent:, and isEventStream and streamedTextOfEvent: in
 *  Anthropic and OpenAI, so that an event stream is read by the event and
 *  not by the line.
 *
 *  3546 -> 3547 with Bugs07 X-8: DeferredStop class>>graceMilliseconds:,
 *  which lets a test ask about a section let finish on a loaded machine.
 *
 *  3547 -> 3551 with Bugs07 X-20: ChangeListController>>fileOut,
 *  ChangeList>>fileOutNamed:, FileDirectory>>replaceFileNamed:with: and
 *  PosixFileDirectory>>replaceFileNamed:with:.
 *
 *  3551 -> 3554 with Bugs07 X-9: SortedCollection>>grow and setSortBlock:
 *  slotsOf:from:to:, which grow by copying rather than re-sorting, and
 *  Delay>>leaveQueue, a retire's binary search.
 *
 *  3612 -> 3534 with Bugs08 COMP-8: seventy-eight fewer synthesized
 *  class-side news, one for each package class whose inherited new
 *  already sent initialize.
 *
 *  3534 -> 3536 with Bugs08 COMP-9: Scanner>>scanFieldNames: and
 *  isFieldName:, reading a definition's names as the closure compiler
 *  reads identifiers.
 *
 *  3536 -> 3545 with Bugs08 KERNB-16: MessageSpy's seven methods and
 *  its synthesized new, and MessageTally>>close in lib/System.
 *
 *  3545 -> 3547 with Bugs08 KERNB-3: TestCase class>>allTestSelectors and
 *  shouldInheritSelectors, so a suite runs its superclasses' tests when
 *  Pharo's rule says it should.
 *
 *  3547 -> 3581 with Bugs08 BB-1: WeakMessageSend's twelve, MessageSend's
 *  asMessageSend and asWeakMessageSend, FinalizationRegistry's eleven,
 *  FinalizationRegistryEntry's three and its synthesized new,
 *  Object>>finalizationRegistry and finalize, and TestCase>>shouldPass,
 *  timeLimit: and skipOnPharoCITestingEnvironment.
 *
 *  3581 -> 3594 with Bugs08 KERNB-3's follow-up: the collection protocol
 *  Pharo's inherited tests ask for -- Collection's detect:ifFound: and
 *  detect:ifFound:ifNone:, isEmptyOrNil, copyWithAll:,
 *  copyWithoutFirst: and copyWithoutFirstOccurrenceOf: and
 *  asMultilineString, ArrayedCollection>>copyWithAll:,
 *  SortedCollection>>addNoSort:, Object's and UndefinedObject's
 *  isEmptyOrNil, and ClassDescription's protocolNames and
 *  selectorsInProtocol:.
 *
 *  3594 -> 3595 with Bugs08 NET-4: Socket>>send:timeout:deadline:, so a
 *  SocketStream's deadline bounds what it writes as well as what it reads.
 *
 *  3595 -> 3596 with Bugs08 NET-5: HttpClient>>replyAfter:from:method:,
 *  the reply a server sent before it stopped taking the request.
 *
 *  3596 -> 3597 with Bugs08 NET-7: LLM>>reading:do:, so a reply that is
 *  JSON in the wrong shape is an LLMError.
 *
 *  3597 -> 3598 with Bugs08 NET-9: RestDispatcher>>failed:core:in:, the
 *  envelope for a Login or a Logout that raised any Error.
 *
 *  3598 -> 3601 with Bugs08 NET-10: HttpConnection>>markHandling and
 *  isHandling and HttpServer>>requestRead:, so a stop closes a connection
 *  still reading its request.
 *
 *  3601 -> 3602 with Bugs08 NET-12: HttpRequest>>isToken:, the method
 *  checked as RFC 9110 writes it.
 *
 *  3602 -> 3603 with Bugs08 NET-13: HttpStaticFileHandler>>
 *  redirectToDirectory:, the 301 for a directory asked for without its
 *  slash.
 */
#define LIB_METHODS             3603
/*
 *  The extension packages define no CLASSES, and a category is a property
 *  of a class definition, so Kernel-Methods-Fixes adds none.
 *  Collections-Protocol was in that group until CollectionElement, the
 *  box a Set stores nil in, gave it a class of its own.  Files-Fixes
 *  joined them when TextFileStream gave it one too, and System-Runtime
 *  when MessageSpy did (Bugs08 KERNB-16).
 */
/*
 *  12 -> 14: Database and Database-Tests.  A category is a property of a
 *  class DEFINITION, so a package of pure extensions adds none -- which is
 *  why this number tracks the packages that define classes and not the
 *  packages.
 */
/*
 *  14 -> 16: Json and Json-Tests.  lib/Json is nine classes and one
 *  extension file, and the extension file adds no category for the reason
 *  above -- its methods land in the *Json protocol of classes that already
 *  have categories of their own.
 */
/*
 *  16 -> 18: Network and Network-Tests, four classes and two.  The
 *  extension that gives SystemDictionary its arguments lands in the
 *  *Network protocol of a class that already has a category, as Json's
 *  extension did.
 */
/*
 *  18 -> 20: Tonel and Tonel-Tests.  The Scanner, ClassDescription, Class,
 *  PosixFile and ReadWriteStream extensions land in existing categories.
 */
/*
 *  20 -> 22: JSON-RPC-Server and JSON-RPC-Server-Tests.
 */
/*
 *  22 -> 24: Rest-Server and Rest-Server-Tests.
 */
/*
 *  24 -> 26: Crypto and Crypto-Tests.
 */
/*
 *  26 -> 27: Web-Demo-Tests.  Web-Demo itself is the category of the
 *  demo's classes and reaches the image only when a request loads one.
 */
/*
 *  27 -> 31: HTTP-Client, HTTP-Client-Tests, LLM, LLM-Tests.
 */
/*
 *  31 -> 33: Clipboard and Clipboard-Tests.
 *  33 -> 34: Compiler-Fixes.
 *  34 -> 35: Kernel-Finalization.
 *  35 -> 36: System-Runtime, with MessageSpy (Bugs08 KERNB-16).
 */
#define LIB_CATEGORIES          36
/*
 *  The image this test measures is the one profiles/st2026.profile builds,
 *  and it is built BY that profile rather than by a list kept alongside it.
 *
 *  It used to be a list: sources/MANIFEST read directly, then thirty-odd
 *  lib/ paths written out by hand, with a comment saying they were what the
 *  profile named.  They were not, and the gap grew every time lib/ did --
 *  the profile loaded 82 files and the list had 60.  What that cost is worth
 *  stating plainly, because it is the whole argument for this change: when
 *  lib/ gave Symbol a value-based #=, this test went on asserting that
 *  `#foo = 'foo'` is FALSE, and went on PASSING, for a full round of work
 *  after the system it claims to measure had changed.  A test that builds
 *  its own subject can agree with itself forever.
 *
 *  PROFILE_expand answers the files and their dialects together, which is
 *  the other half: the 1983 chunk files compile as Blue Book and everything
 *  in lib/ as closures, and that split used to be a hand-maintained index
 *  into a hand-maintained array.
 */
#define PROFILE     "profiles/st2026.profile"

static st_names     sources;
static int         *source_dialects;
static int          built;

/*
 *  An image that cannot be built is a failed suite, not a skipped one,
 *  when the suite was run by make -- which sets ST2026_BIN.  The three
 *  in-process suites took both exits as `return 0' and printed `ok: 0
 *  checks' (Bugs6 DOCS-8).  Run by hand from the wrong directory, a skip
 *  is still a skip.
 */
static void
not_built_under_make(void)
{
    if (getenv("ST2026_BIN")) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL the image could not be built\n");
    }
}

static int
load_sources(void)
{
    char    error[256];

    if (!PROFILE_expand(PROFILE, &sources, &source_dialects,
                        error, sizeof error)) {
        printf("skipped: %s\n", error);
        not_built_under_make();
        return 0;
    }
    return sources.count > 0;
}

static int
build_once(void)
{
    st_bootstrap_result res;

    if (BOOT_build_dialects((const char *const *) sources.items,
                            source_dialects, sources.count, &res) != 0) {
        printf("  bootstrap failed: %s\n", res.error);
        not_built_under_make();
        return 0;
    }
    printf("  %u classes, %u methods, %u symbols\n", res.classes_created,
           res.methods_compiled, res.symbols_interned);

    CHECK_EQ_INT(res.classes_created, BLUEBOOK_CLASSES + LIB_CLASSES);
    /*  4517 from the MIT sources, plus the few in kernel/Bootstrap.st.  */
    CHECK_EQ_INT(res.methods_compiled, BLUEBOOK_METHODS + LIB_METHODS);
    /*
     *  One trait, and two of its three methods flattened into Greeter --
     *  the third is #subject, which Greeter defines itself and therefore
     *  keeps.  A trait creates no class, so classes_created does not move.
     */
    CHECK_EQ_INT(res.traits_created, 1);
    CHECK_EQ_INT(res.methods_flattened, 2);
    CHECK_EQ_INT(res.traits_rejected, 0);
    /*
     *  Three: Initialized, TestResult and TestSuite.  Not Subinitialized,
     *  whose chain already has one, and not SelfMade, which wrote its own.
     *  A 1983 class never qualifies -- the chunk files already say what
     *  they mean, and the ~34 that want initialization write the idiom out
     *  by hand.  SUnit is where the mechanism stops being a demonstration:
     *  TestSuite new has to answer a suite with an empty collection in it,
     *  and nothing in SUnit says so.
     */
    /*
     *  Eleven, not three, and the jump is deliberate.
     *
     *  Object>>initialize now exists -- Pharo's convention, needed because
     *  every Pharo class whose initialize begins `super initialize' has to
     *  have something to stop at.  A consequence is that `initialize' is
     *  reachable from EVERY class, so the loader synthesizes
     *  `new ^super new initialize' for every lib/ and pharo/ class rather
     *  than only for the few that defined one themselves.
     *
     *  That is Pharo's object model arriving, not an accident: in Pharo,
     *  `Foo new' initializes.  The 1983 classes are untouched, because the
     *  synthesis only ever applied to ours.
     *
     *  Twenty-two now rather than eleven, because the rule asks whether
     *  the class defines `new' ITSELF rather than whether anything in its
     *  chain does.  Declining because an ancestor had one is what left
     *  every Pharo class subclassing a 1983 collection half-built: 1983
     *  goes new -> new: -> init: and never sends #initialize.
     */
    /*
     *  38, not 23, for the same reason the class count moved: lib/Concurrency
     *  alone brings Mutex, Monitor, Promise, SharedQueue and the fixtures,
     *  and every one of them defines initialize and no class-side new.
     */
    /*
     *  43 -> 57 with lib/Database.  Nearly every class in it defines
     *  initialize and no class-side new, which is the ordinary way to write
     *  one here and is exactly what this synthesis is for.
     */
    /*
     *  57 -> 66 with lib/Json and its tests.  All nine, because not one of
     *  them defines a class-side new: JSONObject, JSONArray, JSONParser and
     *  JSONWriter define initialize and let the loader write the new, and
     *  the error and the four test classes need neither.  68 with the two
     *  parallel fixtures.
     */
    /*
     *  70 -> 76 with lib/Network: all six, for the same reason as Json's
     *  nine -- none defines a class-side new.  Socket and ServerSocket are
     *  made through connectTo:port: and listenOn:, which send new and then
     *  setHandle:, and SocketStream through on:, which sends basicNew, so
     *  the synthesized new is sent and does no harm.
     */
    /*
     *  76 -> 83 with lib/Tonel: all seven of its classes, none defining a
     *  class-side new.
     */
    /*
     *  83 -> 94 with lib/JSON-RPC-Server: all eleven, for the same reason.
     */
    /*
     *  94 -> 109 with lib/Rest-Server: fifteen of its sixteen; RestUuid
     *  defines its own class-side new, which is the whole of what it does.
     */
    /*
     *  125 -> 141 with lib/LLM built out and HttpBodyStream: all sixteen
     *  classes, none defining a class-side new.  The models are made
     *  through model: and apiKey:model:, LLMConversation through on:,
     *  LLMTool through name:description:do:, and each sends the
     *  synthesized new first.
     */
    /*
     *  141 -> 145 with lib/Compiler-Fixes and OutOfMemory:
     *  SyntaxErrorNotification, NonBooleanReceiver, BlockTemporaryNode and
     *  OutOfMemory, none of which defines a class-side new either.
     *
     *  145 -> 146 with RecursionDepthExceeded, which does not either.
     *
     *  146 -> 147 with St80FileTest, which does not either.
     *
     *  147 -> 151 with the Bugs3 fixes: CorruptMethod, MonitorTest,
     *  ProcessTest and St80ExceptionTest, none of which defines one.
     *
     *  151 -> 152 with St80CompilerTest, which does not define one either.
     *
     *  152 -> 153 with DeferredStop (Bugs07 SCHED-5), which is made by
     *  basicNew from its own for:guarding:in: and does not define one.
     *
     *  153 -> 154 with UnhandledError (Bugs07 KERNB-7), which does not
     *  define one either.
     *
     *  154 -> 76 with Bugs08 COMP-8: a class whose inherited new already
     *  sends initialize -- every package class below another one that was
     *  given this new, ZeroDivide below ArithmeticError below Error below
     *  Exception -- is not given a second.  The count above was every
     *  package class, and 78 of them ran initialize two to four times.
     *
     *  76 -> 77 with MessageSpy (Bugs08 KERNB-16), a subclass of Object
     *  that does not define one.
     *
     *  77 -> 78 with FinalizationRegistryEntry (Bugs08 BB-1), which does
     *  not either; WeakMessageSend and FinalizationRegistry define theirs.
     */
    CHECK_EQ_INT(res.news_synthesized, 78);
    built = 1;
    return 1;
}

/*
 *  Evaluate as the driver does: compile the expression as a method body,
 *  stand up a context whose sender is nil, and run.
 */
/*  Which dialect the expressions below are compiled as.  */
static int  test_dialect = ST_DIALECT_BLUE_BOOK;

/*  A sink that only counts, for the TonelWriter check below.  */
typedef struct { unsigned classes; unsigned methods; } tonel_count;

static int
count_class_def(const st_source_class_def *def, void *user)
{
    (void) def;
    ((tonel_count *) user)->classes++;
    return 1;
}

static int
count_method(const char *class_name, int class_side, const char *category,
             const char *source, const char *file,
             const st_source_lines *lines, void *user)
{
    (void) class_name; (void) class_side; (void) category; (void) source;
    (void) file; (void) lines;
    ((tonel_count *) user)->methods++;
    return 1;
}

static void
fill_compile_context(st_compile_context *ctx)
{
    memset(ctx, 0, sizeof *ctx);
    ctx->intern_symbol      = BOOT_intern_symbol;
    ctx->make_string        = BOOT_make_string;
    ctx->make_float         = BOOT_make_float;
    ctx->make_large_integer = BOOT_make_large_integer;
    ctx->make_large_integer_digits = BOOT_make_large_integer_digits;
    ctx->make_array         = BOOT_make_array;
    ctx->make_byte_array    = BOOT_make_byte_array;
    ctx->make_method_state  = BOOT_make_method_state;
    ctx->make_character     = BOOT_make_character;
    ctx->lookup_global      = BOOT_lookup_global;
    ctx->dialect            = test_dialect;
}

static st_oop
evaluate(const char *expression)
{
    st_compile_context  ctx;
    st_compile_result   res;
    /*
     *  2048, not 1024: the Bugs2 checks below write out a 300-element
     *  literal array and a 300-character string literal, because the fault
     *  they are about was a buffer that dropped what did not fit.
     */
    char                source[2048];
    st_oop              context;

    fill_compile_context(&ctx);

    /*
     *  Collect first.  Every doIt here is unreachable the moment it finishes,
     *  and an expression that runs away allocating would otherwise exhaust
     *  the table and make every LATER expression fail as "out of memory" --
     *  turning one broken thing into twenty misleading ones.
     */
    OM_collect();

    /*
     *  An expression containing a caret is already a method body, temporary
     *  declarations and all, so it is used as written -- the same rule the
     *  driver uses.  Wrapping it in "doIt ^" instead produces "doIt ^| f |",
     *  which is not a sentence in any dialect.
     */
    if (strchr(expression, '^'))
        snprintf(source, sizeof source, "doIt %s", expression);
    else
        snprintf(source, sizeof source, "doIt ^%s", expression);
    if (COMPILE_method(source, &ctx, &res) != 0) {
        printf("  cannot compile \"%s\": %s\n", expression, res.error);
        return ST_OOP_INVALID;
    }
    context = OM_instantiate_pointers(ST_CLASS_METHOD_CONTEXT, 64);
    if (!OM_is_present(context))
        return ST_OOP_INVALID;
    OM_store_pointer(ST_CTX_SENDER, context, ST_NIL);
    OM_store_pointer(ST_CTX_METHOD, context, res.method);
    OM_store_pointer(ST_CTX_RECEIVER, context, ST_NIL);
    OM_store_pointer(ST_CTX_IP, context,
                     OM_int_oop((st_int)
                        (BOOT_method_initial_ip(res.method) + 1)));
    /*  The stack begins above the temporaries, not at zero.  */
    OM_store_pointer(ST_CTX_SP, context,
                     OM_int_oop((st_int) ST_header_temporary_count(
                                    OM_fetch_pointer(0, res.method))));

    memset(&st_vm, 0, sizeof st_vm);
    st_vm.active_context = ST_NIL;
    ST_set_active_context(context);
    st_vm.running      = 1;
    st_vm.return_value = ST_NIL;
    ST_interp_run(20000000);
    if (st_vm.running) {
        printf("  \"%s\" did not finish\n", expression);
        return ST_OOP_INVALID;
    }
    return st_vm.return_value;
}

/*
 *  A doIt this compiler must REFUSE, and the words it must refuse it in.
 *
 *  Half the Bugs2 compiler fixes are about refusing rather than answering:
 *  before them a name too long for the frame tables was silently truncated
 *  to a DIFFERENT name, and the diagnostic that eventually came out named
 *  the assignment rather than the name.  A test that only checked what the
 *  compiler accepts cannot see any of that.
 */
static void
check_refused(const char *expression, const char *wanted)
{
    st_compile_context  ctx;
    st_compile_result   res;
    char                source[2048];

    fill_compile_context(&ctx);
    snprintf(source, sizeof source, "doIt %s", expression);
    memset(&res, 0, sizeof res);
    ++st_test_checks;
    if (COMPILE_method(source, &ctx, &res) == 0) {
        ++st_test_failures;
        printf("  FAIL a %u-character doIt compiled; it should have been "
               "refused with '%s'\n", (unsigned) strlen(source), wanted);
        return;
    }
    if (!strstr(res.error, wanted)) {
        ++st_test_failures;
        printf("  FAIL refused with '%s', want something holding '%s'\n",
               res.error, wanted);
    }
}

static void
check_integer(const char *expression, st_int want)
{
    st_oop  value = evaluate(expression);

    ++st_test_checks;
    if (!OM_is_int(value) || OM_int_value(value) != want) {
        char    text[128];

        ++st_test_failures;
        ST_print_object(value, text, sizeof text);
        printf("  FAIL %s: got %s, want %lld\n", expression, text,
               (long long) want);
    }
}

static void
check_oop(const char *expression, st_oop want, const char *label)
{
    st_oop  value = evaluate(expression);

    ++st_test_checks;
    if (value != want) {
        char    text[128];

        ++st_test_failures;
        ST_print_object(value, text, sizeof text);
        printf("  FAIL %s: got %s, want %s\n", expression, text, label);
    }
}

/*
 *  A String or Symbol answer, compared by its characters.
 */
static void
check_string(const char *expression, const char *want)
{
    st_oop  value = evaluate(expression);
    /*
     *  1024, not 256: the list of every TestCase subclass is compared
     *  here, and at 256 it was silently cut off at its sixteenth name --
     *  a check that had passed for months would then have failed for
     *  ever with a want string no answer could equal.
     */
    char    text[1024];

    ++st_test_checks;
    if (!OM_is_present(value)) {
        ++st_test_failures;
        printf("  FAIL %s: no answer, want '%s'\n", expression, want);
        return;
    }
    OM_string_of(value, text, sizeof text);
    if (strcmp(text, want) != 0) {
        ++st_test_failures;
        printf("  FAIL %s: got '%s', want '%s'\n", expression, text, want);
    }
}

static void
check_boolean(const char *expression, int want)
{
    check_oop(expression, want ? ST_TRUE : ST_FALSE, want ? "true" : "false");
}

static void
check_class(const char *expression, const char *class_name)
{
    st_oop  value = evaluate(expression);

    ++st_test_checks;
    if (!OM_is_present(value)
     || OM_fetch_class(value) != BOOT_global(class_name)) {
        char    text[128];

        ++st_test_failures;
        ST_print_object(value, text, sizeof text);
        printf("  FAIL %s: got %s, want a %s\n", expression, text, class_name);
    }
}

/*
 *  The classes the library is expected to bring, which the 36-class kernel
 *  never had.  MVC needs all of these.
 */
static void
test_classes_present(void)
{
    static const char *const expected[] = {
        "OrderedCollection", "Dictionary", "Set", "Bag", "SortedCollection",
        "Interval", "Symbol", "Stream", "ReadStream", "WriteStream",
        "Rectangle", "Form", "BitBlt", "Pen", "Fraction", "Date", "Time",
        "StandardSystemView", "StandardSystemController", "Browser",
        "Paragraph", "TextStyle", "DisplayScreen", "Debugger", "Inspector"
    };
    unsigned    i;

    for (i = 0; i < sizeof expected / sizeof expected[0]; ++i) {
        st_oop  cls = BOOT_global(expected[i]);

        ++st_test_checks;
        if (!OM_is_present(cls)) {
            ++st_test_failures;
            printf("  FAIL missing class %s\n", expected[i]);
        }
    }
}

/*
 *  Arithmetic answered by the 1983 methods rather than by ours.  factorial,
 *  gcd: and max: are Xerox's code in Number and Integer; nothing in this
 *  project implements them.
 */
static void
test_arithmetic(void)
{
    check_integer("3 + 4", 7);
    check_integer("6 * 7", 42);
    check_integer("3 factorial", 6);
    check_integer("6 factorial", 720);
    check_integer("100 gcd: 75", 25);
    check_integer("3 max: 9", 9);
    check_integer("3 min: 9", 3);
    check_integer("-7 abs", 7);
    check_integer("17 \\\\ 5", 2);
    check_integer("2 raisedTo: 10", 1024);
    check_integer("(1 to: 10) inject: 0 into: [:a :b | a + b]", 55);
    /*  Fractions: exact arithmetic through Fraction>>+ and reduction.  */
    check_integer("(3/4) + (1/4)", 1);
    check_integer("((2/3) + (1/6)) numerator", 5);
    check_integer("((2/3) + (1/6)) denominator", 6);
}

/*
 *  Arithmetic that leaves SmallInteger range.
 *
 *  A primitive is required to FAIL when its result will not fit, because
 *  failing is what runs the Smalltalk body that promotes to a
 *  LargePositiveInteger.  Multiplication did not: it formed a * b in
 *  int64_t, that wrapped, and whenever the wrapped value happened to land
 *  back inside +/-2^62 the primitive answered it and the promotion never
 *  ran.  21 factorial is exactly such a value -- it came out as
 *  -4249290049419214848, negative, a SmallInteger, and wrong by 2^64.
 *
 *  That is the shape worth testing for rather than the number: a primitive
 *  quietly succeeding where it had to fail leaves no trace anywhere, since
 *  failing is the ordinary path and nothing announces not taking it.  So
 *  each check below is an identity that only holds if the promotion
 *  happened, not a comparison against a constant someone could update to
 *  match a wrong answer.
 */
static void
test_integers_larger_than_a_smallinteger(void)
{
    /*
     *  20! fits and 21! does not, so the boundary is crossed here.
     *  check_integer rather than check_class for the small one: a
     *  SmallInteger is a tagged immediate, so it is not "present" as an
     *  object and check_class cannot see it.  Requiring the exact value is
     *  the stronger check anyway.
     */
    check_integer("20 factorial", 2432902008176640000LL);
    check_class("21 factorial", "LargePositiveInteger");
    check_integer("21 factorial // 20 factorial", 21);
    check_integer("21 factorial - 21 factorial", 0);
    check_integer("21 factorial printString size", 20);

    /*  The wrapped product used to be a plausible small number.  */
    check_class("3037000500 * 3037000500", "LargePositiveInteger");
    check_integer("(3037000500 * 3037000500) // 3037000500", 3037000500);

    /*  raisedTo: multiplies, so it wrapped to 0 for anything past 2^63.  */
    check_class("2 raisedTo: 70", "LargePositiveInteger");
    check_integer("(2 raisedTo: 70) // (2 raisedTo: 69)", 2);
    check_integer("(2 raisedTo: 70) printString size", 22);

    /*
     *  Addition never wrapped -- two SmallIntegers always fit int64_t --
     *  but its promotion answered 2^32, because the image builds a
     *  LargePositiveInteger with bitShift: and the primitive refused every
     *  shift of 31 or more.  That bound was inherited from the 16-bit
     *  memory, where it was right.
     */
    check_class("4611686018427387903 + 1", "LargePositiveInteger");
    check_integer("4611686018427387903 + 1 - 1", 4611686018427387903LL);
    check_integer("(1 bitShift: 40)", 1099511627776LL);
    check_integer("(1 bitShift: 40) bitShift: -40", 1);
    check_class("1 bitShift: 62", "LargePositiveInteger");

    /*  And the negative side, which shifts and multiplies differently.  */
    check_integer("(0 - 21 factorial) + 21 factorial", 0);
    check_class("0 - 21 factorial", "LargeNegativeInteger");
}

/*
 *  Evaluating a block twice at once.
 *
 *  A Blue Book BlockContext is the closure and the activation record in one
 *  object, so ST_activate_block used to write the instruction pointer, the
 *  stack pointer and the caller into the very object somebody was holding.
 *  Each activation now gets its own record, which is what these check.
 *
 *  What it does NOT fix, and no amount of copying could: a block's
 *  ARGUMENTS live in the home method's temporary frame, not the block's.
 *  Two activations of one block therefore share the variable, and so do two
 *  different blocks in the same method, which the compiler may give the
 *  same slot.  That is what closures are for and it is Phase D.  The tests
 *  below are written to say which side of that line each case is on.
 */
static void
test_blocks_activate_separately(void)
{
    /*
     *  Recursion where the outer value is already on the stack before the
     *  inner call.  This answered nil until each activation got its own
     *  record; it is the case the copy fixes.
     */
    check_integer("| f | f := [:n | n = 0 ifTrue: [1] "
                  "ifFalse: [n * (f value: n - 1)]]. ^f value: 10",
                  3628800);
    check_integer("| f | f := [:n | n = 0 ifTrue: [0] "
                  "ifFalse: [1 + (f value: n - 1)]]. ^f value: 100", 100);

    /*  A block reached again from inside itself, without arguments.  */
    check_integer("| n b | n := 0. b := [n := n + 1. "
                  "n < 5 ifTrue: [b value]. n]. ^b value", 5);

    /*  Ordinary re-use, which worked before and must keep working.  */
    check_integer("| b | b := [:n | n * 2]. ^(b value: 3) + (b value: 4)", 14);
    check_integer("((1 to: 5) collect: [:i | i * i]) last", 25);
    check_integer("(1 to: 10) inject: 0 into: [:a :b | a + b]", 55);

    /*
     *  And the boundary, asserted rather than left to be discovered.  The
     *  argument of the outer activation is gone after the inner one runs,
     *  because both wrote the same home slot.  When Phase D lands this
     *  answers 7 and the test changes with the behaviour it describes.
     */
    check_integer("| b c | c := [:m | m * 10]. b := [:n | (c value: 99). n]. "
                  "^b value: 7", 99);
}

/*
 *  Closures.
 *
 *  Everything here is compiled in the closure dialect, and every one of
 *  these answers differently -- or not at all -- as a Blue Book block.  A
 *  BlockContext keeps its arguments and temporaries in the HOME method's
 *  frame, so two activations of one block share them; a closure has a frame
 *  of its own and captures what it needs.
 *
 *  The 1983 library and the trace oracle never see any of this: the dialect
 *  is a field in the compile context and defaults to Blue Book.
 */
static void
test_closures(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  The plain shapes, which must go on working.  */
    check_integer("[3 + 4] value", 7);
    check_integer("[:a :b | a * b] value: 6 value: 7", 42);
    check_integer("(1 to: 5) inject: 0 into: [:a :b | a + b]", 15);
    check_integer("((1 to: 20) collect: [:i | i * i]) last", 400);
    check_integer("[:x | | y | y := x * 3. y + 1] value: 5", 16);
    check_integer("| n | n := 0. [n < 5] whileTrue: [n := n + 1]. ^n", 5);

    /*
     *  Recursion.  This is the case Phase B could not fix and named as
     *  Phase D's: it answered nil, because the second activation of the
     *  block overwrote the first one's argument.
     */
    check_integer("| f | f := [:n | n < 2 ifTrue: [n] "
                  "ifFalse: [(f value: n - 1) + (f value: n - 2)]]. "
                  "^f value: 25", 75025);
    check_integer("| f | f := [:n | n = 0 ifTrue: [1] "
                  "ifFalse: [n * (f value: n - 1)]]. ^f value: 10", 3628800);

    /*
     *  Capture by value, and capture by reference.  A name a block only
     *  reads is copied; one that anything assigns has to be shared, or the
     *  two scopes would stop seeing each other's stores.
     */
    check_integer("| t | t := 5. ^[t + 1] value", 6);
    check_integer("| t | t := 5. [t := t * 2] value. ^t", 10);
    check_integer("| t b | t := 1. b := [t]. t := 99. ^b value", 99);
    check_integer("| s | s := 0. (1 to: 10) do: [:i | s := s + i]. ^s", 55);

    /*
     *  A block outliving the method that made it, and each activation
     *  capturing its own copy.  Neither is possible with a BlockContext:
     *  its home is gone, and its argument slot is shared.
     */
    check_integer("| mk | mk := [:n | [n * 2]]. "
                  "^((mk value: 5) value) + ((mk value: 7) value)", 24);
    check_integer("| c | c := [:n | [:m | n + m]]. ^(c value: 10) value: 5",
                  15);
    check_integer("| a | a := OrderedCollection new. "
                  "(1 to: 3) do: [:i | a add: [i]]. "
                  "^(a collect: [:b | b value]) inject: 0 into: [:x :y | x + y]",
                  6);

    /*  Non-local return, out of a block and out of a nested one.  */
    check_oop("| b | b := [:x | x > 3 ifTrue: [^#big]. #small]. ^b value: 5",
              BOOT_intern_symbol("big", NULL), "#big");
    check_oop("| b | b := [:x | x > 3 ifTrue: [^#big]. #small]. ^b value: 1",
              BOOT_intern_symbol("small", NULL), "#small");
    check_integer("| f | f := [:c | c do: [:e | e > 2 ifTrue: [^e]]. 0]. "
                  "^f value: #(1 2 3 4)", 3);
    check_integer("^(1 to: 10) detect: [:i | i > 6]", 7);

    /*
     *  And the boundary Phase B recorded.  As a Blue Book block this
     *  answers 99, because both blocks are given the same home slot; as
     *  closures each argument is its own.  The assertion changes with the
     *  behaviour it describes, which is what it was written for.
     */
    check_integer("| b c | c := [:m | m * 10]. b := [:n | (c value: 99). n]. "
                  "^b value: 7", 7);

    test_dialect = ST_DIALECT_BLUE_BOOK;
    check_integer("| b c | c := [:m | m * 10]. b := [:n | (c value: 99). n]. "
                  "^b value: 7", 99);
}

/*
 *  Exceptions.
 *
 *  Smalltalk-80 has none.  It has Object>>error:, which opens a debugger,
 *  and the convention of passing a block to run when something is not
 *  found; neither can be caught and neither lets a caller decide.
 *
 *  What makes this implementable is that a marked frame can be found by
 *  walking senders.  on:do: declares <primitive: 199> and ensure: declares
 *  <primitive: 198>; neither number is implemented, an unimplemented
 *  primitive fails, so the Smalltalk body runs and the number is left on
 *  the frame as a LABEL.  D0 asked the shipped 1983 image whether it uses
 *  either for anything real: its highest primitive is 135.
 */
static void
test_exceptions(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  Catching, and the value of the protected block when nothing is
        signalled.  */
    check_integer("[3 + 4] on: Error do: [:e | 0]", 7);
    check_integer("[Error new signal] on: Error do: [:e | 42]", 42);
    check_integer("[Error new signal] on: Error do: [:e | e return: 5]", 5);

    /*  The class hierarchy decides what a handler catches.  */
    check_oop("[Error new signal] on: Exception do: [:e | true]", ST_TRUE,
              "true");
    check_integer("[[Error new signal] on: ZeroDivide do: [:e | 1]] "
                  "on: Error do: [:e | 2]", 2);
    check_oop("[Warning new signal] on: Error do: [:e | true]", ST_NIL,
              "nil, from the default action");

    /*  The gate the plan names.  */
    check_integer("[1/0] on: ZeroDivide do: [:e | e return: 42]", 42);
    check_integer("[nil foo] on: MessageNotUnderstood do: [:e | 1]", 1);
    check_integer("[nil error: 'x'] on: Error do: [:e | 9]", 9);

    /*
     *  A handler is disabled while it runs, so anything IT signals goes to
     *  the next handler out.  Without that the search that was meant to
     *  move outwards finds the same frame again and goes round for ever --
     *  an exception a handler could not deal with hung the image.
     */
    check_oop("[[Error new signal] on: Error do: [:e | Error new signal. 1]] "
              "on: Error do: [:e2 | true]", ST_TRUE, "true");

    /*  retry, pass and resume.  */
    check_integer("| n | n := 0. ^[n := n + 1. n < 3 ifTrue: [Error new signal]. n] "
                  "on: Error do: [:e | e retry]", 3);
    check_integer("[[Error new signal] on: Error do: [:e | e pass]] "
                  "on: Error do: [:e | 8]", 8);
    check_integer("[Warning new signal] on: Warning do: [:e | e resume: 9]", 9);
    /*  Resuming really goes back to the signal point, not past it.  */
    check_integer("[(Warning new signal) + 1] on: Warning do: [:e | e resume: 9]",
                  10);
    /*
     *  And an exception resumed after its handler returned is refused.  A
     *  returned context still looks well formed -- do_return nils the
     *  fields of the frame it leaves, not of everything that frame called
     *  -- so the test has to be whether it is still reachable, and that is
     *  in the primitive rather than here.
     */
    check_oop("| saved | [Warning new signal] on: Warning do: "
              "[:e | saved := e. e return: 1]. "
              "^[saved resume: 2] on: Error do: [:x | true]", ST_TRUE, "true");
    /*  retry restarts the frame rather than nesting another one.  */
    check_integer("| n | n := 0. ^[n := n + 1. n < 5 ifTrue: [Error new signal]. n] "
                  "on: Error do: [:e | e retry]", 5);

    /*  Ordinary division is unaffected by the ZeroDivide override.  */
    check_integer("7 // 2", 3);
    check_integer("7 \\\\ 2", 1);
    check_integer("(1/2) denominator", 2);

    /*
     *  Unwinding.  These need real methods: in a doIt every ^ targets the
     *  doIt and there is nothing left to look at afterwards.  Unwind
     *  records what happened in what order, which is the whole question.
     */
    check_oop("Unwind reset. ^Unwind normal",
              BOOT_intern_symbol("normal", NULL), "#normal");
    check_integer("Unwind reset. Unwind normal. ^Unwind trace size", 3);
    check_oop("Unwind reset. ^Unwind earlyReturn",
              BOOT_intern_symbol("early", NULL), "#early");
    /*  body and unwound, and NOT the statement after the ensure:.  */
    check_integer("Unwind reset. Unwind earlyReturn. ^Unwind trace size", 2);
    check_oop("Unwind reset. Unwind earlyReturn. ^Unwind trace last",
              BOOT_intern_symbol("unwound", NULL), "#unwound");

    /*  Two ensure: frames between the ^ and its home: both run, inner
        first.  This is the case these implementations usually get wrong. */
    check_integer("Unwind reset. Unwind nested. ^Unwind trace size", 3);
    check_oop("Unwind reset. Unwind nested. ^Unwind trace at: 2",
              BOOT_intern_symbol("inner", NULL), "#inner");
    check_oop("Unwind reset. Unwind nested. ^Unwind trace at: 3",
              BOOT_intern_symbol("outer", NULL), "#outer");

    /*  ifCurtailed: runs only when the receiver does not finish.  */
    check_integer("Unwind reset. Unwind curtailedNormally. ^Unwind trace size",
                  1);
    check_integer("Unwind reset. Unwind curtailedEarly. ^Unwind trace size", 2);

    /*
     *  And a block returning from a method that has already returned.  The
     *  VM sends cannotReturn:, which until this package existed nothing
     *  implemented -- so it stopped quietly and kept the value, which looks
     *  exactly like success.
     */
    check_oop("[Unwind escapingBlock value] on: Error do: [:e | true]",
              ST_TRUE, "true");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Pragmas the image can read.
 *
 *  The Blue Book has one, <primitive: N>, and treats it as syntax rather
 *  than as an object.  Squeak generalised the notation; making the result
 *  readable from Smalltalk is what turns it from something the compiler
 *  throws away into something a program can act on -- which is what SUnit's
 *  <test> is for, and what the parallel-safety audit's <shared: #serialize>
 *  will be.
 *
 *  The AdditionalMethodState is found by scanning the literal frame for
 *  one, not at a fixed index: Pharo puts it next to last, and next to last
 *  here is where the Blue Book header extension goes when a method declares
 *  a primitive.
 */
static void
test_pragmas_are_objects(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  Tonel v3 writes #slots where v1 writes #instVars; for a plain slot
        they say the same thing, and the class behaves the same.  */
    check_integer("(Slotted new left: 3 right: 4) sum", 7);

    /*
     *  A trait is applied by flattening: its source is compiled into the
     *  using class.  Greeter takes TGreeting whole and overrides #subject,
     *  so #greeting comes from the trait and calls the CLASS's version --
     *  which is the property that makes flattening worth doing rather than
     *  copying a CompiledMethod, since a copied method would carry the
     *  trait's own literal frame and instance-variable indices.
     */
    check_string("Greeter new greeting", "hello from a class");
    /*  Class-side trait methods come across too, from #traits alone.  */
    check_string("Greeter defaultGreeting", "hello");
    /*  And the flattened method records where its source lives.  */
    check_string("(Greeter organization categoryOfElement: #greeting)",
                 "*trait:TGreeting");
    /*  A trait creates no class: it is not in the system dictionary.  */
    check_boolean("Smalltalk includesKey: #TGreeting", 0);

    /*
     *  A package class that defines initialize and no new is given the 1983
     *  idiom by the loader, so Pharo-flavoured code allocates the way it
     *  expects to.
     */
    check_integer("Initialized new count", 1);
    /*
     *  And its subclass is NOT given one.  This is the whole reason the rule
     *  is about the chain rather than the class: Initialized class>>new
     *  already sends initialize, so a second new here would send it twice --
     *  the outer super new running this initialize, then the inner one.
     *  Initialized>>initialize counts, so 2 means once and 4 the bug (it
     *  assigned, and answered 2 either way: Bugs08 COMP-8).
     */
    check_integer("Subinitialized new count", 2);
    /*  A class that writes its own new keeps it, and its initialize with it.  */
    check_oop("SelfMade new count", ST_NIL, "nil");

    /*  A method with no pragmas has none, and costs no literal.  */
    check_integer("(Unwind class compiledMethodAt: #normal) pragmas size", 0);
    /*  Nor does one whose only pragma is a primitive, which is the
        compiler's business rather than the image's.  */
    check_integer("(BlockClosure compiledMethodAt: #on:do:) pragmas size", 0);

    /*  Three of them, keyword and arguments intact.  */
    check_integer("(Unwind class compiledMethodAt: #annotated) pragmas size",
                  3);
    check_oop("(Unwind class compiledMethodAt: #annotated) pragmas first "
              "keyword == #test", ST_TRUE, "true");
    check_oop("((Unwind class compiledMethodAt: #annotated) "
              "pragmaAt: #shared:) argumentAt: 1", 
              BOOT_intern_symbol("serialize", NULL), "#serialize");
    check_integer("((Unwind class compiledMethodAt: #annotated) "
                  "pragmaAt: #deprecated:) arguments first size", 11);
    check_oop("(Unwind class compiledMethodAt: #annotated) hasPragma: #test",
              ST_TRUE, "true");
    check_oop("(Unwind class compiledMethodAt: #annotated) hasPragma: #nope",
              ST_FALSE, "false");
    check_oop("((Unwind class compiledMethodAt: #annotated) pragmaAt: #nope) "
              "isNil", ST_TRUE, "true");

    /*  And the method still runs, which the extra literal must not disturb. */
    check_oop("Unwind annotated", BOOT_intern_symbol("annotated", NULL),
              "#annotated");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Weak references, and a collection that can be asked for.
 *
 *  The 1983 library has no garbageCollect anywhere in it -- the image
 *  simply cannot ask -- which is livable until weak references exist and
 *  then is not, because a weak slot is cleared BY a collection and there
 *  was no way to observe the mechanism at all.
 *
 *  Asking for one immediately found something worse.  ST_interp_register is
 *  called from ST_interp_init, which the -run path calls and the doIt path
 *  does not, so the collector walked an interpreter table with nothing in
 *  it and freed the running doIt's own context and method -- and the
 *  interpreter carried on reading bytecodes out of memory that had been
 *  handed back.  It stayed hidden because nothing could request a
 *  collection, and an automatic one only happens when the table fills.
 */
static void
test_weak_references(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  A collection in the middle of a doIt, which used to be a crash.  */
    check_integer("| w | w := WeakArray new: 3. Smalltalk garbageCollect. "
                  "^w size", 3);
    check_integer("| a | a := Array new: 4. Smalltalk garbageCollect. "
                  "a at: 1 put: 7. ^a at: 1", 7);

    /*
     *  The object is made inside a method that has returned, so nothing but
     *  the weak slot holds it.  Doing it inline would not test anything:
     *  the doIt's own stack slot above its stack pointer still names the
     *  object, and the collector walks every slot of a context rather than
     *  only the live ones.
     */
    check_integer("| w | w := WeakArray new: 3. Unwind fillWeakly: w. "
                  "^w livingCount", 1);
    check_integer("| w | w := WeakArray new: 3. Unwind fillWeakly: w. "
                  "Smalltalk garbageCollect. ^w livingCount", 0);
    /*  And a strong reference elsewhere keeps it.  */
    check_integer("| w a | w := WeakArray new: 3. a := Array new: 1. "
                  "Unwind fillWeakly: w. a at: 1 put: (w at: 1). "
                  "Smalltalk garbageCollect. ^w livingCount", 1);

    /*
     *  A weak slot that survives a collection still holds a count.  The
     *  walk leaves weak slots out, and the collector used not to add their
     *  counts back, so overwriting the slot afterwards -- or dropping the
     *  WeakArray -- released a count belonging to the temporary x, x was
     *  freed under it, and the next object made was given x's entry
     *  (Bugs5 OM-2).  Two collections, so a count added twice would show
     *  as a leak rather than pass.
     */
    check_oop("| x w y | x := 'hello' copy. w := WeakArray new: 1. "
              "w at: 1 put: x. Smalltalk garbageCollect. "
              "w at: 1 put: nil. y := 'GARBAGE' copy. "
              "^(x == y) not and: [x = 'hello']", ST_TRUE, "true");
    check_oop("| x w y | x := 'hello' copy. w := WeakArray new: 1. "
              "w at: 1 put: x. Smalltalk garbageCollect. "
              "w := nil. y := 'GARBAGE' copy. "
              "^(x == y) not and: [x = 'hello']", ST_TRUE, "true");
    check_integer("| w | w := WeakArray new: 1. Unwind fillWeakly: w. "
                  "Smalltalk garbageCollect. Smalltalk garbageCollect. "
                  "^w livingCount", 0);

    /*  The named fields of a weak class stay strong; only indexed ones go. */
    check_oop("(WeakArray new: 2) class == WeakArray", ST_TRUE, "true");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  A restarted frame counted its arguments twice.
 *
 *  MethodContext>>restart is what the Debugger's restart button does, and
 *  what restartWith: does after a method under debug is recompiled.  It set
 *  the stack pointer to "numArgs + numTemps", and numTemps already counts
 *  the arguments -- so a restarted frame came back believing it had two
 *  more values below its stack than it did, and then read whatever was in
 *  those slots.
 *
 *  The class contradicts itself about it, which is what made it findable:
 *  setSender:receiver:method:arguments:, twenty lines further down and the
 *  method that CREATES a context, says "stackp := method numTemps" -- and
 *  that one agrees with the interpreter, which sets a new frame's stack
 *  pointer to the header's temporary count and nothing else.
 */
static void
test_a_restarted_frame_counts_its_arguments_once(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  on:do: takes two arguments and declares one temporary.  */
    check_integer("(BlockClosure compiledMethodAt: #on:do:) numArgs", 2);
    check_integer("(BlockClosure compiledMethodAt: #on:do:) numTemps", 3);
    /*  So the sum the old code used was two too many.  */
    check_integer("| m | m := BlockClosure compiledMethodAt: #on:do:. "
                  "^m numArgs + m numTemps", 5);

    /*
     *  A frame with two arguments and one temporary, restarted.  Its stack
     *  pointer is instance variable 3 -- sender, pc, stackp.
     */
    check_integer("| c | c := Unwind contextTakingTwoArgs: 1 and: 2. "
                  "c restart. ^c instVarAt: 3", 3);
    /*  And its program counter goes back to the first bytecode.  */
    check_oop("| c | c := Unwind contextTakingTwoArgs: 1 and: 2. c restart. "
              "^c pc = c method initialPC", ST_TRUE, "true");

    /*  numStack had the same double count: 12 slots less 3, not less 5.  */
    check_integer("(BlockClosure compiledMethodAt: #on:do:) frameSize", 12);
    check_integer("(BlockClosure compiledMethodAt: #on:do:) numStack", 9);

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Every method can find its own source.
 *
 *  Chapter 27 keeps a method's source location in its last three bytes, and
 *  CompiledMethod>>getSource reads position ZERO as "there is no source" --
 *  so whatever was written at offset 0 of the sources file was invisible.
 *  Exactly one method was: the first one compiled, which for this manifest
 *  is ArrayedCollection class>>new, and it had been sourceless since the
 *  bootstrap was written.  Nothing announces that; the Browser just shows
 *  an empty pane.
 *
 *  A filler byte at the front of each file fixes it, and the assertions
 *  below are spread across the load order because the failure was
 *  positional -- checking any method but the first would have passed all
 *  along.
 */
static void
test_every_method_can_find_its_source(void)
{
    /*  The first method compiled, which is the one that used to be lost.  */
    check_oop("(ArrayedCollection class compiledMethodAt: #new) getSource "
              "isNil", ST_FALSE, "false");
    check_integer("(ArrayedCollection class compiledMethodAt: #new) getSource "
                  "size", 64);
    check_integer("(ArrayedCollection class compiledMethodAt: #new) fileIndex",
                  1);

    /*  The middle and the end of the load order.  */
    check_oop("(Collection compiledMethodAt: #add:) getSource isNil",
              ST_FALSE, "false");
    check_oop("(SystemDictionary compiledMethodAt: #install) getSource isNil",
              ST_FALSE, "false");

    /*
     *  Two entries: 1 is .sources and 2 is .changes, which is the 1983
     *  convention.  A build needing more spills into 3 and 4 -- there is
     *  room for four in the two bits above the position -- and this library
     *  is nowhere near the limit.
     */
    check_integer("SourceFiles size", 2);
}

/*
 *  Collections, which is where the library really starts.  Every one of
 *  these runs hundreds of bytecodes through Xerox's own code.
 */
static void
test_collections(void)
{
    check_integer("#(1 2 3) size", 3);
    check_integer("'hello' size", 5);
    check_integer("(OrderedCollection new add: 1; add: 2; yourself) size", 2);
    check_integer("(Array with: 1 with: 2 with: 3) size", 3);
    check_integer("((1 to: 5) collect: [:i | i * i]) last", 25);
    check_integer("((1 to: 10) select: [:i | i even]) size", 5);
    check_integer("((1 to: 10) detect: [:i | i > 7]) ", 8);
    check_integer("(Set new add: 3; add: 3; yourself) size", 1);
    check_integer("('hello' indexOf: $l)", 3);
    check_integer("(#(3 1 2) asSortedCollection) first", 1);

    check_class("Dictionary new", "Dictionary");
    /*  printString on the structured collections, which needs Stream,
     *  Symbol and Character all working together.  */
    check_integer("(Set new add: 3; yourself) printString size", 9);
    check_integer("Object new printString size", 9);
    check_integer("(Dictionary new at: 1 put: 2; yourself) printString size",
                  18);
    check_class("(WriteStream on: String new)", "WriteStream");
    check_class("3/4", "Fraction");
}

/*
 *  printString is the deepest thing here: it runs Stream, WriteStream,
 *  String, Character and Symbol together, and it needed the class variables
 *  that BOOT_run_initializers now sets, plus primitives 63 and 64.
 */
static void
test_printing(void)
{
    check_integer("42 printString size", 2);
    check_integer("$A printString size", 2);
    check_integer("'hello' printString size", 7);       /*  with the quotes */
    check_integer("#(1 2 3) printString size", 8);      /*  "(1 2 3 )"      */
    check_integer("3 printString first asciiValue", 51);/*  $3              */
}

/*
 *  Symbols, which are what made this hard: interning consults a table that
 *  Symbol class>>initialize builds by interning, so a new image cannot
 *  bootstrap it from inside.  BOOT_run_initializers seeds it from C and then
 *  places every entry with the image's OWN intern:, so the hash is the
 *  library's and identity survives.
 */
static void
test_symbols(void)
{
    check_integer("#foo size", 3);
    check_integer("'hello' asSymbol size", 5);
    /*
     *  A Symbol equals a String spelling the same characters, and hashes
     *  the same as one.  1983 answers identity for both -- Symbol>>= is
     *  `^self == anObject' and Symbol>>hash is primitive 75, half the
     *  object pointer -- and lib/ overrides both, together.
     *
     *  Together is the point, and is what these four lines are here to
     *  hold.  Equality without the hash gives a collection an object it
     *  cannot find: a Set containing #foo answered false to
     *  (includes: 'foo') while #foo = 'foo' answered true, which is the
     *  collection working correctly on a contract its elements broke.
     */
    check_oop("#foo = 'foo'", ST_TRUE, "true");
    check_oop("'foo' = #foo", ST_TRUE, "true");
    check_oop("#foo hash = 'foo' hash", ST_TRUE, "true");
    check_oop("((Set new add: #foo; yourself) includes: 'foo')",
              ST_TRUE, "true");
    /*
     *  The same pairing one level up.  lib/ gives Set value equality, so
     *  Set must hash by its elements too -- defining = and leaving the
     *  inherited identity hash does not leave things as they were, it
     *  breaks them one indirection further away, where a Set of Sets is
     *  the thing that stops working.
     */
    check_oop("| a b | a := Set new. a add: 1; add: 7. "
              "b := Set new. b add: 7; add: 1. ^a = b", ST_TRUE, "true");
    check_oop("| a b | a := Set new. a add: 1; add: 7. "
              "b := Set new. b add: 7; add: 1. ^a hash = b hash",
              ST_TRUE, "true");
    check_oop("'foo' = #foo", ST_TRUE,  "true");    /*  String>>= is by value */

    /*
     *  Identity is the whole point of a Symbol, and it holds three ways: two
     *  lookups of the same text, a lookup against a symbol the COMPILER made
     *  while building the library, and a lookup against one made after the
     *  table existed.  The third is why BOOT_intern_symbol places into the
     *  table rather than only seeding it once.
     */
    check_oop("'hello' asSymbol == 'hello' asSymbol", ST_TRUE, "true");
    check_oop("#printString == 'printString' asSymbol", ST_TRUE, "true");
    check_oop("#at:put: == 'at:put:' asSymbol", ST_TRUE, "true");
    check_oop("#zzz == 'zzz' asSymbol", ST_TRUE, "true");

    /*
     *  A long selector is still one Symbol.  The intern table compared
     *  against a 64-byte C copy of the text, so anything past 63 characters
     *  never matched itself and every mention made a new Symbol -- the
     *  method installed under one and sent with another, and a dictionary
     *  keyed by identity could not find it.  Fourteen selectors in the
     *  library are that long.
     */
    check_integer("'subclass:instanceVariableNames:classVariableNames:"
                  "poolDictionaries:category:' asSymbol size", 76);
    check_oop("'setDestForm:sourceForm:halftoneForm:combinationRule:"
              "destOrigin:sourceOrigin:extent:clipRect:' asSymbol"
              " == #setDestForm:sourceForm:halftoneForm:combinationRule:"
              "destOrigin:sourceOrigin:extent:clipRect:", ST_TRUE, "true");
}

/*
 *  Floats are IEEE single precision in two words, most significant first --
 *  Chapter 30, and what the interpreter emits for every computed result.
 *  The bootstrap used to store the host's double in native word order, so a
 *  literal and a computed value of the same number were neither the same
 *  shape nor the same bits: 3.5 exponent answered -1060.
 */
static void
test_floats(void)
{
    check_integer("3.5 truncated", 3);
    check_integer("3.5 rounded", 4);
    check_integer("3.5 exponent", 1);
    check_integer("(3.5 + 1.5) truncated", 5);
    check_integer("(3.5 * 2) truncated", 7);
    check_integer("7 asFloat truncated", 7);
    check_oop("3.5 < 4.0", ST_TRUE, "true");
}

/*
 *  BOOT_string_hash duplicates String>>hash in C, to place symbols in the
 *  library's table without interpreting a send per symbol.  A duplicate that
 *  is merely believed is a bug with a long fuse, so it is checked here
 *  against the image's own answer.
 *
 *  There are two String>>hash, and the bootstrap has to follow whichever
 *  the image it built has: 1983's, three bytes of the string, which the
 *  bluebook profile keeps; and lib/Collections-Protocol's, primitive 223
 *  over every byte, which this profile loads.  The samples reach every
 *  branch of the 1983 formula -- empty, one character, two, and longer --
 *  and then strings the 1983 formula could not tell apart: same first
 *  character, same second-to-last, same length.  If the C ever followed
 *  the wrong method those would still agree on the first ten and disagree
 *  on the rest, which is the failure this is shaped to show.
 */
static void
test_string_hash_agrees(void)
{
    static const char *const samples[] = {
        "", "a", "z", "ab", "foo", "hello", "printString",
        "at:put:", "instanceVariableNames:", "x",
        "key1", "key2", "key9", "keyA", "keya", "kez1",
        "subclass:instanceVariableNames:classVariableNames:"
        "poolDictionaries:category:"
    };
    unsigned    i;

    for (i = 0; i < sizeof samples / sizeof samples[0]; ++i) {
        char    expression[160];
        st_oop  from_image;
        st_oop  interned = BOOT_intern_symbol(samples[i], NULL);
        uint32_t from_c  = BOOT_string_hash(interned);

        snprintf(expression, sizeof expression, "'%s' hash", samples[i]);
        from_image = evaluate(expression);
        /*  Recomputed after evaluate, which collects.  */
        from_c = BOOT_string_hash(interned);

        ++st_test_checks;
        if (!OM_is_int(from_image)
         || (uint32_t) OM_int_value(from_image) != from_c) {
            char    text[128];

            ++st_test_failures;
            ST_print_object(from_image, text, sizeof text);
            printf("  FAIL hash of \"%s\": C says %u, the image says %s\n",
                   samples[i], from_c, text);
        }
    }
}

/*
 *  The primitive, its Smalltalk fallback and the C are one function, and
 *  the function is a hash.
 *
 *  The first check runs the fallback by hand -- the loop from
 *  lib/Collections-Protocol/String.extension.st, spelled out here so that
 *  the literals are parsed a second time -- against what the primitive
 *  answered.  The second is why the method exists: two hundred names that
 *  1983 hashed to eleven values must hash to two hundred.  The third is
 *  the fold at the end of the function.  A 32-slot Set chooses its bucket
 *  by the low five bits of the hash, 'a' and 'A' differ in bit 5 alone,
 *  and a multiply alone carries a difference upward and never down, so
 *  without the fold the two would share a bucket in every small Set.
 */
static void
test_string_hash_spreads(void)
{
    check_oop("| h s | s _ 'instanceVariableNames:'. h _ 2166136261."
              " 1 to: s size do: [:i |"
              "  h _ ((h bitXor: (s at: i) asciiValue) * 16777619)"
              "       bitAnd: 16rFFFFFFFF]."
              " ^((h bitXor: (h bitShift: -16)) bitAnd: 16rFFFFFFF) = s hash",
              ST_TRUE, "true");
    check_integer("((1 to: 200) collect: [:i | ('key', i printString) hash])"
                  " asSet size", 200);
    check_oop("('a' hash \\\\ 32) = ('A' hash \\\\ 32)", ST_FALSE, "false");
}

static void
test_strings(void)
{
    /*  Unary binds tighter than binary, so the parentheses are required.  */
    check_integer("('ab' , 'cd') size", 4);
    check_integer("('hello' copyFrom: 2 to: 4) size", 3);
    check_integer("('hello' occurrencesOf: $l)", 2);
    check_integer("('hello' reverse) first asciiValue", 111);   /*  $o  */
    check_integer("((String new: 2) at: 1 put: $z) asInteger", 122);
}

static void
test_graphics_objects(void)
{
    /*  The MVC substrate: points and rectangles doing real geometry.  */
    check_class("3 @ 4", "Point");
    check_integer("(3 @ 4) x", 3);
    check_integer("((3 @ 4) + (1 @ 1)) x", 4);
    check_class("0 @ 0 corner: 10 @ 10", "Rectangle");
    check_integer("(0 @ 0 corner: 10 @ 20) width", 10);
    check_integer("(0 @ 0 corner: 10 @ 20) height", 20);
    check_integer("(0 @ 0 corner: 10 @ 20) area", 200);
    check_integer("((0 @ 0 corner: 10 @ 10) intersect: (5 @ 5 corner: 20 @ 20))"
                  " area", 25);
}

/*
 *  BitBlt, through the library's own Form and BitBlt classes.
 *
 *  Filling a form is the case that is exactly as wide as its raster, and
 *  Chapter 18's word count is off by one there unless the test is "<=".  With
 *  "<" a 16-pixel blit at x = 0 claims two words of a one-word row: it wrote
 *  a whole extra word per row, masked to all ones, and read past the end of
 *  the bitmap.  It survived the Xerox image because a form there is nearly
 *  always wider than the blit.
 */
static void
test_bitblt(void)
{
    /*  A fresh form is white.  */
    check_integer("(Form extent: 16 @ 16) bits inject: 0 into: [:a :b | a + b]",
                  0);

    /*  Filled black, every one of the sixteen words is all ones.  */
    check_integer("| f | f := Form extent: 16 @ 16."
                  " f fill: f boundingBox rule: 3 mask: Form black."
                  " ^f bits first", 65535);
    check_integer("| f | f := Form extent: 16 @ 16."
                  " f fill: f boundingBox rule: 3 mask: Form black."
                  " ^f bits inject: 0 into: [:a :b | a + b]", 16 * 65535);

    /*  Two words wide, eight rows: the same total by a different shape.  */
    check_integer("| f | f := Form extent: 32 @ 8."
                  " f fill: f boundingBox rule: 3 mask: Form black."
                  " ^f bits inject: 0 into: [:a :b | a + b]", 16 * 65535);

    /*  And the mask the library hands out really is black.  */
    check_integer("Form black bits inject: 0 into: [:a :b | a + b]",
                  16 * 65535);
}

/*  How many pixels of the Display are set.  */
static long
display_ink(void)
{
    gfx_form    form;
    int         x;
    int         y;
    long        ink = 0;

    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return -1;
    for (y = 0; y < form.height; ++y) {
        for (x = 0; x < form.width; ++x) {
            uint16_t    word = form.bits[(size_t) y * form.raster + (x >> 4)];

            ink += (word >> (15 - (x & 15))) & 1;
        }
    }
    return ink;
}

static void
check_ink(const char *expression, long want)
{
    long    got;

    evaluate(expression);
    got = display_ink();
    ++st_test_checks;
    if (got != want) {
        ++st_test_failures;
        printf("  FAIL %s: %ld pixels of ink, want %ld\n", expression, got,
               want);
    }
}

/*
 *  The image drawing on a screen of its own.
 *
 *  A 1983 image inherits its Display from the image it was built from; this
 *  one is given a first by BOOT_install_display, and then draws on it with
 *  Xerox's own Form and BitBlt code through primitive 96.  The counts are
 *  exact because the areas are: a fill covers precisely the rectangle asked
 *  for, and gray covers half of it.
 */
static void
test_display(void)
{
    check_integer("Display width", 640);
    check_integer("Display height", 480);
    check_integer("Display bits size", 40 * 480);

    /*  Nothing drawn yet.  */
    CHECK_EQ_INT(display_ink(), 0);

    /*  160 x 80 = 12800.  */
    check_ink("Display fill: (40@40 corner: 200@120) rule: 3 mask: Form black."
              " ^Display width", 12800);

    /*  A white rectangle knocked out of it: 120 x 40 = 4800 fewer.  */
    check_ink("Display fill: (60@60 corner: 180@100) rule: 3 mask: Form white."
              " ^Display width", 12800 - 4800);

    /*  Gray is a halftone, so it covers half of its 160 x 80.  */
    check_ink("Display fill: (240@40 corner: 400@120) rule: 3 mask: Form gray."
              " ^Display width", 12800 - 4800 + 6400);

    /*  And back to white.  */
    check_ink("Display white. ^Display width", 0);
}

/*
 *  Text, which needed a font: the 1983 sources are code and carry none, so
 *  the image is given one written for this project.  Rendering a line runs
 *  the strike -- one Form holding every glyph, with an xTable saying where
 *  each begins -- through BitBlt, once per character, at whatever x the
 *  previous character left off.  Most of those are not word aligned, which
 *  is the case that needs each bitmap access bounds checked rather than the
 *  whole blit refused: an eight-pixel span starting four bits before a word
 *  boundary needs two destination words and so reads two source words from a
 *  form only one word wide.
 */
static void
test_text(void)
{
    check_integer("DefaultFont ascent", 18);
    check_integer("DefaultFont glyphs width", 1136);
    check_integer("DefaultFont descent", 8);
    check_integer("DefaultFont glyphs height", 26);
    /*
     *  And they DIFFER, which is the whole of the change: the face is
     *  proportional, so the image reads a real advance per character out of
     *  the xTable rather than the same number for every one.
     */
    check_integer("DefaultFont widthOf: $A", 12);
    check_integer("DefaultFont widthOf: $i", 4);
    check_integer("(DefaultFont characterForm: $A) width", 12);

    /*
     *  The glyph really is the letter A.  The rows are no longer worth
     *  writing out one by one -- they are a rasterisation, not a drawing --
     *  so this is their sum, and tools/make_font.py is where it comes from.
     */
    check_integer("(DefaultFont characterForm: $A) bits"
                  " inject: 0 into: [:a :b | a + b]", 158544);

    /*  An 8x8 black square lands whole wherever it is put, aligned or not. */
    check_ink("| f | Display white. f := Form extent: 8@8."
              " f fill: f boundingBox rule: 3 mask: Form black."
              " f displayOn: Display at: 20@10"
              " clippingBox: Display boundingBox rule: 3 mask: Form black."
              " ^1", 64);
    check_ink("| f | Display white. f := Form extent: 8@8."
              " f fill: f boundingBox rule: 3 mask: Form black."
              " f displayOn: Display at: 29@10"
              " clippingBox: Display boundingBox rule: 3 mask: Form black."
              " ^1", 64);

    /*  And a line of text draws every character of it.  */
    check_ink("Display white."
              " DefaultFont characters: (1 to: 12) in: 'Smalltalk-80'"
              " displayAt: 20@20 clippedBy: Display boundingBox rule: 3"
              " mask: Form black. ^1", 460);
    check_ink("Display white. ^1", 0);
}

/*
 *  Composing text: Paragraph, the CompositionScanner and the font together.
 *
 *  This is what a view displays, so it is the last thing under MVC rather
 *  than part of it.  The width of a line is the sum of the widths the font
 *  reports, which for this face is eight a character -- so the numbers here
 *  are the string lengths, and they are exact.
 */
static void
test_paragraph(void)
{
    check_integer("(Paragraph withText: 'hello' asText) numberOfLines", 1);
    check_integer("(Paragraph withText: 'hello' asText) width", 40);
    check_integer("('hello world' asParagraph) width", 93);
    /*  Empty text composes to no lines at all, not to one empty one.  */
    check_integer("('' asParagraph) numberOfLines", 0);

    /*  And it draws: 'Hi' is two glyphs of known ink.  */
    check_ink("Display white. 'Hi' asParagraph displayOn: Display at: 20@20."
              /*
               *  H at 13 wide and i at 4, inked and summed from the
               *  strike -- 46 and 24.  This number disagreeing with that
               *  sum is what found the default style clipping the face:
               *  it was 63 here, and the seven missing were the dot off
               *  the i and a row off the H.
               */
              " ^1", 70);
}

/*
 *  A view on the screen.
 *
 *  StandardSystemView is the window everything in MVC lives in: a labelled
 *  tab above a body, drawn by the library's own View code through the
 *  transformation, the border and the text it just learned to compose.  This
 *  is Phase 8's substrate -- what a Browser or an Inspector puts itself in.
 */
static void
test_view(void)
{
    check_integer("| v | v := StandardSystemView new. v label: 'Hello'."
                  " ^v label size", 5);
    check_integer("| v | v := StandardSystemView new."
                  " v window: (60@40 corner: 360@200). ^v window width", 300);

    /*
     *  Displayed, it covers its window: a gray body and a labelled tab.  The
     *  count is stable because the dither is, and it is far more than the
     *  border alone -- a view that failed to fill would be obvious here.
     */
    check_ink("| v | Display white. v := StandardSystemView new."
              " v label: 'Hello World'. v window: (60@40 corner: 360@200)."
              " v display. ^1", 12506);
}

/*
 *  The window scheduler.
 *
 *  ScheduledControllers is a ControlManager, made when an image is built and
 *  carried by every snapshot after; Sensor likewise.  Neither exists in an
 *  image built from sources, and without them a great deal of the interface
 *  asks nil for the active controller or the cursor and stops there.
 *
 *  Object class>>initialize cannot be run to get DependentsFields, because it
 *  asks the user to confirm resetting every dependency in the system and
 *  there is nobody to ask; its two halves are called directly instead.
 *  Without it addDependent: sends at:ifAbsent: to nil and no view can
 *  register interest in a model.
 */
static void
test_scheduler(void)
{
    ++st_test_checks;
    if (!OM_is_present(BOOT_global("Sensor"))) {
        ++st_test_failures;
        printf("  FAIL Sensor was not installed\n");
    }
    ++st_test_checks;
    if (!OM_is_present(BOOT_global("ScheduledControllers"))) {
        ++st_test_failures;
        printf("  FAIL ScheduledControllers was not installed\n");
    }

    /*  It starts holding the screen controller and nothing else.  */
    check_integer("ScheduledControllers scheduledControllers size", 1);

    /*
     *  Two windows scheduled and the screen restored: the manager redraws
     *  its gray background and both views over it.  Far more ink than the
     *  views alone, because the background is most of the screen.
     */
    check_ink("| a b | Display white."
              " a := StandardSystemView new. a label: 'Transcript'."
              " a window: (30@30 corner: 300@180)."
              " b := StandardSystemView new. b label: 'Workspace'."
              " b window: (200@120 corner: 560@340)."
              " ScheduledControllers schedulePassive: a controller."
              " ScheduledControllers schedulePassive: b controller."
              " ScheduledControllers restore. ^1", 124606);
    check_integer("ScheduledControllers scheduledControllers size", 3);
}

/*
 *  The scheduler, and the process a saved image resumes into.
 *
 *  ProcessorScheduler class>>new refuses on purpose -- "the integrity of the
 *  system depends on a unique scheduler" -- because in 1983 the one scheduler
 *  was made when the image was built and carried by every snapshot after.
 *  An image built from sources has to be given one, along with a process to
 *  wake up in, or there is nothing for -run to resume.
 */
static void
test_process_scheduler(void)
{
    CHECK(BOOT_install_scheduler("^Display width"));

    ++st_test_checks;
    if (!OM_is_present(BOOT_global("Processor"))) {
        ++st_test_failures;
        printf("  FAIL Processor was not installed\n");
    }
    check_oop("Processor activeProcess isNil", ST_FALSE, "false");
    check_integer("Processor activePriority", 4);

    /*  Eight priorities, each with a list of its own.  */
    check_integer("(Processor instVarAt: 1) size", 8);

    /*
     *  And the VM has been handed the semaphore to signal when input
     *  arrives.  InputSensor class>>install is what installs it, by way of
     *  primitive 93, and it can only run once there is a Processor with an
     *  active process to take a priority from -- the process it forks asks
     *  for Processor activePriority.  Run any earlier and the method stops
     *  before its last line with no complaint anyone would notice, and the
     *  image is left with no way to be told about a key or a mouse button:
     *  the events queue up and the semaphore they signal is nobody\'s.
     *
     *  So this is asserted here, immediately after the scheduler is built,
     *  because that ordering is the whole of what makes it work.
     */
    ++st_test_checks;
    if (!OM_is_present(SCHED_input_semaphore())) {
        ++st_test_failures;
        printf("  FAIL no input semaphore was installed\n");
    }

    /*
     *  The image is built with its system processes already running.
     *
     *  Two of the class initializers fork one.  Delay class>>initialize
     *  forks the timing process at Processor timingPriority, which is 8, and
     *  InputSensor class>>install forks the process that drains the event
     *  queue at lowIOPriority, which is 6.  Both sit on their run queues
     *  waiting on a semaphore, which is where a 1983 image keeps them.
     *
     *  Neither used to be there.  Both initializers ask Processor for a
     *  priority, and the scheduler was built after the initializers ran, so
     *  each stopped at that line -- Delay leaving an image in which every
     *  wait would have been forever.  Asserting the queues is the only way
     *  to see it, because a process that was never forked is not missing
     *  from anywhere you would think to look.
     *
     *  Asserted BEFORE the yields below, and that ordering is the point: a
     *  yield runs the highest-priority process that is ready, so the first
     *  two yields take these two off their queues and leave them waiting on
     *  their semaphores instead.  Both states are correct; only the first
     *  says anything about whether the processes were forked at all.
     */
    check_oop("^((Processor instVarAt: 1) at: 8) isEmpty", ST_FALSE, "false");

    check_oop("^((Processor instVarAt: 1) at: 6) isEmpty", ST_FALSE, "false");

    /*
     *  And that the timing process, once running, actually does its job.
     *
     *  Everything above says a Delay's machinery was BUILT.  None of it says
     *  a delay ever returns, and for the whole life of this system none did:
     *  primitive 100 was missing, then it compared against a different clock
     *  than the image had used, then the scheduler read the woken process's
     *  nomination as an empty run queue and called the image deadlocked.
     *  Four faults in the one path, and every test in the tree passed
     *  throughout, because no test ever waited.
     *
     *  After both queue assertions above, and that is not arbitrary: this
     *  check WAITS, and a wait runs whatever is ready -- which takes those
     *  two system processes off the queues those checks are about.  Putting
     *  it earlier failed the priority-6 assertion, exactly as the note above
     *  says it would.
     *
     *  Both halves are asserted, and the second is the one that matters:
     *  a delay that returns immediately looks exactly like a delay that
     *  works.  That is not hypothetical -- it is how the clock mismatch hid,
     *  and it passed a hand-written probe of mine before the elapsed time
     *  was checked.
     */
    check_oop("| t | t := Time millisecondClockValue. "
              "(Delay forMilliseconds: 60) wait. "
              "^(Time millisecondClockValue - t) >= 50", ST_TRUE, "true");

    /*
     *  Yielding, which is the smallest thing that needs two processes.
     *
     *  ProcessorScheduler>>yield forks a process to signal a semaphore and
     *  waits on it, so it exercises the whole handoff: the forked process is
     *  queued, control transfers to it, it signals, the waiting process is
     *  taken off the semaphore and resumed, and control comes back.  Each of
     *  those steps moves a process from a place that refers to it to one
     *  that does not yet, and every one of them was, at some point, the
     *  moment the process was reclaimed and the system reported that every
     *  process was blocked.
     */
    check_oop("Processor yield. ^true", ST_TRUE, "true");
    check_integer("Processor yield. ^3 + 4", 7);
}

/*
 *  SystemOrganization: the map from class categories to classes.
 *
 *  The Browser opens on it -- BrowserView openOn: SystemOrganization -- so
 *  without it there is nothing to browse.  Every class definition names its
 *  category, so the information has been going past all along; it is
 *  collected and handed to the library's own organizer.
 */
static void
test_system_organization(void)
{
    check_oop("SystemOrganization isNil", ST_FALSE, "false");
    /*  One per source directory.  */
    check_integer("SystemOrganization categories size",
                  BLUEBOOK_CATEGORIES + LIB_CATEGORIES);
}

/*
 *  Processes, and a controller that wants control.
 *
 *  These are what the interaction loop is made of.  A forked process really
 *  runs -- the array it writes proves the scheduler switched to it and back
 *  -- and a controller under the cursor says so, which is what
 *  searchForActiveController waits for.
 *
 *  What cannot be asserted here is the loop itself, and deliberately: when a
 *  controller does want control, searchForActiveController gives it and the
 *  controller runs ITS loop, which does not return.  That is correct MVC and
 *  it is also the reason a test cannot wait for it.
 */
static void
test_processes(void)
{
    check_oop("Semaphore new isNil", ST_FALSE, "false");
    check_oop("([1] newProcess) isNil", ST_FALSE, "false");
    check_integer("| p | p := [1] newProcess. p priority: 6. ^p priority", 6);
    check_integer("Processor lowIOPriority", 6);

    /*
     *  Forking and yielding is NOT asserted here, though it works: this
     *  harness stands a context up and interprets it directly rather than
     *  going through the scheduler, so a yield switches away from a process
     *  the harness still believes it is running.  What that would test is the
     *  harness.  The behaviour is shown instead by -eval, where the same
     *  expression answers 99, and by the booted image, whose input process is
     *  forked exactly this way.
     */

    /*  The Sensor answers, so the controller layer has something to ask.  */
    check_class("Sensor cursorPoint", "Point");
    check_oop("Sensor anyButtonPressed", ST_FALSE, "false");

    /*
     *  And what the Sensor makes of a shifted key.
     *
     *  The window sends the code a key carries unshifted and the image's
     *  keyboard map applies the shift, so the map has to be the map of the
     *  keyboard in front of the user.  1983's is the Alto's, and on three
     *  keys they disagree: shift-minus answered code 21, an Alto code this
     *  face has no glyph for; shift-6 answered ~, because the Alto put the
     *  tilde over the 6; and shift-backquote answered 255, unassigned,
     *  because no Alto key carried a backquote unshifted.  Reported as
     *  "~ doesn't show at all, ^ displays a ~" -- 255 is past the end of
     *  the face, so the scanner draws the zero-width `character not in
     *  font' and the key looks dead.
     *
     *  Read straight out of the map, at `256 * meta + code + 1', because
     *  that is the whole of what mapKeyboardEvent: does with it, and the
     *  instance variable is the only place the answer lives -- InputSensor
     *  has no accessor for it.
     */
    check_string("String with: ((Sensor instVarAt: 1) at: 256 + 45 + 1)"
                 " with: ((Sensor instVarAt: 1) at: 256 + 54 + 1)"
                 " with: ((Sensor instVarAt: 1) at: 256 + 96 + 1)", "_^~");

    /*  Unshifted, those same three keys are themselves, as they were.  */
    check_string("String with: ((Sensor instVarAt: 1) at: 45 + 1)"
                 " with: ((Sensor instVarAt: 1) at: 54 + 1)"
                 " with: ((Sensor instVarAt: 1) at: 96 + 1)", "-6`");

    /*  And a controller under the cursor wants control.  */
    check_oop("| v | v := StandardSystemView new."
              " v window: (0@0 corner: 640@480)."
              " ^v controller isControlWanted", ST_TRUE, "true");
    check_oop("| v | v := StandardSystemView new."
              " v window: (500@400 corner: 600@450)."
              " ^v controller isControlWanted", ST_FALSE, "false");
}

/*
 *  A System Browser.
 *
 *  Built the way BrowserView class>>openOn: builds one, but with the window
 *  set rather than swept out: "open" calls "view resize", which in 1983 asks
 *  the user to drag a rectangle, and there is nobody here to drag one.
 *  Everything else is the library's -- the Browser model on
 *  SystemOrganization, the five list views, the code view -- and what it
 *  draws is the categories this image was built from.
 */
static void
test_browser(void)
{
    check_ink("| b top | Display white."
              " b := Browser new on: SystemOrganization."
              " top := BrowserView model: b label: 'System Browser'"
              " minimumSize: 400@250."
              " top addCategoryView: (0@0 extent: 0.25@0.35) on: b"
              " readOnly: false."
              " top addClassView: (0.25@0 extent: 0.25@0.3) on: b"
              " readOnly: false."
              " top addMetaView: (0.25@0.3 extent: 0.25@0.05) on: b"
              " readOnly: false."
              " top addProtocolView: (0.5@0 extent: 0.25@0.35) on: b"
              " readOnly: false."
              " top addSelectorView: (0.75@0 extent: 0.25@0.35) on: b"
              " readOnly: false."
              " top addTextView: (0@0.35 extent: 1.0@0.65) on: b"
              " initialSelection: nil."
              " top window: (20@20 corner: 620@460). top display. ^1",
              /*
               *  It used to be 56618, and that number was the bug.
               *
               *  Displaying the text view reached CharacterBlock class>>
               *  stringIndex:character:boundingRectangle:, which sends a
               *  method the 1983 sources never define -- searching all of
               *  sources/ for BoundingRectangle: finds the send and nothing
               *  else.  The display died there, part drawn, and the count
               *  recorded whatever had been painted before it stopped.
               *
               *  kernel/Bootstrap.st supplies the method, so the browser now
               *  draws to completion: a title tab, five list panes with the
               *  category list filled, and an empty text pane because no
               *  method is selected yet.  Less ink, and all of it wanted.
               *
               *  11296 since lib/Clipboard: the category pane shows the
               *  first however-many categories in order, and `Clipboard'
               *  and `Clipboard-Tests' now stand ahead of the Collections
               *  ones, pushing two long names out of the pane and drawing
               *  two short ones in their place.  This number moves whenever
               *  a category is added near the front of the alphabet, and
               *  that is what it is for.
               */
              11296);
}

/*
 *  Browsing: category, class, protocol, selector, source.
 *
 *  Every pane of the Browser answers, and the last one answers real source
 *  text.  Smalltalk-80 does not keep source in the image -- a CompiledMethod
 *  carries a position into a sources file and the Browser reads the chunk
 *  there -- so the bootstrap writes every method's source into one String
 *  and hands it over as SourceFiles.  Nothing says that stream has to be a
 *  file: RemoteString asks it only to position: and nextChunk.
 */
/*
 *  The protocol forty years added, which 1983 does not have.
 *
 *  Every one of these is a send the 1983 image answers with a
 *  doesNotUnderstand:, and every one of them appears in ordinary modern
 *  Smalltalk.  They are the difference between "this system runs the Blue
 *  Book" and "you can write a program in this system".
 */
static void
test_modern_protocol(void)
{
    /*  nil and the ifNil: family.  Real sends here, not compiler magic.  */
    check_string("nil ifNil: ['was nil']", "was nil");
    check_integer("3 ifNil: [0] ifNotNil: [:x | x * 2]", 6);
    check_oop("nil ifNotNil: [:x | x]", ST_NIL, "nil");
    /*  cull: is what lets ifNotNil: take a block of either arity.  */
    check_integer("4 ifNotNil: [7]", 7);
    check_integer("4 ifNotNil: [:x | x]", 4);

    /*  displayString drops the syntax printString has to keep.  */
    check_string("'abc' displayString", "abc");
    check_string("'abc' printString", "'abc'");
    check_string("#foo displayString", "foo");
    check_string("42 displayString", "42");
    check_string("(1 -> 2) printString", "1->2");

    /*  Testing protocol: Object says no, the class in question says yes.  */
    check_boolean("3 isNumber", 1);
    check_boolean("'x' isString", 1);
    check_boolean("#x isSymbol", 1);
    check_boolean("$x isCharacter", 1);
    check_boolean("#(1) isArray", 1);
    check_boolean("3 isString", 0);
    check_boolean("Object isBehavior", 1);

    /*  assert: takes a boolean or a block, and signals a catchable Error.  */
    /*
     *  These run in the Blue Book dialect, like every expression here, so
     *  they are also the check that a 1983 block can catch: on:do: used to
     *  exist only on BlockClosure, which left the 4,500 methods of the
     *  1983 library able to signal an Error and unable to catch one.
     */
    check_string("[Object new assert: 1 = 2. 'no'] on: AssertionFailure"
                 " do: [:e | e messageText]", "assertion failed");
    check_string("[Object new assert: [1 = 2] description: 'nope'] on: Error"
                 " do: [:e | e messageText]", "nope");
    check_string("[Object new assert: 1 = 1. 'ran'] on: Error do: [:e | 'no']",
                 "ran");

    /*  Collections.  */
    check_string("#(3 1 2) sorted printString", "(1 2 3 )");
    /*
     *  A sequenceable collection sorts into its own species -- 'hello'
     *  sorted is 'ehllo', not five Characters in an Array.  Pharo's own
     *  doctest for the method is what said so; ours answered the Array
     *  everything else has to answer, and was wrong to.
     */
    check_string("'hello' sorted", "ehllo");
    check_string("'hello' sorted: [:a :b | a >= b]", "ollhe");
    /*
     *  The parallel primitives.  Single-threaded here, so the answers are
     *  the single-threaded ones -- worker zero of one -- and that is the
     *  point: they answer honestly rather than failing when there is no
     *  pool, so code written against them runs either way.
     */
    /*
     *  The two ready-list walks now live in the VM.  Nothing is waiting
     *  for the processor in a freshly built image, so these answer the
     *  empty answers -- and answering rather than failing is the point:
     *  ProcessorScheduler>>remove:ifAbsent: has to evaluate its block.
     */
    check_oop("Processor primFirstReadyProcessAt: 4", ST_NIL, "nil");
    check_boolean("Processor primRemoveReadyProcess: Processor activeProcess",
                  0);
    check_string("Processor remove: Processor activeProcess"
                 " ifAbsent: ['absent']", "absent");

    check_integer("Processor activeWorkerIndex", 0);
    check_integer("Processor workerCount", 1);
    check_string("Processor activeProcess class name", "Process");
    /*
     *  compareAndSwapSlot:from:to: answers whether the swap HAPPENED,
     *  rather than the old value -- that is what every caller tests, and
     *  it leaves no room to forget the comparison.
     */
    check_boolean("(Array with: 1 with: 2) compareAndSwapSlot: 1 from: 1 to: 9",
                  1);
    check_boolean("(Array with: 1 with: 2) compareAndSwapSlot: 1 from: 7 to: 9",
                  0);
    check_integer("| a | a := Array with: 1 with: 2."
                  " a compareAndSwapSlot: 2 from: 2 to: 42. ^a at: 2", 42);
    check_integer("| a | a := Array with: 1 with: 2."
                  " a compareAndSwapSlot: 2 from: 99 to: 42. ^a at: 2", 2);

    /*
     *  Primitives named by Pharo's Kernel, reachable because lib/ declares
     *  them.  ln and exp are the ones that matter: the 1983 Taylor series
     *  stops at MathApproximationEpsilon and was wrong in float32's last
     *  digit, which Pharo's own doctest for this expression caught.
     */
    check_boolean("(2 raisedTo: (1/12)) = 1.0594630943592953", 1);
    /*
     *  Sixteen digits, not six.  This memory's Float is a double, and
     *  lib/ prints the shortest decimal that reads back as the same one --
     *  0.693147 does not, so the old expectation was asserting that a
     *  Float could not survive its own printed form.  The Blue Book build
     *  still prints six, because it keeps single precision and never loads
     *  lib/.
     */
    check_string("2.0 ln printString", "0.6931471805599453");
    check_boolean("3 ~~ 4", 1);
    /*
     *  identityHash: the hash of the OBJECT, not of its value.  1983 has
     *  the primitive and never gave it this name, because where hash IS
     *  identity the distinction has nowhere to show.  Pharo's identity
     *  collections send it.
     */
    check_boolean("'ab' identityHash = 'ab' copy identityHash", 0);
    check_boolean("| s | s := 'ab'. ^s identityHash = s identityHash", 1);
    check_boolean("3 ~~ 3", 0);
    check_integer("1000 hashMultiply", 53912264);
    check_string("#(1 2) shallowCopy printString", "(1 2 )");
    check_boolean("#(1 2) shallowCopy == #(1 2)", 0);
    /*  A SmallInteger is its own copy; the primitive declines and says so. */
    check_integer("3 shallowCopy", 3);

    /*
     *  A minus written against a number inside #( ) is that number's sign.
     *  It is ambiguous in code -- "3-4" is a send -- and not ambiguous in
     *  a literal array, where there are no sends.  "#(1 5 10 -4)" was FIVE
     *  elements: 1, 5, 10, the symbol #-, and 4.  Nothing failed; the
     *  array was simply the wrong array, and its min answered 1.
     */
    check_integer("#(1 5 10 -4) size", 4);
    check_integer("#(1 5 10 -4) min", -4);
    check_string("#(-1 -2) printString", "(-1 -2 )");
    check_string("#(1.5 -2.5) printString", "(1.5 -2.5 )");
    /*  A minus with a space is still the symbol it looks like.  */
    check_integer("#(a - b) size", 3);
    check_boolean("(#(a - b) at: 2) == #-", 1);
    check_string("(#(3 1 2) sorted: [:a :b | a > b]) printString", "(3 2 1 )");
    check_string("((1 to: 3) flatCollect: [:i | Array with: i with: i])"
                 " printString", "(1 1 2 2 3 3 )");
    check_integer("#(1 2 3 4) count: [:e | e even]", 2);
    check_boolean("#(1 2 3) anySatisfy: [:e | e > 2]", 1);
    check_boolean("#(1 2 3) allSatisfy: [:e | e > 2]", 0);
    check_boolean("#(1 2 3) noneSatisfy: [:e | e > 5]", 1);
    check_string("#() ifEmpty: ['empty']", "empty");
    check_integer("#(9) ifNotEmpty: [:c | c first]", 9);
    check_integer("#(1 2 3) sum", 6);
    check_integer("#(4 9 2) max", 9);
    check_integer("#(4 9 2) min", 2);
    check_string("(#(1 2 3 2) copyWithout: 2) printString", "(1 3 )");
    check_string("#(1 2 3) reversed printString", "(3 2 1 )");
    check_string("#(1 2 3) allButFirst printString", "(2 3 )");
    check_string("(#(1 2 3) first: 2) printString", "(1 2 )");
    check_string("(#(1 2) with: #(10 20) collect: [:a :b | a + b]) printString",
                 "(11 22 )");
    check_string("(Array withAll: (1 to: 3)) printString", "(1 2 3 )");
    check_string("String streamContents: [:s | #(1 2 3)"
                 " do: [:e | s << e] separatedBy: [s << ', ']]", "1, 2, 3");
    /*  A Dictionary fills a missing key rather than answering nil twice.  */
    check_integer("| d | d := Dictionary new."
                  " ^(d at: #k ifAbsentPut: [1]) + (d at: #k ifAbsentPut: [99])",
                  2);

    /*  Streams: << is double dispatch, and writes the display form.  */
    check_string("String streamContents: [:s | s << 'n=' << 42 << ' ' << $x]",
                 "n=42 x");

    /*  Strings.  */
    check_string("', ' join: #('a' 'b' 'c')", "a, b, c");
    check_string("'  padded  ' trimBoth", "padded");
    /*  substrings: collapses runs; splitOn: keeps the empty field.  */
    check_string("('a,,b' substrings: ',') asArray printString", "('a' 'b' )");
    check_string("('a,,b' splitOn: $,) asArray printString", "('a' '' 'b' )");
    check_string("'{1} and {2}' format: #('this' 'that')", "this and that");
    check_boolean("'hello' beginsWith: 'he'", 1);
    check_boolean("'hello' endsWith: 'lo'", 1);
    check_boolean("'hello' includesSubstring: 'ell'", 1);
    check_boolean("'hello' beginsWith: 'xx'", 0);
    check_integer("'42' asInteger", 42);
    check_integer("'-7x' asInteger", -7);
    /*  nil, not 0: '0' and 'banana' are different answers.  */
    check_oop("'banana' asInteger", ST_NIL, "nil");

    /*
     *  fixTemps, which is why asSortedCollection: works at all under
     *  closures: SortedCollection>>sortBlock: sends it to the block, and a
     *  BlockClosure that could not answer it took every sort down with it.
     */
    check_string("((#(3 1 2) asSortedCollection: [:a :b | a > b]) asArray)"
                 " printString", "(3 2 1 )");

    /*
     *  Temporaries declared inside a block the compiler INLINES.  They are
     *  hoisted into the enclosing frame, and the thing to check is that
     *  the hoist stays invisible: the inner t must not be the outer t.
     */
    check_integer("| i | i := 0. [i < 3] whileTrue: [| t | t := i. i := t + 1]."
                  " ^i", 3);
    check_integer("| r | r := 0. true ifTrue: [| t | t := 10. r := r + t]."
                  " true ifTrue: [| t | t := 20. r := r + t]. ^r", 30);
    check_integer("^true ifTrue: [| t | t := 1."
                  " true ifTrue: [| t | t := 2]. t]", 1);
    /*  And a real closure may still capture and assign one.  */
    check_integer("| c | true ifTrue: [| t | t := 5."
                  " c := [t := t + 1. t]]. ^c value + c value", 13);
}

/*
 *  SUnit, running its own tests.
 *
 *  This is the phase's real deliverable: it turns "did the port work" from
 *  a judgement call into a number.  Everything above checks one expression
 *  at a time from C; from here on a ported package can bring its own suite
 *  and say so itself.
 *
 *  The suite is deliberately mixed.  SUnitTest is ordinary passing tests,
 *  and SUnitReportingTest runs tests that FAIL and BLOW UP on purpose and
 *  checks the result counted them in the right buckets -- because a runner
 *  that quietly reports every failure as a pass is worse than no runner,
 *  and nothing but a deliberate failure catches that.
 *
 *  The expressions run in the closure dialect, because the doIt has to
 *  build the blocks SUnit's assertions take.
 */
static void
test_sunit(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*  Every test of SUnit itself passes.  */
    check_string("| s | s := TestSuite new. s addTestCase: SUnitTest."
                 " s addTestCase: SUnitReportingTest. ^s run summary",
                 "12 run, 12 passed, 0 failed, 0 errors");
    check_boolean("| s | s := TestSuite new. s addTestCase: SUnitTest."
                  " s addTestCase: SUnitReportingTest. ^s run hasPassed", 1);

    /*
     *  The subclass graph, which the bootstrap never filled.  Behavior has
     *  four instance variables and only three of them were being written,
     *  so "Object subclasses" answered an empty Set for every class in the
     *  image -- and with it allSubclasses, withAllSubclasses, and anything
     *  that walks DOWN the hierarchy rather than up.  It answered EMPTY
     *  rather than failing, which is why nothing noticed: the same shape as
     *  the method dictionaries that were filled where the image does not
     *  look.  TestCase allSubclasses finding nothing, in an image with
     *  three TestCase subclasses in it, is what found it.
     */
    check_boolean("Object subclasses size > 50", 1);
    check_boolean("Collection subclasses includes: SequenceableCollection", 1);
    check_boolean("Object subclasses includes: Collection", 1);
    /*  The metaclass side has its own parallel chain and is wired too.  */
    check_boolean("Object class subclasses includes: Collection class", 1);
    check_string("(TestCase allSubclasses collect: [:c | c name])"
                 " asSortedCollection asArray printString",
                 "(AnthropicTest Base64Test ClassTestCase ClipboardTest CryptoTest DbQueryBuilderTest DbSchemaGraphTest "
                 "DbValueTest DelayTest HttpClientTest HttpRequestTest HttpResponseTest "
                 "HttpServerTest JSONArrayTest JSONObjectTest JSONParserTest "
                 "JSONWriterTest LLMConversationTest LLMTestCase MonitorTest OllamaTest OpenAITest OpenRouterTest "
                 "PasswordHashTest ProcessTest QdrantTest RestServerTest SocketStreamTest SocketTest "
                 "St80CollectionTest St80CompilerTest St80ExceptionTest St80FileTest "
                 "St80NumberTest St80ReflectionTest "
                 "St80TextTest SUnitBrokenTest SUnitReportingTest SUnitTest "
                 "TonelReaderTest TonelSourceTest TonelWriterTest WebDemoTest )");
    /*
     *  allTests leaves out the fixture whose tests are meant to go wrong.
     *  A whole-image run that reported those would cry wolf every build.
     */
    /*
     *  61 -> 104 with lib/Database-Tests: the join graph, the SQL generator
     *  and the value conversions.  The database round trips are NOT among
     *  them and are not meant to be -- they need a driver this machine may
     *  not have, so they live in profiles/database-live.profile and are run
     *  deliberately.  See lib/Database-Live-Tests.
     */
    /*
     *  104 -> 203 with lib/Json-Tests, which is 99.  Something over a third
     *  of them are documents the parser must REFUSE, and those are the ones
     *  worth having: a parser that accepts too much passes every test of a
     *  valid document, so the leniency this one deliberately does not have
     *  can only be checked by writing down what must not be accepted.
     *
     *  205 with the two that walk a JSONObject and a JSONArray while
     *  changing them.  Those hold in place the one decision in lib/Json
     *  nothing else would notice being undone: no block of the caller's
     *  runs inside the lock, so `json do: [:each | json at: ...]' works
     *  rather than reporting a re-entered Mutex.
     *
     *  332 with lib/Crypto-Tests' twenty-nine: the published SHA-256, HMAC
     *  and PBKDF2 answers through primitive 209, Base64 both ways, and the
     *  hash Kiss's demo database stores, verified -- the proof that a users
     *  table Kiss made logs in here unchanged.
     *
     *  334 with the two for the startup hook: an Init class in the back
     *  end told init: and init2: in order, and one that raises leaving the
     *  server not listening.
     *
     *  343 with lib/Web-Demo-Tests' nine: the demo application without a
     *  database -- Kiss's front end served from the document root, the
     *  three addNumbers by the front end's three names, an upload, what
     *  the database screens say when there is none.
     *
     *  345 with the two for the Parser: a selector defined later in the
     *  file compiles, an undeclared variable is refused by name.
     *
     *  351 with the six for another origin: a preflight answered with no
     *  handler run, this host on another port echoed, another host given
     *  no permission and its preflight refused, no Origin served as
     *  before, an OPTIONS without one reaching the handler, and the host
     *  comparison on text.
     *
     *  370 with the nineteen for the HTTP client, Ollama and the demo's
     *  OllamaQuery: bodies by length, by chunks and by the close, a URL
     *  taken apart, a model server's three answers from a listener of the
     *  test's own, and Kiss's text substitutions; and one in SocketTest
     *  for a listener on 127.0.0.1 alone reached by the name localhost.
     *
     *  375 with lib/Clipboard-Tests' four: no window means nothing there,
     *  the line ends both ways, a wrong argument answering nil.
     *
     *  410 -> 420 with St80FileTest's ten: the tilde, the dot segments,
     *  where a designator is cut, and the pattern pane on the six things a
     *  person types into it -- the last of them a path that is not there.
     *
     *  420 -> 422 with two more: where a bare name typed into `new' is
     *  taken, and the places that have no directory to take it in.
     *
     *  422 -> 423 with the list pane keeping its selection when its rows are
     *  rebuilt, which is what leaves a new file ready to be typed into.
     *
     *  427 -> 504 with the Bugs3 fixes: MonitorTest, ProcessTest and three
     *  more in DelayTest for the process protocol; St80ExceptionTest and
     *  additions to St80CollectionTest, St80NumberTest and St80TextTest for
     *  the library; HttpRequestTest, HttpResponseTest, HttpServerTest,
     *  JSONParserTest, HttpClientTest and RestServerTest for what a hostile
     *  client sends; and TonelReaderTest, TonelWriterTest and
     *  TonelSourceTest for the files that come back as they went out.
     *
     *  546 -> 552 with St80CompilerTest's six: they ask
     *  what sourceTextOf: and sourceOffsetOf: make of a stream standing
     *  partway through its collection, and what a do it on such a stream
     *  answers and where it says a mistake is.
     *
     *  552 -> 555 with Bugs5 NET-1's three in HttpServerTest: a dripped
     *  request, a client that never reads, and a connection over the cap.
     *
     *  555 -> 560 with the five Bugs5 NET-4 to NET-8 tests in HttpClientTest,
     *  RestServerTest and OllamaTest.
     *
     *  560 -> 572 with the twelve Bugs5 NET-9 to NET-15 tests in
     *  HttpClientTest, SocketTest, RestServerTest and OllamaTest.
     *
     *  572 -> 576 with Bugs07 FILES-13's four in DbQueryBuilderTest: how
     *  limit: is spelled for SQL Server, with and without an ORDER BY and
     *  after a UNION, and for Oracle.
     */
    check_integer("TestCase allTests tests size", 576);

    /*
     *  And the three buckets, from the outside as well as from within
     *  SUnitReportingTest: a pass, a failed assertion, and something
     *  nobody predicted, told apart.
     */
    check_string("SUnitBrokenTest suite run summary",
                 "3 run, 1 passed, 1 failed, 1 errors");

    /*
     *  ensure: runs when an EXCEPTION unwinds past it, not only when a
     *  block returns through it.  SUnit found this: tearDown did not run
     *  after a failed test, because Exception>>return: jumped to the
     *  handler's frame and threw away everything in between without
     *  looking at it.  A file left open and a lock left held, with nothing
     *  to say so.
     */
    check_integer("| f | f := 0."
                  " [[Error new signal: 'boom'] ensure: [f := 1]]"
                  " on: Error do: [:e | nil]. ^f", 1);
    /*  Nested unwinds run innermost first...  */
    check_string("| f | f := OrderedCollection new."
                 " [[[Error signal] ensure: [f add: #inner]]"
                 " ensure: [f add: #outer]] on: Error do: [:e | nil]."
                 " ^f asArray printString", "(inner outer )");
    /*  ...and exactly once, however many paths pass through the frame.  */
    check_integer("| f | f := 0. [[Error signal] ensure: [f := f + 1]]"
                  " on: Error do: [:e | nil]. ^f", 1);
    /*  ifCurtailed: fires on the way out and not on a normal return.  */
    check_integer("| f | f := 0. [[Error signal] ifCurtailed: [f := 1]]"
                  " on: Error do: [:e | nil]. ^f", 1);
    check_integer("| f | f := 0. [[7] ifCurtailed: [f := 1]] value. ^f", 0);
    /*  retry discards the frames in between too, so each go unwinds.  */
    check_string("| n f | n := 0. f := 0."
                 " [[n := n + 1. n < 3 ifTrue: [Error signal]. n]"
                 " ensure: [f := f + 1]] on: Error do: [:e | e retry]."
                 " ^(Array with: n with: f) printString", "(3 3 )");

    test_dialect = saved;
}

static void
test_browsing(void)
{
    check_integer("(Browser new on: SystemOrganization) categoryList size",
                  BLUEBOOK_CATEGORIES + LIB_CATEGORIES);

    /*  Kernel-Objects holds Boolean, False, Object, True, UndefinedObject.  */
    check_integer("| b | b := Browser new on: SystemOrganization."
                  " b category: #'Kernel-Objects'. ^b classList size", 5);

    /*
     *  Boolean's protocols, and the selectors in the first of them.
     *
     *  Five, not the four the 1983 image has: lib/Kernel-Protocol adds
     *  cull: as an extension, and an extension method's protocol is its
     *  own category with a leading star.  The Browser showing it is the
     *  Browser working -- that is what the star is for.
     *
     *  Six once lib/Json gave Boolean an asJsonValue, which is a second
     *  starred protocol on the same class.  This check moves whenever a
     *  package extends Boolean, and that is the point of it: an extension
     *  the Browser does NOT show is a method nobody can find.
     *
     *  Seven with lib/Kernel-Exceptions' Boolean>>mustBeBoolean, which a
     *  proxy forwards a conditional's question to (Bugs08 INTERP-6).
     */
    check_integer("| b | b := Browser new on: SystemOrganization."
                  " b category: #'Kernel-Objects'. b className: #Boolean."
                  " ^b protocolList size", 7);
    /*
     *  Named rather than taken by position.  The pane is in alphabetical
     *  order since lib/Browser-Sorting, so `at: 1' now answers the starred
     *  extension protocol and not the one this check is about -- and an
     *  index whose meaning depends on the order is the wrong thing to pin
     *  either way.
     */
    check_integer("| b | b := Browser new on: SystemOrganization."
                  " b category: #'Kernel-Objects'. b className: #Boolean."
                  " b protocol: #'controlling'."
                  " ^b selectorList size", 6);

    /*
     *  And the two panes that lib/Browser-Sorting sorts really are sorted.
     *  Asked of the browser rather than of the organizer, because the
     *  organizers deliberately keep their own order -- that order is what a
     *  file out is written in -- and only the display was changed.
     */
    check_integer("| l | l := (Browser new on: SystemOrganization)"
                  " categoryList."
                  " ^(l asOrderedCollection = l asSortedCollection"
                  " asOrderedCollection) ifTrue: [1] ifFalse: [0]", 1);
    check_integer("| b l | b := Browser new on: SystemOrganization."
                  " b category: #'Kernel-Objects'. b className: #Boolean."
                  " l := b protocolList."
                  " ^(l asOrderedCollection = l asSortedCollection"
                  " asOrderedCollection) ifTrue: [1] ifFalse: [0]", 1);

    /*  And the source of a method, read back out of SourceFiles.  */
    check_integer("(Boolean sourceCodeAt: #not) size", 122);
    check_integer("((Boolean sourceCodeAt: #not) asText"
                  " makeSelectorBoldIn: Boolean) size", 122);
    /*
     *  The 1983 library's source, the closure package's on top of it, and
     *  one filler byte at the front so that nothing real starts at position
     *  zero -- which a CompiledMethod reads as "no source at all".  See
     *  test_every_method_can_find_its_source.
     */
    /*
     *  Moves whenever lib/ does: the source file is every method's text.
     *  lib/Concurrency's four classes went in and the 1983 SharedQueue
     *  came out.
     */
    /*
     *  Grows with lib/: every method's source is written to the file, so
     *  this moves whenever LIB_METHODS does.  It is checked at all because
     *  the source pointer is 22 bits and silently truncated once, and a
     *  size that stops growing is how that would show.
     */
    /*
     *  1948287 -> 2195190 is 46 new methods and, much the larger half, every
     *  class's COMMENT: they are filed into the sources beside the methods
     *  now instead of being read and dropped, so 367 of the 373 classes
     *  answer one where none did.
     */
    /*
     *  2238539 -> 2482762 with the Bugs3 fixes: 293 methods and the comments
     *  that say what each was for.
     */
    /*
     *  2705136 -> 2705152: eight comments in lib/ name the binary, and the
     *  binary is st2026.  Two bytes each.
     */
    /*
     *  2705152 -> 2711414 with Bugs5 OM-5: six methods and their comments
     *  in Mutex and Process.  2711414 -> 2712882 with
     *  Process>>signalFrameFor:over:.  2712882 -> 2714748 with Bugs5
     *  OM-6, in Monitor.  2714748 -> 2718331 with Bugs5 KERN-1 and
     *  KERN-2, in Exception, Semaphore and ContextPart.  2718331 ->
     *  2719521 with Bugs5 FILES-1, in FileStream.  2719521 -> 2720214
     *  with Bugs5 KERN-3, in Number class>>readFrom:, and 2720214 ->
     *  2721326 with Bugs5 KERN-4 in the same method, and 2721326 ->
     *  2722189 with Bugs5 KERN-7, Number>>to:by:do:, and 2722189 ->
     *  2722786 with Bugs5 FILES-6, in DbConnection and DbCursor, and
     *  2722786 -> 2739039 with Bugs5 COMP-2, FILES-2, NET-1, NET-2 and
     *  NET-3, and INTERP-8, INTERP-10 and DOCS-4's checks.  2739039 ->
     *  2792225 with the Bugs5 medium findings, and 2792225 -> 2853878
     *  with the low ones.  2853878 -> 2874524 with the Bugs6 criticals:
     *  the thirty-four methods of ClassOrganizer, ChangeSet and Behavior
     *  that hold the Classes lock, and the detach retry in Process.
     *  2874524 -> 2881005 with Bugs6 SCHED-2, 6 and 7: Delay's three
     *  critical: sections and the five Process methods that let a
     *  stopped process finish what it was in.  2881005 -> 2898881 with
     *  the rest of the Bugs6 high findings: the re-wait frame in
     *  Process, the Tonel read-back, the unchanged-shape test in
     *  Behavior and ClassDescription, the bounded substring search and
     *  multipart limits, the appending setToEnd, and their comments.
     *  2898881 -> 2899186: RestServerTest's upload bound, ten seconds
     *  for the thread sanitizer, and the comment that says why.
     *  2899186 -> 2900953 with Bugs6 OM-4, 5 and 6: the mourning lock, the
     *  weak dictionary's two writers under it, and OutOfMemory's comment
     *  on a reserve per process.  2900953 -> 2904282 with SCHED-8, SCHED-3,
     *  INTERP-2 and KERNB-7: priority: through its primitive, the
     *  forked-process rule in Error, and unwindTo: answering its count.
     *  2904282 -> 2905285 with COMP-8 and KERNA-1: the blank after
     *  StrikeFont's arrow, and Float>>floorLog: answering exactly from
     *  one up, with Integer>>floorLog: taking a fractional base.
     *
     *  2905285 -> 2908312 with KERNA-2 and KERNA-3: Interval's three
     *  enumerators counting by index, and SequenceableCollection's
     *  replaceFrom:to:with:startingAt: copying a shift up from the top.
     *
     *  2908312 -> 2916205 with Bugs6 KERNB-4, KERNB-5 and KERNB-6: the
     *  re-signal that keeps its place, the resume: that re-arms what it
     *  discards, and the Undeclared writers under the globals lock.
     *
     *  2916205 -> 2927980 with Bugs6 FILES-3, FILES-5, FILES-7 and
     *  FILES-8: a release that flushes, a snapshot that copies its changes
     *  file, a remove that is checked, and the timed wait under the pool.
     *
     *  2927980 -> 2933880 with Bugs6 GUI-5, KERNA-5 and COMP-13: a Form
     *  as big as its extent, the NaN that is unordered against an Integer,
     *  and the accept refused before the file that cannot be written.
     *
     *  2933880 -> 2961001 with the Bugs6 lows and the decompiler, the thirty-six methods the
     *  LIB_METHODS note above lists.
     *
     *  2961001 -> 2961731 with the SCHED-7 addendum: criticalSectionFrom:stoppedAt:
     *  no longer takes an ensure: frame whose block has already run for a
     *  live section (found by the sanitizer runs).
     *
     *  2961731 -> 2967966 with Bugs07 KERNB-2: Smalltalk's look-ups under
     *  the globals lock with the caller's block after it, the copy its
     *  enumerations walk, and the reader that a grow inside a declaration
     *  may re-enter.
     *
     *  2967966 -> 2972888 with Bugs07 FILES-1: the transaction commands
     *  through checkStatus:, a refused commit rolled back and raised, a
     *  refused rollback closing its connection.
     *
     *  2972888 -> 2975473 with Bugs07 NET-2: a Content-Length refused by
     *  its digit count in the server and the client, and String>>asInteger
     *  through the limb conversion.
     *
     *  2975473 -> 2981270 with Bugs07 SCHED-1: a stopper is not itself
     *  stopped between taking hold of its victim and letting it go.
     *
     *  2981270 -> 2989806 with Bugs07 NET-1: JSONParser's per-document
     *  allowance of number arithmetic, and RestDispatcher sharing it across
     *  the fields of a form.
     *
     *  2989806 -> 2990100 with Bugs07 SCHED-2: primRelease:'s comment
     *  says only the holder lets go.
     *
     *  2990100 -> 2996003 with Bugs07 SCHED-5: a stop put off to the end of
     *  a critical: section is kept in a DeferredStop, not written into the
     *  section's unwind block as a signal or a terminate.
     *
     *  2996003 -> 2997921 with Bugs07 KERNB-3: an error raised by an
     *  unwind block that terminate runs is reported, and the next runs.
     *
     *  2997921 -> 3001950 with Bugs07 SCHED-4: a Mutex's or a Monitor's
     *  section counts only while its lock is held, and Monitor's waits act
     *  on a stop put off to the end of the section.
     *
     *  3001950 -> 3007846 with Bugs07 FIXES-3: a critical: section is let
     *  finish for a grace and then given up, so that terminate and
     *  signalException: reach a loop inside one.
     *
     *  3007846 -> 3010699 with Bugs07 FILES-5: a record's table and column
     *  names checked before they are written into a statement.
     *
     *  3010699 -> 3012259 with Bugs07 FILES-6: a UNION, INTERSECT, EXCEPT
     *  or MINUS anywhere in a query leaves its rows with no table to be
     *  written back to.
     *
     *  3012259 -> 3019078 with Bugs07 COMP-1: an Extension file owns every
     *  starred category it was read with, prefixes compare without regard
     *  to case, and a write-back that would drop a method the file held is
     *  refused.
     *
     *  3019078 -> 3021445 with Bugs07 FILES-3: a page handed to a binary
     *  stream holds nothing past its data.
     *
     *  3021445 -> 3023891 with Bugs07 FILES-6b: a record's table is the
     *  one named by the FROM outside every parenthesis.
     *
     *  3023891 -> 3024896 with Bugs07 GUI-3: a scanner stops on a table of
     *  its own, not on its font's.
     *
     *  3024896 -> 3027266 with Bugs07 FILES-4: a page written past a file's
     *  last page becomes its last page.
     *
     *  3027266 -> 3032032 with Bugs07 NET-5: SIGTERM to a server is a
     *  request it answers by letting its requests in flight finish.
     *
     *  3032032 -> 3036008 with Bugs07 SCHED-6: a snapshot takes Delay's
     *  lock inside the block whose ensure: gives it back, and the queue is
     *  moved by one clock shift after the write instead of walked onto the
     *  wall clock before it.
     *
     *  3036008 -> 3036930 with Bugs07 GUI-4: a Form's pixel accessors blit
     *  through a pixel of their own.
     *
     *  3036930 -> 3039719 with Bugs07 NET-3: a server's default connection
     *  cap leaves room in the descriptor limit, and a connection past the
     *  descriptors there are is answered 503.
     *
     *  3029000 -> 3032985 with Bugs07 NET-4: the parser holds a string's
     *  bytes to the UTF-8 rule the writer holds them to, and a form's
     *  fields are held to it too.
     *
     *  3039719 -> 3043704 with Bugs07 NET-4: the parser holds a string's
     *  bytes to the UTF-8 rule the writer holds them to, and a form's
     *  fields are held to it too.
     *
     *  3043704 -> 3056902 with Bugs07 GUI-5: the Debugger's simulator steps
     *  through closures.
     *
     *  3056902 -> 3059719 with Bugs07 FIXES-4 and FIXES-2: LibraryLocks
     *  says why the weak dictionaries' readers hold no lock and why nothing
     *  slow is done under theirs, and the Finalizer tells a weak dictionary
     *  when a drain is over.
     *
     *  3059719 -> 3062314 with Bugs07 COMP-2: a file out writes beside its
     *  target and replaces it only once it has finished.
     *
     *  3062314 -> 3069383 with Bugs07 KERNA-2: an OrderedCollection's
     *  elements move with primitive 105, and an insertion into its middle
     *  leaves room at both ends.
     *
     *  3069383 -> 3071804 with Bugs07 GUI-6: restarting a block's frame
     *  starts the block, and the Debugger tells a block's frame by its
     *  closure.
     *
     *  3071804 -> 3073455 with Bugs07 KERNB-6: `e pass' with no handler
     *  further out resumes a resumable exception with the default action's
     *  value.
     *
     *  3073455 -> 3073720 with Bugs07 OM-3: Finalizer says the VM keeps a
     *  registered mourn semaphore alive.
     *
     *  3073720 -> 3079383 with Bugs07 NET-10: a closed pool closes what
     *  comes back to it and refuses what is asked of it, and RestServer
     *  stop lets the requests in flight finish first.
     *
     *  3079383 -> 3083313 with Bugs07 FILES-8: a page a stream turns at the
     *  end of its file is kept back to go out with the rest of the line.
     *
     *  3083313 -> 3086622 with Bugs07 SCHED-7: a socket wait cut short
     *  retires its watchdog and gives its interest back, and retiring the
     *  last Delay cancels the timer.
     *
     *  3086622 -> 3086923 with Bugs07 OM-4: elementsForwardIdentityTo:
     *  says its pairs are forwarded at once.
     *
     *  3086923 -> 3093936 with Bugs07 KERNB-7: UnhandledError, offered by
     *  Error>>defaultAction before its report, and the detached copy of an
     *  exception BlockClosure>>on:fork: gives its handler.
     *
     *  3093936 -> 3094894 with Bugs07 KERNA-4: Interval>>last is element
     *  size, computed as at: and do: compute it.
     *
     *  3094894 -> 3097153 with Bugs07 COMP-4: the Decompiler declares an
     *  inlined block's vector in that block.
     *
     *  3097153 -> 3099025 with Bugs07 NET-7: a streamed answer ends at
     *  its service's end line, and a stream cut before it is an LLMError.
     *
     *  3099025 -> 3105407 with Bugs07 NET-8: the writer writes a number
     *  with an exponent when the parser would not read it in full, and
     *  finds a fraction's twos and fives without dividing them out.
     *
     *  3105407 -> 3108207 with Bugs07 NET-9: a request that expects
     *  100-continue is told to send its body once its length is accepted.
     *
     *  3108207 -> 3108561 with Bugs07 KERNA-5: Date readFrom: takes a
     *  first field of more than two digits as the year.
     *
     *  3108561 -> 3108991 with Bugs07 NET-14: HttpClientResponse>>json
     *  sends body, which reads a body still on the wire.
     *
     *  3108991 -> 3110880 with Bugs07 GUI-7: Form>>rotateBy: decides by the
     *  angle modulo four turns.
     *
     *  3110880 -> 3114292 with Bugs07 KERNA-6: Interval finds an element by
     *  arithmetic rather than by walking every one.
     *
     *  3114292 -> 3115872 with Bugs07 KERNB-8: a global named by a String
     *  is filed under its Symbol (checkGlobalName: became globalNameFor:).
     *
     *  3115872 -> 3116969 with Bugs07 KERNA-7: two Intervals are equal when
     *  their elements are, empty and single ones included.
     *
     *  3116969 -> 3122006 with Bugs07 KERNA-8: the remainder of two Floats
     *  is exact.
     *
     *  3122006 -> 3125384 with Bugs07 KERNB-9: classNames keeps no list
     *  computed across a flush, and answers a copy.
     *
     *  3125384 -> 3125895 with Bugs07 KERNA-9: a number that cannot be a
     *  radix is the number, and the r is left.
     *
     *  3125895 -> 3129110 with Bugs07 FILES-13: limit: on SQL Server is TOP
     *  after SELECT when there is no ORDER BY, which its OFFSET ... FETCH
     *  needs, and the tests that say so.
     *
     *  3129110 -> 3131538 with Bugs07 KERNB-10: lib/Probe's counter and
     *  default table are safe on workers.
     *
     *  3131538 -> 3132489 with Bugs07 X-14: Object>>instVarsInclude:, on
     *  primitive 132, which the VM answered and nothing declared.
     *
     *  3132489 -> 3134954 with Bugs07 X-22: Smalltalk's rehash and
     *  removeAssociation:ifAbsent: under the globals lock.
     *
     *  3134954 -> 3136925 with Bugs07 X-5: a suspend lets a stopper finish
     *  its stop first, and a stopper waits for a held process on a Delay.
     *
     *  3136925 -> 3138012 with Bugs07 DOCS-5: LibraryLocks' class comment
     *  says which locks' readers are held, and why.
     *
     *  3138012 -> 3143632 with Bugs07 NET-12: one Host, the absolute form,
     *  a repeated header as one list, and no length on a 204.
     *
     *  3143632 -> 3144550 with Bugs07 KERNA-10: Text>>= answers false for
     *  what is not text, and Symbol>>= accepts a Text.
     *
     *  3144550 -> 3145860 with Bugs07 FILES-15: a File opened only to
     *  answer its size is closed again.
     *
     *  3145860 -> 3151731 with Bugs07 X-27: a method's frame restarts with
     *  its temporaries nil, and a frame's slots are named as the C compiler
     *  laid them out.
     *
     *  3151731 -> 3161386 with Bugs07 KERNA-11: isPrime is Miller-Rabin
     *  over Montgomery multiplication, and raisedTo:modulo: is new.
     *
     *  3161386 -> 3162580 with Bugs07 X-28: fileNamed:'s add answers a file
     *  another process made after its find.
     *
     *  3162580 -> 3165909 with Bugs07 X-26: the Debugger selects the
     *  message a frame is at from the C compiler's map of the method.
     *
     *  3165909 -> 3166258 with Bugs07 FILES-15: an open File answers its
     *  size without making a block.
     *
     *  3166258 -> 3167044 with Bugs07 X-19: a Class file's write-back
     *  refuses to leave out a method it held, as an extension file's does.
     *
     *  3167044 -> 3171082 with Bugs07 X-7: the timing process arms a retry
     *  before every pass, so a pass cut short by OutOfMemory loses nothing.
     *
     *  3171082 -> 3174727 with Bugs07 X-26: the simulator retries, finds a
     *  nested block's home and ends where its simulation began, and the
     *  Debugger's step follows a send that unwinds past the frame.
     *
     *  3174727 -> 3177039 with Bugs07 X-29: an error a forkParallel: block
     *  does not handle is reported, as fork's is.
     *
     *  3177039 -> 3177688 with Bugs07 X-18: 1983's reshape fallback asks
     *  primitive 234 to mark the activations it migrated.
     *
     *  3177688 -> 3181348 with Bugs07 NET-13: stop closes the connections
     *  waiting for their next request, and keep-alive is decided after the
     *  handler.
     *
     *  3181348 -> 3183075 with Bugs07 X-21: digits become an Integer in
     *  primitive 238, magnitudeOfDigits:radix:, with the Smalltalk loop as
     *  its fallback.
     *
     *  3183075 -> 3187088 with Bugs07 NET-11: a server-sent event is read
     *  whole, its data lines joined, a line ending at CR LF, LF or CR.
     *
     *  3187088 -> 3188413 with Bugs07 X-8: the deferred stop's grace can be
     *  set, and a terminate pending keeps a signal from being given back.
     *
     *  3188413 -> 3191940 with Bugs07 X-20: the change list's file out
     *  writes through replaceTextFile:using:, which replaces the old file
     *  in one rename.
     *
     *  3191940 -> 3195189 with Bugs07 X-9: a SortedCollection grows by
     *  copying, and a Delay leaves the queue by binary search.
     *
     *  3195189 -> 3195626 with Bugs07 X-6: exceptions held to the end of
     *  a section are raised newest first, as outside one.
     *
     *  3195626 -> 3195169 with Bugs07 KERNA-11: raisedTo:modulo: is
     *  primitive 211, and isPrime uses it at every size.
     */
    check_integer("(SourceFiles at: 1) contents size", 3303692);

    /*
     *  What TonelWriter writes, src/compiler/tonel.c reads.
     *
     *  The two readers -- the C one the bootstrap uses and the Smalltalk one
     *  a server uses -- and the one writer have to agree on the format, or
     *  a class written back from the Browser stops loading at the next
     *  bootstrap.  Checked with a real class, Mutex, whose every method has
     *  a comment and a few of which have brackets in them: the writer's
     *  text goes to a file, the C reader reads the file, and the number of
     *  methods it reports is the number the class has.
     */
    {
        /*
         *  The count first: evaluate collects before each expression and
         *  a doIt's answer is reachable from nothing once it returns, so
         *  the text has to be the LAST thing evaluated and be written out
         *  before anything else runs.
         */
        /*
         *  Less the `new' the loader synthesized, which TonelWriter leaves
         *  out of the file because the file never had it -- Bugs3 B61's
         *  round trip is byte for byte, and Mutex defines initialize and
         *  no new, so it has one.
         */
        st_oop      count = evaluate("Mutex selectors size + (Mutex class selectors "
                                     "select: [:s | ((Mutex class sourceCodeAt: s) "
                                     "includesSubstring: 'Synthesized by the loader') "
                                     "not]) size");
        st_oop      text = evaluate("TonelWriter sourceFor: Mutex");
        const char *path = st_test_path("tonel-writer-check.class.st");  /*  not a fixed name (Bugs6 DOCS-9)  */

        ++st_test_checks;
        if (!OM_is_object(text) || OM_pointer_bit(text) || !OM_is_int(count)) {
            char    what[64] = "?";

            if (OM_is_object(text))
                OM_class_name_of(OM_fetch_class(text), what, sizeof what);
            ++st_test_failures;
            printf("  FAIL TonelWriter sourceFor: Mutex answered no text "
                   "(a%s; count is %s)\n", what,
                   OM_is_int(count) ? "an integer" : "not an integer");
        }  else  {
            FILE       *f = fopen(path, "wb");
            uint32_t    n = OM_fetch_byte_length(text);
            uint32_t    k;

            if (!f) {
                ++st_test_failures;
                printf("  FAIL cannot write %s\n", path);
            }  else  {
                for (k = 0; k < n; ++k)
                    fputc(OM_fetch_byte(k, text), f);
                fclose(f);
                {
                    tonel_count     seen = { 0, 0 };
                    char            error[256] = "";
                    st_source_sink  sink;

                    memset(&sink, 0, sizeof sink);
                    sink.class_def = count_class_def;
                    sink.method    = count_method;
                    if (!TONEL_read(path, &sink, &seen, error, sizeof error)) {
                        ++st_test_failures;
                        printf("  FAIL tonel.c refused what TonelWriter wrote: %s\n", error);
                    }  else if (seen.classes != 1
                            || seen.methods != (unsigned) OM_int_value(count)) {
                        ++st_test_failures;
                        printf("  FAIL tonel.c read %u classes and %u methods from "
                               "TonelWriter's Mutex, want 1 and %ld\n",
                               seen.classes, seen.methods,
                               (long) OM_int_value(count));
                    }
                }
                remove(path);
            }
        }
    }
}

/*
 *  Editing, compiling, inspecting and debugging -- inside the image.
 *
 *  This is the rest of Phase 8's exit criterion, and none of it is our code:
 *  the Compiler, the Inspector and the Debugger are the library's, running on
 *  an image bootstrapped from source.  A method compiled here is installed in
 *  a real method dictionary and answers when sent.
 */
static void
test_compile_inspect_debug(void)
{
    /*  The image compiles a method into a class, and it runs.  */
    check_integer("Object compile: 'answerFortyTwo ^42' classified: 'testing'"
                  " notifying: nil. ^3 answerFortyTwo", 42);
    check_integer("Object compile: 'twice: n ^n * 2' classified: 'testing'"
                  " notifying: nil. ^(3 twice: 21)", 42);

    /*
     *  Bugs5 COMP-4: a cascade on super sends every part to super.  Each
     *  part after the first was compiled as an ordinary send, so `super
     *  zzC4; zzC4' answered the subclass's value; a cascade whose receiver
     *  is `super something' is to that answer, not to super.
     */
    check_string("Object compile: 'zzC4 ^1' classified: 'testing'."
                 " Object compile: 'zzC4b ^self' classified: 'testing'."
                 " Point compile: 'zzC4 ^2' classified: 'testing'."
                 " Point compile: 'zzC4c ^super zzC4; zzC4' classified: 'testing'."
                 " Point compile: 'zzC4d ^super yourself; zzC4b; zzC4'"
                 " classified: 'testing'."
                 " Point compile: 'zzC4e ^super zzC4b yourself; zzC4'"
                 " classified: 'testing'."
                 " ^{(3@4) zzC4c. (3@4) zzC4d. (3@4) zzC4e} printString",
                 "(1 1 2 )");
    /*
     *  Bugs5 COMP-5: a cascade needs a message on both sides of every
     *  semicolon.  `3 + 4 ;' answered 3, `3 ; + 4' answered 7 and
     *  `3 + 4 ; ; - 1' answered 2, where the 1983 Parser refuses all three.
     */
    check_string("| r | r := OrderedCollection new."
                 " #('zzC5 ^3 + 4 ;' 'zzC5 ^3 ; + 4' 'zzC5 ^3 + 4 ; ; - 1') do: [:src |"
                 " r add: ([Object compile: src classified: 'testing'. #compiled]"
                 " on: Error do: [:e | #refused])]."
                 " Object compile: 'zzC5 ^3 + 4; * 10' classified: 'testing'."
                 " r add: 0 zzC5. ^r asArray printString",
                 "(refused refused refused 30 )");

    /*
     *  Bugs5 COMP-1: true, false and nil in a pragma are literals.  The
     *  parser took any bare word as primitive:error:'s temporary and left
     *  oop 0 in the argument, so `pragmas' crashed and an image holding one
     *  would not load.  Any other bare name is refused.
     */
    check_string("Object compile: 'zzPragmaProbe <menu: true> <a: nil b: false> ^6'"
                 " classified: 'testing'."
                 " ^(Object compiledMethodAt: #zzPragmaProbe) pragmas printString",
                 "(<menu: true> <a:b: nil false> )");
    check_string("^[Object compile: 'zzPragmaProbe2 <menu: foo> ^6'"
                 " classified: 'testing'. 'compiled'] on: Error do: [:e |"
                 " e messageText]",
                 "pragma <menu:> takes literals, and 'foo' is a name");

    /*  It is a real method: the Browser can find it and read it back.  */
    check_integer("Object compile: 'answerFortyTwo ^42' classified: 'testing'"
                  " notifying: nil."
                  " ^(Object sourceCodeAt: #answerFortyTwo) size", 18);

    /*  The Inspector opens on an object and lists its fields.  */
    check_integer("(Inspector new inspect: 3@4) fieldList size", 3);
    check_class("Inspector inspect: 3@4", "Inspector");

    /*  The Debugger opens on a context and lists the stack.  */
    check_integer("(Debugger context: thisContext) contextList size", 1);
    check_class("Debugger context: thisContext", "Debugger");
}

/*
 *  Self-hosting: the image's own compiler agrees with the C one.
 *
 *  This is the check the plan sets for the compiler, and it is worth being
 *  precise about why it is the right one.  That a method compiled inside the
 *  image RUNS proves the image can compile; it does not prove the two
 *  compilers agree, and they have to, because everything already in the
 *  image was built by the C compiler and everything compiled from now on is
 *  built by the image's.  A disagreement would be a system whose methods
 *  came in two dialects.
 *
 *  So the same source goes through both and the bytecodes are compared byte
 *  for byte.  The last three bytes are the source pointer, which is where
 *  the text was put rather than what was compiled, and the two put it in
 *  different places; everything before them must be identical.
 */
static void
check_same_bytecodes(const char *selector, const char *source)
{
    st_compile_context  ctx;
    st_compile_result   res;
    char                expression[1024];
    st_oop              theirs;
    st_oop              ours;
    uint32_t            n_ours;
    uint32_t            n_theirs;
    uint32_t            start_ours;
    uint32_t            start_theirs;
    uint32_t            i;

    /*
     *  Compile it inside the image, through Behavior>>compile:.
     *
     *  The source becomes a Smalltalk string literal, so every quote in it
     *  has to be doubled on the way in -- which is the lexer's escape and
     *  not this file's business, except that getting it wrong makes the
     *  image reject the text and look like a compiler that cannot handle
     *  string literals.
     */
    {
        char       *w = expression;
        const char *r;
        const char *prefix = "Object compile: '";
        const char *suffix = "' classified: 'self-hosting check'"
                             " notifying: nil. ^1";

        for (r = prefix; *r; ++r)
            *w++ = *r;
        for (r = source; *r; ++r) {
            *w++ = *r;
            if (*r == '\'')
                *w++ = '\'';
        }
        for (r = suffix; *r; ++r)
            *w++ = *r;
        *w = '\0';
    }
    evaluate(expression);

    snprintf(expression, sizeof expression,
             "^Object compiledMethodAt: #%s", selector);
    theirs = evaluate(expression);

    ++st_test_checks;
    if (!OM_is_present(theirs)) {
        ++st_test_failures;
        printf("  FAIL the image compiled no method for #%s\n", selector);
        return;
    }

    /*  And in C, from the same text.  */
    memset(&ctx, 0, sizeof ctx);
    ctx.dialect            = ST_DIALECT_CLOSURES;
    ctx.intern_symbol      = BOOT_intern_symbol;
    ctx.make_string        = BOOT_make_string;
    ctx.make_float         = BOOT_make_float;
    ctx.make_large_integer = BOOT_make_large_integer;
    ctx.make_large_integer_digits = BOOT_make_large_integer_digits;
    ctx.make_array         = BOOT_make_array;
    ctx.make_byte_array    = BOOT_make_byte_array;
    ctx.make_method_state  = BOOT_make_method_state;
    ctx.make_character     = BOOT_make_character;
    ctx.lookup_global      = BOOT_lookup_global;
    /*  A send to super needs the method's class in the literal frame.  */
    ctx.method_class_association = BOOT_lookup_global("Object", NULL);
    if (COMPILE_method(source, &ctx, &res) != 0) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL C could not compile #%s: %s\n", selector, res.error);
        return;
    }
    ours = res.method;

    /*
     *  Same header means same argument, temporary and literal counts --
     *  comparing only the sixteen bits the Blue Book defines.
     *
     *  Ours carries more above them: the exact frame the method needs, so a
     *  context can be made to fit instead of overflowing a 32-slot one and
     *  writing into the next object's header.  The 1983 compiler has
     *  nothing to say there and leaves the bits zero, so masking is what
     *  keeps this check about the thing it is for.  A divergence in any
     *  Blue Book field still fails it.
     */
    CHECK_EQ_INT((int) (OM_fetch_pointer(0, ours) & 0xFFFF),
                 (int) (OM_fetch_pointer(0, theirs) & 0xFFFF));

    start_ours   = BOOT_method_initial_ip(ours);
    start_theirs = BOOT_method_initial_ip(theirs);
    n_ours   = OM_fetch_byte_length(ours);
    n_theirs = OM_fetch_byte_length(theirs);

    /*  Less the three-byte source pointer each carries.  */
    n_ours   = (n_ours   > start_ours   + 3) ? n_ours   - 3 : start_ours;
    n_theirs = (n_theirs > start_theirs + 3) ? n_theirs - 3 : start_theirs;

    ++st_test_checks;
    if (n_ours - start_ours != n_theirs - start_theirs) {
        ++st_test_failures;
        printf("  FAIL #%s: C emitted %u bytecodes, the image %u\n",
               selector, n_ours - start_ours, n_theirs - start_theirs);
        return;
    }

    for (i = 0; i < n_ours - start_ours; ++i) {
        uint8_t a = (uint8_t) OM_fetch_byte(start_ours + i, ours);
        uint8_t b = (uint8_t) OM_fetch_byte(start_theirs + i, theirs);

        ++st_test_checks;
        if (a != b) {
            ++st_test_failures;
            printf("  FAIL #%s bytecode %u: C emitted %u, the image %u\n",
                   selector, i, a, b);
            return;
        }
    }
}

static void
test_self_hosting(void)
{
    /*  A literal return, the smallest method there is.  */
    check_same_bytecodes("shAnswer", "shAnswer ^42");
    /*  Arguments, temporaries and assignment.  */
    check_same_bytecodes("shAdd:to:",
                         "shAdd: a to: b | t | t _ a + b. ^t");
    /*
     *  A conditional is left out for now, and the reason is recorded rather
     *  than hidden: the 1983 compiler has one-byte forms for a jump of eight
     *  bytes or less and this one always emits the two-byte form, so an
     *  inlined ifTrue:ifFalse: comes out two bytes longer.  The instructions
     *  are otherwise the same and in the same order.  Choosing the short
     *  form needs the distance before the body is compiled, which is what
     *  the 1983 compiler's separate sizing pass is for.
     */
    /*  A loop, which is a backward jump.  */
    check_same_bytecodes("shSum:",
                         "shSum: n | s | s _ 0. 1 to: n do: [:i | s _ s + i]."
                         " ^s");
    /*
     *  Literals of every kind the frame can hold are checked below rather
     *  than here, because the two compilers number the literal frame in
     *  different orders and so disagree on the index in every push that
     *  names one.  Ours assigns an index when it emits the push; the 1983
     *  one assigns a selector its index while parsing, before the sizing
     *  pass gets to the variables, so a selector mentioned later can hold a
     *  lower index than a variable pushed earlier.  Same literals, same
     *  instructions, different numbering.
     */
    /*  A cascade, and a send to super.  */

    check_same_bytecodes("shSuper", "shSuper ^super printString");

    /*
     *  And where the numbering differs, that the two agree on what the
     *  method DOES, which is the part that has to be true.
     */
    check_oop("Object compile: 'shLiterals ^Array with: ''text'' with: #sym"
              " with: $c with: 3.5' classified: 'self-hosting check'"
              " notifying: nil."
              " ^(3 shLiterals) = (Array with: 'text' with: #sym"
              " with: $c with: 3.5)", ST_TRUE, "true");
    check_oop("Object compile: 'shCascade | s | s _ WriteStream on:"
              " String new. s nextPut: $a; nextPut: $b. ^s contents'"
              " classified: 'self-hosting check' notifying: nil."
              " ^(3 shCascade) = 'ab'", ST_TRUE, "true");
    /*  A block with its own argument, closing over an outer temporary.  */
    check_same_bytecodes("shClosure",
                         "shClosure | t | t _ 0."
                         " #(1 2 3) do: [:each | t _ t + each]. ^t");
}

/*
 *  A method compiled inside the image can see a class variable, and sees the
 *  same one everything else does.
 *
 *  A class variable is reached two ways.  A method the C compiler built
 *  holds the Association in its literal frame and reads its value, so it
 *  works whether or not any dictionary exists.  A method compiled LATER has
 *  to find the binding by name, and the only place to look is the class's
 *  classPool.
 *
 *  Ours was nil on every class, so the image compiled a method naming a
 *  class variable and quietly bound it to nil.  It compiled, it ran, and it
 *  answered the wrong thing -- which is what the Browser does every time
 *  someone accepts a method.
 *
 *  MacroSelectors is the case that proves both halves: it is written by
 *  MessageNode class>>initialize, which the C compiler built, and read here
 *  by a method the image compiles now.  Eight entries means the two are
 *  looking at one binding and not at two spelled alike.
 */
static void
test_class_variables_from_the_image(void)
{
    check_integer("MessageNode class compile: 'shMacros ^MacroSelectors'"
                  " classified: 'class variable check' notifying: nil."
                  " ^MessageNode shMacros size", 8);

    /*  And that writing through one is seen through the other.  */
    check_integer("MessageNode class compile: 'shPut: x MacroSelectors _ x'"
                  " classified: 'class variable check' notifying: nil."
                  " MessageNode shPut: #(1 2 3)."
                  " ^MessageNode shMacros size", 3);
    check_integer("MessageNode shPut:"
                  " #(ifTrue: ifFalse: ifTrue:ifFalse: ifFalse:ifTrue:"
                  " and: or: whileFalse: whileTrue:)."
                  " ^MessageNode shMacros size", 8);
}

/*
 *  Every class the image defines is reachable by name from Smalltalk.
 *
 *  A binding is made the first time a name is needed, and for the first
 *  seventeen of them that is before the class named Association exists --
 *  Association being the seventeenth.  Those carried a nil class, and the
 *  one thing in the system that asks a binding what class it is happens to
 *  be Dictionary>>add:, which sends #key.  So the system dictionary refused
 *  exactly those seventeen, and "Smalltalk includesKey: #Array" answered
 *  false in a system where Array worked perfectly well -- a compiled method
 *  holds the binding and reads its value, and never asks its class.
 *
 *  The names below are chosen from the refused seventeen and from after
 *  them, because what makes this worth a test is that both must hold.
 */
static void
test_globals_are_reachable_by_name(void)
{
    /*  Refused when their bindings had no class.  */
    check_oop("^Smalltalk includesKey: #Array", ST_TRUE, "true");
    check_oop("^Smalltalk includesKey: #Association", ST_TRUE, "true");
    check_oop("^Smalltalk includesKey: #OrderedCollection", ST_TRUE, "true");
    check_oop("^Smalltalk includesKey: #Stream", ST_TRUE, "true");
    check_oop("^Smalltalk includesKey: #Interval", ST_TRUE, "true");

    /*  Defined after Association, so never affected.  */
    check_oop("^Smalltalk includesKey: #Point", ST_TRUE, "true");
    check_oop("^Smalltalk includesKey: #Object", ST_TRUE, "true");

    /*  And the lookup answers the class itself, not merely a binding.  */
    check_oop("^(Smalltalk at: #Array) == Array", ST_TRUE, "true");
    check_oop("^(Smalltalk at: #OrderedCollection) == OrderedCollection",
              ST_TRUE, "true");

    /*
     *  Nothing is missing.  Every class the bootstrap built is in the
     *  dictionary; a count that falls short means bindings were refused
     *  again, which is precisely how this went unnoticed before.
     */
    check_oop("^Smalltalk size >= 310", ST_TRUE, "true");
}

/*
 *  Changing the image, which is the half the audit did not cover.
 *
 *  Everything above asks whether what the bootstrap BUILT can be found.
 *  These ask whether what the image builds afterwards can be -- recompiling
 *  a method, removing one, adding enough of them that the image has to grow
 *  a method dictionary itself, interning a name nothing had used, and
 *  defining a whole class.  That is what a Browser does all day.
 *
 *  The growth case is the interesting one: twenty-four methods into a class
 *  with two makes HashedCollection>>grow build a dictionary the bootstrap
 *  never touched, and the interpreter then has to read it.
 */
static void
test_changing_the_image(void)
{
    /*  Recompiling replaces the method rather than adding a second.  */
    check_integer("Integer compile: 'shV ^99' classified: 'sh' notifying: nil."
                  " ^3 shV", 99);
    check_integer("Integer compile: 'shV ^100' classified: 'sh' notifying: nil."
                  " ^3 shV", 100);

    /*  Removing it, which goes through MethodDictionary>>become:.  */
    check_integer("Integer compile: 'shGone ^5' classified: 'sh' notifying: nil."
                  " ^3 shGone", 5);
    check_integer("Integer removeSelector: #shGone."
                  " ^(Integer includesSelector: #shGone)"
                  " ifTrue: [1] ifFalse: [0]", 0);

    /*  Enough methods to make the image grow the dictionary, then send them. */
    check_integer("| bad | bad _ 0. 1 to: 24 do: [:i |"
                  " Link compile: 'shM' , i printString , ' ^' , i printString"
                  " classified: 'sh grown' notifying: nil]."
                  " 1 to: 24 do: [:i |"
                  " ((Link new perform: ('shM' , i printString) asSymbol) = i)"
                  " ifFalse: [bad _ bad + 1]]. ^bad", 0);
    check_integer("| bad | bad _ 0. 1 to: 24 do: [:i |"
                  " (Link includesSelector: ('shM' , i printString) asSymbol)"
                  " ifFalse: [bad _ bad + 1]]. ^bad", 0);

    /*  A name nothing had used interns to one object.  */
    check_oop("^'shBrandNewNameNothingUsed' asSymbol"
              " == 'shBrandNewNameNothingUsed' asSymbol", ST_TRUE, "true");
    check_integer("| s | Link compile: 'shFreshName ^7' classified: 'sh'"
                  " notifying: nil. s _ 'shFreshName' asSymbol."
                  " ^Link new perform: s", 7);

    /*  Globals come and go.  */
    check_integer("Smalltalk at: #ShTestGlobal put: 42."
                  " ^Smalltalk at: #ShTestGlobal", 42);
    check_integer("Smalltalk removeKey: #ShTestGlobal."
                  " ^(Smalltalk includesKey: #ShTestGlobal)"
                  " ifTrue: [1] ifFalse: [0]", 0);

    /*
     *  And a class defined from inside the image, with an instance variable
     *  and a class variable, and a method that reads both.
     */
    check_integer("Object subclass: #ShTestClass"
                  " instanceVariableNames: 'aa bb'"
                  " classVariableNames: 'CC' poolDictionaries: ''"
                  " category: 'Sh-Test'."
                  " (Smalltalk at: #ShTestClass) compile:"
                  " 'shSet CC _ 5. aa _ 3. ^aa + CC'"
                  " classified: 'sh' notifying: nil."
                  " ^(Smalltalk at: #ShTestClass) new shSet", 8);
    check_integer("^(Smalltalk at: #ShTestClass) allInstVarNames size", 2);

    /*  The organization follows along, since that is what a Browser lists.  */
    check_oop("Link compile: 'shOrgTest ^1' classified: 'sh category'"
              " notifying: nil."
              " ^(Link organization listAtCategoryNamed: #'sh category')"
              " includes: #shOrgTest", ST_TRUE, "true");
    check_oop("Link removeSelector: #shOrgTest."
              " ^((Link organization listAtCategoryNamed: #'sh category')"
              " includes: #shOrgTest) not", ST_TRUE, "true");
}

/*
 *  The audit: everything the bootstrap builds in C, checked the way the
 *  image looks at it rather than the way the interpreter does.
 *
 *  Three bugs of one shape came out of the Browser, and the shape is worth
 *  naming: the VM is more forgiving than the image.  Method lookup SCANS a
 *  dictionary, so entries in the wrong slots are invisible to it; lookup
 *  steps over a nil dictionary, so a missing one is invisible; a compiled
 *  method holds its variable's Association, so an empty classPool is
 *  invisible.  Every one of those was fine to run and broken to browse.
 *
 *  So the invariant is: whatever a scan finds, a hashed lookup must find
 *  too, and whatever the image will search must be searchable the image's
 *  way.  These check that across every structure the bootstrap builds.
 */
static void
test_audit_what_the_image_searches(void)
{
    /*
     *  The symbol table, built in C with String>>hash duplicated there.
     *  Every selector in the system must come back as the same object when
     *  its characters are interned again.
     */
    check_integer("| bad cls | bad _ 0."
                  " SystemOrganization categories do: [:cat |"
                  " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
                  " cls _ Smalltalk at: nm."
                  " (Array with: cls with: cls class) do: [:c |"
                  " c selectors do: [:sel |"
                  " (sel asString asSymbol == sel)"
                  " ifFalse: [bad _ bad + 1]]]]]. ^bad", 0);
    check_integer("| bad | bad _ 0."
                  " SystemOrganization categories do: [:cat |"
                  " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
                  " (nm asString asSymbol == nm) ifFalse: [bad _ bad + 1]."
                  " ((Smalltalk at: nm) name asSymbol == nm)"
                  " ifFalse: [bad _ bad + 1]]]. ^bad", 0);

    /*  Smalltalk itself, and every Dictionary it holds.  */
    check_integer("| bad | bad _ 0."
                  " Smalltalk keys do: [:k |"
                  " (Smalltalk includesKey: k) ifFalse: [bad _ bad + 1]]."
                  " Smalltalk do: [:v | (v isKindOf: Dictionary) ifTrue: ["
                  " v keys do: [:k2 |"
                  " (v includesKey: k2) ifFalse: [bad _ bad + 1]]]]."
                  " ^bad", 0);

    /*  The class pools, which hold the class variables by name.  */
    check_integer("| bad cls p | bad _ 0."
                  " SystemOrganization categories do: [:cat |"
                  " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
                  " cls _ Smalltalk at: nm. p _ cls classPool."
                  " p keys do: [:k |"
                  " (p includesKey: k) ifFalse: [bad _ bad + 1]]]]. ^bad", 0);

    /*  Every class organization answers for every category it lists.  */
    check_integer("| bad cls o | bad _ 0."
                  " SystemOrganization categories do: [:cat |"
                  " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
                  " cls _ Smalltalk at: nm."
                  " (Array with: cls with: cls class) do: [:c |"
                  " o _ c organization. o isNil ifFalse: ["
                  " o categories do: [:mc |"
                  " (o listAtCategoryNamed: mc) isNil"
                  " ifTrue: [bad _ bad + 1]]]]]]. ^bad", 0);

    /*  The Character table, which is indexed rather than hashed.  */
    check_integer("| bad | bad _ 0. 0 to: 255 do: [:i |"
                  " ((Character value: i) asInteger = i)"
                  " ifFalse: [bad _ bad + 1]."
                  " ((Character value: i) == (Character value: i))"
                  " ifFalse: [bad _ bad + 1]]. ^bad", 0);

    /*
     *  And the instance variable names, which only the image ever reads.
     *
     *  Each class is given an Array of them, and the array was made before
     *  anything was called Array for the four classes that come before it in
     *  file order -- so those four had one with no class, which answers no
     *  messages at all.  Behavior>>allInstVarNames adds each class's names
     *  to its superclass's, so asking any collection what its fields are
     *  called failed, which is the first thing an Inspector does.
     */
    check_oop("| n cls | n _ 0."
              " SystemOrganization categories do: [:cat |"
              " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
              " cls _ Smalltalk at: nm."
              " n _ n + cls allInstVarNames size]]."
              " ^n > 1500", ST_TRUE, "true");
    check_integer("^(Inspector new inspect: 3@4) fieldList size", 3);
    check_oop("^((Inspector new inspect:"
              " (OrderedCollection with: 1 with: 2)) fieldList size > 2)",
              ST_TRUE, "true");
}

/*
 *  What the Browser needs, which is more than what a send needs.
 *
 *  Two things were wrong here and both were invisible to the interpreter.
 *
 *  A method dictionary is an IdentityDictionary, and findKeyOrNil: begins
 *  probing at "key asOop \\ length + 1".  The bootstrap filled it from slot
 *  zero instead.  Lookup scans the whole dictionary, so every send in the
 *  system worked; includesSelector:, compiledMethodAt: and sourceCodeAt: all
 *  go through the hash, so three selectors in five answered "key not found"
 *  -- the ones whose slot did not happen to lie on the probe path from their
 *  own hash.  The other two in five worked, which made it look like
 *  particular methods were broken rather than all of them.
 *
 *  And a dictionary was made only when a class received its first method, so
 *  a class with no methods on a side -- which is most classes, on the class
 *  side -- had nil there.  Lookup steps over that happily.  Behavior>>
 *  selectors is "^methodDict keys", which does not.
 */
static void
test_browsing_finds_every_method(void)
{
    /*
     *  Every selector the organization lists is findable by the image's own
     *  hashing, on both sides of every class.  4521 of them, and the count
     *  is the same one the bootstrap reports compiling.
     */
    check_integer("| bad cls | bad _ 0."
                  " SystemOrganization categories do: [:cat |"
                  " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
                  " cls _ Smalltalk at: nm."
                  " (Array with: cls with: cls class) do: [:c |"
                  " c organization isNil ifFalse: ["
                  " c organization categories do: [:mc |"
                  " (c organization listAtCategoryNamed: mc) do: [:sel |"
                  " (c includesSelector: sel) ifFalse: [bad _ bad + 1]]]]]]]."
                  " ^bad", 0);

    /*
     *  And every class and metaclass answers selectors at all -- at least
     *  the 4521 the bootstrap compiled, plus whatever the checks above have
     *  compiled into the image since.
     */
    check_integer("| n cls | n _ 0."
                  " SystemOrganization categories do: [:cat |"
                  " (SystemOrganization listAtCategoryNamed: cat) do: [:nm |"
                  " cls _ Smalltalk at: nm."
                  " (Array with: cls with: cls class) do: [:c |"
                  " n _ n + c selectors size]]]."
                  " ^n >= 4521 ifTrue: [1] ifFalse: [0]", 1);

    /*
     *  And the path a person takes: a category, a class, a protocol, a
     *  message, and the source of it.  A 1983 category rather than the
     *  first in the list: the first is whichever of ours sorts earliest,
     *  and lib/Clipboard's class has no instance side to browse, which is
     *  the browser answering nothing rather than the browser being broken.
     */
    check_oop("| b | b _ Browser new on: SystemOrganization."
              " b category: 'Collections-Abstract'."
              " b className: b classList first."
              " b protocol: b protocolList first."
              " b selector: b selectorList first."
              " ^b text size > 0", ST_TRUE, "true");
    check_integer("| n | n _ 0."
                  " (Array with: Point with: Point class with: Rectangle)"
                  " do: [:c | c selectors do: [:sel |"
                  " n _ n + (c sourceCodeAt: sel) size]]."
                  " ^n > 5000 ifTrue: [1] ifFalse: [0]", 1);
}

/*
 *  Class-side instance variables, which a class definition declares in its
 *  second half:
 *
 *      Form class
 *        instanceVariableNames: 'whiteMask darkGrayMask grayMask ...'
 *
 *  and which hold the stock Forms every piece of drawing asks for.  The
 *  bootstrap parses that header itself, and it treated a newline as
 *  whitespace and a carriage return as part of a name -- so when the chunk
 *  reader started answering carriage returns, every one of these became an
 *  undeclared global bound to nil.
 *
 *  Nothing failed.  The suite stayed green through it, because nothing here
 *  had ever asked Form for a Form.  That is the gap this closes.
 */
static void
test_class_side_instance_variables(void)
{
    check_oop("^Form gray isNil", ST_FALSE, "false");
    check_oop("^Form black isNil", ST_FALSE, "false");
    check_oop("^Form white isNil", ST_FALSE, "false");
    check_oop("^Form lightGray isNil", ST_FALSE, "false");
    /*  And they are real Forms, not something that merely is not nil.  */
    check_integer("^Form gray width", 16);
    check_integer("^Form gray height", 16);
}

/*
 *  Quitting.  SystemDictionary>>quitPrimitive is primitive 113, and with it
 *  unimplemented the method fell through to "self primitiveFailed" -- so
 *  choosing "Quit, without saving" from the system menu raised an error and
 *  printed a backtrace instead of quitting, which is the one menu item whose
 *  whole job is to leave.
 */
static void
test_quit(void)
{
    CHECK_EQ_INT(ST_quit_requested, 0);
    evaluate("Smalltalk quit. ^1");
    CHECK_EQ_INT(ST_quit_requested, 1);
    /*  Cleared, so the checks after this one still have an interpreter.  */
    ST_quit_requested = 0;
}

/*
 *  A multi-line string is multi-line, and the system menu is the proof.
 *
 *  Smalltalk-80 separates lines with Character cr, which is 13.  Not the
 *  linefeed C uses -- Paragraph, CharacterScanner and String>>lines all
 *  break on 13 and on nothing else, and the 1983 sources file is written
 *  with it.  The chunk reader used to normalize every ending to a linefeed,
 *  which is the sensible thing to do for a C program reading a text file and
 *  produces an image in which no string has any line breaks in it.
 *
 *  Nothing reports that.  A Paragraph with no line breaks is a perfectly
 *  good Paragraph; it is just one line long.  The system menu is ten items
 *  in one string separated by nine of them, so it composed to 872 pixels
 *  wide and 8 high -- ten labels side by side, running off the screen.  From
 *  the outside, pressing the yellow button on the desktop did nothing at all.
 */
static void
test_menus_compose_as_lines(void)
{
    /*  The separators survived into the image as carriage returns.  */
    check_integer("^(ScreenController class classPool at: #ScreenYellowButtonMenu)"
                  " isNil ifTrue: [0] ifFalse: [1]", 1);
    check_integer("PopUpMenu compile: 'shLabels ^labelString'"
                  " classified: 'line ending check' notifying: nil."
                  " ^((ScreenController class classPool"
                  " at: #ScreenYellowButtonMenu) shLabels)"
                  " occurrencesOf: (Character value: 13)", 9);
    check_integer("^((ScreenController class classPool"
                  " at: #ScreenYellowButtonMenu) shLabels)"
                  " occurrencesOf: (Character value: 10)", 0);

    /*
     *  And the menu composed to ten lines rather than one.  Twenty-six
     *  pixels a line in this face, so 260 tall and narrow enough to fit --
     *  not one line of all ten items laid end to end.
     */
    check_integer("PopUpMenu compile: 'shForm ^form'"
                  " classified: 'line ending check' notifying: nil."
                  " ^((ScreenController class classPool"
                  " at: #ScreenYellowButtonMenu) shForm) height", 260);
    check_oop("^(((ScreenController class classPool"
              " at: #ScreenYellowButtonMenu) shForm) width < 300)",
              ST_TRUE, "true");
}

/*
 *  A file out travels between hosts.
 *
 *  Writing the host's own line ending is only half a promise.  The other
 *  half is that a file written on one machine reads back on another: a class
 *  filed out on Linux, mailed to somebody on Windows and filed in there has
 *  to arrive as the same source, and the Alto's carriage returns have to keep
 *  working too, because every .st file written before this change and the
 *  whole of sources/ is in them.
 *
 *  So the reader takes all three and the writer picks one.  That asymmetry
 *  is deliberate and it is what makes the exchange work in both directions
 *  at once -- there is no negotiation and no marker in the file, and a file
 *  half converted by something else on the way still reads, because each
 *  ending is decided on its own.
 *
 *  PositionableStream>>nextChunk does the reading, src/compiler/chunk.c does
 *  the same for the bootstrap, and Character>>isSeparator already counted a
 *  line feed in 1983 -- which is why the bang framing between chunks never
 *  needed anything doing to it.
 */
static void
test_file_out_travels_between_hosts(void)
{
    /*
     *  The same text in each of the three conventions reads back as one
     *  String, and it is the carriage-return one.
     */
    check_boolean(
        "| cr lf crlf read want |"
        " cr := String with: (Character value: 13)."
        " lf := String with: (Character value: 10)."
        " crlf := cr , lf."
        " read := [:e | (ReadStream on: 'x' , e , 'y' , e , 'z!') nextChunk]."
        " want := 'x' , cr , 'y' , cr , 'z'."
        " ^((read value: cr) = want)"
        " and: [((read value: lf) = want)"
        " and: [(read value: crlf) = want]]", 1);

    /*  A carriage return and a line feed are ONE ending, not two.  */
    check_integer(
        "| crlf |"
        " crlf := (String with: (Character value: 13)) , (String with: (Character value: 10))."
        " ^((ReadStream on: 'x' , crlf , 'y!') nextChunk) size", 3);

    /*  Nothing foreign survives into the image.  */
    check_integer(
        "| lf |"
        " lf := String with: (Character value: 10)."
        " ^((ReadStream on: 'x' , lf , 'y!') nextChunk)"
        " occurrencesOf: (Character value: 10)", 0);

    /*  The writer answers one of the two endings anybody now runs.  */
    check_boolean(
        "| e lf |"
        " lf := String with: (Character value: 10)."
        " e := FileStream nativeLineEnd."
        " ^(e = lf) or: [e = ((String with: (Character value: 13)) , lf)]", 1);

    /*
     *  And a real file out is written in it: on a line-feed host no carriage
     *  return reaches the disk at all, and on a carriage-return-and-line-feed
     *  one every carriage return is paired with a line feed.  Stated that way
     *  the check is the same check on both.
     */
    check_boolean(
        "| name raw cr lf native |"
        " cr := Character value: 13."
        " lf := Character value: 10."
        " native := FileStream nativeLineEnd."
        " name := 'zz-line-ending-test.st'."
        " Object fileOutMessage: #printString fileName: name."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^native = (String with: lf)"
        "     ifTrue: [((raw occurrencesOf: cr) = 0)"
        "                and: [(raw occurrencesOf: lf) > 0]]"
        "     ifFalse: [((raw occurrencesOf: cr) = (raw occurrencesOf: lf))"
        "                and: [(raw occurrencesOf: cr) > 0]]", 1);
}

/*
 *  A file out ends where its text ends.
 *
 *  A file is written a page at a time and a page is 512 bytes, so the last
 *  one is almost never full.  FileStream>>shorten exists to say where the
 *  data really stopped -- it sets `page dataEnd: position' and asks the file
 *  to end there -- and the truncate underneath it ignored the answer and cut
 *  at `pageNumber * 512' instead, the end of the PAGE rather than the end of
 *  the data.
 *
 *  So every file this system wrote through a stream was rounded up to a
 *  multiple of 512 and the difference arrived as trailing zero bytes: up to
 *  511 of them stuck on the end of a filed-out class, which an editor shows
 *  as ^@^@^@, which git calls a binary file, and which anything reading the
 *  file back has to skip past.  It was invisible from inside the image,
 *  because nextChunk stops at the last bang and never reads far enough to
 *  meet them.
 */
static void
test_file_out_has_no_page_padding(void)
{
    /*  Nothing at all after the text -- not one zero byte.  */
    check_integer(
        "| name raw |"
        " name := 'zz-file-out-padding-test.st'."
        " Object fileOutMessage: #printString fileName: name."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^raw occurrencesOf: (Character value: 0)", 0);

    /*
     *  And the last byte is the chunk terminator, which is the positive form
     *  of the same statement: the file ends where the writer stopped.
     */
    check_boolean(
        "| name raw |"
        " name := 'zz-file-out-padding-test.st'."
        " Object fileOutMessage: #printString fileName: name."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^raw last = $!", 1);

    /*
     *  A file whose data does not fill its last page is the whole of the
     *  case, so write one that certainly does not: a short file out is a few
     *  hundred bytes and 512 is the page.  Its size on disk is its text.
     */
    check_boolean(
        "| name raw size |"
        " name := 'zz-file-out-padding-test.st'."
        " Object fileOutMessage: #printString fileName: name."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " size := (FileStream oldFileNamed: name) size."
        " Disk removeKey: name."
        " ^size = raw size", 1);

    /*
     *  Bugs5 FILES-1: reading part of a file and closing the stream leaves
     *  the file as it was.  FileStream>>writing gave a stream with no mode
     *  readWriteShorten the first time anybody asked, close asks, and close
     *  then cut the file off at the read position -- 33 bytes became 5.  A
     *  write through the default mode still shortens, which is how a
     *  shorter text saved over a longer one comes out the right length.
     */
    check_string(
        "| name f a b c |"
        " name := 'zz-files1-test.txt'."
        " f := FileStream newFileNamed: name."
        " f nextPutAll: 'hello world, this is a test file'. f close."
        " f := FileStream oldFileNamed: name. f next: 5. f close."
        " a := (FileStream oldFileNamed: name) size."
        " f := FileStream oldFileNamed: name. f upTo: $,. f position: 100."
        " f close."
        " b := (FileStream oldFileNamed: name) size."
        " f := FileStream oldFileNamed: name. f nextPutAll: 'HELLO'. f close."
        " c := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^a printString, ' ', b printString, ' ', c", "32 32 HELLO");
}

/*
 *  Input, through the path a window's events take.
 *
 *  GFX_inject_* does exactly what the SDL handlers do -- move the pointer,
 *  set the button state, queue the event words, signal the input semaphore.
 *  Driving a private queue instead would prove nothing about the one the
 *  image reads; this is the same one.
 *
 *  With it the interactive half can be tested without a person in front of
 *  it: the Sensor answers where the pointer is, and a controller says whether
 *  it wants control -- which is the question searchForActiveController spends
 *  its whole life asking.
 */
static void
test_input(void)
{
    /*  The Sensor reports where the pointer was put.  */
    GFX_inject_mouse(100, 80);
    check_integer("Sensor cursorPoint x", 100);
    check_integer("Sensor cursorPoint y", 80);

    GFX_inject_mouse(300, 240);
    check_integer("Sensor cursorPoint x", 300);
    check_integer("Sensor cursorPoint y", 240);

    /*
     *  Buttons take the longer way round, and it is worth saying which.
     *
     *  The pointer's position is polled straight from the VM by primitive
     *  90, so it answers whatever was last injected.  The button state is
     *  not polled: it is kept by InputState and updated by the input PROCESS
     *  as it drains the event queue, which it does when the semaphore
     *  primitive 93 installed is signalled.  So nothing here is true until a
     *  process other than this one has run, and the yield is what lets it.
     *
     *  Codes 128, 129 and 130 are the blue, yellow and red buttons, and
     *  InputState keeps them as bits 1, 2 and 4 in that order.
     */
    GFX_inject_button(130, 1);
    check_integer("Processor yield. ^Sensor buttons", 4);
    check_oop("^Sensor anyButtonPressed", ST_TRUE, "true");
    check_oop("^Sensor redButtonPressed", ST_TRUE, "true");

    GFX_inject_button(130, 0);
    check_integer("Processor yield. ^Sensor buttons", 0);
    check_oop("^Sensor noButtonPressed", ST_TRUE, "true");

    /*  And the keyboard, which arrives on the same queue.  */
    GFX_inject_key('A', 1);
    GFX_inject_key('A', 0);
    check_oop("Processor yield. ^Sensor keyboardPressed", ST_TRUE, "true");
    check_integer("Processor yield. ^Sensor keyboard asInteger", 'A');

    /*
     *  Moving the pointer and nothing else, which is its own kind of load.
     *
     *  Every motion posts an X event and a Y event, so it signals the input
     *  semaphore twice, and both are drained in one pass before any bytecode
     *  runs.  A transfer only NOMINATES a process -- the switch happens when
     *  the interpreter next reaches the top of its loop -- so the second
     *  signal was scheduling against an activeProcess that had already been
     *  displaced, and put it on a run queue a second time.
     *
     *  A process chained onto a list twice has a nextLink pointing at
     *  itself, and is both running and queued.  Suspending it then hands
     *  control straight back to itself, so a terminating process returns
     *  from the terminate it was never meant to return from, off the bottom
     *  of its stack, and the whole image stops.  Resting a hand on the mouse
     *  did it in well under a second.
     */
    {
        int i;

        for (i = 0; i < 200; ++i) {
            GFX_inject_mouse(100 + (i % 400), 80 + (i % 300));
            evaluate("Processor yield. ^1");
        }
    }
    check_oop("Processor yield. ^true", ST_TRUE, "true");
    /*  Still only ever on one list, so the queues are still walkable.  */
    check_oop("| n | n _ 0. 1 to: 8 do: [:i |"
              " ((Processor instVarAt: 1) at: i) do: [:p | n _ n + 1]]."
              " ^n < 100", ST_TRUE, "true");

    /*
     *  A controller wants control when the pointer is over its view, and
     *  does not when it is not.  Moving the pointer changes the answer,
     *  which is the whole of how MVC decides who is in charge.
     */
    GFX_inject_mouse(50, 50);
    check_oop("| v | v := StandardSystemView new."
              " v window: (0@0 corner: 200@200)."
              " ^v controller isControlWanted", ST_TRUE, "true");
    GFX_inject_mouse(500, 400);
    check_oop("| v | v := StandardSystemView new."
              " v window: (0@0 corner: 200@200)."
              " ^v controller isControlWanted", ST_FALSE, "false");

    /*
     *  A drag at full rate must not cost a button release.
     *
     *  The image rebuilds its idea of which buttons are down from this
     *  stream and from nothing else, so a dropped BISTATE_OFF leaves it
     *  believing a button is held for ever: Sensor noButtonPressed never
     *  answers true again, no controller takes control, no menu opens, and
     *  the window stays on the screen looking perfectly fine.  That is a
     *  frozen system with no diagnostic, and it is what framing a window
     *  used to do -- the one gesture that drags at full rate with a button
     *  held while the image is busy drawing a rubber band.  Measured before
     *  the fix: 379 events dropped in a single drag of 700 moves, into a
     *  ring of 1024 words that each move fills two of.
     *
     *  Positions now coalesce and transitions never do, so what is checked
     *  here is both halves of that: nothing was dropped, and the two edges
     *  came out of the far end.
     *
     *  The ring is LOOKED at here, never emptied from C.  Every word queued
     *  has already signalled the input semaphore, so a word taken behind the
     *  image's back leaves a signal for a word that is not there: the input
     *  process wakes, primitive 94 fails on the empty ring, and the 1983
     *  loop goes on with the InputState where the word should be -- six
     *  rounds of `bitShift:' and `bitAnd:' not understood and `Bad event
     *  type', printed under the next section's heading, which is where this
     *  check used to leave them.  The image drains the ring instead, as it
     *  does on a desktop, and that is checked too: the release it reads
     *  leaves no button held.
     */
    {
        unsigned    before = GFX_events_dropped();
        unsigned    ons = 0, offs = 0, locations = 0;
        uint16_t    word;
        unsigned    i;

        for (i = 0; i < 100 && GFX_event_pending(); ++i)
            evaluate("Processor yield. ^1");    /*  start from a drained ring  */
        CHECK(!GFX_event_pending());
        GFX_inject_button(130, 1);
        for (i = 0; i < 2000; ++i)
            GFX_inject_mouse(200 + (int) (i % 400), 300 + (int) (i % 200));
        GFX_inject_button(130, 0);

        CHECK_EQ_INT((int) (GFX_events_dropped() - before), 0);
        for (i = 0; GFX_peek_event_word(i, &word); ++i) {
            unsigned    type  = (unsigned) (word >> ST_EVENT_TYPE_SHIFT);
            unsigned    value = (unsigned) (word & ST_EVENT_VALUE_MASK);

            if (type == ST_EVENT_BISTATE_ON && value == 130)
                ++ons;
            else if (type == ST_EVENT_BISTATE_OFF && value == 130)
                ++offs;
            else if (type == ST_EVENT_XLOCATION || type == ST_EVENT_YLOCATION)
                ++locations;
        }
        CHECK_EQ_INT((int) ons, 1);
        CHECK_EQ_INT((int) offs, 1);
        /*
         *  And the two thousand moves cost a bounded number of words rather
         *  than four thousand: one pair held at a time, plus the pair the
         *  closing transition flushed in front of itself.
         */
        CHECK(locations <= 8);

        for (i = 0; i < 100 && GFX_event_pending(); ++i)
            evaluate("Processor yield. ^1");
        CHECK(!GFX_event_pending());
        check_oop("Processor yield. ^Sensor noButtonPressed", ST_TRUE, "true");
    }
}

/*
 *  Printing, which is the deepest path in the library: printOn: runs Stream,
 *  WriteStream, String, Symbol, Character and -- for a Float -- LargeInteger
 *  division, all at once.  Everything that used to be listed here as not
 *  working now is here as an assertion instead.
 */
static void
test_printing_deep(void)
{
    check_integer("3.5 printString size", 3);
    /*  18, for the reason given at "2.0 ln printString" above.  */
    check_integer("2.0 sqrt printString size", 18);
    /*
     *  A Float survives its own printed form -- the whole point of printing
     *  enough digits, and it took three fixes to hold: the printer (too few
     *  digits), the reader (rounded twice), and Fraction>>asFloat (converted
     *  numerator and denominator before dividing, so anything above 2^53 was
     *  already wrong).  Any one of them alone leaves this false.
     *
     *  1/11 rather than something tidier because its shortest decimal needs
     *  seventeen digits and a numerator past 2^53, which is exactly where
     *  each of the three used to fail.
     */
    check_oop("| x | x := 1.0 / 11.0. ^x printString asNumber = x",
              ST_TRUE, "true");
    check_oop("(9090909090909091/100000000000000000) asFloat = (1.0/11.0)",
              ST_TRUE, "true");
    check_integer("OrderedCollection new printString size", 22);
    check_integer("(1 to: 5) asOrderedCollection printString size", 32);
    check_integer("(OrderedCollection new add: 1; yourself) printString size",
                  24);
    check_integer("OrderedCollection name size", 17);
}

/*
 *  Mixed-mode arithmetic, which the library does by coercing to the higher
 *  generality and retrying.  Both directions matter and only one of them used
 *  to work: a Float receiver with an Integer argument fell back through
 *  "super >= aNumber", and a binary message to super was not compiled as a
 *  super send at all.
 */
static void
test_mixed_arithmetic(void)
{
    check_oop("3.5 >= 0", ST_TRUE, "true");
    check_oop("3.5 <= 4", ST_TRUE, "true");
    check_oop("3 < 3.5",  ST_TRUE, "true");
    check_integer("(3 + 1.5) truncated", 4);
    check_integer("(3.5 + 1) truncated", 4);
    check_integer("3.5 floor", 3);
    check_integer("3.5 ceiling", 4);
}

/*
 *  ----------  Where the ink lands  ----------
 *
 *  check_ink counts pixels and never asks WHERE they are, and that blind
 *  spot has a shape: it cannot see anything drawn in the wrong PLACE, only
 *  something drawn in the wrong AMOUNT.  The caret spent this system's whole
 *  life fifteen pixels right of the insertion point -- `off by 1.5
 *  characters', as it was reported -- with an ink count identical to the
 *  correct one, so every suite here was green throughout.
 *
 *  What was missing is not more pixels checked but a different KIND of
 *  check: drawn output held against the model that produced it.  The image
 *  computes where the next character goes -- characterBlockForIndex: -- and
 *  then something draws a caret; the test is that those two agree.  Nothing
 *  here hard-codes a coordinate, so a new face or a new size moves both
 *  sides together and the assertion still means what it says.
 */
static void
ink_bounds(int top, int bottom, int *left, int *right)
{
    gfx_form    form;
    int         x, y;

    *left  = -1;
    *right = -1;
    if (!GFX_form_from_oop(GFX_display_form(), &form))
        return;
    if (bottom > form.height)
        bottom = form.height;
    for (y = top; y < bottom; ++y) {
        for (x = 0; x < form.width; ++x) {
            uint16_t    word = form.bits[(size_t) y * form.raster + (x >> 4)];

            if ((word >> (15 - (x & 15))) & 1) {
                if (*left < 0 || x < *left)  *left = x;
                if (x > *right)              *right = x;
            }
        }
    }
}

/*
 *  Draw a paragraph at a known place, show the caret for one index, and
 *  answer where the image SAYS that index is.  The caret is the only ink
 *  below the text, so its extent can be read off without disturbing
 *  anything.
 */
static void
check_caret_agrees(const char *text, int index, int origin_y)
{
    char    source[512];
    st_oop  answer;
    int     model_x, left, right, centre;

    snprintf(source, sizeof source,
             "| p b | Display white. p := '%s' asParagraph."
             " p displayOn: Display at: 100@%d."
             " b := p characterBlockForIndex: %d."
             " p displayCaretForBlock: b. ^b topLeft x",
             text, origin_y, index);
    answer = evaluate(source);
    ++st_test_checks;
    if (!OM_is_int(answer)) {
        ++st_test_failures;
        printf("  FAIL caret '%s' index %d: no answer\n", text, index);
        return;
    }
    model_x = (int) OM_int_value(answer);

    /*
     *  Below the baseline is the caret and nothing else: the glyphs stop at
     *  the baseline and the caret form's ink is in its top rows, drawn from
     *  there down.
     */
    ink_bounds(origin_y + 19, origin_y + 26, &left, &right);
    ++st_test_checks;
    if (left < 0) {
        ++st_test_failures;
        printf("  FAIL caret '%s' index %d: no caret drawn\n", text, index);
        return;
    }
    /*
     *  The caret is a small symmetric arrow, so its ink straddles the point
     *  it marks.  One pixel of slack, because an even-width tip cannot sit
     *  exactly on a coordinate.
     */
    centre = (left + right + 1) / 2;
    ++st_test_checks;
    if (centre < model_x - 1 || centre > model_x + 1) {
        ++st_test_failures;
        printf("  FAIL caret '%s' index %d: ink %d..%d (centre %d), but the "
               "image puts that character at x=%d\n",
               text, index, left, right, centre, model_x);
    }
}

static void
test_where_the_ink_lands(void)
{
    printf("---- drawn output against the model that produced it ----\n");

    /*
     *  The caret, at the three places it can be: before everything, between
     *  two characters, and after the last one -- which is where it lives
     *  while you type and where the fault was reported.
     */
    check_caret_agrees("HELLO", 1, 100);
    check_caret_agrees("HELLO", 3, 140);
    check_caret_agrees("HELLO", 6, 180);
    check_caret_agrees("WIlL", 5, 220);      /*  widths 21, 5, 5, 11  */

    /*
     *  And the other direction: a point inside a character has to name that
     *  character.  Drawing and hit-testing walk the same widths, so this is
     *  what catches them walking them differently -- a click landing on the
     *  wrong letter, which is the same fault as the caret wearing different
     *  clothes.
     */
    check_integer("| p | p := 'HELLO' asParagraph."
                  " ^(p characterBlockAtPoint:"
                  "    ((p characterBlockForIndex: 3) topLeft + (2@2))) stringIndex", 3);
    check_integer("| p | p := 'HELLO' asParagraph."
                  " ^(p characterBlockAtPoint:"
                  "    ((p characterBlockForIndex: 5) topLeft + (2@2))) stringIndex", 5);

    /*
     *  Form gray's phase, which the VM has to match.
     *
     *  Form class>>initializeMasks fills the odd rows of the 16x16 mask with
     *  21845 and the even ones with 43690, so row 0 is 0x5555 -- and BitBlt
     *  indexes a halftone by the destination row, so Display row 0 takes
     *  halftone row 0.  display.c paints the desktop background itself when
     *  it grows the screen to fill the window, and had the phase inverted:
     *  both are 50% grey with the same ink count, so the rectangle a window
     *  had occupied came back in the opposite phase and sat there as a patch
     *  of different texture.
     *
     *  This pins the image's half.  The VM's half cannot be reached from
     *  here -- that fill only runs when a real window grows the display --
     *  so display.c carries the reason beside the constant.
     */
    {
        gfx_form    form;

        evaluate("Display white."
                 " Display fill: (0@0 corner: 64@64) mask: Form gray. ^1");
        ++st_test_checks;
        if (!GFX_form_from_oop(GFX_display_form(), &form)) {
            ++st_test_failures;
            printf("  FAIL no display form\n");
        }  else if (form.bits[0] != 0x5555 || form.bits[form.raster] != 0xAAAA) {
            ++st_test_failures;
            printf("  FAIL Form gray row 0 is %04x and row 1 is %04x; "
                   "display.c paints 0x5555 then 0xAAAA\n",
                   form.bits[0], form.bits[form.raster]);
        }
    }

    /*
     *  A window is drawn where it was framed.  Three rounds of this session
     *  went looking for a framing fault that was not there, and nothing in
     *  the suite could have said so: check_ink counts a border without
     *  caring where it is.  This does.
     */
    {
        int left, right;

        evaluate("| v | Display white. v := StandardSystemView new."
                 " v label: 'W'. v window: (200@300 corner: 320@360)."
                 " v display. ^1");
        ink_bounds(300, 361, &left, &right);
        ++st_test_checks;
        /*
         *  The left edge is exact and the right is within the border's own
         *  width, which is the view's business and not this test's.  What
         *  is being asserted is that the window is drawn WHERE it was put.
         */
        if (left != 200 || right < 317 || right > 320) {
            ++st_test_failures;
            printf("  FAIL a view windowed to 200..320 drew from %d to %d\n",
                   left, right);
        }
    }

    /*
     *  A paragraph drawn at a point starts there.  The first glyph's ink may
     *  sit a pixel or two in -- that is its left side bearing -- but not a
     *  character and a half, which is what a bad offset looks like.
     */
    {
        int left, right;

        evaluate("Display white."
                 " 'HELLO' asParagraph displayOn: Display at: 100@100. ^1");
        ink_bounds(100, 120, &left, &right);
        ++st_test_checks;
        if (left < 100 || left > 104) {
            ++st_test_failures;
            printf("  FAIL text drawn at 100 starts its ink at %d\n", left);
        }
    }
}

/*
 *  Bugs2.md: a second outside-in audit, and what each of its findings looks
 *  like from in here.
 *
 *  The first audit's fixes are held by the checks above, scattered among
 *  the subjects they belong to.  These are kept together instead, because
 *  what they have in common is not a subject: every one of them is a case
 *  where the system answered something plausible rather than failing, and
 *  the reason to write them down in one place is that the NEXT such audit
 *  should be able to read what the last one found.
 */
static void
test_bugs2(void)
{
    int     saved = test_dialect;
    char    expression[1600];
    size_t  i;
    size_t  k;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B1: a string literal is as long as it is written.
     *
     *  The lexer's token buffer was 256 bytes and the scanner consumed the
     *  rest of the literal without storing it, so every string literal past
     *  255 characters was silently truncated -- and four methods in the
     *  image as built were already carrying one.  Benchmark>>longishString
     *  is a 422-character quotation that stopped mid-word at `ssible
     *  example o'.
     */
    expression[0] = '\'';
    for (i = 1; i <= 300; ++i)
        expression[i] = 'a';
    expression[301] = '\'';
    snprintf(expression + 302, sizeof expression - 302, " size");
    check_integer(expression, 300);
    check_integer("Benchmark new longishString size", 422);

    /*  B3: and so is a symbol literal, which had a second limit at 127.  */
    expression[0] = '#';
    for (i = 1; i <= 300; ++i)
        expression[i] = 'b';
    snprintf(expression + 301, sizeof expression - 301, " size");
    check_integer(expression, 300);

    /*
     *  B2: a literal array holds every element written in it.
     *
     *  It stopped at 256, and the visible half of that was storeString:
     *  Array>>storeOn: writes the literal form when every element is a
     *  literal, so an Array of a thousand numbers stored itself into
     *  something that read back a quarter the size.
     */
    k = 0;
    expression[k++] = '#';
    expression[k++] = '(';
    for (i = 0; i < 300; ++i) {
        expression[k++] = '1';
        expression[k++] = ' ';
    }
    expression[k++] = ')';
    snprintf(expression + k, sizeof expression - k, " size");
    check_integer(expression, 300);
    check_integer("(Compiler evaluate: (1 to: 300) asArray storeString) size",
                  300);

    /*
     *  B4: a name too long to hold is refused, and the refusal says so.
     *
     *  It used to truncate the declaration and the use to 63 characters and
     *  then look the ASSIGNMENT up against the full text -- so the compiler
     *  reported `cannot assign to' for a name that was declared right there,
     *  which is the one thing that was not wrong with the code.
     */
    k = 0;
    expression[k++] = '|';
    expression[k++] = ' ';
    for (i = 0; i < 200; ++i)
        expression[k++] = 'c';
    snprintf(expression + k, sizeof expression - k, " | ^1");
    check_refused(expression, "characters long");

    /*
     *  B8: nil, true and false inside #( ) are the objects.
     *
     *  They were three Symbols, and `#nil printString' is 'nil', so nothing
     *  printed could tell you.  In the closure dialect only; the Blue Book
     *  keeps 1983's reading, which its own library depends on.
     */
    check_boolean("#(nil) first isNil", 1);
    check_boolean("#(true) first", 1);
    check_boolean("#(false) first not", 1);
    check_integer("#(1 nil 2) indexOf: nil", 2);
    check_boolean("#(nil) = (Array with: nil)", 1);
    check_integer("(#(1 nil 2) copyWithout: nil) size", 2);

    /*
     *  B5 and B6: = and hash agree across the sequenceable collections.
     *
     *  Array>>hash read the first and last element only, so a hundred
     *  arrays of the shape (0, i, 0) shared one hash and a Dictionary keyed
     *  by Arrays was a linear scan.  Everything else sequenceable had
     *  structural = and Object's identity hash, which a Set cannot hold:
     *  600 distinct one-element OrderedCollections deduplicated to 599, and
     *  which 599 depended on where the collector had put them.
     */
    check_boolean("(OrderedCollection with: 1) hash "
                  "= (OrderedCollection with: 1) hash", 1);
    check_boolean("#(1 2 3) hash = #(1 99 3) hash", 0);
    check_boolean("#(1 2 3) hash = (1 to: 3) hash", 1);
    check_integer("((1 to: 100) collect: [:i | (Array with: 0 with: i "
                  "with: 0) hash]) asSet size", 100);
    check_integer("| s | s := Set new. 1 to: 300 do: [:i | "
                  "s add: (OrderedCollection with: i)]. 1 to: 300 do: [:i | "
                  "s add: (OrderedCollection with: i)]. ^s size", 300);
    check_integer("| s | s := Set new. 1 to: 300 do: [:i | "
                  "s add: i printString asByteArray]. 1 to: 300 do: [:i | "
                  "s add: i printString asByteArray]. ^s size", 300);
    check_string("| d | d := Dictionary new. "
                 "d at: (OrderedCollection with: 1) put: 'v'. "
                 "^d at: (OrderedCollection with: 1) ifAbsent: ['MISS']",
                 "v");
    /*
     *  And LinkedList back OUT of it, in the same breath.  Semaphore is a
     *  LinkedList, its `elements' are the processes waiting on it at this
     *  instant, and `Semaphore new = Semaphore new' has answered true since
     *  1983 -- harmlessly, while the hash was Object's, because a Set could
     *  still hold both.  A structural hash would have made the two agree in
     *  the wrong direction and given a Semaphore a hash that moved every
     *  time a process waited on it.
     */
    check_boolean("Semaphore new = Semaphore new", 0);
    /*
     *  And identityHash, which is the same argument at the other end: a
     *  hash that collapses.  Primitive 75 refuses a SmallInteger -- it has
     *  no object pointer and needs none -- and the fallback answered 0, so
     *  every integer shared one identity hash.  1983's collections bucket
     *  by `hash' and never saw it; Pharo's IdentitySet and IdentityDictionary
     *  bucket by `identityHash \\ size', so in profiles/pharo-collections
     *  every integer key landed in bucket one.
     */
    check_integer("((1 to: 50) collect: [:i | i identityHash]) asSet size", 50);
    check_integer("3 identityHash", 3);
    check_boolean("| a b | a := 'abc' copy. b := 'abc' copy. "
                  "^(a hash = b hash) and: [a identityHash ~= b identityHash]",
                  1);
    check_integer("| a b | a := Semaphore new. b := Semaphore new. "
                  "^(Set with: a with: b) size", 2);

    /*  B7: and across Bag, which had neither = nor hash.  */
    check_boolean("(Bag withAll: #(1 1 2)) = (Bag withAll: #(1 1 2))", 1);
    check_boolean("(Bag withAll: #(1 1 2)) = (Bag withAll: #(1 2 2))", 0);
    check_boolean("(Bag withAll: #(1 1 2)) hash "
                  "= (Bag withAll: #(2 1 1)) hash", 1);
    check_string("[Bag new add: 3 withOccurrences: -2] "
                 "on: Error do: [:e | e messageText]",
                 "a Bag cannot hold an element -2 times");

    /*
     *  B9: a Set can hold nil.
     *
     *  `aSet add: nil' did nothing and answered its argument, so a caller
     *  checking the return value saw a successful add.  It reached
     *  Dictionary, which stores a nil key perfectly well and then could not
     *  enumerate it, because keys builds a Set.
     */
    check_integer("| s | s := Set new. s add: nil. ^s size", 1);
    check_integer("(Array with: 1 with: nil with: 2) asSet size", 3);
    check_integer("| d | d := Dictionary new. d at: nil put: 7. "
                  "^d keys size", 1);
    check_boolean("| s | s := Set new. s add: nil. ^s includes: nil", 1);
    check_integer("| s | s := Set new. s add: nil. s remove: nil. ^s size", 0);
    check_integer("| s | s := IdentitySet new. s add: nil; add: nil; add: 3. "
                  "^s size", 2);

    /*
     *  B10: dividing by zero is a ZeroDivide whatever the receiver is.
     *
     *  It was raised for a SmallInteger and nowhere else, so the two cases
     *  that fire on computed data rather than on literals -- every Float,
     *  and every Integer past 2^62 -- defeated the handler a careful caller
     *  had written.
     */
    check_string("[1/0] on: ZeroDivide do: [:e | 'caught']", "caught");
    check_string("[1.0/0] on: ZeroDivide do: [:e | 'caught']", "caught");
    check_string("[1.0/0.0] on: ZeroDivide do: [:e | 'caught']", "caught");
    check_string("[(1/2)/0] on: ZeroDivide do: [:e | 'caught']", "caught");
    check_string("[(2 raisedTo: 70)//0] on: ZeroDivide do: [:e | 'caught']",
                 "caught");
    check_string("[(2 raisedTo: 70)\\\\0] on: ZeroDivide do: [:e | 'caught']",
                 "caught");
    check_string("[0 reciprocal] on: ZeroDivide do: [:e | 'caught']", "caught");
    check_string("[0.0 reciprocal] on: ZeroDivide do: [:e | 'caught']",
                 "caught");

    /*
     *  B11: the five methods that opened a window signal instead when there
     *  is nothing to open one on.
     *
     *  A headless image has no screen and nobody to click, so each of them
     *  parked its process on the input semaphore for ever -- and `[self
     *  halt] on: Error do:' did not catch it, because nothing was
     *  signalled.  halt is the single most likely thing to be left in code
     *  by accident.
     */
    check_integer("[nil halt] on: Warning do: [:e | 42]", 42);
    check_integer("[nil halt: 'x'] on: Warning do: [:e | 43]", 43);
    check_boolean("[nil notify: 'x'] on: Warning do: [:e | e resume: nil]", 1);
    check_boolean("nil confirm: 'ok?'", 0);
    check_boolean("[nil confirm: 'ok?'] on: Warning do: [:e | e resume: true]",
                  1);
    check_integer("3 inspect. ^7", 7);

    /*
     *  B12: a method that does not stop calling itself is an Error, not the
     *  end of the process.
     *
     *  It reached about five million frames, 12 GB and `out of memory
     *  activating a method' -- every worker, every open connection and every
     *  request in flight.  Nothing was signalled on the way.
     */
    check_integer("[[:b | b value: b] value: [:b | b value: b]] "
                  "on: RecursionDepthExceeded do: [:e | 99]", 99);
    /*
     *  And a stack that is merely DEEP still works, which is the other half
     *  of the same claim: an exception 150,000 frames down is delivered.
     *  It was not -- context_is_live gave up walking after 100,000 hops and
     *  answered `that context has already returned', so the handler's
     *  return signalled a fresh error from the same depth, which did the
     *  same thing.  A loop with no output at all.
     */
    check_string("[[:blk :n | n = 0 ifTrue: [Error new signal: 'deep'] "
                 "ifFalse: [blk value: blk value: n - 1]] "
                 "value: [:blk :n | n = 0 ifTrue: [Error new signal: 'deep'] "
                 "ifFalse: [blk value: blk value: n - 1]] value: 150000] "
                 "on: Error do: [:e | 'caught']", "caught");

    /*
     *  B14: a class answers its comment.
     *
     *  Zero of 373 did.  Both readers handed the text to the bootstrap and
     *  the bootstrap dropped it; it is filed into the sources beside the
     *  methods now, which is where a shipped 1983 image keeps it.
     */
    check_string("Set comment",
                 "I am an unordered collection of elements that are not "
                 "duplicated in me.");
    check_boolean("Object comment isEmpty", 0);
    check_boolean("CollectionElement comment isEmpty", 0);

    /*
     *  B15: a Time is a time of day at both ends.
     *
     *  fromSeconds: did not reduce and printOn: subtracted twelve rather
     *  than taking the remainder, so hour 24 printed as noon and hour 25 as
     *  the impossible `13 pm'.
     */
    check_string("(Time fromSeconds: 86400) printString", "12:00:00 am");
    check_string("(Time fromSeconds: 90000) printString", "1:00:00 am");
    check_string("(Time fromSeconds: -1) printString", "11:59:59 pm");
    check_string("(Time fromSeconds: 0) printString", "12:00:00 am");
    check_string("(Time fromSeconds: 43200) printString", "12:00:00 pm");
    /*  200 consecutive seconds used to produce 60 distinct hashes.  */
    check_integer("((1 to: 200) collect: [:i | (Time fromSeconds: i) hash]) "
                  "asSet size", 200);

    /*  B16: the Blue Book protocol the audit found missing.  */
    check_integer("(OrderedCollection withAll: #(1 2 3 4 5)) removeFirst: 2; "
                  "yourself; size", 3);
    check_string("((OrderedCollection withAll: #(1 2 3 4 5)) removeLast: 2) "
                 "printString", "an OrderedCollection(4 5 )");
    check_string("| c | c := OrderedCollection withAll: #(1 2 3). "
                 "c add: 99 afterIndex: 2. ^c printString",
                 "an OrderedCollection(1 2 99 3 )");
    check_string("'  hi  ' trimSeparators", "hi");
    check_string("'hello' copy replaceAll: $l with: $L", "heLLo");
    check_string("((ReadStream on: #(1 2 3)) collect: [:x | x * 2]) upToEnd "
                 "printString", "(2 4 6 )");

    /*
     *  B17: the smaller things.  A NaN prints as one spelling on every
     *  machine; a String that is not a number answers nil rather than 0,
     *  which cannot be told from a parse of '0'; and skip: past the end
     *  clamps rather than signalling.
     */
    check_string("Float nan printString", "nan");
    /*
     *  And raisedTo: with a non-integer exponent, which 1983 computes as
     *  `(exponent * self ln) exp' -- two transcendental functions where the
     *  machine has one.  An INTEGER exponent still keeps the receiver's
     *  kind, which is the part that must not change.
     */
    check_string("(10 raisedTo: 2.0) printString", "100.0");
    check_boolean("(2 raisedTo: 0.5) = 2 sqrt", 1);
    check_integer("2 raisedTo: 10", 1024);
    check_string("((1/2) raisedTo: 2) printString", "(1/4)");
    check_boolean("'abc' asNumber isNil", 1);
    check_integer("'12abc' asNumber", 12);
    check_integer("'0' asNumber", 0);
    /*
     *  Bugs5 COMP-2: a method ending in `$ ' is shown with its space, so the
     *  shown source compiles back to the same method.  Trimmed to a bare $,
     *  it did not compile, and a Tonel write-back turned it into $ and a
     *  newline -- padLeftTo: padded with carriage returns.
     */
    check_string("Object compile: 'zzComp2 ^$ ' classified: 'testing'."
                 " Object compile: (Object sourceCodeAt: #zzComp2)"
                 " classified: 'testing'."
                 " ^{0 zzComp2 = Character space. 'abc' padLeftTo: 6}"
                 " printString", "(true '   abc' )");
    /*
     *  Bugs5 INTERP-10: timesTwoPower: kept only the low 32 bits of its
     *  power, so 2^32 multiplied by one and 2^32 - 1 halved.
     */
    check_string("{1.0 timesTwoPower: 4294967296. 1.0 timesTwoPower: 4294967295."
                 " 1.0 timesTwoPower: -4294967295. 3.0 timesTwoPower: 4} printString",
                 "(inf inf 0.0 48.0 )");
    /*
     *  Bugs5 INTERP-8: a Character cannot change identity.  There is one
     *  per code point and every String answers its elements from them, so
     *  `$a become: $b' rewrote every String in the image.
     */
    check_string("| r | r := OrderedCollection new."
                 " r add: ([$a become: $b. #swapped] on: Error do: [:e | #refused])."
                 " r add: ([(Array with: $a) elementsForwardIdentityTo:"
                 " (Array with: $b). #forwarded] on: Error do: [:e | #refused])."
                 " r add: 'abc'. ^r asArray printString",
                 "(refused refused 'abc' )");
    /*
     *  Bugs5 KERN-7: to:by:do: with a step of zero is refused, as an
     *  Interval with one has been since Bugs1 B14.  It ran its block for
     *  ever -- with a 0 or 0.0 in a variable, or sent by perform:.
     */
    check_string("| s r | s := 0. r := OrderedCollection new."
                 " r add: ([1 to: 10 by: s do: [:i | ]. #ran]"
                 " on: Error do: [:e | #refused])."
                 " r add: ([1 to: 10 by: 0.0 do: [:i | ]. #ran]"
                 " on: Error do: [:e | #refused])."
                 " s := OrderedCollection new."
                 " 10 to: 1 by: -4 do: [:i | s add: i]."
                 " ^r asArray printString , ' ' , s asArray printString",
                 "(refused refused ) (10 6 2 )");
    /*
     *  Bugs5 INTERP-1: an index of 2^31 or more is out of bounds.  The test
     *  compared `(int) index', which is negative there, so it passed and
     *  at:, at:put:, basicAt: and String at: touched memory gigabytes past
     *  the object -- a segmentation fault from ordinary code.
     */
    check_string("| r | r := OrderedCollection new."
                 " #(2147483648 4294967295) do: [:i |"
                 " r add: ([#(1 2 3) at: i] on: Error do: [:e | #refused]);"
                 " add: ([#(1 2 3) copy at: i put: 5] on: Error do: [:e | #refused]);"
                 " add: ([(String new: 3) at: i] on: Error do: [:e | #refused]);"
                 " add: ([#(1 2 3) basicAt: i] on: Error do: [:e | #refused])]."
                 " ^(r allSatisfy: [:x | x == #refused]) printString", "true");
    /*
     *  Bugs5 KERN-3: the sign was taken from the integer part after it was
     *  read, and -0 is 0, so every negative number between -1 and 0 read
     *  as positive -- and `x printString asNumber' changed its sign.
     */
    check_string("(#('-0.5' '-0.0001' '-0.25e1' '16r-0.8' '-16r0.8' '-0.0' "
                 "'-12.' '-12.5') collect: [:s | s asNumber]) printString",
                 "(-0.5 -0.0001 -2.5 -0.5 -0.5 -0.0 -12 -12.5 )");
    check_integer("^(1 to: 200) inject: 0 into: [:a :i | | x |"
                  " x := (i - 100) / 97.0."
                  " (x printString asNumber = x) ifTrue: [a] ifFalse: [a + 1]]",
                  0);
    /*
     *  Bugs5 KERN-4: an exponent is bounded before the power is computed.
     *  `'1e100000' asNumber' took 55 seconds and `'1e999999999'' never
     *  finished; far too large is the error, far too small is zero, and
     *  the edges of the Float range are still exact.  The smallest one
     *  prints as 5.0e-324 since Bugs5 KERN-11 made a subnormal's printed
     *  form the shortest that reads back.
     */
    check_string("(#('1e999999999' '1e309' '1e-99999999' '-1e-400' "
                 "'1.7976931348623157e308' '4.9e-324') collect: [:s |"
                 " [s asNumber printString] on: Error do: [:e | 'big']])"
                 " printString",
                 "('big' 'big' '0.0' '-0.0' '1.7976931348623157e308' "
                 "'5.0e-324' )");
    check_boolean("(ReadStream on: #(1 2 3)) skip: 10; atEnd", 1);
    check_boolean("| s | s := ReadStream on: #(1 2 3). s skip: -10. "
                  "^s position = 0", 1);

    test_dialect = saved;
}
/*
 *  Bugs3.md: a third audit -- the system at its limits, under load, and
 *  from outside.  One function per area, in the order the report keeps
 *  them, so that the next audit can read what this one found.
 */

/*
 *  Bugs3.md: the interpreter and its primitives.
 */
/*
 *  The interpreter's frame counter after an expression, compared with the
 *  counter after an expression known to leak nothing.  The counter is read
 *  at the moment the doIt returns off the bottom, before anything resets
 *  it, so what it holds is the doIt's own frame plus whatever the
 *  expression left behind -- which is the B15 leak, one frame per
 *  non-local return, made visible without the 200,000 iterations it took
 *  to reach the ceiling.
 */
static void
check_depth_unchanged(const char *expression, int baseline)
{
    st_oop  value = evaluate(expression);

    ++st_test_checks;
    if (value == ST_OOP_INVALID) {
        ++st_test_failures;
        printf("  FAIL %s: no answer\n", expression);
        return;
    }
    if (st_vm.call_depth != baseline) {
        ++st_test_failures;
        printf("  FAIL %s: left the depth counter at %d, the baseline is "
               "%d\n", expression, st_vm.call_depth, baseline);
    }
}

static void
test_bugs3_interp(void)
{
    int     saved = test_dialect;
    int     baseline;
    char    expression[1600];
    char    ro_path[64];
    int     ro_fd;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B1: an Array too long for the calling frame.
     *
     *  perform:withArguments:, valueWithArguments: and
     *  withArgs:executeMethod: spread the Array onto the SENDER's stack,
     *  sized by the compiler for the sender's own pushes; twelve elements
     *  overflowed the frame and stopped the run, eighteen segfaulted.
     *  Then they failed the primitive, and the fallback said so; since
     *  Bugs08 INTERP-14 a block, and a method with no primitive, have the
     *  Array's elements copied straight into their frame and need no room
     *  in the sender's, so only a method WITH a primitive is still
     *  refused.  The sends here are made from inside a block so that the
     *  frame is a small one -- the doIt's own context is 64 slots and
     *  takes eighteen in its stride, which is also checked.
     */
    check_string("Object subclass: #Bugs3CM instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs3'."
                 " (Smalltalk at: #Bugs3CM) compile: 'a1: a a2: b a3: c a4: d"
                 " a5: e a6: f a7: g a8: h a9: i a10: j a11: k a12: l a13: m"
                 " a14: n a15: o a16: p a17: q a18: r a19: s a20: t a21: u"
                 " a22: v a23: w a24: x a25: y a26: z a27: aa a28: bb a29: cc"
                 " a30: dd ^dd'."
                 " (Smalltalk at: #Bugs3CM) compile: 'wide ^[:a :b :c :d :e :f"
                 " :g :h :i :j :k :l :m :n :o | a]'."
                 " (Smalltalk at: #Bugs3CM) compile: 'bar ^self wide"
                 " valueWithArguments: (1 to: 15) asArray'."
                 " ^((Smalltalk at: #Bugs3CM) compiledMethodAt: "
                 "#a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:a13:a14:a15:a16:a17:a18:a19:a20:a21:a22:a23:a24:a25:a26:a27:a28:a29:a30:) numArgs printString", "30");
    check_string("[nil perform: #a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:a13:a14:a15:a16:a17:a18:a19:a20:a21:a22:a23:a24:a25:a26:a27:a28:a29:a30:"
                 " withArguments: (Array new: 30)]"
                 " on: MessageNotUnderstood do: [:e | e message arguments size printString]",
                 "30");
    /*
     *  The method is removed again: the INTERP-6 audit further on reads
     *  every primitive method's count, and 60 takes one.
     */
    check_string("(Smalltalk at: #Bugs3CM) compile: 'p1: a p2: b p3: c p4: d"
                 " p5: e p6: f p7: g p8: h p9: i p10: j p11: k p12: l"
                 " <primitive: 60> ^#body'."
                 " ^[[(Smalltalk at: #Bugs3CM) new perform: #p1:p2:p3:p4:p5:p6:p7:p8:p9:p10:p11:p12:"
                 " withArguments: (Array new: 12)]"
                 " on: Error do: [:e | e messageText]]"
                 " ensure: [(Smalltalk at: #Bugs3CM) removeSelector:"
                 " #p1:p2:p3:p4:p5:p6:p7:p8:p9:p10:p11:p12:]",
                 "perform:withArguments: cannot spread 12 arguments for a "
                 "primitive: the calling method's frame has no room for them");
    /*
     *  A block's arguments count toward the frame of the method that
     *  DEFINES it -- a closure's context is sized from its home method's
     *  header -- so the fifteen-argument block is made in one method and
     *  sent valueWithArguments: from another, whose frame is the small
     *  one.  Sent from this doIt, whose frame is 64 slots, fifteen fit.
     */
    check_integer("(Smalltalk at: #Bugs3CM) new bar", 1);
    check_integer("[:a :b :c :d :e :f :g :h :i :j :k :l :m :n :o | o]"
                  " valueWithArguments: (1 to: 15) asArray", 15);
    check_integer("[(Smalltalk at: #Bugs3CM) new withArgs: (1 to: 30) asArray"
                  " executeMethod: ((Smalltalk at: #Bugs3CM) compiledMethodAt:"
                  " #a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:a13:a14:a15:a16:a17:a18:a19:a20:a21:a22:a23:a24:a25:a26:a27:a28:a29:a30:)]"
                  " value", 30);
    check_string("[nil perform: #a1:a2:a3: withArguments: (Array new: 3)]"
                 " on: MessageNotUnderstood do: [:e | e message selector]",
                 "a1:a2:a3:");
    /*  And with room -- this doIt's frame has 64 slots -- thirty fit.  */
    check_integer("(Smalltalk at: #Bugs3CM) new perform: #a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:a13:a14:a15:a16:a17:a18:a19:a20:a21:a22:a23:a24:a25:a26:a27:a28:a29:a30:"
                  " withArguments: (1 to: 30) asArray", 30);
    check_integer("(Smalltalk at: #Bugs3CM) new withArgs: (1 to: 30) asArray"
                  " executeMethod: ((Smalltalk at: #Bugs3CM) compiledMethodAt:"
                  " #a1:a2:a3:a4:a5:a6:a7:a8:a9:a10:a11:a12:a13:a14:a15:a16:a17:a18:a19:a20:a21:a22:a23:a24:a25:a26:a27:a28:a29:a30:)", 30);

    /*
     *  B5: perform: with the wrong number of arguments is an error in the
     *  image, not the end of it.  Primitives 83 and 84 fail on the
     *  mismatch, as the Blue Book's primitivePerform does, and the fallback
     *  names both counts.  A selector nobody implements is not a mismatch:
     *  doesNotUnderstand: takes the arguments however many there are.
     */
    check_string("[3 perform: #+] on: Error do: [:e | e messageText]",
                 "perform: + with 0 arguments; it takes 1");
    check_string("[3 perform: #at:put: with: 1] on: Error do:"
                 " [:e | e messageText]",
                 "perform: at:put: with 1 arguments; it takes 2");
    check_string("[3 perform: #== with: 3 with: 4] on: Error do:"
                 " [:e | e messageText]",
                 "perform: == with 2 arguments; it takes 1");
    check_integer("3 perform: #+ with: 4", 7);
    check_boolean("3 perform: #between:and: withArguments: #(1 5)", 1);
    check_string("[3 perform: #zork with: 1 with: 2]"
                 " on: MessageNotUnderstood do:"
                 " [:e | e message arguments size printString]", "2");

    /*
     *  B6: a cycle in the superclass chain is refused where it is made,
     *  and one made behind the library's back -- through instVarAt:put:
     *  -- is a doesNotUnderstand rather than a worker spinning in C for
     *  ever.  The chain is put back afterwards: two classes going round
     *  would be found by any later walk of the class tree.
     */
    check_string("Object subclass: #Bugs3CA instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs3'."
                 " Object subclass: #Bugs3CB instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs3'."
                 " (Smalltalk at: #Bugs3CA) superclass: (Smalltalk at: #Bugs3CB)."
                 " ^[(Smalltalk at: #Bugs3CB) superclass: (Smalltalk at: #Bugs3CA)]"
                 " on: Error do: [:e | e messageText]",
                 "Bugs3CA inherits from Bugs3CB, so making it the superclass"
                 " would put a cycle in the class chain");
    check_string("[(Smalltalk at: #Bugs3CA) superclass: (Smalltalk at: #Bugs3CA)]"
                 " on: Error do: [:e | e messageText]",
                 "Bugs3CA inherits from Bugs3CA, so making it the superclass"
                 " would put a cycle in the class chain");
    check_string("(Smalltalk at: #Bugs3CA) superclass name", "Bugs3CB");
    check_string("[:ca :cb | | answer |"
                 " ca instVarAt: 1 put: cb. cb instVarAt: 1 put: ca."
                 " answer := [ca new zork] on: MessageNotUnderstood do:"
                 " [:e | e message selector]."
                 " ca instVarAt: 1 put: Object. cb instVarAt: 1 put: Object."
                 " answer] value: (Smalltalk at: #Bugs3CA)"
                 " value: (Smalltalk at: #Bugs3CB)", "zork");
    check_string("(Smalltalk at: #Bugs3CA) superclass name", "Object");

    /*
     *  B7: a receiver whose class chain has no doesNotUnderstand: gets a
     *  MessageNotUnderstood like everything else, through Object's
     *  handler sent to it directly, and cannotInterpret: is there for a
     *  chain that has lost doesNotUnderstand: but still reaches Object.
     *  Before, `Behavior new new printString' cleared the interpreter's
     *  running flag, and under -serve that is the pool.
     */
    check_string("[Behavior new new printString]"
                 " on: MessageNotUnderstood do: [:e | e message selector]",
                 "printString");
    check_string("[Behavior new new foo: 1 bar: 2]"
                 " on: MessageNotUnderstood do:"
                 " [:e | e message arguments size printString]", "2");
    check_string("[3 cannotInterpret:"
                 " (Message selector: #zork arguments: #())]"
                 " on: MessageNotUnderstood do: [:e | e message selector]",
                 "zork");
    check_boolean("(Smalltalk at: #Object) includesSelector:"
                  " #cannotInterpret:", 1);

    /*
     *  B11: a method whose bytes have been rewritten, and a context whose
     *  registers have been, are abandoned with a CorruptMethod raised in
     *  the image -- where each was a segfault.  255 is `send literal 15
     *  with two arguments' and foo has one literal; 0 is `push the first
     *  instance variable' to the end of the method with no return, which
     *  runs off the end -- and, before it does, names an instance
     *  variable the receiver has not got, which ASAN caught reading the
     *  word after the object; the index is bounded now like the literal.
     *  The context cases write the ip and then the sp of a frame that is
     *  about to be returned to.
     */
    check_string("(Smalltalk at: #Bugs3CM) compile: 'foo ^3'."
                 " [:m | m initialPC to: m size do: [:i | m at: i put: 255]]"
                 " value: ((Smalltalk at: #Bugs3CM) compiledMethodAt: #foo)."
                 " ^[(Smalltalk at: #Bugs3CM) new foo]"
                 " on: CorruptMethod do: [:e | e class name]",
                 "CorruptMethod");
    check_string("[:m | m initialPC to: m size do: [:i | m at: i put: 0]]"
                 " value: ((Smalltalk at: #Bugs3CM) compiledMethodAt: #foo)."
                 " ^[(Smalltalk at: #Bugs3CM) new foo]"
                 " on: Error do: [:e | e class name]",
                 "CorruptMethod");
    check_integer("[[thisContext sender instVarAt: 2 put: -1. 3] value]"
                  " on: CorruptMethod do: [:e | 7]", 7);
    check_integer("[[thisContext sender instVarAt: 2 put: 1. 3] value]"
                  " on: CorruptMethod do: [:e | 7]", 7);
    check_integer("[[thisContext sender instVarAt: 3 put: -1. 3] value]"
                  " on: CorruptMethod do: [:e | 7]", 7);
    check_integer("[[thisContext sender instVarAt: 3 put: 100000. 3] value]"
                  " on: CorruptMethod do: [:e | 7]", 7);
    check_boolean("CorruptMethod new isResumable", 0);

    /*
     *  B15: a non-local return takes every frame it discards off the
     *  depth counter, not one.  The counter is read straight after each
     *  expression and held to what an expression with no non-local return
     *  leaves; then the loop that used to raise RecursionDepthExceeded at
     *  200,000 iterations -- the Blue Book block arm through includes:,
     *  the closure arm through detect: -- is run past that number.
     */
    evaluate("3 + 4");
    baseline = st_vm.call_depth;
    check_depth_unchanged("3 + 4", baseline);
    check_depth_unchanged("1 to: 1000 do: [:i | #(1 2 3) includes: 2]. ^3 + 4",
                          baseline);
    check_depth_unchanged("1 to: 1000 do: [:i | #(1 2 3) detect:"
                          " [:x | x = 2]]. ^3 + 4", baseline);
    check_depth_unchanged("1 to: 1000 do: [:i | 1 isKindOf: Integer]. ^3 + 4",
                          baseline);
    check_depth_unchanged("1 to: 300 do: [:i | 1 + 1.0]. ^3 + 4", baseline);
    check_depth_unchanged("1 to: 300 do: [:i | [:k | #(1 2 3) do:"
                          " [:x | x = k ifTrue: [^x]]. nil] value: 2]. 3 + 4",
                          baseline);
    check_integer("1 to: 205000 do: [:i | #(1 2 3) includes: 2]. ^7", 7);
    check_integer("1 to: 205000 do: [:i | #(1 2 3) detect: [:x | x = 2]]. ^7",
                  7);

    /*
     *  B19: the whole line, in one write.  Interleaving needs eight
     *  workers and is checked in test_serve_faults; here only that the
     *  primitive still answers the receiver and still prints.
     */
    check_string("'bugs3-b19 one line' displayNl", "bugs3-b19 one line");

    /*
     *  B21: become: refuses a Symbol on either side.  `#zzE become: #zzF'
     *  left two Symbols spelled zzE, and the literal was not the interned
     *  one.
     */
    check_string("[#zzE become: #zzF] on: Error do: [:e | e messageText]",
                 "become: refused: a Symbol names itself for the whole "
                 "image's life; the symbol table and every method dictionary"
                 " are keyed by its identity");
    check_string("[String new become: #zzF] on: Error do:"
                 " [:e | e messageText]",
                 "become: refused: a Symbol names itself for the whole "
                 "image's life; the symbol table and every method dictionary"
                 " are keyed by its identity");
    check_boolean("'zzE' asSymbol == #zzE", 1);
    check_boolean("'zzF' asSymbol == #zzF", 1);
    check_integer("(Symbol allInstances select: [:s | s = 'zzE']) size", 1);

    /*
     *  B58: Smalltalk garbageCollect answers the count its comment has
     *  always promised, not the receiver.
     */
    check_boolean("Smalltalk garbageCollect isInteger", 1);
    check_boolean("Smalltalk garbageCollect >= 0", 1);

    /*
     *  B58: a file this process may only read opens read-only and the
     *  stream KNOWS: close does not flush, a write is refused where it is
     *  made, and reading works.  A file that cannot be opened at all says
     *  why in the operating system's words, and asking for an old file
     *  that is not there does not create it.  Root may write anything, so
     *  the read-only half is skipped there.
     */
    snprintf(ro_path, sizeof ro_path, "/tmp/bugs3-ro-XXXXXX");
    ro_fd = mkstemp(ro_path);
    if (ro_fd >= 0) {
        if (write(ro_fd, "ro\n", 3) != 3)
            printf("  (could not write %s)\n", ro_path);
        close(ro_fd);
        chmod(ro_path, 0444);
        if (geteuid() != 0) {
            snprintf(expression, sizeof expression,
                     "[(FileStream oldFileNamed: '%s') close. 'closed']"
                     " on: Error do: [:e | e messageText]", ro_path);
            check_string(expression, "closed");
            snprintf(expression, sizeof expression,
                     "[(FileStream oldFileNamed: '%s') nextPutAll: 'x'; close."
                     " 'wrote'] on: Error do: [:e | e messageText]", ro_path);
            check_string(expression, "no writing allowed!");
            snprintf(expression, sizeof expression,
                     "(FileStream oldFileNamed: '%s') contentsOfEntireFile"
                     " size", ro_path);
            check_integer(expression, 3);
            snprintf(expression, sizeof expression,
                     "[:f | | answer | f open. answer := f isReadOnly."
                     " f close. answer] value: (Disk findKey: '%s')", ro_path);
            check_boolean(expression, 1);
        }
        unlink(ro_path);
    }
    check_string("[FileStream oldFileNamed: '/nonexistent/bugs3-zz']"
                 " on: Error do: [:e | e messageText]",
                 "/nonexistent/bugs3-zz file not found, No such file or "
                 "directory");
    {
        /*  A name of this run's own, under the test directory (Bugs6 DOCS-9).  */
        const char *absent = st_test_path("bugs3-not-here-either");
        char        probe[1024];
        char        wanted[1024];

        snprintf(probe, sizeof probe,
                 "[FileStream oldFileNamed: '%s'] on: Error do: [:e | e messageText]",
                 absent);
        snprintf(wanted, sizeof wanted,
                 "%s file not found, No such file or directory", absent);
        check_string(probe, wanted);
        ++st_test_checks;
        if (access(absent, F_OK) == 0) {
            ++st_test_failures;
            printf("  FAIL oldFileNamed: created the file it was asked for\n");
            unlink(absent);
        }
    }
    check_boolean("[:f | | answer | f open. answer := f isReadOnly. f close."
                  " answer] value: (Disk findKey: 'profiles/st2026.profile')",
                  0);

    test_dialect = saved;
}

/*
 *  Bugs3.md: the scheduler and the process protocol.
 *
 *  One worker here, so these hold the single-process half of each fix;
 *  the cross-worker half -- a process running on another core being
 *  terminated, and a snapshot taken while one is -- is in
 *  tests/unit/test_parallel_shared.c and tests/run_snapshot.sh.
 */
static void
test_bugs3_sched(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B3: resuming a terminated process raises; it used to stop the
     *  image.  Primitive 87 queued any Process, and a terminated one has
     *  a nil suspendedContext, so the next worker to take it asked to run
     *  nil as a context and the whole run ended.  The primitive now
     *  refuses a process whose context is not a context, or that is on a
     *  list, and Process>>resume says which.  The process here never ran
     *  -- forked at the same priority, it waits on the ready list until
     *  the doIt waits, and the doIt never does -- which is the ready-list
     *  branch of terminate; the running branch is in the parallel gate.
     */
    check_string("| p | p := [Semaphore new wait] fork. p terminate. "
                 "^[p resume. #resumed] on: Error do: [:e | e messageText]",
                 "cannot resume a process that has terminated");
    check_boolean("| p | p := [Semaphore new wait] fork. p terminate. "
                  "^p suspendedContext isNil", 1);
    /*  And a process already waiting is refused too, not queued twice. */
    check_string("| p | p := [Semaphore new wait] fork. "
                 "^[p resume. #resumed] on: Error do: [:e | e messageText]",
                 "cannot resume a process that is already waiting");

    /*
     *  B17: `Processor activeProcess resume' put the running process on
     *  its ready list while this worker was still executing it, and an
     *  idle worker ran it from its stale context.  Refused now.
     */
    check_string("^[Processor activeProcess resume. #resumed] "
                 "on: Error do: [:e | e messageText]",
                 "cannot resume a process that is running");
    check_integer("[Processor activeProcess resume] on: Error do: [:e | nil]. "
                  "^3 + 4", 7);

    /*
     *  B13: terminate runs the ensure: blocks the process is inside.
     *  1983's ran none, so a process terminated inside `aMutex critical:'
     *  left the Mutex held for ever.  Processor yield runs the forked
     *  process up to its wait and comes back; terminate then unwinds its
     *  parked stack on THIS process, which is where the ensure: block's
     *  side effect is checked.
     */
    check_string("| log sem p | log := OrderedCollection new. sem := Semaphore new. "
                 "p := [[sem wait. log add: #after] ensure: [log add: #ensure]] fork. "
                 "Processor yield. p terminate. ^log asArray printString",
                 "(ensure )");
    check_boolean("| m sem p | m := Mutex new. sem := Semaphore new. "
                  "p := [m critical: [sem wait]] fork. Processor yield. "
                  "p terminate. ^m isHeld", 0);
    check_string("| m sem p | m := Mutex new. sem := Semaphore new. "
                 "p := [m critical: [sem wait]] fork. Processor yield. "
                 "p terminate. ^m critical: [#acquired]", "acquired");
    /*  Nested ensure: blocks run innermost first, each once.  */
    check_string("| log sem p | log := OrderedCollection new. sem := Semaphore new. "
                 "p := [[[sem wait] ensure: [log add: #inner]] ensure: [log add: #outer]] fork. "
                 "Processor yield. p terminate. p terminate. ^log asArray printString",
                 "(inner outer )");
    /*  A process that ends on its own is terminated the same way.  */
    check_boolean("| p | p := [3 + 4] fork. Processor yield. "
                  "^p suspendedContext isNil", 1);
    /*
     *  suspend of a process on a Semaphore is still refused, as 1983
     *  refused it, but of a ready process it works and resume restarts
     *  it where it stood.
     */
    check_string("| sem p | sem := Semaphore new. p := [sem wait] fork. Processor yield. "
                 "^[p suspend. #suspended] on: Error do: [:e | e messageText]",
                 "This process is waiting on a Semaphore and cannot be suspended");
    check_string("| log p | log := OrderedCollection new. "
                 "p := [log add: #ran] fork. p suspend. Processor yield. "
                 "log add: #between. p resume. Processor yield. ^log asArray printString",
                 "(between ran )");
    /*  signalException: reaches a process parked on a Semaphore.  */
    check_string("| sem p log | sem := Semaphore new. log := OrderedCollection new. "
                 "p := [[sem wait] on: Error do: [:e | log add: e messageText]] fork. "
                 "Processor yield. p signalException: (Error new messageText: 'cut short'). "
                 "Processor yield. ^log asArray printString",
                 "('cut short' )");

    /*
     *  B12: a Delay the timer could not arm poisoned every later Delay.
     *  `Delay forMilliseconds: 0.5' raised digitLength inside wait with
     *  ActiveDelay already pointing at it, and the next Delay queued
     *  behind a delay that would never fire.  Durations are checked when
     *  the Delay is made: rounded to the millisecond, floored at zero,
     *  refused beyond what the timer counts -- and the second wait here
     *  is the check that the first did no harm.
     */
    check_integer("(Delay forMilliseconds: 0.5) instVarAt: 1", 1);
    check_integer("(Delay forMilliseconds: 0.4) instVarAt: 1", 0);
    check_integer("(Delay forMilliseconds: -7) instVarAt: 1", 0);
    check_integer("(Delay forSeconds: 1.5) instVarAt: 1", 1500);
    check_boolean("(Delay forMilliseconds: 0.5) wait. (Delay forMilliseconds: 5) wait. ^true", 1);
    check_string("^[Delay forSeconds: 1e12] on: Error do: [:e | e messageText]",
                 "a Delay of 1000000000000000 milliseconds is longer than "
                 "the timer can count (536870911)");
    check_string("^[Delay forMilliseconds: 'soon'] on: Error do: [:e | e messageText]",
                 "a Delay is made from a number of milliseconds, not 'soon'");
    check_string("^[Delay untilMilliseconds: -1] on: Error do: [:e | e messageText]",
                 "-1 is not a value of the millisecond clock");
    check_integer("Delay maximumMilliseconds", 536870911);

    /*
     *  B60: Monitor is reentrant, as doc/CONCURRENCY.md and the manual
     *  say, and was not -- `critical:' was a Mutex's, which refuses a
     *  second acquire by its holder.  An owner and a depth now; and
     *  waitForChange gives up the whole depth, or a waiter two levels in
     *  would sleep holding the monitor and nothing could ever change.
     */
    check_string("| m | m := Monitor new. ^m critical: [m critical: [#reentered]]",
                 "reentered");
    check_boolean("| m | m := Monitor new. m critical: [m critical: [nil]]. "
                  "^m isHeldByActiveProcess", 0);
    check_boolean("| m | m := Monitor new. "
                  "^m critical: [m critical: [m isHeldByActiveProcess]]", 1);
    check_string("| m log p | m := Monitor new. log := OrderedCollection new. "
                 "p := [m critical: [m critical: [m waitUntil: [log includes: #go]. "
                 "log add: #woken]]] fork. Processor yield. "
                 "m critical: [log add: #go. m signalAll]. Processor yield. "
                 "^log asArray printString", "(go woken )");
    /*  The outermost exit releases, however it happens.  */
    check_string("| m | m := Monitor new. "
                 "[m critical: [m critical: [Error new signal: 'out']]] on: Error do: [:e | nil]. "
                 "^m critical: [#free]", "free");

    test_dialect = saved;
}

/*
 *  A whole method source this compiler must REFUSE, pattern and all, and
 *  the words it must refuse it in.  check_refused writes "doIt " in front
 *  of its expression, which cannot spell a method with arguments -- and
 *  half of what Bugs3 found wrong with the compiler is about arguments.
 */
static void
check_refused_method(const char *source, const char *wanted)
{
    st_compile_context  ctx;
    st_compile_result   res;

    fill_compile_context(&ctx);
    memset(&res, 0, sizeof res);
    ++st_test_checks;
    if (COMPILE_method(source, &ctx, &res) == 0) {
        ++st_test_failures;
        printf("  FAIL '%.60s' compiled; it should have been refused with "
               "'%s'\n", source, wanted);
        return;
    }
    if (!strstr(res.error, wanted)) {
        ++st_test_failures;
        printf("  FAIL refused with '%s', want something holding '%s'\n",
               res.error, wanted);
    }
}

/*
 *  And one that must compile, when the point is that it does.  A method
 *  of more than four arguments carries a header extension and so needs
 *  its class as its last literal, which fill_compile_context does not
 *  supply; Object's binding serves.
 */
static void
check_compiles_method(const char *source)
{
    st_compile_context  ctx;
    st_compile_result   res;

    fill_compile_context(&ctx);
    ctx.method_class_association = BOOT_lookup_global("Object", NULL);
    memset(&res, 0, sizeof res);
    ++st_test_checks;
    if (COMPILE_method(source, &ctx, &res) != 0) {
        ++st_test_failures;
        printf("  FAIL '%.60s' was refused: %s\n", source, res.error);
    }
}

/*
 *  Bugs3.md: the C compiler and lexer.
 *
 *  The thread through these is the one the audit named: the bytecode
 *  format has fields of four, five, six and seven bits, and the compiler
 *  masked every count down to fit rather than refusing what did not --
 *  so a method with 32 temporaries, a class with 65 instance variables and
 *  a block with 16 arguments all installed and all answered wrongly.  The
 *  rest are the lexer reading a number, a character or a NUL as something
 *  other than what was written, and the parser accepting what 1983's
 *  refused.  Every check here is a refusal that used to be an answer, or
 *  an answer that used to be a different one.
 */
static void
test_bugs3_compiler(void)
{
    int     saved = test_dialect;
    char    expression[2000];
    size_t  i;
    size_t  k;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B2: nesting is bounded by the compiler, not by the C stack.
     *
     *  Three thousand parentheses, or ten thousand nested literal arrays,
     *  recursed the parser off the end of the thread's stack and the
     *  server died of SIGSEGV.  Three hundred is past MAX_NESTING and is
     *  refused by name; two hundred compiles and answers.
     */
    k = 0;
    for (i = 0; i < 300; ++i)
        expression[k++] = '(';
    expression[k++] = '1';
    for (i = 0; i < 300; ++i)
        expression[k++] = ')';
    expression[k] = '\0';
    check_refused(expression, "nested too deeply");
    k = 0;
    for (i = 0; i < 200; ++i)
        expression[k++] = '(';
    expression[k++] = '1';
    for (i = 0; i < 200; ++i)
        expression[k++] = ')';
    expression[k] = '\0';
    check_integer(expression, 1);
    k = 0;
    expression[k++] = '#';
    for (i = 0; i < 300; ++i)
        expression[k++] = '(';
    for (i = 0; i < 300; ++i)
        expression[k++] = ')';
    expression[k] = '\0';
    check_refused(expression, "nested too deeply");
    k = 0;
    expression[k++] = '#';
    for (i = 0; i < 200; ++i)
        expression[k++] = '(';
    for (i = 0; i < 200; ++i)
        expression[k++] = ')';
    snprintf(expression + k, sizeof expression - k, " size");
    check_integer(expression, 1);

    /*
     *  B22: 32 temporaries are refused, not wrapped to 0.
     *
     *  The header's temporary count is five bits and build_header masked
     *  it, so a 32-temporary method claimed none and its stack began on
     *  top of its first temporary; `^Array with: t1 with: t2' answered the
     *  class the expression had just pushed.  Thirty-one still compile,
     *  as they do in 1983.
     */
    k = (size_t) snprintf(expression, sizeof expression, "| ");
    for (i = 1; i <= 32; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "t%u ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "| ^ 1");
    check_refused(expression, "at most 31");
    k = (size_t) snprintf(expression, sizeof expression, "| ");
    for (i = 1; i <= 31; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "t%u ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "| t31 := 31. ^ t31");
    check_integer(expression, 31);
    /*
     *  And a frame slot past 63 is refused where it would be emitted: a
     *  closure block's own temporaries are numbered by the compiler, and
     *  the extended bytecodes hold six bits of index.
     */
    k = (size_t) snprintf(expression, sizeof expression, "[ | ");
    for (i = 1; i <= 70; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "b%u ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "| b70 := 1. b70 ] value");
    check_refused(expression, "addresses 64");

    /*
     *  B23: the 65th instance variable is refused, not read as the first.
     *
     *  `index & 63' in the receiver-variable emitters made `v65 ^v65'
     *  push receiver variable 0.  The compiler refuses the reference by
     *  name, and the class-definition message refuses the class.
     */
    {
        st_compile_context  ctx;
        st_compile_result   res;
        char                names[70][8];
        const char         *pointers[70];

        for (i = 0; i < 70; ++i) {
            snprintf(names[i], sizeof names[i], "v%u", (unsigned) i + 1);
            pointers[i] = names[i];
        }
        fill_compile_context(&ctx);
        ctx.instance_variables      = pointers;
        ctx.instance_variable_count = 70;
        ++st_test_checks;
        if (COMPILE_method("foo ^v65", &ctx, &res) == 0
         || !strstr(res.error, "first 64")) {
            ++st_test_failures;
            printf("  FAIL 'foo ^v65' with 70 instance variables: %s\n",
                   res.error[0] ? res.error : "compiled");
        }
        ++st_test_checks;
        if (COMPILE_method("foo: x v65 := x", &ctx, &res) == 0
         || !strstr(res.error, "first 64")) {
            ++st_test_failures;
            printf("  FAIL 'foo: x v65 := x' with 70 instance variables: "
                   "%s\n", res.error[0] ? res.error : "compiled");
        }
        ++st_test_checks;
        if (COMPILE_method("foo ^v64", &ctx, &res) != 0) {
            ++st_test_failures;
            printf("  FAIL 'foo ^v64' was refused: %s\n", res.error);
        }
    }
    k = (size_t) snprintf(expression, sizeof expression,
                          "[Object subclass: #Iv70 instanceVariableNames: '");
    for (i = 1; i <= 70; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "v%u ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k,
             "' classVariableNames: '' poolDictionaries: '' category: 'x']"
             " on: Error do: [:e | e messageText]");
    check_string(expression, "Iv70 would have 70 instance variables, its "
                             "superclasses' included; the bytecode set "
                             "addresses 64");
    check_boolean("Smalltalk includesKey: #Iv70", 0);

    /*
     *  B24: 16 block arguments and 32 method arguments are refused.
     *
     *  Bytecode 143 holds numArgs in four bits and the header extension
     *  holds a method's in five; both were masked, so a sixteen-argument
     *  block answered 0 to numArgs and a 32-keyword method installed with
     *  none.  Fifteen and thirty-one are the ceilings and still compile.
     */
    k = (size_t) snprintf(expression, sizeof expression, "[");
    for (i = 1; i <= 16; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               ":a%u ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "| a16] numArgs");
    check_refused(expression, "at most 15");
    k = (size_t) snprintf(expression, sizeof expression, "[");
    for (i = 1; i <= 15; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               ":a%u ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "| a15] numArgs");
    check_integer(expression, 15);
    k = 0;
    for (i = 1; i <= 32; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "k%u: a%u ", (unsigned) i, (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "^a1");
    check_refused_method(expression, "at most 31 arguments");
    k = 0;
    for (i = 1; i <= 31; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "k%u: a%u ", (unsigned) i, (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "^a1");
    check_compiles_method(expression);

    /*
     *  B25: `d' is not an exponent marker.
     *
     *  The lexer took `1d2' as one token and strtod read it as far as the
     *  d, so 1d2 was 1.0.  It is `1 d2' now -- a unary send, as in 1983
     *  -- which inside a literal array is the integer and a symbol.
     */
    check_integer("#(1d2) size", 2);
    check_boolean("(#(1d2) at: 2) == #d2", 1);
    check_boolean("1e2 = 100.0", 1);

    /*
     *  B26: a radix number's sign goes after the r, and digits must
     *  follow.
     *
     *  `16r-FF' is what Integer>>storeStringRadix: writes for -255 and
     *  what Number class>>readFrom: reads; the lexer left the minus after
     *  a digitless `16r', which was 0.  `2r-101' was therefore 0 - 101.
     */
    check_integer("16r-FF", -255);
    check_integer("2r-101", -5);
    check_integer("-2r101", -5);
    check_boolean("16r-1.8 = -1.5", 1);
    check_refused("16r", "digits expected after 16r");
    check_integer("16rff", 255);        /*  lower-case digits read since Bugs6 KERNA-10  */
    check_refused("-16r-FF", "one minus sign");
    check_integer("Compiler evaluate: (-255 storeStringRadix: 16)", -255);
    check_boolean("(Number readFrom: (ReadStream on: '16r-FF')) = 16r-FF", 1);

    /*
     *  B27: `$' followed by a Latin-1 byte is that character.
     *
     *  A lead byte that promises continuation bytes it does not have is
     *  not UTF-8; the lexer kept the partial decode, so `$é' in a Latin-1
     *  file was $<tab> and the storeString of any Character from 192 up
     *  read back as a different one.  The UTF-8 spelling still reads.
     */
    check_integer("$\xE9 asInteger", 233);
    check_integer("$\xC3\xA9 asInteger", 233);
    check_integer("$\xFF asInteger", 255);
    check_integer("(Compiler evaluate: (Character value: 233) storeString) "
                  "asInteger", 233);
    check_integer("(Compiler evaluate: (Character value: 255) storeString) "
                  "asInteger", 255);

    /*
     *  B28: a NUL in the source is read, not silently taken as its end.
     *
     *  The seam from the image handed the compiler a C string, so a String
     *  holding a NUL was compiled up to it and no further: `3 + 4 <NUL>
     *  + 100' answered 7.  Inside a string literal it is data and the
     *  literal round-trips through storeString; outside one it is refused
     *  by name.  These go through Compiler evaluate: because a C string
     *  literal in this file cannot carry a NUL either.
     */
    check_boolean("[:x | (Compiler evaluate: x storeString) = x] value: "
                  "(String with: (Character value: 0) with: $a)", 1);
    check_integer("(Compiler evaluate: (String with: $' with: "
                  "(Character value: 0) with: $a with: $')) size", 2);
    check_string("[Compiler evaluate: ('3 + 4 ', (String with: "
                 "(Character value: 0)), ' + 100')] on: Error do: "
                 "[:e | e messageText]",
                 "line 1: a NUL byte outside a string literal");

    /*
     *  B29: a pop-and-store counts as a pop in the frame estimate.
     *
     *  Bytecodes 96..111 were tested after the `b <= 119' branch that
     *  counts pushes, so every short assignment in statement position
     *  added two slots to the frame; a method of 125 assignments was
     *  refused as needing 503 slots.  Twenty temporaries and four stores
     *  need twenty-one: the stack never holds more than the one value
     *  being stored.
     */
    {
        st_compile_context  ctx;
        st_compiled_code    code;

        k = (size_t) snprintf(expression, sizeof expression, "foo | ");
        for (i = 1; i <= 20; ++i)
            k += (size_t) snprintf(expression + k, sizeof expression - k,
                                   "t%u ", (unsigned) i);
        snprintf(expression + k, sizeof expression - k,
                 "| t1 := 3. t1 := 4. t1 := 5. t1 := 6");
        fill_compile_context(&ctx);
        ++st_test_checks;
        if (COMPILE_to_bytecodes(expression, &ctx, &code) != 0) {
            ++st_test_failures;
            printf("  FAIL the twenty-temporary method was refused: %s\n",
                   code.error);
        }  else if (code.frame_slots != 21) {
            ++st_test_failures;
            printf("  FAIL twenty temporaries and four stores were given "
                   "%u frame slots, want 21\n", code.frame_slots);
        }
    }
    /*
     *  And a hundred and fifty of them run, in a frame the estimate now
     *  sizes at two slots rather than three hundred.  (Not the audit's
     *  250: eight characters each and the expression buffer is 2000.)
     */
    k = (size_t) snprintf(expression, sizeof expression, "| a | ");
    for (i = 0; i < 150; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "a := 1. ");
    snprintf(expression + k, sizeof expression - k, "^a");
    check_integer(expression, 1);

    /*
     *  B30: a brace array is built by bytecode 138, one pass, no literals.
     *
     *  It was `Array new: n' and an at:put: per element, which spent a
     *  literal on every index from 3 up and compiled the elements twice
     *  -- 2^depth times for nested braces, 68 seconds for 22 deep.  Now
     *  eight strings are eight literals and no SmallIntegers, 62 strings
     *  compile, 127 elements is the operand's ceiling, and the deep brace
     *  takes no time worth measuring.
     */
    check_integer("{1. 2. 3} size", 3);
    check_integer("{} size", 0);
    check_string("{1. {2. 3}. 4} printString", "(1 (2 3 ) 4 )");
    check_string("| a b | a := 0. b := {a := 5. a + 1. "
                 "[a > 3] whileTrue: [a := a - 1]. {a. {}}}. "
                 "^(Array with: b with: a) printString",
                 "((5 6 nil (3 () ) ) 3 )");
    check_integer("Object compile: 'zzB30 ^ {''s1''. ''s2''. ''s3''. "
                  "''s4''. ''s5''. ''s6''. ''s7''. ''s8''}'. "
                  "^((Object compiledMethodAt: #zzB30) literals "
                  "select: [:l | l isKindOf: SmallInteger]) size "
                  "+ (nil zzB30 size * 100)", 800);
    /*
     *  Through Compiler evaluate:, because the elements sit on the stack
     *  until the 138 takes them and the context evaluate() hands a doIt
     *  here has 64 slots; the image sizes its own contexts from the
     *  method's frame.
     */
    k = (size_t) snprintf(expression, sizeof expression,
                          "Compiler evaluate: '{");
    for (i = 1; i <= 62; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "''s%u''. ", (unsigned) i);
    snprintf(expression + k, sizeof expression - k, "''last''} size'");
    check_integer(expression, 63);
    k = (size_t) snprintf(expression, sizeof expression,
                          "Compiler evaluate: '{");
    for (i = 1; i <= 127; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "1. ");
    snprintf(expression + k, sizeof expression - k, "} size'");
    check_integer(expression, 127);
    k = (size_t) snprintf(expression, sizeof expression, "{");
    for (i = 1; i <= 128; ++i)
        k += (size_t) snprintf(expression + k, sizeof expression - k,
                               "1. ");
    snprintf(expression + k, sizeof expression - k, "} size");
    check_refused(expression, "at most 127 elements");
    {
        clock_t     started = clock();
        double      seconds;

        k = 0;
        for (i = 0; i < 22; ++i)
            expression[k++] = '{';
        expression[k++] = '1';
        for (i = 0; i < 22; ++i)
            expression[k++] = '}';
        snprintf(expression + k, sizeof expression - k, " size");
        check_integer(expression, 1);
        seconds = (double) (clock() - started) / CLOCKS_PER_SEC;
        ++st_test_checks;
        if (seconds > 2.0) {
            ++st_test_failures;
            printf("  FAIL a 22-deep brace took %.1f seconds to compile\n",
                   seconds);
        }
    }

    /*
     *  B31: what 1983 refuses, this compiler refuses.
     *
     *  Assignment to a method argument; a duplicate temporary, against a
     *  temporary or an argument, in a method or in a block; a statement
     *  after a return; a comment with no closing quote, which used to
     *  swallow the rest of the method; a literal array with no closing
     *  parenthesis, which used to swallow the rest as symbols.  And
     *  `self := 5' no longer names `self' as undeclared, which put it in
     *  Undeclared for good.  What 1983 ALLOWS stays allowed: a block
     *  storing into its own argument, and `[:a | a | 2]', whose second
     *  `a' is an operand and not a redeclaration.
     */
    check_refused_method("zzArg: a a := 5. ^a", "cannot assign to argument 'a'");
    check_refused("| a a | ^a", "'a' is already declared");
    check_refused_method("zzDup2: a | a | ^a", "'a' is already declared");
    check_refused("[:a :a | a] value: 1 value: 2", "'a' is already declared");
    check_refused("[:a | | a | a] value: 1", "'a' is already declared");
    check_integer("[:a | a | 2] value: 1", 3);
    check_integer("[:x | x := x + 1. x] value: 1", 2);
    check_refused("^ 1. 3", "after a return");
    check_refused("[^ 1. 3] value", "after a return");
    check_refused("\"abc", "unterminated comment");
    check_integer("\"a \"\"quoted\"\" comment\" 3", 3);
    check_refused("#(1 2", "closing a literal array");
    {
        st_compile_context  ctx;
        st_compile_result   res;

        fill_compile_context(&ctx);
        /*
         *  Only the unassignable half can be checked at this level: the
         *  bootstrap's lookup_global declares a name it has never seen,
         *  so nothing is undeclared to it.  The image-level check below
         *  covers what the field is FOR.
         */
        ++st_test_checks;
        if (COMPILE_method("doIt self := 5", &ctx, &res) == 0
         || res.undeclared[0] != '\0') {
            ++st_test_failures;
            printf("  FAIL 'self := 5': %s, undeclared '%s'\n",
                   res.error[0] ? res.error : "compiled", res.undeclared);
        }
    }
    check_boolean("[Compiler evaluate: 'self := 5'] on: Error do: "
                  "[:e | Undeclared includesKey: #self]", 0);

    /*
     *  B32: an infinity or a NaN stores as something that reads back.
     *
     *  They printed as `inf' and `nan', and Number>>storeOn: prints, so
     *  their storeString read back as an undeclared variable -- nil, plus
     *  `inf' in Undeclared.  They store as the expressions that make them
     *  now, an Array holding one falls back from the literal form, and
     *  `2r1e3000' is refused as `1e400' already was.
     */
    check_refused("2r1e3000", "too large for a Float");
    check_string("(1.0e308 * 10) storeString", "Float infinity");
    check_string("(1.0e308 * 10) negated storeString",
                 "Float infinity negated");
    check_string("Float nan storeString", "Float nan");
    check_string("1.5 storeString", "1.5");
    check_boolean("(Compiler evaluate: (1.0e308 * 10) storeString) "
                  "= (1.0e308 * 10)", 1);
    check_boolean("(Compiler evaluate: Float nan storeString) isNaN", 1);
    check_boolean("Float infinity isLiteral", 0);
    check_boolean("1.5 isLiteral", 1);
    check_boolean("(Compiler evaluate: (Array with: Float infinity with: 1.5)"
                  " storeString) first = Float infinity", 1);
    check_boolean("[Compiler evaluate: '2r1e3000'] on: Error do: "
                  "[:e | Undeclared includesKey: #inf]", 0);

    test_dialect = saved;
}

/*
 *  Bugs3.md: the object memory and the image file.
 */
static void
test_bugs3_om(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B8: dropping a chain of objects does not recurse on the C stack.
     *
     *  OM_deallocate released an object's fields from inside itself, one C
     *  frame pair per link, so a linked list of 400,000 Arrays let go in a
     *  method was a segfault in every no-worker mode -- which is this
     *  harness, -bootstrap, -eval and -run, every image build and every
     *  doctest.  The free is a worklist now, and this is the audit's own
     *  program at five hundred thousand links; test_om_mt.c drops three
     *  million by hand.  The trailing allocations are the audit's too:
     *  they make sure the memory is still usable after the drop.
     */
    check_string("| a b | a := Array new: 1. "
                 "1 to: 500000 do: [:i | b := Array new: 1. b at: 1 put: a. "
                 "a := b]. "
                 "b := nil. a := nil. "
                 "1 to: 30000 do: [:i | Array new: 10]. "
                 "^'dropped in method'",
                 "dropped in method");

    /*
     *  B33, the C half: identityHash is thirty bits wide.
     *
     *  OM_identity_hash masked the allocation number to fourteen bits, the
     *  width of a 1983 oop, so a hundred thousand fresh objects had 16,384
     *  hashes between them and every identity-hashed collection past a few
     *  thousand elements was a linear scan -- and Object>>hash IS
     *  identityHash, so that was a Set of anything without a hash of its
     *  own.  Forty thousand rather than the audit's hundred thousand only
     *  because a Set that size, through the mixed probe Set>>findElementOrNil:
     *  now runs, is more bytecodes than one doIt gets here; forty thousand
     *  is still two and a half times what fourteen bits could hold.  The
     *  hash is still a SmallInteger, still the same for the life of the
     *  object, and stays one across a become: (test_om_mt.c holds it across
     *  a save and a reload).
     */
    check_integer("((1 to: 40000) collect: [:i | Object new identityHash]) "
                  "asSet size", 40000);
    check_boolean("| o | o := Object new. ^o identityHash = o identityHash",
                  1);
    check_boolean("Object new identityHash class == SmallInteger", 1);
    check_boolean("Object new identityHash < (1 bitShift: 30)", 1);
    check_boolean("| a b h | a := Array new: 1. b := Array new: 2. "
                  "h := a identityHash. a become: b. "
                  "^a identityHash = h and: [a size = 2]", 1);

    /*
     *  B10 and B58 are faults of the image file -- a snapshot written over
     *  its target in place, and a corrupt image followed rather than
     *  refused -- and need a file and a fresh memory to show.  Their
     *  checks are in test_om_mt.c: test_snapshot_never_destroys_the_old_image
     *  and test_corrupt_image_is_refused.
     */

    test_dialect = saved;
}

/*
 *  Bugs3.md: hashing, equality and the numeric conversions.
 *
 *  A note on the timing gates.  evaluate() above runs each expression for
 *  at most twenty million bytecodes and reports "did not finish" past that,
 *  so a Set fill written here IS a timing test: the quadratic fills Bugs3
 *  B33 measured -- five thousand round numbers in one bucket is twelve
 *  million probes -- cannot complete inside the budget, and the linear ones
 *  use a fraction of it.  No clock is read, so the checks do not flake
 *  under load.
 */
static void
test_bugs3_hashing(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B33: Float>>hash reads all sixty-four bits.
     *
     *  1983's read the first sixteen-bit word -- sign, exponent and four
     *  bits of mantissa -- so every Float between 0.5 and 1.0 hashed to one
     *  of sixteen values and a Set of twenty thousand Floats in (0, 1) took
     *  sixty-four seconds.  The integral rule survives: a Float with no
     *  fractional part hashes as the Integer it equals, and a Fraction as
     *  its Float.
     */
    check_integer("((1 to: 2000) collect: [:i | (i / 2001.0) hash]) asSet size",
                  2000);
    check_integer("((1 to: 2000) collect: [:i | (i * 0.001) hash]) asSet size",
                  2000);
    check_integer("| s | s := Set new. 1 to: 3000 do: [:i | s add: i / 3001.0]. "
                  "^s size", 3000);
    check_integer("| d | d := Dictionary new. "
                  "1 to: 3000 do: [:i | d at: i / 3001.0 put: i]. "
                  "^d at: 1500 / 3001.0", 1500);
    check_boolean("1 hash = 1.0 hash", 1);
    check_boolean("(2 raisedTo: 70) hash = (2 raisedTo: 70) asFloat hash", 1);
    check_boolean("0.5 hash = (1/2) hash", 1);
    check_boolean("-0.0 hash = 0 hash", 1);
    check_boolean("1.5 hash = -1.5 hash", 0);

    /*
     *  B33: Integer>>hash for a LargeInteger reads every byte.
     *
     *  1983's read the top byte and the bottom byte: 256 values for a run
     *  of consecutive numbers, and eighty-eight seconds for a Set of five
     *  thousand of them.  The number is built once outside the loop
     *  because `2 raisedTo: 70' is LargeInteger multiplication in
     *  Smalltalk and costs more than the hash being measured.
     */
    check_integer("| big | big := 2 raisedTo: 70. "
                  "^((1 to: 2000) collect: [:i | (big + i) hash]) asSet size",
                  2000);
    check_integer("| s big | big := 2 raisedTo: 70. s := Set new. "
                  "1 to: 3000 do: [:i | s add: big + i]. ^s size", 3000);
    check_boolean("(2 raisedTo: 70) hash = (2 raisedTo: 70) negated hash", 0);

    /*
     *  B33: Date, Rectangle and Point.
     *
     *  Date's hash shifted the year by three and xor-ed the day over it,
     *  510 values for 5,000 consecutive days.  Rectangle's xor-ed an origin
     *  and a corner that move together, 58 values for 5,000 rectangles of
     *  one shape.  Point's shifted x by two, so `i @ 0' used a quarter of a
     *  power-of-two table.  A Point with Float coordinates is equal to the
     *  Point with the Integer ones, and hashes with it.
     */
    check_integer("((1 to: 2000) collect: [:i | (Date fromDays: i) hash]) "
                  "asSet size", 2000);
    check_integer("| s | s := Set new. "
                  "1 to: 3000 do: [:i | s add: (Date fromDays: i)]. ^s size",
                  3000);
    check_integer("((1 to: 2000) collect: [:i | "
                  "(i @ i corner: (i + 5) @ (i + 7)) hash]) asSet size", 2000);
    check_integer("| s | s := Set new. 1 to: 3000 do: [:i | "
                  "s add: (i @ i corner: (i + 5) @ (i + 7))]. ^s size", 3000);
    check_integer("((1 to: 2000) collect: [:i | (i @ 0) hash]) asSet size",
                  2000);
    check_boolean("(1 @ 2) hash = (1.0 @ 2.0) hash", 1);

    /*
     *  B33: the probe loops mix the hash before choosing a bucket.
     *
     *  A Set's capacity is always a power of two and SmallInteger>>hash is
     *  the number, so every multiple of 65536 landed in one slot until the
     *  table outgrew 65536: twenty thousand of them took forty-seven
     *  seconds.  Set, Dictionary and IdentitySet each have their own copy
     *  of the loop and are each checked; a Dictionary is also read back,
     *  because a probe that stores by one arithmetic and finds by another
     *  would fill happily and answer `key not found'.
     */
    check_integer("| s | s := Set new. 1 to: 5000 do: [:i | s add: i * 65536]. "
                  "^s size", 5000);
    check_integer("| s | s := Set new. "
                  "1 to: 5000 do: [:i | s add: (i bitShift: 40)]. ^s size", 5000);
    check_integer("| d | d := Dictionary new. "
                  "1 to: 5000 do: [:i | d at: i * 65536 put: i]. "
                  "^(d at: 4000 * 65536) + (d at: 65536)", 4001);
    check_integer("| s | s := IdentitySet new. "
                  "1 to: 5000 do: [:i | s add: i * 65536]. ^s size", 5000);
    check_boolean("| s | s := Set new. 1 to: 5000 do: [:i | s add: i * 65536]. "
                  "1 to: 5000 do: [:i | (s includes: i * 65536) ifFalse: [^false]]. "
                  "^(s includes: 65536 * 5001) not", 1);

    /*
     *  B33: Interval>>hash is constant in the Interval's length, and still
     *  agrees with the Array of its elements.
     *
     *  `#(1 2 3) = (1 to: 3)' is true, so the two must hash alike, and the
     *  shared hash walked every element -- a million for `(1 to: 1000000)'
     *  and two minutes without finishing for a Set of twenty thousand
     *  Intervals.  It walks thirty-two now and samples sixteen beyond that,
     *  and Interval computes the same sample arithmetically; the checks
     *  straddle the threshold, go backwards, step by three, cross zero and
     *  use Floats, which is the arm Interval hands back to the shared body.
     */
    check_boolean("#(1 2 3) hash = (1 to: 3) hash", 1);
    check_boolean("(1 to: 32) asArray hash = (1 to: 32) hash", 1);
    check_boolean("(1 to: 33) asArray hash = (1 to: 33) hash", 1);
    check_boolean("(1 to: 100 by: 3) asArray hash = (1 to: 100 by: 3) hash", 1);
    check_boolean("(100 to: 1 by: -1) asArray hash = (100 to: 1 by: -1) hash", 1);
    check_boolean("(-50 to: 50) asArray hash = (-50 to: 50) hash", 1);
    check_boolean("(0.5 to: 50.5) asArray hash = (0.5 to: 50.5) hash", 1);
    check_boolean("(1 to: 100000) hash = (1 to: 100000) asArray hash", 1);
    check_boolean("(Set with: (1 to: 100)) includes: (1 to: 100) asArray", 1);
    check_boolean("(Set with: (1 to: 100) asArray) includes: (1 to: 100)", 1);
    check_boolean("#(1 2 3) hash = #(1 99 3) hash", 0);
    check_integer("| s | s := Set new. 1 to: 3000 do: [:i | s add: (1 to: i)]. "
                  "^s size", 3000);

    /*
     *  B34: a collection that holds itself can be hashed, so a class can
     *  name TextConstants as a pool at run time.
     *
     *  Set>>hash xor-ed every element's hash and a Dictionary's elements
     *  are its values; TextConstants holds itself under #TextConstants and
     *  Smalltalk holds Smalltalk, so hashing either recursed until
     *  RecursionDepthExceeded, and 1983's Class>>sharing: -- which adds
     *  each pool to a Set -- failed for any class naming TextConstants.
     *  Dictionary hashes its keys now, Set and Array skip themselves, and
     *  Dictionary has the = its key-only hash is lawful for: two
     *  Dictionaries with the same values under different keys were equal.
     *  sharing: is sent to a class that already shares the pool, which
     *  walks the whole path and defines nothing new.
     */
    check_boolean("TextConstants hash class == SmallInteger", 1);
    check_boolean("Smalltalk hash class == SmallInteger", 1);
    check_integer("(Set new add: TextConstants; yourself) size", 1);
    check_boolean("[:a | a at: 1 put: a. a hash class == SmallInteger] "
                  "value: (Array new: 2)", 1);
    check_boolean("[:s | s add: s. s hash class == SmallInteger] value: Set new",
                  1);
    check_boolean("TextStyle sharing: 'TextConstants'", 0);
    check_boolean("(Dictionary new at: 1 put: 2; yourself) "
                  "= (Dictionary new at: 3 put: 2; yourself)", 0);
    check_boolean("(Dictionary new at: 1 put: 2; yourself) "
                  "= (Dictionary new at: 1 put: 2; yourself)", 1);
    check_boolean("(Dictionary new at: 1 put: 2; yourself) hash "
                  "= (Dictionary new at: 1 put: 2; yourself) hash", 1);
    check_boolean("(Dictionary new at: 1 put: 2; yourself) "
                  "= (Dictionary new at: 1 put: 3; yourself)", 0);
    /*
     *  And the bootstrap records a class's pools in sharedPools, so that
     *  definition and TonelWriter can write the clause back.  TextStyle is
     *  a 1983 chunk-file class with `poolDictionaries: 'TextConstants'';
     *  Object shares nothing.
     */
    check_integer("TextStyle sharedPools size", 1);
    check_boolean("TextStyle sharedPools includes: TextConstants", 1);
    check_boolean("TextStyle definition includesSubstring: "
                  "'poolDictionaries: ''TextConstants '''", 1);
    check_integer("Object sharedPools size", 0);

    /*
     *  B35: the two classes whose = was structural and whose hash was not.
     */
    check_integer("(Set new add: (MethodDescription whichClass: Object "
                  "selector: #yourself); add: (MethodDescription whichClass: "
                  "Object selector: #yourself); yourself) size", 1);
    check_boolean("(CharacterBlock stringIndex: 3 character: $a topLeft: 0@0 "
                  "extent: 5@7) hash = (CharacterBlock stringIndex: 3 "
                  "character: $a topLeft: 10@3 extent: 5@7) hash", 1);

    /*
     *  B36: a comparison between a Float and an exact number is exact.
     *
     *  retry:coercing: rounded the Integer or Fraction to a double first,
     *  so 2^53 + 1 was equal to 2^53 asFloat, SmallInteger maxVal to its
     *  own asFloat, 1/3 to (1/3) asFloat, and every Integer past 1.8e308
     *  to infinity -- and not below it.  The Set of three has two elements
     *  because (2^53 + 1) asFloat IS 2^53, correctly rounded, and 2^53 is
     *  already there; before, it had two for the wrong reason.
     */
    check_boolean("9007199254740993 = 9007199254740992.0", 0);
    check_boolean("9007199254740993 > 9007199254740992.0", 1);
    check_boolean("SmallInteger maxVal = SmallInteger maxVal asFloat", 0);
    check_boolean("SmallInteger maxVal < SmallInteger maxVal asFloat", 1);
    check_boolean("(1/3) = (1/3) asFloat", 0);
    check_boolean("(1/3) > (1/3) asFloat", 1);
    check_boolean("(10 raisedTo: 400) = Float infinity", 0);
    check_boolean("(10 raisedTo: 400) < Float infinity", 1);
    check_boolean("Float infinity > (10 raisedTo: 400)", 1);
    check_boolean("Float infinity negated < (10 raisedTo: 400) negated", 1);
    check_boolean("Float nan = 1", 0);
    check_boolean("Float nan ~= 1", 1);
    check_boolean("1 < Float nan", 0);
    check_boolean("(1/2) = 0.5", 1);
    check_boolean("0.5 = (1/2)", 1);
    check_boolean("1 = 1.0", 1);
    check_boolean("3 < 3.5", 1);
    check_boolean("1.0e22 = (10 raisedTo: 22)", 1);
    check_boolean("1.0e23 = (10 raisedTo: 23)", 0);
    check_boolean("((2 raisedTo: 53) + 1) = ((2 raisedTo: 53) + 1) asFloat", 0);
    check_integer("(Set with: (2 raisedTo: 53) with: (2 raisedTo: 53) + 1 "
                  "with: ((2 raisedTo: 53) + 1) asFloat) size", 2);
    check_string("0.1 asExactFraction printString",
                 "(3602879701896397/36028797018963968)");
    check_string("-2.5 asExactFraction printString", "(-5/2)");
    check_integer("3.0 asExactFraction", 3);

    /*
     *  B37: LargePositiveInteger>>asFloat rounds once, to nearest, ties to
     *  even.  The four values are the finding's, against Python's float();
     *  the three after them sit exactly on, just above and just below a
     *  tie in the fifty-fourth bit, where ties-to-even is the whole
     *  question.
     */
    check_string("35249751169645885018 asFloat printString",
                 "3.5249751169645883e19");
    check_string("5527461779710717517408 asFloat printString",
                 "5.527461779710718e21");
    check_string("-235876359782728832226947132462 asFloat truncated printString",
                 "-235876359782728846121470263296");
    check_string("888821955897402360796333836200876596023 asFloat truncated "
                 "printString",
                 "888821955897402289882734643824384016384");
    check_boolean("(((2 raisedTo: 52) + 1) * (2 raisedTo: 20) + (2 raisedTo: 19)) "
                  "asFloat truncated = (((2 raisedTo: 52) + 2) * (2 raisedTo: 20))",
                  1);
    check_boolean("(((2 raisedTo: 52) + 1) * (2 raisedTo: 20) + (2 raisedTo: 19) + 1) "
                  "asFloat truncated = (((2 raisedTo: 52) + 2) * (2 raisedTo: 20))",
                  1);
    check_boolean("(((2 raisedTo: 52) + 1) * (2 raisedTo: 20) + (2 raisedTo: 19) - 1) "
                  "asFloat truncated = (((2 raisedTo: 52) + 1) * (2 raisedTo: 20))",
                  1);
    check_string("(2 raisedTo: 62) negated asFloat printString",
                 "-4.611686018427388e18");
    check_string("(1/3) asFloat printString", "0.3333333333333333");

    /*
     *  B38: Float>>rounded does not add a half first.
     */
    check_string("0.49999999999999994 rounded printString", "0");
    check_string("-0.49999999999999994 rounded printString", "0");
    check_string("4503599627370497.0 rounded printString", "4503599627370497");
    check_string("2.5 rounded printString", "3");
    check_string("-2.5 rounded printString", "-3");
    check_string("1.5e30 rounded printString", "1499999999999999889089448902656");
    check_string("(1/2) rounded printString", "1");
    check_string("(-1/2) rounded printString", "-1");

    /*
     *  B39: ln, log:, sqrt and log of a LargeInteger past 1e308, and a
     *  base-ten logarithm that counts digits exactly.
     */
    check_string("((2 raisedTo: 1100) log: 2) printString", "1100.0");
    check_string("(2 raisedTo: 1100) ln printString", "762.4618986159398");
    check_string("(2 raisedTo: 1100) sqrt printString", "3.6855101804897865e165");
    check_string("(2 raisedTo: 1100) log printString", "331.13299523037927");
    check_string("1000 log printString", "3.0");
    check_string("1000.0 log printString", "3.0");
    check_string("0.001 log printString", "-3.0");
    check_string("(1000 log: 10) printString", "3.0");
    check_string("(1024 log: 2) printString", "10.0");
    check_string("(1000 log: 3) printString", "6.287709822868153");
    check_string("[0 log] on: Error do: [:e | e messageText]",
                 "ln is defined only for positive numbers");

    /*
     *  B40: gcd: and lcm: with a zero.
     */
    check_integer("12 gcd: 0", 12);
    check_integer("0 gcd: 12", 12);
    check_integer("0 gcd: 0", 0);
    check_integer("12 gcd: 18", 6);
    check_integer("4 lcm: 0", 0);
    check_integer("0 lcm: 0", 0);
    check_integer("4 lcm: 6", 12);
    check_boolean("((2 raisedTo: 70) gcd: 0) = (2 raisedTo: 70)", 1);

    /*
     *  B41: a base outside 2..36 is refused by name, on both the
     *  SmallInteger and the LargeInteger path; and -0.0 abs is 0.0.
     */
    check_string("[40 printString: 37] on: Error do: [:e | e messageText]",
                 "a number can be printed in a base from 2 to 36, not 37");
    check_string("[12 printString: 1] on: Error do: [:e | e messageText]",
                 "a number can be printed in a base from 2 to 36, not 1");
    check_string("[(2 raisedTo: 70) printString: 0] on: Error do: [:e | e messageText]",
                 "a number can be printed in a base from 2 to 36, not 0");
    check_string("255 printString: 16", "FF");
    check_string("-255 printString: 36", "-73");
    check_string("(2 raisedTo: 70) printString: 16", "400000000000000000");
    check_string("-0.0 abs printString", "0.0");
    check_string("-3.5 abs printString", "3.5");
    check_boolean("Float nan abs isNaN", 1);

    test_dialect = saved;
}

/*  access, unlink and rmdir, for the restart check below.  */
#include <unistd.h>

/*
 *  Bugs3.md B20: a restarted image appends to its changes file rather than
 *  writing over what the session before it appended.
 *
 *  This one cannot be asked of the image this test builds in-process,
 *  because the fault is in what a SAVED image remembers: the -o path wrote
 *  the image with its changes stream open, so the page buffer and the
 *  File's cached last page number went into the image as they stood, and
 *  every session that resumed it took setToEnd as the end the buffer
 *  remembered.  So this drives the real binary the way a person does --
 *  build an image with one method compiled into it, run it once compiling
 *  a second, run it AGAIN from the same image compiling a third -- and
 *  reads the changes file back: all three records must be there.  Before
 *  the fix the second session wrote over the first's record.
 *
 *  The sessions run under -serve with a startup that evaluates the
 *  argument, which exits when the expression has been evaluated; -run
 *  keeps the display loop going and never comes back.  Skipped, saying so,
 *  when ./st2026 is not beside the test -- the Makefile copies it there
 *  after every build, so that is a build that was not made rather than a
 *  fault to hide.
 */
static void
check_changes_file_survives_a_restart(void)
{
    static const char *const startup =
        "Compiler evaluate: (Smalltalk arguments isEmpty"
        " ifTrue: ['nil'] ifFalse: [Smalltalk arguments first])";
    char        dir[] = "/tmp/st2026-bugs3-b20-XXXXXX";
    char        image[256];
    char        changes[256];
    char        command[2048];
    char       *text;
    long        length;
    FILE       *f;
    int         ok;

    ++st_test_checks;
    if (access(st_test_binary(), X_OK) != 0) {
        if (getenv("ST2026_BIN")) {
            ++st_test_failures;
            printf("  FAIL no st2026 binary at %s\n", st_test_binary());
        } else
            printf("  (skipping the changes-file restart check: no st2026)\n");
        return;
    }
    if (!mkdtemp(dir)) {
        ++st_test_failures;
        printf("  FAIL cannot make a scratch directory for the restart check\n");
        return;
    }
    snprintf(image, sizeof image, "%s/b20.im", dir);
    snprintf(changes, sizeof changes, "%s/b20.im.changes", dir);
    snprintf(command, sizeof command,
             "\"$ST2026\" -bootstrap -profile " PROFILE " -startup \"%s\""
             " -eval \"Object compile: 'zzBootA ^ 42' classified: 'b20'\""
             " -o %s >/dev/null 2>&1", startup, image);
    ok = system(command) == 0;
    if (ok) {
        snprintf(command, sizeof command,
                 "\"$ST2026\" -serve %s -workers 1"
                 " \"Object compile: 'zzBootB ^ 43' classified: 'b20'\""
                 " >/dev/null 2>&1", image);
        (void) system(command);
        snprintf(command, sizeof command,
                 "\"$ST2026\" -serve %s -workers 1"
                 " \"Object compile: 'zzBootC ^ 44' classified: 'b20'\""
                 " >/dev/null 2>&1", image);
        (void) system(command);
    }
    text = NULL;
    length = 0;
    f = ok ? fopen(changes, "rb") : NULL;
    if (f) {
        if (fseek(f, 0, SEEK_END) == 0 && (length = ftell(f)) > 0
         && fseek(f, 0, SEEK_SET) == 0
         && (text = malloc((size_t) length + 1)) != NULL) {
            length = (long) fread(text, 1, (size_t) length, f);
            text[length] = '\0';
        }
        fclose(f);
    }
    if (!text || !strstr(text, "zzBootA ^ 42") || !strstr(text, "zzBootB ^ 43")
     || !strstr(text, "zzBootC ^ 44")) {
        ++st_test_failures;
        printf("  FAIL the changes file of a restarted image should hold all"
               " three methods; it holds:\n%s\n", text ? text : "(nothing)");
    }
    free(text);
    unlink(image);
    unlink(changes);
    rmdir(dir);
}

/*
 *  Bugs3.md: collections, streams, dates and files -- and the two exception
 *  faults that hung or double-ran, which are library code in the same
 *  packages.
 */
static void
test_bugs3_collections(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B4: `on: 3 do:' -- any guard that is not an exception class -- hung
     *  the process for ever.  Asking 3 whether it handles the exception
     *  was a doesNotUnderstand, itself a signal, whose search came back
     *  through the same still-active frame and asked 3 again.  The frame
     *  is out of service while its guard is asked, so the fault goes
     *  outward; Object>>handles: gives it a sentence; and the next
     *  expression runs.  evaluate() has a bytecode budget, so a hang here
     *  would fail as "did not finish" rather than hold the test.
     */
    check_string("[[Error new signal: 'x'] on: 3 do: [:e | 'inner']] "
                 "on: Error do: [:e | e messageText]",
                 "3 cannot be the guard of an on:do: -- it is not an exception class");
    check_string("[[Error new signal: 'x'] on: #foo do: [:e | 'inner']] "
                 "on: Error do: [:e | 'reached']", "reached");
    check_integer("([[Error new signal: 'x'] on: 'str' do: [:e | 0]] "
                  "on: Error do: [:e | 41]) + 1", 42);
    check_string("[Error new signal: 'x'] on: Error do: [:e | 'caught']", "caught");
    check_string("[[Error new signal: 'x'] on: nil do: [:e | 'inner']] "
                 "on: Error do: [:e | 'outer']", "outer");

    /*
     *  B18: an ensure: block that raised, or returned non-locally, ran
     *  twice, and the second raise escaped the handler that caught the
     *  first.  The normal path ran the block with the frame still armed;
     *  the unwind through that frame found it and ran it again.  The log
     *  says what ran and how often.
     */
    check_string("| log r | log := OrderedCollection new. "
                 "r := [[log add: #body. 1] ensure: [log add: #ensure. "
                 "Error new signal: 'in ensure']] "
                 "on: Error do: [:e | log add: e messageText. e return: 9]. "
                 "^(log asArray -> r) printString",
                 "(body ensure 'in ensure' )->9");
    /*
     *  The non-local return is judged by its side effect, in a global,
     *  and not by what the expression answers.  What it answers is a
     *  finding of its own, outside this list: a ^ through an ensure: from
     *  a doIt that ST_interp_run drives directly -- this evaluate(), or
     *  -eval -- answers a MethodContext, or falls off the end when the
     *  doIt has no sender (primitive 246 refuses to return from it); under
     *  a scheduled process it answers what it should.  The log is what
     *  B18 is about: before the fix it read (1 2 2).
     */
    evaluate("Smalltalk at: #ZzBugs3Log put: OrderedCollection new. "
             "[(Smalltalk at: #ZzBugs3Log) add: 1. 1] "
             "ensure: [(Smalltalk at: #ZzBugs3Log) add: 2. ^#nlr]. ^#fell");
    check_string("(Smalltalk at: #ZzBugs3Log) asArray printString", "(1 2 )");
    check_integer("| n | n := 0. [1] ensure: [n := n + 1]. ^n", 1);
    check_string("| log | log := OrderedCollection new. "
                 "[[[Error new signal: 'x'] ensure: [log add: 2]] ensure: [log add: 3]] "
                 "on: Error do: [:e | e return: nil]. ^log asArray printString",
                 "(2 3 )");
    /*  ifCurtailed: was right, and must stay right.  */
    check_string("| log | log := OrderedCollection new. "
                 "[[log add: #body. Error new signal: 'boom'] "
                 "ifCurtailed: [log add: #curtailed]] on: Error do: [:e | e return: nil]. "
                 "^log asArray printString", "(body curtailed )");

    /*
     *  B14: `(1 to: 10 by: 0) do:' never terminated.  Refused where the
     *  Interval is made, which every spelling goes through.
     */
    check_string("[(1 to: 10 by: 0) do: [:i | i]. 'ran'] on: Error do: [:e | e messageText]",
                 "an Interval cannot have a step of zero");
    check_string("[1 to: 10 by: 0] on: Error do: [:e | 'refused']", "refused");
    check_integer("(1 to: 10 by: 3) size", 4);
    check_string("(10 to: 1 by: -3) asArray printString", "(10 7 4 1 )");

    /*
     *  B42: Dictionary copy shared its Associations with the original, so
     *  a store into the copy was a store into the original; select: and
     *  reject: added the receiver's own Associations; the library's `,'
     *  began with copy and so modified its receiver.
     */
    check_integer("| d d2 | d := Dictionary new. d at: #k put: 1. "
                  "d2 := d copy. d2 at: #k put: 2. ^d at: #k", 1);
    check_integer("| d d2 | d := Dictionary new. d at: #k put: 1. "
                  "d2 := d select: [:x | true]. d2 at: #k put: 99. ^d at: #k", 1);
    check_integer("| d d2 | d := Dictionary new. d at: #k put: 1. "
                  "d2 := d reject: [:x | false]. d2 at: #k put: 99. ^d at: #k", 1);
    check_integer("| a b c | a := Dictionary new. a at: 1 put: 1. "
                  "b := Dictionary new. b at: 1 put: 2. c := a , b. ^(a at: 1) * 10 + (c at: 1)",
                  12);
    check_integer("| d d2 | d := IdentityDictionary new. d at: #k put: 1. "
                  "d2 := d copy. d2 at: #k put: 2. ^d at: #k", 1);
    check_integer("| d d2 | d := IdentityDictionary new. d at: #k put: 1. "
                  "d2 := d shallowCopy postCopy. d2 at: #k put: 2. ^d at: #k", 1);

    /*  B43: Bag copy shared the Bag's Dictionary.  */
    check_integer("| b b2 | b := Bag with: 1. b2 := b copy. b2 add: 2. ^b size", 1);
    check_integer("| b b2 | b := Bag with: 1. b2 := b copy. b2 remove: 1. ^b size", 1);

    /*
     *  B44: IdentityDictionary at: nil put: made a ghost -- counted by
     *  size, found by nothing, and a second store made size 0.  nil is
     *  refused as a key with a sentence; a Dictionary still holds it.
     */
    check_string("[IdentityDictionary new at: nil put: 1] on: Error do: [:e | e messageText]",
                 "an IdentityDictionary cannot hold nil as a key; a Dictionary can");
    check_integer("| d | d := IdentityDictionary new. "
                  "[d at: nil put: 1] on: Error do: [:e | nil]. ^d size", 0);
    check_boolean("IdentityDictionary new includesKey: nil", 0);
    check_string("IdentityDictionary new at: nil ifAbsent: ['absent']", "absent");
    check_integer("(IdentityDictionary new at: #a put: 1; yourself) size", 1);
    check_integer("(Dictionary new at: nil put: 7; yourself) at: nil", 7);

    /*
     *  B45: a SortedCollection took addFirst: and its relatives and broke
     *  its order; and every copy made through `species new:' -- copyFrom:to:
     *  and so shallowCopy, first:, allButFirst; reverse; `,'; copyWithout:
     *  -- had the default block instead of the receiver's.  Each copy is
     *  judged by where its next add: lands.
     */
    check_string("| s | s := SortedCollection withAll: #(3 1 2). "
                 "^(Array with: ([s addFirst: 9. 0] on: Error do: [:e | 1])"
                 " with: ([s addLast: 0. 0] on: Error do: [:e | 1])"
                 " with: ([s addAllFirst: #(9 8). 0] on: Error do: [:e | 1])"
                 " with: s asArray) printString",
                 "(1 1 1 (1 2 3 ) )");
    check_string("| s | s := SortedCollection withAll: #(3 1 2). "
                 "^(Array with: ([s addAllLast: #(0). 0] on: Error do: [:e | 1])"
                 " with: ([s add: 9 before: 1. 0] on: Error do: [:e | 1])"
                 " with: ([s add: 9 after: 1. 0] on: Error do: [:e | 1])"
                 " with: s asArray) printString",
                 "(1 1 1 (1 2 3 ) )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^((s copyFrom: 1 to: 2) add: 5; yourself) asArray printString", "(5 3 2 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^(s shallowCopy add: 0; yourself) asArray printString", "(3 2 1 0 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^((s first: 2) add: 5; yourself) asArray printString", "(5 3 2 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^(s allButFirst add: 5; yourself) asArray printString", "(5 2 1 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^((s , #(7)) add: 5; yourself) asArray printString", "(7 5 3 2 1 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^((s copyWithout: 2) add: 5; yourself) asArray printString", "(5 3 1 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^(s reverse add: 5; yourself) asArray printString", "(1 2 3 5 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^s reverse reverse asArray printString", "(3 2 1 )");
    /*  copy, select: and copyWith: were right, and must stay right.  */
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^(s copy add: 5; yourself) asArray printString", "(5 3 2 1 )");
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^((s select: [:x | x > 1]) add: 5; yourself) asArray printString", "(5 3 2 )");

    /*
     *  B46: a ReadStream over an OrderedCollection failed on every method
     *  that builds a result, and a WriteStream on one could not nextPut:,
     *  because `OrderedCollection new: n' is empty and refuses at:put:
     *  past its end.  A WriteStream grows an OrderedCollection by addLast:
     *  now, and a ReadStream copies its run of elements.
     */
    check_string("(ReadStream on: (OrderedCollection withAll: #(1 2 3))) upToEnd printString",
                 "an OrderedCollection(1 2 3 )");
    check_string("((ReadStream on: (OrderedCollection withAll: #(1 2 3))) next: 2) printString",
                 "an OrderedCollection(1 2 )");
    check_string("| r | r := ReadStream on: (OrderedCollection withAll: #(1 2 3)). "
                 "r next: 2. ^(r next: 5) printString, ' ', r atEnd printString",
                 "an OrderedCollection(3 ) true");
    check_string("((ReadStream on: (OrderedCollection withAll: #(1 2 3))) upTo: 2) printString",
                 "an OrderedCollection(1 )");
    check_string("(ReadStream on: (OrderedCollection with: $a with: Character lf with: $b)) "
                 "nextLine printString", "an OrderedCollection($a )");
    check_string("((WriteStream on: OrderedCollection new) nextPut: 1; nextPut: 2; "
                 "nextPutAll: #(3 4); contents) printString", "an OrderedCollection(1 2 3 4 )");
    check_string("((WriteStream with: (OrderedCollection with: 0)) nextPut: 1; contents) "
                 "printString", "an OrderedCollection(0 1 )");
    check_string("| w | w := ReadWriteStream on: OrderedCollection new. "
                 "w nextPut: 7; nextPut: 8; reset. ^w upToEnd printString",
                 "an OrderedCollection(7 8 )");
    check_string("[(WriteStream on: SortedCollection new) nextPut: 1. 'took it'] "
                 "on: Error do: [:e | 'refused']", "refused");
    /*  And the streams that worked keep working, index-aware or not.  */
    check_string("(ReadStream on: (1 to: 5)) upToEnd printString", "(1 2 3 4 5 )");
    check_string("(ReadStream on: 'hello world') next: 30", "hello world");
    check_string("(ReadStream on: 'hello world') next: 3", "hel");
    check_string("(ReadStream on: 'hello world') upToEnd", "hello world");
    check_string("| r | r := ReadStream on: 'hello world'. r next: 6. ^r upToEnd", "world");
    check_string("(ReadStream on: #sym) upToEnd", "sym");
    check_string("(ReadStream on: 'abc' from: 2 to: 3) upToEnd", "bc");
    check_integer("((ReadStream on: 'abc') next: -1) size", 0);

    /*
     *  B47: deepCopy of anything holding a block took 47 seconds and
     *  788 MB and then failed, because the closure's outer context reaches
     *  the whole image.  Blocks, contexts, classes, methods, processes and
     *  semaphores answer themselves; a nested collection is still copied
     *  all the way down.  evaluate()'s budget turns the old behaviour into
     *  "did not finish".
     */
    check_integer("SortedCollection new deepCopy size", 0);
    check_string("| s | s := SortedCollection sortBlock: [:a :b | a > b]. s addAll: #(3 1 2). "
                 "^(s deepCopy add: 5; yourself) asArray printString", "(5 3 2 1 )");
    check_boolean("[:x | x deepCopy == x] value: [:a :b | a > b]", 1);
    check_boolean("Object deepCopy == Object", 1);
    check_boolean("Object class deepCopy == Object class", 1);
    check_boolean("(Object >> #copy) deepCopy == (Object >> #copy)", 1);
    check_boolean("Processor activeProcess deepCopy == Processor activeProcess", 1);
    check_boolean("[:s | s deepCopy == s] value: Semaphore new", 1);
    check_boolean("| a b | a := Array with: (OrderedCollection with: 'x'). b := a deepCopy. "
                  "^(b first == a first) | (b first first == a first first)", 0);
    check_string("(Array with: (OrderedCollection with: 1 with: (Array with: 2))) "
                 "deepCopy printString", "(an OrderedCollection(1 (2 ) ) )");

    /*
     *  B49: `removeAll: self' removed half, `addAll: self' added four copies
     *  of three -- the enumeration walked over its own changes.  The
     *  argument is copied first when it is the receiver, in Collection and
     *  in the two OrderedCollection and SortedCollection overrides.
     */
    check_string("| oc | oc := OrderedCollection withAll: #(1 2 3 4). oc removeAll: oc. "
                 "^oc asArray printString", "()");
    check_string("| oc | oc := OrderedCollection withAll: #(1 2 3). oc addAll: oc. "
                 "^oc asArray printString", "(1 2 3 1 2 3 )");
    check_integer("| oc | oc := OrderedCollection withAll: #(1 2 3). oc addAllFirst: oc. ^oc size",
                  6);
    check_string("| s | s := SortedCollection withAll: #(1 2 3). s addAll: s. "
                 "^s asArray printString", "(1 1 2 2 3 3 )");
    check_integer("| s | s := Set withAll: #(1 2 3). s removeAll: s. ^s size", 0);
    check_integer("| b | b := Bag withAll: #(1 2 3). b addAll: b. ^b size", 6);
    check_integer("| b | b := Bag withAll: #(1 2 3). b removeAll: b. ^b size", 0);
    check_integer("| oc | oc := OrderedCollection withAll: #(1 2). ^(oc addAll: #(3 4)) size",
                  2);

    /*
     *  B20, the part that can be asked in-process: a CLOSED FileStream
     *  reopens to the file as it is now.  The stream below is closed, the
     *  file is grown past a page by another stream, and setToEnd on the
     *  first must land at the real end -- a fresh page and a fresh last
     *  page number, which is the mechanism the restart fix relies on.
     */
    {
        char    dir[] = "/tmp/st2026-bugs3-b20i-XXXXXX";

        if (mkdtemp(dir)) {
            char    expression[512];

            snprintf(expression, sizeof expression,
                     "| a b | a := FileStream fileNamed: '%s/f.txt'. "
                     "a nextPutAll: 'abc'. a close. "
                     "b := FileStream oldFileNamed: '%s/f.txt'. b setToEnd. "
                     "1 to: 600 do: [:i | b nextPut: $x]. b close. "
                     "a setToEnd. ^a position", dir, dir);
            check_integer(expression, 603);
            snprintf(expression, sizeof expression,
                     "(FileStream oldFileNamed: '%s/f.txt') size", dir);
            check_integer(expression, 603);
            snprintf(expression, sizeof expression, "%s/f.txt", dir);
            unlink(expression);
            rmdir(dir);
        }
    }
    check_changes_file_survives_a_restart();

    test_dialect = saved;
}

/*
 *  Bugs3.md: streams, dates, files and the smaller collection faults.
 */
static void
test_bugs3_streams(void)
{
    int         saved = test_dialect;
    char        expression[1024];
    const char *scratch = "bugs3-streams-scratch.txt";
    FILE       *f;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B48: noon reads as noon and midnight as midnight.
     *
     *  Time class>>readFrom: added twelve for pm and left am alone, so on
     *  the twelve-hour clock it writes, 12 pm was hour 24 -- which
     *  fromSeconds: folds to midnight -- and 12 am stayed noon.  The
     *  storeString of noon evaluated to midnight, and 119 of the day's
     *  minutes did not survive printString and readFromString:.  What is
     *  not a time -- hour 25, minute 60, `garbage' -- read as some time or
     *  other; it is refused now, in words that quote the text.
     */
    check_integer("(Time readFromString: '12:00:00 pm') asSeconds", 43200);
    check_integer("(Time readFromString: '12:00:00 am') asSeconds", 0);
    check_integer("(Compiler evaluate: (Time fromSeconds: 43200) storeString) "
                  "asSeconds", 43200);
    check_integer("((0 to: 86399 by: 61) select: [:s | (Time readFromString: "
                  "(Time fromSeconds: s) printString) asSeconds ~= s]) size", 0);
    check_integer("(Time readFromString: '8AM') asSeconds", 28800);
    check_integer("(Time readFromString: '15:30') asSeconds", 55800);
    check_integer("(Time readFromString: '1:59:30 pm') asSeconds", 50370);
    check_boolean("[Time readFromString: '25:00'. false] on: Error do: [:e | "
                  "e messageText = 'not a time: ''25:00''']", 1);
    check_boolean("[Time readFromString: 'garbage'. false] on: Error do: "
                  "[:e | true]", 1);
    check_boolean("[Time readFromString: '8:60'. false] on: Error do: "
                  "[:e | true]", 1);
    check_boolean("[Time readFromString: '13:00 pm'. false] on: Error do: "
                  "[:e | true]", 1);

    /*
     *  B50: Random is 48 bits of state seeded so that no two are alike.
     *
     *  1983's held sixteen bits seeded from the low sixteen bits of the
     *  millisecond clock, so a thousand generators made in a loop were
     *  twenty distinct streams and every answer was a multiple of 1/65536.
     *  The generator is java.util.Random's, which is why a seed of 42 has
     *  a published first answer; the split multiply that keeps it in
     *  SmallInteger arithmetic is checked by that answer being exact.
     */
    check_integer("((1 to: 1000) collect: [:i | Random new next]) asSet size",
                  1000);
    check_boolean("| a b | a := Random new. b := Random new. ^a next = b next",
                  0);
    check_string("(Random seed: 42) next printString", "0.7275636800328681");
    check_string("| r | r := Random seed: 42. r next. ^r next printString",
                 "0.6832234717598454");
    check_integer("(Random seed: 42) nextBits: 32", 3124862261);
    check_boolean("(Random seed: 1) next = (Random seed: 1) next", 1);
    check_boolean("| r | r := Random seed: 7. ^((1 to: 1000) collect: [:i | "
                  "r between: 3 and: 5]) asSet size = 3", 1);
    check_boolean("| r | r := Random new. ^((1 to: 1000) select: [:i | | x | "
                  "x := r next. x < 0 or: [x >= 1]]) isEmpty", 1);
    check_integer("(Random new next: 3) size", 3);

    /*
     *  B51: a FileStream meets its end the way a ReadStream does.
     *
     *  next: past the end raised `Strings only store Characters' where a
     *  ReadStream answers what is there; skip: backwards raised `cannot
     *  skip -5' where a ReadStream clamps; position: past the end was
     *  refused as `cannot read page 1'.  A writer may still position past
     *  its end, because that is how a file is extended (B58 below).
     */
    f = fopen(scratch, "wb");
    if (f == NULL) {
        printf("  skipped: cannot write %s\n", scratch);
    } else {
        fputs("abc", f);
        fclose(f);
        /*
         *  readOnly on every one of these, and not only for the position:
         *  check that needs it: a stream that was never told a mode is a
         *  writer by 1983's default, and close on a writer SHORTENS the
         *  file to wherever its position is.  Without it the `skip: -5'
         *  check closed at position 0 and left an empty file for the
         *  next check to read.
         */
        snprintf(expression, sizeof expression,
                 "| s r | s := FileStream oldFileNamed: '%s'. s readOnly. "
                 "r := s next: 10. s close. ^r", scratch);
        check_string(expression, "abc");
        snprintf(expression, sizeof expression,
                 "| s r | s := FileStream oldFileNamed: '%s'. s readOnly; "
                 "skip: -5. r := s position. s close. ^r", scratch);
        check_integer(expression, 0);
        snprintf(expression, sizeof expression,
                 "| s r | s := FileStream oldFileNamed: '%s'. s readOnly; "
                 "skip: 10. r := s position. s close. ^r", scratch);
        check_integer(expression, 3);
        snprintf(expression, sizeof expression,
                 "| s | s := FileStream oldFileNamed: '%s'. s readOnly. "
                 "^[s position: 99. false] on: Error do: [:e | s close. true]",
                 scratch);
        check_boolean(expression, 1);
        snprintf(expression, sizeof expression,
                 "| s | s := FileStream oldFileNamed: '%s'. s readOnly. "
                 "^[s position: -1. false] on: Error do: [:e | s close. true]",
                 scratch);
        check_boolean(expression, 1);
        /*  And the file is still the three bytes it was.  */
        snprintf(expression, sizeof expression,
                 "(FileStream oldFileNamed: '%s') contentsOfEntireFile", scratch);
        check_string(expression, "abc");
        remove(scratch);
    }

    /*
     *  B51: an inverted range copies nothing, a negative count is refused
     *  by name, and copyFrom: with one argument is the tail.
     *
     *  copyFrom:to: asked the species for `stop - start + 1' elements,
     *  which for `#() allButFirst' is -1 and fails a primitive; `#(1 2 3)
     *  copyFrom: 2' found Object>>copyFrom:, which copies instance
     *  variables, and answered the whole array.
     */
    check_integer("#() allButFirst size", 0);
    check_integer("(#(1 2 3) allButFirst: 5) size", 0);
    check_boolean("(#(1 2 3) allButFirst: 5) class == Array", 1);
    check_integer("('abc' allButLast: 7) size", 0);
    check_boolean("[#(1 2 3) first: -1. false] on: Error do: [:e | "
                  "e messageText = 'a count of elements cannot be negative: -1']",
                  1);
    check_boolean("[#(1 2 3) last: -1. false] on: Error do: [:e | true]", 1);
    check_string("(#(1 2 3) copyFrom: 2) printString", "(2 3 )");
    check_string("'hello' copyFrom: 3", "llo");

    /*
     *  B51: a LinkedList refuses what broke it.
     *
     *  Adding the same Link twice pointed it at itself and size never
     *  returned; a non-Link went into the chain and the next walk was a
     *  doesNotUnderstand; at: indexed the list's own slots; copy shared one
     *  chain between two lists.
     */
    check_boolean("| l a | l := LinkedList new. a := Link new. l add: a. "
                  "^[l add: a. false] on: Error do: [:e | l size = 1]", 1);
    check_boolean("[LinkedList new add: 3. false] on: Error do: [:e | true]", 1);
    check_boolean("| l a b | l := LinkedList new. a := Link new. b := Link new. "
                  "l add: a; add: b. ^(l at: 1) == a and: [(l at: 2) == b]", 1);
    check_boolean("| l | l := LinkedList new. l add: Link new. "
                  "^[l at: 2. false] on: Error do: [:e | true]", 1);
    check_boolean("| l c | l := LinkedList new. l add: Link new; add: Link new. "
                  "c := l copy. c add: Link new. "
                  "^l size = 2 and: [c size = 3 and: [c first ~~ l first]]", 1);
    check_boolean("| l a | l := LinkedList new. a := Link new. l add: a. "
                  "l remove: a. l add: a. ^l size = 1", 1);

    /*
     *  B51: two Associations are equal when both halves are.
     *
     *  LookupKey>>= compared keys alone, so a Set of Associations lost
     *  every pair whose key it had seen.  The hash stays the key's, and the
     *  Dictionary check is why: removeKey: re-probes displaced entries by
     *  the Association's hash and looks them up by the key's, and the two
     *  must land in the same slot.
     */
    check_boolean("(1->2) = (1->3)", 0);
    check_boolean("(1->2) = (1->2)", 1);
    check_boolean("(Set with: 1->2) includes: 1->3", 0);
    check_integer("(Set with: 1->2 with: 1->3) size", 2);
    check_boolean("(1->2) hash = 1 hash", 1);
    check_integer("| d | d := Dictionary new. 1 to: 50 do: [:i | d at: i put: "
                  "i * i]. 1 to: 50 by: 2 do: [:i | d removeKey: i]. "
                  "^(2 to: 50 by: 2) inject: 0 into: [:sum :i | sum + (d at: i)]",
                  22100);
    check_boolean("| d | d := Dictionary new. d add: 1->2. ^(d includesAssociation: "
                  "1->3) not and: [d includesAssociation: 1->2]", 1);

    /*
     *  B51: `,' refuses what is not a collection.
     *
     *  Object>>size answers 0 for a SmallInteger and for nil, so `'abc' , 3'
     *  and `'abc' , nil' were 'abc'.
     */
    check_boolean("['abc' , 3. false] on: Error do: [:e | true]", 1);
    check_boolean("['abc' , nil. false] on: Error do: [:e | true]", 1);
    check_string("'abc' , 'def'", "abcdef");
    check_string("(#(1 2) , (OrderedCollection with: 3)) printString", "(1 2 3 )");
    check_string("((1 to: 3) , #(4)) printString", "(1 2 3 4 )");

    /*
     *  B51: a Date reads in 1983's three forms and the year-first one, and
     *  what is not a date is one error.
     *
     *  1983's reader checked nothing: month 13 and day 2024 went to a table
     *  lookup and died as SubscriptOutOfBounds, `garbage' as a
     *  doesNotUnderstand of isLetter.
     */
    check_string("(Date readFromString: '2024-01-02') printString", "2 January 2024");
    check_string("(Date readFromString: '5 April 1982') printString", "5 April 1982");
    check_string("(Date readFromString: 'April 5, 1982') printString", "5 April 1982");
    check_string("(Date readFromString: '4/5/82') printString", "5 April 1982");
    check_string("(Date readFromString: '5APR82') printString", "5 April 1982");
    check_string("(Date readFromString: 'February 29, 2024') printString",
                 "29 February 2024");
    check_boolean("[Date readFromString: '13/13/2024'. false] on: Error do: [:e | "
                  "e messageText = 'not a date: ''13/13/2024''']", 1);
    check_boolean("[Date readFromString: '31/2/2024'. false] on: Error do: "
                  "[:e | true]", 1);
    check_boolean("[Date readFromString: 'garbage'. false] on: Error do: "
                  "[:e | true]", 1);
    check_boolean("[Date readFromString: 'February 29, 2023'. false] on: Error "
                  "do: [:e | true]", 1);
    check_boolean("[Date readFromString: '2024-02-30'. false] on: Error do: "
                  "[:e | true]", 1);

    /*
     *  B51: radix digits in either case, an r with no digits is a letter,
     *  and a reader takes a String.
     *
     *  `'16rff' asNumber' was 0 because digitValue knew capitals only;
     *  `'16r' asNumber' was 0 where `'16r' asInteger' was 16; `Number
     *  readFrom: '42'' sent atEnd to a String.  `'abc' asNumber' is still
     *  nil, which Bugs2 established.
     */
    check_integer("'16rff' asNumber", 255);
    check_integer("'16rFF' asNumber", 255);
    check_integer("'16r' asNumber", 16);
    check_integer("'16r' asInteger", 16);
    check_integer("'16r-FF' asNumber", -255);
    check_integer("Number readFrom: '42'", 42);
    check_integer("Integer readFrom: '42'", 42);
    check_boolean("'abc' asNumber isNil", 1);
    check_integer("'12abc' asNumber", 12);
    check_integer("$f digitValue", 15);
    check_integer("$F digitValue", 15);
    check_integer("$z digitValue", 35);
    check_integer("$? digitValue", -1);
    check_string("(Number readFrom: '3r-22.2') printString", "-8.666666666666666");

    /*
     *  B51: the rest of the missing protocol.  A nil sortBlock is the
     *  default; newFrom: takes a Dictionary and copies its bindings rather
     *  than sharing its Associations; space: and tab: write that many;
     *  subStrings: is substrings: under its other spelling.
     */
    check_string("((SortedCollection sortBlock: nil) add: 3; add: 1; add: 2; "
                 "yourself) asArray printString", "(1 2 3 )");
    check_integer("(Dictionary newFrom: (Dictionary new at: 1 put: 2; yourself)) "
                  "at: 1", 2);
    check_boolean("| a b | a := Dictionary new at: 1 put: 2; yourself. "
                  "b := Dictionary newFrom: a. b at: 1 put: 99. ^(a at: 1) = 2", 1);
    check_integer("(Dictionary newFrom: {1->2. 3->4}) size", 2);
    check_string("(WriteStream on: String new) space: 3; tab: 2; contents",
                 "   \t\t");
    check_string("('a,b;c' subStrings: ',;') asArray printString",
                 "('a' 'b' 'c' )");
    check_integer("'a b  c' subStrings size", 3);

    /*
     *  B51: sort: is stable, and so is everything that sorts through
     *  SortedCollection>>reSort -- sorted:, asSortedCollection: and a
     *  sortBlock: on a full collection.
     *
     *  All of them went through 1983's quicksort, so pairs sorted by their
     *  first element came back with the second elements shuffled -- and
     *  shuffled differently at every size.
     */
    check_string("(#(#(1 a) #(0 b) #(1 c) #(0 d) #(1 e) #(0 f) #(1 g) #(0 h)) "
                 "copy sort: [:a :b | a first <= b first]) printString",
                 "((0 b ) (0 d ) (0 f ) (0 h ) (1 a ) (1 c ) (1 e ) (1 g ) )");
    check_string("(#(#(1 a) #(0 b) #(1 c) #(0 d) #(1 e) #(0 f) #(1 g) #(0 h)) "
                 "asSortedCollection: [:a :b | a first <= b first]) asArray "
                 "printString",
                 "((0 b ) (0 d ) (0 f ) (0 h ) (1 a ) (1 c ) (1 e ) (1 g ) )");
    check_string("(#(#(1 a) #(0 b) #(1 c) #(0 d) #(1 e) #(0 f) #(1 g) #(0 h)) "
                 "sorted: [:a :b | a first <= b first]) printString",
                 "((0 b ) (0 d ) (0 f ) (0 h ) (1 a ) (1 c ) (1 e ) (1 g ) )");
    check_boolean("(((1 to: 500) asArray collect: [:i | i \\\\ 7 -> i]) sort: "
                  "[:a :b | a key <= b key]) isSortedBy: [:a :b | a key < b key "
                  "or: [a key = b key and: [a value < b value]]]", 1);
    check_boolean("(((1 to: 500) asArray collect: [:i | i \\\\ 7 -> i]) "
                  "asSortedCollection: [:a :b | a key <= b key]) asArray "
                  "isSortedBy: [:a :b | a key < b key "
                  "or: [a key = b key and: [a value < b value]]]", 1);
    check_string("#(3 1 2) copy sort printString", "(1 2 3 )");
    check_string("'hello' copy sort", "ehllo");
    check_string("((OrderedCollection withAll: #(3 1 2)) sort: [:a :b | a > b]) "
                 "printString", "an OrderedCollection(3 2 1 )");

    /*
     *  B58: a file whose stat size is 0 is read until it ends.
     *
     *  PosixFile>>findLastPageNumber divided the size on disk by the page
     *  size, and for anything under /proc the size on disk is 0, so
     *  contentsOfEntireFile of /proc/cpuinfo was its first 512 bytes.  The
     *  process's own environment is the same bytes here and in the image
     *  -- the image runs in this process -- so its size is compared
     *  exactly.  /proc/cpuinfo is the larger one, a hundred pages, and the
     *  kernel regenerates it on every read with the clock speeds of the
     *  moment, so its size is compared to within a page and its first and
     *  last bytes to what this process read: the last two are what say the
     *  read went to the end rather than stopping at the first page.  (Not
     *  a line count: splitting 55 KB into lines in the image is more than
     *  the 20,000,000 bytecodes a doIt here is allowed.)
     */
    f = fopen("/proc/self/environ", "rb");
    if (f == NULL) {
        printf("  skipped: no /proc on this machine\n");
    } else {
        long    bytes = 0;
        size_t  got;
        char    block[4096];
        char    tail[2] = { 0, 0 };   /*  tail[1]: environ's last byte  */

        /*  fread, not fgets: the environment is NUL-separated.  */
        while ((got = fread(block, 1, sizeof block, f)) > 0) {
            bytes += (long) got;
            tail[1] = block[got - 1];
        }
        fclose(f);
        check_integer("(FileStream oldFileNamed: '/proc/self/environ') "
                      "contentsOfEntireFile size", (st_int) bytes);
        /*
         *  And its last byte, which is what says the read went to the END
         *  rather than stopping at a page boundary: the environment does
         *  not change while it is read, so its last byte is a fact.
         */
        if (bytes > 0) {
            snprintf(expression, sizeof expression,
                     "(FileStream oldFileNamed: '/proc/self/environ') "
                     "contentsOfEntireFile last asInteger = %d",
                     (int) (unsigned char) tail[1]);
            check_boolean(expression, 1);
        }
        f = fopen("/proc/cpuinfo", "rb");
        if (f != NULL) {
            bytes = 0;
            while ((got = fread(block, 1, sizeof block, f)) > 0)
                bytes += (long) got;
            fclose(f);
            /*
             *  Three separate checks rather than one conjunction, so that
             *  a failure names its part.  Not its last two bytes: the
             *  kernel regenerates cpuinfo on every read, and under TSAN --
             *  fifty times slower, on a machine whose clock speeds were
             *  changing width -- the file was longer by the time the last
             *  page was read than when its size was taken, so the read
             *  ended mid-line.  A file that changes while it is read has
             *  no end to check; environ's, above, is the check that the
             *  read goes to the end.
             */
            check_boolean("(FileStream oldFileNamed: '/proc/cpuinfo') "
                          "contentsOfEntireFile size > 512", 1);
            snprintf(expression, sizeof expression,
                     "((FileStream oldFileNamed: '/proc/cpuinfo') "
                     "contentsOfEntireFile size - %ld) abs < 512", bytes);
            check_boolean(expression, 1);
            check_string("((FileStream oldFileNamed: '/proc/cpuinfo') "
                         "contentsOfEntireFile copyFrom: 1 to: 9)",
                         "processor");
        }
    }

    /*
     *  B58: a writer positioned more than one page past its end.
     *
     *  File>>readOrAdd: handed a zero-argument block to Interval>>do: for
     *  the intermediate pages, so `position: 600' worked and `position:
     *  2000' raised `The block needs more or fewer arguments defined' and
     *  lost the write.  The bytes before the write read as zeros.
     */
    remove(scratch);
    snprintf(expression, sizeof expression,
             "| f s | f := FileStream newFileNamed: '%s'. f position: 2000. "
             "f nextPut: $X. f close. "
             "s := (FileStream oldFileNamed: '%s') contentsOfEntireFile. "
             "^s size = 2001 and: [(s at: 2001) = $X and: [(s copyFrom: 1 to: 2000) "
             "asSet size = 1 and: [(s at: 1) asInteger = 0]]]",
             scratch, scratch);
    check_boolean(expression, 1);
    remove(scratch);

    test_dialect = saved;
}

/*
 *  Bugs3.md: the HTTP, JSON and ODBC layers.
 *
 *  The wire itself is tested where the wire is: lib/JSON-RPC-Server-Tests
 *  and lib/Rest-Server-Tests start a server on a port the system picks and
 *  drive it with a raw socket, and lib/HTTP-Client-Tests answers a client
 *  from a listener of its own.  What is here is the half of each fix that
 *  is a pure function -- a codec, a validator, a limit -- because those are
 *  the ones a check can hold in one expression, and because a fault in one
 *  of them is a fault in every request rather than in a shape of request.
 */
static void
test_bugs3_web(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B52: a percent escape is decoded the same in either case.
     *
     *  1983's Character>>digitValue answers -1 for a lowercase letter, and
     *  HttpCodec checked the uppercase of the character while taking the
     *  value from the character as written.  So `%2f' answered character 31
     *  rather than a slash -- an ordinary lowercase URL 404'd -- and `%0a',
     *  whose second digit is a lowercase letter, computed 0 * 16 + -1 and
     *  raised SubscriptOutOfBounds inside the request parser.  That is not
     *  an HttpError, so it escaped the parser and the connection was
     *  dropped with no reply at all.
     */
    check_string("HttpCodec percentDecode: '%2F'", "/");
    check_string("HttpCodec percentDecode: '%2f'", "/");
    check_integer("(HttpCodec percentDecode: '%0a') first asInteger", 10);
    check_integer("(HttpCodec percentDecode: '%0A') first asInteger", 10);
    check_integer("(HttpCodec percentDecodePath: '/caf%c3%a9') size", 6);
    check_string("HttpCodec percentDecode: 'a%20b+c%2Fd'", "a b c/d");
    check_string("HttpCodec percentDecodePath: 'a+b%41'", "a+bA");
    check_integer("$f asUppercase digitValue", 15);

    /*
     *  B52, the other half: a malformed escape is a 400 and not the text it
     *  is written with.  `%zz' means nothing, and a proxy in front that
     *  decides differently from this parser is how a path gets past a
     *  filter here and arrives elsewhere as another path.
     */
    check_integer("[HttpCodec percentDecode: '%zz'. 0] on: HttpError do: [:e | e status]",
                  400);
    check_integer("[HttpCodec percentDecode: '100%'. 0] on: HttpError do: [:e | e status]",
                  400);
    check_integer("[HttpCodec percentDecode: '%2'. 0] on: HttpError do: [:e | e status]",
                  400);
    check_integer("[HttpCodec percentDecodePath: '/a%g0'. 0] on: HttpError do: [:e | e status]",
                  400);

    /*
     *  B53: a number is bounded by its digits, and reading one is no longer
     *  quadratic.
     *
     *  Four thousand sevens took thirteen and a half seconds to read, and a
     *  REST request carrying one spent every one of them before the session
     *  token in the same document had been looked at -- the token is INSIDE
     *  the document, so the parser is the only place that can refuse the
     *  work.  The digits are counted before any arithmetic is done, so the
     *  refusal costs nothing; and the arithmetic that remains reads
     *  SmallInteger chunks rather than one digit at a time and reduces the
     *  fraction without a gcd.
     */
    check_boolean("[JSONParser parse: (String new: 300 withAll: $7). false] "
                  "on: JSONError do: [:e | true]", 1);
    check_boolean("[JSONParser parse: '0.', (String new: 300 withAll: $7). false] "
                  "on: JSONError do: [:e | true]", 1);
    check_boolean("[JSONParser parse: '1e', (String new: 300 withAll: $0). false] "
                  "on: JSONError do: [:e | true]", 1);
    check_integer("(JSONParser parse: (String new: 256 withAll: $7)) printString size", 256);
    check_integer("JSONParser new maxDigits", 256);
    /*  And the answers themselves, which the chunking must not have moved.  */
    check_string("(JSONParser parse: '123456789012345678901234567890') printString",
                 "123456789012345678901234567890");
    check_string("(JSONParser parse: '0.1') printString", "(1/10)");
    check_string("(JSONParser parse: '12.34') printString", "(617/50)");
    check_string("(JSONParser parse: '3.0') printString", "3");
    check_string("(JSONParser parse: '2.5e-1') printString", "(1/4)");
    check_string("(JSONParser parse: '1.5e3') printString", "1500");
    check_string("(JSONParser parse: '-0.125') printString", "(-1/8)");
    check_boolean("(JSONParser parse: (String new: 200 withAll: $9)) = ((10 raisedTo: 200) - 1)", 1);

    /*
     *  B54: a header value with a line ending in it is an Error, not a
     *  header.
     *
     *  Nothing filtered CR or LF, so a handler reflecting a request
     *  parameter into a Location -- the ordinary shape of a redirect -- let
     *  the client write headers of its own, and everything after the
     *  injected one was the client's too.  Refused rather than stripped: a
     *  stripped Location is still a redirect, to a URL the handler did not
     *  write, and nothing anywhere says so.
     */
    check_boolean("[(HttpResponse status: 302) headerAt: 'Location' "
                  "put: 'http://x/', (String with: (Character value: 13) "
                  "with: (Character value: 10)), 'Set-Cookie: s=1'. false] "
                  "on: Error do: [:e | true]", 1);
    check_boolean("[(HttpResponse ok: 'x') headerAt: 'X-Thing' "
                  "put: 'a', (String with: (Character value: 0)), 'b'. false] "
                  "on: Error do: [:e | true]", 1);
    check_boolean("[(HttpResponse ok: 'x') headerAt: 'X Thing' put: 'v'. false] "
                  "on: Error do: [:e | true]", 1);
    check_boolean("[(HttpResponse ok: 'x') headerAt: 'X:Thing' put: 'v'. false] "
                  "on: Error do: [:e | true]", 1);
    check_string("(HttpResponse ok: 'x') headerAt: 'X-Thing' put: 'plain'; "
                 "headerAt: 'x-thing'", "plain");

    /*
     *  B55: a name is looked up without being interned.
     *
     *  A Symbol is never collected, and the REST dispatcher interned
     *  `_class' and `_method' before anything asked whether such a class or
     *  such a method existed: eight thousand bogus lookups left eight
     *  thousand permanent Symbols that two full collections did not touch.
     *  Symbol class>>lookup: is what the two now ask.
     */
    check_boolean("(Symbol lookup: 'printString') == #printString", 1);
    check_boolean("(Symbol lookup: 'zzNoSuchSymbolHasEverBeenMadeZz') isNil", 1);
    check_boolean("| before | "
                  "before := Symbol allInstances size. "
                  "1 to: 100 do: [:i | Symbol lookup: 'zzNothingNamedThis', i printString]. "
                  "^Symbol allInstances size = before", 1);

    /*
     *  B56: framing is strict, because the documented way to run this
     *  server is behind a reverse proxy and two parsers that divide the
     *  same bytes differently is the whole of request smuggling.  A bare
     *  line feed, a field name with whitespace before its colon, a second
     *  Content-Length, and a length that is not all digits were each
     *  accepted; each is 400 now.
     */
    check_integer("[HttpRequest fromString: 'GET / HTTP/1.1', "
                  "(String with: (Character value: 10)), "
                  "(String with: (Character value: 10)). 0] "
                  "on: HttpError do: [:e | e status]", 400);
    check_integer("[:nl | [HttpRequest fromString: 'POST / HTTP/1.1', nl, "
                  "'Content-Length : 25', nl, nl, 'GET /x HTTP/1.1'. 0] "
                  "on: HttpError do: [:e | e status]] "
                  "value: (String with: (Character value: 13) with: (Character value: 10))",
                  400);
    check_integer("[:nl | [HttpRequest fromString: 'POST / HTTP/1.1', nl, "
                  "'Content-Length: 5', nl, 'Content-Length: 5', nl, nl, 'hello'. 0] "
                  "on: HttpError do: [:e | e status]] "
                  "value: (String with: (Character value: 13) with: (Character value: 10))",
                  400);
    check_integer("[:nl | [HttpRequest fromString: 'POST / HTTP/1.1', nl, "
                  "'Content-Length: 5, 5', nl, nl, 'hello'. 0] "
                  "on: HttpError do: [:e | e status]] "
                  "value: (String with: (Character value: 13) with: (Character value: 10))",
                  400);
    check_integer("[:nl | [HttpRequest fromString: 'POST / HTTP/1.1', nl, "
                  "'Transfer-Encoding: chunked', nl, 'Content-Length: 5', nl, nl, 'hello'. 0] "
                  "on: HttpError do: [:e | e status]] "
                  "value: (String with: (Character value: 13) with: (Character value: 10))",
                  400);
    /*  Transfer-Encoding on its own is still the 411 it was.  */
    check_integer("[:nl | [HttpRequest fromString: 'POST / HTTP/1.1', nl, "
                  "'Transfer-Encoding: chunked', nl, nl. 0] "
                  "on: HttpError do: [:e | e status]] "
                  "value: (String with: (Character value: 13) with: (Character value: 10))",
                  411);
    /*  And a well-formed request is read as it always was.  */
    check_string("[:nl | (HttpRequest fromString: 'POST /rest HTTP/1.1', nl, "
                 "'Host: x', nl, 'Content-Length: 5', nl, nl, 'hello') body] "
                 "value: (String with: (Character value: 13) with: (Character value: 10))",
                 "hello");

    /*
     *  B57: an Integer wider than a parameter is a DbError and not a row
     *  that quietly is not there.
     *
     *  statement:bind:to: answered whatever the primitive answered, and the
     *  primitive answers FALSE for a refusal rather than nil -- so `self
     *  check:', which raises on nil, would not have helped either.  Binding
     *  2^63 reported success and inserted nothing.  The range is checked
     *  here, before the driver is asked, so that the message can name the
     *  value; the primitive's only vocabulary is false.
     */
    check_boolean("Odbc maxParameterInteger = ((2 raisedTo: 63) - 1)", 1);
    check_boolean("Odbc minParameterInteger = (0 - (2 raisedTo: 63))", 1);
    check_boolean("[Odbc statement: 1 bind: 1 to: (2 raisedTo: 63). false] "
                  "on: DbError do: [:e | e messageText includesSubstring: '64 bits']", 1);
    check_boolean("[Odbc statement: 1 bind: 1 to: (0 - (2 raisedTo: 63) - 1). false] "
                  "on: DbError do: [:e | e messageText includesSubstring: '64 bits']", 1);

    /*
     *  B57, lower: a HEAD answers the length a GET would have.  It answered
     *  Content-Length: 0, which is a lie to the one client that asks a HEAD
     *  to find out how big something is.  The response is built as the
     *  GET's and written without its body.
     */
    check_boolean("| out | out := WriteStream on: (String new: 200). "
                  "((HttpResponse text: 'twelve bytes') omitBody; yourself) "
                  "writeOn: out keepAlive: false. "
                  "^(out contents includesSubstring: 'Content-Length: 12') "
                  "and: [(out contents includesSubstring: 'twelve bytes') not]", 1);

    /*
     *  B57, lower: the body of a reply is bounded, and a chunk size that
     *  cannot be one is a NetError rather than `a primitive has failed'.
     */
    check_boolean("HttpBodyStream defaultMaxBodyBytes = (64 * 1024 * 1024)", 1);
    check_boolean("HttpClient new maxBodyBytes = (64 * 1024 * 1024)", 1);

    test_dialect = saved;
}

/*
 *  Bugs3.md: packages, the Debugger seam and the manual.
 */
static void
test_bugs3_tonel(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  B62: a doIt in a context -- what the Debugger's code pane sends --
     *  runs, and can read the context's temporaries.
     *
     *  lib/Compiler-Fixes's evaluate:in:to:notifying:ifFail: routes a doIt
     *  to the C compiler, which has no notion of a context, and for the
     *  context case sent `super' meaning "the 1983 one" -- which it had
     *  overwritten, being in the same method dictionary.  super was
     *  Object, and every `do it' in a Debugger was a doesNotUnderstand
     *  on the Compiler.  The body it wanted is kept under its own selector
     *  now.
     *
     *  The context is a real method's, because 1983's Encoder asks the
     *  context for its tempNames, and a context whose method has no source
     *  -- this test's doIts -- gets them by DECOMPILING the method, which
     *  1983's Decompiler cannot do past a closure bytecode.  So the one
     *  doIt evaluated in thisContext is written with no block in it, and
     *  the rest use a context of Unwind's.  A syntax error with no
     *  requestor is a SyntaxErrorNotification on this path as on the C
     *  one, and the ifFail: block is not reached on either; that case is
     *  not checked here because 1983's parser signalling inside this
     *  harness's hand-made context stops the interpreter without an
     *  answer, where the same expression under -eval and -serve answers
     *  the handler's value.
     */
    check_integer("Compiler new evaluate: '3 + 4' in: nil to: nil "
                  "notifying: nil ifFail: [#failed]", 7);
    check_integer("Compiler new evaluate: '3 + 4' in: thisContext to: nil "
                  "notifying: nil ifFail: nil", 7);
    check_integer("Compiler new evaluate: '3 + 4' "
                  "in: (Unwind contextTakingTwoArgs: 40 and: 2) to: nil "
                  "notifying: nil ifFail: [#failed]", 7);
    check_integer("Compiler new evaluate: 'a + b' "
                  "in: (Unwind contextTakingTwoArgs: 40 and: 2) to: nil "
                  "notifying: nil ifFail: [#failed]", 42);

    /*
     *  B64: the protocol the manual documents.  display: on a stream and
     *  on the Transcript, which is a StringHolder and not a Stream;
     *  valueWithExit, answering what the exit was given or the block's
     *  value when it was never taken; valuesDo: on a Dictionary.
     */
    check_string("(WriteStream on: (String new: 0)) display: 42; "
                 "display: 'x'; display: #y; contents", "42xy");
    check_boolean("(TextCollector canUnderstand: #display:)", 1);
    check_integer("[:exit | exit value: 3. 4] valueWithExit", 3);
    check_integer("[:exit | 4] valueWithExit", 4);
    check_integer("[:exit | #(1 2 3) do: [:each | "
                  "each > 1 ifTrue: [exit value: each]]. 0] valueWithExit",
                  2);
    check_integer("| n | n := 0. (Dictionary new at: #a put: 1; at: #b put: 2; "
                  "yourself) valuesDo: [:v | n := n + v]. ^n", 3);
    check_integer("| n | n := 0. (IdentityDictionary new at: #a put: 5; "
                  "yourself) valuesDo: [:v | n := n + v]. ^n", 5);

    /*
     *  B61: the format's weak bit is answerable, from the format word the
     *  way isVariable reads its own bit; a weak class can be made at run
     *  time; and the writer says what the loader read -- `weak', not
     *  `variable' -- and names a class's trait rather than owning the
     *  trait's methods.  The composition comes from TraitCompositions,
     *  which the bootstrap fills.
     */
    check_boolean("WeakArray isWeak", 1);
    check_boolean("WeakArray isVariable", 1);
    check_boolean("Array isWeak", 0);
    check_boolean("Object isWeak", 0);
    check_boolean("WeakArray isEphemeron", 0);
    /*
     *  And the sign bit is not the ephemeron bit.  1983's definition
     *  messages write the pointers flag as -16384, so a class made at run
     *  time has a negative format, and both isEphemeron and the VM's
     *  shape_of_class read bit 15 -- the sign, extended -- as "ephemeron"
     *  for every one of them.  A run-time class is ordinary; one asked
     *  for with ephemeronSubclass: is not, and its format is positive.
     */
    check_boolean("(Object subclass: #Bugs3Plain instanceVariableNames: 'k v' "
                  "classVariableNames: '' poolDictionaries: '' category: 'x') "
                  "format < 0", 1);
    check_boolean("(Smalltalk at: #Bugs3Plain) isEphemeron", 0);
    check_boolean("(Smalltalk at: #Bugs3Plain) isPointers", 1);
    check_boolean("(Object ephemeronSubclass: #Bugs3Eph instanceVariableNames: 'k v' "
                  "classVariableNames: '' poolDictionaries: '' category: 'x') "
                  "isEphemeron", 1);
    check_boolean("(Smalltalk at: #Bugs3Eph) format > 0", 1);
    check_boolean("(Smalltalk at: #Bugs3Eph) isPointers", 1);
    check_boolean("(Smalltalk at: #Bugs3Eph) isVariable", 0);
    check_integer("(Smalltalk at: #Bugs3Eph) instSize", 2);
    check_boolean("(Smalltalk at: #Bugs3Plain) removeFromSystem. "
                  "(Smalltalk at: #Bugs3Eph) removeFromSystem. "
                  "^Smalltalk includesKey: #Bugs3Eph", 0);
    check_boolean("(Smalltalk at: #TraitCompositions) class == Dictionary", 1);
    check_string("Greeter traitComposition", "TGreeting");
    check_boolean("Object traitComposition isNil", 1);
    check_boolean("(TonelWriter sourceFor: WeakArray) "
                  "includesSubstring: '#type : ''weak'''", 1);
    check_boolean("(TonelWriter sourceFor: WeakArray) "
                  "includesSubstring: '#type : ''variable'''", 0);
    check_boolean("(TonelWriter sourceFor: Greeter) "
                  "includesSubstring: '#traits : ''TGreeting'''", 1);
    check_boolean("(TonelWriter sourceFor: Greeter) "
                  "includesSubstring: 'Greeter >> greeting'", 0);
    check_boolean("(TonelWriter sourceFor: Greeter) "
                  "includesSubstring: 'Synthesized'", 0);
    check_string("TonelWriter classTraitsFor: 'TA + (TB - {#x})'",
                 "TA classTrait + TB classTrait");

    /*
     *  B63: a file with a mistake in it loads nothing, and a byte-order
     *  mark is not a type word.  Through TonelReader on text; the C
     *  reader's mark is tests/unit/test_tonel.c's.
     */
    /*
     *  Asked after the handler has returned, not inside it: the class is
     *  taken out by an ifCurtailed: block, and unwinding runs those when
     *  the handler completes -- a handler that looked would still see it.
     */
    check_boolean("[TonelReader loadString: 'Class { #name : ''Bugs3Bad'', "
                  "#superclass : ''Object'' }', (String with: Character cr), "
                  "'Bugs3Bad >> one [ ^1 ]', (String with: Character cr), "
                  "'Bugs3Bad >> two [ ^( ]' named: 'bad'] "
                  "on: TonelError do: [:e | nil]. "
                  "^Smalltalk includesKey: #Bugs3Bad", 0);
    check_integer("| bom c | bom := String with: (Character value: 239) "
                  "with: (Character value: 187) with: (Character value: 191). "
                  "c := TonelReader loadString: bom, 'Class { #name : "
                  "''Bugs3Bom'', #superclass : ''Object'' }', "
                  "(String with: Character cr), 'Bugs3Bom >> one [ ^1 ]' "
                  "named: 'bom'. ^[c new one] ensure: [c removeFromSystem]",
                  1);

    test_dialect = saved;
}

/*
 *  Bugs4 -- the fourth audit, prim.  One function per area, filled in by the
 *  fix for each finding it names; empty until then.
 */
static void
test_bugs4_prim(void)
{
    int saved_depth;

    /*
     *  PRIM-1.  instVarAt: and instVarAt:put: name a FIELD, and a byte or
     *  word object has none; they used to bound the index with the header
     *  size word -- the BYTE count for a byte object -- and then index with
     *  an eight-byte pointer stride, so `'str' instVarAt: 1 put: Object new'
     *  wrote past a three-byte String and corrupted the malloc heap with no
     *  exception anywhere.  Refused now, and Object>>instVarAt:'s own
     *  fallback reaches the indexed fields instead, which is bounded and
     *  right: $a is byte one of the String, 0 is byte four of the Float.
     */
    check_string("^[('str' instVarAt: 1 put: Object new) printString] "
                 "on: Error do: [:e | 'refused']", "refused");
    check_integer("^('abcdefgh' instVarAt: 1) value", 97);
    check_integer("^1.5 instVarAt: 4", 0);
    /*  And a pointer object still reaches its fields, which is the point.  */
    check_integer("^(3@4) instVarAt: 1", 3);
    check_integer("^(Object->3) instVarAt: 2", 3);
    check_integer("^(Array with: 5 with: 6) instVarAt: 2", 6);

    /*
     *  PRIM-1, the reflective pair.  68 and 69 read and write the leading
     *  BYTES of a CompiledMethod as object pointers, which is right for a
     *  method and for nothing else: `aString objectAt: 1 put: anObject'
     *  stored an oop where characters live and released a reference count
     *  on whatever those characters decoded to.  Only CompiledMethod
     *  declares them, so restricting them to it takes nothing away -- the
     *  method's own header still comes back as a SmallInteger.
     */
    check_string("Object compile: 'b4oa: i <primitive: 68> ^#failed'. "
                 "^[(1.5 b4oa: 1) printString] "
                 "ensure: [Object removeSelector: #b4oa:]", "failed");
    check_string("Object compile: 'b4oa: i <primitive: 68> ^#failed'. "
                 "^[((Object compiledMethodAt: #printString) b4oa: 1) class name] "
                 "ensure: [Object removeSelector: #b4oa:]", "SmallInteger");

    /*
     *  PRIM-2.  blockCopy: used any receiver that was not a BlockContext as
     *  the home of the new block, sized the block to that object's fields
     *  and then wrote five context fields into it -- `nil blockCopy: 1'
     *  wrote past nil.  Refused for anything that is not a context; the
     *  compiler's own blockCopy: has thisContext as its receiver and is
     *  unaffected, which the block below checks.
     */
    check_string("Object compile: 'b4bc: n <primitive: 80> ^#failed'. "
                 "^[(nil b4bc: 1) printString] "
                 "ensure: [Object removeSelector: #b4bc:]", "failed");
    check_string("Object compile: 'b4bc: n <primitive: 80> ^#failed'. "
                 "^[((3@4) b4bc: 1) printString] "
                 "ensure: [Object removeSelector: #b4bc:]", "failed");
    check_integer("^[:x | x + 1] value: 2", 3);

    /*
     *  PRIM-3.  Bugs3 B11 bounded the literal INDEX; the literal's TYPE was
     *  still trusted, so replacing the Association behind `^Smalltalk' with
     *  a SmallInteger -- through objectAt:put:, the reflective write the
     *  1983 compiler needs and so cannot be refused -- made the push
     *  dereference a tagged integer and segfaulted the VM where no handler
     *  could see it.  A CorruptMethod now, as a bad index already was.
     */
    check_string("| c m r | c := Object subclass: #B4LitVar "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs4'. "
                 "c compile: 'foo ^Smalltalk'. "
                 "m := c compiledMethodAt: #foo. "
                 "m objectAt: 2 put: 1000000007. "
                 "c addSelector: #foo withMethod: m. "
                 "r := [c new foo] on: Error do: [:e | e class name]. "
                 "c removeFromSystem. ^r", "CorruptMethod");
    /*  The same for the class literal a super send reads.  */
    check_string("| c m r | c := Object subclass: #B4LitSuper "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs4'. "
                 "c compile: 'zork ^super printString'. "
                 "m := c compiledMethodAt: #zork. "
                 "m objectAt: m numLiterals + 1 put: 1000000007. "
                 "c addSelector: #zork withMethod: m. "
                 "r := [c new zork] on: Error do: [:e | e class name]. "
                 "c removeFromSystem. ^r", "CorruptMethod");

    /*
     *  What the 600-round random-bytecode fuzz written to confirm PRIM-3
     *  found instead, all of it the same shape: an operand the dispatch loop
     *  still trusted.  Each of these three crashed the shipping binary and
     *  was a heap overflow or a SEGV under ASAN; each is a CorruptMethod
     *  now.
     *
     *  126 is one of the codes nothing assigns.  It used to stop the
     *  interpreter outright, so one bad byte in one method took the whole
     *  image and every other worker's process with it.
     */
    check_string("| c m r | c := Object subclass: #B4Unused "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs4'. "
                 "c compile: 'bar ^1 + 2 + 3 + 4'. "
                 "m := c compiledMethodAt: #bar. "
                 "m at: m initialPC put: 126. "
                 "c addSelector: #bar withMethod: m. "
                 "r := [c new bar] on: Error do: [:e | e class name]. "
                 "c removeFromSystem. ^r", "CorruptMethod");
    /*
     *  138 with the top bit set takes up to 127 values off the stack.  The
     *  stack pointer is unsigned, so taking more than were put on wrapped it
     *  to four billion and ST_stack_value dereferenced a field that far past
     *  the context.
     */
    check_string("| c m r | c := Object subclass: #B4PushArray "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs4'. "
                 "c compile: 'bar ^1 + 2 + 3 + 4'. "
                 "m := c compiledMethodAt: #bar. "
                 "m at: m initialPC put: 138. "
                 "m at: m initialPC + 1 put: 255. "
                 "c addSelector: #bar withMethod: m. "
                 "r := [c new bar] on: Error do: [:e | e class name]. "
                 "c removeFromSystem. ^r", "CorruptMethod");
    /*
     *  140-142 index the Array a shared temporary lives in.  Both operands
     *  were trusted: the temporary index went into the home context with no
     *  bound (a read past a 168-byte context, which is how ASAN found it),
     *  and whatever came back was indexed as an Array with no shape check.
     *  Here the temporary is in range and holds a SmallInteger, which is
     *  the second half of the guard.
     */
    check_string("| c m r | c := Object subclass: #B4Vector "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs4'. "
                 "c compile: 'bar | t | t := 3. ^t'. "
                 "m := c compiledMethodAt: #bar. "
                 "m at: m initialPC put: 140. "
                 "m at: m initialPC + 1 put: 0. "
                 "m at: m initialPC + 2 put: 0. "
                 "c addSelector: #bar withMethod: m. "
                 "r := [c new bar] on: Error do: [:e | e class name]. "
                 "c removeFromSystem. ^r", "CorruptMethod");

    /*
     *  PRIM-4.  A String carries a length and a C string ends at its first
     *  zero byte, so copying all the bytes and appending a terminator hands
     *  open(2), connect(2) or getenv(3) a PREFIX of the name asked for --
     *  and says nothing.  Refused now, and the refusal arrives as an
     *  ordinary Smalltalk error: `open:' with an errno for a file, a
     *  NetError for the environment.  The file must not appear under the
     *  truncated name, which is what the second check is really about.
     */
    check_string("^[Smalltalk environmentAt: ('HO', (String with: "
                 "(Character value: 0)), 'ME')] "
                 "on: Error do: [:e | e class name]", "NetError");
    check_boolean("^(Smalltalk environmentAt: 'PATH') isNil", 0);
    check_string("^[FileStream fileNamed: ('bugs4-nul', (String with: "
                 "(Character value: 0)), 'name')] "
                 "on: Error do: [:e | 'refused']", "refused");
    /*
     *  The one that names the fault rather than the guard: a file that
     *  really exists must NOT be reached by a name whose interior NUL
     *  happens to fall after it.  Truncating answered its contents.
     */
    check_string("| name r | name := 'zz-bugs4-nul-test.txt'. "
                 "(FileStream fileNamed: name) nextPutAll: 'x'; close. "
                 "r := [(FileStream oldFileNamed: (name, (String with: "
                 "(Character value: 0)), 'junk')) contentsOfEntireFile] "
                 "on: Error do: [:e | 'refused']. "
                 "Disk removeKey: name. ^r", "refused");

    /*
     *  PROC-1.  retry restarts a frame through ST_restart_at, which unlike
     *  ST_return_to and ST_resume_at never put the depth counter right --
     *  so the seven frames of signal, handler search, handler and retry
     *  were discarded from the real stack and left on the counter, and a
     *  retry loop nested inside any outer handler or ensure: was told its
     *  call stack had gone too deep while it was thirty frames deep.
     *
     *  The ceiling is moved down for this one check because under the
     *  default two hundred thousand the leak is absorbed by the recounts
     *  the unwind path makes anyway -- three hundred thousand retries
     *  complete even unfixed.  At two thousand it fired at retry 283,
     *  which is 2000/7.07 and names the leak exactly.
     */
    saved_depth = ST_interp_set_max_call_depth(2000);
    check_integer("| n | n := 0. "
                  "^[[[n := n + 1. n < 5000 ifTrue: [Error signal: 'again']. n] "
                  "on: Error do: [:e | e retry]] ensure: []] "
                  "on: RecursionDepthExceeded do: [:e | e return: 0 - n]", 5000);
    /*  And a runaway that really is one is still stopped.  */
    check_string("| c r | c := Object subclass: #B4Runaway "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs4'. "
                 "c compile: 'go: n ^self go: n + 1'. "
                 "r := [c new go: 1] on: RecursionDepthExceeded "
                 "do: [:e | 'stopped']. c removeFromSystem. ^r", "stopped");
    ST_interp_set_max_call_depth(saved_depth);

    /*
     *  REFLECTION-7.  Removing #species breaks String>>`,', which is what
     *  Error>>reportAsText builds its line with -- so the report of the
     *  resulting doesNotUnderstand raised another doesNotUnderstand, whose
     *  report raised another, and the image hung with a worker spinning in
     *  the handler search.  Error>>defaultAction protects the report now.
     *  Handled, the removal degrades to the clean MessageNotUnderstood
     *  every other core removal already gave.
     */
    check_boolean("| m r | m := Object compiledMethodAt: #species. "
                  "Object removeSelectorUnchecked: #species. "
                  "r := [#(1 2) collect: [:x | x]] "
                  "on: MessageNotUnderstood do: [:e | e message selector]. "
                  "Object addSelector: #species withMethod: m. "
                  "^r == #species", 1);
}

/*
 *  Bugs4 -- the fourth audit, graphics.  One function per area, filled in by the
 *  fix for each finding it names; empty until then.
 */
static void
test_bugs4_graphics(void)
{
    printf("---- Bugs4: graphics ----\n");

    /*
     *  GRAPHICS-1.  A Form whose bits are a byte object.
     *
     *  The 64-bit memory reports a byte object's `size' in bytes and a word
     *  object's in words through the same accessor, and GFX_form_from_oop
     *  took the answer as words either way; a String of sixteen bytes said
     *  sixteen words, the extent check passed with room for half the blit,
     *  and `f black' wrote sixteen bytes past the allocation.  The shipping
     *  binary died in the next free with `free(): invalid size'.
     *
     *  Both halves are checked: a String big enough is blitted into and
     *  answers ink, and one too small is refused rather than written past.
     *  The collect afterwards is the point of the second -- the fault was
     *  never in the blit, it was in what the allocator found later.
     */
    check_integer("| f | f := Form new extent: 16@16 offset: 0@0"
                  " bits: (String new: 32). f black."
                  " ^f bits inject: 0 into: [:a :c | a + c asInteger]",
                  32 * 255);
    check_string("| f r | f := Form new extent: 16@16 offset: 0@0"
                 " bits: (String new: 16)."
                 " r := [f black. 'wrote'] on: Error do: [:e | 'refused']."
                 " Smalltalk garbageCollect. ^r", "refused");
    /*
     *  And the String-bits Form the system builds for itself still works:
     *  Form class>>stringScanLineOfWidth: is 1983's, storeOn: blits into
     *  one row at a time, and extent:fromCompactArray:offset: blits back
     *  out of one.  A rejection of byte bits would have broken all three,
     *  which is why the repair counts the bytes instead of refusing them.
     */
    check_integer("^(Form stringScanLineOfWidth: 32) bits size", 4);
    check_boolean("| f s | f := Form extent: 16@16. f black."
                  " s := WriteStream on: (String new: 900). f storeOn: s."
                  " ^(Compiler evaluate: s contents) bits = f bits", 1);

    /*
     *  Bugs5 GUI-1.  A Form whose bits are a CompiledMethod.  The pointer
     *  bit says raw, but a method's header and literals are object
     *  pointers to the collector; `f black' turned three literals into
     *  sixty-three SmallIntegers and the method stopped running.  Refused,
     *  the method is untouched and still answers.
     */
    check_string("| m f r | Object compile: 'zzGui1 ^#(1 2 3) , #(4 5)'"
                 " classified: 'testing' notifying: nil."
                 " m := Object compiledMethodAt: #zzGui1."
                 " f := Form new extent: 16@8 offset: 0@0 bits: m."
                 " r := [f black. 'wrote'] on: Error do: [:e | 'refused']."
                 " ^r , ' ' , m numLiterals printString , ' ' ,"
                 " 3 zzGui1 size printString", "refused 3 5");

    /*
     *  GRAPHICS-2.  Something that is not a Form in a form field.
     *
     *  Fields 0, 1 and 2 were fetched with nothing checking that the object
     *  had them: a two-field Point in destForm read eight bytes past its
     *  end, and nil -- no fields at all -- read past the smallest object in
     *  the image.  The primitive must fail and leave it to the simulation,
     *  which raises.  A pointer object in `bits' is the same family: it
     *  stays inside its allocation and quietly writes 16-bit words over the
     *  top of live object pointers, so the collector is what would have
     *  found it.
     */
    check_string("^[(BitBlt destForm: 3@4 sourceForm: nil halftoneForm: nil"
                 " combinationRule: 3 destOrigin: 0@0 sourceOrigin: 0@0"
                 " extent: 16@16 clipRect: (0@0 corner: 16@16)) copyBits."
                 " 'ran'] on: Error do: [:e | 'refused']", "refused");
    check_string("^[(BitBlt destForm: nil sourceForm: nil halftoneForm: nil"
                 " combinationRule: 3 destOrigin: 0@0 sourceOrigin: 0@0"
                 " extent: 16@16 clipRect: (0@0 corner: 16@16)) copyBits."
                 " 'ran'] on: Error do: [:e | 'refused']", "refused");
    check_string("| f r | f := Form new extent: 16@16 offset: 0@0"
                 " bits: (Array new: 64)."
                 " r := [f black. 'wrote'] on: Error do: [:e | 'refused']."
                 " Smalltalk garbageCollect. ^r", "refused");

    /*
     *  A clipping rectangle bigger than the destination form.
     *
     *  Chapter 18 intersects the blit with the clipRect and trusts the
     *  clipRect to be inside the form, which in the Xerox system it always
     *  was.  It is an instance variable here, and a destination x past the
     *  form's width does not run off the bitmap -- the word index wraps onto
     *  a later scan line of the same form, so the writes land inside and on
     *  the wrong rows.  A four by four black patch asked for at x=20 in a
     *  sixteen-wide form used to appear on row 1; now nothing is written.
     */
    check_string("| f b | f := Form extent: 16@16."
                 " b := BitBlt destForm: f sourceForm: nil"
                 " halftoneForm: Form black combinationRule: 3"
                 " destOrigin: 20@0 sourceOrigin: 0@0 extent: 4@4"
                 " clipRect: (0@0 corner: 100@100). b copyBits."
                 " ^f bits asArray printString",
                 "(0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 )");
    /*  The same blit inside the form still draws, so the clamp clamps only
     *  what was already wrong.  */
    check_string("| f b | f := Form extent: 16@16."
                 " b := BitBlt destForm: f sourceForm: nil"
                 " halftoneForm: Form black combinationRule: 3"
                 " destOrigin: 0@0 sourceOrigin: 0@0 extent: 4@4"
                 " clipRect: (0@0 corner: 100@100). b copyBits."
                 " ^f bits asArray printString",
                 "(61440 61440 61440 61440 0 0 0 0 0 0 0 0 0 0 0 0 )");

    /*
     *  Point>>theta on the axes.
     *
     *  1983 answers the five-digit decimals an Alto's table gave -- 1.5708
     *  and 4.71239 -- while every direction off the axes gets a full
     *  precision arcTan, so the answer was wrong by 3.7e-6 in exactly the
     *  two directions anyone asks about by name.
     */
    check_boolean("(0@1) theta = (Float pi / 2)", 1);
    check_boolean("(0@ -1) theta = (Float pi * 3 / 2)", 1);
    check_boolean("(1@0) theta = 0.0", 1);
    check_string("^(1@1) theta printString", "0.7853981633974483");
    check_string("^(-1@1) theta printString", "2.356194490192345");

    /*
     *  RunArray new:.  The class has named instance variables and no indexed
     *  ones, so Behavior>>new: handed it to a primitive that failed and the
     *  caller got `a primitive has failed'.  1983's own `new: size withAll:'
     *  says what a RunArray of a given size is, and nil is what Array new:
     *  fills with.
     */
    check_integer("^(RunArray new: 0) size", 0);
    check_integer("^(RunArray new: 3) size", 3);
    check_oop("^(RunArray new: 3) at: 2", ST_NIL, "nil");

    /*
     *  Pen>>direction:, which the manual has documented all along beside
     *  go:, turn: and north while the image answered MessageNotUnderstood
     *  (Bugs4 DOCS-4).  Normalised the way turn: normalises, so -90 and
     *  north are the same heading.
     */
    check_integer("| p | p := Pen new. p direction: -90. ^p direction", 270);
    check_integer("| p | p := Pen new. p direction: 450. ^p direction", 90);

    /*
     *  The interactive primitives, headless.  Each of these used to spin on
     *  a mouse button that nothing in a `-serve' image can ever press: no
     *  answer, no error, and the worker gone until the process was killed.
     *  Bugs2 B11 did this for halt and confirm:; these are the graphics half.
     */
    check_string("^[Sensor waitButton. 'waited']"
                 " on: Error do: [:e | 'signalled']", "signalled");
    check_string("^[Sensor waitNoButton. 'waited']"
                 " on: Error do: [:e | 'signalled']", "signalled");
    check_string("^[Sensor waitClickButton. 'waited']"
                 " on: Error do: [:e | 'signalled']", "signalled");
    check_string("^[Rectangle fromUser. 'waited']"
                 " on: Error do: [:e | 'signalled']", "signalled");
    check_string("^[Form fromUser. 'waited']"
                 " on: Error do: [:e | 'signalled']", "signalled");

    /*
     *  drawLoopX:Y: pre-clipped.
     *
     *  First that the arithmetic answers the right run of steps: a nib of
     *  three stepping right from -50 across a clip of 0..19 is first visible
     *  at step 48 (x = -2, the nib's right edge just inside) and last at
     *  step 69 (x = 19).
     */
    check_string("| b | b := BitBlt destForm: (Form extent: 20@20)"
                 " sourceForm: nil halftoneForm: nil combinationRule: 3"
                 " destOrigin: 0@0 sourceOrigin: 0@0 extent: 1@1"
                 " clipRect: (0@0 corner: 20@20)."
                 " ^(b drawLoopBoundsFrom: -50 step: 1 nib: 3"
                 "    clipAt: 0 extent: 20 count: 1000) printString",
                 "(48 69 )");
    /*
     *  Then that skipping those steps draws the same pixels stepping through
     *  them did.  A Bresenham loop's state is its potential, and the skip
     *  computes where the potential would have been rather than walking it
     *  there, so this is the check that matters: the same line drawn once
     *  with its start far outside the form (the skip runs) and once
     *  translated so the start is inside (it does not), compared pixel for
     *  pixel over the region they share.
     */
    check_boolean("| n f g h | n := Form extent: 1@1. n black."
                  " f := Form extent: 200@200."
                  " f drawLine: n from: -300@ -150 to: 300@150"
                  "   clippingBox: f boundingBox rule: Form over"
                  "   mask: Form black."
                  " g := Form extent: 700@400."
                  " g drawLine: n from: 0@0 to: 600@300"
                  "   clippingBox: g boundingBox rule: Form over"
                  "   mask: Form black."
                  " h := Form extent: 200@200."
                  " h copy: h boundingBox from: 300@150 in: g rule: Form over."
                  " ^f bits = h bits", 1);
    check_boolean("| n f g h | n := Form extent: 3@3. n black."
                  " f := Form extent: 200@200."
                  " f drawLine: n from: 300@700 to: -300@ -700"
                  "   clippingBox: f boundingBox rule: Form over"
                  "   mask: Form black."
                  " g := Form extent: 700@1500."
                  " g drawLine: n from: 600@1400 to: 0@0"
                  "   clippingBox: g boundingBox rule: Form over"
                  "   mask: Form black."
                  " h := Form extent: 200@200."
                  " h copy: h boundingBox from: 300@700 in: g rule: Form over."
                  " ^f bits = h bits", 1);
    /*  A short line inside the clip is untouched by any of this: 31 rows of
     *  a 64-wide form, one word of ink each.  */
    check_integer("| n f | n := Form extent: 1@1. n black."
                  " f := Form extent: 64@64."
                  " f drawLine: n from: 0@0 to: 30@30"
                  "   clippingBox: f boundingBox rule: Form over"
                  "   mask: Form black."
                  " ^f bits inject: 0 into: [:a :w | a + (w = 0 ifTrue: [0]"
                  "   ifFalse: [1])]", 31);
    /*
     *  And the finding itself.  Without the pre-clip this is a billion
     *  clipped blits and the suite stops here rather than failing -- which
     *  is what it did to a worker.
     */
    printf("     (a line a billion pixels long, which used to take minutes)\n");
    check_string("Pen new go: 1000000000. ^'returned'", "returned");
    check_string("| n f | n := Form extent: 4@4. n black."
                 " f := Form extent: 64@64."
                 " f drawLine: n from: 0@0 to: 1000000000@1000000000"
                 "   clippingBox: f boundingBox rule: Form over"
                 "   mask: Form black. ^'returned'", "returned");
}

/*
 *  Bugs4 -- the fourth audit, net.  One function per area, filled in by the
 *  fix for each finding it names; empty until then.
 *
 *  The findings that need a LISTENER are in the SUnit suites, where a test
 *  can make one on the loopback interface and close both ends in an
 *  ensure: -- lib/HTTP-Client-Tests, lib/Rest-Server-Tests,
 *  lib/JSON-RPC-Server-Tests, lib/Json-Tests, lib/LLM-Tests,
 *  lib/Network-Tests.  What is here is what one expression can settle.
 */
static void
test_bugs4_net(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  NUMBERS-2: a multipart form field went through asNumber with no cap
     *  on its digits, quadratically, BEFORE anything had been
     *  authenticated -- four thousand nines cost twelve seconds of a
     *  worker, in a body bounded only by maxRequestBytes at 64 MB.  The
     *  caps are the JSON parser's own two numbers (Bugs3 B53), so the two
     *  roads into this server refuse the same work.
     */
    check_integer("RestDispatcher maxFormNumberDigits", 256);
    check_integer("JSONParser new maxDigits", 256);
    /*  400 since Bugs5 NET-2 and NET-3, both roads together.  */
    check_integer("RestDispatcher maxFormNumberExponent", 400);
    check_boolean("(RestDispatcher new decodeFormValue: '42' named: 'n') = 42", 1);
    check_boolean("(RestDispatcher new decodeFormValue: "
                  "(String new: 4000 withAll: $9) named: 'n') isString", 1);
    check_boolean("(RestDispatcher new decodeFormValue: '1e1000000000' "
                  "named: 'n') isString", 1);

    /*
     *  NET-6: _class and _method are the client's text and reached the
     *  operator's log raw, so a CR forged a log line and an ANSI escape
     *  reached the terminal of whoever was tailing it.
     */
    check_string("RestDispatcher new forLog: 'services.Adder'",
                 "services.Adder");
    check_string("RestDispatcher new forLog: "
                 "('a', (String with: (Character value: 13) with: "
                 "(Character value: 10)), 'b')", "a\\x0d\\x0ab");
    check_string("RestDispatcher new forLog: "
                 "((String with: (Character value: 27)), '[2J')", "\\x1b[2J");

    /*
     *  NET-3: a CR or an LF in a header value, a header name, the method
     *  or the request target writes headers of the caller's stranger's
     *  choosing.  Bugs3 B54 made that an Error on the server side; this
     *  is the client side, and the URL parser in front of it.
     */
    check_boolean("[HttpClient new headerAt: 'X-Evil' put: "
                  "('a', (String with: (Character value: 13) with: "
                  "(Character value: 10)), 'Injected: yes'). false] "
                  "on: Error do: [:e | true]", 1);
    check_boolean("[HttpUrl fromString: ('http://h/a', "
                  "(String with: (Character value: 13) with: "
                  "(Character value: 10)), 'X: y'). false] "
                  "on: NetError do: [:e | true]", 1);
    check_boolean("(HttpUrl fromString: 'http://h/a?b=c') path = '/a?b=c'", 1);

    /*
     *  NET-8, and the deadline on the whole exchange: three timeouts,
     *  because one read's patience and a conversation's are different
     *  questions and a peer that drips is never idle.
     */
    check_integer("HttpClient new connectTimeout", 30000);
    check_integer("HttpClient new totalTimeout", 300000);
    check_integer("(HttpClient new readTimeout: 1000; yourself) totalTimeout",
                  10000);

    /*
     *  DOCS-4: the manual documents the class side of put:body:contentType:
     *  and delete: and only the instance side existed.
     */
    check_boolean("HttpClient class includesSelector: #put:body:contentType:", 1);
    check_boolean("HttpClient class includesSelector: #delete:", 1);

    /*
     *  The JSON edges.  Anything that is not a String and not a stream was
     *  taken for a stream, so `parse: nil' was a MessageNotUnderstood about
     *  this parser's insides; and a byte from 128 to 255 was written out as
     *  itself with nothing asked about it, so a String holding one Latin-1
     *  byte became a document no conforming reader accepts, silently.
     */
    check_boolean("[JSONParser parse: nil. false] on: JSONError do: [:e | true]", 1);
    check_boolean("[JSONParser parse: 42. false] on: JSONError do: [:e | true]", 1);
    check_boolean("[JSONWriter write: (String with: (Character value: 233)). "
                  "false] on: JSONError do: [:e | true]", 1);
    check_string("JSONWriter write: ('caf', (String with: (Character value: 195) "
                 "with: (Character value: 169)))",
                 "\"caf\xc3\xa9\"");

    /*
     *  The server-sent-events grammar: the space after the colon is
     *  optional, and both readers required it, so `data:{...}' was
     *  silently no text at all.
     */
    check_string("Anthropic new streamedTextOf: "
                 "'data:{\"type\":\"content_block_delta\",\"delta\":"
                 "{\"type\":\"text_delta\",\"text\":\"hi\"}}'", "hi");
    check_string("OpenAI new streamedTextOf: "
                 "'data:{\"choices\":[{\"delta\":{\"content\":\"hi\"}}]}'", "hi");

    /*
     *  NET-2: the two questions TonelSource asks a service file on every
     *  REST request open a descriptor on demand and nothing closed it, so
     *  the server leaked one per request and died of EMFILE.
     */
    check_boolean("[:f | (TonelSource stampFrom: f) notNil "
                  "and: [(f instVarAt: (PosixFile allInstVarNames indexOf: 'fd')) "
                  "isNil]] value: (TonelSource fileFor: 'lib/Json/package.st')", 1);

    test_dialect = saved;
}

/*
 *  Bugs4 -- the fourth audit, files: the file layer, the changes file, the
 *  image an image can save, and the command line that reaches all of them.
 */
static void
test_bugs4_files(void)
{
    /*
     *  FILES-A.  A write after setToEnd on a file whose data ends exactly
     *  on a 512-byte page boundary was lost to an error whose message said
     *  nothing had gone wrong -- `s6.txt read:, Success'.  1024 and 1536
     *  reproduce it and 1023 does not, so all three are here: the boundary
     *  is the whole of the case.
     */
    check_integer(
        "| name f raw |"
        " name := 'zz-bugs4-boundary.txt'."
        " f := FileStream fileNamed: name."
        " f nextPutAll: (String new: 1024 withAll: $b)."
        " f position: 100. f next. f setToEnd."
        " f nextPutAll: 'y'; close."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^raw size", 1025);
    check_boolean(
        "| name f raw |"
        " name := 'zz-bugs4-boundary.txt'."
        " f := FileStream fileNamed: name."
        " f nextPutAll: (String new: 1536 withAll: $c)."
        " f position: 100. f next. f setToEnd."
        " f nextPutAll: 'z'; close."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^raw size = 1537 and: [raw last = $z]", 1);
    check_integer(
        "| name f raw |"
        " name := 'zz-bugs4-boundary.txt'."
        " f := FileStream fileNamed: name."
        " f nextPutAll: (String new: 1023 withAll: $d)."
        " f position: 100. f next. f setToEnd."
        " f nextPutAll: 'w'; close."
        " raw := (FileStream oldFileNamed: name) contentsOfEntireFile."
        " Disk removeKey: name."
        " ^raw size", 1024);

    /*
     *  FILES-3.  A source position of 4194304 does not fit in the 22 bits
     *  the Blue Book trailer has for it, and used to be stored anyway: the
     *  overflow landed in the file-index field, so the method said it lived
     *  in a file that does not exist, 4 MB short of where its text is.  The
     *  last position that DOES fit is still stored, because a guard that
     *  refuses the legal case is a different bug.
     */
    check_string(
        "| m |"
        " Object compile: 'zzBugs4Trailer ^1'."
        " m := Object compiledMethodAt: #zzBugs4Trailer."
        " ^[m setSourcePosition: 4194303 inFile: 2. m fileIndex printString]"
        "     on: Error do: [:e | 'refused ', (e messageText ifNil: [''])]",
        "2");
    check_string(
        "| m |"
        " m := Object compiledMethodAt: #zzBugs4Trailer."
        " ^[m setSourcePosition: 4194304 inFile: 2. 'stored']"
        "     on: Error do: [:e | 'refused']",
        "refused");
    check_string(
        "| m p |"
        " m := Object compiledMethodAt: #zzBugs4Trailer."
        " [m setSourcePosition: 4194304 inFile: 2] on: Error do: [:e | nil]."
        " p := ((m last bitAnd: 63) * 256 + (m at: m size - 1)) * 256"
        "        + (m at: m size - 2)."
        " ^m fileIndex printString , ' ' , p printString",
        "2 4194303");
    check_boolean("Object removeSelector: #zzBugs4Trailer."
                  " ^Object includesSelector: #zzBugs4Trailer", 0);

#ifndef ST_WINDOWS
    /*
     *  FILES-2.  Opening /dev/zero walked 512-byte pages looking for an end
     *  that is not there and never came back; a server given that path once
     *  per worker had no workers left.  It is refused now, and the refusal
     *  says what kind of thing it refused.  /dev/null is the control: an
     *  empty file that stat also calls empty still reads as empty.
     */
    check_string(
        "^[FileStream oldFileNamed: '/dev/zero'. 'opened']"
        "     on: Error do: [:e | e messageText copyFrom: 1 to: 21]",
        "/dev/zero has no last");
    check_integer(
        "^[(FileStream oldFileNamed: '/dev/null') contentsOfEntireFile size]"
        "     on: Error do: [:e | -1]", 0);
#endif

    /*
     *  The rest of Bugs4's file findings are about what a SAVED image does,
     *  and cannot be asked of the image this test builds in process: an
     *  image that has never been written has no changes file of its own to
     *  be named after, and the snapshot path writes one image and reads it
     *  back.  So this drives the real binary, as the Bugs3 B20 check above
     *  does, and for the same reason.  Skipped, saying so, when ./st2026 is
     *  not beside the test.
     */
    {
        static const char *const startup =
            "Compiler evaluate: (Smalltalk arguments isEmpty"
            " ifTrue: ['nil'] ifFalse: [Smalltalk arguments first])";
        char        dir[] = "/tmp/st2026-bugs4-files-XXXXXX";
        char        image[320];
        char        copy[320];
        char        command[4096];
        int         built;

        ++st_test_checks;
        if (access(st_test_binary(), X_OK) != 0) {
            if (getenv("ST2026_BIN")) {
                ++st_test_failures;
                printf("  FAIL no st2026 binary at %s\n", st_test_binary());
            } else
                printf("  (skipping the Bugs4 image and command-line checks:"
                       " no st2026)\n");
            return;
        }

        /*
         *  REFLECTION-4.  An unknown option, and an option whose argument
         *  is missing, used to print the version banner and exit 0 -- a
         *  script that ran the wrong command was told it had worked.
         *  -version still exits 0, because that one really did work.
         */
        ++st_test_checks;
        if (system("\"$ST2026\" -frobnicate >/dev/null 2>&1") == 0
         || system("\"$ST2026\" -serve >/dev/null 2>&1") == 0
         || system("\"$ST2026\" -inspect somewhere.im >/dev/null 2>&1") == 0) {
            ++st_test_failures;
            printf("  FAIL a command line st2026 cannot obey should exit"
                   " non-zero\n");
        }
        ++st_test_checks;
        if (system("\"$ST2026\" -version >/dev/null 2>&1") != 0) {
            ++st_test_failures;
            printf("  FAIL -version should still exit 0\n");
        }

        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL cannot make a scratch directory for the Bugs4"
                   " file checks\n");
            return;
        }
        snprintf(image, sizeof image, "%s/b4.im", dir);
        snprintf(copy, sizeof copy, "%s/copy.im", dir);
        snprintf(command, sizeof command,
                 "\"$ST2026\" -bootstrap -profile " PROFILE " -startup \"%s\""
                 " -o %s >/dev/null 2>&1", startup, image);
        built = system(command) == 0;
        if (!built) {
            ++st_test_failures;
            printf("  FAIL the Bugs4 file checks could not build an image\n");
        }

        /*
         *  FILES-4 / MEM-3.  `Smalltalk snapshotAs: ... thenQuit: false' --
         *  the save the manual documents -- created an empty .im, then died
         *  resizing the pinned Display, so the file it left was 0 bytes
         *  long.  It must write a real image, and the one-argument
         *  snapshotAs: the manual also documents must exist and do the same.
         *  -census proves the file is an image by loading it.
         */
        if (built) {
            ++st_test_checks;
            /*
             *  Semicolons, not `&&': a -serve whose startup expression has
             *  run out of work exits non-zero to say the image stopped on
             *  its own, which is what every one of these does.  What is
             *  being tested is the file it left, so that is what is asked.
             */
            snprintf(command, sizeof command,
                     "\"$ST2026\" -serve %s -workers 1"
                     " \"Smalltalk snapshotAs: '%s/snapA' thenQuit: false\""
                     " >/dev/null 2>&1;"
                     " \"$ST2026\" -serve %s -workers 1"
                     " \"Smalltalk snapshotAs: '%s/snapB'\" >/dev/null 2>&1;"
                     " test -s %s/snapA.im && test -s %s/snapB.im"
                     " && \"$ST2026\" -census %s/snapA.im >/dev/null 2>&1",
                     image, dir, image, dir, dir, dir, dir);
            if (system(command) != 0) {
                ++st_test_failures;
                printf("  FAIL snapshotAs: should write an image that loads,"
                       " with and without thenQuit:\n");
            }
        }

        /*
         *  FILES-B.  A copied image used to go on writing into the changes
         *  file of the image it was copied FROM, because the name went into
         *  the image when the bootstrap made it.  The copy must make its
         *  own, and must not touch the original's.
         */
        if (built) {
            ++st_test_checks;
            snprintf(command, sizeof command,
                     "cp %s %s;"
                     " \"$ST2026\" -serve %s -workers 1"
                     " \"Object compile: 'zzB4copy ^42'\" >/dev/null 2>&1;"
                     " grep -qF 'zzB4copy ^42' %s.changes"
                     " && ! grep -qF 'zzB4copy' %s.changes",
                     image, copy, copy, copy, image);
            if (system(command) != 0) {
                ++st_test_failures;
                printf("  FAIL a copied image should write its own"
                       " .changes, not the original's\n");
            }
        }

        /*
         *  And one process at a time may have it.  Two servers on one image
         *  each had their own idea of where that file ended and wrote over
         *  each other's method source; the second is refused instead.  The
         *  first server holds the image for three seconds, which is long
         *  enough for the second to be told so.
         */
        if (built) {
            ++st_test_checks;
            snprintf(command, sizeof command,
                     "\"$ST2026\" -serve %s -workers 1"
                     " \"(Delay forSeconds: 3) wait\" >/dev/null 2>&1 &"
                     " sleep 1;"
                     " \"$ST2026\" -serve %s -workers 1 \"1+1\" >%s/second.log 2>&1;"
                     " wait;"
                     " grep -q 'already open by another st2026' %s/second.log",
                     image, image, dir, dir);
            if (system(command) != 0) {
                ++st_test_failures;
                printf("  FAIL a second server on one image should be"
                       " refused, not left to corrupt its source\n");
            }
        }

        /*
         *  Smalltalk condenseChanges -- 1983's one remedy for a changes
         *  file that has grown too big, and the one the source-position
         *  ceiling above tells the user about.  It writes every changed
         *  method's source to ST80.temp, installs that as SourceFiles
         *  at: 2, and renames it over the changes file.
         *
         *  The rename was the step that destroyed what it condensed.
         *  PosixFileDirectory>>rename:newName: renamed on disk and left
         *  the File saying the name it no longer had, so every later
         *  read reopened a name that was gone: condenseChanges answered,
         *  said nothing, and made every method's source unreadable.  The
         *  check is that a method compiled at run time -- the only kind
         *  that is IN the changes file, and so the only kind condensing
         *  moves -- reads back afterwards, and that a method from
         *  sources/, which condensing must not touch, still does too.
         */
        if (built) {
            ++st_test_checks;
            snprintf(command, sizeof command,
                     "\"$ST2026\" -serve %s -workers 1"
                     " \"Object compile: 'condensed ^42'."
                     " Smalltalk condenseChanges."
                     " ((Object compiledMethodAt: #condensed) getSource"
                     " asString, ' ', (Object compiledMethodAt: #printOn:)"
                     " getSource asString size printString) displayNl\""
                     " >%s/condense.log 2>&1;"
                     " grep -q 'condensed \\^42 248' %s/condense.log",
                     image, dir, dir);
            if (system(command) != 0) {
                ++st_test_failures;
                printf("  FAIL condenseChanges must leave every method's"
                       " source readable\n");
            }
        }

        snprintf(command, sizeof command, "rm -rf %s", dir);
        (void) system(command);
    }
}

/*
 *  Bugs4 -- the fourth audit, chron: dates, times, delays and the
 *  millisecond clock.
 *
 *  Everything here is arithmetic and queue bookkeeping, because this
 *  harness runs a single context under ST_interp_run with no scheduler:
 *  a check that actually WAITED on a Delay would park on a semaphore
 *  nothing can signal.  The waiting is checked where waiting can happen --
 *  lib/Concurrency-Tests/DelayTest, which runs in a built image on real
 *  workers -- and what is checked here is the arithmetic those waits stand
 *  on, which is where every one of these faults actually lived.
 */
static void
test_bugs4_chron(void)
{
    /*
     *  CHRON-1: the millisecond clock does not wrap any more.
     *
     *  It used to be thirty bits, and every comparison against it in the
     *  image was a plain one, so a Delay whose resumption time straddled a
     *  wrap was never due again and the timing process spun for ever.  Two
     *  things say the width changed: the clock is a SmallInteger rather
     *  than the four-byte LargePositiveInteger primitive 99 fills, and a
     *  clock value past 2^30 is a legal resumption time rather than an
     *  error -- `Delay untilMilliseconds: Delay millisecondClockValue +
     *  1000' is the documented way to build one, and on a machine up for a
     *  fortnight that sum is past 2^30.
     */
    check_boolean("^Time millisecondClockValue class == SmallInteger", 1);
    check_integer("^Delay checkedClockValue: 2000000000", 2000000000);
    check_integer("^(Delay untilMilliseconds: 1073746824) resumptionTime",
                  1073746824);
    check_boolean("^(Time millisecondsToRun: [100 factorial]) >= 0", 1);

    /*
     *  CHRON-2: the snapshot hooks.
     *
     *  A Delay's resumption time is a reading of THIS machine's monotonic
     *  clock, so it means nothing to the image that resumes the file.
     *  postSnapshot: moves it by how far this VM's clock has moved since
     *  snapshotClocks, less how far the wall clock has -- nothing, in the
     *  run that wrote the file, so a round trip has to land where it
     *  started.
     *
     *  And the pair has to leave AccessProtect free: preSnapshot: takes it
     *  and postSnapshot: releases it, so a postSnapshot: that raised on
     *  the way -- 1983's does, for a Delay that is not waiting -- would
     *  leave the lock held and every later wait behind it.  The second
     *  pair below is the check: if the first pair kept the lock, this
     *  expression never finishes.
     */
    check_boolean("| d before clocks | "
                  "d := Delay untilMilliseconds: Time millisecondClockValue + 60000. "
                  "d setResumption. before := d resumptionTime. "
                  "clocks := Delay snapshotClocks. "
                  "d shiftResumptionBy: Time millisecondClockValue - (clocks at: 1)"
                  " - (Time utcMicroseconds // 1000 - (clocks at: 2))"
                  " notBefore: Time millisecondClockValue. "
                  "^(d resumptionTime - before) abs <= 50", 1);
    check_integer("Delay preSnapshot: (Array new: 1). "
                  "Delay postSnapshot: Delay snapshotClocks. "
                  "Delay preSnapshot: (Array new: 1). "
                  "Delay postSnapshot: Delay snapshotClocks. ^42", 42);

    /*
     *  CHRON-6: a Delay whose wait is over leaves the queue.
     *
     *  wait sends this from an ensure:, so a terminated waiter takes its
     *  Delay with it instead of leaving it queued to its full term -- up
     *  to six days -- and slowing every later wait through the sorted
     *  insert.  Here the Delay is put in the queue by hand, because the
     *  waiting half needs a scheduler.
     */
    check_integer("| queue delay before | "
                  "queue := Delay classPool at: #SuspendedDelays. "
                  "before := queue size. "
                  "delay := Delay untilMilliseconds: Time millisecondClockValue + 100000. "
                  "delay setResumption. queue add: delay. delay retire. "
                  "^queue size - before", 0);

    /*
     *  CHRON-9: re-initializing Delay with processes already waiting is
     *  refused rather than silently stranding them on a queue nothing
     *  looks at any more.  The Delay is put back afterwards, because this
     *  image goes on to be asked other things.
     */
    check_integer("| queue delay refused | "
                  "queue := Delay classPool at: #SuspendedDelays. "
                  "delay := Delay untilMilliseconds: 5000. queue add: delay. "
                  "refused := [Delay initialize. 0] on: Error do: [:e | 1]. "
                  "queue remove: delay ifAbsent: []. ^refused", 1);

    /*
     *  CHRON-3: one time zone, the host's, and one place it comes from.
     *
     *  1983's currentTime: carries the Alto's California constants, so the
     *  image answered California time wherever it was built while the
     *  pharo-time profile answered UTC.  What can be checked on any
     *  machine is the shape of the answer rather than its value: the
     *  offset is a real zone offset, and Time totalSeconds is exactly UTC
     *  plus it -- which is what makes Time now, Date today and
     *  Time totalSeconds one answer rather than three.
     */
    check_boolean("^Time localOffsetSeconds isInteger", 1);
    check_boolean("^Time localOffsetSeconds between: -50400 and: 50400", 1);
    check_boolean("| offset | offset := Time localOffsetSeconds. "
                  "^(Time totalSeconds - Time utcSeconds - offset) abs <= 1", 1);
    check_boolean("| seconds | seconds := Time totalSeconds. "
                  "^(Time now asSeconds - (seconds \\\\ 86400)) abs <= 2", 1);

    /*
     *  CHRON-4: dates outside 1901-2099.
     *
     *  1983 counts leap years with no century term, so 1900 and 2100 were
     *  leap years to subtractDate: and asSeconds, and fromDays: divided by
     *  a flat 1461-day cycle.  The three disagreed with each other as well
     *  as with the calendar.  384 of 552 subtractDate: results and 335
     *  fromDays: over 1600-9999 differed from Python's datetime; all 552
     *  agree now.
     */
    check_integer("^(Date newDay: 1 month: #January year: 2101) subtractDate: "
                  "(Date newDay: 1 month: #January year: 2099)", 730);
    check_integer("^(Date newDay: 1 month: #March year: 1900) subtractDate: "
                  "(Date newDay: 1 month: #February year: 1900)", 28);
    check_integer("^(Date newDay: 1 month: #March year: 2000) subtractDate: "
                  "(Date newDay: 1 month: #February year: 2000)", 29);
    check_string("^(Date fromDays: 2958098) printString", "31 December 9999");
    check_string("^(Date fromDays: -109938) printString", "1 January 1600");
    /*  asSeconds and fromDays: are subtractDate: read forwards and back.  */
    check_integer("| base bad | base := Date newDay: 1 month: #January year: 1901. "
                  "bad := 0. "
                  "#(1600 1899 1900 1901 2000 2024 2100 2400 9999) do: [:year | "
                  "  | day | day := Date newDay: 15 month: #July year: year. "
                  "  day asSeconds = ((day subtractDate: base) * 86400) "
                  "    ifFalse: [bad := bad + 1]. "
                  "  (Date fromDays: (day subtractDate: base)) = day "
                  "    ifFalse: [bad := bad + 1]]. ^bad", 0);

    /*
     *  CHRON-7: addDays: in constant time.  1983's walks one year per
     *  iteration from the receiver's, so this one ran for three billion of
     *  them and never finished.  Asked as a round trip, so it checks the
     *  arithmetic as well as the finishing.
     */
    check_integer("| start | start := Date newDay: 1 month: #March year: 2024. "
                  "^(start addDays: (2 raisedTo: 40)) subtractDate: start",
                  1099511627776LL);

    /*
     *  CHRON-8: a Date's store string evaluates.  Pharo's Date>>storeOn:
     *  writes `'29 February 2024' asDate' and the port had no asDate, so
     *  in pharo-time every Date stored an expression that did not run.
     */
    check_string("^'29 February 2024' asDate printString", "29 February 2024");
    check_string("^'5 April 1982' asDate printString", "5 April 1982");
}

/*
 *  Bugs4 -- the fourth audit, proc.  Exceptions, processes, monitors.
 *
 *  MEM-1 is not here and cannot be: it needs thirty-two native threads
 *  forking and terminating, which this file has no pool for.  Its two
 *  gates are tests/unit/test_parallel_processes.c, which checks the
 *  invariant the fix restores -- a process on its way off a ready list is
 *  never in nobody's hands -- and tests/unit/test_serve_faults.c, which
 *  runs the audit's own storm against the real binary.
 */
static void
test_bugs4_proc(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  PROC-2: retryUsing: keeps the handler armed for the replacement.
     *
     *  It used to be `handlerContext return: aBlock value', which runs
     *  aBlock in the handler's own frame after unwindTo: has torn the
     *  handler down, so a replacement that raised the class just caught
     *  went unhandled -- the first line below reported ZeroDivide out of
     *  the top of the image instead of counting to five.  A replacement
     *  that does not raise never noticed, which is the second line.
     */
    check_integer("| n | n := 0. ^[1/0] on: ZeroDivide do: [:e | "
                  "n := n + 1. n < 5 ifTrue: [e retryUsing: [1/0]] "
                  "ifFalse: [e return: n]]", 5);
    check_integer("^[1/0] on: ZeroDivide do: [:e | e retryUsing: [42]]", 42);
    /*  And the replacement really is the protected block now.  */
    check_string("^[1/0] on: ZeroDivide do: [:e | e retryUsing: ['second']]",
                 "second");

    /*
     *  Bugs5 KERN-1: a signal raised inside a handler is the handler's, and
     *  the search for its handler starts below the handler's own on:do:.
     *  It walked the on:do:s inside the protected block, so the inner
     *  ZeroDivide handler took the 1/0 and returned from the middle of the
     *  protected block, abandoning the outer handler.
     */
    check_string("^[[[Error signal: 'a'] on: ZeroDivide do: [:e | 'zd-inner']] "
                 "on: Error do: [:e | 1/0]] on: ZeroDivide do: [:e | 'zd-outer']",
                 "zd-outer");
    check_string("| log | log := OrderedCollection new. "
                 "[[[log add: #work. Error signal: 'x'. #done] "
                 "on: ZeroDivide do: [:e | log add: #inner. #inner]] "
                 "on: Error do: [:e | log add: #outer. 1/0. #outer]] "
                 "on: ZeroDivide do: [:e | log add: #zd. #zd]. "
                 "^(log includes: #inner) ifTrue: ['inner ran'] "
                 "ifFalse: ['skipped']", "skipped");
    /*
     *  Bugs5 KERN-2: the handler block's own ensure: blocks run when it
     *  leaves by return:, resume:, retry, retryUsing: or pass.  The unwind
     *  walked from the signal, and the handler's frames are above it.
     */
    check_string("| log | log := OrderedCollection new. "
                 "[Error signal: 'a'] on: Error do: [:e | "
                 "[e return: 3] ensure: [log add: #r]]. "
                 "[Warning signal: 'a'] on: Warning do: [:e | "
                 "[e resume: 3] ensure: [log add: #s]]. "
                 "[log size < 3 ifTrue: [Error signal: 'a']] on: Error do: [:e | "
                 "[e retry] ensure: [log add: #t]]. "
                 "[Error signal: 'a'] on: Error do: [:e | "
                 "[e retryUsing: [5]] ensure: [log add: #u]]. "
                 "[[Error signal: 'a'] on: Error do: [:e | "
                 "[e pass] ensure: [log add: #p]]] on: Error do: [:e | 9]. "
                 "^String withAll: (log collect: [:x | x first])", "rstup");

    /*
     *  PROC-3: a forkParallel: task that ends without settling its promise
     *  breaks it, so a waiter raises instead of waiting for ever.  The
     *  ensure: is what reaches the terminate path, which raises nothing
     *  for `on: Error do:' to catch.
     */
    check_string("| p | p := Promise new. "
                 "^(p breakIfUnsettled: (Error new messageText: 'gone')) "
                 "printString, ' ', p isBroken printString, ' ', "
                 "(p breakIfUnsettled: (Error new messageText: 'again')) "
                 "printString", "true true false");
    check_string("| p | p := Promise new. p fulfill: 3. "
                 "p breakIfUnsettled: (Error new messageText: 'gone'). "
                 "^p value printString", "3");

    /*
     *  PROC-4: waitForChange from outside critical: released a Mutex the
     *  sender never took, and an unbalanced release let two hundred and
     *  five processes into a section that admits one.
     */
    check_string("| m | m := Monitor new. "
                 "^[m waitForChange. 'no guard'] on: Error do: [:e | "
                 "e messageText]",
                 "waitForChange must be sent from inside critical:");

    /*
     *  PROC-5: 1983 checked only the upper bound, so 0, -3 and 4.5 all
     *  made a process the scheduler silently never runs.
     */
    check_string("| p | p := [1] newProcess. "
                 "^[p priority: 0. 'accepted'] on: Error do: [:e | "
                 "e messageText]", "priority too low");
    check_string("| p | p := [1] newProcess. "
                 "^[p priority: 4.5. 'accepted'] on: Error do: [:e | "
                 "e messageText]", "a process priority must be an Integer");
    check_string("| p | p := [1] newProcess. "
                 "^[p priority: 99. 'accepted'] on: Error do: [:e | "
                 "e messageText]", "priority too high");
    check_integer("| p | p := [1] newProcess. p priority: 3. ^p priority", 3);

    /*
     *  PROC-7: outer and resignalAs: were doesNotUnderstand.
     *
     *  outer runs the next handler out and comes BACK if it resumes, which
     *  is the whole difference from pass; a handler that returns instead
     *  unwinds to its own on:do: and never comes back, so the second line
     *  answers the outer handler's value and not the inner one's.
     */
    check_string("^[[Warning signal: 'w'] on: Warning do: [:e | "
                 "'inner saw ', e outer printString]] "
                 "on: Warning do: [:e2 | e2 resume: 99]", "inner saw 99");
    check_string("^[[Warning signal: 'w'] on: Warning do: [:e | "
                 "'inner saw ', e outer printString]] "
                 "on: Warning do: [:e2 | e2 return: 'outer returned']",
                 "outer returned");
    /*
     *  resignalAs: searches from the SIGNAL again, so a handler that
     *  declined the original -- it is between the signal and this handler
     *  and names a class the original was not -- gets the replacement.
     *  Searching from here instead would walk straight past it.
     */
    check_string("^[[[1/0] on: NotFound do: [:e | 'inner NotFound: ', "
                 "e messageText]] on: ZeroDivide do: [:e | "
                 "e resignalAs: (NotFound new messageText: 'swapped')]] "
                 "on: Error do: [:e | 'top: ', e messageText]",
                 "inner NotFound: swapped");
    check_string("^[[1/0] on: ZeroDivide do: [:e | "
                 "e resignalAs: (Error new messageText: 'replaced')]] "
                 "on: Error do: [:e | 'outer got: ', e messageText]",
                 "outer got: replaced");

    test_dialect = saved;
}

/*
 *  Bugs4 -- the fourth audit, reflection and the compile seam.
 *
 *  The thread through these is one sentence that was not true: that every
 *  run-time definition of a method goes through primitive 228.  Two did
 *  not -- recompile:from: and compileUnchecked: -- so adding an instance
 *  variable to a class quietly recompiled every method of it and of its
 *  subclasses with 1983's code generator, and every capturing block in all
 *  of them changed meaning with nothing said (REFLECTION-1).  Seventeen
 *  shipped methods could not go through the seam at all, because their
 *  stored source writes the assignment arrow glued to the name and the
 *  closure dialect reads `runs_' as a name (REFLECTION-2).  And the
 *  instance migration a reshape ends with was a sequence of stores where
 *  it had to be one act (REFLECTION-3).
 */
static void
test_bugs4_reflection(void)
{
    int     saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  REFLECTION-1: recompiling does not change what a block means.
     *
     *  `(1 to: 3) collect: [:i | [i]]' answers three blocks that answer 1,
     *  2 and 3 when the method is compiled through the seam and 3, 3, 3
     *  when 1983's generate: made it -- Chapter 27's BlockContext reads the
     *  variable as it is NOW.  So this expression is the whole test: it
     *  says which compiler ran, and it says it in the answer rather than in
     *  the bytecodes.
     */
    check_string("Object subclass: #B4Ctr instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs4'."
                 " (Smalltalk at: #B4Ctr) compile:"
                 " 'blocks ^(1 to: 3) collect: [:i | [i]]'."
                 " ^((Smalltalk at: #B4Ctr) new blocks collect: [:b | b value])"
                 " printString", "(1 2 3 )");
    check_string("(Smalltalk at: #B4Ctr) recompile: #blocks."
                 " ^((Smalltalk at: #B4Ctr) new blocks collect: [:b | b value])"
                 " printString", "(1 2 3 )");
    check_string("(Smalltalk at: #B4Ctr) compileAll."
                 " ^((Smalltalk at: #B4Ctr) new blocks collect: [:b | b value])"
                 " printString", "(1 2 3 )");
    /*
     *  The third door, and the one the audit found: adding an instance
     *  variable reaches recompile:from: through compileAllFrom:, for this
     *  class and for every subclass of it.
     */
    check_string("Object subclass: #B4Sub instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs4'."
                 " (Smalltalk at: #B4Ctr) subclass: #B4Sub"
                 " instanceVariableNames: '' classVariableNames: ''"
                 " poolDictionaries: '' category: 'Bugs4'."
                 " Object subclass: #B4Ctr instanceVariableNames: 'x'"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs4'."
                 " ^(((Smalltalk at: #B4Ctr) new blocks collect: [:b | b value])"
                 " printString) , (((Smalltalk at: #B4Sub) new blocks"
                 " collect: [:b | b value]) printString)",
                 "(1 2 3 )(1 2 3 )");
    /*
     *  And compileUnchecked:, which the multiple-inheritance machinery
     *  uses and nothing else reaches.  It records its source now, because
     *  a method with none is recovered by decompiling and the decompiler
     *  reads 1983's block bytecodes only -- so the reshape above would
     *  have raised `unusedBytecode' in the middle of itself.
     */
    check_string("(Smalltalk at: #B4Ctr) compileUnchecked:"
                 " 'ublocks ^(1 to: 3) collect: [:i | [i]]'."
                 " ^((Smalltalk at: #B4Ctr) new ublocks collect: [:b | b value])"
                 " printString", "(1 2 3 )");
    check_string("Object subclass: #B4Ctr instanceVariableNames: 'x y'"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs4'."
                 " ^((Smalltalk at: #B4Ctr) new ublocks collect: [:b | b value])"
                 " printString", "(1 2 3 )");

    /*
     *  REFLECTION-2: every one of the seventeen recompiles from the source
     *  the system shows for it, under its own selector.
     *
     *  They stored `runs_ runs copyWith: 1'.  The closure dialect takes
     *  `runs_' as a name, so recompiling from the stored text either
     *  refused it (a Browser accept) or, with nobody to refuse it to,
     *  declared `runs_' in Undeclared and installed a method that assigns
     *  nothing.  The stored source now writes the arrow with a space
     *  around it, which both dialects read as the arrow.  Answering the
     *  empty string is answering "none of them failed"; a failure names
     *  itself, which is what makes this readable when it breaks.
     */
    check_string("| names bad | names := #(#RunArray #addLast: #RunArray"
                 " #addFirst: #InstructionStream #interpretNextInstructionFor:"
                 " #ScrollController #controlTerminate #ParagraphEditor"
                 " #recomputeSelection #SystemTracer"
                 " #new:class:length:trace:write: #SystemTracer"
                 " #printDanglingRefs #SystemTracer #sizeInWordsOf: #Form"
                 " #rotate2: #Parser"
                 " #parse:class:noPattern:context:notifying:ifFail: #Behavior"
                 " #whichSelectorsReferTo:special:byte: #Metaclass #obsolete"
                 " #StrikeFont #familySizeFace #Debugger #pcRange"
                 " #DisplayScanner #cr #CharacterBlockScanner"
                 " #buildCharacterBlockIn: #BinaryChoiceController"
                 " #centerCursorInView)."
                 " bad := WriteStream on: (String new: 40)."
                 " 1 to: names size by: 2 do: [:i | | cls sel ans |"
                 " cls := Smalltalk at: (names at: i). sel := names at: i + 1."
                 " ans := Compiler compileSource:"
                 " (cls compiledMethodAt: sel) getSource asString for: cls"
                 " noPattern: false declaringUndeclared: false."
                 " ((ans at: 1) notNil and: [(ans at: 2) == sel]) ifFalse:"
                 " [bad nextPutAll: cls name; nextPutAll: '>>';"
                 " nextPutAll: sel; space]]. ^bad contents", "");
    /*
     *  Six more on the class side, which allBehaviorsDo: does not reach --
     *  it walks Object and its subclasses, and a metaclass is not one.  The
     *  audit's census of 6,215 methods missed them for that reason and they
     *  were broken in exactly the same way, FormEditor class>>initialize
     *  worst of all: twenty-one class variables assigned as `SelectKey_$a'.
     */
    check_string("| names bad | names := #(#BitBlt #exampleAt:rule:mask:"
                 " #LinearFit #example #Spline #example #OpaqueForm #makeStar"
                 " #DisplayTextView #example3 #FormEditor #initialize)."
                 " bad := WriteStream on: (String new: 40)."
                 " 1 to: names size by: 2 do: [:i | | cls sel ans |"
                 " cls := (Smalltalk at: (names at: i)) class."
                 " sel := names at: i + 1."
                 " ans := Compiler compileSource:"
                 " (cls compiledMethodAt: sel) getSource asString for: cls"
                 " noPattern: false declaringUndeclared: false."
                 " ((ans at: 1) notNil and: [(ans at: 2) == sel]) ifFalse:"
                 " [bad nextPutAll: cls name; nextPutAll: '>>';"
                 " nextPutAll: sel; space]]. ^bad contents", "");

    /*
     *  REFLECTION-3: a reshape moves every field of every instance, named
     *  and indexed, and it does it through primitive 234.
     *
     *  What the primitive buys cannot be seen from one thread -- it is that
     *  the copy and the become: happen with every worker parked, so a store
     *  from another one cannot land between them and be left in the body
     *  the become: discards.  What CAN be checked here is that it is taken
     *  rather than quietly refused, which is the way this fix failed first:
     *  allInstances answers an OrderedCollection, the primitive reads raw
     *  slots and refused it, and every reshape fell through to the 1983
     *  loop the fix exists to replace, silently and with every test still
     *  passing.  So: the answer is not nil.
     */
    check_boolean("| c olds news | Object subclass: #B4Cell"
                  " instanceVariableNames: 'a b' classVariableNames: ''"
                  " poolDictionaries: '' category: 'Bugs4'."
                  " c := (Smalltalk at: #B4Cell) basicNew."
                  " c instVarAt: 1 put: 7; instVarAt: 2 put: 8."
                  " olds := Array with: c."
                  " news := Array with: (Smalltalk at: #B4Cell) basicNew."
                  " ^((Smalltalk at: #B4Cell) primMigrate: olds to: news"
                  " permuting: #(1 2) oldNamed: 2) notNil", 1);
    /*  And an OrderedCollection is refused, which is what that cost.  */
    check_boolean("| c olds news | c := (Smalltalk at: #B4Cell) basicNew."
                  " olds := OrderedCollection with: c."
                  " news := OrderedCollection with: (Smalltalk at: #B4Cell)"
                  " basicNew."
                  " ^((Smalltalk at: #B4Cell) primMigrate: olds to: news"
                  " permuting: #(1 2) oldNamed: 2) isNil", 1);
    /*
     *  The permutation itself, through updateInstancesFrom:: a named field
     *  put in front of the others moves the ones behind it, and the indexed
     *  part moves with them -- pointers and bytes both, since they are read
     *  differently.
     */
    check_string("| v | Object variableSubclass: #B4V"
                 " instanceVariableNames: 'a' classVariableNames: ''"
                 " poolDictionaries: '' category: 'Bugs4'."
                 " v := (Smalltalk at: #B4V) new: 3."
                 " v instVarAt: 1 put: 99."
                 " 1 to: 3 do: [:i | v basicAt: i put: i * 10]."
                 " Object variableSubclass: #B4V instanceVariableNames: 'z a'"
                 " classVariableNames: '' poolDictionaries: ''"
                 " category: 'Bugs4'."
                 " ^(Array with: (v instVarAt: 1) with: (v instVarAt: 2)"
                 " with: ((1 to: v basicSize) collect: [:i | v basicAt: i]))"
                 " printString", "(nil 99 (10 20 30 ) )");
    check_string("| b | Object variableByteSubclass: #B4B"
                 " instanceVariableNames: '' classVariableNames: ''"
                 " poolDictionaries: '' category: 'Bugs4'."
                 " b := (Smalltalk at: #B4B) new: 4."
                 " 1 to: 4 do: [:i | b basicAt: i put: i + 60]."
                 " Object variableByteSubclass: #B4B"
                 " instanceVariableNames: '' classVariableNames: 'B4K'"
                 " poolDictionaries: '' category: 'Bugs4'."
                 " ^((1 to: b basicSize) collect: [:i | b basicAt: i])"
                 " printString", "(61 62 63 64 )");

    check_boolean("(Smalltalk at: #B4Sub) removeFromSystem."
                  " (Smalltalk at: #B4Ctr) removeFromSystem."
                  " (Smalltalk at: #B4Cell) removeFromSystem."
                  " (Smalltalk at: #B4V) removeFromSystem."
                  " (Smalltalk at: #B4B) removeFromSystem."
                  " ^Smalltalk includesKey: #B4Ctr", 0);

    test_dialect = saved;
}

/*
 *  Bugs4 -- the fourth audit, collections, strings, symbols and the numeric
 *  tower.  Four of the findings here are about TIME rather than about
 *  answers, and time is why they are in C: `-tests' runs every SUnit suite
 *  as ONE expression under main.c's EVAL_BYTECODE_BUDGET, so a check that
 *  interns forty thousand symbols does not belong in lib/Library-Tests --
 *  it would spend the whole suite's budget and take the other nine hundred
 *  tests with it.  Here each check gets a budget of its own.
 *
 *  What each of them asserts is a SHAPE, not a stopwatch: the quadratic
 *  cases are given a size at which the old code took tens of seconds, and
 *  they answer.  A regression to the old code turns each into "did not
 *  finish", which is what this file prints when an expression runs out of
 *  bytecodes -- so the test fails, loudly, without ever timing anything.
 */
static void
test_bugs4_collections(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  COLL-1.  Symbol interning was O(n squared): USTable had 512 buckets,
     *  fixed in C, and each new symbol copied its whole bucket.  Forty
     *  thousand new symbols took 10.3 seconds against 0.85 for the first
     *  ten thousand -- twelve times the work for four times the symbols.
     *  The table grows and rehashes now.
     *
     *  Every symbol has to stay findable and IDENTICAL across a rehash: a
     *  Symbol that is not identical to itself cannot be sent, and the C
     *  compiler looks names up in this same table through
     *  live_symbol_table (src/boot/bootstrap.c), which is why the last two
     *  checks compile a method whose selector was interned by the image
     *  after the table moved.
     */
    check_boolean("| all | 1 to: 5000 do: [:i | ('b4s', i printString) asSymbol]. "
                  "all := (Symbol classPool at: #USTable) size > 512. "
                  "1 to: 5000 by: 7 do: [:i | | s | s := 'b4s', i printString. "
                  "  (s asSymbol == (Symbol lookup: s)) ifFalse: [all := false]]. "
                  "^all and: [(Symbol lookup: 'b4s-nothing') isNil "
                  "  and: [#printOn: == 'printOn:' asSymbol]]", 1);
    check_integer("| c | 1 to: 4000 do: [:i | ('b4u', i printString) asSymbol]. "
                  "c := Object subclass: #Bugs4Grew instanceVariableNames: '' "
                  "  classVariableNames: '' poolDictionaries: '' category: 'Bugs4'. "
                  "c compile: 'b4u1234 ^42'. "
                  "^[(c new perform: ('b4u', '1234') asSymbol)] "
                  "  ensure: [c removeFromSystem]", 42);

    /*
     *  COLL-2.  SortedCollection>>add: found the slot in O(log n) and then
     *  inserted it with OrderedCollection>>insert:before:, which always
     *  made room at the FRONT and shifted everything up to the slot -- so
     *  an append copied the whole collection.  Ten thousand ASCENDING adds
     *  took 26.7 seconds where ten thousand descending took 0.18: the best
     *  case was the worst case.  Both are linear now, and so is
     *  add:beforeIndex: at the front, which had the same asymmetry the
     *  other way round.
     *
     *  Fifteen thousand, not ten: at ten thousand the old code might still
     *  have crept in under the budget, and a trip-wire that can be stepped
     *  over is not one.
     */
    check_integer("| s | s := SortedCollection new. "
                  "1 to: 15000 do: [:i | s add: i]. "
                  "^(s first * 100000) + s last", 115000);
    check_integer("| s | s := SortedCollection new. "
                  "15000 to: 1 by: -1 do: [:i | s add: i]. "
                  "^(s first * 100000) + s last", 115000);
    check_integer("| s | s := OrderedCollection new. "
                  "1 to: 15000 do: [:i | s add: i beforeIndex: 1]. "
                  "^(s first * 100000) + s last", 1500000001);
    /*
     *  And it still puts things where it always put them.  Every insertion
     *  point of every size to past two growths, checked by taking the
     *  inserted element back out again.
     */
    check_boolean("| ok | ok := true. 1 to: 40 do: [:n | 1 to: n + 1 do: [:at | "
                  "  | c | c := OrderedCollection new. "
                  "  1 to: n do: [:i | c addLast: i]. "
                  "  c add: 0 beforeIndex: at. "
                  "  ((c at: at) = 0 and: [(c copyWithout: 0) asArray = (1 to: n) asArray]) "
                  "    ifFalse: [ok := false]]]. ^ok", 1);

    /*
     *  NUMBERS-3.  printOn:base: divided the whole magnitude by the base
     *  once per digit and readFrom:radix: multiplied it by the base once
     *  per digit, both a byte at a time in Smalltalk: sixteen thousand
     *  digits took 15 seconds to print and eight thousand took 59 to read.
     *  Both work a chunk of digits at a time in an Array of SmallInteger
     *  limbs now, and digitMultiply:neg: three bytes at a time rather than
     *  a nibble.
     *
     *  The round trip is the assertion: a number of this length that
     *  prints and reads back to itself has not lost a digit anywhere.  The
     *  multiplication is checked by an identity instead, because there is
     *  nothing to compare a product against but arithmetic: (10^k - 1)
     *  squared plus twice it plus one is 10^2k, and a dropped carry
     *  anywhere in the middle breaks it.
     */
    check_integer("| n s | n := 3 raisedTo: 6000. s := n printString. "
                  "^s size + (s asNumber = n ifTrue: [7] ifFalse: [0])", 2870);
    check_integer("| n | n := ('1', (String new: 4000 withAll: $0)) asNumber. "
                  "^(n = (10 raisedTo: 4000) ifTrue: [1] ifFalse: [0]) "
                  "  + n printString size", 4002);
    check_boolean("| a | a := (10 raisedTo: 2000) - 1. "
                  "^((a * a) + (2 * a) + 1) = (10 raisedTo: 4000)", 1);

    /*
     *  NUMBERS-1.  `Float infinity floorLog: 10' recursed on a radix it
     *  squared each level and never came back; an Integer past the double
     *  range reached that same method through asFloat and did the same.
     *  Both are answered or refused at once now, and the Integer answer is
     *  exact at any size rather than a double's guess.
     */
    check_integer("^(2 raisedTo: 8000) floorLog: 10", 2408);
    check_integer("^(2 raisedTo: 8000) floorLog: 2", 8000);
    check_integer("^[Float infinity floorLog: 10] on: Error do: [:e | -1]", -1);
    check_integer("^[Float nan floorLog: 10] on: Error do: [:e | -1]", -1);

    /*
     *  The low edges, one check each.  Each is the audit's own line.
     */
    check_integer("^-4 lcm: 6", 12);
    check_boolean("^(Fraction numerator: 2 denominator: 4) = (1/2)", 1);
    check_integer("^[Fraction numerator: 3 denominator: (1/2)] "
                  "on: ZeroDivide do: [:e | 7]", 7);
    check_integer("^'' asSymbol numArgs", 0);
    check_integer("^['abc' copyReplaceAll: 'b' with: $z] on: Error do: [:e | 5]", 5);
    check_integer("^'abc' findString: 'b' startingAt: 0", 2);
    check_string("^(OrderedCollection withAll: #(3 1 2)) sorted printString",
                 "an OrderedCollection(1 2 3 )");
    check_string("^((OrderedCollection withAll: #(3 1 2)) sorted: [:a :b | a > b]) "
                 "printString", "an OrderedCollection(3 2 1 )");
    check_string("^(SortedCollection withAll: #(3 1 2)) sorted printString",
                 "a SortedCollection(1 2 3 )");
    check_boolean("^LinkedList new sorted class == LinkedList", 1);
    check_boolean("^3 isZero not and: [0 isZero and: [0.0 isZero "
                  "and: [Float nan isZero not]]]", 1);

    test_dialect = saved;
}

/*
 *  Bugs4 -- the fourth audit, om.
 *
 *  MEM-2 is the big one and it was two faults wearing one symptom.  A
 *  WeakKeyDictionary held every key it had ever been given, for ever, and
 *  nothing in any suite said so.
 *
 *  The first fault: `new' allocated an ordinary object for an ephemeron
 *  class.  Only `new:' read the ephemeron bit, and an ephemeron is defined
 *  by its first NAMED field, so every ephemeron worth having has no indexed
 *  part and goes through `new'.  The class said so, Behavior>>isEphemeron
 *  agreed with it, the collector was ready for it, and the instances were
 *  plain objects with a strong first field.
 *
 *  The second: nothing sent #mourn.  The collector nilled the dead key and
 *  stopped, which is the reachability answer and no use to anybody -- what
 *  takes a WeakKeyAssociation out of its dictionary is the association, in
 *  Smalltalk, sending `container removeKey: key', and it needs the key to
 *  say which entry.  So the collector now queues the ephemeron with its key
 *  intact and Finalizer's process sends the message.
 *
 *  Pharo's own WeakKeyDictionary is not in this image -- it comes with the
 *  pharo-weak profile, where its four test classes are off the #exclude list
 *  now -- so what is checked here is the mechanism underneath it, on an
 *  ephemeron class made on the spot.
 */
static void
test_bugs4_om(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  The class is an ephemeron and, since MEM-2, so are its instances.
     *
     *  Both methods are compiled here, before any instance exists, because
     *  the first collection after one does fires it -- and an ephemeron
     *  whose class has no #mourn yet reports a doesNotUnderstand on stderr
     *  from the finalization process, which is correct behaviour and pure
     *  noise in a test log.
     */
    check_boolean("Finalizer drainSignalling: nil."
                  " Smalltalk at: #Bugs4Mourned put: 0."
                  " Object ephemeronSubclass: #Bugs4Eph"
                  " instanceVariableNames: 'key note' classVariableNames: ''"
                  " poolDictionaries: '' category: 'Bugs4'."
                  " (Smalltalk at: #Bugs4Eph) compile:"
                  "   'fill key := Object new'"
                  "   classified: 'testing' notifying: nil."
                  " (Smalltalk at: #Bugs4Eph) compile:"
                  "   'mourn Smalltalk at: #Bugs4Mourned put:"
                  "      (Smalltalk at: #Bugs4Mourned) + (key isNil"
                  "        ifTrue: [100] ifFalse: [1])'"
                  "   classified: 'finalization' notifying: nil."
                  " ^(Smalltalk at: #Bugs4Eph) isEphemeron", 1);

    /*
     *  The proof that the INSTANCE is one: its first field is the key, and
     *  an object only the key field names does not survive a collection.
     *  Before the fix both stayed alive for ever, which is what a plain
     *  object does and is exactly the leak.
     *
     *  The key is made inside a method that has returned, for the reason
     *  test_weak_references gives: a doIt's own stack slot above its stack
     *  pointer would otherwise still name it.
     */
    check_integer("| e | e := (Smalltalk at: #Bugs4Eph) new. e fill."
                  " ^(e instVarAt: 1) isNil ifTrue: [0] ifFalse: [1]", 1);

    /*
     *  And #mourn is sent, with the key still there.
     *
     *  Both halves matter.  A count of one says the finalization process
     *  ran at all; the key being readable INSIDE mourn says the collector
     *  handed the ephemeron over intact rather than emptied, which is the
     *  only reason `container removeKey: key' can find anything -- a nil
     *  there scores a hundred and fails this loudly.
     *
     *  Drained here rather than waited for, through the form that arms the
     *  collector to signal NOBODY.  This harness runs its doIts on a bare
     *  context with no Process behind it, so the finalization process
     *  waking in the middle of one has nothing to park what it interrupted
     *  and the whole run ends on `every process is blocked'.  The process
     *  itself is exercised where there is a scheduler to run it: the
     *  pharo-weak profile, whose WeakKeyDictionary tests are on now.
     */
    check_integer("Smalltalk garbageCollect."
                  " Finalizer drainSignalling: nil."
                  " Smalltalk at: #Bugs4Mourned put: 0."
                  " Smalltalk at: #Bugs4Keeper put:"
                  "   (Smalltalk at: #Bugs4Eph) new."
                  " (Smalltalk at: #Bugs4Keeper) fill."
                  " Smalltalk garbageCollect."
                  " Finalizer drainSignalling: nil."
                  " ^Smalltalk at: #Bugs4Mourned", 1);

    /*
     *  Mourned once and not once per collection.  The queue holds the
     *  ephemeron until the message has been sent, and the queue is a root
     *  while it does -- so without clearing the ephemeron bit as the
     *  collector fires it, every later collection would find the same dead
     *  key and report it again.
     */
    check_integer("Smalltalk garbageCollect."
                  " Finalizer drainSignalling: nil."
                  " Smalltalk at: #Bugs4Mourned put: 0."
                  " Smalltalk at: #Bugs4Keeper put:"
                  "   (Smalltalk at: #Bugs4Eph) new."
                  " (Smalltalk at: #Bugs4Keeper) fill."
                  " Smalltalk garbageCollect. Finalizer drainSignalling: nil."
                  " Smalltalk garbageCollect. Finalizer drainSignalling: nil."
                  " Smalltalk garbageCollect. Finalizer drainSignalling: nil."
                  " ^Smalltalk at: #Bugs4Mourned", 1);

    /*
     *  And an ephemeron NOTHING reaches is not mourned at all: there is
     *  nobody left to hear the message, and resurrecting it to send one
     *  would keep a dead dictionary's dead keys alive a cycle at a time for
     *  as long as the image ran.  It is swept with its key.
     */
    check_integer("Smalltalk garbageCollect."
                  " Finalizer drainSignalling: nil."
                  " Smalltalk at: #Bugs4Mourned put: 0."
                  " Smalltalk at: #Bugs4Keeper put: nil."
                  " (Smalltalk at: #Bugs4Eph) new fill."
                  " Smalltalk garbageCollect. Finalizer drainSignalling: nil."
                  " ^Smalltalk at: #Bugs4Mourned", 0);

    /*  The finalization process exists and is waiting, not finished.  */
    check_class("Finalizer process", "Process");
    check_boolean("(Finalizer primNextMournedObjectSignalling: nil) isNil", 1);

    /*
     *  A shallowCopy keeps the shape its class asks for.  It used to
     *  allocate an ordinary pointer object whatever the receiver was, so
     *  `aWeakArray copy' answered something strong in every slot -- and
     *  WeakKeyDictionary>>postCopy copies every association, which turned a
     *  copied weak dictionary into one that holds its keys for ever.
     */
    check_integer("| w | w := (WeakArray new: 3) copy."
                  " Unwind fillWeakly: w. Smalltalk garbageCollect."
                  " ^w livingCount", 0);

    /*
     *  MEM-6: becomeForward: of a Symbol is refused.  Two-way become: has
     *  refused it since Bugs3 B21 and one-way is the worse of the two: it
     *  leaves the source Symbol naming nobody, so every compiled literal
     *  that held it now spells something else while asSymbol interns a
     *  second Symbol under the old spelling.
     */
    check_string("[#bugs4Sym becomeForward: #bugs4Other. 'allowed']"
                 " on: Error do: [:e | 'refused']", "refused");
    check_boolean("'bugs4Sym' asSymbol == #bugs4Sym", 1);

    /*
     *  Primitive 249, all or none.  It checked every pair and then
     *  forwarded them one safepoint at a time, so a pair refused at a
     *  later safepoint left the earlier ones forwarded; every pair is now
     *  read, checked and forwarded at one.  Here the Symbol is refused
     *  and the Array beside it must not move either.  And it read a String
     *  as an array of oops, past its end (Bugs5 INTERP-9): both sides must
     *  be pointer objects.
     */
    check_oop("| a b c d h | a := Array with: 1. b := Array with: 2. "
              "c := Array with: 3. d := Array with: 4. "
              "h := Array with: a with: c. "
              "(Array with: a with: c) elementsForwardIdentityTo: "
              "(Array with: b with: d). "
              "^(h at: 1) == b and: [(h at: 2) == d]", ST_TRUE, "true");
    check_oop("| a b h | a := Array with: 1. b := Array with: 2. "
              "h := Array with: a. "
              "[(Array with: a with: #bugs5Sym) elementsForwardIdentityTo: "
              "(Array with: b with: #bugs5Other)] on: Error do: [:e | nil]. "
              "^(h at: 1) == a", ST_TRUE, "true");
    check_string("['abc' copy elementsForwardIdentityTo: 'abc' copy. "
                 "'allowed'] on: Error do: [:e | 'refused']", "refused");


    /*
     *  MEM-5 -- become: of a process a worker is RUNNING -- is not checked
     *  here, and the omission is deliberate rather than an oversight.  The
     *  guard walks each registered interpreter's active process, and this
     *  harness evaluates its doIts on a bare interpreter that has never
     *  been through the scheduler: there is no worker holding a process for
     *  the guard to find, so a become: here would be answering a different
     *  question.  It takes a second worker to ask, which is
     *  `./st2026 -serve ... -workers 4', a forked spinner, and become:.
     */

    /*
     *  And a class whose methodDict has been replaced with a String.
     *  instVarAt:put: stores any object into any named field and methodDict
     *  is an ordinary named field, so nothing refuses the store -- while the
     *  method lookup read the answer of OM_method_dict_capacity as a count
     *  of OOPS and OM_fetch_word_length answers a byte object's length in
     *  BYTES.  The send has to end at doesNotUnderstand:, which is where a
     *  class somebody has taken apart belongs, rather than in memory past
     *  the end of the string.
     */
    check_string("| cls held answer | Object subclass: #Bugs4MD"
                 " instanceVariableNames: '' classVariableNames: ''"
                 " poolDictionaries: '' category: 'Bugs4'."
                 " cls := Smalltalk at: #Bugs4MD."
                 " held := cls instVarAt: 2."
                 " cls instVarAt: 2 put: (String new: 400)."
                 " answer := [cls new bugs4NoSuchSelector. 'ran']"
                 "   on: MessageNotUnderstood do: [:e | 'dnu']."
                 " cls instVarAt: 2 put: held."
                 " ^answer", "dnu");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs4 -- the fourth audit, docs.  One function per area, filled in by the
 *  fix for each finding it names; empty until then.
 */
static void
test_bugs4_docs(void)
{
}

/*
 *  Bugs5 medium findings, om.  One check or more per fix; empty until then.
 */
static void
test_bugs5_om(void)
{
    char    dir[] = "/tmp/st_bugs5_om_XXXXXX";
    char    tmp[256];
    char    expression[1024];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  OM-7: a snapshot that fails gives Delay's AccessProtect back.
     *  preSnapshot takes it and only postSnapshot released it, so primitive
     *  97 failing -- here because the .tmp it writes through is a directory
     *  -- left it held, and the next Delay waited on it for ever.  Both the
     *  lock's count and a Delay that has to get through it are asked.
     */
    if (!mkdtemp(dir)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL OM-7: cannot make a scratch directory\n");
    } else {
        snprintf(tmp, sizeof tmp, "%s/x.im.tmp", dir);
        mkdir(tmp, 0700);
        snprintf(expression, sizeof expression,
                 "| failed t | failed := [Smalltalk snapshotAs: '%s/x'. false]"
                 " on: Error do: [:e | e return: true]."
                 " t := Time millisecondClockValue."
                 " (Delay forMilliseconds: 20) wait."
                 " ^failed printString, ' ',"
                 " ((Delay classPool at: #AccessProtect) instVarAt: 3)"
                 " printString, ' ',"
                 " ((Time millisecondClockValue - t) >= 15) printString",
                 dir);
        check_string(expression, "true 1 true");
        rmdir(tmp);
        snprintf(tmp, sizeof tmp, "%s/x.im", dir);
        unlink(tmp);
        snprintf(tmp, sizeof tmp, "%s/x.im.changes", dir);
        unlink(tmp);
        rmdir(dir);
    }

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs5 medium findings, interp.  One check or more per fix; empty until then.
 */
static void
test_bugs5_interp(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  INTERP-2: the size of a new CompiledMethod was a uint32_t sum that a
     *  bytecode count near 2^32 wrapped to nothing, and the header was then
     *  written into an object of zero bytes.  Refused now.
     */
    check_string("[CompiledMethod newMethod: 4294967288 header: 0. 'made']"
                 " on: Error do: [:e | 'refused']", "refused");
    check_string("[CompiledMethod newMethod: 4294967296 header: 0. 'made']"
                 " on: Error do: [:e | 'refused']", "refused");

    /*
     *  INTERP-3: 93, 100 and 136 took any object as the semaphore to signal
     *  later, and the timer then wrote a Semaphore's fields into it.  Only
     *  a Semaphore or nil is accepted; nil still disarms.
     */
    check_string("[Processor signal: 'abc' copy atMilliseconds: (ByteArray new: 4)."
                 " 'armed'] on: Error do: [:e | 'refused']", "refused");
    check_string("ProcessorScheduler compile: 'bugs5Signal: s atTime: t"
                 " <primitive: 136> ^#refused' classified: 'bugs5'."
                 " ^(Processor bugs5Signal: Object new atTime: 0) printString",
                 "refused");
    check_boolean("^(Processor bugs5Signal: nil atTime: 0) == Processor", 1);
    check_string("[InputState basicNew primInputSemaphore: 'abc' copy. 'accepted']"
                 " on: Error do: [:e | 'refused']", "refused");

    /*
     *  INTERP-4 (a): a BlockClosure's outerContext was trusted to be a
     *  context.  An Array shaped like one ran the block with whatever
     *  receiver the Array held, and asContext (primitive 207) took any
     *  receiver at all.
     */
    check_string("| b o | b := [self]. o := Array new: 10."
                 " o at: 4 put: thisContext method. o at: 6 put: 42."
                 " b instVarAt: 1 put: o."
                 " ^([b value] on: Error do: [:e | #refused]) printString",
                 "refused");
    check_string("| o | o := Array new: 10. o at: 4 put: thisContext method."
                 " o at: 6 put: 42."
                 " ^([(Array with: o with: 1 with: 0) withArgs: #() executeMethod:"
                 " (BlockClosure compiledMethodAt: #asContext)]"
                 " on: Error do: [:e | #refused]) printString", "refused");
    /*
     *  (b): a BlockContext's home was trusted the same way; an Array there
     *  supplied the receiver, so #corruptMethod went to an object of the
     *  Array's choosing.  Now the block is abandoned with a CorruptMethod.
     */
    check_string("| c b | Object subclass: #Bugs5Home instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: '' category: 'Bugs5'."
                 " c := Smalltalk at: #Bugs5Home."
                 " c compile: 'corruptMethod ^#confused' classified: 'bugs5'."
                 " b := BlockContext new: 10. b instVarAt: 4 put: 0."
                 " b instVarAt: 5 put: 1."
                 " b instVarAt: 6 put: ((Array new: 10) at: 6 put: c new; yourself)."
                 " ^([b value] on: Error do: [:e | e class name]) asString",
                 "CorruptMethod");
    /*  (c): the arguments of a BlockContext were stored past its end.  */
    check_string("| b | b := BlockContext new: 0. b instVarAt: 4 put: 1."
                 " b instVarAt: 5 put: 1. b instVarAt: 6 put: thisContext."
                 " ^([b value: 3] on: Error do: [:e | #refused]) printString",
                 "refused");
    /*
     *  (d): the method lookup read a method dictionary out of whatever the
     *  superclass field held.  Only ASAN sees the stray read; the send must
     *  end at doesNotUnderstand:.
     */
    check_string("| c | Object subclass: #Bugs5Super instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: '' category: 'Bugs5'."
                 " c := Smalltalk at: #Bugs5Super. c instVarAt: 1 put: Object new."
                 " ^([c new bugs5Zork] on: MessageNotUnderstood do: [:e | #dnu])"
                 " printString", "dnu");
    /*
     *  (e): anything in a method dictionary was run as a CompiledMethod --
     *  here a ByteArray whose first word reads as a quick-return-self
     *  header -- and a flag-6 header named a field the receiver lacks.
     */
    check_string("| c | Object subclass: #Bugs5NotMethod instanceVariableNames: ''"
                 " classVariableNames: '' poolDictionaries: '' category: 'Bugs5'."
                 " c := Smalltalk at: #Bugs5NotMethod."
                 " c addSelector: #bugs5Zork withMethod: #[1 160 0 0 0 0 0 0]."
                 " ^([c new bugs5Zork] on: MessageNotUnderstood do: [:e | #dnu])"
                 " printString", "dnu");
    check_string("| m | m := CompiledMethod newMethod: 0 header: 28544."
                 " ^([3 withArgs: #() executeMethod: m]"
                 " on: Error do: [:e | e class name]) asString", "CorruptMethod");

    /*
     *  INTERP-5: a stack pointer on the last slot of the sender left the
     *  answer nowhere to go; the push stopped the interpreter.  Now the
     *  sender is abandoned with a CorruptMethod a handler can catch, and
     *  the expression goes on.
     */
    check_string("| r | Object compile: 'bugs5Overflow | c n |"
                 " c := thisContext sender. n := c class instSize + c basicSize."
                 " c instVarAt: 3 put: n - 6. ^1' classified: 'bugs5'."
                 " r := [nil bugs5Overflow] on: Error do: [:e | e class name]."
                 " Object removeSelector: #bugs5Overflow."
                 " ^r asString, ' 5'", "CorruptMethod 5");

    /*
     *  INTERP-6: a `^' to a dead home through an ensure: ran every unwind
     *  block to the bottom of the stack before failing.  Now it is a
     *  cannotReturn: first, and the ensure blocks run as the handler
     *  unwinds.
     */
    check_string("| log | log := OrderedCollection new."
                 " Object compile: 'bugs5Dead: log ^[:x | [^x] ensure:"
                 " [log add: #inner]]' classified: 'bugs5'."
                 " [[(nil bugs5Dead: log) value: 9] ensure: [log add: #outer]]"
                 " on: Error do: [:e | log add: #handler. -1]."
                 " Object removeSelector: #bugs5Dead:."
                 " ^log asArray printString", "(handler inner outer )");

    /*
     *  INTERP-7: a Symbol was writable through basicAt:put:, primitive 105
     *  and primitive 234; only become: was refused.  Interning, which
     *  writes a Symbol nobody has seen yet, must still work.
     */
    check_string("[#bugs5Seven basicAt: 1 put: $y] on: Error do: [:e | nil]."
                 " [#bugs5Seven primReplaceFrom: 1 to: 4 with: 'york'"
                 " startingAt: 1] on: Error do: [:e | nil]."
                 " ^#bugs5Seven asString", "bugs5Seven");
    check_boolean("^('bugs5', 'Seven') asSymbol == #bugs5Seven", 1);
    check_string("[Object primMigrate: (Array with: #bugs5Seven)"
                 " to: (Array with: 'york' copy) permuting: #() oldNamed: 0]"
                 " on: Error do: [:e | nil]. ^#bugs5Seven class name asString",
                 "Symbol");
    check_boolean("^('bugs5Fresh', 'Interned') asSymbol"
                  " == ('bugs5FreshInterned' copy asSymbol)", 1);

    test_dialect = saved;
}

/*
 *  Bugs5 medium findings, kern.  One check or more per fix; empty until then.
 */
static void
test_bugs5_kern(void)
{
    int saved = test_dialect;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERN-5: a negative bitAnd:/bitOr:/bitXor: whose magnitude needs one
     *  byte more than the longer operand.  Both answered 0: the result was
     *  allocated at the operands' length and the one non-zero byte of the
     *  magnitude fell just past it.
     */
    check_boolean("^(-1 bitXor: (1 bitShift: 128) - 1) = (1 bitShift: 128) negated",
                  1);
    check_boolean("^(((1 bitShift: 64) - 1) negated bitAnd: "
                  "((1 bitShift: 128) - 2) negated) = (1 bitShift: 128) negated",
                  1);

    /*
     *  KERN-6: gcd: was Silver's binary algorithm, a full-length subtract
     *  and shift per bit, so a large number against a small one ran out of
     *  this harness's twenty million bytecodes -- and so did reducing a
     *  Fraction, which is gcd: between two large numbers, now Lehmer's.
     */
    check_integer("^((10 raisedTo: 2000) + 1) * 7 gcd: 49", 7);
    check_boolean("| g | g := (3 raisedTo: 1500) + 2. "
                  "^(((7 raisedTo: 1200) + 1) * g gcd: ((5 raisedTo: 1350) + 3) * g) "
                  "= (2 * g)", 1);
    check_boolean("^((2/3) + (1/(10 raisedTo: 600))) denominator "
                  "= (3 * (10 raisedTo: 600))", 1);
    check_integer("^(0 gcd: 0) + (12 gcd: 0) + (-4 gcd: 6)", 14);

    /*
     *  KERN-8: setToEnd on a plain WriteStream went back to where the
     *  stream stood before its writes, and the next write went over them.
     */
    check_string("| s | s := WriteStream on: String new. "
                 "s nextPutAll: 'abc'; setToEnd; nextPutAll: 'def'. ^s contents",
                 "abcdef");

    test_dialect = saved;
}

/*
 *  Bugs5 medium findings, tonel.  One check or more per fix.
 */
static void
test_bugs5_tonel(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  COMP-3: the Tonel writer took a method's pattern to be two words a
     *  keyword, so `with:x and:y' swallowed `^[x' and `+' and the body lost
     *  a bracket; the reader took the selector from white-space words, so
     *  a reload read #with:x and removed with:and: as gone from the file.
     *  Both now read the pattern as the compiler does.
     */
    check_integer("^TonelWriter new patternLengthOf: 'with:x and:y ^[x + y] value'"
                  " selector: #with:and:", 12);
    check_integer("^TonelWriter new patternLengthOf: '+x ^x' selector: #+", 2);
    check_integer("^TonelWriter new patternLengthOf: 'at:i \"c\" put:v \"d\" ^i'"
                  " selector: #at:put:", 14);
    check_integer("TonelWriter new patternLengthOf: 'bare' selector: #bare", 4);
    check_string("^TonelReader new selectorOf: 'with:x and:y', "
                 "(String with: Character cr), '^[x + y] value'", "with:and:");

    /*
     *  COMP-6: the Browser's format printed source that meant something
     *  else.  Each case is formatted, compiled, and run.
     */
    check_integer("Object compile: (Compiler new format: 'bugs5FmtSelf"
                  " ^3 = 3 ifTrue: [self] ifFalse: [0]' in: Object notifying: nil)"
                  " classified: 'bugs5' notifying: nil. ^42 bugs5FmtSelf", 42);
    check_integer("Object compile: (Compiler new format: 'bugs5FmtCascade"
                  " ^Array with: (3 + 4; yourself)' in: Object notifying: nil)"
                  " classified: 'bugs5' notifying: nil. ^nil bugs5FmtCascade first",
                  3);
    check_boolean("| r | Object compile: (Compiler new format: 'bugs5FmtLit"
                  " ^Array with: #''hello world'' with: #(true #[1] #true) with: -0.0'"
                  " in: Object notifying: nil) classified: 'bugs5' notifying: nil."
                  " r := nil bugs5FmtLit."
                  " ^(r first isSymbol and: [((r at: 2) at: 1) == true])"
                  " and: [((r at: 2) at: 2) class == ByteArray"
                  " and: [((r at: 2) at: 3) == #true"
                  " and: [(r at: 3) printString = '-0.0']]]", 1);
    check_integer("Object compile: (Compiler new format: 'bugs5FmtPragma <bugs5Tag>"
                  " ^1' in: Object notifying: nil) classified: 'bugs5' notifying: nil."
                  " ^(Object compiledMethodAt: #bugs5FmtPragma) pragmas size", 1);
    check_boolean("Object compile: (Compiler new format: 'bugs5FmtBlock"
                  " ^[:x] value: 7' in: Object notifying: nil) classified: 'bugs5'"
                  " notifying: nil. ^nil bugs5FmtBlock isNil", 1);

    /*
     *  FILES-3: past the 22 bits a trailer holds, the compile raised but the
     *  method had been installed first, with no source, and its source had
     *  been appended anyway.  The changes stream is swapped for one already
     *  4 MB long for the length of the check.
     */
    check_string("| old r | old := SourceFiles at: 2."
                 " SourceFiles at: 2 put: (ReadWriteStream with: (String new: 4194304))."
                 " [r := [Object compile: 'bugs5Full ^42' classified: 'bugs5'"
                 " notifying: nil. 'compiled'] on: Error do: [:e | e return: 'refused']."
                 " r := r, ' ', (Object includesSelector: #bugs5Full) printString,"
                 " ' ', (SourceFiles at: 2) size printString]"
                 " ensure: [SourceFiles at: 2 put: old]. ^r",
                 "refused false 4194304");

    /*
     *  FILES-4: a write-back compares the file's stamp first, and refuses
     *  -- writing nothing -- when the file has changed since it was read.
     */
    check_string("| name e r text f | name := 'bugs5-files4.st'."
                 " f := Disk textFile: name. f nextPutAll: 'edited on disk'; close."
                 " e := TonelSource new setName: #TonelError path: name."
                 " e noteType: 'Class' prefix: nil comment: nil."
                 " e recordStamp: #(1 1)."
                 " r := e writeBack: TonelError."
                 " f := Disk textFile: name. text := f contentsOfEntireFile. f close."
                 " Disk removeKey: name."
                 " ^(r isNil ifTrue: ['written'] ifFalse: ['refused']), ' ',"
                 " (text = 'edited on disk') printString", "refused true");

    /*
     *  FILES-5: a line feed in a literal survives being asked for its source,
     *  and is refused -- not quietly turned into a carriage return -- by the
     *  Tonel writer and by a text file's chunk writer.
     */
    check_boolean("Object compile: 'bugs5Lf ^''a', (String with: (Character value: 10)),"
                  " 'b''' classified: 'bugs5' notifying: nil."
                  " ^(Object sourceCodeAt: #bugs5Lf) includes: (Character value: 10)", 1);
    check_string("| r | TonelError compile: 'bugs5Lf ^''a', (String with: (Character"
                 " value: 10)), 'b''' classified: 'bugs5' notifying: nil."
                 " r := [TonelWriter sourceFor: TonelError. 'written']"
                 " on: TonelError do: [:e | e return: 'refused']."
                 " TonelError removeSelector: #bugs5Lf. ^r", "refused");
    check_string("| f r | f := Disk textFile: 'bugs5-chunk.st'."
                 " r := [f nextChunkPut: 'a', (String with: (Character value: 10)). 'written']"
                 " on: Error do: [:e | e return: 'refused']."
                 " f close. Disk removeKey: 'bugs5-chunk.st'. ^r", "refused");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs5 medium findings, net.  One check or more per fix; empty until then.
 */
static void
test_bugs5_net(void)
{
}

/*
 *  Bugs5 medium findings, sys.  One check or more per fix; empty until then.
 */
/*
 *  Run a command line and answer whether its output contains `want'.  The
 *  output goes to a file in `dir' and is read back whole; the command is
 *  given as built, so a caller that needs a long argument builds it.
 */
static int
bugs5_sys_output_has(const char *dir, const char *command, const char *want)
{
    char        out[320];
    char       *line;
    char       *text;
    size_t      size;
    long        length;
    FILE       *f;
    int         found = 0;

    snprintf(out, sizeof out, "%s/out.txt", dir);
    size = strlen(command) + strlen(out) + 16;
    line = malloc(size);
    if (!line)
        return 0;
    snprintf(line, size, "%s >%s 2>&1", command, out);
    (void) system(line);
    free(line);
    f = fopen(out, "rb");
    if (!f)
        return 0;
    if (fseek(f, 0, SEEK_END) == 0 && (length = ftell(f)) >= 0
     && fseek(f, 0, SEEK_SET) == 0
     && (text = malloc((size_t) length + 1)) != NULL) {
        length = (long) fread(text, 1, (size_t) length, f);
        text[length] = '\0';
        found = strstr(text, want) != NULL;
        free(text);
    }
    fclose(f);
    return found;
}

static void
test_bugs5_sys(void)
{
    char        dir[] = "/tmp/st2026-bugs5-sys-XXXXXX";
    char        path[512];
    char        expression[2048];
    char       *command;
    size_t      size;
    FILE       *f;
    int         i;

    if (!mkdtemp(dir)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot make a scratch directory for the Bugs5 sys"
               " checks\n");
        return;
    }

    /*
     *  GUI-2.  An assignment to a name nobody declared said `cannot assign
     *  to', and the complaint was placed after the right-hand side; it is
     *  `undeclared variable', at the name -- position 1 here, not 13.
     */
    check_string("| a | a := Compiler compileSource: 'zzBugs5W := 3 + 4'"
                 " for: UndefinedObject noPattern: true"
                 " declaringUndeclared: false."
                 " ^(a at: 3) , ' @ ' , (a at: 5) printString",
                 "undeclared variable 'zzBugs5W' @ 1");
    check_string("| a | a := Compiler compileSource: 'self := 3 + 4'"
                 " for: UndefinedObject noPattern: true"
                 " declaringUndeclared: false. ^a at: 3",
                 "cannot assign to 'self'");

    /*
     *  FILES-7.  The listing stopped at 4,096 names, and includesKey: --
     *  which read the listing -- could not see a dot file at all.
     */
    for (i = 0; i < 5000; ++i) {
        snprintf(path, sizeof path, "%s/f%04d", dir, i);
        f = fopen(path, "w");
        if (f)
            fclose(f);
    }
    snprintf(path, sizeof path, "%s/.env", dir);
    f = fopen(path, "w");
    if (f) {
        fputs("secret\n", f);
        fclose(f);
    }
    snprintf(expression, sizeof expression,
             "(Disk directoryNamed: '%s') fileNames size", dir);
    check_integer(expression, 5000);
    snprintf(expression, sizeof expression,
             "(Disk directoryNamed: '%s') includesKey: '.env'", dir);
    check_boolean(expression, 1);
    snprintf(expression, sizeof expression,
             "Disk includesKey: '%s/.env'", dir);
    check_boolean(expression, 1);
    snprintf(expression, sizeof expression,
             "Disk includesKey: '%s/no-such-file'", dir);
    check_boolean(expression, 0);
    for (i = 0; i < 5000; ++i) {
        snprintf(path, sizeof path, "%s/f%04d", dir, i);
        (void) unlink(path);
    }

    /*
     *  FILES-8.  rename: ignored a failure and replaced an existing file;
     *  newFileNamed: opened an existing file, and closing emptied it.
     */
    snprintf(path, sizeof path, "%s/a.txt", dir);
    f = fopen(path, "w");
    if (f) {
        fputs("aaaa\n", f);
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/c.txt", dir);
    f = fopen(path, "w");
    if (f) {
        fputs("cccc\n", f);
        fclose(f);
    }
    snprintf(expression, sizeof expression,
             "| file | file := (Disk file: '%s/a.txt') file."
             " ^[file rename: '%s/nodir/x.txt'. 'renamed']"
             " on: Error do: [:e | file fileName = '%s/a.txt']",
             dir, dir, dir);
    check_boolean(expression, 1);
    snprintf(expression, sizeof expression,
             "[(Disk file: '%s/a.txt') file rename: '%s/c.txt'. 'renamed']"
             " on: Error do: [:e | (FileStream oldFileNamed: '%s/c.txt')"
             " contentsOfEntireFile]",
             dir, dir, dir);
    check_string(expression, "cccc\n");
    snprintf(expression, sizeof expression,
             "[(FileStream newFileNamed: '%s/c.txt') close. 'opened']"
             " on: Error do: [:e | (FileStream oldFileNamed: '%s/c.txt')"
             " contentsOfEntireFile]",
             dir, dir);
    check_string(expression, "cccc\n");
    snprintf(expression, sizeof expression,
             "| s | s := FileStream newFileNamed: '%s/new.txt'."
             " s nextPutAll: 'hi'. s close."
             " ^(FileStream oldFileNamed: '%s/new.txt') contentsOfEntireFile",
             dir, dir);
    check_string(expression, "hi");
    snprintf(expression, sizeof expression,
             "(Disk file: '%s/a.txt') file rename: '%s/b.txt'."
             " ^(Disk includesKey: '%s/b.txt')"
             " & (Disk includesKey: '%s/a.txt') not",
             dir, dir, dir, dir);
    check_boolean(expression, 1);

    if (access(st_test_binary(), X_OK) != 0) {
        ++st_test_checks;
        if (getenv("ST2026_BIN")) {
            ++st_test_failures;
            printf("  FAIL no st2026 binary at %s\n", st_test_binary());
        } else
            printf("  (skipping the Bugs5 sys command-line checks:"
                   " no st2026)\n");
        goto done;
    }

    /*
     *  DOCS-1.  -eval copied its text into 4096 bytes and compiled what was
     *  left: 4,100 spaces in front of `3 + 4' answered nil.
     */
    size = 8192;
    command = malloc(size);
    if (command) {
        snprintf(command, size,
                 "\"$ST2026\" -bootstrap -profile " PROFILE " -eval \"%*s3 + 4\"",
                 4100, "");
        ++st_test_checks;
        if (!bugs5_sys_output_has(dir, command, "\n7\n")) {
            ++st_test_failures;
            printf("  FAIL -eval of a text longer than 4 KB should answer"
                   " 7\n");
        }
        free(command);
    }

    /*
     *  DOCS-1, doctests.  A long wrong doctest was cut at 2,047 bytes,
     *  failed to compile, and was counted as needing something not here.
     */
    snprintf(path, sizeof path, "%s/doctest.st", dir);
    f = fopen(path, "w");
    if (f) {
        fprintf(f, "!Object methodsFor: 'bugs5'!\nzzBugs5Doctest\n"
                   "\t\"(%*s3 + 4) >>> 8\"\n\t^ 1! !\n", 2100, "");
        fclose(f);
    }
    snprintf(expression, sizeof expression,
             "\"$ST2026\" -bootstrap -profile " PROFILE " -doctests %s", path);
    ++st_test_checks;
    if (!bugs5_sys_output_has(dir, expression, "0 passed, 1 wrong, 0 need")) {
        ++st_test_failures;
        printf("  FAIL a long wrong doctest should be counted wrong\n");
    }

    /*
     *  OM-11.  -startup was compiled as the Blue Book, so a block temporary
     *  was one slot for every iteration: (31 31 31), where -eval of the same
     *  text answers (11 21 31).  -serve resumes the startup process.
     */
    snprintf(expression, sizeof expression,
             "\"$ST2026\" -bootstrap -profile " PROFILE " -startup '| bs |"
             " bs := OrderedCollection new. 1 to: 3 do: [:i | | ms |"
             " ms := i * 10. bs add: [| s | s := 1. ms + s]]."
             " (bs collect: [:b | b value]) asArray printNl. Smalltalk quit'"
             " -o %s/om11.im >/dev/null 2>&1"
             " && \"$ST2026\" -serve %s/om11.im -workers 1", dir, dir);
    ++st_test_checks;
    if (!bugs5_sys_output_has(dir, expression, "(11 21 31 )")) {
        ++st_test_failures;
        printf("  FAIL -startup should be compiled with closures\n");
    }

done:
    snprintf(expression, sizeof expression, "rm -rf %s", dir);
    (void) system(expression);
}

/*
 *  Bugs5 low findings, om.
 *
 *  Most of the area's fixes need a worker pool, a class of their own or a
 *  second run of an image, and are checked in test_serve_faults; this is
 *  the one that is a C function with a C contract.
 */
static void
test_bugs5_low_om(void)
{
    /*
     *  INTERP-11: a send's trace line reads no more than ST_TRACE_MAX_ARGS
     *  arguments.  The interpreter gathers them into an array that size and
     *  passed the send's own count, so a nine-argument send under
     *  ST_EVAL_TRACE=s read a ninth slot past the end of it.  Given nine
     *  here, the ninth a marker no line should print: the line must stop
     *  after eight and say that more were elided.
     */
    {
        st_oop  args[ST_TRACE_MAX_ARGS + 1];
        FILE   *stream = tmpfile();
        char    line[2048];
        size_t  n = 0;
        unsigned i;

        for (i = 0; i < ST_TRACE_MAX_ARGS; ++i)
            args[i] = OM_int_oop((st_int) (i + 1));
        args[ST_TRACE_MAX_ARGS] = OM_int_oop(424242);
        ++st_test_checks;
        if (!stream) {
            ++st_test_failures;
            printf("  FAIL INTERP-11: no temporary file for the trace\n");
        } else {
            ST_trace_set(ST_TRACE_SENDS, stream);
            ST_trace_send(ST_NIL, ST_NIL,
                          ST_TRACE_MAX_ARGS + 1, args);
            ST_trace_set(ST_TRACE_OFF, NULL);
            rewind(stream);
            n = fread(line, 1, sizeof line - 1, stream);
            line[n] = '\0';
            fclose(stream);
            if (strstr(line, "424242") || !strstr(line, " 8 ...")) {
                ++st_test_failures;
                printf("  FAIL INTERP-11: a nine-argument send traced as"
                       " '%s'; want eight arguments and ' ...'\n", line);
            }
        }
    }
}

static void
test_bugs5_low_sched(void)
{
}

static void
test_bugs5_low_kern(void)
{
    int     saved = test_dialect;
    char    expression[2048];
    char    digits[1301];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERN-9: with:collect: on a SortedCollection sorted the answers, so
     *  the pairing with the receiver's elements was lost, and answers that
     *  cannot be compared raised from inside the sort.
     */
    check_string("^(#(1 2 3) asSortedCollection with: #(30 20 10)"
                 " collect: [:a :b | b]) asArray printString",
                 "(30 20 10 )");
    check_string("^(#(1 2 3) asSortedCollection with: #(4 5 6)"
                 " collect: [:a :b | nil]) class name",
                 "OrderedCollection");

    /*
     *  KERN-10: an e with no exponent after it was taken as one, and read
     *  as e0: '12e' was 12.0, and the stream was left past the e.
     */
    check_string("^'12e' asNumber printString", "12");
    check_string("^'1e+5' asNumber printString", "100000.0");   /*  a signed exponent, Bugs6 KERNA-10  */
    check_string("^'1.5e' asNumber printString", "1.5");
    check_string("| s | s := ReadStream on: '5east'. Number readFrom: s."
                 " ^s upToEnd", "east");
    check_string("^'25e-2' asNumber printString", "0.25");

    /*
     *  KERN-11: a subnormal printed fifteen digits where far fewer read
     *  back -- the smallest double was 4.94065645841247e-324.
     */
    check_string("^5.0e-324 printString", "5.0e-324");
    check_string("^1.0e-320 printString", "1.0e-320");
    check_boolean("^(Number readFrom: 1.0e-320 printString) = 1.0e-320", 1);

    /*
     *  KERN-12: floorLog: was 0 for every positive receiver under one,
     *  and for zero and negatives.
     */
    check_integer("^0.001 floorLog: 10", -3);
    check_integer("^(1/1000) floorLog: 10", -3);
    check_integer("^(1/1001) floorLog: 10", -4);
    check_integer("^1.0e-300 floorLog: 10", -300);
    check_integer("^5.0e-324 floorLog: 2", -1074);
    check_integer("^0.5 floorLog: 2", -1);
    check_boolean("^[0 floorLog: 10. false] on: Error do: [:e | true]", 1);
    check_boolean("^[-0.5 floorLog: 10. false] on: Error do: [:e | true]", 1);

    /*
     *  KERN-13: a Fraction past the double range went through asFloat
     *  to inf or 0, and so did a big Integer raised to a fraction.
     */
    check_string("^((10 raisedTo: 400) / 3) sqrt printString",
                 "5.773502691896257e199");
    check_string("^(1/(10 raisedTo: 400)) ln printString",
                 "-921.0340371976182");
    check_string("^((10 raisedTo: 400) / 3) log printString",
                 "399.52287874528025");
    check_string("^((2 raisedTo: 2000) raisedTo: 1/2) printString",
                 "1.0715086071862673e301");
    check_string("^((1/(10 raisedTo: 400)) raisedTo: 0.5) printString",
                 "1.0e-200");

    /*
     *  KERN-14: nextLine and lines knew LF and CR LF and not a bare CR,
     *  which is what WriteStream>>cr writes.
     */
    check_integer("^(ReadStream on: 'line1', (String with: Character cr),"
                  " 'line2') nextLine size", 5);
    check_string("| s | s := ReadStream on: 'a', (String with: Character cr"
                 " with: Character lf), 'b', (String with: Character cr), 'c'."
                 " ^s nextLine, s nextLine, s nextLine", "abc");
    check_string("^('a', (String with: Character cr), 'b', (String with:"
                 " Character lf), 'c', (String with: Character lf)) lines"
                 " printString", "('a' 'b' 'c' )");

    /*
     *  KERN-15: a year under 100 was taken as 19xx in newDay:month:year:,
     *  so a Date before AD 100 could not be made or stored.
     */
    check_string("^(Date newDay: 1 month: #January year: -5) printString",
                 "1 January -5");
    check_boolean("| d | d := Date fromDays: -700000."
                  " ^(Compiler evaluate: d storeString) = d", 1);
    check_boolean("| d | d := Date newDay: 3 month: #March year: 50."
                  " ^(Compiler evaluate: d storeString) = d", 1);
    check_string("^(Date readFromString: '19 June -16') printString",
                 "19 June -16");
    check_string("^(Date readFromString: '5-apr-82') printString",
                 "5 April 1982");

    /*
     *  KERN-6-alongside: an integer literal of 1,234 digits or more was
     *  built in a fixed 512-byte buffer, and when it did not fit the
     *  compiler took the builder's nil as the literal's value.
     */
    memset(digits, '1', 1300);
    digits[1300] = '\0';
    snprintf(expression, sizeof expression,
             "^%s = ((10 raisedTo: 1300) - 1 // 9)", digits);
    check_boolean(expression, 1);

    test_dialect = saved;
}

static void
test_bugs5_low_comp(void)
{
    char        dir[] = "/tmp/st2026-bugs5-comp-XXXXXX";
    char        path[512];
    char        command[2048];
    FILE       *f;

    /*
     *  GUI-3.  The save prompt is given a file name and wants a prefix;
     *  typing zz.im wrote zz.im.im, because the suffix came off only after
     *  a name had been refused.  getImagePrefix passes every answer
     *  through this.
     */
    check_string("Smalltalk imagePrefixFrom: 'zz.im'", "zz");
    check_string("Smalltalk imagePrefixFrom: 'zz.IMAGE'", "zz");
    check_string("Smalltalk imagePrefixFrom: 'zz'", "zz");
    check_string("Smalltalk imagePrefixFrom: '.im'", ".im");

    /*
     *  COMP-7.  Two methods 1983's Decompiler could not read, decompiled
     *  to their text: a conditional whose arms both return (the dead jump
     *  and pop after it), and a closure.  test_serve_faults decompiles the
     *  whole image.
     */
    check_string("(Object decompile: #isKindOf:) decompileString",
                 "isKindOf: t1 \r\tself class == t1\r\t\tifTrue: [^true]"
                 "\r\t\tifFalse: [^self class inheritsFrom: t1]");
    check_string("(Collection decompile: #select:thenDo:) decompileString",
                 "select: t1 thenDo: t2 \r\tself do: [:t3 | (t1 value: t3)"
                 "\r\t\t\tifTrue: [t2 value: t3]]");
    /*
     *  And a method whose inlined block declares a temporary its closure
     *  shares -- the vector the compiler makes where the block begins,
     *  not in the prologue (Bugs6 COMP-5) -- decompiles, and the text
     *  compiles and answers what the original answers.  The three such
     *  methods of the image were the count that would not go to nought.
     */
    check_integer("Object compile: 'zzInVec | x | x isNil ifTrue: [ | t | t := 1. "
                  "x := [t + 1] ]. ^x value'. "
                  "Object compile: ((Object decompile: #zzInVec) decompileString "
                  "copyReplaceAll: 'zzInVec' with: 'zzInVecBack'). "
                  "^nil zzInVecBack + nil zzInVec", 4);
    evaluate("Object removeSelector: #zzInVec; removeSelector: #zzInVecBack. ^nil");
    check_boolean("^{SequenceableCollection -> #joinUsing:. "
                  "SequenceableCollection -> #reduceRight:. HttpRequest -> #partNamed:} "
                  "inject: true into: [:ok :p | ok and: [[(p key decompile: p value) "
                  "decompileString size > 0] on: Error do: [:e | false]]]", 1);

    if (!mkdtemp(dir)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot make a scratch directory for the Bugs5 comp"
               " checks\n");
        return;
    }

    /*
     *  COMP-11.  A negative pool size was wrapped by strtoull into a huge
     *  one, clamped, and served; it is not a count.
     */
    snprintf(command, sizeof command,
             "\"$ST2026\" -serve %s/none.im -workers -3", dir);
    ++st_test_checks;
    if (!bugs5_sys_output_has(dir, command, "-workers takes a number")) {
        ++st_test_failures;
        printf("  FAIL -workers -3 should be refused as not a number\n");
    }

    /*
     *  COMP-9.  A profile from anywhere but the repository root: the
     *  manifest bluebook names was found, and then none of the files it
     *  lists.  The binary's path is made absolute before the cd.
     */
    snprintf(command, sizeof command,
             "R=$PWD; case \"$ST2026\" in /*) B=$ST2026;; *) B=$R/$ST2026;;"
             " esac; cd %s && \"$B\" -bootstrap -profile"
             " \"$R/profiles/bluebook.profile\" -eval '3 + 4'", dir);
    ++st_test_checks;
    if (!bugs5_sys_output_has(dir, command, "\n7\n")) {
        ++st_test_failures;
        printf("  FAIL a profile should bootstrap from another directory\n");
    }

    /*
     *  COMP-10.  A failing doctest reported its method's first line,
     *  because the readers turn line ends into CR and only LF was
     *  counted.  The example is on line 5.
     */
    snprintf(path, sizeof path, "%s/dt.st", dir);
    f = fopen(path, "w");
    if (f) {
        fputs("!Object methodsFor: 'bugs5'!\nzzBugs5Line\n\t\"first\"\n"
              "\t\"second\"\n\t\"(3 + 4) >>> 8\"\n\t^ 1! !\n", f);
        fclose(f);
    }
    snprintf(command, sizeof command,
             "\"$ST2026\" -bootstrap -profile " PROFILE " -doctests %s",
             path);
    ++st_test_checks;
    if (!bugs5_sys_output_has(dir, command, "dt.st:5,")) {
        ++st_test_failures;
        printf("  FAIL a failing doctest should report its own line\n");
    }

#ifdef ST_HAVE_SDL3
    /*
     *  GUI-4.  The system's clipboard is a C string: `x', NUL, `y' went
     *  as `x', and the editor's paste took the stub for something copied
     *  elsewhere.  Refused now, and the clipboard emptied so nothing older
     *  pastes either.  It needs a window, so the image is run with the
     *  dummy video driver and waits for the window before it asks.
     */
    snprintf(command, sizeof command,
             "\"$ST2026\" -bootstrap -profile " PROFILE " -startup"
             " \"Display beDisplay. [Clipboard isAvailable] whileFalse:"
             " [(Delay forMilliseconds: 10) wait]. Clipboard text: 'old'."
             " (Clipboard text: 'x', (String with: (Character value: 0)),"
             " 'y') printNl. Clipboard text printNl. Smalltalk quit\""
             " -o %s/clip.im >/dev/null 2>&1 && SDL_VIDEODRIVER=dummy "
             ST_TEST_TIMEOUT " 60 \"$ST2026\" -run %s/clip.im 50000000", dir, dir);
    ++st_test_checks;
    if (!bugs5_sys_output_has(dir, command, "false\nnil\n")) {
        ++st_test_failures;
        printf("  FAIL text holding a NUL should be refused by the"
               " clipboard, and leave it empty\n");
    }
#endif

    snprintf(command, sizeof command, "rm -rf %s", dir);
    (void) system(command);
}

static void
test_bugs5_low_net(void)
{
}

static void
test_bugs5_low_files(void)
{
    /*
     *  FILES-12, PasswordHash.  A count with more digits than
     *  maxIterations is refused before `asNumber' reads it: reading
     *  ten thousand digits is quadratic, and every one of them was read
     *  only to be told no by verify:.  The real format still parses.
     */
    check_boolean("(PasswordHash partsOf: 'pbkdf2$000000001$XXxhRHyyeLvk3Af"
                  "mOhTYhA$ZX/GcXFZJaj94VBbxu3zTVTwdVy7CxfxXfK/irpetUI')"
                  " isNil", 1);
    check_boolean("(PasswordHash partsOf: 'pbkdf2$600000$XXxhRHyyeLvk3AfmOh"
                  "TYhA$ZX/GcXFZJaj94VBbxu3zTVTwdVy7CxfxXfK/irpetUI')"
                  " first = 600000", 1);
    check_boolean("PasswordHash needsRehash: 'pbkdf2$', (String new: 10000"
                  " withAll: $9), '$XXxhRHyyeLvk3AfmOhTYhA$ZX/GcXFZJaj94VBbx"
                  "u3zTVTwdVy7CxfxXfK/irpetUI'", 1);

    /*
     *  FILES-12, Base64.  Padding the length does not call for, and a
     *  short last group with bits over, are refused -- `=' alone was the
     *  empty string, `Zm9v=' and `Zm9v==' were `foo', `Zh==' was `f'.
     */
    check_string("Base64 decode: '=' ifInvalid: ['refused']", "refused");
    check_string("Base64 decode: 'Zm9v=' ifInvalid: ['refused']", "refused");
    check_string("Base64 decode: 'Zm9v==' ifInvalid: ['refused']", "refused");
    check_string("Base64 decode: 'Zh==' ifInvalid: ['refused']", "refused");
    check_string("Base64 decode: 'Zm9=' ifInvalid: ['refused']", "refused");
    check_string("Base64 decode: 'Zm8==' ifInvalid: ['refused']", "refused");
    check_string("Base64 decode: 'Zg==' ifInvalid: ['refused']", "f");
    check_string("Base64 decode: 'Zg' ifInvalid: ['refused']", "f");
    check_string("Base64 decode: 'Zm8=' ifInvalid: ['refused']", "fo");
    check_string("Base64 decode: 'Zm9vYg' ifInvalid: ['refused']", "foob");
    check_string("Base64 decode: '' ifInvalid: ['refused']", "");

    /*
     *  FILES-12, Odbc numberFromDigits:.  It answered what it had read
     *  when something else came: '1e5' was 1, PostgreSQL's 'NaN' was 0.
     *  An exponent is read, exactly; anything else left over raises.
     */
    check_boolean("(Odbc numberFromDigits: '1e5') = 100000", 1);
    check_boolean("(Odbc numberFromDigits: '-1.5E-2') = (-3/200)", 1);
    check_boolean("(Odbc numberFromDigits: ' 12.5 ') = (25/2)", 1);
    check_string("[Odbc numberFromDigits: 'NaN'] on: DbError do: [:e |"
                 " 'raised']", "raised");
    check_string("[Odbc numberFromDigits: '12abc'] on: DbError do: [:e |"
                 " 'raised']", "raised");
    check_string("[Odbc numberFromDigits: '-'] on: DbError do: [:e |"
                 " 'raised']", "raised");
    check_string("[Odbc numberFromDigits: '1e'] on: DbError do: [:e |"
                 " 'raised']", "raised");
    check_string("[Odbc numberFromDigits: '1e999999999'] on: DbError do:"
                 " [:e | 'raised']", "raised");

    /*
     *  FILES-12, TonelWriter: the words of a pattern, one space apart,
     *  whatever spacing and comments the source had.  The line written
     *  from them is checked under -serve, in test_serve_faults, which
     *  can define a class to write.  The bodies have no caret, which
     *  would make this harness take the doIt for a method body.
     */
    check_string("(Scanner new patternTokensIn: '+x x') printString",
                 "('+' 'x' )");
    check_string("(Scanner new patternTokensIn: 'at:i put:v i + v')"
                 " printString", "('at:' 'i' 'put:' 'v' )");
    check_string("(Scanner new patternTokensIn: 'foo: \"c\" a a')"
                 " printString", "('foo:' 'a' )");
    check_string("TonelWriter new commentsIn: 'with: x \"c1\" and: \"c[2\" y'",
                 "\"c1\" \"c[2\"");
}

static void
test_bugs5_low_docs(void)
{
}

/*
 *  Bugs6, the high findings fixed by area: one function per worker, so
 *  that their additions land in disjoint regions of this file.
 */
static void
test_bugs6_high_comp(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  COMP-1: the implicit returnSelf was appended only when the last
     *  byte emitted was not 124, and after a whileTrue: loop in statement
     *  position the last byte is the OPERAND of the backward jump -- 124
     *  whenever the distance back is 124 modulo 256.  Thirty-nine fillers
     *  is that distance in the closure dialect; the neighbours are the
     *  control.  The old compiler left such a method without its 120 and
     *  it ran into its trailer: `a literal index past the method's
     *  literal frame'.
     */
    check_string("| r | r := WriteStream on: String new."
                 " 37 to: 41 do: [:n | | src |"
                 " src := WriteStream on: String new."
                 " src nextPutAll: 'bugs6Loop | i | i := 0. [i < 3] whileTrue: [i := i + 1. i := i + 1. '."
                 " n timesRepeat: [src nextPutAll: 'self yourself. ']. src nextPutAll: ']'."
                 " Object compile: src contents classified: 'bugs6' notifying: nil."
                 " r nextPutAll: ([Object new bugs6Loop class name] on: Error do: [:e | e return: 'ERR'])."
                 " r nextPutAll: ' ', ((Object compiledMethodAt: #bugs6Loop) at:"
                 " (Object compiledMethodAt: #bugs6Loop) size - 3) printString; nextPut: $;]."
                 " Object removeSelector: #bugs6Loop. ^r contents",
                 "Object 120;Object 120;Object 120;Object 120;Object 120;");

    /*
     *  COMP-12: a definition that changes nothing changes nothing.  Pragma
     *  is a bootstrapped class, whose format word is the positive form;
     *  1983's format:variable:words:pointers: wrote the negative form of
     *  the same shape, the two compared unequal, and the class was rebuilt
     *  -- a new object, instances migrated, every method recompiled -- by
     *  an accept of its unchanged template.  The scratch class is the
     *  control: a definition that does change the shape still makes a new
     *  class.
     */
    check_string("| old p | old := Pragma. p := Pragma new."
                 " Compiler evaluate: Pragma definition logged: false."
                 " ^(old == Pragma) printString, ' ', (Pragma format = old format) printString,"
                 " ' ', (p isKindOf: Pragma) printString", "true true true");
    check_string("| a b c | a := Object subclass: #Bugs6Shape instanceVariableNames: 'x'"
                 " classVariableNames: '' poolDictionaries: '' category: 'Bugs6'."
                 " b := Object subclass: #Bugs6Shape instanceVariableNames: 'x'"
                 " classVariableNames: '' poolDictionaries: '' category: 'Bugs6'."
                 " c := Object subclass: #Bugs6Shape instanceVariableNames: 'x y'"
                 " classVariableNames: '' poolDictionaries: '' category: 'Bugs6'."
                 " Smalltalk removeClassNamed: #Bugs6Shape."
                 " ^(a == b) printString, ' ', (b == c) printString, ' ', c instVarNames printString",
                 "true false ('x' 'y' )");

    /*
     *  COMP-14: a Tonel class with a selector holding an underscore, and
     *  one whose selector is a vertical bar.  The writer read the pattern
     *  with the 1983 Scanner, for which `_' is the assignment arrow, and
     *  wrote `simulate [' with `_vmMilliseconds: x' as the body's first
     *  line -- a file that never loaded again -- and `| [' with the
     *  argument in the body.  One accept of any method writes the whole
     *  file; the file must then hold both patterns whole and load, and the
     *  reload must keep simulate_vmMilliseconds:, which the reader's own
     *  selectorOf: used to misread the same way and remove as no longer in
     *  the file.  And the write-back reads its text back before writing
     *  it: the writer's own text passes, and the text the old writer
     *  produced is refused with the reason the reader gives.
     */
    check_string("| f text path | path := 'Bugs6Wb.class.st'."
                 " text := 'Class {~\t#name : ''Bugs6Wb'',~\t#superclass : ''Object'',~\t#category : ''Bugs6''~}~~"
                 "{ #category : ''x'' }~Bugs6Wb >> simulate_vmMilliseconds: x [~\t^x + 1~]~~"
                 "{ #category : ''x'' }~Bugs6Wb >> | x [~\t^x~]~'."
                 " text := text copyReplaceAll: '~' with: (String with: Character cr)."
                 " f := Disk textFile: path. f nextPutAll: text; close."
                 " TonelSource loadFile: path."
                 " ^(Smalltalk at: #Bugs6Wb) selectors asSortedCollection asArray printString",
                 "(simulate_vmMilliseconds: | )");
    check_string("| f r cls text path | path := 'Bugs6Wb.class.st'. cls := Smalltalk at: #Bugs6Wb."
                 " r := [cls compile: 'three ^3' classified: 'x' notifying: nil. 'accepted']"
                 " on: Error do: [:e | e return: 'ERR ', e messageText]."
                 " r := r, ' ', ([TonelSource loadFile: path. 'reloaded'] on: Error do: [:e | e return: 'ERR ', e messageText])."
                 " r := r, ' ', cls selectors asSortedCollection asArray printString,"
                 " ' ', (cls new simulate_vmMilliseconds: 1) printString, ' ', (cls new | 5) printString."
                 " f := Disk textFile: path. text := f contentsOfEntireFile. f close."
                 " ^r, ' ', ((text indexOfSubCollection: 'Bugs6Wb >> simulate_vmMilliseconds: x [' startingAt: 1) > 0) printString,"
                 " ((text indexOfSubCollection: 'Bugs6Wb >> | x [' startingAt: 1) > 0) printString",
                 "accepted reloaded (simulate_vmMilliseconds: three | ) 2 5 truetrue");
    check_string("| w r cls text path pairs bad | path := 'Bugs6Wb.class.st'. cls := Smalltalk at: #Bugs6Wb."
                 " w := TonelWriter new. w writeClass: cls. text := w contents. pairs := w written."
                 " r := (TonelReader refusalReading: text named: path holding: pairs) printString."
                 " bad := text copyReplaceAll: 'Bugs6Wb >> simulate_vmMilliseconds: x [' with: 'Bugs6Wb >> simulate [',"
                 " (String with: Character cr), '_vmMilliseconds: x'."
                 " r := r, ' ', (((TonelReader refusalReading: bad named: path holding: pairs)"
                 " indexOfSubCollection: 'in simulate:' startingAt: 1) > 0) printString."
                 " TonelSource forget: cls. Disk removeKey: path. Smalltalk removeClassNamed: #Bugs6Wb."
                 " ^r, ' ', (Smalltalk includesKey: #Bugs6Wb) printString",
                 "nil true false");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

static void
test_bugs6_high_netgui(void)
{
    /*
     *  NET-1: String>>indexOfSubstring:startingAt: is primitive 220, and
     *  its Smalltalk fallback stops at the first mismatch.  The old loop
     *  compared the whole pattern at every position -- 2.4 seconds of a
     *  worker for a 100 KB body and a 50-character boundary, no reply in
     *  sixty for 300 KB and 2,000 -- and HttpRequest>>parseParts ran it
     *  over a stranger's body with a stranger's boundary before anything
     *  had been authenticated.  evaluate's budget is twenty million
     *  bytecodes, so the two scans here -- 200 KB with nothing to find,
     *  and the worst case for a search that stops at a mismatch, every
     *  position matching all but the last byte -- did not finish on the
     *  old binary and are instant on this one.
     */
    check_integer("(String new: 200000 withAll: $B) indexOfSubstring:"
                  " ('--', (String new: 70 withAll: $A)) startingAt: 1", 0);
    check_integer("(String new: 200000 withAll: $-) indexOfSubstring:"
                  " ((String new: 69 withAll: $-), 'X') startingAt: 1", 0);
    /*  The answers 1983's rules give, from the primitive and from the
     *  fallback alike; the last is the fallback, since a start below 1
     *  fails the primitive so that at: can raise as it always did.  */
    check_integer("'hello world' indexOfSubstring: 'world' startingAt: 1", 7);
    check_integer("'hello world' indexOfSubstring: 'hello' startingAt: 2", 0);
    check_integer("'hello world' indexOfSubstring: 'o' startingAt: 6", 8);
    check_integer("'hello world' indexOfSubstring: '' startingAt: 4", 4);
    check_integer("'hello world' indexOfSubstring: 'd' startingAt: 11", 11);
    check_integer("'hello world' indexOfSubstring: 'ld' startingAt: 11", 0);
    check_integer("'hello world' indexOfSubstring: 'world' startingAt: 100",
                  0);
    check_integer("'aaab' indexOfSubstring: 'aab' startingAt: 1", 2);
    check_integer("'hello world' indexOfSubstring: #world startingAt: 1", 7);
    check_integer("#'hello world' indexOfSubstring: 'wor' startingAt: 1", 7);
    check_boolean("'hello world' includesSubstring: 'lo w'", 1);
    check_string("[('hello' indexOfSubstring: 'h' startingAt: 0) printString]"
                 " on: Error do: [:e | 'raised']", "1");  /*  clamped since Bugs6 KERNA-12  */
    /*
     *  And the boundary is 1 to 70 characters (RFC 2046) before a byte of
     *  the body is scanned: 71 is 400, empty is 400, 70 parses.
     */
    check_integer(
        "| crlf b body r | crlf := String with: (Character value: 13)"
        " with: (Character value: 10). b := String new: 71 withAll: $A."
        " body := '--', b, crlf, 'Content-Disposition: form-data; name=\"x\"',"
        " crlf, crlf, '1', crlf, '--', b, '--', crlf."
        " r := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf,"
        " 'Content-Type: multipart/form-data; boundary=', b, crlf,"
        " 'Content-Length: ', body size printString, crlf, crlf, body."
        " ^[r parts size] on: HttpError do: [:e | e status]", 400);
    check_integer(
        "| crlf b body r | crlf := String with: (Character value: 13)"
        " with: (Character value: 10). b := ''."
        " body := '--', b, crlf, 'Content-Disposition: form-data; name=\"x\"',"
        " crlf, crlf, '1', crlf, '--', b, '--', crlf."
        " r := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf,"
        " 'Content-Type: multipart/form-data; boundary=', b, crlf,"
        " 'Content-Length: ', body size printString, crlf, crlf, body."
        " ^[r parts size] on: HttpError do: [:e | e status]", 400);
    check_integer(
        "| crlf b body r | crlf := String with: (Character value: 13)"
        " with: (Character value: 10). b := String new: 70 withAll: $A."
        " body := '--', b, crlf, 'Content-Disposition: form-data; name=\"x\"',"
        " crlf, crlf, '1', crlf, '--', b, '--', crlf."
        " r := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf,"
        " 'Content-Type: multipart/form-data; boundary=', b, crlf,"
        " 'Content-Length: ', body size printString, crlf, crlf, body."
        " ^[r parts size] on: HttpError do: [:e | e status]", 1);

    /*
     *  GUI-1: a coordinate of exactly 2^30 passed GFX_blit_from_oop's
     *  limit, `dx + w' overflowed in clip_range, the width was never
     *  clipped, and copyLoop ran 2^26 words for every row with every write
     *  dropped -- twelve seconds for the Display's 480 rows, and for ever
     *  with 2^30 rows as well.  The limit is 2^29 and exclusive now, and
     *  the loop refuses a rectangle that does not lie inside the form.
     *  The two half-overflows, one per axis, each took twelve seconds on
     *  the old binary; the whole one never returned and is in
     *  test_serve_faults, where a hang is a sixty-second kill rather than
     *  a stuck suite.
     */
    check_boolean("(Time millisecondsToRun: [Display fill: (1073741824@0"
                  " extent: 1073741824@480) mask: Form black]) < 1000", 1);
    check_boolean("(Time millisecondsToRun: [Display fill: (0@1073741824"
                  " extent: 480@1073741824) mask: Form black]) < 1000", 1);
    /*  Just inside the limit is accepted, clipped away, and draws
     *  nothing; at the limit the primitive fails and copyBits' fallback
     *  returns, since the rectangle cannot meet the clipping rectangle;
     *  and an ordinary fill still fills.  */
    check_boolean("| f | f := Form extent: 64@64."
                  " f fill: (536870911@0 extent: 536870911@64) mask: Form black."
                  " ^(f bits inject: 0 into: [:a :w | a + w]) = 0", 1);
    check_string("| f | f := Form extent: 64@64."
                 " f fill: (536870912@0 extent: 10@10) mask: Form black."
                 " ^'returned'", "returned");
    check_integer("| f | f := Form extent: 64@64."
                  " f fill: (0@0 extent: 16@16) mask: Form black."
                  " ^f bits inject: 0 into: [:a :w | a + (w = 0 ifTrue: [0]"
                  " ifFalse: [1])]", 16);
}

static void
test_bugs6_high_files(void)
{
    const char *log   = st_test_path("bugs6-files4-held.txt");
    const char *two   = st_test_path("bugs6-files4-two.txt");
    const char *data  = st_test_path("bugs6-files2-data.txt");
    const char *other = st_test_path("bugs6-files2-other.txt");
    const char *db    = st_test_path("bugs6-files1.db");
    char        expression[1536];

    /*
     *  FILES-4.  A stream held open appends at the end the file HAS, not
     *  the end it last saw: another stream's append between two of its
     *  own is kept, and its close does not cut it off.  The old code
     *  answered 'line0|A1|A2' -- the page was put back over OTHER and
     *  the file truncated at the stream's own position.
     */
    snprintf(expression, sizeof expression,
             "| a | (FileStream fileNamed: '%s') nextPutAll: 'line0'; close. "
             "a := FileStream fileNamed: '%s'. "
             "a setToEnd; nextPutAll: '|A1'; flush. "
             "(FileStream fileNamed: '%s') setToEnd; nextPutAll: '|OTHER'; "
             "close. a setToEnd; nextPutAll: '|A2'; close. "
             "^(FileStream oldFileNamed: '%s') contentsOfEntireFile",
             log, log, log, log);
    check_string(expression, "line0|A1|OTHER|A2");
    unlink(log);

    /*  Two streams held open, taking turns: 'line0|B1|B2' before.  */
    snprintf(expression, sizeof expression,
             "| a b | (FileStream fileNamed: '%s') nextPutAll: 'line0'; close. "
             "a := FileStream fileNamed: '%s'. b := FileStream fileNamed: '%s'. "
             "a setToEnd; nextPutAll: '|A1'; flush. "
             "b setToEnd; nextPutAll: '|B1'; flush. "
             "a setToEnd; nextPutAll: '|A2'; flush. "
             "b setToEnd; nextPutAll: '|B2'; flush. a close. b close. "
             "^(FileStream oldFileNamed: '%s') contentsOfEntireFile",
             two, two, two, two);
    check_string(expression, "line0|A1|B1|A2|B2");
    unlink(two);

    /*
     *  FILES-2.  A File presenting a descriptor that is this process's
     *  but not ITS OWN -- which is what a File from a saved image
     *  presents once the new life has opened as many files -- is not
     *  believed: g carries f's number, and reading through g must read
     *  g's file and writing through g must leave f's alone.  Before, g
     *  read 'DATA-OF-F' and the write landed in f's file.
     */
    snprintf(expression, sizeof expression,
             "| f g p r | (FileStream fileNamed: '%s') nextPutAll: 'DATA-OF-F'; "
             "close. (FileStream fileNamed: '%s') nextPutAll: 'OTHER-FILE'; "
             "close. f := Disk findKey: '%s'. f open. g := Disk findKey: '%s'. "
             "g fd: (f instVarAt: 9). p := g readPageNumber: 1. "
             "r := (p page copyFrom: 1 to: p size) asString. "
             "p page replaceFrom: 1 to: 9 with: 'WRITTEN-G' asByteArray "
             "startingAt: 1. p size: 9. g write: p. g close. f close. "
             "^r, ' / ', (FileStream oldFileNamed: '%s') contentsOfEntireFile, "
             "' / ', (FileStream oldFileNamed: '%s') contentsOfEntireFile",
             data, other, data, other, data, other);
    check_string(expression, "OTHER-FILE / DATA-OF-F / WRITTEN-GE");
    unlink(data);
    unlink(other);

    /*
     *  FILES-1, the half that needs no snapshot: a handle names one claim
     *  of a table slot, not the slot.  A closed connection's handle is
     *  not believed once the slot is claimed again, and closing it again
     *  does not close the new holder.  Before: '(true true true false )'.
     *  Through SQLite, so it is skipped where there is no driver -- as
     *  test_odbc_parallel skips -- rather than failing for want of one.
     */
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| a h b r | a := DbConnection open: "
                 "'DRIVER=SQLITE3;Database=%s;'. h := a handle. a close. "
                 "b := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "r := {Odbc isConnected: h. b isOpen. h = b handle}. "
                 "a close. r := r, {b isOpen}. b close. ^r printString",
                 db, db);
        check_string(expression, "(false true false true )");
    } else
        printf("  skipped FILES-1 in-process: no SQLITE3 driver\n");
    unlink(db);
}

/*
 *  Bugs6, three medium findings: a forked process that raised inside a
 *  section no longer carries on without its lock (SCHED-8, and KERNB-7's
 *  unwindTo: nil that never unwound), a process given a new priority
 *  while ready moves to the new list (SCHED-3), and the mourn semaphore
 *  must be a Semaphore (INTERP-2).
 */

/*
 *  Bugs6, the medium findings in the exception machinery and in the
 *  compiler's one shared dictionary (KERNB-4, KERNB-5, KERNB-6).
 */
static void
test_bugs6_medium_kernb(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNB-4: `e signal' inside e's own handler.  A second signal
     *  overwrote signalContext and handlerContext on the same object with
     *  nothing to put them back, so an inner handler resumed by the outer
     *  one finished with the OUTER on:do: as its frame and returned from
     *  that -- afterInner never ran -- and one re-signalled into an on:do:
     *  nested in the handler block, which returned, finished with a frame
     *  that was gone and raised `a primitive has failed' out of the inner
     *  on:do:.  A re-signal now keeps its place the way outer does, and
     *  runHandler answers from the frame whose handler it ran, whatever
     *  the handler did to the exception.
     */
    check_string("| log r | log := OrderedCollection new. "
                 "r := [ | x | x := [Warning signal: #a. #inner] on: Warning do: [:e | "
                 "log add: #h1. e signal. log add: #h1done. #fromHandler]. "
                 "log add: #afterInner. x] on: Warning do: [:e | log add: #outer. e resume: 7]. "
                 "log add: r. ^log printString",
                 "an OrderedCollection(h1 outer h1done afterInner fromHandler )");
    check_boolean("^[[Error signal: #in] on: Error do: [:e | "
                  "[e signal] on: Error do: [:e2 | e2 return: #nestedCaught]]] value "
                  "== #nestedCaught", 1);
    /*  After the nested return the handler's own value is still its frame's.  */
    check_string("| log | log := OrderedCollection new. "
                 "log add: ([[Error signal: #in. #body] on: Error do: [:e | "
                 "log add: ([e signal: #again] on: Error do: [:e2 | e2 return: 1]). #h1]] value). "
                 "^log printString",
                 "an OrderedCollection(1 h1 )");
    /*  The resumption value comes back to the re-signal; return: still works after it.  */
    check_string("| log | log := OrderedCollection new. "
                 "log add: ([[Warning signal: #a. #body] on: Warning do: [:e | "
                 "log add: e signal. e return: #ret]] on: Warning do: [:e | e resume: 7]). "
                 "^log printString",
                 "an OrderedCollection(7 ret )");
    /*  An exception handled once can be signalled again, and returned from or resumed.  */
    check_string("| e r | e := Warning new. [e signal] on: Warning do: [:x | x return: 1]. "
                 "r := [e signal: #again] on: Warning do: [:x | x return: 2]. "
                 "^{r. [e signal] on: Warning do: [:x | x resume: 3]} printString",
                 "(2 3 )");

    /*
     *  KERNB-5: pass and resignalAs: resumed by the outer handler.  The
     *  inner on:do: was switched off while its handler ran and put back
     *  only when the handler finished normally; a resumption from the
     *  outer handler discarded the inner handler's frames without that,
     *  so the second Warning in the protected block skipped the inner
     *  handler and went outside again.  resume: now puts back the frame
     *  of every handler running in the frames it discards.  outer, which
     *  resumes into the inner handler, was right already and still is.
     */
    check_string("| log | log := OrderedCollection new. "
                 "[[Warning signal: #a. log add: #afterA. Warning signal: #b. log add: #afterB] "
                 "on: Warning do: [:e | log add: e messageText. "
                 "e messageText = #a ifTrue: [e pass] ifFalse: [e resume: nil]]] "
                 "on: Warning do: [:e | log add: #outer. e resume: 7]. ^log printString",
                 "an OrderedCollection(a outer afterA b afterB )");
    check_string("| log | log := OrderedCollection new. "
                 "[[Warning signal: #a. log add: #afterA. Warning signal: #b. log add: #afterB] "
                 "on: Warning do: [:e | log add: e messageText. "
                 "e messageText = #a ifTrue: [e resignalAs: Warning new] ifFalse: [e resume: nil]]] "
                 "on: Warning do: [:e | log add: #outer. e resume: 7]. ^log printString",
                 "an OrderedCollection(a outer afterA b afterB )");
    check_string("| log | log := OrderedCollection new. "
                 "[[Warning signal: #a. log add: #afterA. Warning signal: #b. log add: #afterB] "
                 "on: Warning do: [:e | log add: e messageText. "
                 "e messageText = #a ifTrue: [log add: e outer. e resume: 1] ifFalse: [e resume: nil]]] "
                 "on: Warning do: [:e | log add: #outer. e resume: 7]. ^log printString",
                 "an OrderedCollection(a outer 7 afterA b afterB )");
    /*  A handler is still out of service while it runs; retry and ensure: still hold.  */
    check_string("| n | n := 0. "
                 "^{[[Error signal: #x] on: Error do: [:e | Error signal: #y]] on: Error do: [:e | e messageText]. "
                 "[n := n + 1. n < 3 ifTrue: [Error signal]. n] on: Error do: [:e | e retry]. "
                 "[[1/0] ensure: [n := n + 10]] on: ZeroDivide do: [:e | e return: n]. n} printString",
                 "(y 3 3 13 )");

    /*
     *  KERNB-6: the writers of Undeclared take the globals lock.  The
     *  eight-worker loss is tests/unit/test_serve_faults.c's to show;
     *  here, that each writer still does its job on one thread: a compile
     *  declares an unknown name, a class definition adopts the binding
     *  out of Undeclared, and a class variable declared after a method
     *  referred to it is the Association the method already holds.
     */
    check_string("| m | Undeclared removeKey: #Bugs6KbSix ifAbsent: []. "
                 "Compiler evaluate: 'Bugs6KbSix isNil'. "
                 "m := Undeclared includesKey: #Bugs6KbSix. "
                 "Object subclass: #Bugs6KbSix instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs6-Probe'. "
                 "^{m. Undeclared includesKey: #Bugs6KbSix. (Smalltalk at: #Bugs6KbSix) name} printString",
                 "(true false Bugs6KbSix )");
    check_string("| cls binding | "
                 "cls := Object subclass: #Bugs6KbSeven instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs6-Probe'. "
                 "Undeclared removeKey: #Bugs6KbVar ifAbsent: []. "
                 "cls compile: 'readIt ^Bugs6KbVar' classified: #probe. "
                 "binding := Undeclared associationAt: #Bugs6KbVar. "
                 "cls declare: 'Bugs6KbVar'. "
                 "(cls classPool associationAt: #Bugs6KbVar) value: 42. "
                 "^{Undeclared includesKey: #Bugs6KbVar. (cls classPool associationAt: #Bugs6KbVar) == binding. "
                 "cls new readIt} printString",
                 "(false true 42 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs6 FILES-3, FILES-6, FILES-7 and FILES-8 (medium): a released
 *  stream, a short page buffer, a remove that failed, and the connection
 *  pool.  FILES-5 needs a snapshot resumed, and is in test_serve_faults.
 */
static void
test_bugs6_medium_files(void)
{
    const char *released = st_test_path("bugs6-files3-released.txt");
    const char *leak     = st_test_path("bugs6-files6-leak.dat");
    const char *dir      = st_test_path("bugs6-files7-dir");
    const char *kept     = st_test_path("bugs6-files7-kept.txt");
    const char *plain    = st_test_path("bugs6-files7-plain.txt");
    const char *db       = st_test_path("bugs6-files8.db");
    char        expression[3072];
    char        inside[1024];
    struct stat st;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  FILES-3.  release -- what a snapshot sends to every open stream --
     *  writes out what the stream holds before it lets go of the file.
     *  Before, the page was dropped: the file was empty, and the close
     *  after it did nothing because the stream was already closed.
     */
    snprintf(expression, sizeof expression,
             "| f | f := FileStream fileNamed: '%s'. "
             "f nextPutAll: 'hello world'. f release. f close. "
             "^(FileStream oldFileNamed: '%s') contentsOfEntireFile",
             released, released);
    check_string(expression, "hello world");
    unlink(released);

    /*
     *  FILES-6.  A page whose buffer is shorter than its byte count writes
     *  the buffer and no more.  Before, 512 bytes went to the disk, 504 of
     *  them read from the object heap past the 8-byte buffer: '512 162'.
     */
    snprintf(expression, sizeof expression,
             "| f page bytes | f := Disk file: '%s'. f nextPutAll: 'seed'; close. "
             "f := Disk findKey: '%s'. f open. "
             "page := f initPageNumber: 1. page page: (ByteArray new: 8). "
             "page size: 512. f write: page. f close. "
             "bytes := (FileStream oldFileNamed: '%s') contentsOfEntireFile. "
             "^bytes size printString, ' ', "
             "(bytes asByteArray select: [:b | b ~= 0]) size printString",
             leak, leak, leak);
    check_string(expression, "8 0");
    unlink(leak);

    /*
     *  FILES-7.  removeKey: of a directory is refused with the system's
     *  reason and the directory stays; of a file the system will not
     *  delete, the same; of a plain file, the file goes.  Before, all
     *  three answered the directory as though the name were gone -- and
     *  an empty directory really was gone, since remove() is rmdir() too.
     *  The read-only case is skipped for root, whom nothing refuses.
     */
    snprintf(expression, sizeof expression,
             "| r | r := OrderedCollection new. "
             "r add: ([Disk removeKey: '%s'. 'removed'] on: Error do: [:e | "
             "(e messageText includesSubstring: 'cannot be removed: Is a directory') "
             "ifTrue: ['refused'] ifFalse: [e messageText]]). "
             "r add: (Disk isDirectoryNamed: '%s'). "
             "r add: ([Disk removeKey: '%s'. 'removed'] on: Error do: [:e | e messageText]). "
             "r add: (Disk includesKey: '%s'). "
             "^r printString",
             dir, dir, plain, plain);
    if (mkdir(dir, 0755) == 0) {
        FILE *f = fopen(plain, "w");

        if (f)
            fclose(f);
        check_string(expression, "an OrderedCollection('refused' true 'removed' false )");
        ++st_test_checks;
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            ++st_test_failures;
            printf("  FAIL FILES-7: the directory is gone\n");
        }
        if (geteuid() != 0) {
            snprintf(inside, sizeof inside, "%s/keep.txt", dir);
            f = fopen(inside, "w");
            if (f) {
                fputs("keep", f);
                fclose(f);
            }
            chmod(dir, 0555);
            snprintf(expression, sizeof expression,
                     "^([Disk removeKey: '%s'. 'removed'] on: Error do: [:e | "
                     "(e messageText includesSubstring: "
                     "'cannot be removed: Permission denied') "
                     "ifTrue: ['refused'] ifFalse: [e messageText]]), ' ', "
                     "(Disk includesKey: '%s') printString",
                     inside, inside);
            check_string(expression, "refused true");
            chmod(dir, 0755);
            unlink(inside);
        }
        unlink(plain);
        rmdir(dir);
    }
    (void) kept;

    /*
     *  FILES-8.  The pool.  Through SQLite, and skipped where there is no
     *  driver, as the FILES-1 check is.  Every connection out: acquire
     *  refuses after waitSeconds rather than waiting for ever (before: it
     *  hung).  A replacement that cannot be opened -- the connection
     *  string is pointed at a directory that is not there, which is what
     *  a database that is down looks like to the pool -- leaves a place
     *  in the pool, acquire refuses with the reason and puts the place
     *  back, and once the database is back the next acquire opens a
     *  connection for it (before: the pool was one smaller for good, and
     *  at zero every request hung).  And isAlive, which release: asks:
     *  true for an open connection, false for a closed one.
     */
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| r good pool c d | r := OrderedCollection new. "
                 "good := 'DRIVER=SQLITE3;Database=%s;'. "
                 "pool := RestConnectionPool on: good size: 1. "
                 "pool waitSeconds: 0.2. pool open. c := pool acquire. "
                 "r add: ([pool acquire. 'got'] on: RestError do: [:e | e messageText]). "
                 "pool instVarAt: 1 put: 'DRIVER=SQLITE3;Database=%s/none/p.db;'. "
                 "pool discard: c. r add: pool available. "
                 "r add: ([pool acquire. 'got'] on: RestError do: [:e | "
                 "(e messageText startsWith: 'cannot open a database connection') "
                 "ifTrue: ['refused'] ifFalse: [e messageText]]). "
                 "r add: pool available. "
                 "pool instVarAt: 1 put: good. d := pool acquire. "
                 "r add: d isOpen. r add: d isAlive. pool release: d. "
                 "r add: pool available. d close. r add: d isAlive. "
                 "pool closeAll. r add: pool available. ^r printString",
                 db, db);
        check_string(expression,
                     "an OrderedCollection('every database connection was busy for "
                     "0.2 seconds' 1 'refused' 1 true true 1 false 0 )");
    } else
        printf("  skipped FILES-8: no SQLITE3 driver\n");
    unlink(db);

    /*
     *  The timed wait under the pool, on its own: a queue nobody feeds
     *  answers the none-block after the time, one fed before the time
     *  answers the item, and an item already there is answered at once.
     */
    check_string("| q r t | q := SharedQueue new. r := OrderedCollection new. "
                 "t := Time millisecondsToRun: [r add: (q nextWithin: 200 ifNone: ['none'])]. "
                 "r add: (t between: 150 and: 2000). "
                 "[(Delay forMilliseconds: 50) wait. q nextPut: 7] fork. "
                 "r add: (q nextWithin: 3000 ifNone: ['none']). "
                 "q nextPut: 8. r add: (q nextWithin: 3000 ifNone: ['none']). "
                 "r add: q size. ^r printString",
                 "an OrderedCollection('none' true 7 8 0 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs6 GUI-2, GUI-5, GUI-7, FIXES-1 (medium) and COMP-13, KERNA-5,
 *  KERNA-6 (low-medium): the Form whose bits were a Symbol, the Form too
 *  big for the Alto, the BitBlt that was a Point, the `^' through ensure:
 *  at the bottom of the world, the accept on a file that could not be
 *  written, the NaN that <= called true, and the IdentityDictionary that
 *  wanted a power of two.  COMP-3 is the doctest driver, which is the
 *  binary's and is in test_serve_faults; DOCS-22 is a sentence in the
 *  manual.
 */
static void
test_bugs6_medium_gui_fixes(void)
{
    const char *dir = st_test_path("bugs6-comp13");
    char        file[1024];
    char        expression[3072];
    FILE       *f;

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  GUI-2.  A Form whose bits are a Symbol or a Float is refused by the
     *  primitive, and the object is left as it was.  Before, `black' wrote
     *  0xFF over the interned Symbol, so `Symbol intern:' of its name
     *  answered another object, and the Float became NaN in place.  A
     *  WordArray, a ByteArray and a String are still bitmaps.
     */
    check_string("| s f | s := #printString. "
                 "f := Form new extent: 16@4 offset: 0@0 bits: s. "
                 "[f black] on: Error do: [:e | nil]. "
                 "^((Symbol intern: (String withAll: 'printString')) == s) "
                 "printString, ' ', (s asString = 'printString') printString",
                 "true true");
    check_string("| x f | x := 3.25. "
                 "f := Form new extent: 16@1 offset: 0@0 bits: x. "
                 "[f black] on: Error do: [:e | nil]. ^x printString", "3.25");
    check_integer("| f | f := Form new extent: 16@1 offset: 0@0 "
                  "bits: (WordArray new: 1). f black. ^f bits first", 65535);
    check_string("| f | f := Form new extent: 16@1 offset: 0@0 "
                 "bits: (ByteArray new: 2). f black. ^f bits printString",
                 "a ByteArray(255 255 )");
    check_integer("| f | f := Form new extent: 16@1 offset: 0@0 "
                  "bits: (String new: 2). f black. ^f bits first asInteger",
                  255);

    /*
     *  GUI-5.  A Form's bitmap is as big as its extent: 1024 by 1023 is
     *  65,472 words, which 1983 clamped to 64,640, and the primitive then
     *  refused the Form for ever.  A DisplayText of 2,000 characters has a
     *  form; WordArray's ceiling is a collection's.
     */
    check_integer("(Form new extent: 1024@1023) bits size", 65472);
    check_string("^[(Form new extent: 1024@1023) black. 'drawn'] "
                 "on: Error do: [:e | e messageText]", "drawn");
    check_string("| e | e := [(DisplayText text: (String new: 2000 withAll: $m) "
                 "asText) form extent] on: Error do: [:ex | ex return: 0@0]. "
                 "^(e x >= 2000 and: [e y > 0]) printString", "true");
    check_boolean("WordArray maxSize > 64640", 1);

    /*
     *  GUI-7.  copyBits run against a Point fails its primitive without
     *  reading past the Point, and the method body's instance-variable
     *  access is then refused by the interpreter: an Error, not a read of
     *  the heap past a 24-byte object.
     */
    check_string("^[(3@4) withArgs: #() executeMethod: "
                 "(BitBlt compiledMethodAt: #copyBits). 'ran'] "
                 "on: Error do: [:e | 'refused']", "refused");

    /*
     *  FIXES-1.  A `^' from a block through an ensure: or ifCurtailed:
     *  frame, at the bottom of the stack -- which is what every doIt here
     *  is, like the body of -eval -- answers the value, with the unwind
     *  block run once and the statement after the block never reached.
     *  Before: `a primitive has failed', then the next statement, then 5.
     */
    evaluate("Smalltalk at: #Bugs6Fixes1 put: OrderedCollection new");
    check_integer("[[^9] ensure: [(Smalltalk at: #Bugs6Fixes1) add: 'ensure']] "
                  "value. (Smalltalk at: #Bugs6Fixes1) add: 'after'. ^5", 9);
    check_integer("[:x | [^x] ifCurtailed: [(Smalltalk at: #Bugs6Fixes1) "
                  "add: 'curtailed']] value: 7. "
                  "(Smalltalk at: #Bugs6Fixes1) add: 'after'. ^5", 7);
    check_string("^(Smalltalk at: #Bugs6Fixes1) printString",
                 "an OrderedCollection('ensure' 'curtailed' )");
    evaluate("Smalltalk removeKey: #Bugs6Fixes1");

    /*
     *  KERNA-5.  A NaN is unordered against an Integer or a Fraction as
     *  it is against a Float: the first eight were true, true, true, true,
     *  false, true, false, true.  The ordered cases still order.
     */
    check_string("^{Float nan >= 0. Float nan <= 2. 0 >= Float nan. "
                 "(1/2) <= Float nan. Float nan >= 0.0. "
                 "Float nan between: 1 and: 0. Float nan between: 1.0 and: 0.0. "
                 "9007199254740993 <= Float nan. "
                 "1 <= 2. 2 >= (1/2). (1/2) <= 1. 3.5 >= 3. 3 <= 3.0. "
                 "(1/2) >= (1/3). 9007199254740993 >= 9007199254740992.0. "
                 "2 <= Float infinity. (2 raisedTo: 70) <= 3. (1/2) <= 0.5} "
                 "printString",
                 "(false false false false false false false false "
                 "true true true true true true true true false true )");

    /*
     *  KERNA-6.  An IdentityDictionary from a source of any size: three
     *  pairs raised `size must be a power of 2' and an empty source
     *  `size must be >= 1', while four pairs worked.
     */
    check_string("^{({1->2. 3->4. 5->6} as: IdentityDictionary) size. "
                 "({1->2. 3->4} as: IdentityDictionary) size. "
                 "(IdentityDictionary newFrom: #()) size. "
                 "(IdentityDictionary newFrom: ((1 to: 1000) collect: [:i | i -> i])) size. "
                 "({1->2. 3->4. 5->6} as: IdentityDictionary) class == IdentityDictionary. "
                 "({1->2. 3->4. 5->6} as: IdentityDictionary) at: 5. "
                 "(Dictionary newFrom: {1->2. 3->4. 5->6}) size} printString",
                 "(3 2 0 1000 true 6 3 )");

    /*
     *  COMP-13.  An accept on a class from a Tonel file is refused BEFORE
     *  the method is installed when the file cannot be written: it may
     *  only be read, or its directory is gone.  A writable file takes the
     *  method, and gets it.  Before, the method was installed, the write
     *  raised, and the next load of the file took the method out again.
     *  The read-only half needs a user the mode applies to, so root skips
     *  it, as the FILES-7 check does.
     */
    mkdir(dir, 0755);
    snprintf(file, sizeof file, "%s/Bugs6Wb13.class.st", dir);
    f = fopen(file, "w");
    if (f) {
        fputs("Class {\n\t#name : 'Bugs6Wb13',\n\t#superclass : 'Object',\n"
              "\t#category : 'Bugs6-Wb13'\n}\n\n{ #category : 'probes' }\n"
              "Bugs6Wb13 >> one [\n\t^1\n]\n", f);
        fclose(f);
    }
    snprintf(expression, sizeof expression,
             "| c r | TonelSource loadFile: '%s'. c := Smalltalk at: #Bugs6Wb13. "
             "r := [c compile: 'two ^2' classified: 'probes' notifying: nil. "
             "'accepted'] on: TonelError do: [:e | e return: e messageText]. "
             "^r, ' ', (c includesSelector: #two) printString, ' ', "
             "((FileStream oldFileNamed: '%s') contentsOfEntireFile "
             "includesSubstring: 'two') printString", file, file);
    check_string(expression, "accepted true true");
    if (geteuid() != 0) {
        chmod(file, 0444);
        check_string("| c r | c := Smalltalk at: #Bugs6Wb13. "
                     "r := [c compile: 'three ^3' classified: 'probes' notifying: nil. "
                     "'accepted'] on: TonelError do: [:e | e return: "
                     "((e messageText includesSubstring: 'may only be read') "
                     "ifTrue: ['refused'] ifFalse: [e messageText])]. "
                     "^r, ' ', (c includesSelector: #three) printString",
                     "refused false");
        chmod(file, 0644);
    }
    unlink(file);
    rmdir(dir);
    check_string("| c r | c := Smalltalk at: #Bugs6Wb13. "
                 "r := [c compile: 'four ^4' classified: 'probes' notifying: nil. "
                 "'accepted'] on: TonelError do: [:e | e return: "
                 "((e messageText includesSubstring: 'is not there') "
                 "ifTrue: ['refused'] ifFalse: [e messageText])]. "
                 "^r, ' ', (c includesSelector: #four) printString",
                 "refused false");
    evaluate("TonelSource forget: (Smalltalk at: #Bugs6Wb13). "
             "^(Smalltalk at: #Bugs6Wb13) removeFromSystem");
    check_boolean("Smalltalk includesKey: #Bugs6Wb13", 0);

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs6, the low findings of the VM, the compiler and the kernel's value
 *  classes that a doIt can reach: SCHED-4, INTERP-1, COMP-6, COMP-7 and
 *  KERNA-7 to KERNA-23 (KERNA-18 is a sentence in the manual).  The rest
 *  of the group -- SCHED-5, COMP-4, COMP-9, COMP-10, COMP-11, COMP-15 and
 *  COMP-16 -- are the binary's own paths and are in test_serve_faults;
 *  OM-7 is the desktop's resize hook, which test_desktop drives.
 */
static void
test_bugs6_low_vm_kerna(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  SCHED-4.  A subclass of Semaphore signals, waits and takes a Delay.  */
    check_string("Semaphore subclass: #Bugs6Sem2 instanceVariableNames: 'extra' "
                 "classVariableNames: '' poolDictionaries: '' category: 'bugs6'. "
                 "^[| s | s := (Smalltalk at: #Bugs6Sem2) new. s signal; wait. "
                 "s signal. (Delay forMilliseconds: 10) delaySemaphore: s; schedule. "
                 "s wait. 'ok'] on: Error do: [:e | e messageText]", "ok");
    evaluate("(Smalltalk at: #Bugs6Sem2) removeFromSystem");

    /*  INTERP-1.  A NaN is refused before the cast; a number still truncates.  */
    check_string("^[Float nan truncated. 'answered'] on: Error do: [:e | 'refused']",
                 "refused");
    check_integer("2.5 truncated", 2);

    /*
     *  COMP-6.  A selector that merely begins with whileTrue, and a
     *  whileTrue: whose body takes an argument, compile as ordinary
     *  sends, and the abandoned attempt leaves nothing in Undeclared.
     */
    check_string("| a b c | "
                 "a := [Object compile: 'zzW2 | x | [ | t | t := 1. [t] value ] "
                 "whileTrueish. ^x'. 'compiled'] on: Error do: [:e | e messageText]. "
                 "b := [Object compile: 'zzW3 | i | i := 0. [i < 3] whileTrue: "
                 "[:x | i := i + 1]. ^i'. 'compiled'] on: Error do: [:e | e messageText]. "
                 "c := [Object compile: 'zzW4 | i | i := 0. [i < 3] whileTrue: "
                 "[i := i + 1]. ^i'. 'compiled'] on: Error do: [:e | e messageText]. "
                 "^a, ' ', b, ' ', c, ' ', (Undeclared includesKey: #t) printString, "
                 "' ', nil zzW4 printString, ' ', ([nil zzW3] on: Error do: [:e | 'sent']), "
                 "' ', ([nil zzW2] on: Error do: [:e | 'sent'])",
                 "compiled compiled compiled false 3 sent sent");
    evaluate("Object removeSelector: #zzW2; removeSelector: #zzW3; "
             "removeSelector: #zzW4. ^nil");

    /*  COMP-7.  The seventeenth pragma is refused by name; sixteen are kept.  */
    check_string("| a b | "
                 "a := [Object compile: 'zzA10 <a: 1> <b: 2> <c: 3> <d: 4> <e: 5> "
                 "<f: 6> <g: 7> <h: 8> <i: 9> <j: 10> <k: 11> <l: 12> <m: 13> <n: 14> "
                 "<o: 15> <p: 16> <q: 17> ^8'. 'compiled'] on: Error do: [:e | e messageText]. "
                 "b := [Object compile: 'zzA11 <a: 1> <b: 2> <c: 3> <d: 4> <e: 5> "
                 "<f: 6> <g: 7> <h: 8> <i: 9> <j: 10> <k: 11> <l: 12> <m: 13> <n: 14> "
                 "<o: 15> <p: 16> ^8'. (Object compiledMethodAt: #zzA11) pragmas size "
                 "printString] on: Error do: [:e | e messageText]. "
                 "Object removeSelector: #zzA11. ^a, ' | ', b",
                 "more than 16 pragmas in one method | 16");

    /*
     *  KERNA-7.  A Symbol stores as #... only when the compiler reads that
     *  back as the same Symbol; a high byte, a control byte, a doubled
     *  colon and an underscore take the quoted form.
     */
    check_string("| s | s := ('>' , (String with: (Character value: 252))) asSymbol. "
                 "^{s storeString. (Compiler evaluate: s storeString) == s. "
                 "#'a::' storeString. (Compiler evaluate: #'a::' storeString) == #'a::'. "
                 "#foo storeString. #foo:bar: storeString. #+ storeString. "
                 "#'3' storeString. (String with: (Character value: 15)) asSymbol "
                 "storeString size. #'a_b' storeString} printString",
                 "('''>\xFC'' asSymbol' true '''a::'' asSymbol' true '#foo' "
                 "'#foo:bar:' '#+' '''3'' asSymbol' 12 '''a_b'' asSymbol' )");

    /*  KERNA-8.  0 * aFloat is a Float; the Integer shortcut stays for Integers.  */
    check_string("^{0 * 2.5. 2.5 * 0. 0 * Float nan. (0 * 2.5) class. "
                 "0.1 roundTo: 0.25. 0.3 roundTo: 0.25. 0.1 truncateTo: 0.25. "
                 "0 * 3. 0 * (2 raisedTo: 70). 0 * (1/2). 3 * 0. 0 * 0} printString",
                 "(0.0 0.0 nan Float 0.0 0.25 0.0 0 0 0 0 0 )");

    /*  KERNA-9.  A leading plus is a sign, as it is to asInteger.  */
    check_string("^{'+5' asNumber. '+5' asInteger. '+' asNumber. '-5' asNumber. "
                 "'+5.5' asNumber. '5' asNumber. 'x' asNumber} printString",
                 "(5 5 nil -5 5.5 5 nil )");

    /*
     *  KERNA-10.  One number grammar: the compiler and the reader agree
     *  on lower-case radix digits, a signed exponent, and a radix that
     *  is refused -- the compiler refuses `37r10', and the reader, which
     *  reads the number at the front of its text, reads it as 37 and
     *  leaves the r, as it does `12abc' (Bugs07 KERNA-9).
     */
    check_string("^{16r1e3. Number readFrom: '16r1e3'. 1e+5. Number readFrom: '1e+5'. "
                 "[Number readFrom: '37r10'] on: Error do: [:e | 'refused']. "
                 "[Integer readFrom: '10' radix: 2.5] on: Error do: [:e | 'refused']. "
                 "1e3 class. 16rff. '16rff' asNumber. 2r1e3. Number readFrom: '2r1e3'. "
                 "1e-3 = (Number readFrom: '1e-3'). 16r1F. 36rZZ. '36rzz' asNumber. "
                 "1.5e2. '1.5e2' asNumber. 1e-5 = '1e-5' asNumber. '1e5' asNumber. "
                 "[Compiler evaluate: '37r10'] on: Error do: [:e | 'refused']} printString",
                 "(483 483 100000.0 100000.0 37 'refused' Float 255 255 "
                 "8.0 8.0 true 31 1295 1295 150.0 150.0 true 100000.0 'refused' )");

    /*  KERNA-11 and KERNA-12.  The NUL character's Symbol; a start of 0.  */
    check_string("^{(String with: (Character value: 0)) asSymbol size. "
                 "(String with: (Character value: 0)) asSymbol == #''. "
                 "((String with: (Character value: 0)) , 'a') asSymbol size. "
                 "$a asSymbol == #a. (String with: (Character value: 0)) asSymbol == "
                 "(String with: (Character value: 0)) asSymbol. "
                 "'abc' findString: 'c' startingAt: 0. "
                 "'abc' indexOfSubstring: 'c' startingAt: 0. "
                 "'abc' indexOfSubstring: 'c' startingAt: -5. "
                 "'abc' indexOfSubstring: 'c' startingAt: 3. "
                 "'abc' indexOfSubstring: 'c' startingAt: 4} printString",
                 "(1 false 2 true true 3 3 3 3 0 )");

    /*  KERNA-13.  aText , aString; = the same in both directions.  */
    check_string("^{('abc' asText , 'def') string. ('abc' asText , 'def') class. "
                 "('abc' , 'def' asText) class. 'abc' asText = 'abc'. 'abc' = 'abc' asText. "
                 "'abc' = 'abc'. 'abc' = 'abd'. "
                 "('abc' asText copyReplaceAll: 'b' with: 'xx') string. "
                 "(Set new add: 'abc'; yourself) includes: 'abc' asText} printString",
                 "('abcdef' Text String true true true false 'axxc' true )");

    /*  KERNA-14.  at:put: refuses what at: refuses, in the same words.  */
    check_string("^{[(OrderedCollection withAll: #(1 2 3)) at: 1.5 put: 9] "
                 "on: Error do: [:e | e messageText]. "
                 "[(OrderedCollection withAll: #(1 2 3)) at: 1.5] on: Error do: [:e | e messageText]. "
                 "[(OrderedCollection withAll: #(1 2 3)) at: 'x'] on: Error do: [:e | e messageText]. "
                 "(OrderedCollection withAll: #(1 2 3)) at: 2 put: 9; yourself. "
                 "(OrderedCollection withAll: #(1 2 3)) at: 3. "
                 "[(OrderedCollection withAll: #(1 2 3)) at: 4] on: Error do: [:e | e messageText]} "
                 "printString",
                 "('only integers should be used as indices' "
                 "'only integers should be used as indices' "
                 "'only integers should be used as indices' "
                 "an OrderedCollection(1 9 3 ) 3 "
                 "'attempt to index non-existent element in an ordered collection' )");

    /*  KERNA-15.  A literal Array stores its Symbols with their hash.  */
    check_string("^{#(#nil #true #false) storeString. "
                 "(Compiler evaluate: #(#nil #true #false) storeString) = #(#nil #true #false). "
                 "#(1 $a 'b' #c #(1 2)) storeString. "
                 "(Compiler evaluate: #(1 $a 'b' #c #(1 2)) storeString) = #(1 $a 'b' #c #(1 2))} "
                 "printString",
                 "('#(#nil #true #false )' true '#(1 $a ''b'' #c #(1 2 ) )' true )");

    /*
     *  KERNA-16 and KERNA-22.  A SortedCollection with a block of its own
     *  refuses to be stored, the default and a Symbol store and read
     *  back in their own order, and a Symbol is a sort block.
     */
    check_string("| x y z | x := #(3 1 2) asSortedCollection: [:a :b | a > b]. "
                 "y := #(3 1 2) asSortedCollection. z := #(3 1 2) asSortedCollection: #>=. "
                 "^{[x storeString] on: Error do: [:e | 'refused']. y storeString. "
                 "(Compiler evaluate: y storeString) = y. z storeString. "
                 "(Compiler evaluate: z storeString) asArray. "
                 "(SortedCollection sortBlock: nil) storeString. "
                 "((Compiler evaluate: z storeString) add: 0; yourself) asArray. "
                 "((SortedCollection sortBlock: #>=) add: 1; add: 3; add: 2; yourself) asArray} "
                 "printString",
                 "('refused' '((SortedCollection new) add: 1; add: 2; add: 3; yourself)' true "
                 "'((SortedCollection sortBlock: #>=) add: 3; add: 2; add: 1; yourself)' "
                 "(3 2 1 ) '((SortedCollection new))' (3 2 1 0 ) (3 2 1 ) )");

    /*  KERNA-17.  through: has no cap, and keeps the occurrence it found last.  */
    check_string("| s | s := ReadStream on: (String new: 70000 withAll: $a). "
                 "^{(s through: $b) size. s atEnd. "
                 "(ReadStream on: 'aab') through: $b. "
                 "(ReadStream on: 'aaa') through: $z. "
                 "(ReadStream on: 'abc') through: $b} printString",
                 "(70000 true 'aab' 'aaa' 'ab' )");

    /*  KERNA-19.  An IdentitySet's collect: answers an IdentitySet.  */
    check_string("| t | t := IdentitySet withAll: {(String new: 1 withAll: $a). "
                 "(String new: 1 withAll: $a)}. "
                 "^{t size. (t collect: [:x | x]) class. (t collect: [:x | x]) size. "
                 "((Set withAll: #(1 2)) collect: [:x | x]) class. "
                 "(IdentitySet new collect: [:x | x]) class} printString",
                 "(2 IdentitySet 2 Set IdentitySet )");

    /*  KERNA-20.  A walk that the block adds to still ends.  */
    check_string("| n oc r | n := 0. oc := #(1 2 3) asSortedCollection. "
                 "oc do: [:x | n := n + 1. oc add: x + 10]. "
                 "r := OrderedCollection new. "
                 "(OrderedCollection withAll: #(1 2 3)) reverseDo: [:x | r add: x]. "
                 "^{n. oc size. r} printString",
                 "(3 6 an OrderedCollection(3 2 1 ) )");

    /*  KERNA-21.  A LinkedList's builders answer OrderedCollections.  */
    check_string("| l | l := LinkedList new. l add: Link new; add: Link new. "
                 "^{(l collect: [:x | x]) class. (l collect: [:x | x]) size. "
                 "(l select: [:x | true]) size. (l reject: [:x | true]) size. "
                 "l reverse size. (l first: 1) size. (l copyFrom: 1 to: 2) size. "
                 "(l , #(1)) size. LinkedList new remove: nil ifAbsent: [#none]. l size} "
                 "printString",
                 "(OrderedCollection 2 2 0 2 1 2 3 none 2 )");

    /*  KERNA-23.  addAll: of a Dictionary adds its bindings.  */
    check_string("^{((Dictionary new at: 1 put: 2; yourself) addAll: "
                 "(Dictionary new at: 3 put: 4; yourself); yourself) size. "
                 "(Dictionary new addAll: {5->6}; yourself) printString} printString",
                 "(2 'Dictionary (5->6 )' )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs6, the low findings of the exception library, SUnit, lib/System,
 *  finalization and the file layer that a doIt can reach: KERNB-8,
 *  KERNB-10, KERNB-11, KERNB-12, KERNB-13's shape, FILES-10 and KERNA-31.
 *  KERNB-9 needs eight workers and is in test_serve_faults; NET-2 and
 *  FILES-9 were by reasoning and are covered by the socket and database
 *  suites.
 */
static void
test_bugs6_low_kernb_files(void)
{
    const char *db  = st_test_path("bugs6-files10.db");
    char        expression[3072];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNB-8.  The profiler takes a closure, runs the block, and answers
     *  its value with the report on the Transcript.  Before: 'spy needs a
     *  block here', then nil is not a Boolean.
     */
    check_string("^[(MessageTally spyOn: [1 to: 20000 do: [:i | i printString]. 'ran']) "
                 "printString] on: Error do: [:e | e return: e messageText]",
                 "'ran'");

    /*
     *  KERNB-10.  A failing test whose tearDown raises is one failure,
     *  not a failure and an error.
     */
    check_string("| res | TestCase subclass: #Bugs6KbT instanceVariableNames: '' "
                 "classVariableNames: '' poolDictionaries: '' category: 'bugs6'. "
                 "(Smalltalk at: #Bugs6KbT) compile: 'testFails self assert: false'. "
                 "(Smalltalk at: #Bugs6KbT) compile: 'tearDown Error signal: ''td'''. "
                 "res := (Smalltalk at: #Bugs6KbT) suite run. "
                 "(Smalltalk at: #Bugs6KbT) removeFromSystem. ^res summary",
                 "1 run, 0 passed, 1 failed, 0 errors");

    /*
     *  KERNB-11.  A removed global's binding goes to Undeclared and is
     *  adopted again by the next at:put:, so a method compiled before the
     *  removal sees nil after it and the new value after that.  Before:
     *  (41 42 42 42).
     */
    check_string("| r | r := OrderedCollection new. Smalltalk at: #Bugs6Glob put: 41. "
                 "Object subclass: #Bugs6User instanceVariableNames: '' "
                 "classVariableNames: '' poolDictionaries: '' category: 'bugs6'. "
                 "(Smalltalk at: #Bugs6User) compile: 'readIt ^Bugs6Glob'. "
                 "r add: (Smalltalk at: #Bugs6User) new readIt. "
                 "Smalltalk at: #Bugs6Glob put: 42. r add: (Smalltalk at: #Bugs6User) new readIt. "
                 "r add: (Smalltalk removeKey: #Bugs6Glob) printString. "
                 "r add: (Smalltalk at: #Bugs6User) new readIt printString. "
                 "r add: (Undeclared includesKey: #Bugs6Glob). "
                 "Smalltalk at: #Bugs6Glob put: 43. r add: (Smalltalk at: #Bugs6User) new readIt. "
                 "r add: (Undeclared includesKey: #Bugs6Glob). "
                 "r add: ([Smalltalk removeKey: #Bugs6Nope] on: Error do: [:e | e return: 'absent']). "
                 "(Smalltalk at: #Bugs6User) removeFromSystem. Smalltalk removeKey: #Bugs6Glob. "
                 "^r printString",
                 "an OrderedCollection(41 42 'Bugs6Glob->42' 'nil' true 43 false 'absent' )");

    /*  KERNB-12.  nil is not a global's name; a String is its Symbol.  */
    check_string("^{[Smalltalk at: nil put: 3. 'took nil'] on: Error do: [:e | e return: e messageText]. "
                 "[Smalltalk at: 'Bugs6StrKey' put: 3. (Smalltalk at: #Bugs6StrKey) printString, ' ', "
                 "(Smalltalk keys includes: #Bugs6StrKey) printString] on: Error do: [:e | e return: e messageText]. "
                 "Smalltalk removeKey: #Bugs6StrKey. (Smalltalk keys includes: nil)} printString",
                 "('a global''s name is a Symbol, not nil' '3 true' Bugs6StrKey->3 false )");

    /*
     *  KERNB-13.  A terminate still runs the unwind blocks of the process
     *  it takes -- the lock a parked critical: held is free afterwards --
     *  with the stack now taken by a compare-and-swap.
     */
    check_string("| m p | m := Mutex new. p := [m critical: [Semaphore new wait]] fork. "
                 "Processor yield. p terminate. ^m critical: ['lock free']", "lock free");

    /*
     *  FILES-10.  verify never raises; a stream on /dev/null closes after
     *  a write; a name longer than the OS allows is File name too long;
     *  the binary readers answer nil past the end and next:into: answers
     *  what there was.
     */
    check_string("^{[PasswordHash verify: 'x' against: 42] on: Error do: [:e | e return: e messageText]. "
                 "[PasswordHash verify: 42 against: 'x'] on: Error do: [:e | e return: e messageText]. "
                 "[(FileStream oldFileNamed: '/dev/null') nextPutAll: 'abc'; close. 'closed'] "
                 "on: Error do: [:e | e return: e messageText]. "
                 "([FileStream fileNamed: '/tmp/', (String new: 1100 withAll: $n)] "
                 "on: Error do: [:e | e return: e messageText]) includesSubstring: 'File name too long'} "
                 "printString",
                 "(false false 'closed' true )");
    snprintf(expression, sizeof expression,
             "| f r | f := FileStream fileNamed: '%s'. f nextPutAll: 'abc'; close. "
             "f := FileStream oldFileNamed: '%s'. f readOnly. "
             "r := {f next: 10 into: (String new: 10 withAll: $-). f atEnd. "
             "f nextNumber: 2. f nextWord. "
             "(FileStream oldFileNamed: '%s') readOnly; setToEnd; nextNumber: 4}. "
             "f close. ^r printString",
             db, db, db);
    check_string(expression, "('abc-------' true nil nil nil )");
    unlink(db);

    /*
     *  FILES-10, through SQLite where there is a driver: a DbCommand used
     *  after close answers a DbError that names the closing.
     */
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| c q | c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "q := c newCommand. q close. "
                 "^[q execute: 'select 1'. 'ran'] on: DbError do: [:e | e return: e messageText]",
                 db);
        check_string(expression, "this command has been closed");
        unlink(db);
    }  else
        printf("  skipped FILES-10 DbCommand: no SQLITE3 driver\n");

    /*  KERNA-31.  A fractional second does not hide the suffix.  */
    check_string("^{(Time readFrom: '1:59:30.5 pm' readStream) printString. "
                 "(Time readFrom: '1:59:30 pm' readStream) printString. "
                 "[(Time readFrom: '1:59:30. pm' readStream) printString] on: Error do: [:e | 'refused']. "
                 "(Time readFrom: '12:00:00.25 am' readStream) printString} printString",
                 "('1:59:30 pm' '1:59:30 pm' 'refused' '12:00:00 am' )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs6 COMP-5, COMP-8 and KERNA-1 (medium): what an inlined block's
 *  temporaries mean, an arrow glued to the name after it, and the floor of
 *  a Float's logarithm.
 */
static void
test_bugs6_medium_comp_kern(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  COMP-5: an inlined loop body's temporaries are nil each time round,
     *  and one that a closure captures is a different variable in each
     *  iteration -- as they are for the real block, which is the control.
     *  The old compiler hoisted them into the method's frame once and
     *  answered (2 2 2) and 1.
     */
    check_string("| blocks i | blocks := OrderedCollection new. i := 0. "
                 "[i < 3] whileTrue: [ | t | t := i. blocks add: [t]. i := i + 1]. "
                 "^(blocks collect: [:b | b value]) asArray printString", "(0 1 2 )");
    check_string("| count i | count := 0. i := 0. "
                 "[i < 3] whileTrue: [ | t | t isNil ifTrue: [count := count + 1]. t := 1. i := i + 1]. "
                 "^count printString", "3");
    check_string("| blocks | blocks := OrderedCollection new. "
                 "#(1 2 3) do: [:e | | t | t := e. blocks add: [t]]. "
                 "^(blocks collect: [:b | b value]) asArray printString", "(1 2 3 )");
    /*  An arm inside the loop; the loop's own test; a capture through a
     *  nested real block; a loop inside a real block; and a method-level
     *  name shared with the loop's closures, which stays one variable.  */
    check_string("| blocks i | blocks := OrderedCollection new. i := 0. "
                 "[i < 4] whileTrue: [i even ifTrue: [ | t | t := i. blocks add: [t]] "
                 "ifFalse: [ | u | u := i * 10. blocks add: [u]]. i := i + 1]. "
                 "^(blocks collect: [:b | b value]) asArray printString", "(0 10 2 30 )");
    check_string("| count i | count := 0. i := 0. "
                 "[ | t | t isNil ifTrue: [count := count + 1]. t := 1. i := i + 1. i <= 3] whileTrue. "
                 "^count printString", "4");
    check_string("| blocks i | blocks := OrderedCollection new. i := 0. "
                 "[i < 3] whileTrue: [ | t | t := i. #(1) do: [:e | blocks add: [t + e]]. i := i + 1]. "
                 "^(blocks collect: [:b | b value]) asArray printString", "(1 2 3 )");
    check_string("| r | r := OrderedCollection new. 1 to: 2 do: [:k | | i | i := 0. "
                 "[i < 2] whileTrue: [ | t | t := k * 10 + i. r add: [t]. i := i + 1]]. "
                 "^(r collect: [:b | b value]) asArray printString", "(10 11 20 21 )");
    check_string("| i acc blocks | acc := 0. i := 0. blocks := OrderedCollection new. "
                 "[i < 3] whileTrue: [ | t | t := i. blocks add: [acc := acc + t]. i := i + 1]. "
                 "blocks do: [:b | b value]. ^acc printString", "3");
    /*  The Blue Book dialect nils them too.  */
    test_dialect = ST_DIALECT_BLUE_BOOK;
    check_string("| count i | count _ 0. i _ 0. "
                 "[i < 3] whileTrue: [ | t | t isNil ifTrue: [count _ count + 1]. t _ 1. i _ i + 1]. "
                 "^count printString", "3");
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  COMP-8: `ascii _maxAscii' in StrikeFont>>characterForm: is `ascii _
     *  maxAscii' now, so recompiling the method from its own source keeps
     *  its meaning -- it used to come back sending #_maxAscii to an
     *  Integer -- and the closure dialect refuses a unary selector that
     *  begins with an underscore, which is what a glued arrow reads as.
     */
    check_refused_method("zzGlued | a | a _maxAscii. ^a",
                         "'_maxAscii' is not a unary selector");
    check_string("| font before after | font := TextStyle default fontAt: 1. "
                 "before := (font characterForm: (Character value: 255)) extent printString. "
                 "StrikeFont recompile: #characterForm: from: StrikeFont. "
                 "after := [(font characterForm: (Character value: 255)) extent printString] "
                 "on: Error do: [:e | 'ERR ', e messageText]. "
                 "^before, ' ', after, ' ', ((StrikeFont compiledMethodAt: #characterForm:) "
                 "literals includes: #_maxAscii) printString", "0@26 0@26 false");

    /*
     *  KERNA-1: a Float at or above one answers floorLog: exactly, through
     *  the Integer or Fraction it stands for, so a number answers the same
     *  whatever its class.  1.0e23 is below 10^23 and used to answer 23;
     *  every double nearest a power of ten agrees with the exact oracle
     *  with the Integer radix and the Float one; a fractional base goes
     *  through Fraction>>floorLog: from every class, exactly at 2.5^5; an
     *  infinite base is refused by name instead of being handed back and
     *  forth between Float and Integer for ever.
     */
    check_string("({1.0e23 floorLog: 10. 1.0e23 asExactFraction floorLog: 10. "
                 "1.0e23 truncated floorLog: 10. 1.0e23 < (10 raisedTo: 23). "
                 "1.0e62 floorLog: 10.0. 1.0e62 floorLog: 10}) printString",
                 "(22 22 22 true 62 62 )");
    check_string("| wrong | wrong := 0. "
                 "#(0 1 15 22 23 24 30 61 62 63 100 150 200 250 300 308) do: [:n | | d exact | "
                 "d := (10 raisedTo: n) asFloat. "
                 "exact := d asExactFraction >= (10 raisedTo: n) ifTrue: [n] ifFalse: [n - 1]. "
                 "(d floorLog: 10) = exact ifFalse: [wrong := wrong + 1]. "
                 "(d floorLog: 10.0) = exact ifFalse: [wrong := wrong + 1]]. "
                 "^wrong printString", "0");
    check_string("({100.0 floorLog: 2.5. 100 floorLog: 2.5. 97.65625 floorLog: 2.5. "
                 "97.65625 floorLog: (5/2). 97.65624 floorLog: 2.5. 1.0e-300 floorLog: 10. "
                 "5.0e-324 floorLog: 10. 1.7976931348623157e308 floorLog: 10}) printString",
                 "(5 5 5 5 4 -300 -324 308 )");
    check_string("^({[10.0 floorLog: Float infinity] on: Error do: [:e | e messageText]. "
                 "[10 floorLog: Float infinity] on: Error do: [:e | e messageText]} "
                 "collect: [:m | m copyFrom: 1 to: 25]) printString",
                 "('floorLog: needs a finite ' 'floorLog: needs a finite ' )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

static void
test_bugs6_medium_kerna(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNA-2: an Interval's enumerators count the way size does.  1983's
     *  do:, reverseDo: and collect: added the step to a running value,
     *  which for a Float step rounds differently from the division in
     *  size: (0 to: 0.6 by: 0.1) had six elements by size, at:, last and
     *  asArray and seven by do:, inject:into: and asOrderedCollection, and
     *  collect: -- size slots filled from the walk -- raised
     *  SubscriptOutOfBounds on it.  Every element is now start + (step *
     *  (i - 1)), the expression at: answers, so the walk and the index
     *  agree to the last ulp.
     */
    check_string("| i | i := 0 to: 0.6 by: 0.1. "
                 "^({i size. i last. i asArray size. i asOrderedCollection size. "
                 "i inject: 0 into: [:n :x | n + 1]. (i collect: [:x | x]) size. "
                 "i at: i size. (i collect: [:x | x]) last}) printString",
                 "(6 0.5 6 6 6 6 0.5 0.5 )");
    check_string("| i n | i := 0 to: 0.6 by: 0.1. n := 0. "
                 "i reverseDo: [:x | n := n + 1]. ^n printString", "6");
    check_string("| last | (0 to: 1 by: 0.1) do: [:x | last := x]. "
                 "^({last. (0 to: 1 by: 0.1) at: 11}) printString", "(1.0 1.0 )");
    check_string("^((1 to: 5) collect: [:x | x * x]) printString", "(1 4 9 16 25 )");
    check_string("^(5 to: 1 by: -2) asOrderedCollection printString",
                 "an OrderedCollection(5 3 1 )");
    check_string("| r | r := OrderedCollection new. "
                 "(1 to: 6 by: 2) reverseDo: [:x | r add: x]. ^r asArray printString",
                 "(5 3 1 )");
    check_string("^((1 to: 0) collect: [:x | x]) printString", "()");

    /*
     *  KERNA-3: replaceFrom:to:with:startingAt: with the receiver as the
     *  replacement and a shift towards the end.  Primitive 105 and 1983's
     *  loop both copied from the bottom up, so each element was
     *  overwritten before it was read and the first smeared across the
     *  range: (1 1 1 1 1 6) on all four classes.  The shift down was
     *  always right and still is; a replacement that is another
     *  collection takes the old path; an OrderedCollection whose first
     *  element is not at its first slot shifts by its own indices.
     */
    check_string("| a s b o | a := #(1 2 3 4 5 6) copy. "
                 "a replaceFrom: 2 to: 5 with: a startingAt: 1. "
                 "s := 'abcdef' copy. s replaceFrom: 2 to: 5 with: s startingAt: 1. "
                 "b := #[1 2 3 4 5 6] copy. b replaceFrom: 2 to: 5 with: b startingAt: 1. "
                 "o := OrderedCollection withAll: #(1 2 3 4 5 6). "
                 "o replaceFrom: 2 to: 5 with: o startingAt: 1. "
                 "^({a. s. b. o asArray}) printString",
                 "((1 1 2 3 4 6 ) 'aabcdf' a ByteArray(1 1 2 3 4 6 ) (1 1 2 3 4 6 ) )");
    check_string("| a s | a := #(1 2 3 4 5 6) copy. "
                 "a replaceFrom: 1 to: 4 with: a startingAt: 2. "
                 "s := 'abcdef' copy. s replaceFrom: 1 to: 4 with: s startingAt: 2. "
                 "^({a. s}) printString", "((2 3 4 5 5 6 ) 'bcdeef' )");
    check_string("| o | o := OrderedCollection withAll: #(0 1 2 3 4 5 6). o removeFirst. "
                 "o replaceFrom: 2 to: 5 with: o startingAt: 1. ^o asArray printString",
                 "(1 1 2 3 4 6 )");
    check_string("| s t | s := 'abcdef' copy. s replaceFrom: 2 to: 4 with: #xyz startingAt: 1. "
                 "t := 'abcdef' copy. t replaceFrom: 3 to: 3 with: t startingAt: 1. "
                 "^({s. t}) printString", "('axyzef' 'abadef' )");
    /*  A range outside either object is still refused.  */
    check_string("| s | s := 'abc' copy. "
                 "^[s replaceFrom: 1 to: 3 with: 'xy' startingAt: 1. 'ran'] "
                 "on: Error do: [:e | 'refused']",
                 "refused");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

static void
test_bugs6_medium(void)
{
    /*  KERNB-7: unwindTo: nil runs every unwind block to the bottom, and
     *  at top level the process then carries on, as documented.  */
    check_string("| log flag | log := OrderedCollection new. flag := false. "
                 "[Error signal: #x. log add: flag] ensure: [flag := true]. "
                 "log add: flag. ^log asArray printString", "(true true )");
    check_string("| log | log := OrderedCollection new. "
                 "[Error new unwindTo: nil. log add: #ret] ensure: [log add: #ens]. "
                 "^log asArray printString", "(ens ret )");
    /*  SCHED-8: a forked process that raised inside critical: releases
     *  the Mutex and ends; the second process gets in.  One that raised
     *  with nothing to unwind carries on as before.  */
    check_string("| m log p q | m := Mutex new. log := OrderedCollection new. "
                 "p := [m critical: [log add: #in. nil foo. log add: #stillInside]] fork. "
                 "q := [(Delay forMilliseconds: 5) wait. m critical: [log add: #second]] fork. "
                 "(Delay forMilliseconds: 60) wait. "
                 "^log asArray printString, m isHeld printString, p suspendedContext isNil printString",
                 "(in second )falsetrue");
    check_string("| p log | log := OrderedCollection new. "
                 "p := [nil foo. log add: #after] fork. (Delay forMilliseconds: 30) wait. "
                 "^log asArray printString, p suspendedContext isNil printString",
                 "(after )true");
    /*  SCHED-8, the Delay case: a Delay waited on twice is refused once
     *  and is then in the queue once.  */
    check_string("| d sd | sd := Delay classPool at: #SuspendedDelays. "
                 "d := Delay forMilliseconds: 300. [d wait] fork. [d wait] fork. "
                 "(Delay forMilliseconds: 50) wait. "
                 "^((sd includes: d) and: [(Delay classPool at: #ActiveDelay) == d]) printString",
                 "false");
    /*  SCHED-3: priority: moves a ready process to the new list, and the
     *  detach then takes it as ready (2) rather than as waiting.  */
    check_string("| p lists | p := [[true] whileTrue: [Processor yield]] newProcess. "
                 "p priority: 3. p resume. lists := Processor instVarAt: 1. p priority: 5. "
                 "^((lists at: 3) includes: p) printString, ((lists at: 5) includes: p) printString, "
                 "([p suspend. #suspended] on: Error do: [:e | e messageText]) printString",
                 "falsetruesuspended");
    check_string("| p | p := [[true] whileTrue: [Processor yield]] newProcess. "
                 "p priority: 3. p resume. p priority: 5. ^(p primDetach: true) printString",
                 "2");
    /*  INTERP-2: primitive 236 refuses anything but nil or a Semaphore,
     *  so the collector's wake can never be aimed at another object.  */
    {
        st_oop  before = OM_mourn_semaphore();

        evaluate("Finalizer primNextMournedObjectSignalling: Object new");
        CHECK_EQ_INT((int) (OM_mourn_semaphore() == before), 1);
        evaluate("Finalizer primNextMournedObjectSignalling: 'a string'");
        CHECK_EQ_INT((int) (OM_mourn_semaphore() == before), 1);
        evaluate("Finalizer primNextMournedObjectSignalling: Semaphore new");
        CHECK_EQ_INT((int) (OM_mourn_semaphore() != before), 1);
        evaluate("Finalizer primNextMournedObjectSignalling: nil");
        CHECK_EQ_INT((int) (OM_mourn_semaphore() == ST_NIL), 1);
    }
}

/*
 *  Bugs07, the virtual machine's in-process findings.
 */
static void
test_bugs7_vm(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  FIXES-1.  A send not understood at the deepest point of a method,
     *  whose frame is therefore full: nine temporaries and two arguments,
     *  twenty and three, eleven and none.  The Message was pushed onto the
     *  full frame, the push refused, and doesNotUnderstand: went to the
     *  method's last temporary with the arguments shifted; a handler that
     *  resumed got a CorruptMethod.
     */
    check_string("Object compile: 'zzB7a | a b c d e f g h i | i := ''the temp''. "
                 "^3 foo: 4 bar: 5'. "
                 "Object compile: 'zzB7b | a b c d e f g h i | 3 foo: 4 bar: 5. ^#after'. "
                 "Object compile: 'zzB7c | t1 t2 t3 t4 t5 t6 t7 t8 t9 t10 t11 t12 t13 "
                 "t14 t15 t16 t17 t18 t19 t20 | t20 := 0. ^3 foo: 4 bar: 5 baz: 6'. "
                 "Object compile: 'zzB7d | a b c d e f g h i j k | k := ''the temp''. "
                 "^nil zork'. "
                 "Object compile: 'zzB7e | a b c d e f g h i j k | k := 1. nil zork. "
                 "^#after'. "
                 "^{[nil zzB7a] on: MessageNotUnderstood do: [:ex | "
                 "{ex receiver. ex message arguments}]. "
                 "[nil zzB7b] on: MessageNotUnderstood do: [:ex | ex resume: 7]. "
                 "[nil zzB7c] on: MessageNotUnderstood do: [:ex | "
                 "{ex receiver. ex message arguments}]. "
                 "[nil zzB7d] on: MessageNotUnderstood do: [:ex | "
                 "{ex receiver. ex message selector}]. "
                 "[nil zzB7e] on: MessageNotUnderstood do: [:ex | ex resume: 7]} "
                 "printString",
                 "((3 (4 5 ) ) after (3 (4 5 6 ) ) (nil zork ) after )");
    evaluate("Object removeSelector: #zzB7a; removeSelector: #zzB7b; "
             "removeSelector: #zzB7c; removeSelector: #zzB7d; "
             "removeSelector: #zzB7e. ^nil");

    /*
     *  OM-1.  With no workers -- this driver has none -- the delay timer
     *  freed TimingSemaphore when its own release took the count to zero,
     *  which happens when a collection on the interpreter thread has
     *  zeroed every count and not yet rebuilt the Semaphore's from the
     *  walk.  The race is one run in five of the audit's probe; here the
     *  zeroing is done by hand, exactly as the collector's first pass does
     *  it, while a Delay is pending, and the timer delivers into it.  The
     *  Semaphore must still be a Semaphore, and after a real collection
     *  rebuilds its count a Delay must still fire.
     */
    {
        st_oop  sem = evaluate("(Delay forMilliseconds: 100) schedule. "
                               "^Delay classPool at: #TimingSemaphore");

        ++st_test_checks;
        if (!OM_is_object(sem) || OM_fetch_class(sem) != ST_CLASS_SEMAPHORE) {
            char    what[200];

            ++st_test_failures;
            ST_print_object(sem, what, sizeof what);
            printf("  FAIL OM-1: TimingSemaphore is not a Semaphore to begin "
                   "with: %s\n", what);
        } else {
            ST_store_relaxed(OM_refcount_of(sem), 0);
            ST_sleep_ns(600LL * 1000 * 1000);      /*  the timer delivers  */
            ++st_test_checks;
            if (!OM_is_object(sem) || OM_fetch_class(sem) != ST_CLASS_SEMAPHORE) {
                ++st_test_failures;
                printf("  FAIL OM-1: the delay timer freed TimingSemaphore\n");
            } else {
                OM_collect();
                check_string("| a | a := [(Delay forMilliseconds: 5) wait. 'ticked'] "
                             "value. ^(Delay classPool at: #TimingSemaphore) class "
                             "name, ' ', a",
                             "Semaphore ticked");
            }
        }
    }
}

/*
 *  Bugs07, the library group: KERNB-2 (Smalltalk's blocks outside its
 *  lock), FILES-1 (a refused COMMIT), NET-2 (a numeral of thousands of
 *  digits) and NET-1 (JSON exponents).  What needs workers is in
 *  tests/unit/test_serve_faults.c, bugs7_lib.
 */
static void
test_bugs7_lib(void)
{
    const char *db = st_test_path("bugs7-files1.db");
    char        expression[2048];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNB-2: every block handed to Smalltalk runs after the globals
     *  lock is given back.  Each of these touched Smalltalk again from
     *  inside the lock, which is a Mutex and refuses re-entry: `Mutex is
     *  already held by this process', and at:ifAbsentPut: -- the idiom
     *  for a lazily made global -- every time.  The deadlock against a
     *  compile needs two workers and is in test_serve_faults.
     */
    check_string("| r | r := OrderedCollection new. "
                 "r add: (Smalltalk at: #Bugs7KbA ifAbsentPut: [4]). "
                 "r add: (Smalltalk at: #Bugs7KbA ifAbsentPut: [5]). "
                 "r add: (Smalltalk at: #Bugs7KbNoB ifAbsent: [Smalltalk at: #Bugs7KbB put: 6]). "
                 "r add: (Smalltalk at: #Bugs7KbNoC ifAbsent: [Smalltalk includesKey: #Bugs7KbB]). "
                 "r add: (Smalltalk at: #Bugs7KbNoD ifAbsent: [Compiler evaluate: '3 + 4']). "
                 "^r printString",
                 "an OrderedCollection(4 4 6 true 7 )");
    check_string("| r | r := OrderedCollection new. "
                 "r add: (Smalltalk removeKey: #Bugs7KbNoE ifAbsent: [Smalltalk at: #Bugs7KbA]). "
                 "r add: (Smalltalk associationAt: #Bugs7KbNoF ifAbsent: [Smalltalk associationAt: #Bugs7KbB]) value. "
                 "r add: (Smalltalk keyAtValue: #Bugs7KbNoValue ifAbsent: [Smalltalk at: #Bugs7KbB]). "
                 "^r printString",
                 "an OrderedCollection(4 6 6 )");
    /*  A handler runs on top of the signal: the error from a missing key
     *  and from a name that is not one are raised with the lock free.  */
    check_string("^{[Smalltalk at: #Bugs7KbNoG] on: Error do: [:e | e return: (Smalltalk at: #Bugs7KbA)]. "
                 "[Smalltalk at: nil put: 3] on: Error do: [:e | e return: (Smalltalk at: #Bugs7KbH put: 8)]. "
                 "[Smalltalk at: 42 ifAbsentPut: [9]] on: Error do: [:e | e return: #refused]} printString",
                 "(4 8 refused )");
    /*  Enumeration walks a copy taken under the lock, so its block may
     *  declare; and a declaration that grows the table, whose grow walks
     *  the table from inside the lock, still works.  */
    check_string("| n before | before := Smalltalk size. "
                 "Smalltalk keysAndValuesDo: [:k :v | k == #Bugs7KbA ifTrue: [Smalltalk at: #Bugs7KbI put: v]]. "
                 "1 to: 600 do: [:i | Smalltalk at: ('Bugs7KbGrow', i printString) asSymbol put: i]. "
                 "n := 0. Smalltalk do: [:v | n := n + 1]. "
                 "^{Smalltalk at: #Bugs7KbI. Smalltalk size - before. n = Smalltalk size. "
                 "Smalltalk keys size = Smalltalk size. "
                 "(1 to: 600) inject: 0 into: [:a :i | a + (Smalltalk at: ('Bugs7KbGrow', i printString) asSymbol)]} printString",
                 "(4 601 true true 180300 )");
    check_string("1 to: 600 do: [:i | Smalltalk removeKey: ('Bugs7KbGrow', i printString) asSymbol]. "
                 "#(#Bugs7KbA #Bugs7KbB #Bugs7KbH #Bugs7KbI) do: [:k | Smalltalk removeKey: k]. "
                 "^(Smalltalk includesKey: #Bugs7KbGrow1) printString",
                 "false");

    /*
     *  FILES-1: a COMMIT the database refuses.  SQLite refuses one with a
     *  deferred foreign key that is still violated when it is checked,
     *  which is at COMMIT.  Before: `1: ok 2: ok 3: ok (5 )' -- the
     *  refused commit reported as success, the transaction left open, and
     *  the valid third transaction run inside it and lost with it.  Now
     *  the second raises with the driver's words, it is rolled back, and
     *  the third is kept.  Skipped where there is no SQLITE3 driver.
     */
    unlink(db);
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| c out try | out := WriteStream on: String new. "
                 "c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "c autoCommit: true. c execute: 'PRAGMA foreign_keys=ON'. "
                 "c execute: 'create table p (id integer primary key)'. "
                 "c execute: 'create table ch (id integer primary key, pid integer "
                 "references p(id) deferrable initially deferred)'. c autoCommit: false. "
                 "try := [:sql | [c transact: [c execute: sql]. 'ok'] on: DbError do: [:e | "
                 "e return: ((e messageText includesSubstring: 'FOREIGN KEY') "
                 "ifTrue: ['refused'] ifFalse: [e messageText])]]. "
                 "out nextPutAll: '1: ', (try value: 'insert into p values (5)'); "
                 "nextPutAll: ' 2: ', (try value: 'insert into ch values (1, 999)'); "
                 "nextPutAll: ' 3: ', (try value: 'insert into p values (6)'). c close. "
                 "c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "out space; print: ((c fetchAll: 'select id from p order by id') "
                 "collect: [:x | x at: 'id']) asArray. c close. ^out contents",
                 db, db);
        check_string(expression, "1: ok 2: refused 3: ok (5 6 )");
        /*  A refused commit by hand: raised, rolled back, the connection
         *  still usable; a commit on a closed connection raises, and a
         *  rollback there has nothing to do.  */
        snprintf(expression, sizeof expression,
                 "| c r | c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "c autoCommit: true. c execute: 'PRAGMA foreign_keys=ON'. c autoCommit: false. "
                 "c execute: 'insert into ch values (2, 998)'. "
                 "r := OrderedCollection new. "
                 "r add: ([c commit. #committed] on: DbError do: [:e | "
                 "(e messageText endsWith: 'the transaction has been rolled back') "
                 "ifTrue: [#rolledBack] ifFalse: [e messageText]]). "
                 "r add: c isOpen. "
                 "r add: ((c fetchAll: 'select count(*) as n from ch') first at: 'n'). "
                 "r add: ([c commit. #ok] on: DbError do: [:e | e messageText]). "
                 "c close. r add: ([c commit. #ok] on: DbError do: [:e | #closed]). "
                 "r add: ([c rollback. #ok] on: DbError do: [:e | e messageText]). "
                 "^r printString", db);
        check_string(expression,
                     "an OrderedCollection(rolledBack true 0 ok closed ok )");
        /*  A refused ROLLBACK closes the connection: the work it leaves
         *  pending would be kept by the next commit.  Refused here by a
         *  handle that names nothing; the real one is closed after.  */
        snprintf(expression, sizeof expression,
                 "| c h r | c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "h := c handle. c instVarAt: 1 put: 99999. "
                 "r := [c rollback. #ok] on: DbError do: [:e | "
                 "(e messageText endsWith: 'the connection has been closed') "
                 "ifTrue: [#closed] ifFalse: [e messageText]]. "
                 "Odbc disconnect: h. ^{r. c isOpen. c handle} printString", db);
        check_string(expression, "(closed false nil )");
    } else
        printf("  skipped FILES-1 (Bugs07): no SQLITE3 driver\n");
    unlink(db);

    /*
     *  NET-2 (= KERNA-1): a Content-Length of thousands of digits.  The
     *  server converted it with String>>asInteger before comparing it with
     *  the limit, and asInteger folded the digits in one LargeInteger
     *  multiplication at a time: 8,000 nines held a worker for 35 seconds
     *  before the 413.  Now a length with more digits than the limit is
     *  refused by its digit count, in the server and in the client, and
     *  asInteger converts through limbs.  Each of the first three ran past
     *  this harness's twenty million bytecodes before; leading zeros are
     *  still a length.
     */
    check_string("| crlf | crlf := String with: Character cr with: Character lf. "
                 "^([HttpRequest fromString: 'POST / HTTP/1.1', crlf, 'Host: x', crlf, "
                 "'Content-Length: ', (String new: 8000 withAll: $9), crlf, crlf] "
                 "on: HttpError do: [:e | e status]) printString",
                 "413");
    check_string("^([HttpBodyStream on: (ReadStream on: '') status: 200 "
                 "headers: (Dictionary new at: 'content-length' put: (String new: 8000 withAll: $9); "
                 "yourself) maxBodyBytes: 1000000] on: NetError do: [:e | e messageText])",
                 "the reply declares a body of 8000 digits, over the 1000000 bytes this client reads");
    check_boolean("| d | d := String new: 2000 withAll: $9. "
                  "^d asInteger = ((10 raisedTo: 2000) - 1) "
                  "and: [('-', d) asInteger = (1 - (10 raisedTo: 2000))]", 1);
    check_string("| crlf | crlf := String with: Character cr with: Character lf. "
                 "^{(HttpRequest fromString: 'POST / HTTP/1.1', crlf, 'Host: x', crlf, "
                 "'Content-Length: 000000000000000000000000000005', crlf, crlf, 'hello') body. "
                 "(HttpBodyStream on: (ReadStream on: 'hello') status: 200 "
                 "headers: (Dictionary new at: 'content-length' put: '00000000000000000000000000005'; "
                 "yourself) maxBodyBytes: 1000) upToEnd. "
                 "'  -42x' asInteger. '+17' asInteger. 'abc' asInteger. '-' asInteger. "
                 "'12345678901234567890' asInteger} printString",
                 "('hello' 'hello' -42 17 nil nil 12345678901234567890 )");

    /*
     *  NET-1: `1e400,' is six bytes asking for a 400-digit integer, most
     *  of a millisecond each, and nothing bounded how many a document
     *  held: 7 KB/s of JSON before authentication.  Now one document's
     *  numbers share an allowance of large-integer arithmetic, paid into
     *  by their characters.  Two thousand of them are refused -- before,
     *  this ran past the harness's twenty million bytecodes -- as are
     *  fifty, which parsed; maxNumberWork: lets fifty through.
     */
    check_string("| s doc | s := WriteStream on: String new. s nextPut: $[. "
                 "2000 timesRepeat: [s nextPutAll: '1e400,']. s nextPutAll: '0]'. doc := s contents. "
                 "^[JSONParser parse: doc. #accepted] on: JSONError do: [:e | "
                 "(e messageText includesSubstring: 'more arithmetic than this parser will do') "
                 "ifTrue: [#refused] ifFalse: [e messageText]]",
                 "refused");
    check_string("| s doc | s := WriteStream on: String new. s nextPut: $[. "
                 "50 timesRepeat: [s nextPutAll: '9e400,']. s nextPutAll: '0]'. doc := s contents. "
                 "^{[JSONParser parse: doc. #accepted] on: JSONError do: [:e | #refused]. "
                 "(((JSONParser on: doc) maxNumberWork: 1000000; parse) at: 1) = (9 * (10 raisedTo: 400))} "
                 "printString",
                 "(refused true )");
    /*  Ordinary documents pay their own way, doubles printed in full at
     *  the ends of the range included, and every value is still exact:
     *  the reduction's new shortcut (no factor of 1) included.  */
    check_string("| s doc r | s := WriteStream on: String new. s nextPut: $[. "
                 "60 timesRepeat: [s nextPutAll: '1.2345678901234567e-300,1.7976931348623157e250,123.45,']. "
                 "s nextPutAll: '0]'. doc := s contents. r := JSONParser parse: doc. "
                 "^{r size. (r at: 1) = (Fraction numerator: 12345678901234567 denominator: (10 raisedTo: 316)). "
                 "(r at: 2) = (17976931348623157 * (10 raisedTo: 234)). (r at: 3) = (2469 / 20)} printString",
                 "(181 true true true )");
    check_string("^({JSONParser parse: '1e400'. JSONParser parse: '5e-324'. JSONParser parse: '1024e-400'. "
                 "JSONParser parse: '1.000000e+00'. JSONParser parse: '-2.5e-3'. JSONParser parse: '0e400'} "
                 "= {10 raisedTo: 400. Fraction numerator: 5 denominator: (10 raisedTo: 324). "
                 "Fraction numerator: 1024 denominator: (10 raisedTo: 400). 1. -1/400. 0}) printString",
                 "true");
    /*  A form is one request however many fields it has: the allowance
     *  is carried from field to field, so forty fields of `[1e400,1e400]'
     *  do not get forty of them.  Before, all forty were parsed.  */
    check_string("| crlf body r inj parsed | crlf := String with: (Character value: 13) "
                 "with: (Character value: 10). body := WriteStream on: String new. "
                 "1 to: 40 do: [:i | body nextPutAll: '--b', crlf, "
                 "'Content-Disposition: form-data; name=\"n', i printString, '\"', crlf, crlf, "
                 "'[1e400,1e400]', crlf]. body nextPutAll: '--b--', crlf. body := body contents. "
                 "r := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, "
                 "'Content-Type: multipart/form-data; boundary=b', crlf, "
                 "'Content-Length: ', body size printString, crlf, crlf, body. "
                 "inj := RestDispatcher new injsonFrom: r. "
                 "parsed := (inj values reject: [:v | v isString]) size. "
                 "^{inj size. parsed > 0. parsed < 20. "
                 "(RestDispatcher new decodeFormValue: '[1e400,1e400]' named: 'n') size} printString",
                 "(40 true true 2 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, the scheduler's findings that one worker shows.
 */
static void
test_bugs7_sched(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  SCHED-5: a signalException: put off to the end of a critical:
     *  section was a `signal' written into the section's unwind block,
     *  and an unwind block runs wherever the section is unwound.  The
     *  process waited inside the section and was terminated from outside:
     *  the exception was raised in the TERMINATOR, out of `p terminate',
     *  and the victim's outer ensure: never ran.  Now the request is kept
     *  in a DeferredStop and acted on only by the process it was made
     *  for; a terminator unwinding the section drops it.
     *
     *  signalException: waits through the section's grace for the
     *  exception to be raised (Bugs07 FIXES-3), and this section goes on
     *  to wait for good, so the signal is sent from a process of its own
     *  -- above this one, so that it is sent while the victim is still
     *  running in the section -- and the terminate comes inside the grace,
     *  with the exception still put off.
     *
     *  Inside the grace however busy the machine is (Bugs07 X-8): the
     *  grace is a time, and a run descheduled for a tenth of a second at
     *  the wrong moment gave the section up and delivered the exception
     *  where the process stood -- this and two of the three below failed
     *  that way now and then under load.  Each that asks what happens
     *  when a section is let finish sets a grace no run will outlast, and
     *  puts the tenth of a second back; the forkParallel: one asks the
     *  opposite, and has it.
     */
    check_string("| m log p gate r | DeferredStop graceMilliseconds: 10000. ^["
                 "m := Mutex new. gate := Semaphore new. "
                 "log := OrderedCollection new. "
                 "p := [[[m critical: [log add: #in. Processor yield. log add: #mid. "
                 "gate wait. log add: #out]] ensure: [log add: #outerEnsure]] "
                 "on: Error do: [:e | log add: e messageText]] fork. "
                 "Processor yield. [p signalException: (Error new messageText: #timeout)] "
                 "forkAt: Processor activePriority + 1. "
                 "Processor yield. Processor yield. "
                 "r := [p terminate. #terminateReturned] on: Error do: [:e | "
                 "log add: #terminatorGot -> e messageText. #terminatorRaised]. "
                 "log add: r; add: m owner printString; add: p suspendedContext isNil. "
                 "(Delay forMilliseconds: 20) wait. log asArray printString] "
                 "ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in mid outerEnsure terminateReturned 'nil' true )");
    /*  The same through forkParallel:, whose Promise was left pending for ever.  */
    check_string("| m p gate task r | DeferredStop graceMilliseconds: nil. "
                 "m := Mutex new. gate := Semaphore new. "
                 "p := Processor forkParallel: [m critical: [task := Processor activeProcess. "
                 "Processor yield. gate wait. 42]]. Processor yield. "
                 "task signalException: (Error new messageText: #timeout). "
                 "Processor yield. Processor yield. "
                 "r := [task terminate. #terminateReturned] on: Error do: [:e | "
                 "e return: #terminatorGot -> e messageText]. "
                 "^(Array with: r with: p printString with: task suspendedContext isNil) "
                 "printString",
                 "(terminateReturned 'a Promise(broken)' true )");
    /*
     *  A second exception handled outside the section unwound it, and the
     *  first was raised inside that unwind, where the handler that would
     *  have caught it was out of service: the process died of it, and
     *  #after never ran.  An exception put off to a section that is being
     *  left by another exception's unwind is dropped there.  (The audit's
     *  probe kept the process alive afterwards by spinning on yield; here
     *  it waits, so that a Delay firing late on a loaded machine cannot
     *  run this doIt out of bytecodes and leave a spinner for the rest.
     *  The first is sent from a process of its own, as above, for the
     *  second to come while it is still put off.)
     */
    check_string("| m log p gate r | DeferredStop graceMilliseconds: 10000. ^["
                 "m := Mutex new. gate := Semaphore new. "
                 "log := OrderedCollection new. "
                 "p := [[m critical: [log add: #in. Processor yield. log add: #mid. "
                 "gate wait. log add: #out]] on: Error do: [:e | log add: e messageText]. "
                 "log add: #after. Semaphore new wait] fork. "
                 "Processor yield. [p signalException: (Error new messageText: #one)] "
                 "forkAt: Processor activePriority + 1. "
                 "Processor yield. Processor yield. log add: #main. "
                 "p signalException: (Error new messageText: #two). "
                 "Processor yield. Processor yield. (Delay forMilliseconds: 10) wait. "
                 "r := log asArray printString. p terminate. r] "
                 "ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in mid main two after )");
    /*
     *  A terminate after a signalException: of the same section wrapped
     *  the wrapped block once more; the handler for the exception unwound
     *  past the outer wrapping and the terminate was lost -- the process
     *  looped on.  A terminate now beats a signal put off to the same
     *  section, which is never raised.  The signal is sent from a process
     *  of its own, as above: sent from this one, it would wait for the
     *  section to end and raise it.  The terminate waits for the section
     *  to end too (Bugs07 FIXES-3), hence #out before #terminateReturned.
     */
    check_string("| m log p n | DeferredStop graceMilliseconds: 10000. ^["
                 "m := Mutex new. n := 0. log := OrderedCollection new. "
                 "p := [[[m critical: [log add: #in. Processor yield. log add: #out]] "
                 "on: Error do: [:e | log add: e messageText]. n := n + 1. "
                 "Processor yield] repeat] fork. Processor yield. "
                 "[p signalException: (Error new messageText: #timeout)] "
                 "forkAt: Processor activePriority + 1. p terminate. "
                 "log add: #terminateReturned. (Delay forMilliseconds: 20) wait. "
                 "log asArray printString, ' loops after terminate: ', n printString, "
                 "' terminated: ', p suspendedContext isNil printString] "
                 "ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in out terminateReturned ) loops after terminate: 0 terminated: true");

    /*
     *  KERNB-3: the ensure: blocks of a process terminated from outside
     *  run on the terminator, and an error one of them raised searched the
     *  TERMINATOR's stack.  A handler round the terminate caught it and
     *  its return: abandoned the rest of the victim's blocks -- the Mutex
     *  release among them, so a later critical: never got in -- and with
     *  no handler the terminator, a forked process, was ended by the
     *  error's default action in the middle of the loop.  Each block now
     *  runs on its own: an error is reported as unhandled and the next
     *  block runs.
     */
    check_string("| log victim terminator m r | log := OrderedCollection new. m := Mutex new. "
                 "victim := [m critical: [[Semaphore new wait] ensure: [log add: #victimEnsure. "
                 "Error signal: 'boom in ensure']]] fork. (Delay forMilliseconds: 20) wait. "
                 "terminator := [[victim terminate] on: Error do: [:e | log add: #terminatorCaught. "
                 "e return: nil]. log add: #terminatorDone] fork. (Delay forMilliseconds: 50) wait. "
                 "r := [m critical: [log add: #gotIt]] fork. (Delay forMilliseconds: 50) wait. "
                 "^{log asArray. m isHeld. victim suspendedContext isNil. "
                 "r suspendedContext isNil} printString",
                 "((victimEnsure terminatorDone gotIt ) false true true )");
    check_string("| log victim terminator m | log := OrderedCollection new. m := Mutex new. "
                 "victim := [m critical: [[Semaphore new wait] ensure: [log add: #victimEnsure. "
                 "Error signal: 'boom in ensure']]] fork. (Delay forMilliseconds: 20) wait. "
                 "terminator := [[victim terminate. log add: #terminatorContinues] "
                 "ensure: [log add: #terminatorEnsure]] fork. (Delay forMilliseconds: 50) wait. "
                 "^{log asArray. m isHeld. terminator suspendedContext isNil} printString",
                 "((victimEnsure terminatorContinues terminatorEnsure ) false true )");

    /*
     *  SCHED-4: a SharedQueue consumer woken by nextPut: and not yet
     *  running again is inside Monitor>>critical: with the lock given up.
     *  It was taken for one RUNNING in the section and let finish it: it
     *  went round waitUntil:, slept again, and was ended only when the
     *  next item came -- which it took, and nobody received; a timeout
     *  signalled into it fired only then.  A section whose lock the
     *  process does not hold no longer counts, and a process let finish a
     *  section that goes on to wait in it acts on the stop there.
     */
    check_string("| q c got log | log := OrderedCollection new. q := SharedQueue new. "
                 "c := [got := q next. log add: got] fork. Processor yield. q nextPut: 1. "
                 "log add: q next. c terminate. log add: (c suspendedContext isNil). "
                 "Processor yield. q nextPut: 2. Processor yield. "
                 "(Delay forMilliseconds: 20) wait. "
                 "log add: q size; add: (c suspendedContext isNil); add: got. "
                 "^log asArray printString",
                 "(1 true 1 true nil )");
    check_string("| q c got log | log := OrderedCollection new. q := SharedQueue new. "
                 "c := [got := [q next] on: Error do: [:e | log add: #timedOut. #none]. "
                 "log add: got] fork. Processor yield. q nextPut: 1. log add: q next. "
                 "c signalException: (Error new messageText: #timeout). "
                 "(Delay forMilliseconds: 50) wait. log add: #after50ms; add: log size. "
                 "q nextPut: 2. (Delay forMilliseconds: 20) wait. log add: q size; add: got. "
                 "^log asArray printString",
                 "(1 timedOut none after50ms 4 1 none )");
    /*  Stopped holding the lock, let finish, and then waiting: the stop lands at the wait.  */
    check_string("| m c d log | log := OrderedCollection new. m := Monitor new. "
                 "c := [m critical: [log add: #in. Processor yield. m waitUntil: [false]. "
                 "log add: #woke]] fork. Processor yield. c terminate. "
                 "(Delay forMilliseconds: 20) wait. d := [m critical: [log add: #got]] fork. "
                 "(Delay forMilliseconds: 20) wait. "
                 "^{log asArray. c suspendedContext isNil. d suspendedContext isNil} printString",
                 "((in got ) true true )");
    check_string("| m c d log | log := OrderedCollection new. m := Monitor new. "
                 "c := [[m critical: [log add: #in. Processor yield. m waitUntil: [false]. "
                 "log add: #woke]] on: Error do: [:e | log add: e messageText]. "
                 "log add: #after] fork. Processor yield. "
                 "c signalException: (Error new messageText: #cut). "
                 "(Delay forMilliseconds: 20) wait. d := [m critical: [log add: #got]] fork. "
                 "(Delay forMilliseconds: 20) wait. "
                 "^{log asArray. c suspendedContext isNil. d suspendedContext isNil} printString",
                 "((in cut after got ) true true )");
}

/*
 *  Bugs07 round two, the library group: FILES-5 (a record's column names
 *  written into SQL unchecked), FILES-6 (a UNION's rows written back to
 *  its first table) and COMP-1 (an extension file's write-back losing the
 *  methods outside its package's prefix).
 */
static void
test_bugs7b_lib(void)
{
    const char *db = st_test_path("bugs7b-files5.db");
    char        expression[4096];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  FILES-5: a record's column names went into INSERT and UPDATE as
     *  the caller gave them.  Before: `(done done ...)' and the table
     *  holding ('1:''1'':1' '2:''MALLORY'':1' '3:''bob'':0') -- an
     *  administrator added by the INSERT, and alice's name and admin flag
     *  overwritten by the UPDATE.  Now both, and a table name that is not
     *  one, raise DbError and the table is as it was; a column added by
     *  ALTER TABLE since the catalogue was cached is still a column.
     *  Skipped where there is no SQLITE3 driver.
     */
    unlink(db);
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| c r out try | out := OrderedCollection new. "
                 "try := [:blk | out add: ([blk value. #done] on: DbError do: [:e | "
                 "(e messageText includesSubstring: 'no column named') | "
                 "(e messageText includesSubstring: 'not a table name') ifTrue: [#refused] "
                 "ifFalse: [e messageText]])]. "
                 "c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "c execute: 'create table users (id integer primary key, name text, admin integer default 0)'. "
                 "c execute: 'insert into users (name) values (''alice'')'. c commit. "
                 "r := c newRecord: 'users'. "
                 "r at: 'name, admin) select ''mallory'', 1 union select ?, 0 --' put: 'bob'. "
                 "try value: [r insert]. c commit. "
                 "r := c fetchOne: 'select * from users where id = 1'. "
                 "r at: 'name = (select 1), admin' put: 1. try value: [r update]. c commit. "
                 "r := c newRecord: 'users (name) values (''x''); --'. r at: 'name' put: 'y'. "
                 "try value: [r insert]. "
                 "r := c newRecord: 'users'. r at: 'name' put: 'carol'. try value: [r insert]. "
                 "c columnsOf: 'users'. c execute: 'alter table users add column email text'. "
                 "r := c newRecord: 'users'. r at: 'name' put: 'dave'; at: 'email' put: 'd@x'. "
                 "try value: [r insert]. c commit. "
                 "out add: ((c fetchAll: 'select id, name, admin from users') collect: [:x | "
                 "(x at: 'id') printString, ':', (x at: 'name'), ':', (x at: 'admin') printString]) asArray. "
                 "c close. ^out printString", db);
        check_string(expression,
                     "an OrderedCollection(refused refused refused done done "
                     "('1:alice:0' '2:carol:0' '3:dave:0' ) )");
    } else
        printf("  skipped FILES-5 (Bugs07): no SQLITE3 driver\n");
    unlink(db);

    /*
     *  FILES-6: tableNameIn: looked only at the word after the first
     *  FROM's table, and UNION was allowed there, so a UNION's rows were
     *  written back to its first table.  Now a set operation anywhere
     *  outside quotes means no single table.  Before: `('a' 'a' nil 'a'
     *  'a)' 'a' 'a' 'a')' -- only INTERSECT, right after the table and not
     *  on its list, was refused.
     */
    check_string("| c | c := DbCommand new. ^({'select * from a union select * from b'. "
                 "'select id from a where id > 0 union all select id from b'. "
                 "'select * from a intersect select * from b'. "
                 "'select * from a where x = 1 except select * from b'. "
                 "'(select * from a) UNION (select * from b)'. "
                 "'select * from a where note = ''union dues'''. "
                 "'select * from a order by id'. 'SELECT name FROM a WHERE id = ?'} "
                 "collect: [:each | c tableNameIn: each]) printString",
                 "(nil nil nil nil nil 'a' 'a' 'a' )");
    unlink(db);
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        /*  The audit's case end to end: the row from b, edited, was
         *  written over a's row with the same key.  Before:
         *  `(done ('BOB2' 'bob' ))'.  */
        snprintf(expression, sizeof expression,
                 "| c rs r out | c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "c execute: 'create table a (id integer primary key, name text)'. "
                 "c execute: 'create table b (id integer primary key, name text)'. "
                 "c execute: 'insert into a (id, name) values (1, ''alice'')'. "
                 "c execute: 'insert into b (id, name) values (1, ''bob'')'. c commit. "
                 "rs := c fetchAll: 'select id, name from a where id = 0 union all select id, name from b'. "
                 "r := rs first. r at: 'name' put: 'BOB2'. "
                 "out := OrderedCollection new. "
                 "out add: ([r update. #done] on: DbError do: [:e | "
                 "(e messageText includesSubstring: 'single table') ifTrue: [#refused] ifFalse: [e messageText]]). "
                 "c commit. r := c fetchOne: 'select id, name from b where id = 1'. "
                 "r at: 'name' put: 'bob3'. r update. c commit. "
                 "out add: ((c fetchAll: 'select name from a union all select name from b') "
                 "collect: [:x | x at: 'name']) asArray. c close. ^out printString", db);
        check_string(expression, "an OrderedCollection(refused ('alice' 'bob3' ) )");
    } else
        printf("  skipped FILES-6 (Bugs07): no SQLITE3 driver\n");
    unlink(db);

    /*
     *  COMP-1: an Extension file owned only the `*Package' prefix taken
     *  from the package.st beside it, and a write-back wrote only the
     *  methods under it.  Three files of one class, one of each shape the
     *  audit found: A in package Bugs7b-Runtime holding `*Bugs7b' and
     *  `*Bugs7b-Runtime' (lib/System/SystemDictionary.extension.st's
     *  shape), B with no package.st holding `*Acme' and `*Zed-Extra', C
     *  in package MyStuff holding Pharo's lower-case `*mystuff'.  Before,
     *  one accept each left A with `runtime' alone, B without zedOne and C
     *  with nothing, all of them `accepted'.  Now each keeps what it held
     *  and gains what was accepted into it; a method moved into the
     *  class's own categories goes to the Class file and leaves B; and
     *  one moved where no file of the class can hold it is refused,
     *  leaving B as it was.
     */
    {
        const char *dir = st_test_path("bugs7b-comp1");
        static const char *const files[][2] = {
            { "Bugs7bC1.class.st",
              "Class {\n\t#name : 'Bugs7bC1',\n\t#superclass : 'Object',\n"
              "\t#category : 'Bugs7b-C1'\n}\n\n{ #category : 'probes' }\n"
              "Bugs7bC1 >> one [\n\t^1\n]\n" },
            { "a/package.st", "Package { #name : 'Bugs7b-Runtime' }\n" },
            { "a/Bugs7bC1.extension.st",
              "Extension { #name : 'Bugs7bC1' }\n\n{ #category : '*Bugs7b' }\n"
              "Bugs7bC1 >> two [\n\t^2\n]\n\n{ #category : '*Bugs7b' }\n"
              "Bugs7bC1 >> three [\n\t^3\n]\n\n{ #category : '*Bugs7b-Runtime' }\n"
              "Bugs7bC1 >> runtime [\n\t^4\n]\n" },
            { "b/Bugs7bC1.extension.st",
              "Extension { #name : 'Bugs7bC1' }\n\n{ #category : '*Acme' }\n"
              "Bugs7bC1 >> acmeOne [\n\t^1\n]\n\n{ #category : '*Acme' }\n"
              "Bugs7bC1 >> acmeTwo [\n\t^2\n]\n\n{ #category : '*Zed-Extra' }\n"
              "Bugs7bC1 >> zedOne [\n\t^3\n]\n" },
            { "c/package.st", "Package { #name : 'MyStuff' }\n" },
            { "c/Bugs7bC1.extension.st",
              "Extension { #name : 'Bugs7bC1' }\n\n{ #category : '*mystuff' }\n"
              "Bugs7bC1 >> myOne [\n\t^1\n]\n\n{ #category : '*mystuff' }\n"
              "Bugs7bC1 >> myTwo [\n\t^2\n]\n" },
        };
        char   sub[1024];
        size_t i;

        mkdir(dir, 0755);
        snprintf(sub, sizeof sub, "%s/a", dir);
        mkdir(sub, 0755);
        snprintf(sub, sizeof sub, "%s/b", dir);
        mkdir(sub, 0755);
        snprintf(sub, sizeof sub, "%s/c", dir);
        mkdir(sub, 0755);
        for (i = 0; i < sizeof files / sizeof files[0]; i++) {
            FILE *f;

            snprintf(sub, sizeof sub, "%s/%s", dir, files[i][0]);
            f = fopen(sub, "w");
            if (f) {
                fputs(files[i][1], f);
                fclose(f);
            }
        }
        snprintf(expression, sizeof expression,
                 "| d c out try has | d := '%s/'. out := OrderedCollection new. "
                 "#('Bugs7bC1.class.st' 'a/Bugs7bC1.extension.st' 'b/Bugs7bC1.extension.st' "
                 "'c/Bugs7bC1.extension.st') do: [:each | TonelSource loadFile: d, each]. "
                 "c := Smalltalk at: #Bugs7bC1. "
                 "try := [:source :category | out add: ([c compile: source classified: category "
                 "notifying: nil. #accepted] on: TonelError do: [:e | "
                 "(e messageText includesSubstring: 'Bugs7bC1>>zedOne') "
                 "ifTrue: [#refused] ifFalse: [e messageText]])]. "
                 "has := [:file | | text | text := (FileStream oldFileNamed: d, file) contentsOfEntireFile. "
                 "(#(#one #two #three #runtime #acmeOne #acmeTwo #zedOne #myOne #myTwo #myThree) "
                 "select: [:s | text includesSubstring: 'Bugs7bC1 >> ', s, ' [']) asArray]. "
                 "try value: 'two ^22' value: '*Bugs7b'. "
                 "try value: 'acmeOne ^11' value: '*Acme'. "
                 "try value: 'myOne ^11' value: '*mystuff'. "
                 "try value: 'myThree ^3' value: '*MyStuff-extra'. "
                 "try value: 'acmeTwo ^12' value: 'probes'. "
                 "try value: 'zedOne ^33' value: '*Nobody'. "
                 "#('Bugs7bC1.class.st' 'a/Bugs7bC1.extension.st' 'b/Bugs7bC1.extension.st' "
                 "'c/Bugs7bC1.extension.st') do: [:each | out add: (has value: each)]. "
                 "TonelSource forget: c. ^out printString", dir);
        check_string(expression,
                     "an OrderedCollection(accepted accepted accepted accepted accepted refused "
                     "(one acmeTwo ) (two three runtime ) (acmeOne zedOne ) "
                     "(myOne myTwo myThree ) )");
    }

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round two, the files group: FILES-2 (an empty page moved the
 *  end the stream believes in) and FILES-3 (a binary stream's gap filled
 *  from the page before).
 */
static void
test_bugs7b_files(void)
{
    const char *gap   = st_test_path("bugs7b-files2-gap.txt");
    const char *turn  = st_test_path("bugs7b-files2-turn.txt");
    const char *stale = st_test_path("bugs7b-files3-stale.bin");
    char        expression[2048];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  FILES-2.  A page reached by positioning past the end and written
     *  while still empty -- a flush, or a page turned away from -- moved
     *  the stream's believed end to that page's offset, with the page in
     *  front of it never written; the next write passed the append test
     *  and went to the kernel's end, 512 bytes early, and the file was
     *  512 bytes short.  Before: (1112 513 412) and (518 513).  The gap
     *  in front of the write reads as zeros, all 924 of them.
     */
    snprintf(expression, sizeof expression,
             "| s b | s := FileStream fileNamed: '%s'. "
             "s nextPutAll: (String new: 100 withAll: $a). s close. "
             "s := FileStream oldFileNamed: '%s'. s readWrite. "
             "s position: 1024. s flush. s nextPutAll: (String new: 600 withAll: $x). "
             "s close. b := (FileStream oldFileNamed: '%s') contentsOfEntireFile. "
             "^(Array with: b size with: (b indexOf: $x) "
             "with: ((b copyFrom: 101 to: 1024) occurrencesOf: (Character value: 0))) "
             "printString",
             gap, gap, gap);
    check_string(expression, "(1624 1025 924 )");
    unlink(gap);
    snprintf(expression, sizeof expression,
             "| s b | s := FileStream fileNamed: '%s'. "
             "s nextPutAll: (String new: 100 withAll: $a). s close. "
             "s := FileStream oldFileNamed: '%s'. s readWrite. "
             "s position: 1024. s position: 0. s position: 1024. "
             "s nextPutAll: 'HEADER'. s close. "
             "b := (FileStream oldFileNamed: '%s') contentsOfEntireFile. "
             "^(Array with: b size with: (b indexOf: $H)) printString",
             turn, turn, turn);
    check_string(expression, "(1030 1025 )");
    unlink(turn);

    /*
     *  FILES-3.  A binary stream works on its page's own buffer, and a
     *  writer positioned past the end wrote whatever that buffer held past
     *  the page's data -- the tail of the page read into it before.  Every
     *  way the buffer came to be stale, each from a file of 66s, and each
     *  gap must read as zeros:
     *    a short last page read into page one's buffer, the gap within it
     *      (before: 701 612 88 0) and across the page's end (1501 936 88 476);
     *    a page past the end that readOrAdd: renumbers without reading
     *      (before: 1101 66 1100);
     *    a page re-read short after a page turn (before: 601 67 66 599);
     *    a page the file claims and the disk lacks, answered empty by
     *      PosixFile>>read: (before: 601 66 600 1).
     */
    snprintf(expression, sizeof expression,
             "| f s b r | f := '%s'. r := OrderedCollection new. "
             "#(700 1500) do: [:at | s := FileStream fileNamed: f. s binary. "
             "s nextPutAll: ((ByteArray new: 512) atAllPut: 66; yourself); "
             "nextPutAll: ((ByteArray new: 88) atAllPut: 65; yourself). s close. "
             "s := FileStream oldFileNamed: f. s binary; readWrite. s next: 600. "
             "s position: at. s nextPut: 1. s close. "
             "b := (FileStream oldFileNamed: f) binary; readOnly; contentsOfEntireFile. "
             "r add: (Array with: b size with: (b occurrencesOf: 66) "
             "with: (b occurrencesOf: 65) with: (b occurrencesOf: 0))]. "
             "^r asArray printString",
             stale);
    check_string(expression, "((701 512 88 100 ) (1501 512 88 900 ) )");
    snprintf(expression, sizeof expression,
             "| f s b | f := '%s'. s := FileStream fileNamed: f. s binary. "
             "s nextPutAll: ((ByteArray new: 1024) atAllPut: 66; yourself). s close. "
             "s := FileStream oldFileNamed: f. s binary; readWrite. "
             "s position: 1100. s nextPut: 1. s close. "
             "b := (FileStream oldFileNamed: f) binary; readOnly; contentsOfEntireFile. "
             "^(Array with: b size with: (b at: 1025) with: (b occurrencesOf: 66)) "
             "printString",
             stale);
    check_string(expression, "(1101 0 1024 )");
    snprintf(expression, sizeof expression,
             "| f s b | f := '%s'. s := FileStream fileNamed: f. s binary. "
             "s nextPutAll: ((ByteArray new: 512) atAllPut: 66; yourself). s close. "
             "s := FileStream oldFileNamed: f. s binary; readWrite. "
             "s setToEnd. s nextPut: 67. s position: 0. s position: 600. "
             "s nextPut: 1. s close. "
             "b := (FileStream oldFileNamed: f) binary; readOnly; contentsOfEntireFile. "
             "^(Array with: b size with: (b at: 513) with: (b at: 514) "
             "with: (b occurrencesOf: 66)) printString",
             stale);
    check_string(expression, "(601 67 0 512 )");
    snprintf(expression, sizeof expression,
             "| f s b | f := '%s'. s := FileStream fileNamed: f. s binary. "
             "s nextPutAll: ((ByteArray new: 512) atAllPut: 66; yourself). s close. "
             "s := FileStream oldFileNamed: f. s binary; readWrite. "
             "s position: 512. s position: 0. s position: 600. s nextPut: 1. s close. "
             "b := (FileStream oldFileNamed: f) binary; readOnly; contentsOfEntireFile. "
             "^(Array with: b size with: (b at: 513) with: (b occurrencesOf: 66) "
             "with: (b at: 601)) printString",
             stale);
    check_string(expression, "(601 0 512 1 )");
    unlink(stale);
}

/*
 *  Bugs07, round 2: the VM group's medium findings.
 */
static void
test_bugs7b_vm(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  INTERP-1.  objectAt: on a CompiledMethod shorter than one oop.  The
     *  bound fell back to the Blue Book's 16-bit word count, so a 6-byte
     *  method admitted indexes 1 to 3 at an 8-byte stride: reads of the
     *  neighbouring memory, and writes into the next malloc chunk's header
     *  that killed the image in malloc a few allocations later.  An
     *  8-byte method has exactly one slot.
     */
    check_string("| m r | r := OrderedCollection new. m := CompiledMethod basicNew: 6. "
                 "r add: ([m objectAt: 1. #read] on: Error do: [:e | #refused]). "
                 "r add: ([m objectAt: 3. #read] on: Error do: [:e | #refused]). "
                 "m := CompiledMethod newMethod: 8 header: 2. "
                 "r add: ([m objectAt: 1] on: Error do: [:e | #refused]). "
                 "m := CompiledMethod basicNew: 8. "
                 "r add: ([m objectAt: 2. #read] on: Error do: [:e | #refused]). "
                 "^r asArray printString",
                 "(refused refused 2 refused )");
    check_string("| m r | r := OrderedCollection new. m := CompiledMethod basicNew: 6. "
                 "r add: ([m objectAt: 1 put: 5. #wrote] on: Error do: [:e | #refused]). "
                 "m := CompiledMethod basicNew: 8. "
                 "r add: ([m objectAt: 1 put: 64. m objectAt: 1] on: Error do: [:e | #refused]). "
                 "^r asArray printString",
                 "(refused 64 )");
    check_string("| keep | keep := OrderedCollection new. 1 to: 2000 do: [:i | | m | "
                 "m := CompiledMethod new: 7. "
                 "[m objectAt: 3 put: i] on: Error do: [:e | nil]. "
                 "keep add: m; add: (String new: 1)]. keep := nil. "
                 "Smalltalk garbageCollect. ^#survived",
                 "survived");

    /*
     *  INTERP-5.  The instantiation primitives run on receivers that are
     *  not classes -- withArgs:executeMethod: runs any method on anything.
     *  70 and 71 read a format out of whatever lay where field 2 would be
     *  and made an instance whose class was the receiver; 79 made a byte
     *  body for a pointer class.  Classes, metaclasses, Metaclass and an
     *  anonymous Behavior still instantiate.
     */
    check_string("| m m1 n r | m := Behavior compiledMethodAt: #basicNew. "
                 "m1 := Behavior compiledMethodAt: #basicNew:. "
                 "n := CompiledMethod class compiledMethodAt: #newMethod:header:. "
                 "r := OrderedCollection new. "
                 "r add: ([Object new withArgs: #() executeMethod: m. #made] "
                 "on: Error do: [:e | #refused]). "
                 "r add: ([(String new: 3) withArgs: #() executeMethod: m. #made] "
                 "on: Error do: [:e | #refused]). "
                 "r add: ([(Array with: nil with: nil with: 3) withArgs: #() "
                 "executeMethod: m. #made] on: Error do: [:e | #refused]). "
                 "r add: ([(Array with: nil with: nil with: 28672) withArgs: #(2) "
                 "executeMethod: m1. #made] on: Error do: [:e | #refused]). "
                 "r add: ([Array withArgs: #(0 0) executeMethod: n. #made] "
                 "on: Error do: [:e | #refused]). "
                 "r add: (Array withArgs: #() executeMethod: m) class name. "
                 "r add: (Array withArgs: #(2) executeMethod: m1) size. "
                 "r add: (Array class withArgs: #() executeMethod: m) class == Array class. "
                 "r add: (Metaclass withArgs: #() executeMethod: m) class == Metaclass. "
                 "r add: Behavior new new class class == Behavior. "
                 "r add: (CompiledMethod newMethod: 2 header: 2) class name. "
                 "^r asArray printString",
                 "(refused refused refused refused refused Array 2 true true true "
                 "CompiledMethod )");

    /*
     *  INTERP-2.  The indexing primitives took pointers-words-or-bytes
     *  from the class, and a class's format can change under instances
     *  that already exist.  A 3-byte instance whose class was given
     *  Array's format was indexed as three pointers -- `at: 3 put:' wrote
     *  eight bytes at offset 16 -- and given a word format, at twice its
     *  length.  The object's own header decides now.
     */
    check_string("| c b r | c := Object variableByteSubclass: #Bugs7bBytes "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs7b'. "
                 "b := c new: 3. r := OrderedCollection new. "
                 "c instVarAt: 3 put: (Array instVarAt: 3). "
                 "r add: b size. "
                 "r add: ([b at: 3 put: b. #wrote] on: Error do: [:e | #refused]). "
                 "r add: ([b at: 4] on: Error do: [:e | #refused]). "
                 "r add: (b at: 3 put: 200); add: (b at: 3). "
                 "c instVarAt: 3 put: (Float instVarAt: 3). "
                 "r add: b size. "
                 "r add: ([b at: 3 put: 65535. #wrote] on: Error do: [:e | #refused]). "
                 "r add: (b basicAt: 3). "
                 "^r asArray printString",
                 "(3 refused refused 200 200 3 refused 200 )");
    check_string("| c d keep r | c := Object variableByteSubclass: #Bugs7bB1 "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs7b'. "
                 "d := Object variableSubclass: #Bugs7bP1 "
                 "instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs7b'. "
                 "keep := (1 to: 50) collect: [:i | c new: 3]. c become: d. "
                 "r := keep collect: [:b | [b at: 3 put: b. #wrote] "
                 "on: Error do: [:e | #refused]]. "
                 "keep first at: 3 put: 9. "
                 "^{r asSet asArray. keep first at: 3. keep first size. "
                 "(String new: 2) hash isInteger} printString",
                 "((refused ) 9 3 true )");
}

/*
 *  Bugs07 round three, the library group: FILES-6b (tableNameIn: took
 *  the first FROM in the text), FILES-4 (a stream that wrote a page past
 *  the end could not see it), COMP-2 (file out of a class with the
 *  loader's synthesized `new'), and the portable halves of the two
 *  Windows-only findings, KERNA-3 and FILES-7, which are checked in C by
 *  tests/unit/test_port.c.
 */
static void
test_bugs7c_lib(void)
{
    const char *db = st_test_path("bugs7c-files6b.db");
    char        expression[4096];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  FILES-6b: the FROM is the one outside every parenthesis.  Before:
     *  `('b' nil 'b' 'a' nil 'a' 'a' nil nil nil nil)' -- a subquery in
     *  the select list named the table, `extract(year from d)' and a FROM
     *  inside a string literal hid it, and a WITH's inner FROM was taken
     *  for the outer one.  A subquery in the FROM, a
     *  join, an alias and a set operation are still no single table; a
     *  parenthesis inside a string literal is not one.
     */
    check_string("| c | c := DbCommand new. ^({"
                 "'select (select max(x) from b where b.k = a.k) as m, id from a'. "
                 "'select extract(year from d) as y, id from a'. "
                 "'with x as (select id from b where id > 0) select * from x'. "
                 "'select id from a where id in (select id from b)'. "
                 "'select * from (select * from b) t'. "
                 "'select count(*) from a where id > 0'. "
                 "'select '')'' as p, id from a where id = 1'. "
                 "'select ''x from y'' as t, id from a'. "
                 "'select * from a join b on a.id = b.id'. 'select * from a x'. "
                 "'select * from a where id in (select id from b union select id from c)'} "
                 "collect: [:each | c tableNameIn: each]) printString",
                 "('a' 'a' nil 'a' nil 'a' 'a' 'a' nil nil nil )");
    unlink(db);
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        /*  End to end: a row of a with a column computed from b, edited
         *  and written back.  Before, `UPDATE b SET name = ? WHERE id = ?'
         *  overwrote b's row with a's key: `(1 ('alice' 'ALICE2' ))'.  */
        snprintf(expression, sizeof expression,
                 "| c r out | c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "c execute: 'create table a (id integer primary key, name text)'. "
                 "c execute: 'create table b (id integer primary key, name text)'. "
                 "c execute: 'insert into a (id, name) values (1, ''alice'')'. "
                 "c execute: 'insert into b (id, name) values (1, ''bob'')'. c commit. "
                 "r := c fetchOne: 'select (select max(name) from b where b.id = a.id) as other, "
                 "id, name from a where id = 1'. "
                 "r at: 'name' put: 'ALICE2'. out := OrderedCollection new. "
                 "out add: r update. c commit. "
                 "out add: ((c fetchAll: 'select name from a union all select name from b') "
                 "collect: [:x | x at: 'name']) asArray. c close. ^out printString", db);
        check_string(expression, "an OrderedCollection(1 ('ALICE2' 'bob' ) )");
    } else
        printf("  skipped FILES-6b (Bugs07): no SQLITE3 driver\n");
    unlink(db);

    /*
     *  FILES-4: a page written past the end did not move the File's last
     *  page, so the stream that wrote it -- once it had moved back off
     *  that page -- measured and read the file as ending a page or more
     *  early.  A 513-byte file written at 2000, and a 1024-byte one (its
     *  end on a page boundary) written at 1600, each by a stream that is
     *  then reset and asked one thing: its size; its contentsOfEntireFile
     *  (the length, the zeros in the gap, the last three characters with
     *  a NUL shown as 0); atEnd after the first 1536 characters.  Then
     *  the size a new stream sees.  Each question on a fresh write,
     *  because a page turn at a full last page glues on the next page and
     *  hides the fault from whatever is asked after it.  Before:
     *  `(1536 1536 1023 '000' true 2003 1536 1536 512 '000' true 1603)'
     *  -- the last page, 'xyz' and all, invisible to its own writer.
     */
    {
        const char *f = st_test_path("bugs7c-files4.txt");

        snprintf(expression, sizeof expression,
                 "| f write r | f := '%s'. r := OrderedCollection new. "
                 "write := [:length :at :probe | | s answer | "
                 "s := FileStream fileNamed: f. s nextPutAll: (String new: length withAll: $a). "
                 "s close. s := FileStream oldFileNamed: f. s readWrite. s setToEnd. "
                 "s position: at. s nextPutAll: 'xyz'. s reset. answer := probe value: s. "
                 "s close. answer]. "
                 "#(#(513 2000) #(1024 1600)) do: [:each | | length at all | "
                 "length := each first. at := each last. "
                 "r add: (write value: length value: at value: [:s | s size]). "
                 "all := write value: length value: at value: [:s | s contentsOfEntireFile]. "
                 "r add: all size; add: ((all copyFrom: length + 1 to: (at min: all size)) "
                 "occurrencesOf: (Character value: 0)); "
                 "add: ((all copyFrom: all size - 2 to: all size) "
                 "collect: [:c | c = (Character value: 0) ifTrue: [$0] ifFalse: [c]]). "
                 "r add: (write value: length value: at value: [:s | s next: 1536. s atEnd]). "
                 "r add: (FileStream oldFileNamed: f) size]. ^r asArray printString", f);
        check_string(expression,
                     "(2003 2003 1487 'xyz' false 2003 1603 1603 576 'xyz' false 1603 )");
        unlink(f);
    }

    /*
     *  COMP-2: the loader's synthesized `new' was written with line feeds,
     *  which TextFileStream>>nextChunkPut: refuses, so `file out' of every
     *  class that has one raised partway through; and a file out stopped
     *  partway left the stream open and the file it was written over
     *  holding its new first pages in front of the old file's bytes.
     */
    {
        const char *dir = st_test_path("bugs7c-comp2");
        char        sub[1024];
        static const char *const made[] = {
            "TestSuite.st", "TestSuite.st.part", "Bugs7cLF.st", "Bugs7cLF.st.part",
            "Bugs7cLF-a.st", "Bugs7cLF-a.st.part", "Bugs7cLF-b.st", "Bugs7cLF-b.st.part",
        };
        size_t      i;

        mkdir(dir, 0755);
        /*
         *  The synthesized methods holding a line feed, and TestSuite --
         *  one of them -- filed out, with Disk pointed at a scratch
         *  directory, over an older 3,000-byte file of its name: the file
         *  is the new one, whole, and no .part file is left.  Before:
         *  `(153 refused false true false)' -- refused, and the old
         *  file's bytes left past the new first pages.
         */
        snprintf(expression, sizeof expression,
                 "| dir lf n old f r text | dir := '%s'. lf := Character value: 10. n := 0. "
                 "Smalltalk allClassesDo: [:k | | s | (k class includesSelector: #new) ifTrue: "
                 "[s := k class sourceCodeAt: #new. ((s includesSubstring: "
                 "'Synthesized by the loader') and: [s includes: lf]) ifTrue: [n := n + 1]]]. "
                 "f := FileStream fileNamed: dir, '/TestSuite.st'. "
                 "f nextPutAll: (String new: 3000 withAll: $p). f close. old := Disk. "
                 "[Smalltalk at: #Disk put: (old directoryNamed: dir). "
                 "r := [TestSuite fileOut. #written] on: Error do: [:e | e return: #refused]] "
                 "ensure: [Smalltalk at: #Disk put: old]. "
                 "text := (FileStream oldFileNamed: dir, '/TestSuite.st') contentsOfEntireFile. "
                 "^{n. r. (text includesSubstring: 'pppp') not. "
                 "text includesSubstring: '^super new initialize'. "
                 "Disk includesKey: dir, '/TestSuite.st.part'} printString", dir);
        check_string(expression, "(0 written true true false )");
        /*
         *  A file out that is still refused -- a literal holding a line
         *  feed, behind a method big enough that a page has been written
         *  before the refusal -- leaves an older file of the same name
         *  exactly as it was, no stream open and no .part file; as a class
         *  and as the protocol holding it, while the other protocol files
         *  out.  A first doIt makes the class and the older files.
         *  Before: `(refused refused written false true 2 false true)' --
         *  the class's old file damaged (the protocol's had no page written
         *  yet) and both streams left open.
         */
        snprintf(expression, sizeof expression,
                 "| dir lf put c | dir := '%s'. lf := Character value: 10. "
                 "put := [:name :char | | f | f := FileStream fileNamed: dir, '/', name. "
                 "f nextPutAll: (String new: 3000 withAll: char). f close]. "
                 "put value: 'Bugs7cLF.st' value: $q. put value: 'Bugs7cLF-b.st' value: $r. "
                 "Object subclass: #Bugs7cLF instanceVariableNames: '' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs7c'. c := Smalltalk at: #Bugs7cLF. "
                 "c compile: 'one \"', (String new: 1500 withAll: $x), '\" ^1' "
                 "classified: 'a' notifying: nil. "
                 "c compile: 'lf ^''a', (String with: lf), 'b''' classified: 'b' notifying: nil. "
                 "^c name", dir);
        check_string(expression, "Bugs7cLF");
        snprintf(expression, sizeof expression,
                 "| dir old c refs before r same | dir := '%s'. r := OrderedCollection new. "
                 "c := Smalltalk at: #Bugs7cLF. "
                 "same := [:name :char | (FileStream oldFileNamed: dir, '/', name) "
                 "contentsOfEntireFile = (String new: 3000 withAll: char)]. "
                 "refs := FileDirectory classPool at: #ExternalReferences. before := refs size. "
                 "old := Disk. "
                 "[Smalltalk at: #Disk put: (old directoryNamed: dir). "
                 "#(nil 'b' 'a') do: [:each | r add: ([each isNil ifTrue: [c fileOut] "
                 "ifFalse: [c fileOutCategory: each]. #written] "
                 "on: Error do: [:e | e return: #refused])]] "
                 "ensure: [Smalltalk at: #Disk put: old]. "
                 "r add: (same value: 'Bugs7cLF.st' value: $q); "
                 "add: (same value: 'Bugs7cLF-b.st' value: $r); add: refs size - before; "
                 "add: (#('Bugs7cLF.st.part' 'Bugs7cLF-b.st.part' 'Bugs7cLF-a.st.part') "
                 "anySatisfy: [:each | Disk includesKey: dir, '/', each]); "
                 "add: (((FileStream oldFileNamed: dir, '/Bugs7cLF-a.st') contentsOfEntireFile) "
                 "includesSubstring: 'one \"xxx'). "
                 "c removeFromSystem. ^r asArray printString", dir);
        check_string(expression, "(refused refused written true true 0 false true )");
        for (i = 0; i < sizeof made / sizeof made[0]; i++) {
            snprintf(sub, sizeof sub, "%s/%s", dir, made[i]);
            unlink(sub);
        }
        rmdir(dir);
    }

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 3: the VM group's findings.
 */
static void
test_bugs7c_vm(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  INTERP-1b.  objectAt: answered whatever word was in a method's slot,
     *  and reached every whole oop of the body.  A fresh `basicNew: 8'
     *  answered oop 0 from its header, a fresh newMethod:header: answered
     *  zeros for its literals (printing them segfaulted), and a slot past
     *  the literal frame -- which no collection counts -- was written,
     *  freed under the method and read back.  Now: the header and the
     *  literal frame only, literals start as nil, a word that is neither a
     *  SmallInteger nor an object is refused, and a header keeps its
     *  literal count.
     */
    check_string("| r m | r := OrderedCollection new. "
                 "r add: ([(CompiledMethod basicNew: 8) objectAt: 1] "
                 "on: Error do: [:e | #refused]). "
                 "r add: ([(CompiledMethod new: 16) objectAt: 2] "
                 "on: Error do: [:e | #refused]). "
                 "r add: (CompiledMethod newMethod: 8 header: 2) literals. "
                 "m := CompiledMethod newMethod: 64 header: 2. "
                 "r add: ([m objectAt: 4 put: 'abc' copy. #wrote] "
                 "on: Error do: [:e | #refused]). "
                 "r add: ([m objectAt: 4] on: Error do: [:e | #refused]). "
                 "r add: (m objectAt: 3 put: 7); add: (m literalAt: 2). "
                 "r add: ([m objectAt: 1 put: 5. #wrote] on: Error do: [:e | #refused]). "
                 "r add: ([m objectAt: 1 put: #(2). #wrote] on: Error do: [:e | #refused]). "
                 "r add: (m objectAt: 1 put: 66); add: m numLiterals. "
                 "m at: 16 put: 1. "
                 "r add: ([m objectAt: 2] on: Error do: [:e | #refused]). "
                 "m objectAt: 2 put: #x. r add: (m objectAt: 2). "
                 "^r asArray printString",
                 "(refused refused (nil nil ) refused refused 7 7 refused refused "
                 "66 2 refused x )");
    /*
     *  The store past the frame, then a collection, then the read: the
     *  read segfaulted.  The store is refused now, so there is nothing to
     *  read back.
     */
    check_string("| m s | m := CompiledMethod newMethod: 64 header: 2. "
                 "s := String new: 5. "
                 "[m objectAt: 6 put: s] on: Error do: [:e | nil]. s := nil. "
                 "Smalltalk garbageCollect. "
                 "^([m objectAt: 6] on: Error do: [:e | #refused]) printString",
                 "refused");
    /*
     *  A copied method's frame is copied as bytes, so the copy's literals
     *  are counted by nobody; literalAt:put: on the copy released a count
     *  the copy never had, the original's only literal was freed, and the
     *  original then answered with whatever had the entry next.
     */
    check_string("Object compile: 'zzB7cLit ^#(1 2 3 $a 4.5) , #(9)'. "
                 "^[| c keep | "
                 "c := (Object compiledMethodAt: #zzB7cLit) shallowCopy. "
                 "1 to: c numLiterals do: [:i | c literalAt: i put: nil]. "
                 "keep := (1 to: 3000) collect: [:i | Array new: 5]. "
                 "Smalltalk garbageCollect. "
                 "nil zzB7cLit printString] "
                 "ensure: [Object removeSelector: #zzB7cLit]",
                 "(1 2 3 $a 4.5 9 )");
}

/*
 *  Bugs07, round 3: the GUI group's findings that one process can show.
 *  The thread-safety halves are in test_serve_faults.c (bugs7c_gui),
 *  since they need workers.
 */
static void
test_bugs7c_gui(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  GUI-4.  valueAt: and valueAt:put: no longer go through one shared
     *  1x1 Form.  What one process can see of that: valueAt: of a point
     *  outside the form answered whatever the shared pixel held from the
     *  call before -- 1 after reading a black pixel anywhere -- and reads
     *  0 now; and the pixel accessors still read and write the right bit
     *  of the right word, inside the form and on a word boundary.
     */
    check_string("| f g r | f := Form extent: 8@8. f black. "
                 "g := Form extent: 20@3. r := OrderedCollection new. "
                 "r add: (f valueAt: 3@3). r add: (f valueAt: 20@20). "
                 "r add: (f valueAt: -1@0). "
                 "g valueAt: 17@2 put: 1. g valueAt: 15@1 put: 1. "
                 "g valueAt: 40@1 put: 1. "
                 "r add: ((g bits asArray collect: [:w | w printString: 16]) "
                 "inject: '' into: [:a :b | a, b, ' ']). "
                 "r add: (g valueAt: 17@2). r add: (g valueAt: 16@2). "
                 "g valueAt: 17@2 put: 0. r add: (g valueAt: 17@2). "
                 "^r asArray printString",
                 "(1 0 0 '0 0 1 0 0 4000 ' 1 0 0 )");

    /*
     *  GUI-1.  A Form copied onto itself, along the same rows, rightward,
     *  within one destination word: checkOverlap swapped the two edge
     *  masks after they had been folded into one, the merge mask became 0
     *  and the blit did nothing.  The audit's two cases first -- a 4-pixel
     *  slide by one in a 16-wide form, and a 4x2 black form magnified by 2
     *  -- then what Form builds on such a copy: shapeFill: spreading right
     *  of its seed to an outline at column 5, and reflect: 1@0 and
     *  rotateBy: 2 at the widths that were wrong, against the pixels.
     *  Before: `F000', `10101010', `E400' and false.
     */
    check_string("| r f g s | r := OrderedCollection new. "
                 "f := Form extent: 16@1. f bits at: 1 put: 16rF000. "
                 "f copy: (1@0 extent: 4@1) from: 0@0 in: f rule: 3. "
                 "r add: ((f bits at: 1) printString: 16). "
                 "g := (Form extent: 4@2) black; yourself. g := g magnifyBy: 2@2. "
                 "s := WriteStream on: String new. "
                 "0 to: 7 do: [:x | s print: (g valueAt: x@0)]. r add: s contents. "
                 "f := Form extent: 8@8. 0 to: 7 do: [:y | f valueAt: 5@y put: 1]. "
                 "f shapeFill: Form black interiorPoint: 2@2. "
                 "r add: (f bits asArray asSet asArray collect: [:w | w printString: 16]). "
                 "^r asArray printString",
                 "('F800' '11111111' ('FC00' ) )");
    check_string("| ok | ok := true. "
                 "#(7 8 15 16 31 32) do: [:w | | src rh r2 | "
                 "src := Form extent: w@3. "
                 "0 to: w - 1 do: [:x | 0 to: 2 do: [:y | "
                 "(x * 7 + (y * 3)) \\\\ 5 < 2 ifTrue: [src valueAt: x@y put: 1]]]. "
                 "rh := src reflect: 1@0. r2 := src rotateBy: 2. "
                 "0 to: w - 1 do: [:x | 0 to: 2 do: [:y | "
                 "(rh valueAt: x@y) = (src valueAt: (w - 1 - x)@y) ifFalse: [ok := false]. "
                 "(r2 valueAt: x@y) = (src valueAt: (w - 1 - x)@(2 - y)) "
                 "ifFalse: [ok := false]]]]. ^ok printString",
                 "true");

    /*
     *  And every self-copy along one row of a two-word form -- each source
     *  x, destination x and width that fits, left, right and in place --
     *  against the row worked out as an integer, under rule 3 (over) and
     *  rule 7 (under, the smear magnifyBy: and shapeFill: use).  The
     *  rightward one-word cases are the ones that failed, several
     *  thousand of these; all sixteen rules over two patterns were clean
     *  with the fix when it was made.
     */
    {
        static const char *const rules[][2] = {
            { "3", "16r9C5A3E71" },
            { "7", "16r0FF0A5C3" },
        };
        size_t  k;

        for (k = 0; k < sizeof rules / sizeof rules[0]; ++k) {
            char    text[2048];

            snprintf(text, sizeof text,
                "| f bad all row expected m s comb pat rule | "
                "bad := 0. all := 16rFFFFFFFF. rule := %s. pat := %s. "
                "0 to: 31 do: [:sx | 0 to: 31 do: [:dx | "
                "1 to: 32 - (sx max: dx) do: [:w | "
                "f := Form extent: 32@1. "
                "f bits at: 1 put: (pat bitShift: -16); at: 2 put: (pat bitAnd: 16rFFFF). "
                "f copy: (dx@0 extent: w@1) from: sx@0 in: f rule: rule. "
                "row := ((f bits at: 1) bitShift: 16) + (f bits at: 2). "
                "m := ((1 bitShift: w) - 1) bitShift: 32 - dx - w. "
                "s := ((pat bitShift: sx + w - 32) bitAnd: (1 bitShift: w) - 1) "
                "bitShift: 32 - dx - w. "
                "comb := rule = 3 ifTrue: [s] ifFalse: [s bitOr: pat]. "
                "expected := (pat bitAnd: (m bitXor: all)) bitOr: (comb bitAnd: m). "
                "row = expected ifFalse: [bad := bad + 1]]]]. "
                "^bad printString", rules[k][0], rules[k][1]);
            check_string(text, "0");
        }
    }

    /*
     *  GUI-5.  The Debugger's step and send are ContextPart>>step, the
     *  bytecode dispatch with the context as its client, and the dispatch
     *  stopped at 1983's opcodes: the first block in the method stepped
     *  raised `unusedBytecode'.  The audit's three steps over a collect:
     *  first -- before, `unusedBytecode' on the third.
     */
    check_string("| ctx r | Object compile: 'bugs7cStep ^#(1 2 3) collect: "
                 "[:x | x + 1]' classified: #probe. "
                 "ctx := MethodContext sender: nil receiver: 3 "
                 "method: (Object compiledMethodAt: #bugs7cStep) arguments: #(). "
                 "r := [ctx step. ctx step. ctx step. #stepped] "
                 "on: Error do: [:e | e messageText]. "
                 "Object removeSelector: #bugs7cStep. ^r",
                 "stepped");

    /*
     *  Then what the simulator has to do with what it now decodes: make a
     *  closure and run it -- value:, value:value:, valueWithArguments:,
     *  and the closures collect:, detect: and do: run, one of them
     *  writing an outer temporary through its vector -- build a brace
     *  array, and refuse a block holding a ^, which 1983 refused too.
     *  Before, `unusedBytecode', and [3 + 4] alone was never answered: the
     *  simulator's primitive test read a 64-bit method's flags as
     *  negative, so no primitive ran and SmallInteger>>+ was simulated
     *  into its fallback for ever.
     */
    check_string("| sim | sim := [:b | [ContextPart runSimulated: b] "
                 "on: Error do: [:e | e messageText]]. "
                 "^{sim value: [3 + 4]. "
                 "sim value: [#(1 2 3) collect: [:x | x + 1]]. "
                 "sim value: [#(1 2 3) detect: [:x | x > 1]]. "
                 "sim value: [| t | t := 0. #(1 2 3) do: [:x | t := t + x]. t]. "
                 "sim value: [{1. 2. 3 + 4}]. "
                 "sim value: [[:a :b | a + b] value: 3 value: 4]. "
                 "sim value: [[:a | a * 2] valueWithArguments: #(21)]. "
                 "sim value: [^3]. "
                 "[^3] hasMethodReturn. [3] hasMethodReturn} printString",
                 "(7 (2 3 4 ) 2 6 (1 2 7 ) 7 42 "
                 "'simulation of blocks with ^ can run loose' true false )");

    /*
     *  An exception handled inside the simulation leaves through return:
     *  or resume:, primitives 246 and 247, which run for real refuse a
     *  context on no real stack; an ensure: block runs on the way out;
     *  and a ^ in a closure inside a method returns from that method,
     *  through its ensure:, not to the block's caller.
     */
    check_string("| sim r | sim := [:b | [ContextPart runSimulated: b] "
                 "on: Error do: [:e | e messageText]]. "
                 "Object compile: 'bugs7cOut: log #(1 2) do: [:x | "
                 "[^x] ensure: [log add: #ran]]. ^0' classified: #probe. "
                 "r := {sim value: [[1/0] on: ZeroDivide do: [:e | e return: 5]]. "
                 "sim value: [[(Warning signal: #w) + 1] "
                 "on: Warning do: [:e | e resume: 6]]. "
                 "sim value: [| l | l := OrderedCollection new. "
                 "[l add: 1] ensure: [l add: 2]. l asArray]. "
                 "sim value: [| l | l := OrderedCollection new. "
                 "{nil bugs7cOut: l. l asArray}]}. "
                 "Object removeSelector: #bugs7cOut:. ^r printString",
                 "(5 7 (1 2 ) (1 (ran ) ) )");

    /*
     *  `send' steps INTO the block: each of collect:'s three value: calls
     *  is a simulated activation of the closure, which a step can stop in.
     *  And the instruction printer, the dispatch's third client, prints
     *  the closure instructions where it raised `unusedBytecode'.
     */
    check_string("| seen r home | seen := IdentitySet new. "
                 "home := thisContext method. "
                 "r := thisContext runSimulated: "
                 "[#(1 2 3) collect: [:x | x * 2]] "
                 "contextAtEachStep: [:c | (c method == home "
                 "and: [(c instVarAt: 5) notNil "
                 "and: [(c instVarAt: 5) numArgs = 1]]) ifTrue: [seen add: c]]. "
                 "^{r. seen size} printString",
                 "((2 4 6 ) 3 )");
    check_string("| s r | Object compile: 'bugs7cRemote | t | t := 0. "
                 "#(1 2) do: [:x | t := t + x]. ^t' classified: #probe. "
                 "s := (Object compiledMethodAt: #bugs7cRemote) symbolic. "
                 "r := #('push: (Array new: 1)' 'storeIntoTemp: 0 inVectorAt: 0' "
                 "'closureNumCopied: 1 numArgs: 1' "
                 "'pushTemp: 0 inVectorAt: 1') "
                 "collect: [:each | s includesSubstring: each]. "
                 "Object removeSelector: #bugs7cRemote. ^r printString",
                 "(true true true true )");
}

/*
 *  Bugs07 round 3, NET.  NET-4: JSONParser took any bytes inside a string
 *  -- a Latin-1 FF, the overlong C0 80, the encoded surrogate ED A0 80,
 *  F4 90 80 80 past U+10FFFF -- and JSONWriter refused every one of them,
 *  so a value was accepted on the way in and unwritable on the way out:
 *  in the demo, one phone record holding FF made getRecords answer `The
 *  reply could not be written as JSON.' to every user.  The parser now
 *  holds a string's bytes to the writer's rule, stated once
 *  (JSONWriter class>>utf8LengthOf:then:), and RestDispatcher holds a
 *  multipart form's fields to it too.  Before: every refusal below was
 *  `taken'.
 */
static void
test_bugs7c_net(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  What the writer refuses, the parser refuses: in a value, in a name,
     *  and cut short by the closing quote or the end of the text.  */
    check_string("| r doc | r := OrderedCollection new. "
                 "#(#(255) #(192 128) #(193 191) #(224 128 128) #(237 160 128) #(237 191 191) "
                 "#(240 143 191 191) #(244 144 128 128) #(245 128 128 128) #(195) #(128) "
                 "#(226 130) #(240 159 152)) do: [:bytes | "
                 "doc := String new: bytes size + 2. doc at: 1 put: $\". doc at: doc size put: $\". "
                 "1 to: bytes size do: [:i | doc at: i + 1 put: (Character value: (bytes at: i))]. "
                 "r add: ([JSONParser parse: doc. #taken] on: JSONError do: [:e | #refused]). "
                 "r add: ([JSONParser parse: '{', doc, ': 1}'. #taken] on: JSONError do: [:e | #refused])]. "
                 "r add: ([JSONParser parse: (String with: $\" with: (Character value: 195))] "
                 "on: JSONError do: [:e | #refused]). "
                 "^(r asSet asArray) printString",
                 "(refused )");
    check_string("^([JSONParser parse: (String with: $\" with: (Character value: 255) with: $\")] "
                 "on: JSONError do: [:e | e messageText])",
                 "the byte FF does not begin a UTF-8 sequence there, and UTF-8 is the only "
                 "encoding JSON has at character 2");
    /*  And what the writer writes, the parser reads, and the two agree
     *  byte for byte: the edges of each length, U+FFFF and U+10FFFF.  */
    check_string("^(#(#(194 128) #(195 169) #(223 191) #(224 160 128) #(226 130 172) #(237 159 191) "
                 "#(238 128 128) #(239 191 191) #(240 144 128 128) #(240 159 152 128) "
                 "#(244 143 191 191)) collect: [:bytes | | doc | "
                 "doc := String new: bytes size + 2. doc at: 1 put: $\". doc at: doc size put: $\". "
                 "1 to: bytes size do: [:i | doc at: i + 1 put: (Character value: (bytes at: i))]. "
                 "(JSONParser parse: doc) asJsonString = doc]) printString",
                 "(true true true true true true true true true true true )");
    /*  The rule is one rule: every lead byte against the second bytes at
     *  the edges of every range, written and read.  */
    check_string("| bad | bad := 0. 128 to: 255 do: [:a | #(0 127 128 143 144 159 160 191 192 255) do: [:b | | s w p | "
                 "s := String with: (Character value: a) with: (Character value: b) "
                 "with: (Character value: 128) with: (Character value: 128). "
                 "w := [JSONWriter write: s. true] on: JSONError do: [:e | false]. "
                 "p := [JSONParser parse: '\"', s, '\"'. true] on: JSONError do: [:e | false]. "
                 "w = p ifFalse: [bad := bad + 1]]]. ^bad printString",
                 "0");

    /*  A JSON body with such a string is refused as malformed, at the
     *  request that carried it; so is a form field, by the other road.  */
    check_string("| crlf body r | crlf := String with: (Character value: 13) "
                 "with: (Character value: 10). "
                 "body := '{\"_class\": \"services.Crud\", \"_method\": \"addRecord\", \"firstName\": \"Mallory', "
                 "(String with: (Character value: 255)), '\"}'. "
                 "r := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, "
                 "'Content-Type: application/json', crlf, "
                 "'Content-Length: ', body size printString, crlf, crlf, body. "
                 "^(RestDispatcher new handle: r) body",
                 "{\"_Success\":false,\"_ErrorCode\":-1,\"_ErrorMessage\":\"Invalid JSON format\"}");
    check_string("| crlf body r f | crlf := String with: (Character value: 13) "
                 "with: (Character value: 10). "
                 "f := [:value | body := '--b', crlf, "
                 "'Content-Disposition: form-data; name=\"firstName\"', crlf, crlf, "
                 "value, crlf, '--b--', crlf. "
                 "r := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, "
                 "'Content-Type: multipart/form-data; boundary=b', crlf, "
                 "'Content-Length: ', body size printString, crlf, crlf, body. "
                 "[(RestDispatcher new injsonFrom: r) at: 'firstName'] on: JSONError do: [:e | #refused]]. "
                 "^{f value: 'SMallory', (String with: (Character value: 255)). "
                 "f value: 'SMallory', (String with: (Character value: 195) with: (Character value: 169))} "
                 "printString",
                 "(refused 'Mallory\303\251' )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round 4, KERNA.  Image-side, in-process doIts.
 */
static void
test_bugs7d_kerna(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNA-2.  An insertion into the middle of an OrderedCollection, and
     *  so every SortedCollection>>add: of data not already in order, moved
     *  the elements on the nearer side of the slot one basicAt:put: at a
     *  time, and slid the whole collection from one end of its Array to
     *  the other whenever the side it needed was full: ten thousand random
     *  adds took 18 seconds where asSortedCollection of the same numbers
     *  took 0.2.  Removing from the middle moved the tail the same way.
     *  The elements move with primitive 105 now, which counts a pointer
     *  object's indices past its named instance variables.
     *
     *  The first three are trip-wires on this harness's budget of twenty
     *  million bytecodes: each needed hundreds of millions before (five
     *  thousand random adds, five thousand removals from the middle of ten
     *  thousand, five thousand insertions at the middle), and each is a
     *  few million now.
     */
    check_boolean("| r a s | a := OrderedCollection new. r := 12345. "
                  "1 to: 5000 do: [:i | r := r * 1103515245 + 12345 \\\\ 2147483648. "
                  "  a addLast: r \\\\ 100000]. "
                  "s := SortedCollection new. a do: [:x | s add: x]. "
                  "^s asArray = a asSortedCollection asArray", 1);
    check_boolean("| oc | oc := (1 to: 10000) asOrderedCollection. "
                  "5000 timesRepeat: [oc removeIndex: 2500]. "
                  "^oc asArray = ((1 to: 2499) asArray, (7500 to: 10000) asArray)", 1);
    check_string("| oc | oc := OrderedCollection new. "
                 "1 to: 5000 do: [:i | oc add: i beforeIndex: oc size // 2 + 1]. "
                 "^{oc size. oc first. oc last. oc at: 2500. oc at: 2501. "
                 "  oc inject: 0 into: [:a :x | a * 31 + x \\\\ 1000003]} printString",
                 "(5000 2 1 5000 4999 539145 )");

    /*
     *  Equal keys keep the order they were added in -- 1983's binary
     *  search puts a new element after every element its block calls
     *  equal, and asSortedCollection: sorts stably -- under a block of the
     *  caller's own, which is a named instance variable the moves must
     *  not reach: it is the same block afterwards.
     */
    check_boolean("| r a s blk | blk := [:p :q | p key >= q key]. "
                  "a := OrderedCollection new. r := 777. "
                  "1 to: 1500 do: [:i | r := r * 1103515245 + 12345 \\\\ 2147483648. "
                  "  a addLast: r \\\\ 50 -> i]. "
                  "s := SortedCollection sortBlock: blk. a do: [:x | s add: x]. "
                  "^s sortBlock == blk and: [(s asArray collect: [:p | p value]) "
                  "  = ((a asSortedCollection: blk) asArray collect: [:p | p value])]", 1);

    /*
     *  Every way in and out, against an Array that is rebuilt by copying
     *  for each step: two thousand random insertions by index, removals by
     *  index, both ends and remove:, at sizes that grow and shrink through
     *  several growths.  And after each step the slots outside
     *  firstIndex..lastIndex hold nil, which is what keeps a removed or
     *  moved element from being held by the collection.
     */
    check_string("| r c m bad next | c := OrderedCollection new. m := #(). r := 99. bad := 0. "
                 "next := [:k | r := r * 1103515245 + 12345 \\\\ 2147483648. r // 65536 \\\\ k]. "
                 "1 to: 2000 do: [:step | | op p | "
                 "  op := next value: (m size > 70 ifTrue: [4] ifFalse: [7]). "
                 "  (op >= 4 or: [m isEmpty]) "
                 "    ifTrue: [p := (next value: m size + 1) + 1. "
                 "      (op = 5 or: [op = 6]) "
                 "        ifTrue: [op = 5 ifTrue: [c addFirst: step. p := 1] "
                 "          ifFalse: [c addLast: step. p := m size + 1]] "
                 "        ifFalse: [c add: step beforeIndex: p]. "
                 "      m := (m copyFrom: 1 to: p - 1), (Array with: step), (m copyFrom: p to: m size)] "
                 "    ifFalse: [p := (next value: m size) + 1. "
                 "      op = 0 ifTrue: [(c removeIndex: p) = (m at: p) ifFalse: [bad := bad + 1]]. "
                 "      op = 1 ifTrue: [p := 1. c removeFirst]. "
                 "      op = 2 ifTrue: [p := m size. c removeLast]. "
                 "      op = 3 ifTrue: [c remove: (m at: p)]. "
                 "      m := (m copyFrom: 1 to: p - 1), (m copyFrom: p + 1 to: m size)]. "
                 "  c asArray = m ifFalse: [bad := bad + 1]. "
                 "  1 to: c basicSize do: [:i | "
                 "    ((i between: (c instVarAt: 1) and: (c instVarAt: 2)) or: [(c basicAt: i) isNil]) "
                 "      ifFalse: [bad := bad + 1]]]. "
                 "^{bad. c size = m size} printString",
                 "(0 true )");

    /*
     *  removeAllSuchThat: walks the Array behind the collection, and
     *  removeBasicIndex: moves whichever side of the gap is shorter now,
     *  not always the tail.  The block still sees every element once, in
     *  order, and the answer and the remainder are the two halves.
     */
    check_string("| c seen gone | c := (1 to: 30) asOrderedCollection. seen := OrderedCollection new. "
                 "gone := c removeAllSuchThat: [:x | seen addLast: x. x \\\\ 3 ~= 0]. "
                 "^{seen asArray = (1 to: 30) asArray. gone asArray. c asArray} printString",
                 "(true (1 2 4 5 7 8 10 11 13 14 16 17 19 20 22 23 25 26 28 29 ) "
                 "(3 6 9 12 15 18 21 24 27 30 ) )");

    /*
     *  Primitive 105 on pointer objects counts from the first indexed
     *  field: an OrderedCollection's firstIndex and lastIndex are not
     *  slots 1 and 2 of it, as receiver or as replacement, and an object
     *  with named fields and no indexed ones -- a Point -- has no range to
     *  write; the primitive refuses and leaves it as it was.  Before, the
     *  first wrote over firstIndex and lastIndex and the last over x.
     */
    check_string("| oc a p r | Object compile: 'b7dReplace: s to: e with: x startingAt: f "
                 "<primitive: 105> ^#refused'. "
                 "oc := OrderedCollection new: 4. "
                 "r := {oc instVarAt: 1. oc instVarAt: 2}. "
                 "oc b7dReplace: 1 to: 3 with: #(7 8 9) startingAt: 1. "
                 "a := Array new: 2. a b7dReplace: 1 to: 2 with: oc startingAt: 2. "
                 "p := 3 @ 4. "
                 "r := {r = {oc instVarAt: 1. oc instVarAt: 2}. oc basicAt: 1. oc basicAt: 3. a. "
                 "  p b7dReplace: 1 to: 1 with: #(5) startingAt: 1. p}. "
                 "Object removeSelector: #b7dReplace:to:with:startingAt:. ^r printString",
                 "(true 7 9 (8 9 ) refused 3@4 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 4: the GUI group's findings.
 *
 *  GUI-6.  With closures a block runs in a MethodContext of its own whose
 *  method is the home method, and MethodContext>>restart read only the
 *  method: restarting a block's frame put its pc at the METHOD's first
 *  bytecode, and the frame, resumed, ran the whole method with the block's
 *  argument where the method's first temporary belongs -- the audit's
 *  probe sent `add: #method' to the 1 the block was given, and its log
 *  came back (method block ).  The Debugger's restart and an accepted edit
 *  both went that way, because it told a block's frame by its class.
 */
static void
test_bugs7d_gui(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*  The audit's probe: a process stopped inside a block, the block's
     *  frame restarted and the process resumed.  The block runs again
     *  from its start and stops again; and its frame prints as a block's.  */
    check_string("| log p ctx s | "
                 "Object compile: 'zzB7dRestart: log log add: #method. "
                 "#(1) do: [:x | log add: #block. Processor activeProcess suspend. "
                 "log add: #after]. log add: #done' classified: #probe. "
                 "^[log := OrderedCollection new. "
                 "p := [nil zzB7dRestart: log] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. "
                 "ctx := p suspendedContext. s := ctx printString. ctx restart. "
                 "p resume. (Delay forMilliseconds: 30) wait. p terminate. "
                 "s, ' ', log asArray printString] "
                 "ensure: [Object removeSelector: #zzB7dRestart:]",
                 "[] in UndefinedObject(Object)>>zzB7dRestart: (method block block )");

    /*  What a block's frame starts with: its copied values, re-stored from
     *  the closure (here overwritten before the restart); a temporary it
     *  shares with its method, through the vector, which the restart
     *  leaves alone; and an inner block's own temporary, nil again.  */
    check_string("| run | "
                 "Object compile: 'zzB7dCopied: log | k | k := 10. #(1) do: [:x | "
                 "log add: x + k. Processor activeProcess suspend]' classified: #probe. "
                 "Object compile: 'zzB7dRemote: log | n | n := 0. #(1) do: [:x | "
                 "n := n + 1. log add: n. Processor activeProcess suspend]' classified: #probe. "
                 "Object compile: 'zzB7dNested: log #(1) do: [:x | #(5) do: [:y | | t | "
                 "log add: x + y; add: t. t := 7. Processor activeProcess suspend]]' "
                 "classified: #probe. "
                 "run := [:sel :tweak | | log p ctx | log := OrderedCollection new. "
                 "p := [nil perform: sel with: log] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. "
                 "ctx := p suspendedContext. tweak value: ctx. ctx restart. "
                 "p resume. (Delay forMilliseconds: 30) wait. p terminate. log asArray]. "
                 "^[(Array with: (run value: #zzB7dCopied: value: [:c | c tempAt: 2 put: 99]) "
                 "with: (run value: #zzB7dRemote: value: [:c | ]) "
                 "with: (run value: #zzB7dNested: value: [:c | ])) printString] "
                 "ensure: [#(zzB7dCopied: zzB7dRemote: zzB7dNested:) do: [:s | "
                 "Object removeSelector: s]]",
                 "((11 11 ) (1 2 ) (6 nil 6 nil ) )");

    /*  A new method cannot go into a block's frame; restartWith: refuses.  */
    check_string("| p ctx | "
                 "Object compile: 'zzB7dWith #(1) do: [:x | "
                 "Processor activeProcess suspend]' classified: #probe. "
                 "^[p := [nil zzB7dWith] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. ctx := p suspendedContext. "
                 "[ctx restartWith: (Object compiledMethodAt: #zzB7dWith). #taken] "
                 "on: Error do: [:e | e messageText]] "
                 "ensure: [p terminate. Object removeSelector: #zzB7dWith]",
                 "a block's frame cannot be restarted with a new method; "
                 "restart the method it was written in");

    /*
     *  The Debugger's revertBlock, which an accepted edit goes through:
     *  a block's frame reverts to its method's frame below it, after the
     *  question 1983 asked (answered yes here); a block whose method has
     *  returned -- the bottom of a forked process -- is refused with a
     *  notifier; a method's frame is left as it is with no question.
     *  Headless, confirm: and notify: are Warnings, and resume: true is
     *  the answer.  Each is (answer, the frame selected afterwards is the
     *  one expected, questions asked).  Before: (true false 0) for the
     *  block -- passed through as a method's.
     */
    check_string("| run | "
                 "Object compile: 'zzB7dRevert #(1) do: [:x | "
                 "Processor activeProcess suspend]' classified: #probe. "
                 "run := [:body :pick :want | | p ctx d n answer | n := 0. "
                 "p := body newProcess. p resume. (Delay forMilliseconds: 30) wait. "
                 "ctx := pick value: p suspendedContext. "
                 "d := Debugger new process: p context: ctx interrupted: true. "
                 "d openInspectors. "
                 "d instVarAt: (Debugger allInstVarNames indexOf: 'context') put: ctx. "
                 "answer := [d revertBlock] on: Warning do: [:w | n := n + 1. w resume: true]. "
                 "p terminate. "
                 "Array with: answer with: d context == (want value: ctx) with: n]. "
                 "^[(Array "
                 "with: (run value: [nil zzB7dRevert] value: [:c | c] "
                 "value: [:c | c sender sender]) "
                 "with: (run value: [Processor activeProcess suspend] value: [:c | c] "
                 "value: [:c | c]) "
                 "with: (run value: [nil zzB7dRevert] value: [:c | c sender sender] "
                 "value: [:c | c])) printString] "
                 "ensure: [Object removeSelector: #zzB7dRevert]",
                 "((true true 1 ) (false true 1 ) (true true 0 ) )");

#ifdef ST_HAVE_SDL3
    /*
     *  GUI-2.  The window sent a key's unshifted layout code and the image
     *  applied Shift through a US map, so only a US layout typed what it
     *  said: AltGr was not a modifier anything knew, and AltGr-8 on a German
     *  keyboard -- `[' -- typed 8; Shift-8 -- `(' -- typed `*'; the keypad,
     *  Enter included, typed nothing.  Characters now come from the window
     *  system's text, which has the layout applied, and the key that typed
     *  one is not sent.
     *
     *  Driven here through the translation the pump runs -- each key as a
     *  German window system on X11 delivers it: the key going down with its
     *  modifiers, the text it typed, the key coming up -- and read back as
     *  the IMAGE decodes it, through the real input process and keyboard
     *  map.  Before (the same events through the old translation):
     *  `*89<70q+&a' -- the key under each character, shifted the US way --
     *  then control-q for the Windows AltGr, and nothing at all for
     *  AltGr-sharp-s, the keypad's 1 or its Enter; the shift case below
     *  typed `*' and the keypad's 4 did not move the caret.
     */
    {
        static const struct {
            uint32_t    key;
            unsigned    mod;
            const char *text;
        } typed[] = {
            { '8',          SDL_KMOD_LSHIFT,    "("  },     /*  Shift-8  */
            { '8',          SDL_KMOD_MODE,      "["  },     /*  AltGr-8  */
            { '9',          SDL_KMOD_MODE,      "]"  },
            { '<',          SDL_KMOD_MODE,      "|"  },
            { '7',          SDL_KMOD_MODE,      "{"  },
            { '0',          SDL_KMOD_MODE,      "}"  },
            { 'q',          SDL_KMOD_MODE,      "@"  },
            { 0xDF,         SDL_KMOD_MODE,      "\\" },   /*  AltGr-sharp s  */
            { '+',          SDL_KMOD_MODE,      "~"  },
            { 0xDF,         0,                  "\303\237" },  /*  sharp s itself  */
            { '7',          SDL_KMOD_LSHIFT,    "/"  },
            { SDLK_KP_1,    SDL_KMOD_NUM,       "1"  },
            { SDLK_KP_ENTER, SDL_KMOD_NUM,      NULL },
            { 'a',          0,                  "a"  },
        };
        unsigned    i;

        evaluate("[Sensor keyboardPressed] whileTrue: [Sensor keyboard]. ^1");
        for (i = 0; i < sizeof typed / sizeof typed[0]; ++i) {
            int shifted = (typed[i].mod & SDL_KMOD_LSHIFT) != 0;

            if (shifted)
                GFX_key_event(1, SDLK_LSHIFT, SDL_KMOD_LSHIFT);
            GFX_key_event(1, typed[i].key, typed[i].mod);
            if (typed[i].text)
                GFX_text_event(typed[i].text, typed[i].mod);
            GFX_key_event(0, typed[i].key, typed[i].mod);
            if (shifted)
                GFX_key_event(0, SDLK_LSHIFT, 0);
        }
        /*  Windows reports AltGr as left control and right Alt.  */
        GFX_key_event(1, SDLK_LCTRL, SDL_KMOD_LCTRL);
        GFX_key_event(1, 'q', SDL_KMOD_LCTRL | SDL_KMOD_RALT);
        GFX_text_event("@", SDL_KMOD_LCTRL | SDL_KMOD_RALT);
        GFX_key_event(0, 'q', SDL_KMOD_LCTRL | SDL_KMOD_RALT);
        GFX_key_event(0, SDLK_LCTRL, 0);
        for (i = 0; i < 100 && GFX_event_pending(); ++i)
            evaluate("Processor yield. ^1");
        check_string("| s | s := WriteStream on: String new. "
                     "[Sensor keyboardPressed] whileTrue: [| c | c := Sensor keyboard. "
                     "c = Character cr ifTrue: [s nextPutAll: '<cr>'] ifFalse: [s nextPut: c]]. "
                     "^s contents",
                     "([]|{}@\\~/1<cr>a@");

        /*
         *  A shift held through a typed character is let go for it and
         *  pressed again, so the image still has it down afterwards; with
         *  Num Lock off a keypad digit is the editing key printed on it;
         *  and a control chord still goes as its key, control and all --
         *  Ctrl-W, the editor's delete-a-word, decodes to its 1983 code 145
         *  -- with the text a window system might also send for it dropped.
         */
        GFX_key_event(1, SDLK_LSHIFT, SDL_KMOD_LSHIFT);
        GFX_key_event(1, '8', SDL_KMOD_LSHIFT);
        GFX_text_event("(", SDL_KMOD_LSHIFT);
        GFX_key_event(0, '8', SDL_KMOD_LSHIFT);
        for (i = 0; i < 100 && GFX_event_pending(); ++i)
            evaluate("Processor yield. ^1");
        check_string("^Sensor leftShiftDown printString, ' ', Sensor keyboard printString",
                     "true $(");
        GFX_key_event(0, SDLK_LSHIFT, 0);
        GFX_key_event(1, SDLK_KP_4, 0);
        GFX_key_event(0, SDLK_KP_4, 0);
        GFX_key_event(1, SDLK_LCTRL, SDL_KMOD_LCTRL);
        GFX_key_event(1, 'w', SDL_KMOD_LCTRL);
        GFX_text_event("w", SDL_KMOD_LCTRL);
        GFX_key_event(0, 'w', SDL_KMOD_LCTRL);
        GFX_key_event(0, SDLK_LCTRL, 0);
        for (i = 0; i < 100 && GFX_event_pending(); ++i)
            evaluate("Processor yield. ^1");
        check_string("| r | r := OrderedCollection new. r add: Sensor leftShiftDown. "
                     "[Sensor keyboardPressed] whileTrue: [r add: Sensor keyboard asInteger]. "
                     "^r asArray printString",
                     "(false 152 145 )");
    }
#endif

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round 5, KERN.  Image-side, in-process doIts.
 */
static void
test_bugs7e_kern(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNB-6.  `e pass' of a resumable exception with no handler further
     *  out RETURNED the default action's value from the passing handler's
     *  on:do:, so the protected block stopped at the signal: `(h nil )'.
     *  Passing is declining, and with no handler at all the Warning is
     *  reported and signal answers nil to the block, which carries on --
     *  so the block carries on here too, and the on:do: answers the
     *  block's own value.  The second Warning is caught by the same
     *  handler, so passing put it back into service; the handler's
     *  ensure: runs as the resumption leaves it, before the block goes on.
     *  A non-resumable exception still returns from the on:do: (an Error's
     *  default action has unwound everything below it already).
     */
    check_string("| log r | log := OrderedCollection new. "
                 "r := [log add: (Warning signal: #p). log add: #continued. 7] "
                 "  on: Warning do: [:e | log add: #h. e pass]. "
                 "log add: r. ^log asArray printString",
                 "(h nil continued 7 )");
    check_string("| log r | log := OrderedCollection new. "
                 "r := [[log add: (Warning signal: #p). log add: (Warning signal: #q). "
                 "    log add: #continued. 7] ensure: [log add: #ens]] "
                 "  on: Warning do: [:e | [log add: e messageText. e pass] "
                 "    ensure: [log add: #hens]]. "
                 "log add: r. ^log asArray printString",
                 "(p hens nil q hens nil continued ens 7 )");
    check_string("| log r | log := OrderedCollection new. "
                 "r := [log add: (Warning signal: #p). log add: #continued. 7] "
                 "  on: Warning do: [:e | e messageText = #p ifTrue: [e resume: 5]. e pass]. "
                 "log add: r. "
                 "r := [log add: (Warning signal: #q). log add: #continued. 8] "
                 "  on: Warning do: [:e | e messageText = #p ifTrue: [e resume: 5]. e pass]. "
                 "log add: r. ^log asArray printString",
                 "(5 continued 7 nil continued 8 )");
    check_string("^{[1/0. 5] on: ZeroDivide do: [:e | e pass]. "
                 "  [[1/0. 5] on: ZeroDivide do: [:e | e pass]] "
                 "    on: ZeroDivide do: [:e | e return: 6]} printString",
                 "(nil 6 )");

    /*
     *  KERNB-7.  Pharo's Announcer isolates a failing subscriber with
     *  `on: UnhandledError fork: [:ex | ex pass]' inside a loop whose
     *  ifCurtailed: delivers to the subscribers left.  UnhandledError did
     *  not exist, so the guard was nil and the error reached the default
     *  action in the announcing process, which ran the ifCurtailed: from
     *  inside the report and then carried on into the loop again: s3
     *  twice and s2 past its error.  The loop is Pharo's, written out;
     *  the real Announcer, which is the pharo-announcements profile's, is
     *  driven in test_serve_faults.c (bugs7e_kern).  An Error is offered
     *  as an UnhandledError only when no handler takes it as itself, and
     *  the handler it reaches returns from its own on:do: and unwinds
     *  what is above it, its ensure: blocks included.
     */
    check_string("| log subs deliver | log := OrderedCollection new. "
                 "subs := {[log add: #s1]. [log add: #s2. 1/0. log add: #s2After]. "
                 "  [log add: #s3]}. "
                 "deliver := nil. deliver := [:start | start to: subs size do: [:i | "
                 "  [[(subs at: i) value] on: UnhandledError fork: [:ex | ex pass]] "
                 "    ifCurtailed: [deliver value: i + 1]]]. "
                 "deliver value: 1. log add: #returned. "
                 "(Delay forMilliseconds: 20) wait. ^log asArray printString",
                 "(s1 s2 s3 returned )");
    check_string("| log r | log := OrderedCollection new. "
                 "r := {[[1/0. 5] ensure: [log add: #ens]] "
                 "    on: UnhandledError do: [:u | log add: u exception class name. 7]. "
                 "  [[1/0] on: ZeroDivide do: [:e | #inner]] on: UnhandledError do: [:u | #outer]. "
                 "  [[1/0] on: UnhandledError do: [:u | #unhandled]] on: Error do: [:e | #error]. "
                 "  [[1/0] on: UnhandledError do: [:u | 1/0. #carriedOn]] "
                 "    on: UnhandledError do: [:u | #outerTook]. "
                 "  [nil foo. 6] on: UnhandledError do: [:u | u exception resume: 3]}. "
                 "^{r. log asArray} printString",
                 "((7 inner error outerTook 6 ) (ZeroDivide ens ) )");

    /*
     *  And the forked handler gets a copy of the exception that names no
     *  frame of the raising process: `ex pass' there walked that process's
     *  stack as it unwound and then tried to return to a frame on it,
     *  which failed with `a primitive has failed'.  pass with nothing
     *  further out now runs the default action and answers its value.
     */
    check_string("| log r | log := OrderedCollection new. "
                 "r := [1/0. 5] on: ZeroDivide fork: [:ex | "
                 "  log add: ex signalContext; add: ex handlerContext; "
                 "    add: ex messageText; add: ([ex pass] on: Error do: [:e | e messageText]); "
                 "    add: #after]. "
                 "(Delay forMilliseconds: 20) wait. ^{r. log asArray} printString",
                 "(nil (nil nil 'division by 0' nil after ) )");

    /*
     *  KERNA-4.  Interval>>last was still 1983's `stop - (stop - start \\
     *  step)', a different floating-point expression from the one do:,
     *  collect: and at: use since Bugs6 KERNA-2, so a Float or mixed
     *  Interval's last was not its last element, and the Interval did not
     *  include it: the audit's two, then a sweep over Fraction, Float and
     *  mixed bounds and steps (the audit's 1,500 found 35, all through
     *  last; these 300 found 5).  An empty Interval keeps 1983's answer.
     */
    check_string("| i j | i := 0.1 to: -8 by: -10. j := -1.56 to: 3 by: 20. "
                 "^{i last. i includes: i last. i last = (i at: i size). "
                 "(i indexOf: i last) = i size. j last. j last = j asArray last. "
                 "(1 to: 0) last. (5 to: 1) last. (1 to: 10 by: 3) last} printString",
                 "(0.1 true true true -1.56 true 0 1 10 )");
    check_integer("| r rnd bad | r := 4242. bad := 0. "
                  "rnd := [r := r * 1103515245 + 12345 \\\\ 2147483648. r]. "
                  "1 to: 300 do: [:k | | a b s i | "
                  "  a := rnd value \\\\ 2001 - 1000. b := rnd value \\\\ 401 - 200. "
                  "  s := rnd value \\\\ 39 - 19. s = 0 ifTrue: [s := 7]. "
                  "  k \\\\ 3 = 0 ifTrue: [a := a / 100.0. b := a + (b / 100.0). s := s / 10.0]. "
                  "  k \\\\ 3 = 1 ifTrue: [a := a / 7. b := a + (b / 7). s := s / 3]. "
                  "  k \\\\ 3 = 2 ifTrue: [a := a / 100.0. b := b \\\\ 21 - 10. s := s / 4]. "
                  "  i := a to: b by: s. "
                  "  (i isEmpty or: [i last = (i at: i size) and: [i last = i asArray last "
                  "    and: [i includes: i last]]]) ifFalse: [bad := bad + 1]]. "
                  "^bad", 0);

    /*
     *  COMP-4.  An inlined block that declares a temporary a closure in it
     *  shares makes a vector of its own on every entry (Bugs6 COMP-5); the
     *  Decompiler declared the vector's names with the method's, and the
     *  text compiled to the code before COMP-5, one variable for every
     *  iteration: (0 1 2) came back (2 2 2).  The names are declared in
     *  the block now.  The first check is the text; the second is a
     *  differential over Bugs6 COMP-5's cases and their neighbours -- a
     *  loop body, a loop's own test, an ifTrue: arm and an and: block
     *  inside a loop, two loops one after the other, a loop inside a loop,
     *  a closure in a closure -- each compiled, decompiled, compiled again
     *  under another name and run: original / round trip.
     */
    check_string("Object compile: 'zzDec4 | bs i | bs := OrderedCollection new. i := 0. "
                 "[i < 3] whileTrue: [ | t | t := i. bs add: [t]. i := i + 1]. "
                 "^(bs collect: [:b | b value]) asArray'. "
                 "^(Object decompile: #zzDec4) decompileString",
                 "zzDec4\r\t| t2 t3 |\r\tt2 _ OrderedCollection new.\r\tt3 _ 0.\r"
                 "\t[t3 < 3]\r\t\twhileTrue: \r\t\t\t[| t4 | \r\t\t\tt4 _ t3.\r"
                 "\t\t\tt2 add: [t4].\r\t\t\tt3 _ t3 + 1].\r"
                 "\t^(t2 collect: [:t5 | t5 value]) asArray");
    check_string("| srcs log | log := WriteStream on: String new. "
                 "srcs := #("
                 "'[i < 3] whileTrue: [ | t | t := i. bs add: [t]. i := i + 1]' "
                 "'[i < 3] whileFalse: [ | t | t := i. bs add: [t]. i := i + 1]. i := 0. "
                 "[i >= 3] whileFalse: [ | t | t := i. bs add: [t]. i := i + 1]' "
                 "'[ | t | t := i. bs add: [t]. i := i + 1. i < 3] whileTrue' "
                 "'[i < 4] whileTrue: [i even ifTrue: [ | t | t := i. bs add: [t]] "
                 "ifFalse: [ | u | u := i * 10. bs add: [u]]. i := i + 1]' "
                 "'[i < 3] whileTrue: [(i >= 0 and: [ | t | t := i. bs add: [t]. true]) "
                 "ifTrue: [i := i + 1]]' "
                 "'[i < 2] whileTrue: [ | t | t := i. bs add: [t]. i := i + 1]. "
                 "[i < 4] whileTrue: [ | u | u := i * 10. bs add: [u]. i := i + 1]' "
                 "'[i < 2] whileTrue: [ | t j | t := i. j := 0. [j < 2] whileTrue: "
                 "[ | u | u := t * 10 + j. bs add: [u + t]. j := j + 1]. i := i + 1]' "
                 "'[i < 3] whileTrue: [ | t | t := i. #(1) do: [:e | bs add: [t + e]]. "
                 "i := i + 1]' "
                 "'#(1 2) do: [:k | | j | j := 0. [j < 2] whileTrue: [ | t | "
                 "t := k * 10 + j. bs add: [t]. j := j + 1]]'). "
                 "srcs do: [:src | | a b | "
                 "  Object compile: 'zzDec4 | bs i | bs := OrderedCollection new. i := 0. ', "
                 "    src, '. ^(bs collect: [:x | x value]) asArray'. "
                 "  a := nil zzDec4. "
                 "  Object compile: ((Object decompile: #zzDec4) decompileString "
                 "    copyReplaceAll: 'zzDec4' with: 'zzDec4Back'). "
                 "  b := nil zzDec4Back. "
                 "  log print: a; nextPut: $/; print: b; space]. "
                 "Object removeSelector: #zzDec4; removeSelector: #zzDec4Back. "
                 "^log contents",
                 "(0 1 2 )/(0 1 2 ) (0 1 2 )/(0 1 2 ) (0 1 2 )/(0 1 2 ) "
                 "(0 10 2 30 )/(0 10 2 30 ) (0 1 2 )/(0 1 2 ) (0 1 20 30 )/(0 1 20 30 ) "
                 "(0 1 11 12 )/(0 1 11 12 ) (1 2 3 )/(1 2 3 ) (10 11 20 21 )/(10 11 20 21 ) ");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round 5, the object memory.
 */
static void
test_bugs7e_om(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  OM-3.  The Semaphore primitive 236 registers is counted while C
     *  names it.  It used to be only visited by the walk, which keeps it
     *  across a collection but not between two: a Semaphore the image
     *  registered and then dropped before the next collection was freed on
     *  the spot (this driver has no workers), and `mourn_semaphore' named a
     *  free entry -- the next Semaphore allocated there took the
     *  collector's next wake.  Dropped here by a store, not by a
     *  collection, which is the window.
     */
    {
        st_oop  sem;

        evaluate("| holder | holder := Array new: 1. holder at: 1 put: Semaphore new. "
                 "Finalizer drainSignalling: (holder at: 1). holder at: 1 put: nil. ^nil");
        sem = OM_mourn_semaphore();
        ++st_test_checks;
        if (!OM_is_object(sem) || OM_fetch_class(sem) != ST_CLASS_SEMAPHORE
         || ST_load_relaxed(OM_refcount_of(sem)) < 1) {
            ++st_test_failures;
            printf("  FAIL OM-3: the registered mourn semaphore was freed when "
                   "the image dropped it\n");
        }
    }
    /*
     *  And what that cost: a forMutualExclusion Semaphore allocated into
     *  the dead registration's entry took the collector's wake as a second
     *  excess signal, (1 2 ).  The ephemeron's key is made inside a method
     *  that has returned, so no stack slot of the doIt still names it.
     */
    check_string("| cls holder m e before | "
                 "Finalizer drainSignalling: nil. "
                 "cls := Object ephemeronSubclass: #Bugs7eMournProbe "
                 "instanceVariableNames: 'key value' classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs7e'. "
                 "cls compile: 'fill key := Object new' classified: 'x' notifying: nil. "
                 "cls compile: 'mourn ^self' classified: 'x' notifying: nil. "
                 "holder := Array new: 1. holder at: 1 put: Semaphore new. "
                 "Finalizer drainSignalling: (holder at: 1). holder at: 1 put: nil. "
                 "m := Semaphore basicNew. m instVarAt: 3 put: 1. "
                 "before := m instVarAt: 3. "
                 "e := cls new. e fill. Smalltalk garbageCollect. "
                 "1 to: 1000 do: [:i | i + 1]. "
                 "Finalizer drainSignalling: nil. "
                 "^{before. m instVarAt: 3} printString",
                 "(1 1 )");
    /*  Registering nil gives the count back: the Semaphore is no longer
     *  held by C.  */
    CHECK_EQ_INT((int) (OM_mourn_semaphore() == ST_NIL), 1);

    /*
     *  OM-4.  elementsForwardIdentityTo: forwards every pair at once.  The
     *  sweep ran once per pair, in order, so a slot the first pair had
     *  rewritten was rewritten again by any later pair whose source was
     *  the first one's target: {a. b} to {b. c} made every a a c, ('c'
     *  'c' ); the same pairs the other way round gave ('b' 'c' ); and the
     *  forwarding spelling of a swap left both naming a, ('a' 'a' ).  The
     *  doIt's own temporaries are references too, and move with the rest.
     */
    check_string("| a b c x | a := 'a' copy. b := 'b' copy. c := 'c' copy. "
                 "x := Array with: a with: b. "
                 "(Array with: a with: b) elementsForwardIdentityTo: (Array with: b with: c). "
                 "^x printString",
                 "('b' 'c' )");
    check_string("| a b c x | a := 'a' copy. b := 'b' copy. c := 'c' copy. "
                 "x := Array with: a with: b. "
                 "(Array with: b with: a) elementsForwardIdentityTo: (Array with: c with: b). "
                 "^x printString",
                 "('b' 'c' )");
    check_string("| a b x | a := 'a' copy. b := 'b' copy. x := Array with: a with: b. "
                 "(Array with: a with: b) elementsForwardIdentityTo: (Array with: b with: a). "
                 "^x printString, ' ', a printString, ' ', b printString",
                 "('b' 'a' ) 'b' 'a'");
    /*
     *  A chain of a hundred, which the binary search over the sorted
     *  sources has to get right at every rung: each element moves exactly
     *  one place along, where pair by pair every one of them ended at the
     *  last.
     */
    check_string("| o x | o := (1 to: 101) collect: [:i | i printString]. "
                 "x := o copyFrom: 1 to: 100. "
                 "(o copyFrom: 1 to: 100) elementsForwardIdentityTo: (o copyFrom: 2 to: 101). "
                 "^((x collect: [:e | e asNumber]) = (2 to: 101) asArray) printString",
                 "true");
    /*
     *  A source listed twice goes to its first listing's target, and a pair
     *  to itself moves nothing -- what pair by pair answered too whenever
     *  no target was also a source.  And the class field is a reference
     *  like any other: an instance of a forwarded class follows it.
     */
    check_string("| a b c x | a := 'a' copy. b := 'b' copy. c := 'c' copy. x := Array with: a. "
                 "(Array with: a with: b with: a) elementsForwardIdentityTo: "
                 "(Array with: b with: b with: c). ^x printString",
                 "('b' )");
    check_string("| c o | "
                 "c := (1 to: 3) collect: [:i | Object subclass: ('Bugs7eFwd', i printString) asSymbol "
                 "instanceVariableNames: '' classVariableNames: '' poolDictionaries: '' "
                 "category: 'Bugs7e']. "
                 "o := (c at: 1) basicNew. "
                 "(Array with: (c at: 1) with: (c at: 2)) elementsForwardIdentityTo: "
                 "(Array with: (c at: 2) with: (c at: 3)). "
                 "^o class name",
                 "Bugs7eFwd2");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 6: the VM's leftovers.  Most of them are about the
 *  st2026 driver itself -- -eval and what it prints -- so they run the
 *  binary, in a scratch directory, and read what it said.
 */

/*  Run a shell command; its output and then `rc=<status>' land in text.  */
static void
bugs7f_shell(const char *dir, const char *command, char *text, size_t size)
{
    char    line[4096];
    FILE   *f;
    size_t  n = 0;

    snprintf(line, sizeof line, "(%s) >%s/out.txt 2>&1; echo \"rc=$?\" >>%s/out.txt",
             command, dir, dir);
    (void) system(line);
    text[0] = '\0';
    snprintf(line, sizeof line, "%s/out.txt", dir);
    f = fopen(line, "rb");
    if (f) {
        n = fread(text, 1, size - 1, f);
        fclose(f);
    }
    text[n] = '\0';
}

static void
bugs7f_expect(const char *text, const char *want, const char *what)
{
    size_t  n = strlen(text);

    ++st_test_checks;
    if (strstr(text, want))
        return;
    ++st_test_failures;
    printf("  FAIL %s: wanted \"%s\"; the output ended\n%s\n", what, want,
           n > 600 ? text + n - 600 : text);
}

/*
 *  Bugs07 round 6, OM.  Image-side, in-process doIts.
 */
static void
test_bugs7f_om(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  OM-7.  A weak class with 64 named instance variables keeps every
     *  one of them strong.  The header kept the count in six bits, 64
     *  wrapped to 0, and the collection nilled both named fields:
     *  (nil nil nil ).  With 63 the answer was always the one below.
     */
    check_string("| names c w | names := WriteStream on: String new. "
                 "1 to: 64 do: [:i | names nextPutAll: 'a', i printString; space]. "
                 "c := Object weakSubclass: #Bugs7fWeak64 "
                 "instanceVariableNames: names contents classVariableNames: '' "
                 "poolDictionaries: '' category: 'Bugs7f'. "
                 "w := c new: 1. w instVarAt: 1 put: 'named one' copy. "
                 "w instVarAt: 64 put: 'named last' copy. w at: 1 put: 'weak' copy. "
                 "Smalltalk garbageCollect. "
                 "^(Array with: (w instVarAt: 1) with: (w instVarAt: 64) with: (w at: 1)) "
                 "printString",
                 "('named one' 'named last' nil )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round 5, NET.  Image-side, in-process doIts.
 */
static void
test_bugs7e_net(void)
{
    const char *db = st_test_path("bugs7e-net10.db");
    char        expression[4096];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  NET-10.  RestServer>>stop closed the pool under the requests in
     *  flight and set it to nil: a request that had committed then sent
     *  release: to nil from its ensure:, and the MessageNotUnderstood made
     *  its reply an HTTP 500; its connection stayed open; and closeAll
     *  closed only what was in the queue.  The pool now closes for good:
     *  a connection lent across the close stays usable and is closed when
     *  it comes back, an acquire waiting at the close is refused at once
     *  (before: after waitSeconds, `every database connection was busy'),
     *  one after it is refused, and a pool does not take in a connection
     *  it never lent -- a request that outlived a stop handing its
     *  connection to the next start's pool.  And the server's own two:
     *  release never raises, acquire before start is a RestError.  Before:
     *  the waiter was refused after its three seconds, both connections
     *  stayed open, the closed pool handed the connection out again, and
     *  the server's two raised MessageNotUnderstood.  The whole road
     *  through HTTP is in test_serve_faults (bugs7e_net).  Through
     *  SQLite, skipped where there is no driver.
     */
    unlink(db);
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| r good pool c d p2 got done t0 | r := OrderedCollection new. "
                 "good := 'DRIVER=SQLITE3;Database=%s;'. "
                 "pool := RestConnectionPool on: good size: 2. pool waitSeconds: 3. pool open. "
                 "c := pool acquire. d := pool acquire. done := Semaphore new. "
                 "[got := [pool acquire. 'got'] on: RestError do: [:e | e messageText]. "
                 "done signal] fork. "
                 "(Delay forMilliseconds: 100) wait. "
                 "t0 := Time millisecondClockValue. pool closeAll. done wait. "
                 "r add: got; add: Time millisecondClockValue - t0 < 2000; add: c isOpen. "
                 "pool release: c. r add: c isOpen. "
                 "r add: ([pool acquire. 'got'] on: RestError do: [:e | e messageText]). "
                 "r add: pool available. "
                 "p2 := RestConnectionPool on: good size: 1. p2 open. "
                 "p2 release: d. r add: d isOpen; add: p2 available. p2 closeAll. "
                 "^r printString", db);
        check_string(expression,
                     "an OrderedCollection('the server has stopped: its database "
                     "connections are closed' true true false 'the server has "
                     "stopped: its database connections are closed' 0 false 1 )");
        snprintf(expression, sizeof expression,
                 "| s c good | good := 'DRIVER=SQLITE3;Database=%s;'. "
                 "s := RestServer new database: good; yourself. "
                 "c := DbConnection open: good. s releaseConnection: c. "
                 "^{c isOpen. [s acquireConnection. 'got'] on: RestError do: [:e | e messageText]} "
                 "printString", db);
        check_string(expression, "(false 'the server is not running' )");
    } else
        printf("  skipped NET-10 in-process: no SQLITE3 driver\n");
    unlink(db);

    /*
     *  NET-7.  A streamed answer ended where the bytes did: a stream cut
     *  before the service's own end -- Anthropic's message_stop, OpenAI's
     *  `data: [DONE]', Ollama's `done: true' -- was answered as the whole
     *  answer, and text sent after that end was appended.  Each service
     *  here from a listener of the check's own (LLMTestCase's), a body
     *  that stops after `Hel' and one that goes on past the end.  Before:
     *  `('''Hel''' '''HelXX''' )' for the two SSE services and
     *  `('''Hel''' '''HelloXX''' )' for Ollama, whose last line carries
     *  text of its own.  Now the first is an LLMError carrying what came,
     *  and the second stops at the end.
     */
    check_string("| t run ev | t := AnthropicTest new. "
                 "run := [:reply | t serving: reply do: [:url | [((Anthropic apiKey: 'k' model: 'm') "
                 "url: url; send: 'hi' do: [:p | ]) printString] "
                 "on: LLMError do: [:e | e class name, ' ', e body]]]. "
                 "ev := [:x | '{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"', "
                 "x, '\"}}']. "
                 "^{run value: (t events: {ev value: 'Hel'}). "
                 "run value: (t events: {ev value: 'Hel'. '{\"type\":\"message_stop\"}'. ev value: 'XX'})} "
                 "printString",
                 "('LLMError Hel' '''Hel''' )");
    check_string("| t run ev | t := OpenAITest new. "
                 "run := [:reply | t serving: reply do: [:url | [((OpenAI apiKey: 'k' model: 'm') "
                 "url: url; send: 'hi' do: [:p | ]) printString] "
                 "on: LLMError do: [:e | e class name, ' ', e body]]]. "
                 "ev := [:x | '{\"choices\":[{\"delta\":{\"content\":\"', x, '\"}}]}']. "
                 "^{run value: (t events: {ev value: 'Hel'}). "
                 "run value: (t events: {ev value: 'Hel'. '[DONE]'. ev value: 'XX'})} printString",
                 "('LLMError Hel' '''Hel''' )");
    check_string("| t run ev | t := OllamaTest new. "
                 "run := [:reply | t serving: reply do: [:url | [((Ollama model: 'm') "
                 "url: url; send: 'hi' do: [:p | ]) printString] "
                 "on: LLMError do: [:e | e class name, ' ', e body]]]. "
                 "ev := [:x :done | '{\"message\":{\"content\":\"', x, '\"},\"done\":', done, '}']. "
                 "^{run value: (t lines: {ev value: 'Hel' value: 'false'}). "
                 "run value: (t lines: {ev value: 'Hel' value: 'false'. ev value: 'lo' value: 'true'. "
                 "ev value: 'XX' value: 'false'})} printString",
                 "('LLMError Hel' '''Hello''' )");

    /*
     *  NET-8.  The parser reads an exponent up to 400 and builds the exact
     *  number; the writer wrote that number digit by digit, and the parser
     *  refuses more than 256 digits in a whole part or a fraction -- so
     *  1e300, JavaScript's MAX_VALUE and MIN_VALUE, and the smallest normal
     *  double read and then could not be read back.  Before: `('1e255'->true
     *  '1e256'->257 '1e300'->301 '1.7976931348623157e308'->309 '5e-324'->326
     *  '2.2250738585072014e-308'->326 '1e-256'->true '1e-257'->259 )', the
     *  number being the length of what the parser then refused.  Now each
     *  is written in the form it was read in, and the two ends of what the
     *  parser builds -- 256 digits and 256 places at an exponent of 400,
     *  and the smallest it reads -- come back too (before: `(false false
     *  true )').  The fourth check passes before and after on purpose:
     *  every number that had a readable form is written exactly as it
     *  was.
     */
    check_string("^(#('1e255' '1e256' '1e300' '1.7976931348623157e308' '5e-324' "
                 "'2.2250738585072014e-308' '1e-256' '1e-257' '-1.25e-300') collect: [:d | "
                 "| w | w := JSONWriter write: (JSONParser parse: d). "
                 "[(JSONParser parse: w) = (JSONParser parse: d)] on: JSONError do: [:e | w size]]) "
                 "printString",
                 "(true true true true true true true true true )");
    check_string("^(#('1e300' '1.7976931348623157e308' '5e-324' '2.2250738585072014e-308' "
                 "'1e-257' '-1.25e-300') collect: [:d | JSONWriter write: (JSONParser parse: d)]) "
                 "printString",
                 "('1e300' '1.7976931348623157e308' '5e-324' '2.2250738585072014e-308' "
                 "'1e-257' '-1.25e-300' )");
    check_string("| nines big small | nines := String new: 256 withAll: $9. "
                 "big := JSONParser parse: nines, '.', nines, 'e400'. "
                 "small := JSONParser parse: '0.', (String new: 255 withAll: $0), '1e-400'. "
                 "^{[(JSONParser parse: (JSONWriter write: big)) = big] on: JSONError do: [:e | false]. "
                 "[(JSONParser parse: (JSONWriter write: small)) = small] on: JSONError do: [:e | false]. "
                 "small = (10 raisedTo: 656) reciprocal} printString",
                 "(true true true )");
    check_string("^((#(0 15 -7 1500 100000000000000000000 123456789012345678901234567890 "
                 "1000000000000000000000) collect: [:x | JSONWriter write: x]), "
                 "(#('1.5' '-0.001' '0.0000001' '0.5e-2' '-0' '1e200') collect: [:t | "
                 "(JSONWriter write: (JSONParser parse: t)) size printString]), "
                 "{JSONWriter write: 1/3}) printString",
                 "('0' '15' '-7' '1500' '100000000000000000000' "
                 "'123456789012345678901234567890' '1000000000000000000000' "
                 "'3' '6' '9' '5' '1' '201' '0.3333333333333333' )");
    /*  And written in a few milliseconds each: the denominator's twos and
     *  fives were divided out one large division at a time, a second for
     *  1.5e-400 -- these five ran out this harness's budget.  */
    check_boolean("| p | p := JSONParser parse: '[1.5e-400,5e-324,1.25e-399,7e-350,3e-380]'. "
                  "^(JSONParser parse: (JSONWriter write: p)) = p", 1);

    /*
     *  NET-9.  RFC 7231: a server that receives Expect: 100-continue in an
     *  HTTP/1.1 request MUST answer at once with a final status or with
     *  `100 Continue'.  This one did neither and went straight to reading
     *  a body the client was holding back: curl, which sends the
     *  expectation for every body over a megabyte, waited a second per
     *  upload, and a client with no fallback waited for its own timeout.
     *  First the parser: the block that writes the interim response runs
     *  once the length is accepted, for HTTP/1.1 with a body that asks
     *  (in any case), and not for HTTP/1.0, an empty body or no Expect; an
     *  expectation it cannot meet is 417, and a body over the limit is
     *  still the immediate 413.  Then over a socket: a raw client sends
     *  only the headers and waits.  Before: the parser has no such reading
     *  (doesNotUnderstand), and the client got `nothing in 2 s'.
     */
    check_string("| crlf run | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "run := [:version :expect :length | | text n | n := 0. "
                 "text := 'POST /x ', version, crlf, 'Host: x', crlf, "
                 "'Content-Length: ', length printString, crlf, "
                 "(expect isNil ifTrue: [''] ifFalse: ['Expect: ', expect, crlf]), crlf, "
                 "(String new: length withAll: $a). "
                 "[HttpRequest readFrom: (ReadStream on: text) maxBodyBytes: 10 "
                 "continue: [n := n + 1]. n] on: HttpError do: [:e | e status]]. "
                 "^{run value: 'HTTP/1.1' value: '100-continue' value: 5. "
                 "run value: 'HTTP/1.1' value: '100-Continue' value: 5. "
                 "run value: 'HTTP/1.0' value: '100-continue' value: 5. "
                 "run value: 'HTTP/1.1' value: '100-continue' value: 0. "
                 "run value: 'HTTP/1.1' value: nil value: 5. "
                 "run value: 'HTTP/1.1' value: 'teapot' value: 5. "
                 "run value: 'HTTP/1.1' value: '100-continue' value: 11} printString",
                 "(1 1 0 0 0 417 413 )");
    check_string("| s c crlf buf n first rest r | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "s := HttpServer new port: 0; bindAddress: '127.0.0.1'; yourself. "
                 "s at: '/x' put: [:q | HttpResponse text: 'got ', q body size printString]. "
                 "s start. r := OrderedCollection new. "
                 "[c := Socket connectTo: '127.0.0.1' port: s port. "
                 "c send: 'POST /x HTTP/1.1', crlf, 'Host: x', crlf, 'Content-Length: 5', crlf, "
                 "'Expect: 100-continue', crlf, crlf. "
                 "buf := String new: 200. n := c receiveInto: buf timeout: 2000. "
                 "first := n isNil ifTrue: ['nothing in 2 s'] ifFalse: [buf copyFrom: 1 to: n]. "
                 "r add: (first copyReplaceAll: crlf with: '|'). "
                 "c send: 'hello'. rest := ''. "
                 "[(n := c receiveInto: buf timeout: 2000) notNil and: [n > 0 and: "
                 "[(rest includesSubstring: 'got') not]]] whileTrue: "
                 "[rest := rest, (buf copyFrom: 1 to: n)]. "
                 "r add: (rest includesSubstring: 'got 5'). c close] ensure: [s stop]. "
                 "^r asArray printString",
                 "('HTTP/1.1 100 Continue||' true )");

    /*
     *  NET-6.  The demo's Login spent a PBKDF2 for a name with no row, so
     *  that a missing user cost what a present one did -- but only for a
     *  String password.  PasswordHash>>verify:against: answers false for
     *  anything else before it derives anything, so a login with the
     *  password null, a number, an object or left out took two
     *  milliseconds for a user that exists and two hundred for one that
     *  does not: one request a name said which accounts exist.  Login now
     *  refuses such a password before the lookup, at the cost of the same
     *  verify.  Each refused login here must take at least a quarter of
     *  what a wrong String password for a real user takes (the full
     *  derivation; the split was a hundredfold), and the right password
     *  still logs in.  The class is demo/backend's own, loaded as the
     *  server loads it and removed after.  Before: (true (true false true
     *  false false true ) true ).  Through SQLite, skipped where there is
     *  no driver.
     */
    db = st_test_path("bugs7e-net6.db");
    unlink(db);
    snprintf(expression, sizeof expression,
             "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
             "on: Error do: [:e | false]", db);
    if (evaluate(expression) == ST_TRUE) {
        snprintf(expression, sizeof expression,
                 "| c login srv req t r times ok | "
                 "c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                 "r := OrderedCollection new. times := OrderedCollection new. "
                 "[c execute: 'create table users (user_id integer, user_name varchar(40), "
                 "user_password varchar(200), user_active char(1))'. "
                 "c execute: 'insert into users values (1, ''ada'', ?, ''Y'')' "
                 "with: {PasswordHash hash: 'secret'}. "
                 "login := (RestServiceLoader on: 'demo/backend') classFor: 'Login'. "
                 "srv := RestServer new. "
                 "req := (RestRequest server: srv httpRequest: nil injson: nil outjson: nil) "
                 "db: c; yourself. "
                 "{{'ada'. 'wrong'}. {'ada'. nil}. {'nobody'. nil}. {'ada'. 42}. "
                 "{'ada'. Dictionary new}. {'nobody'. 'wrong'}} do: [:p | "
                 "t := Time millisecondClockValue. "
                 "r add: (login login: p first password: p last outjson: Dictionary new "
                 "request: req). "
                 "times add: Time millisecondClockValue - t]. "
                 "ok := (login login: 'ada' password: 'secret' outjson: Dictionary new "
                 "request: req) notNil] "
                 "ensure: [c close. login notNil ifTrue: "
                 "[TonelSource forget: login. login removeFromSystem]]. "
                 "^{(r allSatisfy: [:x | x isNil]). "
                 "(times collect: [:x | x * 4 >= times first]) asArray. ok} printString", db);
        check_string(expression, "(true (true true true true true true ) true )");
    } else
        printf("  skipped NET-6: no SQLITE3 driver\n");
    unlink(db);

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 6: FILES-15's leak.  Disk findKey: answers a File that
 *  is not open, and asking its size opened it in the VM -- primitive 130
 *  opens a File by its name on first use -- and nothing closed it: a File
 *  is never finalized, so `(Disk findKey: name) size' kept a descriptor
 *  per call, 197 of them under `ulimit -n 200' before every open in the
 *  image failed.  Now size and characterSize close a File they opened
 *  only to answer, and leave alone one that was open already.  Before:
 *  "(1 5 false false true true )" -- the descriptor still held after each.
 */
static void
test_bugs7f_files(void)
{
    const char *path = st_test_path("bugs7f-files15.txt");
    char        expression[1024];
    FILE       *f = fopen(path, "wb");

    test_dialect = ST_DIALECT_CLOSURES;
    CHECK(f != NULL);
    if (f == NULL)
        return;
    fputs("hello", f);
    fclose(f);
    snprintf(expression, sizeof expression,
             "| f g r | f := Disk findKey: '%s'. "
             "r := OrderedCollection new. "
             "r add: f size; add: f characterSize. "
             "f := Disk findKey: '%s'. f size. "
             "r add: (f instVarAt: 9) isNil. "
             "f characterSize. r add: (f instVarAt: 9) isNil. "
             "g := Disk findKey: '%s'. g open. g size. "
             "r add: (g instVarAt: 9) notNil. "
             "g characterSize. r add: (g instVarAt: 9) notNil. g close. "
             "^r asArray printString",
             path, path, path);
    check_string(expression, "(1 5 true true true true )");
    unlink(path);
    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 5: the interpreter's findings one process can show.
 *  INTERP-7 needs workers and is in test_serve_faults.c (bugs7e_vm).
 */
static void
test_bugs7e_vm(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  INTERP-6.  92 (Cursor class>>cursorLink:) and 94
     *  (InputState>>primSampleInterval:) succeeded without popping their
     *  argument: the answer was the argument and the receiver stayed in
     *  the sender's frame, so inside an expression every later argument
     *  moved -- with:with:with: went to 1.  131 (PosixFileDirectory>>
     *  doPrimitive:arg1:arg2:) popped three of its four and did the same.
     */
    check_string("^(Cursor cursorLink: false) printString", "Cursor");
    check_string("^[(Array with: 1 with: (Cursor cursorLink: true) with: 3) "
                 "printString] on: Error do: [:e | e messageText]",
                 "(1 Cursor 3 )");
    check_string("^[(Array with: 1 with: (InputState new primSampleInterval: 5) "
                 "with: 3) printString] on: Error do: [:e | e messageText]",
                 "(1 an InputState 3 )");
    check_string("^[(Array with: 1 with: (PosixFileDirectory new doPrimitive: 6 "
                 "arg1: 'zz-bugs7e-no-such-file' arg2: nil) with: 3) printString] "
                 "on: Error do: [:e | e messageText]",
                 "(1 false 3 )");
    /*
     *  And a primitive declared on a method of another arity is refused,
     *  so the method's body runs.  With fewer arguments than the primitive
     *  takes, 1 added the caller's temporary to 3 and wrote the sum over
     *  it (8, and t was gone); with more, 110 compared the two arguments
     *  and left one behind.  1983's AltoFile declares 135, here the clock,
     *  on a method of two arguments: its fallback raises now, where the
     *  clock's answer replaced one slot of three.
     */
    check_string("SmallInteger compile: 'zzB7eZork <primitive: 1> ^#failed'. "
                 "Object compile: 'zzB7eThrice | t | t := 5. "
                 "^{3 zzB7eZork. t}'. "
                 "Object compile: 'zzB7eTwo: a and: b <primitive: 110> "
                 "^#failed'. "
                 "^[{nil zzB7eThrice. nil zzB7eTwo: 4 and: 4. 7} printString] "
                 "ensure: [SmallInteger removeSelector: #zzB7eZork. "
                 "Object removeSelector: #zzB7eThrice. "
                 "Object removeSelector: #zzB7eTwo:and:]",
                 "((failed 5 ) failed 7 )");
    check_string("^(Array with: 1 with: ([AltoFile new "
                 "beSnapshotSerialNumber: 7 leaderVirtualDiskAddr: 9] "
                 "on: Error do: [:e | #refused]) with: 3) printString",
                 "(1 refused 3 )");
    /*  perform: reads the count itself and still takes every count.  */
    check_string("^{3 perform: #+ with: 4. 3 perform: #between:and: with: 1 "
                 "with: 5. 3 perform: #abs. "
                 "[:a :b | a + b] valueWithArguments: #(1 2)} printString",
                 "(7 true 3 3 )");

    /*
     *  Every method this image ships that names a primitive the table
     *  lists has the table's count, so the check refuses none of them --
     *  except AltoFile's two, which name the Alto's own 128 and 135 and
     *  are meant to be refused.  A method added later with a count the
     *  table does not expect fails here rather than silently running its
     *  fallback for ever.  Object>>tryPrimitive0 to 4 are left out: they
     *  are the simulator's templates, whose number is a placeholder that
     *  ContextPart>>doPrimitive:receiver:args: replaces in a copy, chosen
     *  by the simulated method's own count.
     */
    {
        static char text[131072];
        st_oop      value;
        const char *line;
        unsigned    seen = 0;
        unsigned    alto = 0;

        value = evaluate(
            "| s | s := WriteStream on: (String new: 1000). "
            "Smalltalk allBehaviorsDo: [:c | c selectors do: [:sel | | m | "
            "m := c compiledMethodAt: sel. m primitive > 0 ifTrue: ["
            "s print: m primitive; space; print: m numArgs; space; "
            "nextPutAll: c name; nextPutAll: '>>'; nextPutAll: sel; "
            "nextPut: (Character value: 10)]]]. ^s contents");
        ++st_test_checks;
        if (!OM_is_present(value)) {
            ++st_test_failures;
            printf("  FAIL INTERP-6 the image's primitive methods: no answer\n");
        } else {
            OM_string_of(value, text, sizeof text);
            for (line = text; *line; ) {
                const char *end = strchr(line, '\n');
                unsigned    number;
                unsigned    count;
                int         takes;
                int         used = 0;

                if (sscanf(line, "%u %u %n", &number, &count, &used) == 2) {
                    takes = ST_primitive_arity(number);
                    ++seen;
                    if (takes < 0 || (unsigned) takes == count
                     || strncmp(line + used, "Object>>tryPrimitive", 20) == 0) {
                        /*  agrees, or is the simulator's template  */
                    } else if (strncmp(line + used, "AltoFile>>", 10) == 0) {
                        ++alto;
                    } else {
                        ++st_test_failures;
                        printf("  FAIL INTERP-6 %.*s: primitive %u takes "
                               "%d\n", end ? (int) (end - line) : 80,
                               line, number, takes);
                    }
                }
                if (!end)
                    break;
                line = end + 1;
            }
            ++st_test_checks;
            if (seen < 200 || alto != 2) {
                ++st_test_failures;
                printf("  FAIL INTERP-6 primitive methods seen %u (want 200 "
                       "or more), AltoFile mismatches %u (want 2)\n",
                       seen, alto);
            }
        }
    }
}

/*
 *  Bugs07 round 6, KERN.  Image-side, in-process doIts.
 */
static void
test_bugs7f_kern(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNA-5.  Date readFrom: told the year-first form from the
     *  month-first one by the first number's value alone, so a four-digit
     *  year from 1 to 31 was read as a month and the day as a two-digit
     *  year in the 1900s: `0012-03-04' was 3 December 1904.  The width
     *  decides too now; a two-digit first field is still a month, and a
     *  four-digit year last is still read as written.
     */
    check_string("^({Date readFrom: '0012-03-04' readStream. "
                 "  Date readFrom: '0007-11-20' readStream. "
                 "  Date readFrom: '0100-03-04' readStream. "
                 "  Date readFrom: '12/3/04' readStream. "
                 "  Date readFrom: '04/05/0082' readStream. "
                 "  (Date readFrom: '0012-03-04' readStream) year. "
                 "  [Date readFrom: '0012-13-04' readStream] on: Error do: [:e | #refused]} "
                 "collect: [:d | d isSymbol | d isInteger ifTrue: [d] "
                 "  ifFalse: [{d dayOfMonth. d monthIndex. d year}]]) printString",
                 "((4 3 12 ) (20 11 7 ) (4 3 100 ) (3 12 1904 ) (5 4 82 ) 12 refused )");

    /*
     *  KERNA-6.  Interval>>includes: and indexOf: walked every element, so
     *  an absent value in `(1 to: SmallInteger maxVal)' never answered and
     *  a million elements took half a second.  Now the index comes from
     *  the arithmetic and is confirmed by computing the element; the first
     *  check is out of the old walk's reach within this harness's budget.
     *  The second holds the new answer to the walk's over Integer,
     *  Fraction, Float and mixed Intervals, both directions, empty and
     *  single, a LargeInteger one, and one whose Float step is small
     *  beside its elements so that several elements are the same Float --
     *  probed with each Interval's elements, the points halfway between
     *  them, and values outside, not numbers, infinite and NaN; the walk
     *  is the same search over the Interval's asArray.
     */
    check_string("^{(1 to: SmallInteger maxVal) includes: 0. "
                 "  (1 to: SmallInteger maxVal) indexOf: SmallInteger maxVal. "
                 "  (1 to: 10000000) includes: 5.5. (1 to: 10000000) indexOf: 9999999. "
                 "  (SmallInteger maxVal to: 1 by: -1) indexOf: 1. "
                 "  (1 to: SmallInteger maxVal) includes: nil} printString",
                 "(false 4611686018427387903 false 9999999 4611686018427387903 false )");
    check_string("| ivs bad big | big := (2 raisedTo: 53) asFloat. "
                 "ivs := {1 to: 10. 10 to: 1 by: -1. 1 to: 0. 5 to: 5. 1 to: 20 by: 3. "
                 "  1/3 to: 5 by: 1/2. 0 to: 1 by: 0.1. 0.1 to: -8 by: -10. "
                 "  -3 to: 3 by: 0.7. big to: big + 8 by: 0.25. big to: big - 8 by: -0.25. "
                 "  (2 raisedTo: 70) to: (2 raisedTo: 70) + 20 by: 3. 0.3 to: 0.9 by: 0.3. "
                 "  -1 to: -10 by: -1.5}. "
                 "bad := OrderedCollection new. "
                 "ivs do: [:iv | | arr probes | "
                 "  arr := iv asArray. probes := arr asOrderedCollection. "
                 "  2 to: arr size do: [:j | probes add: (arr at: j - 1) + (arr at: j) / 2]. "
                 "  probes addAll: {0. 100. 0.5. 1/2. 5.5. 2.0. nil. 'a'. 2@2. "
                 "    Float infinity. Float nan. big + 2. big + 3. 0.6. 0.9. "
                 "    (2 raisedTo: 70) + 9. (2 raisedTo: 70) + 10}. "
                 "  probes do: [:v | | a b | "
                 "    a := iv indexOf: v. b := arr indexOf: v. "
                 "    (a = b and: [(iv includes: v) = (b > 0)]) "
                 "      ifFalse: [bad add: {iv. v. a. b}]]]. "
                 "^bad asArray printString",
                 "()");

    /*
     *  KERNA-7.  Interval>>= compared start, step and size, which is a
     *  sufficient condition for equal elements and not the definition: an
     *  empty Interval's start is not an element, a one-element Interval's
     *  step is never used, and an Integer and a Float of the same value
     *  step alike only while the Float arithmetic is exact.  So `(1 to: 0)
     *  = (2 to: 1)' was false though both equal #(), with equal hashes, and
     *  `(2 raisedTo: 60) to: ... by: 1.0' equalled the Integer Interval
     *  whose elements it does not have.  The sweep holds = to the elements'
     *  equality, and equal hashes to =, over every pair of a list.
     */
    check_string("^{(1 to: 0) = (2 to: 1). (1 to: 0) = #(). #() = (2 to: 1). "
                 "  (1 to: 1) = (1 to: 1 by: 2). (1 to: 1) hash = (1 to: 1 by: 2) hash. "
                 "  (Set with: (1 to: 1)) includes: (1 to: 1 by: 2). "
                 "  (Set with: #(1)) includes: (1 to: 1 by: 2). "
                 "  (1 to: 0) = (1 to: 0 by: 2). (0.5 to: 0.4) = (1 to: 0). "
                 "  (1 to: 3) = (1 to: 3)} printString",
                 "(true true true true true true true true true true )");
    check_string("| ivs bad big | big := 2 raisedTo: 60. "
                 "ivs := {1 to: 0. 2 to: 1. 0.5 to: 0.4. 1 to: 1. 1 to: 1 by: 2. 1.0 to: 1.0. "
                 "  1 to: 3. 1.0 to: 3.0. 1 to: 3 by: 1.0. 1 to: 5 by: 2. 1 to: 6 by: 2. "
                 "  1/2 to: 3/2. 0.5 to: 1.5. big to: big + 4. big to: big + 4 by: 1.0. "
                 "  0 to: 1 by: 0.1. 0 to: 1.05 by: 0.1}. "
                 "bad := OrderedCollection new. "
                 "ivs do: [:a | ivs do: [:b | "
                 "  ((a = b) = (a asArray = b asArray) and: [(a = b) not or: [a hash = b hash]]) "
                 "    ifFalse: [bad add: {a. b}]]]. "
                 "^bad asArray printString",
                 "()");

    /*
     *  KERNA-8.  Float \\ and rem: were 1983's `a - (a // b * b)': the
     *  quotient rounded to a double before it is floored, multiplied back
     *  and subtracted, so past 2^53 nothing was left but rounding error --
     *  `1.0e20 \\ 3' was 0.0 for an exact remainder of 1 -- and below it
     *  the answer was often an ulp out, or a whole divisor at the
     *  quotient's boundary (`1.0 \\ 0.1').  The remainder of two doubles
     *  is exact now, and an Integer or Fraction against a Float is made a
     *  Float first.  The first check holds the audit's cases and the
     *  extremes of the exponent range to C's fmod and Python's %; the
     *  second, eighty random pairs over thirty decades with both signs, to
     *  the exact remainder of the two values computed in Fractions (178 of
     *  309 such pairs disagreed before); the third, that what did not
     *  change did not change.
     */
    check_string("^{1.0e20 \\\\ 3. 1.0e20 rem: 3. (2 raisedTo: 80) \\\\ 3.5. "
                 "  (2 raisedTo: 80) rem: -3.5. 1.0 \\\\ 0.1. -1.0e20 \\\\ 3.0. "
                 "  1.0e20 \\\\ -3.0. -1.0e20 rem: 3.0. 1.0e300 \\\\ 7.0. "
                 "  1.0e300 \\\\ 3.0e-300. 5.0e-324 \\\\ 3.0. -1.0e-20 \\\\ 3.0. "
                 "  1234567.89 \\\\ 1. -7.5 \\\\ 2. -7.5 rem: 2} printString",
                 "(1.0 1.0 0.5 0.5 0.09999999999999995 2.0 -2.0 -1.0 1.0 "
                 "9.626317689605992e-301 5.0e-324 3.0 0.8899999998975545 0.5 -1.5 )");
    check_string("| r bad x y | r := Random seed: 7. bad := 0. "
                 "80 timesRepeat: [ "
                 "  x := (r next - 0.5) * (10.0 raisedTo: (r next * 40) truncated - 10). "
                 "  y := (r next - 0.5) * (10.0 raisedTo: (r next * 20) truncated - 5). "
                 "  ((x rem: y) = (x asExactFraction rem: y asExactFraction) asFloat "
                 "    and: [(x \\\\ y) = (x asExactFraction \\\\ y asExactFraction) asFloat]) "
                 "      ifFalse: [bad := bad + 1]]. "
                 "^bad printString",
                 "0");
    check_string("^{7 \\\\ 2.5. -7 \\\\ 2.5. 7 rem: -2.5. (1/2) \\\\ 0.3. 7 \\\\ 2. -7 \\\\ 2. "
                 "  7 rem: -2. (7/2) \\\\ (1/3). 12.0 \\\\ 5. 6.0 \\\\ 3.0. -6.0 rem: 3.0. "
                 "  [1.0 \\\\ 0.0] on: ZeroDivide do: [:e | #zd]. "
                 "  [1.0 rem: 0] on: ZeroDivide do: [:e | #zd]. "
                 "  [Float infinity \\\\ 2.0] on: Error do: [:e | #inf]. "
                 "  (3.0 \\\\ Float infinity) isNaN} printString",
                 "(2.0 0.5 2.0 0.2 1 1 1 (1/6) 2.0 0.0 0.0 zd zd inf true )");

    /*
     *  KERNA-9.  A number followed by a word that starts with r and a
     *  letter that is a digit of that number as a radix -- `50rpm',
     *  `100rows' -- committed to radix syntax and then raised `the radix
     *  must be from 2 to 36', from asNumber, which promises the leading
     *  number or nil.  A number that cannot be a radix is the number now,
     *  and the r is left on the stream; 2 to 36 are still radixes.
     */
    check_string("| s | s := ReadStream on: '100rows'. "
                 "^{'5rpm' asNumber. '30rpm' asNumber. '50rpm' asNumber. "
                 "  '100rows' asNumber. '12abc' asNumber. 'abc' asNumber. "
                 "  '-50rpm' asNumber. '40red' asNumber. '37r10' asNumber. "
                 "  Number readFrom: '99rZZ'. Number readFrom: s. s upToEnd. "
                 "  '36rZZ' asNumber. '16r-ff' asNumber} printString",
                 "(5 772 50 100 12 nil -50 40 37 99 100 'rows' 1295 -255 )");

    /*
     *  KERNA-10.  1983's Text>>= sent `string' to its argument, so a Text
     *  compared with anything that is not text raised doesNotUnderstand
     *  -- `(OrderedCollection with: aText) indexOf: nil' failed -- and
     *  Symbol>>= accepted a String but not a Text, so `#abc = 'abc' asText'
     *  was false while the reverse was true and a Set of the one did not
     *  find the other.  Not text is unequal now, and text is compared by
     *  its characters from either side.
     */
    check_string("^{['abc' asText = 3] on: MessageNotUnderstood do: [:e | e messageText]. "
                 "  [(OrderedCollection with: 'abc' asText) indexOf: nil] "
                 "    on: MessageNotUnderstood do: [:e | e messageText]. "
                 "  #abc = 'abc' asText. 'abc' asText = #abc. "
                 "  (Set with: #abc) includes: 'abc' asText. "
                 "  (Set with: 'abc' asText) includes: #abc. 'abc' hash = #abc hash. "
                 "  'abc' asText = 'abc'. 'abc' = 'abc' asText. 'abc' asText = 'abc' asText. "
                 "  'abc' asText = 'abd' asText. 'abc' asText = #(1 2). 'abc' asText = nil. "
                 "  #abd = 'abc' asText} printString",
                 "(false 0 true true true true true true true true false false false false )");

    /*
     *  KERNA-11.  Integer>>isPrime was trial division to the square root:
     *  half a second for a fifteen-digit prime, 83 seconds for 2^61 - 1,
     *  hours for twenty digits.  It is Miller-Rabin above a million now,
     *  over primitive 211's modular powers, exact below 3.3e24 and
     *  probabilistic above.  The first two checks are out of the old
     *  method's reach within this harness's budget; the third holds the
     *  new answer to trial division over two ranges, one on each side of
     *  the million; the fourth is the strong pseudoprimes to the first
     *  four, five, six, seven and nine prime bases, each equal to the
     *  bound up to which those bases decide, every one of them composite,
     *  with a Carmichael number and products of two large primes.
     */
    check_string("^{((2 raisedTo: 61) - 1) isPrime. ((10 raisedTo: 14) + 31) isPrime. "
                 "  ((10 raisedTo: 12) + 39) isPrime. ((2 raisedTo: 89) - 1) isPrime. "
                 "  ((2 raisedTo: 67) - 1) isPrime. ((2 raisedTo: 64) + 13) isPrime. "
                 "  (((2 raisedTo: 61) - 1) * ((2 raisedTo: 89) - 1)) isPrime. "
                 "  (1000000007 * 998244353) isPrime. 1073741827 isPrime. "
                 "  1073741823 isPrime} printString",
                 "(true true true true false true false false true false )");
    check_string("^{((2 raisedTo: 127) - 1) isPrime. "
                 "  (((2 raisedTo: 127) - 1) * ((2 raisedTo: 61) - 1)) isPrime} printString",
                 "(true false )");
    check_string("| trial bad | "
                 "trial := [:n | | d | n < 2 ifTrue: [false] ifFalse: [ "
                 "  d := 2. [d * d <= n and: [n \\\\ d ~= 0]] whileTrue: [d := d + 1]. "
                 "  d * d > n]]. "
                 "bad := ((0 to: 1200) , (999000 to: 1001500)) "
                 "  reject: [:n | n isPrime = (trial value: n)]. "
                 "^bad asArray printString",
                 "()");
    check_string("^(#(3215031751 2152302898747 3474749660383 341550071728321 "
                 "  3825123056546413051 561 1373653 25326001 1000000016000000063 "
                 "  318665857834031151167461 3317044064679887385961981) "
                 "  collect: [:n | n isPrime]) printString",
                 "(false false false false false false false false false false false )");

    /*
     *  raisedTo:modulo:, which isPrime is built on: primitive 211 for a
     *  receiver that is a SmallInteger or a LargePositiveInteger and a
     *  modulus above 0; the Smalltalk otherwise, by \\ for a modulus up
     *  to 2^30 or an even or negative one, by Montgomery multiplication
     *  for an odd one above.  The first check is fixed values; the others
     *  hold both to square-and-multiply by \\ for moduli on either side
     *  of each change in the count of 30-bit limbs (and so of 32-bit
     *  ones), with every limb full and with a lone top bit, and for bases
     *  larger than the modulus, negative (a LargeNegativeInteger is the
     *  Smalltalk's), zero and one.
     */
    check_string("^{3 raisedTo: 200 modulo: 1000007. (3 raisedTo: 200) \\\\ 1000007. "
                 "  2 raisedTo: 0 modulo: 7. 5 raisedTo: 3 modulo: 1. -3 raisedTo: 3 modulo: 7. "
                 "  (2 raisedTo: 100) raisedTo: (2 raisedTo: 70) modulo: (10 raisedTo: 30) + 57. "
                 "  3 raisedTo: 5 modulo: -7. 3 raisedTo: 100 modulo: (2 raisedTo: 64). "
                 "  [3 raisedTo: -1 modulo: 7] on: Error do: [:e | 'refused']} printString",
                 "(959082 959082 1 0 1 161418758359441318358990758875 -2 "
                 "15462121228172006353 'refused' )");
    check_string("| plain moduli bases bad | "
                 "plain := [:b :e :m | | r x y | r := 1. x := b \\\\ m. y := e. "
                 "  [y > 0] whileTrue: [y odd ifTrue: [r := r * x \\\\ m]. "
                 "    y := y bitShift: -1. x := x * x \\\\ m]. r]. "
                 "moduli := {(2 raisedTo: 30) + 1. (2 raisedTo: 31) - 1. (2 raisedTo: 60) - 1. "
                 "  (2 raisedTo: 60) + 1. (2 raisedTo: 61) - 1}. "
                 "bases := {0. 1. 2. -5. 123456789. (2 raisedTo: 95) + 7. (3 raisedTo: 70) negated}. "
                 "bad := OrderedCollection new. "
                 "moduli do: [:m | bases do: [:b | #(0 1 2 12345 65537) do: [:e | "
                 "  (b raisedTo: e modulo: m) = (plain value: b value: e value: m) "
                 "    ifFalse: [bad add: {b. e. m}]]]]. "
                 "^bad asArray printString",
                 "()");
    check_string("| plain moduli bases bad | "
                 "plain := [:b :e :m | | r x y | r := 1. x := b \\\\ m. y := e. "
                 "  [y > 0] whileTrue: [y odd ifTrue: [r := r * x \\\\ m]. "
                 "    y := y bitShift: -1. x := x * x \\\\ m]. r]. "
                 "moduli := {(2 raisedTo: 90) - 1. (2 raisedTo: 90) + 1. (10 raisedTo: 40) + 3}. "
                 "bases := {0. 1. 2. -5. 123456789. (2 raisedTo: 95) + 7. (3 raisedTo: 70) negated}. "
                 "bad := OrderedCollection new. "
                 "moduli do: [:m | bases do: [:b | #(0 1 2 12345 65537) do: [:e | "
                 "  (b raisedTo: e modulo: m) = (plain value: b value: e value: m) "
                 "    ifFalse: [bad add: {b. e. m}]]]]. "
                 "^bad asArray printString",
                 "()");
    /*
     *  Primitive 211 against Python's pow(b, e, m), over moduli of 300
     *  digits, 2^256 + 2^64 + 1 and 2^1278 (even, so no Montgomery could
     *  take it), with exponents of 1279 bits, a negative SmallInteger
     *  base, an exponent of 0 and Fermat's little theorem; and isPrime at
     *  sizes that took the Smalltalk a minute: the first prime above
     *  10^299, and a product of two Mersenne primes.
     */
    check_string("^{((3 raisedTo: 200) + 12345) raisedTo: (2 raisedTo: 521) + 999 "
                 "    modulo: (10 raisedTo: 299) + 669. "
                 "  -7 raisedTo: (10 raisedTo: 80) + 3 modulo: (2 raisedTo: 256) + (2 raisedTo: 64) + 1. "
                 "  ((2 raisedTo: 1000) - 1) raisedTo: (2 raisedTo: 1279) - 1 modulo: (2 raisedTo: 1278). "
                 "  12345678901234567890 raisedTo: 0 modulo: (10 raisedTo: 40). "
                 "  (10 raisedTo: 299) + 668 raisedTo: (10 raisedTo: 299) + 668 "
                 "    modulo: (10 raisedTo: 299) + 669} printString",
                 "(2618434181003358345569417291936883355591862078560264737712515832574452386"
                 "81211778475651461031890117508910260515508655453780429249061606357197353229"
                 "94512412455422051299803627367496327192688789320583692138091271820415290109"
                 "45796161871494094950702032259616889045246285699584665455292405692006936905"
                 "3531 819119493322659551218003650624252470681713690066336802750769419779316"
                 "39536943 52039660973321995409626201636820427693076311236333524026595561752"
                 "01804029836680148995404634794299419211726556486540485790077735007106396379"
                 "63244941913514987021270352976262638472963309355484504606094824202197345274"
                 "89236981377896618587826758882845623710419434572345058092068371506361736201"
                 "80065940961877459656135343542404716567272154829795282536752483267207663618"
                 "704735968440645916295167 1 1 )");
    check_string("^{((10 raisedTo: 299) + 669) isPrime. "
                 "  (((2 raisedTo: 521) - 1) * ((2 raisedTo: 607) - 1)) isPrime} printString",
                 "(true false )");

    /*
     *  KERNA-13.  The manual's figure of the collection hierarchy put
     *  Interval under ArrayedCollection; it is a direct
     *  SequenceableCollection.  The figure is read here, line by line, and
     *  each class's indentation names its superclass, which the image is
     *  asked for -- so the figure and the image cannot drift apart again.
     */
    {
        FILE       *f = fopen("manual/chapters/13-collections.tex", "rb");
        char        line[256];
        char        names[16][64];
        int         in_figure = 0, seen = 0, depth;

        CHECK(f != NULL);
        while (f && fgets(line, sizeof line, f)) {
            char       *p = line;
            size_t      n;

            if (!in_figure) {
                if (seen == 0 && strncmp(line, "\\begin{plain}", 13) == 0)
                    in_figure = 1;
                continue;
            }
            if (strncmp(line, "\\end{plain}", 11) == 0)
                break;
            while (*p == ' ')
                ++p;
            depth = (int) (p - line) / 2;
            n = strcspn(p, " \r\n");
            if (n == 0 || n >= sizeof names[0] || depth >= 16)
                continue;
            memcpy(names[depth], p, n);
            names[depth][n] = '\0';
            ++seen;
            if (depth > 0) {
                char    expr[256];

                snprintf(expr, sizeof expr,
                         "^(Smalltalk at: #%s) superclass name asString",
                         names[depth]);
                check_string(expr, names[depth - 1]);
            }
        }
        if (f)
            fclose(f);
        CHECK(seen >= 15);
    }

    /*
     *  X-21.  Every conversion of digits to an Integer -- String>>asInteger,
     *  Integer readFrom:, Number readFrom: and asNumber -- ends in
     *  Integer class>>valueOfDigits:radix:negated:, whose limb loop is
     *  quadratic in the length and interpreted: twenty thousand digits
     *  were over a second, so a caller converting a stranger's numeral
     *  without bounding it first handed over a worker.  The loop is
     *  primitive 238 now, magnitudeOfDigits:radix:, with the Smalltalk
     *  loop as its fallback.  The first check converts twenty thousand
     *  digits three ways, out of the old loop's reach within this
     *  harness's budget, checked against the remainder and bit length
     *  Python computes; the second holds the primitive to the Smalltalk
     *  loop for every radix from 2 to 36 and lengths on either side of
     *  each chunk and limb; the third is the edges: the largest
     *  SmallInteger and the first LargeInteger, 2^64 on either side,
     *  leading zeros, both cases of letter, a Symbol, and what the
     *  primitive refuses -- a character that is not a digit of the
     *  radix, a radix of 37, an Array -- answered by the Smalltalk loop
     *  as before.
     */
    check_string("| s n | s := String new: 20000. "
                 "1 to: 20000 do: [:i | s at: i put: (Character digitValue: (i - 1) * 7 + 3 \\\\ 10)]. "
                 "n := s asInteger. "
                 "^{n \\\\ 1000000007. n highBit. (Integer readFrom: s) = n. "
                 "  (Integer valueOfDigits: s radix: 10 negated: true) = n negated. "
                 "  (s copyFrom: 1 to: 12) asNumber} printString",
                 "(297040226 66437 true true 307418529630 )");
    check_string("| bad s | bad := OrderedCollection new. "
                 "2 to: 36 do: [:b | #(1 9 10 11 18 19 20 40 61) do: [:len | "
                 "  s := String new: len. "
                 "  1 to: len do: [:i | s at: i put: "
                 "    (Character digitValue: (i * 7919 + (b * 31) + len) \\\\ b)]. "
                 "  (Integer magnitudeOfDigits: s radix: b) "
                 "    = (Integer limbMagnitudeOfDigits: s radix: b) ifFalse: [bad add: {b. s}]. "
                 "  s := s asLowercase. "
                 "  (Integer magnitudeOfDigits: s radix: b) "
                 "    = (Integer limbMagnitudeOfDigits: s radix: b) ifFalse: [bad add: {b. s}]]]. "
                 "^bad asArray printString",
                 "()");
    check_string("^{Integer magnitudeOfDigits: '4611686018427387903' radix: 10. "
                 "  (Integer magnitudeOfDigits: '4611686018427387903' radix: 10) class name. "
                 "  (Integer magnitudeOfDigits: '4611686018427387904' radix: 10) class name. "
                 "  Integer magnitudeOfDigits: '18446744073709551615' radix: 10. "
                 "  Integer magnitudeOfDigits: '18446744073709551616' radix: 10. "
                 "  Integer magnitudeOfDigits: '0000000000000000000000' radix: 10. "
                 "  Integer magnitudeOfDigits: 'zzzzzzzzzzzzz' radix: 36. "
                 "  Integer magnitudeOfDigits: 'ZZZZZZZZZZZZZ' radix: 36. "
                 "  Integer magnitudeOfDigits: #'1111111111111111111111111111' radix: 2. "
                 "  (Integer magnitudeOfDigits: '12345678901x' radix: 10) "
                 "    = (Integer limbMagnitudeOfDigits: '12345678901x' radix: 10). "
                 "  [Integer magnitudeOfDigits: '12345678901' radix: 37] "
                 "    on: Error do: [:e | 'refused']. "
                 "  Integer magnitudeOfDigits: '1234567890123' asArray radix: 10. "
                 "  '-123456789012345678901234567890' asInteger. "
                 "  Number readFrom: '36rZZZZZZZZZZZZZ'} printString",
                 "(4611686018427387903 SmallInteger LargePositiveInteger 18446744073709551615 "
                 "18446744073709551616 0 170581728179578208255 170581728179578208255 268435455 "
                 "true 5079438276110758 1234567890123 -123456789012345678901234567890 "
                 "170581728179578208255 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, the compiler group's mediums: COMP-6, COMP-8, COMP-9, COMP-7,
 *  COMP-17, KERNB-3, BB-1.  Image-side doIts, as test_bugs8n_vm's.
 */
static void
test_bugs8c_comp(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  COMP-6.  A definition whose superclass is the class itself, or one
     *  of its subclasses, made the hierarchy a cycle, and the reshape laid
     *  the class out again under its own copy for ever.  Both forms are
     *  refused now, and Qi, its method and its subclass are as they were.
     *  Before: the first definition never returned.
     */
    check_string("| def r qi | "
                 "def := [:sup :name :iv | sup subclass: name instanceVariableNames: iv "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c']. "
                 "qi := def value: Object value: #Bugs8cQi value: 'a'. "
                 "qi compile: 'm ^a' classified: 'probe' notifying: nil. "
                 "def value: qi value: #Bugs8cQj value: 'b'. "
                 "r := OrderedCollection new. "
                 "r add: ([def value: qi value: #Bugs8cQi value: 'a'] "
                 "  on: Error do: [:e | e return: e messageText]). "
                 "r add: ([def value: (Smalltalk at: #Bugs8cQj) value: #Bugs8cQi value: 'a'] "
                 "  on: Error do: [:e | e return: e messageText]). "
                 "r add: (Smalltalk at: #Bugs8cQi) == qi; add: qi superclass name; "
                 "  add: (Smalltalk at: #Bugs8cQj) superclass == qi; add: qi subclasses size; "
                 "  add: (qi includesSelector: #m). "
                 "^r asArray printString",
                 "('Bugs8cQi cannot be its own superclass' "
                 "'Bugs8cQj inherits from Bugs8cQi, so it cannot be Bugs8cQi''s superclass' "
                 "true Object true 1 true )");

    /*
     *  COMP-8.  The loader gave `new ^super new initialize' to every
     *  package class, so below another package class `new' sent
     *  initialize once per level: ZeroDivide three times, RestUserError
     *  four.  Now only the top of each chain has one -- Exception and
     *  Initialized -- and the rest inherit it; Subinitialized, whose
     *  initialize counts, initializes once.  Before: (true true false true
     *  true true true true 4 ).
     */
    check_string("^(({Exception. Error. ArithmeticError. ZeroDivide. RestError. RestUserError. "
                 "  Initialized. Subinitialized} collect: [:k | k class includesSelector: #new]) "
                 "  asArray , {Subinitialized new count}) printString",
                 "(true false false false false false true false 2 )");

    /*
     *  COMP-9.  A class definition's names are read as the closure
     *  dialect reads a name, underscore and all, which is how the
     *  bootstrap read them from the file: `b_c' is one variable, at
     *  run time as at bootstrap, through a redefinition and through
     *  TonelReader, and the method naming it keeps the instance
     *  variable.  A word that is not a name is refused, not split.
     *  Before: ('a' 'b' 'c' 'd' 'e1' ) for the scan, ('a' 'b' 'c' 'd' )
     *  for the redefinition with b_c Undeclared, ('a' 'b' 'c' ) for Ub,
     *  and ('x' 'y' 'z' ) for the bad string.
     */
    check_string("| cls r o ub | "
                 "cls := Object subclass: #Bugs8cAdv instanceVariableNames: 'a b_c' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c'. "
                 "cls compile: 'under_score: x_y b_c := x_y. ^b_c' classified: 'probe' notifying: nil. "
                 "cls compile: 'bc ^b_c' classified: 'probe' notifying: nil. "
                 "o := cls new. o under_score: 7. "
                 "r := OrderedCollection new. "
                 "r add: (Scanner new scanFieldNames: 'a b_c  _d e1'). "
                 "Object subclass: #Bugs8cAdv instanceVariableNames: 'a b_c d' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c'. "
                 "r add: (Smalltalk at: #Bugs8cAdv) instVarNames; add: o bc; "
                 "  add: (Undeclared includesKey: #b_c). "
                 "ub := TonelReader loadString: 'Class { #name : ''Bugs8cUb'', #superclass : ''Object'', "
                 "  #instVars : [ ''a_b'', ''_c'' ], #category : ''Bugs8c'' }' named: 'Bugs8cUb.class.st'. "
                 "r add: (Smalltalk at: #Bugs8cUb) instVarNames. "
                 "r add: ([Scanner new scanFieldNames: '3x y-z'] on: Error do: [:e | e return: e messageText]). "
                 "^r asArray printString",
                 "(('a' 'b_c' '_d' 'e1' ) ('a' 'b_c' 'd' ) 7 false ('a_b' '_c' ) "
                 "'''3x'' is not a variable name' )");

    /*
     *  COMP-7.  A class variable no bootstrapped method names is in its
     *  class's pool now, as the definition declares it: String's
     *  StringBlter and the four others 1983 declares and never reads.
     *  `String definition' names it, and a method compiled at run time
     *  binds the class variable rather than a name in Undeclared.
     *  Before: (false false false false false false 'Undeclared' ).
     */
    check_string("| r m | r := OrderedCollection new. "
                 "#(#(#String #StringBlter) #(#BitEditor #ColorButtons) "
                 "  #(#Browser #MethodMoveCategory) #(#CompiledMethod #SpecialConstants) "
                 "  #(#MessageNode #ThenFlag)) do: [:pair | "
                 "    r add: ((Smalltalk at: pair first) classPool includesKey: pair last)]. "
                 "r add: (String definition includesSubstring: 'StringBlter'). "
                 "String class compile: 'bugs8cBlter ^StringBlter' classified: 'probe' notifying: nil. "
                 "m := String class compiledMethodAt: #bugs8cBlter. "
                 "r add: ((m refersToLiteral: (String classPool associationAt: #StringBlter ifAbsent: [nil])) "
                 "  ifTrue: ['class variable'] ifFalse: [(Undeclared includesKey: #StringBlter) "
                 "    ifTrue: ['Undeclared'] ifFalse: ['?']]). "
                 "String class removeSelector: #bugs8cBlter. "
                 "^r asArray printString",
                 "(true true true true true true 'class variable' )");

    /*
     *  COMP-17.  A 1983 pool variable is its pool's and not a global:
     *  Smalltalk has no Space, Tab, Read or Write, FilePool holds its three
     *  and nothing a FilePool class merely named, TextConstants does not
     *  hold itself, and FileStream>>writing reads FilePool's own Write.
     *  So a class may be called Space, at run time, and text still
     *  composes.  Before: (true true true true (FilePool Read Shorten
     *  Transcript Write ) true false true ) and `Space already exists!
     *  Proceed will store over it'.
     */
    check_string("^{Smalltalk includesKey: #Space. Smalltalk includesKey: #Tab. "
                 "Smalltalk includesKey: #Read. Smalltalk includesKey: #Write. "
                 "FilePool keys asSortedCollection asArray. "
                 "TextConstants includesKey: #TextConstants. "
                 "(FileStream compiledMethodAt: #writing) "
                 "  refersToLiteral: (FilePool associationAt: #Write). "
                 "Smalltalk includesKey: #Transcript} printString",
                 "(false false false false (Read Shorten Write ) false true true )");
    check_string("| r c | r := OrderedCollection new. "
                 "c := [Object subclass: #Space instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c'] "
                 "  on: Error do: [:e | e return: e messageText]. "
                 "r add: c printString. "
                 "[r add: ([('hello world' asParagraph compositionRectangle) printString] "
                 "  on: Error do: [:e | e return: e messageText])] "
                 "  ensure: [(c isKindOf: Behavior) ifTrue: [c removeFromSystem]]. "
                 "^r asArray printString",
                 "('Space' '0@0 corner: 93@26' )");

    /*
     *  And a package that defines Space and Write at bootstrap leaves the
     *  pooled classes' methods reading the pools: a file is written and
     *  read back, and a paragraph composes.  Before: `bitAnd: (sent to a
     *  Write class)' three times, an empty file, and `asciiValue (sent to
     *  a Space class)'.
     */
    {
        char    dir[] = "/tmp/st2026-bugs8c-XXXXXX";
        char    path[600];
        char    cwd[400];
        char    command[2048];
        char    text[16384];
        FILE   *f;

        if (!mkdtemp(dir)) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL COMP-17: no temporary directory\n");
        } else {
            snprintf(path, sizeof path, "%s/pkg", dir);
            (void) mkdir(path, 0755);
            snprintf(path, sizeof path, "%s/pkg/package.st", dir);
            f = fopen(path, "w");
            if (f) {
                fprintf(f, "Package { #name : 'Bugs8cSp' }\n");
                fclose(f);
            }
            snprintf(path, sizeof path, "%s/pkg/Space.class.st", dir);
            f = fopen(path, "w");
            if (f) {
                fprintf(f, "Class { #name : 'Space', #superclass : 'Object',"
                           " #category : 'Bugs8cSp' }\n");
                fclose(f);
            }
            snprintf(path, sizeof path, "%s/pkg/Write.class.st", dir);
            f = fopen(path, "w");
            if (f) {
                fprintf(f, "Class { #name : 'Write', #superclass : 'Object',"
                           " #category : 'Bugs8cSp' }\n");
                fclose(f);
            }
            if (!getcwd(cwd, sizeof cwd))
                cwd[0] = '\0';
            snprintf(path, sizeof path, "%s/sp.profile", dir);
            f = fopen(path, "w");
            if (f) {
                fprintf(f, "Profile { #name : 'bugs8csp',"
                           " #requires : [ '%s/profiles/st2026' ],"
                           " #dialect : 'closures', #packages : [ '%s/pkg' ] }\n",
                        cwd, dir);
                fclose(f);
            }
            snprintf(command, sizeof command,
                     "\"$ST2026\" -bootstrap -profile %s/sp.profile -eval"
                     " \"| f | f := FileStream fileNamed: '%s/written.txt'."
                     " f nextPutAll: 'abc'. f close."
                     " ^{(FileStream oldFileNamed: '%s/written.txt') contentsOfEntireFile."
                     " [('hello world' asParagraph compositionRectangle) printString]"
                     " on: Error do: [:e | e messageText]. Space name. Write name}\"",
                     dir, dir, dir);
            bugs7f_shell(dir, command, text, sizeof text);
            bugs7f_expect(text, "('abc' '0@0 corner: 93@26' Space Write )",
                          "COMP-17 a package's Space and Write leave the pools alone");
            snprintf(command, sizeof command, "rm -rf '%s'", dir);
            (void) system(command);
        }
    }

    /*
     *  KERNB-3.  A class's suite holds its superclasses' tests when
     *  shouldInheritSelectors says so, as Pharo's does: a concrete class
     *  under an abstract one runs the abstract one's tests, a class with
     *  no tests of its own runs its superclass's, a subclass of a concrete
     *  class that adds tests runs only those, and an override answering
     *  true is obeyed.  A `test...:' helper is no test.
     *  Before: ((testTwo ) (testThree ) () (testFour )
     *  (testHelper: testOne )).
     */
    check_string("| def abs conc sub empty forced r | "
                 "def := [:name :sup | sup subclass: name instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c-Tests']. "
                 "abs := def value: #Bugs8cAbsTest value: TestCase. "
                 "conc := def value: #Bugs8cConcTest value: abs. "
                 "sub := def value: #Bugs8cSubTest value: conc. "
                 "empty := def value: #Bugs8cEmptyTest value: conc. "
                 "forced := def value: #Bugs8cForcedTest value: conc. "
                 "abs class compile: 'isAbstract ^self name == #Bugs8cAbsTest' classified: 'x' notifying: nil. "
                 "abs compile: 'testOne self assert: true' classified: 'x' notifying: nil. "
                 "abs compile: 'testHelper: x self assert: x' classified: 'x' notifying: nil. "
                 "conc compile: 'testTwo self assert: true' classified: 'x' notifying: nil. "
                 "sub compile: 'testThree self assert: true' classified: 'x' notifying: nil. "
                 "forced compile: 'testFour self assert: true' classified: 'x' notifying: nil. "
                 "forced class compile: 'shouldInheritSelectors ^true' classified: 'x' notifying: nil. "
                 "r := {conc. sub. empty. forced} "
                 "  collect: [:k | (k suite tests collect: [:t | t testSelector]) asArray]. "
                 "r := r asArray , {abs testSelectors asArray}. "
                 "{forced. empty. sub. conc. abs} do: [:k | k removeFromSystem]. "
                 "^r printString",
                 "((testOne testTwo ) (testThree ) (testOne testTwo ) "
                 "(testFour testOne testTwo ) (testOne ) )");

    /*
     *  BB-1.  A WeakMessageSend does not keep its receiver: once that has
     *  been collected the send answers nil and is not made.  A
     *  FinalizationRegistry tells each registration's finalizer once its
     *  object has gone -- an object registered twice is told twice, one
     *  taken back with remove: is not told -- and keeps a live one.  The
     *  objects are made in methods that have returned, so that no stack
     *  slot of this doIt still names them, and the finalization queue is
     *  drained by hand for the reason the Bugs4 MEM-2 checks give.
     *  Before: FinalizationRegistry and WeakMessageSend were nil and
     *  asWeakMessageSend was not understood -- (0 () 0 nil nil nil false
     *  0 nil 0 true false UndefinedObject ...).
     */
    check_string("| cls reg log keep send live r | "
                 "Finalizer drainSignalling: nil. "
                 "cls := Object subclass: #Bugs8cFin instanceVariableNames: 'log name' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c'. "
                 "cls compile: 'log: aLog name: aString log := aLog. name := aString' "
                 "  classified: 'x' notifying: nil. "
                 "cls compile: 'finalize log add: name' classified: 'x' notifying: nil. "
                 "cls class compile: 'register: reg log: log | a b c d | "
                 "  a := Object new. b := Object new. c := Object new. d := Object new. "
                 "  reg add: a finalizer: (self new log: log name: ''a''). "
                 "  reg add: b finalizer: (self new log: log name: ''b1''). "
                 "  reg add: b finalizer: (self new log: log name: ''b2''). "
                 "  reg add: c finalizer: (self new log: log name: ''c''). "
                 "  reg add: d finalizer: (self new log: log name: ''d''). "
                 "  reg remove: c. ^d' classified: 'x' notifying: nil. "
                 "cls class compile: 'weakSend "
                 "  ^(MessageSend receiver: Object new selector: #yourself) asWeakMessageSend' "
                 "  classified: 'x' notifying: nil. "
                 "reg := FinalizationRegistry new. log := OrderedCollection new. "
                 "keep := cls register: reg log: log. send := cls weakSend. "
                 "live := (MessageSend receiver: 3 selector: #+ argument: 4) asWeakMessageSend. "
                 "r := OrderedCollection new. r add: reg size. "
                 "Smalltalk garbageCollect. Finalizer drainSignalling: nil. "
                 "r add: log asSortedCollection asArray; add: reg size; "
                 "  add: send receiver; add: send value; add: live value; "
                 "  add: (reg remove: keep) == keep; add: reg size; "
                 "  add: (reg remove: keep ifAbsent: [#absent]); "
                 "  add: log size; "
                 "  add: Object new finalizationRegistry == FinalizationRegistry default; "
                 "  add: FinalizationRegistry default notNil; "
                 "  add: live asMessageSend class name; add: live printString. "
                 "cls removeFromSystem. "
                 "^r asArray printString",
                 "(4 ('a' 'b1' 'b2' ) 1 nil nil 7 true 0 absent 3 true true "
                 "MessageSend 'a WeakMessageSend(+)' )");

    /*
     *  And SUnit takes what Pharo's tests ask of it: a test marked
     *  <expectedFailure> passes by failing or raising and fails by
     *  passing, and timeLimit: and skipOnPharoCITestingEnvironment are
     *  understood.  Before: (4 1 (testFails ) 2 ), every expected
     *  failure counted against the suite and the limit a
     *  doesNotUnderstand.
     */
    check_string("| cls r | "
                 "cls := TestCase subclass: #Bugs8cExpectedTest instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8c-Tests'. "
                 "cls compile: 'testFails <expectedFailure> self assert: false' "
                 "  classified: 'x' notifying: nil. "
                 "cls compile: 'testRaises <expectedFailure> ^1 / 0' "
                 "  classified: 'x' notifying: nil. "
                 "cls compile: 'testPasses <expectedFailure> self assert: true' "
                 "  classified: 'x' notifying: nil. "
                 "cls compile: 'testLimit self timeLimit: 60. "
                 "  self skipOnPharoCITestingEnvironment. self assert: true' "
                 "  classified: 'x' notifying: nil. "
                 "r := cls suite run. "
                 "r := {r runCount. r passedCount. "
                 "  (r failures collect: [:each | each key testSelector]) asArray. "
                 "  r errorCount}. "
                 "cls removeFromSystem. "
                 "^r printString",
                 "(4 3 (testPasses ) 0 )");

    /*
     *  And under pharo-announcements, which now loads WeakAnnouncerTest:
     *  every way of subscribing weakly subscribes, and a weak subscriber
     *  nothing else holds is collected and its subscription taken out.
     *  Before: `receiver:selector: (sent to a UndefinedObject)',
     *  `asWeakMessageSend (sent to a MessageSend)' and
     *  `finalizationRegistry (sent to a WeakAnnouncementSubscription)'.
     */
    {
        char    dir[] = "/tmp/st2026-bugs8c-XXXXXX";
        char    command[2048];
        char    text[16384];

        if (!mkdtemp(dir)) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL BB-1: no temporary directory\n");
        } else {
            snprintf(command, sizeof command,
                     "\"$ST2026\" -bootstrap -profile profiles/pharo-announcements.profile"
                     " -eval \"| r | r := WeakAnnouncerTest suite run."
                     " ^{[Announcer new weak when: Announcement send: #yourself"
                     " to: Object new] on: Error do: [:e | e messageText]."
                     " [(Announcer new when: Announcement send: #yourself"
                     " to: Object new) makeWeak] on: Error do: [:e | e messageText]."
                     " [Announcer new weak when: Announcement do: [:x | x]"
                     " for: Object new] on: Error do: [:e | e messageText]."
                     " r printString}\"");
            bugs7f_shell(dir, command, text, sizeof text);
            bugs7f_expect(text,
                          "a WeakAnnouncementSubscription (an Object subscribes to"
                          " Announcement) a WeakAnnouncementSubscription (an Object"
                          " subscribes to Announcement) a WeakAnnouncementSubscription"
                          " (an Object subscribes to Announcement) '34 run, 34 passed,"
                          " 0 failed, 0 errors' )",
                          "BB-1 weak subscriptions under pharo-announcements");
            snprintf(command, sizeof command, "rm -rf '%s'", dir);
            (void) system(command);
        }
    }

    /*
     *  KERNB-3, the follow-up.  The collection protocol Pharo's inherited
     *  tests ask of every collection: detect:ifFound:[ifNone:],
     *  isEmptyOrNil (and nil's and Object's), copyWithAll:,
     *  copyWithoutFirst[OccurrenceOf]:, asMultilineString with a carriage
     *  return between lines, SortedCollection>>addNoSort: then reSort, a
     *  Bag's `,' and a Set's union:, and a class's protocolNames and
     *  selectorsInProtocol:.  Before: none of them was understood, and
     *  the answer was nil for each but union:, `,' and reSort.
     */
    check_string("^{#(1 2 3) detect: [:e | e > 1] ifFound: [:e | e * 10] ifNone: [0]. "
                 "#(1 2 3) detect: [:e | e > 5] ifFound: [:e | e] ifNone: [#none]. "
                 "#(1 2 3) detect: [:e | e > 5] ifFound: [:e | e]. "
                 "#(1 2 3) detect: [:e | e = 2] ifFound: [#found]. "
                 "#() isEmptyOrNil. #(1) isEmptyOrNil. nil isEmptyOrNil. 3 isEmptyOrNil. "
                 "'Hello' copyWithAll: 'World'. #(a b) copyWithAll: #(c d). "
                 "((OrderedCollection with: 1) copyWithAll: #(2 3)) asArray. "
                 "((Set with: #a) copyWithAll: #(b a)) size. "
                 "'HelloWorld' copyWithoutFirst: $o. "
                 "#(a b a c) copyWithoutFirstOccurrenceOf: #a. "
                 "#(a b c) asMultilineString asArray collect: [:c | c asciiValue]. "
                 "'abc' asMultilineString = #(a b c) asMultilineString. "
                 "(SortedCollection new addNoSort: 3; addNoSort: 1; addNoSort: 2; "
                 "  reSort; yourself) asArray. "
                 "((Bag withAll: #(1 2)) , #(2 3)) size. "
                 "((Set withAll: #(1 2)) union: #(2 3)) asSortedCollection asArray. "
                 "(Dictionary protocolNames includes: #accessing). "
                 "((Dictionary selectorsInProtocol: 'accessing') includes: #at:put:). "
                 "(Dictionary selectorsInProtocol: #noSuchProtocol) isEmpty} printString",
                 "(20 none nil found true false true false 'HelloWorld' (a b c d ) "
                 "(1 2 3 ) 2 'HellWorld' (b a c ) (97 13 98 13 99 ) true (1 2 3 ) "
                 "4 (1 2 3 ) true true true )");

    /*
     *  And a method's equal literals are one literal, as the 1983 Encoder's
     *  LiteralDictionary and Pharo's compiler make them -- of one class
     *  only: 3 and 3.0 stay two, and so do 'a' and #a and #(1) and #(1.0).
     *  Before: ((false false false false false false ) 12 ).
     */
    check_string("| m | Object compile: 'bugs8cLiterals ^{''a'' == ''a''. "
                 "  #(1 $a ''x'') == #(1 $a ''x''). 1.5 == 1.5. 3 == 3.0. "
                 "  ''a'' == #a. #(1) == #(1.0)}' classified: 'x' notifying: nil. "
                 "m := Object compiledMethodAt: #bugs8cLiterals. "
                 "^[{Object new bugs8cLiterals. m numLiterals} printString] "
                 "  ensure: [Object removeSelector: #bugs8cLiterals]",
                 "((true true true false false false ) 8 )");

    /*
     *  And under pharo-collections, the keyed collection that is not a
     *  Dictionary: two SmallDictionaries joined with `,' and with union:,
     *  its keys sorted through addNoSort:, and every message in
     *  Dictionary's public protocols understood by a SmallDictionary and
     *  by its class.  Before: `key (sent to a SmallInteger)',
     *  `keysAndValuesDo: (sent to a Set)', `addNoSort: (sent to a
     *  SortedCollection)' and `protocolNames (sent to a Dictionary class)'.
     */
    {
        char    dir[] = "/tmp/st2026-bugs8c-XXXXXX";
        char    command[4096];
        char    text[16384];

        if (!mkdtemp(dir)) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL KERNB-3: no temporary directory\n");
        } else {
            snprintf(command, sizeof command,
                     "\"$ST2026\" -bootstrap -profile profiles/pharo-collections.profile"
                     " -eval \"| a b missing |"
                     " a := SmallDictionary new. a at: 1 put: #one; at: 2 put: #two."
                     " b := SmallDictionary new. b at: 2 put: #deux; at: 3 put: #three."
                     " missing := OrderedCollection new."
                     " {Dictionary. Dictionary class} with: {a. a class} do: [:proto :it |"
                     "   proto protocolNames do: [:p | (#('private' 'print' 'undeclared'"
                     "     'copy' 'compar' '*') anySatisfy: [:x | p asString beginsWith: x])"
                     "       ifFalse: [(proto selectorsInProtocol: p) do: [:s |"
                     "         (it respondsTo: s) ifFalse: [missing add: s]]]]]."
                     " ^{(a , b) associations asSortedCollection asArray."
                     " ((a union: b) includes: #three)."
                     " (SmallDictionary new at: #b put: 1; at: #a put: 2; yourself)"
                     "   keysSortedSafely asArray."
                     " missing asArray}\"");
            bugs7f_shell(dir, command, text, sizeof text);
            bugs7f_expect(text,
                          "((1->one 2->deux 3->three ) true (a b ) () )",
                          "KERNB-3 a SmallDictionary's , union: keysSortedSafely"
                          " and Dictionary's protocols");
            snprintf(command, sizeof command, "rm -rf '%s'", dir);
            (void) system(command);
        }
    }

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, the VM group's mediums: INTERP-13, KERNB-7, INTERP-14,
 *  KERNB-2, OM-1, OM-4.  Image-side doIts, as test_bugs8m_vm's.
 */
static void
test_bugs8n_vm(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  INTERP-13.  A `^' from a block through an ensure: or ifCurtailed:
     *  is sent as aboutToReturn:through:, three pushes the bytecode did
     *  not count.  A block at its frame's deepest point when it returned
     *  -- ten temporaries and `^t1' -- had room for two, and the send went
     *  to a nil temporary.  `^self' with thirteen temporaries pushes all
     *  three onto a full frame; a dead home's cannotReturn: two.  Before:
     *  the first two were 'Message not understood: aboutToReturn:through:
     *  (sent to a UndefinedObject)', with the unwind block run.
     */
    check_string("| cls r | "
                 "cls := Object subclass: #Bugs8nUnwind instanceVariableNames: 'log' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8n'. "
                 "cls compile: 'log ^log' classified: 'probe' notifying: nil. "
                 "cls compile: 'deep10 log := OrderedCollection new. "
                 "  [| t1 t2 t3 t4 t5 t6 t7 t8 t9 t10 | t1 := 7. ^t1] "
                 "    ensure: [log add: #e]. ^0' classified: 'probe' notifying: nil. "
                 "cls compile: 'curtail10 log := OrderedCollection new. "
                 "  [| t1 t2 t3 t4 t5 t6 t7 t8 t9 t10 | t1 := 7. ^t1] "
                 "    ifCurtailed: [log add: #c]. ^0' classified: 'probe' notifying: nil. "
                 "cls compile: 'self13 log := OrderedCollection new. "
                 "  [| t1 t2 t3 t4 t5 t6 t7 t8 t9 t10 t11 t12 t13 | ^self] "
                 "    ensure: [log add: #s]. ^0' classified: 'probe' notifying: nil. "
                 "cls compile: 'dead ^[| t1 t2 t3 t4 t5 t6 t7 t8 t9 t10 t11 t12 t13 | ^self]' "
                 "  classified: 'probe' notifying: nil. "
                 "r := OrderedCollection new. "
                 "#(#deep10 #curtail10 #self13) do: [:sel | | o v | o := cls new. "
                 "  v := [o perform: sel] on: Error do: [:e | e return: e messageText]. "
                 "  r add: (v == o ifTrue: [#self] ifFalse: [v]); add: o log asArray]. "
                 "r add: ([cls new dead value] on: Error do: [:e | e return: e messageText]). "
                 "^r asArray printString",
                 "(7 (e ) 7 (c ) self (s ) 'return from a method that has already returned' )");

    /*
     *  KERNB-7.  A reshape lays every subclass out again in a class made
     *  by copyForValidation, which copied Class's eight fields and not the
     *  metaclass's, so each subclass's class-instance variables were nil
     *  afterwards.  B and C keep `registry' through B gaining an instance
     *  variable (C is re-laid) and then A gaining one (B and C both).
     *  Before: (bValue nil nil nil ).
     */
    check_string("| def a b c r | "
                 "def := [:sup :name :ivars | sup subclass: name instanceVariableNames: ivars "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8n']. "
                 "a := def value: Object value: #Bugs8nCivA value: 'x'. "
                 "b := def value: a value: #Bugs8nCivB value: 'y'. "
                 "c := def value: b value: #Bugs8nCivC value: 'z'. "
                 "b class instanceVariableNames: 'registry'. "
                 "b class compile: 'registry ^registry' classified: 'probe' notifying: nil. "
                 "b class compile: 'registry: x registry := x' classified: 'probe' notifying: nil. "
                 "b registry: #bValue. c registry: #cValue. "
                 "r := OrderedCollection new. "
                 "def value: a value: #Bugs8nCivB value: 'y y2'. "
                 "r add: (Smalltalk at: #Bugs8nCivB) registry; add: (Smalltalk at: #Bugs8nCivC) registry. "
                 "def value: Object value: #Bugs8nCivA value: 'w x'. "
                 "r add: (Smalltalk at: #Bugs8nCivB) registry; add: (Smalltalk at: #Bugs8nCivC) registry. "
                 "^r asArray printString",
                 "(bValue cValue bValue cValue )");

    /*
     *  INTERP-14.  valueWithArguments:, perform:withArguments: and
     *  withArgs:executeMethod: spread the Array onto the sender's stack and
     *  refused one that did not fit: from a method of seven temporaries --
     *  over the small-context floor, so three slots spare -- five block
     *  arguments and six or seven method arguments were too many.  The
     *  elements go into the new frame from the Array now, and a
     *  not-understood selector of six arguments is delivered as
     *  doesNotUnderstand:.  Before: (cannot cannot cannot cannot) and the
     *  last a `cannot spread' Error rather than a MessageNotUnderstood.
     */
    check_string("| cls try | "
                 "cls := Object subclass: #Bugs8nSpread instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8n'. "
                 "cls compile: 'a: x b: y c: z d: w e: v f: u g: s ^x + y + z + w + v + u + s' "
                 "  classified: 'probe' notifying: nil. "
                 "cls compile: 'vwa7: blk args: args | t1 t2 t3 t4 t5 t6 t7 | "
                 "  ^blk valueWithArguments: args' classified: 'probe' notifying: nil. "
                 "cls compile: 'perf7: sel args: args | t1 t2 t3 t4 t5 t6 t7 | "
                 "  ^self perform: sel withArguments: args' classified: 'probe' notifying: nil. "
                 "cls compile: 'exec7: args | t1 t2 t3 t4 t5 t6 t7 | "
                 "  ^self withArgs: args executeMethod: (self class compiledMethodAt: #a:b:c:d:e:f:g:)' "
                 "  classified: 'probe' notifying: nil. "
                 "try := [:blk | blk on: Error do: [:e | e return: "
                 "  ((e messageText includesSubstring: 'cannot spread') "
                 "    ifTrue: [#cannot] ifFalse: [e class name])]]. "
                 "^{try value: [cls new vwa7: [:p :q :r :s :t | p + q + r + s + t] "
                 "    args: #(1 2 3 4 5)]. "
                 "  try value: [cls new vwa7: [:a :b :c :d :e :f :g :h :i :j :k :l :m :n :o | o] "
                 "    args: (1 to: 15) asArray]. "
                 "  try value: [cls new perf7: #a:b:c:d:e:f:g: args: #(1 2 3 4 5 6 7)]. "
                 "  try value: [cls new exec7: #(1 2 3 4 5 6 7)]. "
                 "  [cls new perf7: #zork:a:b:c:d:e: args: #(1 2 3 4 5 6)] "
                 "    on: MessageNotUnderstood do: [:e | e return: e message arguments]} "
                 "  printString",
                 "(15 15 28 28 (1 2 3 4 5 6 ) )");

    /*
     *  The simulator's closure activation stored the copied values and
     *  raised the stack pointer over them afterwards, and a collection
     *  marks a context only as far as its stack pointer and nils the rest
     *  (Bugs08 OM-4, which made collections frequent enough for
     *  test_serve_faults' GUI-5 probe to meet it: `subscript is out of
     *  bounds: 1', `Simulated message * not understood').  A closure
     *  whose at: collects puts a collection between every two stores: six
     *  copied values, more than this doIt's temporaries, came back as
     *  (1 2 nil nil nil 6 ) and the simulation sent + to nil.
     */
    check_string("| cls outer fake ctx | "
                 "cls := BlockClosure variableSubclass: #Bugs8nGCClosure "
                 "  instanceVariableNames: '' classVariableNames: '' "
                 "  poolDictionaries: '' category: 'Bugs8n'. "
                 "cls compile: 'at: i Smalltalk garbageCollect. ^super at: i' "
                 "  classified: 'probe' notifying: nil. "
                 "outer := [:a :b :c :d :e :f | [a + b + c + d + e + f]] "
                 "  valueWithArguments: #(1 2 3 4 5 6). "
                 "fake := cls new: outer basicSize. "
                 "1 to: 3 do: [:i | fake instVarAt: i put: (outer instVarAt: i)]. "
                 "1 to: outer basicSize do: [:i | "
                 "  fake basicAt: i put: (outer basicAt: i)]. "
                 "ctx := thisContext activateClosure: fake withArgs: #(). "
                 "^{(1 to: 6) collect: [:i | ctx at: i]. "
                 "  [ContextPart runSimulated: fake] "
                 "    on: Error do: [:e | e messageText]} printString",
                 "((1 2 3 4 5 6 ) 21 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, the object memory's lows (group 1a).  Image-side doIts.
 */
static void
test_bugs8l_1a(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  OM-8.  becomeForward: left the target its own identity hash, so an
     *  IdentityDictionary keyed by the source held the target in the
     *  source's bucket: `at: b' absent and `at: b put:' a second key.  The
     *  target takes the source's hash now, as in Pharo; {a. b} forwarded
     *  in bulk to {b. c} gives b a's hash and c b's (what named a names b
     *  afterwards, and what named b names c); and a Symbol or nil
     *  forwarded to keeps its own, which the VM looks it up by.  Presized,
     *  so that a probe from the target's own hash cannot wrap round to the
     *  source's slot.  Before: (absent false false 2 false false true ...).
     */
    check_string("| a b c ha hb d s sel hs r | "
                 "a := Object new. b := Object new. c := Object new. "
                 "ha := a identityHash. hb := b identityHash. "
                 "d := IdentityDictionary new: 64. d at: a put: #found. "
                 "s := IdentitySet new: 64. s add: a. "
                 "a becomeForward: b. "
                 "r := OrderedCollection new. "
                 "r add: (d at: b ifAbsent: [#absent]); add: (s includes: b); "
                 "  add: b identityHash = ha. "
                 "d at: b put: 2. r add: d size. "
                 "a := Object new. b := Object new. ha := a identityHash. "
                 "hb := b identityHash. "
                 "{a. b} elementsForwardIdentityTo: {b. c}. "
                 "r add: a identityHash = ha; add: b identityHash = hb; add: a ~~ b. "
                 "sel := #printString. hs := sel identityHash. "
                 "Object new becomeForward: sel. "
                 "hb := nil identityHash. Object new becomeForward: nil. "
                 "r add: sel identityHash = hs; add: 3 printString; "
                 "  add: nil identityHash = hb. "
                 "^r asArray printString",
                 "(found true true 1 true true true true '3' true )");

    /*
     *  OM-9.  become: let a guaranteed pointer exchange bodies with any
     *  object of its class, whatever its size, and did not pin the
     *  ProcessorScheduler or the finalization Semaphore at all: the
     *  special selectors and the CharacterTable taken from a two- and a
     *  one-slot Array, every special send and every String at: read past
     *  the body, without end; Processor forwarded or swapped stopped the
     *  image at the next fork.  Each is refused now; Smalltalk still
     *  grows, and the special selectors still swap with a copy of their
     *  own size.  In a child, because the old behaviour never ends.  The
     *  probe waits first: C learns the mourn Semaphore when the
     *  finalization process first drains, and an -eval runs before it has.
     */
    {
        char    dir[] = "/tmp/st2026-bugs8l-om9-XXXXXX";
        char    command[4096];

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL OM-9: cannot make a scratch directory\n");
        } else {
            snprintf(command, sizeof command,
                ST_TEST_TIMEOUT " 120 \"$ST2026\" -bootstrap -profile " PROFILE
                " -eval \"| t n | t := [:b | [b value. #accepted] on: Error"
                " do: [:e | e return: #refused]]. n := Smalltalk basicSize."
                " (Delay forMilliseconds: 100) wait."
                " ({t value: [Smalltalk specialSelectors become: (Array new: 2)]."
                " t value: [Character characterTable become: (Array new: 1)]."
                " t value: [Processor becomeForward: Object new]."
                " t value: [Processor become: ProcessorScheduler basicNew]."
                " t value: [Finalizer mournSemaphore become: Semaphore new]."
                " t value: [Finalizer mournSemaphore becomeForward: Semaphore new]."
                " t value: [Smalltalk specialSelectors become:"
                " Smalltalk specialSelectors copy]."
                " t value: [1 to: 3000 do: [:i |"
                " Smalltalk at: ('Bugs8lG', i printString) asSymbol put: i]]."
                " Smalltalk basicSize > n. 'abc' = 'abd'. ('abc' at: 3) value."
                " ([3 + 4] fork; yourself) isNil}"
                " printString) displayNl\"");
            if (!bugs5_sys_output_has(dir, command,
                    "(refused refused refused refused refused refused"
                    " accepted accepted true false 99 false )")) {
                ++st_test_failures;
                printf("  FAIL OM-9: a fixed Array of another size, the"
                       " scheduler and the mourn Semaphore should refuse"
                       " become:\n");
            }
            snprintf(command, sizeof command, "rm -rf %s", dir);
            (void) system(command);
        }
    }

    /*
     *  OM-11.  The root provider visited the VM-state slots 0 to 5 and not
     *  6, #corruptMethod, so every collection recounted that Symbol without
     *  the VM's reference.  Once the method, the organization and the
     *  Symbol table let go of it, the next collection freed it under the
     *  slot, and the image saved after that would not load.  Here a run
     *  drops all three, collects, counts the #corruptMethod Symbols that
     *  are left -- one, the VM's -- and saves and quits; a second run
     *  loads that image, which goes on from the save and reports.  Before:
     *  the count was 0 and the second run refused the image, `VM state
     *  slot 6 holds 0x..., which is not an object'.  From a saved image,
     *  since a -bootstrap run still holds the Symbol through the
     *  bootstrap's own structures.
     */
    {
        static const char *const startup =
            "Compiler evaluate: (Smalltalk arguments isEmpty"
            " ifTrue: ['nil'] ifFalse: [Smalltalk arguments first])";
        char    dir[] = "/tmp/st2026-bugs8l-om11-XXXXXX";
        char    command[4096];

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL OM-11: cannot make a scratch directory\n");
        } else {
            snprintf(command, sizeof command,
                "\"$ST2026\" -bootstrap -profile " PROFILE " -startup \"%s\""
                " -o %s/om11.im >/dev/null 2>&1;"
                " " ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/om11.im"
                " -workers 1 \"| c | Symbol class compile: 'zzDrop: s | i |"
                " i := (s stringhash rem: USTable size) + 1. USTable at: i put:"
                " ((USTable at: i) copyWithout: s)' classified: 'probe'."
                " Object removeSelectorSimply: ('corrupt', 'Method') asSymbol."
                " Object organization removeElement:"
                " ('corrupt', 'Method') asSymbol."
                " Symbol zzDrop: ('corrupt', 'Method') asSymbol."
                " Smalltalk garbageCollect."
                " c := (Symbol allInstances select: [:s | s size = 13"
                " and: [s asString = ('corrupt', 'Method')]]) size."
                " Smalltalk snapshotAs: '%s/r6' thenQuit: true."
                " ('om11 ', c printString, ' loads') displayNl\";"
                " " ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/r6.im"
                " -workers 1",
                startup, dir, dir, dir, dir);
            if (!bugs5_sys_output_has(dir, command, "om11 1 loads")) {
                ++st_test_failures;
                printf("  FAIL OM-11: the VM's #corruptMethod should outlive"
                       " the image's references, and the image load\n");
            }
            snprintf(command, sizeof command, "rm -rf %s", dir);
            (void) system(command);
        }
    }

    /*
     *  SCHED-13.  Terminating a process whose list no longer reaches it --
     *  the Semaphore it waits on, or its ready list, with firstLink written
     *  over -- spun in C for ever: the detach found myList naming the
     *  list, failed to find the process on it, and started again.  So did
     *  one on a ready list whose priority field was not an integer.  Each
     *  terminate completes now; the Semaphore goes on working.  In a
     *  child, because the old behaviour never ends.
     */
    {
        char    dir[] = "/tmp/st2026-bugs8l-sched13-XXXXXX";
        char    command[4096];

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL SCHED-13: cannot make a scratch directory\n");
        } else {
            snprintf(command, sizeof command,
                ST_TEST_TIMEOUT " 120 \"$ST2026\" -bootstrap -profile " PROFILE
                " -eval \"| s p q r | r := OrderedCollection new."
                " s := Semaphore new. p := [s wait] fork. Processor yield."
                " s instVarAt: 1 put: nil. p terminate."
                " r add: p suspendedContext; add: p suspendingList;"
                " add: (s signal; wait; yourself) == s."
                " q := [3 + 4] forkAt: 2."
                " ((Processor instVarAt: 1) at: 2) instVarAt: 1 put: nil."
                " q terminate. r add: q suspendedContext; add: q suspendingList."
                " q := [3 + 4] forkAt: 2. q instVarAt: 3 put: nil. q terminate."
                " r add: q suspendedContext."
                " r asArray printString displayNl\"");
            if (!bugs5_sys_output_has(dir, command,
                    "(nil nil true nil nil nil )")) {
                ++st_test_failures;
                printf("  FAIL SCHED-13: a process its list no longer reaches"
                       " should terminate\n");
            }
            snprintf(command, sizeof command, "rm -rf %s", dir);
            (void) system(command);
        }
    }

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, the VM group.  Image-side doIts, in-process where the old
 *  behaviour fails the check without taking the test binary with it.
 */
static void
test_bugs8m_vm(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  INTERP-9.  A method whose argument count is its header flag (no
     *  primitive, four arguments or fewer) was activated whatever the send
     *  held: `zero ^7' installed under a 13-keyword selector wrote the
     *  thirteenth argument past the end of its context and the heap was
     *  corrupt; under a 2-keyword one it answered 7 with the arguments in
     *  its temporaries.  Both are the doesNotUnderstand: a flag-7 method
     *  already got, carrying the arguments as they were sent.  And a
     *  two-argument method sent as a unary is refused the same way rather
     *  than seeing nil for both.  Before: the 13-argument send aborted
     *  the binary in free(); without it the answer was (7 7 (nil nil ) 7 ).
     */
    check_string("| cls dnu | "
                 "cls := Object subclass: #Bugs8mArity instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8m'. "
                 "cls compile: 'zero ^7' classified: 'probe' notifying: nil. "
                 "cls compile: 'p: a q: b ^{a. b}' classified: 'probe' notifying: nil. "
                 "cls addSelector: #k0:k1:k2:k3:k4:k5:k6:k7:k8:k9:k10:k11:k12: "
                 "  withMethod: (cls compiledMethodAt: #zero). "
                 "cls addSelector: #k0:k1:k2:k3:k4:k5:k6:k7:k8:k9:k10:k11: "
                 "  withMethod: (cls compiledMethodAt: #zero). "
                 "cls addSelector: #a:b: withMethod: (cls compiledMethodAt: #zero). "
                 "cls addSelector: #pq withMethod: (cls compiledMethodAt: #p:q:). "
                 "dnu := [:blk | blk on: MessageNotUnderstood do: [:e | "
                 "  e return: e message selector size printString, '/', "
                 "    e message arguments size printString]]. "
                 "^{dnu value: [cls new k0: 1 k1: 2 k2: 3 k3: 4 k4: 5 k5: 6 k6: 7 "
                 "    k7: 8 k8: 9 k9: 10 k10: 11 k11: 12 k12: 13]. "
                 "  dnu value: [cls new k0: 1 k1: 2 k2: 3 k3: 4 k4: 5 k5: 6 k6: 7 "
                 "    k7: 8 k8: 9 k9: 10 k10: 11 k11: 12]. "
                 "  dnu value: [cls new a: 1 b: 2]. dnu value: [cls new pq]. "
                 "  cls new zero} printString",
                 "('42/13' '38/12' '4/2' '2/0' 7 )");

    /*
     *  OM-12.  The scheduler took any link with a nextLink for a Process
     *  and cleared its myList, field 3: `s add: Link new. s signal' wrote
     *  past a one-field Link and handed it to resume.  The signal is an
     *  excess now and the Link stays where it was.  A Semaphore with a
     *  firstLink and no lastLink had the next waiter stored into nil's
     *  body; that wait is refused (the primitive fails, so the waiter gets
     *  an error it can catch), and so is a wait queued behind a Link,
     *  which no signal could ever reach.  A process waiting behind a Link
     *  is still found by terminate.
     */
    check_string("| s t u log q | log := OrderedCollection new. "
                 "s := Semaphore new. s add: Link new. s signal. "
                 "log add: s size; add: (s instVarAt: 3). "
                 "t := Semaphore new. t instVarAt: 1 put: Object new. "
                 "[[t wait. log add: #woke] on: Error do: [:e | log add: e messageText]] fork. "
                 "Processor yield. "
                 "u := Semaphore new. q := [u wait. log add: #qwoke] fork. Processor yield. "
                 "u addFirst: Link new. "
                 "[[u wait. log add: #uwoke] on: Error do: [:e | log add: #refused]] fork. "
                 "Processor yield. q terminate. "
                 "log add: u size; add: (u first isKindOf: Process); add: (t instVarAt: 2). "
                 "^log asArray printString",
                 "(1 1 'a primitive has failed' refused 1 false nil )");

    /*
     *  INTERP-6.  A conditional on an object whose class chain has no
     *  mustBeBoolean -- any class with a nil superclass, the proxy idiom --
     *  stopped the image: no send, nothing to catch.  It is sent
     *  mustBeBoolean now whatever its class, through doesNotUnderstand:
     *  where it has none, so a forwarding proxy decides ifTrue:ifFalse:,
     *  and: and whileTrue by its target (Boolean>>mustBeBoolean answers
     *  itself), an object with no doesNotUnderstand: raises
     *  MessageNotUnderstood, and a proxy for 5 the NonBooleanReceiver 5
     *  would.  Before: nil, and `aBugs8mProxy is not a boolean'.
     */
    check_string("| cls r | cls := Object subclass: #Bugs8mProxy "
                 "  instanceVariableNames: 'target' classVariableNames: '' "
                 "  poolDictionaries: '' category: 'Bugs8m'. "
                 "cls compile: 'doesNotUnderstand: aMessage ^target perform: "
                 "  aMessage selector withArguments: aMessage arguments' "
                 "  classified: 'probe' notifying: nil. "
                 "cls compile: 'setTarget: t target := t' classified: 'probe' notifying: nil. "
                 "cls superclass: nil. r := OrderedCollection new. "
                 "r add: ([(cls basicNew setTarget: true) ifTrue: [1] ifFalse: [2]] "
                 "    on: Error do: [:e | e return: e class name]); "
                 "  add: ([(cls basicNew setTarget: false) ifTrue: [1] ifFalse: [2]] "
                 "    on: Error do: [:e | e return: e class name]); "
                 "  add: ([(cls basicNew setTarget: true) and: [#second]] "
                 "    on: Error do: [:e | e return: e class name]); "
                 "  add: ([| n | n := 0. [(cls basicNew setTarget: n < 3)] whileTrue: [n := n + 1]. n] "
                 "    on: Error do: [:e | e return: e class name]); "
                 "  add: ([Behavior new new ifTrue: [1] ifFalse: [2]] "
                 "    on: Error do: [:e | e return: e class name]); "
                 "  add: ([(cls basicNew setTarget: 5) ifTrue: [1] ifFalse: [2]] "
                 "    on: Error do: [:e | e return: e class name]). "
                 "^r asArray printString",
                 "(1 2 second 3 MessageNotUnderstood NonBooleanReceiver )");

    /*
     *  INTERP-12.  After one unhandled RecursionDepthExceeded the ceiling
     *  stayed disarmed until the worker next switched process, so a
     *  runaway that carries on -- the unhandled error answers nil, and
     *  `self foo. self foo' goes on to the second send -- had no ceiling
     *  at all and was OOM-killed with the whole server.  A stack that goes
     *  a quarter of the ceiling further after it was told (ten thousand
     *  frames at least) now ends its process.  The ceiling is two thousand
     *  here, as for Bugs4 PROC-1; the runaway stops itself at a hundred
     *  thousand frames so that the old behaviour finishes, and finished
     *  there.  Before: (true true false 100000 ).
     */
    {
        int saved = ST_interp_set_max_call_depth(2000);

        check_string("| c d p w | c := Object subclass: #Bugs8mDeep "
                     "  instanceVariableNames: 'count stop' classVariableNames: '' "
                     "  poolDictionaries: '' category: 'Bugs8m'. "
                     "c compile: 'count ^count' classified: 'probe' notifying: nil. "
                     "c compile: 'forever: n n > count ifTrue: [count := n]. "
                     "  stop ifTrue: [^nil]. n >= 100000 ifTrue: [stop := true. ^nil]. "
                     "  self forever: n + 1. stop ifTrue: [^nil]. self forever: n + 1' "
                     "  classified: 'probe' notifying: nil. "
                     "d := c new. d instVarAt: 1 put: 0; instVarAt: 2 put: false. "
                     "p := [d forever: 1] fork. w := 0. "
                     "[p suspendedContext isNil or: [w > 3000]] whileFalse: "
                     "  [w := w + 1. (Delay forMilliseconds: 10) wait]. "
                     "^{p suspendedContext isNil. d count > 2000. d count < 20000} printString",
                     "(true true true )");
        ST_interp_set_max_call_depth(saved);
    }

    /*
     *  OM-7.  `aSemaphore copy' was LinkedList>>copy, which copies the
     *  links -- here the waiting Processes, so the copy held a second
     *  schedulable Process over the waiter's own stack, and signalling
     *  both ran that stack twice and stopped the image; shallowCopy was
     *  SequenceableCollection's, an OrderedCollection.  Both answer a
     *  Semaphore with the excess signals and no waiters now, and the one
     *  waiter is run once.  Before: nil, the activation abandoned.
     */
    check_string("| s c d m log | log := OrderedCollection new. s := Semaphore new. "
                 "[s wait. log add: #waiter] fork. Processor yield. "
                 "c := s copy. d := s shallowCopy. "
                 "log add: c isEmpty; add: d isEmpty; add: c class name; "
                 "  add: d class name; add: s size. "
                 "s signal. Processor yield. c signal. d signal. Processor yield. "
                 "log add: (c instVarAt: 3); add: (d instVarAt: 3); add: s isEmpty. "
                 "m := Semaphore forMutualExclusion copy. log add: (m instVarAt: 3). "
                 "^log asArray printString",
                 "(true true Semaphore Semaphore 1 waiter 1 1 true 1 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, the LIB group.  Image-side, in-process doIts.  A check about
 *  time is a SHAPE under evaluate()'s twenty-million-bytecode budget, as
 *  test_bugs3_hashing explains: the old code cannot finish inside it and
 *  the new uses a fraction, and no clock is read.
 */
static void
test_bugs8_lib(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  OM-6.  IdentitySet>>findElementOrNil: compared with == and chose
     *  its bucket with `hash', which an Array, an OrderedCollection or a
     *  Point computes from its contents: one that changed after add: was
     *  no longer found, and was added a second time; equal but distinct
     *  objects all shared one cluster, so 8,000 empty Arrays took 23 s.
     *  The bucket is the identity hash now.  The first check mutates
     *  three members and asks for each, adds two again, removes all
     *  three, and tells two equal Strings, SmallIntegers, nil and a
     *  Symbol apart as before; the second adds and finds six thousand
     *  equal Arrays, out of the old cluster walk's reach in the budget.
     */
    check_string("| s a oc p e f | "
                 "a := Array new: 3. oc := OrderedCollection new. p := 3 @ 4. "
                 "s := IdentitySet new. s add: a; add: oc; add: p. "
                 "a at: 1 put: 99. oc add: 7. p x: 5. "
                 "e := {s includes: a. s includes: oc. s includes: p}. "
                 "s add: oc; add: p. e := e, {s size}. "
                 "s remove: a; remove: oc; remove: p. e := e, {s size}. "
                 "f := IdentitySet new. f add: 'ab' copy; add: 'ab' copy; add: 3; add: 3; "
                 "  add: nil; add: nil; add: #ab; add: #ab; add: (2 raisedTo: 40). "
                 "e := e, {f size. f includes: 3. f includes: nil. f includes: #ab. "
                 "  f includes: 'ab' copy. f includes: (2 raisedTo: 40)}. "
                 "^e printString",
                 "(true true true 3 0 6 true true true false true )");
    check_string("| objs s | objs := (1 to: 6000) collect: [:i | Array new: 2]. "
                 "s := IdentitySet new. objs do: [:o | s add: o]. "
                 "^{s size. objs allSatisfy: [:o | s includes: o]. "
                 "  s includes: (Array new: 2)} printString",
                 "(6000 true false )");

    /*
     *  KERNB-11.  Class>>rename: went through 1983's renameClass:as:,
     *  which re-keys the Association removeKey: answers -- and removeKey:
     *  now moves the binding to Undeclared, nilled, and answers a copy.
     *  So every method compiled against the class held nil afterwards,
     *  the reference search found none of them, and the next class given
     *  the old name was picked up by them.  The binding is moved in
     *  place now; a binding the new name already had in Undeclared is
     *  forwarded to it.  And SystemDictionary>>add:, the other way in,
     *  adopts a binding waiting in Undeclared as at:put: does: after
     *  removeKey: and add:, and for a name compiled before it was
     *  declared.  Before: (false true false Bugs8LibRnNew false false
     *  ('Bugs8LibRnUser fwd' ) false nil nil true ).
     */
    check_string("| a u r def | "
                 "def := [:n | Object subclass: n instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8'].  "
                 "def value: #Bugs8LibRn. u := def value: #Bugs8LibRnUser. "
                 "u compile: 'old ^Bugs8LibRn' classified: 'probe' notifying: nil. "
                 "u compile: 'fwd ^Bugs8LibRnNew' classified: 'probe' notifying: nil. "
                 "a := Smalltalk at: #Bugs8LibRn. "
                 "a class compile: 'me ^Bugs8LibRn' classified: 'probe' notifying: nil. "
                 "a rename: 'Bugs8LibRnNew'. "
                 "r := {u new old == a. u new fwd == a. a me == a. a name. "
                 "  Smalltalk includesKey: #Bugs8LibRn. "
                 "  Undeclared includesKey: #Bugs8LibRnNew. "
                 "  ((Smalltalk allCallsOn: (Smalltalk associationAt: #Bugs8LibRnNew)) "
                 "    select: [:s | s size > 5 and: [(s copyFrom: 1 to: 5) = 'Bugs8']]) asArray}. "
                 "def value: #Bugs8LibRn. "
                 "r := r, {u new old == a}. "
                 "Smalltalk at: #Bugs8LibG put: 1. "
                 "u compile: 'g ^Bugs8LibG' classified: 'probe' notifying: nil. "
                 "Smalltalk removeKey: #Bugs8LibG. Smalltalk add: #Bugs8LibG -> 2222. "
                 "u compile: 'h ^Bugs8LibH' classified: 'probe' notifying: nil. "
                 "Smalltalk add: #Bugs8LibH -> 3333. "
                 "r := r, {u new g. u new h. Undeclared includesKey: #Bugs8LibH}. "
                 "#(Bugs8LibRn Bugs8LibRnNew Bugs8LibRnUser) do: [:n | "
                 "  Smalltalk removeClassNamed: n]. "
                 "Smalltalk removeKey: #Bugs8LibG; removeKey: #Bugs8LibH. "
                 "^r printString",
                 "(true true true Bugs8LibRnNew false false "
                 "('Bugs8LibRnNew class me' 'Bugs8LibRnUser fwd' 'Bugs8LibRnUser old' ) "
                 "true 2222 3333 false )");

    /*
     *  FILES-14.  The bootstrap wired every class into its superclass's
     *  subclasses but one: Object has no superclass, so `Object class',
     *  whose superclass is Class, never went into Class's -- and that is
     *  the link through which allBehaviorsDo: reaches every metaclass.
     *  condenseChanges, allImplementorsOf:, allCallsOn: and
     *  recompileCallsOn: never saw a class-side method.  The first check
     *  is the graph and the searches on it: every metaclass once, the
     *  metaclass of every class reached (not "every class once": the
     *  Bugs07 test of elementsForwardIdentityTo: forwards one class of
     *  its own to another, which leaves Object's subclasses naming that
     *  one twice), Class class subclasses answering (it raised: Object
     *  class was not in Class's subclasses to be taken out), and
     *  FileDirectory class>>expandTilde: found as an implementor and as a
     *  sender.  The second is the two 1983 walks that, given the
     *  metaclasses, would list them wrongly: Behavior>>allCallsOn: (each
     *  method once) and a hierarchy browser on Object (classes only);
     *  it held before the graph was fixed and is here so that it goes on
     *  holding after.  Before: (true false false 'Object is not in the
     *  collection.' () false ) for the first.
     */
    check_string("| all metas set r | all := OrderedCollection new. "
                 "Smalltalk allBehaviorsDo: [:b | all add: b]. "
                 "metas := all select: [:b | b isMeta]. "
                 "set := IdentitySet withAll: metas. "
                 "r := {metas size = set size. "
                 "  (all reject: [:b | b isMeta]) allSatisfy: [:c | set includes: c class]. "
                 "  (all includes: Object class) & (all includes: FileDirectory class). "
                 "  [Class class subclasses isEmpty] on: Error do: [:e | e messageText]. "
                 "  (Smalltalk allImplementorsOf: #expandTilde:) asArray. "
                 "  (Smalltalk allCallsOn: #homeDirectoryName) includes: "
                 "    'FileDirectory class expandTilde:'}. "
                 "^r printString",
                 "(true true true true ('FileDirectory class expandTilde:' ) true )");
    check_string("| c l | c := Object allCallsOn: #yourself. "
                 "l := (Browser new onClass: Object) browseHierarchy; classList. "
                 "^{c size - c asSet size. "
                 "  {l size > 300. "
                 "   l first. (l select: [:x | (x indexOf: $ ) > 0]) size. "
                 "   l includes: #Collection}} printString",
                 "(0 (true Object 0 true ) )");

    /*
     *  And condenseChanges itself, which needs an image with a changes
     *  file of its own: twenty class-side and twenty instance-side
     *  versions accepted, the changes condensed, and the last of each
     *  read back.  Before: the class side read past the end of the new,
     *  shorter file and raised.
     */
    {
        char        dir[] = "/tmp/st2026-bugs8-condense-XXXXXX";
        char        command[4096];

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL FILES-14: cannot make a scratch directory\n");
        } else {
            snprintf(command, sizeof command,
                "\"$ST2026\" -bootstrap -profile " PROFILE " -startup"
                " \"Compiler evaluate: (Smalltalk arguments isEmpty"
                " ifTrue: ['nil'] ifFalse: [Smalltalk arguments first])\""
                " -o %s/c.im >/dev/null 2>&1 && " ST_TEST_TIMEOUT " 120"
                " \"$ST2026\" -serve %s/c.im -workers 1 \"| a t |"
                " a := Object subclass: #Bugs8Cz instanceVariableNames: ''"
                " classVariableNames: '' poolDictionaries: '' category: 'Bugs8'."
                " 1 to: 20 do: [:i | a class compile: 'classSide ^', i printString"
                " classified: 'x'. a compile: 'instSide ^', i printString"
                " classified: 'x']. t := [:b | [b value] on: Error do: [:e |"
                " e return: 'ERR ', e messageText]]. Smalltalk condenseChanges."
                " ({t value: [a class sourceCodeAt: #classSide]. t value:"
                " [a sourceCodeAt: #instSide]} printString) displayNl\"",
                dir, dir);
            if (!bugs5_sys_output_has(dir, command,
                                      "('classSide ^20' 'instSide ^20' )")) {
                ++st_test_failures;
                printf("  FAIL FILES-14: condenseChanges should leave a"
                       " class-side method's source readable\n");
            }
            snprintf(command, sizeof command, "rm -rf %s", dir);
            (void) system(command);
        }
    }

    /*
     *  GUI-1.  Number>>retry:coercing: refused any argument that is not a
     *  Number before it compared generalities, and so refused a Point,
     *  which 1983 makes the most general `number' of all (generality 90,
     *  coerce: making n@n): `2 * (3@4)' and every other Number op Point
     *  raised, and Spline>>computeCurve, which scales Points by `6.0 *',
     *  could not compute a spline of four or more knots.  An argument
     *  that answers generality and coerce: is coerced now; nil and a
     *  String are still refused, and a Point is still not = a Number.
     *  Before: the spline and each Point operation answered an error of
     *  its own, 'ERR a Point is not a Number, so 6.0 * it has no answer'
     *  and so on; the rest was as it is now.
     */
    check_string("| s e | s := Spline new. s form: (Form extent: 2@2) black. "
                 "s add: 10@10; add: 50@80; add: 100@10; add: 30@30. "
                 "e := [:b | [b value] on: Error do: [:x | 'ERR ', x messageText]]. "
                 "^{e value: [s computeCurve. (s derivativePointsAt: 2) collect: [:p | p rounded]]. "
                 "  e value: [2 * (3@4)]. e value: [2 + (3@4)]. e value: [10 - (3@4)]. "
                 "  e value: [12 / (3@4)]. e value: [(1/2) * (4@6)]. "
                 "  e value: [(2 raisedTo: 70) * (1@2) = ((2 raisedTo: 70) @ (2 raisedTo: 71))]. "
                 "  e value: [2.5 < (3@4)]. e value: [2 max: (3@4)]. 2 = (3@4). 2 ~= (3@4). "
                 "  e value: [3 + nil]. e value: [3 + 'abc']. 3 = nil. e value: [2.5 < nil]} printString",
                 "((61@-17 64@-260 -260@460 ) 6@8 5@6 7@6 4@3 2@3 true true 3@4 false true "
                 "'ERR a UndefinedObject is not a Number, so 3 + it has no answer' "
                 "'ERR a String is not a Number, so 3 + it has no answer' false "
                 "'ERR a UndefinedObject is not a Number, so 2.5 < it has no answer' )");

    /*
     *  KERNA-10.  copyReplaceAll:with: made a whole copy of the receiver
     *  for every match, each dropped as soon as the next was made and none
     *  reclaimed before the method returned: converting the line ends of
     *  400 KB of text took 2 GB, and of 1 MB killed the process.  The
     *  matches are found first now and the answer built once.  The first
     *  check counts the copies -- an Array subclass whose new: counts
     *  itself, 3,000 elements and 1,000 matches -- and converts 200 KB of
     *  line ends; the second is the answers that must not change: matches
     *  that do not overlap, a Symbol answering a String, an Interval an
     *  Array, and the classes with a copyReplaceFrom:to:with: of their own
     *  (an OrderedCollection, and a Text keeping its emphasis).  Before:
     *  (1000 4000 true 2000 (1 2 7 7 1 2 7 ) 202500 2500 (13 10 120 ) ),
     *  and the second as it is now.
     */
    check_string("| c big r n s lf | "
                 "c := Array variableSubclass: #Bugs8K10Array instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8'. "
                 "c class compile: 'new: n  Smalltalk at: #Bugs8K10N put: "
                 "  (Smalltalk at: #Bugs8K10N) + 1. ^super new: n' classified: 'probe' notifying: nil. "
                 "Smalltalk at: #Bugs8K10N put: 0. "
                 "big := c new: 3000. 1 to: 3000 do: [:i | big at: i put: i \\\\ 3]. "
                 "Smalltalk at: #Bugs8K10N put: 0. "
                 "r := big copyReplaceAll: #(0) with: #(7 7). "
                 "n := Smalltalk at: #Bugs8K10N. "
                 "lf := String with: (Character value: 10). "
                 "s := (String new: 200000 withAll: $x) copy. "
                 "1 to: 200000 by: 80 do: [:i | s at: i put: lf first]. "
                 "s := s copyReplaceAll: lf with: (String with: (Character value: 13)), lf. "
                 "r := {n. r size. r class == c. (r asArray select: [:x | x = 7]) size. "
                 "  Array withAll: (r copyFrom: 1 to: 7). s size. "
                 "  s occurrencesOf: (Character value: 13). "
                 "  (s copyFrom: 1 to: 3) asArray collect: [:ch | ch asInteger]}. "
                 "Smalltalk removeClassNamed: #Bugs8K10Array. Smalltalk removeKey: #Bugs8K10N. "
                 "^r printString",
                 "(1 4000 true 2000 (1 2 7 7 1 2 7 ) 202500 2500 (13 10 120 ) )");
    check_string("| txt e s | s := 'abc'. txt := 'ab ab' asText. txt emphasizeFrom: 1 to: 2 with: 2. "
                 "e := txt copyReplaceAll: 'b' with: 'xyz'. "
                 "^{'aaaa' copyReplaceAll: 'aa' with: 'b'. 'aaa' copyReplaceAll: 'aa' with: 'aab'. "
                 "  'abcabc' copyReplaceAll: 'abc' with: ''. #sym copyReplaceAll: 'y' with: 'Y'. "
                 "  (1 to: 6) copyReplaceAll: #(3 4) with: #(0). "
                 "  (OrderedCollection withAll: #(1 2 3 1 2 3)) copyReplaceAll: #(2 3) with: #(9). "
                 "  #[1 2 3 2] copyReplaceAll: #[2] with: #[5 5]. e class. e string. "
                 "  ((1 to: e size) collect: [:i | e emphasisAt: i]) asArray. "
                 "  (s copyReplaceAll: 'x' with: 'y') == s} printString",
                 "('bb' 'aaba' '' 'sYm' (1 2 0 5 6 ) an OrderedCollection(1 9 1 9 ) "
                 "a ByteArray(1 5 5 3 5 5 ) Text 'axyz axyz' (2 1 1 1 1 1 1 1 1 ) true )");

    /*
     *  KERNA-11.  A Set, Bag or Dictionary copied from another in that
     *  one's own order, into a new one that starts small and doubles, was
     *  quadratic: do: hands elements out in the order of their buckets,
     *  each stretch of the old table is swept across all of the smaller
     *  new one, and the sweeps pile into long clusters.  `aDictionary
     *  select:' keeping 40,000 String keys took 24 s, and asJsonString
     *  51 s.  Every such copy in the library is sized for what it will
     *  hold before the first element goes in now, so it never grows while
     *  they do, and then the order costs nothing.  The first check counts
     *  the comparisons -- keys of a class whose = counts itself, with a
     *  String's hash, each its own value -- in each of twelve copies of
     *  2,048 of them, and wants fewer than three and a half a key: the
     *  new copies make at most three, the old made 4.4 to 19, and more
     *  the more there are.  `keys' and asSet, which 1983 did size, at
     *  exactly the size, are among the old ones, because a Set grows at
     *  three quarters full.  The counter is an Array the keys share, not
     *  a global: at:put: on Smalltalk takes its lock, and the check has to
     *  stay well inside the bytecode budget.  The second check is what
     *  the copies answer.  Before: all twelve false; the second as it is
     *  now.
     */
    check_string("| k d s b r count n cnt | "
                 "k := Object subclass: #Bugs8K11Key instanceVariableNames: 'n h c' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8'. "
                 "k compile: 'n: i c: anArray  n := i. h := i printString hash. c := anArray' "
                 "  classified: 'probe' notifying: nil. "
                 "k compile: 'n ^n' classified: 'probe' notifying: nil. "
                 "k compile: 'hash ^h' classified: 'probe' notifying: nil. "
                 "k compile: '= other  c at: 1 put: (c at: 1) + 1. "
                 "  ^other class == self class and: [n = other n]' classified: 'probe' notifying: nil. "
                 "cnt := Array with: 0. n := 2048. "
                 "d := Dictionary new. 1 to: n do: [:i | | x | x := k new n: i c: cnt. d at: x put: x]. "
                 "s := d keys. b := s asBag. "
                 "count := [:blk | cnt at: 1 put: 0. blk value. (cnt at: 1) < (n * 7 // 2)]. "
                 "r := {count value: [d select: [:v | true]]. count value: [d keys]. "
                 "  count value: [d values]. count value: [d collect: [:v | v]]. "
                 "  count value: [s select: [:x | true]]. count value: [s asSet]. "
                 "  count value: [s asBag]. count value: [b select: [:x | true]]. "
                 "  count value: [b collect: [:x | x]]. count value: [s union: #()]. "
                 "  count value: [(Dictionary new at: (k new n: 0 c: cnt) put: 0; yourself) , d]. "
                 "  count value: [Set new addAll: s; yourself]}. "
                 "Smalltalk removeClassNamed: #Bugs8K11Key. "
                 "^r printString",
                 "(true true true true true true true true true true true true )");
    check_string("| d e b j | d := Dictionary new. 1 to: 300 do: [:i | d at: i printString put: i]. "
                 "e := Dictionary new. e at: '1' put: 'one'; at: 'x' put: 0. "
                 "b := #(1 1 2 3 3 3) asBag. j := JSONObject withAll: (Dictionary new at: 'a' put: 1; yourself). "
                 "^{(d select: [:v | v odd]) size. (d reject: [:v | v odd]) size. "
                 "  (d select: [:v | true]) = d. d keys = (d associations collect: [:a | a key]) asSet. "
                 "  (d values inject: 0 into: [:x :y | x + y]). (d collect: [:v | v \\\\ 3]) asSet size. "
                 "  (e , d) size. (e , d) at: '1'. (d , e) at: '1'. "
                 "  (Dictionary new addAll: d; yourself) = d. (d copy addAll: e; yourself) size. "
                 "  (b select: [:x | x > 1]) size. (b collect: [:x | x * 10]) occurrencesOf: 30. "
                 "  b asBag = b. (b asBag occurrencesOf: 3). ((1 to: 10) asSet union: (5 to: 15)) size. "
                 "  (Set new addAll: (1 to: 50) asSet; yourself) size. j at: 'a'. "
                 "  #(nil 1 nil) asSet size} printString",
                 "(150 150 true true 45150 3 301 1 'one' true 301 4 3 true 3 15 50 1 2 )");

    /*
     *  NET-8.  An ordinary JSON number was read as a String of its digits,
     *  converted by integerFrom: -- which worked out its chunk size with
     *  an eighteen-step loop on every call -- and charged to the
     *  document's allowance twice: a one-digit integer in an array cost
     *  about 90 microseconds, and /rest parses the body before it knows
     *  who sent it.  A whole number short enough for a SmallInteger is
     *  read straight into one now, and integerFrom: reads the chunk size
     *  the class initializer computed.  The check counts integerFrom:
     *  through a subclass, over a thousand small integers and the shapes
     *  that still take the long way -- a fraction, an exponent, nineteen
     *  and twenty-four digits -- and holds the values and the refusals to
     *  what they were.  Before: (false ... ), the rest as it is now; a
     *  thousand and twelve calls where there are now seven.
     */
    check_string("| p doc r n e | "
                 "p := JSONParser subclass: #Bugs8N8Parser instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8'. "
                 "Smalltalk at: #Bugs8N8Count put: (Array with: 0). "
                 "p compile: 'integerFrom: s  | c | c := Smalltalk at: #Bugs8N8Count. "
                 "  c at: 1 put: (c at: 1) + 1. ^super integerFrom: s' classified: 'probe' notifying: nil. "
                 "doc := WriteStream on: String new. doc nextPut: $[. "
                 "1 to: 1000 do: [:i | doc print: i * 7919 \\\\ 1000000; nextPut: $,]. "
                 "doc nextPutAll: '-42,0,-0,1.5,1.25e3,123456789012345678,1234567890123456789,"
                 "123456789012345678901234,7]'. "
                 "r := p parse: doc contents. "
                 "n := (Smalltalk at: #Bugs8N8Count) at: 1. "
                 "e := [:s | [JSONParser parse: s] on: Error do: [:x | x messageText]]. "
                 "r := {n < 20. r size. (1 to: 3) collect: [:i | r at: i]. "
                 "  (r inject: 0 into: [:a :b | a + b]) truncated. "
                 "  (r size - 8 to: r size) collect: [:i | r at: i]. "
                 "  e value: '[01]'. e value: '[-]'. e value: '[1.]'. e value: '[-x]'. "
                 "  e value: '7'. e value: '-12 '}. "
                 "Smalltalk removeClassNamed: #Bugs8N8Parser. Smalltalk removeKey: #Bugs8N8Count. "
                 "^r printString",
                 "(true 1009 (7919 15838 23757 ) 123458147037025310164417 "
                 "(-42 0 0 (3/2) 1250 123456789012345678 1234567890123456789 "
                 "123456789012345678901234 7 ) "
                 "'a number may not have a leading zero at character 2' "
                 "'a number needs at least one digit at character 2' "
                 "'a decimal point needs a digit after it at character 3' "
                 "'a number needs at least one digit at character 2' 7 -12 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, the LIB group's mediums.  Image-side, in-process doIts, under
 *  evaluate()'s twenty-million-bytecode budget; nothing outside the
 *  process and no clock is read.
 */
static void
test_bugs8m_lib(void)
{
    char expression[2048];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  NET-25.  HttpPart>>fileName answered the filename parameter as the
     *  client sent it, and the demo kept an upload with
     *  saveUploadFile: 0 to: 'uploads/', (request uploadFileName: 0) --
     *  so ../backend/services/Probe.class.st replaced a service's
     *  source, which the server reloads and runs.  fileName is the last
     *  component after / or \ now, or nil when that is empty, begins with
     *  a dot or holds a control character; rawFileName is the text as it
     *  came.  The check sends thirteen names in one multipart body and
     *  reads each through RestRequest>>uploadFileName:, the part with the
     *  empty name still a file.  Before: every name back as it was sent,
     *  and rawFileName not understood.
     */
    check_string("| crlf part names out http r | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "part := [:i :fn | '--B', crlf, 'Content-Disposition: form-data; name=\"_file-', "
                 "  i printString, '\"; filename=\"', fn, '\"', crlf, crlf, 'x', crlf]. "
                 "names := {'../escaped.txt'. '../backend/services/Probe.class.st'. "
                 "  'C:\\Users\\me\\a b.txt'. 'report.txt'. ''. '.'. '..'. 'a/..'. '.htaccess'. "
                 "  'dir/'. 'a', (String with: (Character value: 0)), '.txt'. 'x\\..\\..\\y.st'. 'a..b'}. "
                 "out := WriteStream on: String new. "
                 "names doWithIndex: [:n :i | out nextPutAll: (part value: i - 1 value: n)]. "
                 "out nextPutAll: '--B--', crlf. "
                 "http := HttpRequest fromString: 'POST /rest HTTP/1.1', crlf, 'Host: t', crlf, "
                 "  'Content-Type: multipart/form-data; boundary=B', crlf, "
                 "  'Content-Length: ', out contents size printString, crlf, crlf, out contents. "
                 "r := RestRequest server: nil httpRequest: http injson: JSONObject new "
                 "  outjson: JSONObject new. "
                 "^{(0 to: names size - 1) collect: [:i | r uploadFileName: i]. "
                 "  (r uploadPart: 1) rawFileName. (r uploadPart: 4) isFile. "
                 "  (r uploadPart: 4) rawFileName} printString",
                 "(('escaped.txt' 'Probe.class.st' 'a b.txt' 'report.txt' nil nil nil nil nil "
                 "nil nil 'y.st' 'a..b' ) '../backend/services/Probe.class.st' true '' )");

    /*
     *  NET-17.  RestDispatcher>>checkLogin:request: asked the application's
     *  Login class>>checkLogin:request: again only when secondsSinceAccess
     *  passed 120, and every request reset that: a session used at least
     *  every two minutes was never re-checked, so a user disabled while
     *  logged in stayed in.  The session keeps the time of the last yes
     *  now, and is asked once that is 120 seconds old.  The check runs a
     *  RestUserData whose clock it sets, through a RestServer whose Login
     *  class counts the questions: a request every 60 s from t = 1000,
     *  then the application says no.  Before: (0 0 0 0 0 'still in' 0 ).
     */
    check_string("| def srv d u req r clock calls | "
                 "def := [:sup :n | sup subclass: n instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8']. "
                 "Smalltalk at: #Bugs8N17State put: (Array with: 1000 with: 0 with: true). "
                 "(def value: RestUserData value: #Bugs8N17User) compile: "
                 "  'clockSeconds ^(Smalltalk at: #Bugs8N17State) at: 1' "
                 "  classified: 'probe' notifying: nil. "
                 "(def value: Object value: #Bugs8N17Login) class compile: "
                 "  'checkLogin: u request: r | s | s := Smalltalk at: #Bugs8N17State. "
                 "  s at: 2 put: (s at: 2) + 1. ^s at: 3' classified: 'probe' notifying: nil. "
                 "(def value: RestServer value: #Bugs8N17Server) compile: "
                 "  'loginClass ^Smalltalk at: #Bugs8N17Login' classified: 'probe' notifying: nil. "
                 "srv := (Smalltalk at: #Bugs8N17Server) new requireAuthentication: true; yourself. "
                 "d := RestDispatcher on: srv. "
                 "u := (Smalltalk at: #Bugs8N17User) username: 'u' password: 'p' userId: 1. "
                 "req := RestRequest server: srv httpRequest: nil injson: JSONObject new "
                 "  outjson: JSONObject new. "
                 "clock := [:t | (Smalltalk at: #Bugs8N17State) at: 1 put: t]. "
                 "calls := [(Smalltalk at: #Bugs8N17State) at: 2]. "
                 "r := OrderedCollection new. "
                 "#(1060 1120 1180 1240 1300) do: [:t | clock value: t. "
                 "  d checkLogin: u request: req. r add: calls value]. "
                 "(Smalltalk at: #Bugs8N17State) at: 3 put: false. "
                 "clock value: 1360. "
                 "r add: ([d checkLogin: u request: req. 'still in'] "
                 "  on: RestError do: [:e | e messageText]). "
                 "r add: calls value. "
                 "#(Bugs8N17User Bugs8N17Login Bugs8N17Server) do: [:n | "
                 "  Smalltalk removeClassNamed: n]. "
                 "Smalltalk removeKey: #Bugs8N17State. "
                 "^r asArray printString",
                 "(0 1 1 2 2 'Invalid login.' 3 )");

    /*
     *  FILES-17.  DbCommand>>digitsOf:, which every Fraction parameter
     *  goes through, multiplied by 10^12 and rounded: a DECIMAL read
     *  exactly at eighteen places went back at twelve, and 1/10^18 and
     *  -1/10^13 as 0.  A Fraction whose denominator has no prime factor
     *  but 2 and 5 is written with every place it has now, and only one
     *  with no decimal form is rounded, half away from zero, at 38.  The
     *  first check asks digitsOf: itself; the second is the finding's own
     *  round trip through SQLite's text column, skipped where there is no
     *  driver.  Before: ('0' '1.123456789012' '0' '-2.5' '0.000000953674'
     *  '-12345678901234567890.123456789012' '0.333333333333'
     *  '-0.666666666667' '0' '0.875' ), and through SQLite ('0'
     *  '1.123456789012' '0' '0.333333333333' ).
     */
    check_string("| c | c := DbCommand new. "
                 "^{c digitsOf: 1 / (10 raisedTo: 18). "
                 "  c digitsOf: (Odbc numberFromDigits: '1.123456789012345678'). "
                 "  c digitsOf: -1 / (10 raisedTo: 13). c digitsOf: -5/2. "
                 "  c digitsOf: 1 / (2 raisedTo: 20). "
                 "  c digitsOf: (Odbc numberFromDigits: "
                 "    '-12345678901234567890.12345678901234567890123'). "
                 "  c digitsOf: 1/3. c digitsOf: -2/3. "
                 "  c digitsOf: 1 / (3 * (10 raisedTo: 40)). c digitsOf: 7/8} printString",
                 "('0.000000000000000001' '1.123456789012345678' '-0.0000000000001' '-2.5' "
                 "'0.00000095367431640625' '-12345678901234567890.12345678901234567890123' "
                 "'0.33333333333333333333333333333333333333' "
                 "'-0.66666666666666666666666666666666666667' '0' '0.875' )");
    {
        const char *db = st_test_path("bugs8-files17.db");

        unlink(db);
        snprintf(expression, sizeof expression,
                 "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
                 "on: Error do: [:e | false]", db);
        if (evaluate(expression) == ST_TRUE) {
            snprintf(expression, sizeof expression,
                     "| db r | db := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                     "db execute: 'create table t (id integer primary key, txt text)'. "
                     "#(1 2 3 4) with: {1 / (10 raisedTo: 18). "
                     "  Odbc numberFromDigits: '1.123456789012345678'. "
                     "  -1 / (10 raisedTo: 13). 1/3} "
                     "  do: [:i :v | db execute: 'insert into t (id, txt) values (?, ?)' "
                     "    with: (Array with: i with: v)]. "
                     "db commit. "
                     "r := (db fetchAll: 'select txt from t order by id') "
                     "  collect: [:row | row at: 'txt']. "
                     "db close. ^r asArray printString", db);
            check_string(expression,
                         "('0.000000000000000001' '1.123456789012345678' "
                         "'-0.0000000000001' '0.33333333333333333333333333333333333333' )");
        } else
            printf("  skipped FILES-17 through SQLite: no SQLITE3 driver\n");
        unlink(db);
    }

    /*
     *  KERNB-10.  A redefinition refused because of a SUBCLASS -- a name
     *  the subclass declares that the class now gives it, or a subclass
     *  pushed past sixty-four fields -- was refused only after
     *  validateFrom: had moved the class's instances, and its first
     *  subclasses', to copies that were then never installed: the class
     *  in Smalltalk kept its old shape and its instances belonged to an
     *  orphan.  Every subclass's layout is checked now, from
     *  subclassOf:..., before anything moves.  The check refuses `c' on
     *  A (C declares it), accepts `q', then refuses `r' once D below C
     *  holds sixty-four fields, and after each asks whether the
     *  instances are still the installed classes'.  Before: the first
     *  refusal left (false false true ('a' ) ('a' 'c' ) false ) -- A and
     *  B's instances on copies with a field c that Smalltalk's A has not
     *  -- and every later answer followed from it.  The second check is
     *  the same on the class side: A class given a class-instance
     *  variable C class already declares.  Before: (false 42 ...), A's
     *  metaclass replaced by one never installed.
     */
    check_string("| def a ia ib ic id names r k | "
                 "def := [:sup :n :v | sup subclass: n instanceVariableNames: v "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8']. "
                 "k := [:n | Smalltalk at: n]. "
                 "a := def value: Object value: #Bugs8K10A value: 'a'. "
                 "def value: a value: #Bugs8K10B value: 'b'. "
                 "def value: (k value: #Bugs8K10B) value: #Bugs8K10C value: 'c'. "
                 "a compile: 'a ^a' classified: 'probe' notifying: nil. "
                 "a compile: 'a: x a := x' classified: 'probe' notifying: nil. "
                 "ia := a new a: 1; yourself. ib := (k value: #Bugs8K10B) new a: 2; yourself. "
                 "ic := (k value: #Bugs8K10C) new a: 3; yourself. "
                 "r := OrderedCollection new. "
                 "r add: ([a addInstVarName: 'c'. 'accepted'] on: Error do: [:e | e messageText]). "
                 "r add: {ia class == (k value: #Bugs8K10A). ib class == (k value: #Bugs8K10B). "
                 "  ic class == (k value: #Bugs8K10C). (k value: #Bugs8K10A) instVarNames. "
                 "  ia class instVarNames. ((k value: #Bugs8K10A) allInstances includes: ia)}. "
                 "(k value: #Bugs8K10A) addInstVarName: 'q'. "
                 "r add: {ia class == (k value: #Bugs8K10A). ib class == (k value: #Bugs8K10B). "
                 "  ic class == (k value: #Bugs8K10C). (k value: #Bugs8K10A) instVarNames. "
                 "  ia a. ic a}. "
                 "names := WriteStream on: String new. "
                 "1 to: 60 do: [:i | names nextPutAll: 'd', i printString; space]. "
                 "id := (def value: (k value: #Bugs8K10C) value: #Bugs8K10D value: names contents) new. "
                 "r add: ([(k value: #Bugs8K10A) addInstVarName: 'r'. 'accepted'] "
                 "  on: Error do: [:e | e messageText]). "
                 "r add: {ia class == (k value: #Bugs8K10A). id class == (k value: #Bugs8K10D). "
                 "  (k value: #Bugs8K10A) instVarNames. id class instSize}. "
                 "#(Bugs8K10D Bugs8K10C Bugs8K10B Bugs8K10A) do: [:n | Smalltalk removeClassNamed: n]. "
                 "^r asArray printString",
                 "('c is reserved (maybe in a superclass), and Bugs8K10C declares it' "
                 "(true true true ('a' ) ('a' ) true ) (true true true ('a' 'q' ) 1 3 ) "
                 "'Bugs8K10D would have 65 instance variables, its superclasses'' included; "
                 "the bytecode set addresses 64' (true true ('a' 'q' ) 64 ) )");
    check_string("| def a c r ma | "
                 "def := [:sup :n :v | sup subclass: n instanceVariableNames: v "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8']. "
                 "a := def value: Object value: #Bugs8K10A value: 'a'. "
                 "c := def value: a value: #Bugs8K10C value: 'c'. "
                 "c class instanceVariableNames: 'x'. "
                 "c class compile: 'x ^x' classified: 'probe' notifying: nil. "
                 "c class compile: 'x: v x := v' classified: 'probe' notifying: nil. "
                 "(Smalltalk at: #Bugs8K10C) x: 42. ma := a class. "
                 "r := OrderedCollection new. "
                 "r add: ([a class instanceVariableNames: 'x'. 'accepted'] "
                 "  on: Error do: [:e | e messageText]). "
                 "r add: {(Smalltalk at: #Bugs8K10A) class == ma. (Smalltalk at: #Bugs8K10C) x. "
                 "  (Smalltalk at: #Bugs8K10C) class instVarNames. ma instVarNames}. "
                 "#(Bugs8K10C Bugs8K10A) do: [:n | Smalltalk removeClassNamed: n]. "
                 "^r asArray printString",
                 "('x is reserved (maybe in a superclass), and Bugs8K10C class declares it' "
                 "(true 42 ('x' ) () ) )");

    /*
     *  COMP-18.  A Tonel file may hold methods of classes other than the
     *  one it names -- lib/Json/Object.extension.st defines asJsonValue
     *  on eight others -- and TonelSource knew such a file only as its
     *  named class's: an accept on Number never reached it, and an accept
     *  on Object rewrote it with Object's methods alone.  The file is
     *  registered under every class it holds methods of now and written
     *  whole.  The check loads an Object extension holding Object>>
     *  bugs8MxA, Number>>bugs8MxB and Number class>>bugs8MxC; accepts
     *  bugs8MxB, then bugs8MxA; removes bugs8MxB; moves bugs8MxC where the
     *  file cannot hold it, which is refused; and forgets Number, which
     *  stops writing the file for Object too.  The file's Number>>bugs8MxD
     *  is in *Bugs8Elsewhere, where Object has a method from no file of
     *  this one's: the reader took the category for Object's and removed
     *  it at the load, and the write-back would have taken it in.
     *  Before: ((false false ) (false ) (true true false false false false
     *  false ) (false false ) 'accepted' false (true false ) ) -- the
     *  accept on Number written nowhere, the accept on Object deleting
     *  Number's methods from the disk.
     */
    {
        const char *dir = st_test_path("bugs8-comp18");
        static const char *const files[][2] = {
            { "package.st", "Package { #name : 'Bugs8Mx' }\n" },
            { "Object.extension.st",
              "Extension { #name : 'Object' }\n\n{ #category : '*Bugs8Mx' }\n"
              "Object >> bugs8MxA [\n\t^1\n]\n\n{ #category : '*Bugs8Mx' }\n"
              "Number >> bugs8MxB [\n\t^2\n]\n\n{ #category : '*Bugs8Mx' }\n"
              "Number class >> bugs8MxC [\n\t^3\n]\n\n{ #category : '*Bugs8Elsewhere' }\n"
              "Number >> bugs8MxD [\n\t^4\n]\n" },
        };
        char   sub[1024];
        size_t i;

        mkdir(dir, 0755);
        for (i = 0; i < sizeof files / sizeof files[0]; i++) {
            FILE *f;

            snprintf(sub, sizeof sub, "%s/%s", dir, files[i][0]);
            f = fopen(sub, "w");
            if (f) {
                fputs(files[i][1], f);
                fclose(f);
            }
        }
        snprintf(expression, sizeof expression,
                 "| d r has | d := '%s/'. r := OrderedCollection new. "
                 "has := [:s | (FileStream oldFileNamed: d, 'Object.extension.st') "
                 "  contentsOfEntireFile includesSubstring: s]. "
                 "Object compile: 'bugs8MxOther ^5' classified: '*Bugs8Elsewhere' notifying: nil. "
                 "TonelSource loadFile: d, 'Object.extension.st'. "
                 "r add: {TonelSource isTracked: Number. Object includesSelector: #bugs8MxOther}. "
                 "Number compile: 'bugs8MxB ^22' classified: '*Bugs8Mx' notifying: nil. "
                 "r add: {has value: '^22'}. "
                 "Object compile: 'bugs8MxA ^11' classified: '*Bugs8Mx' notifying: nil. "
                 "r add: {has value: '^11'. has value: 'Object >> bugs8MxA'. "
                 "  has value: 'Number >> bugs8MxB'. has value: '^22'. "
                 "  has value: 'Number class >> bugs8MxC'. has value: 'Number >> bugs8MxD'. "
                 "  has value: 'bugs8MxOther'}. "
                 "Number removeSelector: #bugs8MxB. "
                 "r add: {has value: 'bugs8MxB'. has value: 'Number class >> bugs8MxC'}. "
                 "r add: ([Number class compile: 'bugs8MxC ^33' classified: 'probes' "
                 "  notifying: nil. 'accepted'] on: TonelError do: [:e | "
                 "  (e messageText includesSubstring: 'Number class>>bugs8MxC') "
                 "    ifTrue: ['refused'] ifFalse: [e messageText]]). "
                 "r add: (has value: '^33'). "
                 "TonelSource forget: Number. "
                 "r add: {TonelSource isTracked: Object. TonelSource isTracked: Number}. "
                 "Object removeSelector: #bugs8MxA; removeSelector: #bugs8MxOther. "
                 "Number removeSelector: #bugs8MxD. Number class removeSelector: #bugs8MxC. "
                 "^r asArray printString", dir);
        check_string(expression,
                     "((true true ) (true ) (true true true true true true false ) (false true ) "
                     "'refused' false (false false ) )");
    }

    /*
     *  NET-8, the rest of it.  The JSON a request to /rest carries is
     *  parsed before the login is checked, and was bounded only by the
     *  64 MB maxRequestBytes: 64 MB of `7,' was thirteen minutes of a
     *  worker.  RestServer>>maxJsonBytes, 8 MB by default and settable from
     *  server.json, refuses a larger document with 413 before it is
     *  parsed: a JSON body, or a form's text fields, its files not
     *  counted.  Here the limit is 100: a body of 100 bytes is parsed and
     *  answered, 101 is 413, a form whose field is 150 bytes is 413, and a
     *  form whose 150 bytes are a file is not.  Before: maxJsonBytes: was
     *  not understood, and each was parsed whatever its size.
     */
    check_string("| crlf srv d run json form r | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "srv := RestServer new maxJsonBytes: 100; yourself. "
                 "d := RestDispatcher on: srv. "
                 "run := [:type :body | (d handle: (HttpRequest readFrom: (ReadStream on: "
                 "  'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, 'Content-Type: ', type, crlf, "
                 "  'Content-Length: ', body size printString, crlf, crlf, body) "
                 "  maxBodyBytes: 100000)) status]. "
                 "json := [:n | '{\"a\":\"', (String new: n - 8 withAll: $x), '\"}']. "
                 "form := [:file | '--b', crlf, 'Content-Disposition: form-data; name=\"f\"', "
                 "  (file ifTrue: ['; filename=\"f.txt\"'] ifFalse: ['']), crlf, crlf, "
                 "  'S', (String new: 149 withAll: $y), crlf, '--b--', crlf]. "
                 "r := OrderedCollection new. "
                 "r add: (json value: 100) size; add: (run value: 'application/json' value: (json value: 100)); "
                 "  add: (run value: 'application/json' value: (json value: 101)); "
                 "  add: (run value: 'multipart/form-data; boundary=b' value: (form value: false)); "
                 "  add: (run value: 'multipart/form-data; boundary=b' value: (form value: true)); "
                 "  add: RestServer new maxJsonBytes; "
                 "  add: (RestServer fromConfig: (JSONObject fromString: '{\"maxJsonBytes\":1234}')) "
                 "    maxJsonBytes. "
                 "^r asArray printString",
                 "(100 200 413 413 200 8388608 1234 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Whether the output bugs5_sys_output_has last left in `dir' contains
 *  `want' -- a second question about one run, without running it again.
 */
static int
bugs8n_output_has(const char *dir, const char *want)
{
    char    out[320];
    char   *text;
    long    length;
    FILE   *f;
    int     found = 0;

    snprintf(out, sizeof out, "%s/out.txt", dir);
    f = fopen(out, "rb");
    if (!f)
        return 0;
    if (fseek(f, 0, SEEK_END) == 0 && (length = ftell(f)) >= 0
     && fseek(f, 0, SEEK_SET) == 0
     && (text = malloc((size_t) length + 1)) != NULL) {
        length = (long) fread(text, 1, (size_t) length, f);
        text[length] = '\0';
        found = strstr(text, want) != NULL;
        free(text);
    }
    fclose(f);
    return found;
}

/*
 *  Bugs08, group D's mediums: library, files, the REST server and the
 *  desktop.  Image-side, in-process doIts like test_bugs8m_lib's, with
 *  scratch files under st_test_path.
 */
static void
test_bugs8n_lib(void)
{
    char expression[8192];

    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  NET-26.  RestServiceLoader>>classFor: read a back-end file over any
     *  class of its name that had not come from that path:
     *  services/Bag.class.st made the image's Bag a RestService (asBag
     *  then answered `Message not understood: add:'), services/Message
     *  broke every doesNotUnderstand:.  A first load asks the file which
     *  class it defines now, refuses a file that is not a Class file or
     *  defines a class not named after it, and refuses a name held by a
     *  class no Tonel Class file defined; a class another back end's file
     *  defined is still replaced by this one's.  The check loads
     *  services/Bag, services/Message, a services/Bugs8N26Foo whose header
     *  says Bag, and a services/Set that is an Extension of Set, then asks
     *  whether Bag, Message and Set are as they were; then a class of its
     *  own from two back ends in turn.  Before: Bag and Message loaded
     *  (and the image left broken), the Foo file redefining Bag, and Set
     *  given the extension's method.
     */
    {
        const char *dir  = st_test_path("bugs8-net26");
        const char *dir2 = st_test_path("bugs8-net26b");
        static const char *const files[][2] = {
            { "services/Bag.class.st",
              "Class { #name : 'Bag', #superclass : 'RestService', #category : 'services' }\n\n"
              "{ #category : 'x' }\nBag >> count [\n\t^1\n]\n" },
            { "services/Message.class.st",
              "Class { #name : 'Message', #superclass : 'RestService', #category : 'services' }\n\n"
              "{ #category : 'x' }\nMessage >> count [\n\t^1\n]\n" },
            { "services/Bugs8N26Foo.class.st",
              "Class { #name : 'Bag', #superclass : 'RestService', #category : 'services' }\n\n"
              "{ #category : 'x' }\nBag >> count [\n\t^1\n]\n" },
            { "services/Set.class.st",
              "Extension { #name : 'Set' }\n\n"
              "{ #category : '*services' }\nSet >> bugs8N26 [\n\t^1\n]\n" },
            { "services/Bugs8N26Svc.class.st",
              "Class { #name : 'Bugs8N26Svc', #superclass : 'Object', #category : 'services' }\n\n"
              "{ #category : 'x' }\nBugs8N26Svc >> answer [\n\t^1\n]\n" },
        };
        char   sub[1024];
        size_t i;
        FILE  *f;

        mkdir(dir, 0755);
        snprintf(sub, sizeof sub, "%s/services", dir);
        mkdir(sub, 0755);
        mkdir(dir2, 0755);
        snprintf(sub, sizeof sub, "%s/services", dir2);
        mkdir(sub, 0755);
        for (i = 0; i < sizeof files / sizeof files[0]; i++) {
            snprintf(sub, sizeof sub, "%s/%s", dir, files[i][0]);
            f = fopen(sub, "w");
            if (f) {
                fputs(files[i][1], f);
                fclose(f);
            }
        }
        snprintf(sub, sizeof sub, "%s/services/Bugs8N26Svc.class.st", dir2);
        f = fopen(sub, "w");
        if (f) {
            fputs("Class { #name : 'Bugs8N26Svc', #superclass : 'Object', "
                  "#category : 'services' }\n\n"
                  "{ #category : 'x' }\nBugs8N26Svc >> answer [\n\t^2\n]\n", f);
            fclose(f);
        }
        snprintf(expression, sizeof expression,
                 "| l r t | l := RestServiceLoader on: '%s'. r := OrderedCollection new. "
                 "t := [:loader :n | [(loader classFor: n) name] on: RestError "
                 "  do: [:e | e return: (e messageText copyReplaceAll: '%s/' with: '')]]. "
                 "r add: (t value: l value: 'services/Bag'); "
                 "  add: (t value: l value: 'services/Message'); "
                 "  add: (t value: l value: 'services/Bugs8N26Foo'); "
                 "  add: (t value: l value: 'services.Set'). "
                 "r add: {Bag superclass name. #(1 2 2) asBag occurrencesOf: 2. "
                 "  Message superclass name. "
                 "  [nil bugs8N26Nope] on: MessageNotUnderstood do: [:e | e return: e message selector]. "
                 "  Set includesSelector: #bugs8N26}. "
                 "r add: (t value: l value: 'services/Bugs8N26Svc'); "
                 "  add: (Smalltalk at: #Bugs8N26Svc) new answer; "
                 "  add: (t value: (RestServiceLoader on: '%s') value: 'services/Bugs8N26Svc'); "
                 "  add: (Smalltalk at: #Bugs8N26Svc) new answer. "
                 "TonelSource forget: (Smalltalk at: #Bugs8N26Svc). "
                 "Smalltalk removeClassNamed: #Bugs8N26Svc. "
                 "^r asArray printString", dir, dir, dir2);
        check_string(expression,
                     "('Bag is a class of the image, not a back-end class: services/Bag.class.st "
                     "cannot be loaded over it; give the service another name' "
                     "'Message is a class of the image, not a back-end class: "
                     "services/Message.class.st cannot be loaded over it; give the service "
                     "another name' 'services/Bugs8N26Foo.class.st does not define Bugs8N26Foo' "
                     "'services/Set.class.st does not define Set' "
                     "(Collection 2 Object bugs8N26Nope false ) Bugs8N26Svc 1 Bugs8N26Svc 2 )");
        for (i = 0; i < sizeof files / sizeof files[0]; i++) {
            snprintf(sub, sizeof sub, "%s/%s", dir, files[i][0]);
            unlink(sub);
        }
        snprintf(sub, sizeof sub, "%s/services/Bugs8N26Svc.class.st", dir2);
        unlink(sub);
        snprintf(sub, sizeof sub, "%s/services", dir);
        rmdir(sub);
        rmdir(dir);
        snprintf(sub, sizeof sub, "%s/services", dir2);
        rmdir(sub);
        rmdir(dir2);
    }

    /*
     *  FILES-15.  condenseChanges replaced the changes file the image ON
     *  DISK was written against and kept no copy, so a quit without
     *  saving after it left every renumbered method of the saved image
     *  reading its source at an old offset in the much shorter file:
     *  `position out of bounds', or another method's text.  The old file
     *  is kept as `.old' now, the new one carries the condense's id, and
     *  a start of an image saved before the condense puts `.old' back.
     *  The check saves an image with five methods accepted thirty times,
     *  condenses and quits without saving, and starts it again; then
     *  condenses TWICE before quitting -- the second condense must not
     *  replace the `.old' the saved image needs -- and starts it again;
     *  then condenses and saves, and starts once more, when nothing is to
     *  be put back.  Before: the second start answered `ERR Attempt to
     *  set the position of a PositionableStream out of bounds' for all
     *  five.
     */
    {
        char        dir[] = "/tmp/st2026-bugs8-files15-XXXXXX";
        char        command[4096];
        const char *want = "('m0 ^30' 'm1 ^26' 'm2 ^27' 'm3 ^28' 'm4 ^29' )";
        /*  What a saved image runs when it is started: the startup does not
         *  run again, the doIt that saved it carries on from the save.  */
        const char *resume =
            " Compiler evaluate: Smalltalk arguments first";
        const char *read_back =
            " ((0 to: 4) collect: [:i | [(Smalltalk at: #Bugs8F15)"
            " sourceCodeAt: ('m', i printString) asSymbol] on: Error do: [:e |"
            " e return: 'ERR ', e messageText]]) printString displayNl";
        int         ok;

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL FILES-15: cannot make a scratch directory\n");
        } else {
            snprintf(command, sizeof command,
                "\"$ST2026\" -bootstrap -profile " PROFILE " -startup"
                " \"Compiler evaluate: (Smalltalk arguments isEmpty"
                " ifTrue: ['nil'] ifFalse: [Smalltalk arguments first])\""
                " -o %s/s0.im >/dev/null 2>&1 && " ST_TEST_TIMEOUT " 120"
                " \"$ST2026\" -serve %s/s0.im -workers 1 \"| a |"
                " a := Object subclass: #Bugs8F15 instanceVariableNames: ''"
                " classVariableNames: '' poolDictionaries: '' category: 'Bugs8'."
                " 1 to: 30 do: [:i | a compile: 'm', (i rem: 5) printString, ' ^',"
                " i printString classified: 'x']. Smalltalk snapshotAs: '%s/s'"
                " thenQuit: true.%s\" && echo made",
                dir, dir, dir, resume);
            ok = bugs5_sys_output_has(dir, command, "made");
            /*  condensed, quit without saving, started again.  `;' and not
             *  `&&' after a run that does not quit: an image that stops on
             *  its own exits 1.  */
            snprintf(command, sizeof command,
                "(" ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/s.im -workers 1"
                " \"Smalltalk condenseChanges.%s\"; test -s %s/s.changes.old"
                " && " ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/s.im"
                " -workers 1 \"%s\")", dir, read_back, dir, dir, read_back);
            ok = ok && bugs5_sys_output_has(dir, command, want)
                    && bugs8n_output_has(dir, "is put back in its place");
            /*  twice, quit without saving, started again  */
            snprintf(command, sizeof command,
                "(" ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/s.im -workers 1"
                " \"Smalltalk condenseChanges; condenseChanges.%s\"; "
                ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/s.im"
                " -workers 1 \"%s\")", dir, read_back, dir, read_back);
            ok = ok && bugs5_sys_output_has(dir, command, want)
                    && bugs8n_output_has(dir, "is put back in its place");
            /*  condensed and saved: nothing to put back  */
            snprintf(command, sizeof command,
                "(" ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/s.im -workers 1"
                " \"Smalltalk condenseChanges. Smalltalk snapshotAs: '%s/s'"
                " thenQuit: true.%s\" && " ST_TEST_TIMEOUT " 120 \"$ST2026\""
                " -serve %s/s.im -workers 1 \"%s\")",
                dir, dir, resume, dir, read_back);
            ok = ok && bugs5_sys_output_has(dir, command, want)
                    && !bugs8n_output_has(dir, "condensed after");
            if (!ok) {
                ++st_test_failures;
                printf("  FAIL FILES-15: an image saved before condenseChanges"
                       " should get its changes file back (output in %s)\n", dir);
            } else {
                snprintf(command, sizeof command, "rm -rf %s", dir);
                (void) system(command);
            }
        }
    }

    /*
     *  NET-15.  The demo's Crud and Users updateRecord read the row with a
     *  SELECT and wrote it back with an UPDATE in the request's
     *  transaction.  On SQLite the SELECT's SHARED lock is kept to the end
     *  of the transaction, so two Saves at once each held SHARED while
     *  the other waited for it to go -- until the driver's busy timeout,
     *  a hundred seconds -- and one was refused `database is locked'.
     *  Each is one UPDATE now, whose row count says whether the row was
     *  there.  The check runs the demo's own services, from demo/backend,
     *  on two connections to one file with Timeout=200, one step after
     *  the other: A updates row 1 and does not commit; B's update of row
     *  2 waits for A and gives up; A commits -- refused before, because
     *  B's SELECT had left it holding SHARED; then B's update runs; and
     *  a missing row is still `no such record' / `no such user'.  Then
     *  what the table holds.  Through SQLite, so it is skipped where
     *  there is no driver.  Before: ('ran' 'busy' 'refused' 'ran'
     *  'committed' 'no such record' 'ran' 'busy' 'refused' ...), and the
     *  tables (('FL' 'WX' ) ('u1Y' 'v2N' ) ): A's edits lost.
     */
    {
        const char *db = st_test_path("bugs8-net15.db");
        char        journal[1100];

        snprintf(journal, sizeof journal, "%s-journal", db);
        unlink(db);
        unlink(journal);
        snprintf(expression, sizeof expression,
                 "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
                 "on: Error do: [:e | false]", db);
        if (evaluate(expression) == ST_TRUE) {
            /*  Three doIts, the state between them in a global: one is
             *  held to 2048 characters and 63 literals.  */
            snprintf(expression, sizeof expression,
                "| cs a | cs := 'DRIVER=SQLITE3;Database=%s;Timeout=200;'. "
                "a := DbConnection open: cs. "
                "#('create table phone (rec_id integer primary key, last_name varchar(20), "
                "  first_name varchar(20), phone_number varchar(25))' "
                " 'create table users (user_id integer primary key, user_name varchar(20), "
                "  user_password varchar(255), user_active char(1))' "
                " 'insert into phone values (1, ''L'', ''F'', null)' "
                " 'insert into phone values (2, ''L'', ''F'', null)' "
                " 'insert into users values (1, ''u1'', ''p'', ''Y'')' "
                " 'insert into users values (2, ''u2'', ''p'', ''Y'')') "
                "  do: [:s | a executeImmediate: s]. "
                "a commit. "
                "Smalltalk at: #Bugs8N15 put: (Array with: a with: (DbConnection open: cs) "
                "  with: (RestServiceLoader on: 'demo/backend')). ^'ok'", db);
            check_string(expression, "ok");
            check_string(
                "| g a b l run com p u c us r | g := Smalltalk at: #Bugs8N15. "
                "a := g at: 1. b := g at: 2. l := g at: 3. c := 'Crud'. us := 'Users'. "
                "run := [:n :db :in | [((l classFor: 'services/', n) new setInjson: in "
                "  outjson: JSONObject new db: db request: nil; yourself) updateRecord. 'ran'] "
                "  on: Error do: [:e | e return: ((e isKindOf: RestUserError) "
                "    ifTrue: [e messageText] ifFalse: ['busy'])]]. "
                "com := [:db | [db commit. 'committed'] on: Error do: [:e | e return: 'refused']]. "
                "p := [:id | JSONObject fromString: '{\"firstName\":\"W\",\"lastName\":\"X\",'"
                "  , '\"phoneNumber\":\"1\",\"id\":', id printString, '}']. "
                "u := [:id | JSONObject fromString: '{\"userName\":\"v', id printString, "
                "  '\",\"userPassword\":\"\",\"userActive\":\"N\",\"id\":', id printString, '}']. "
                "r := OrderedCollection new. "
                "r add: (run value: c value: a value: (p value: 1)); "
                "  add: (run value: c value: b value: (p value: 2)); add: (com value: a). "
                "b rollback. "
                "r add: (run value: c value: b value: (p value: 2)); add: (com value: b); "
                "  add: (run value: c value: a value: (p value: 99)); "
                "  add: (run value: us value: a value: (u value: 1)); "
                "  add: (run value: us value: b value: (u value: 2)); add: (com value: a). "
                "b rollback. "
                "r add: (run value: us value: b value: (u value: 2)); add: (com value: b); "
                "  add: (run value: us value: a value: (u value: 99)). "
                "^r asArray printString",
                "('ran' 'busy' 'committed' 'ran' 'committed' 'no such record' "
                "'ran' 'busy' 'committed' 'ran' 'committed' 'no such user' )");
            check_string(
                "| g a r | g := Smalltalk at: #Bugs8N15. a := g at: 1. a rollback. "
                "r := Array "
                "  with: ((a fetchAll: 'select first_name || last_name as n from phone "
                "    order by rec_id') collect: [:x | x stringAt: 'n']) asArray "
                "  with: ((a fetchAll: 'select user_name || user_active as n from users "
                "    order by user_id') collect: [:x | x stringAt: 'n']) asArray. "
                "a close. (g at: 2) close. Smalltalk removeKey: #Bugs8N15. "
                "#(#Crud #Users) do: [:n | (Smalltalk includesKey: n) ifTrue: [ "
                "  TonelSource forget: (Smalltalk at: n). Smalltalk removeClassNamed: n]]. "
                "^r printString",
                "(('WX' 'WX' ) ('v1N' 'v2N' ) )");
        } else
            printf("  skipped NET-15: no SQLITE3 driver\n");
        unlink(db);
        unlink(journal);
    }

    /*
     *  FILES-11.  An image started where its changes file could not be
     *  written compiled nothing: every compile appended its source to the
     *  file, the open or the write failed, and the error came out of
     *  TonelSource loadFile:, Object compile: and every REST service's
     *  first request.  The changes stream is kept in memory now, holding
     *  what the file held, and one line on stderr says so.  The check
     *  saves an image with a method accepted into its changes file, makes
     *  the file and its directory read-only, and starts it: a Tonel class
     *  loads and runs, a method compiles and runs, and both sources read
     *  back, the new one and the one accepted before.  That run saves the
     *  image into a writable directory, which is started in turn and
     *  still has both.  Then a copy of the image alone in a read-only
     *  directory, with no changes file at all.  Skipped for root, whom no
     *  mode stops.  Before: ('ERR <dir>/ro/app.im.changes write:, Bad
     *  file descriptor' 'ERR ...' ...), and `open:, No such file or
     *  directory' for the image alone.
     */
    if (geteuid() != 0) {
        char        dir[] = "/tmp/st2026-bugs8-files11-XXXXXX";
        char        command[4096];
        char        path[512];
        char        run[1024];
        const char *resume =
            " Compiler evaluate: Smalltalk arguments first";
        /*  The %s is the directory the Tonel file is in.  */
        const char *probe =
            " | t r | t := [:b | b on: Error do: [:e | e return: 'ERR ', e messageText]]."
            " r := OrderedCollection new."
            " r add: (t value: [TonelSource loadFile: '%s/Bugs8F11.class.st'. 'loaded']);"
            " add: (t value: [(Smalltalk at: #Bugs8F11) new answer]);"
            " add: (t value: [Object compile: 'bugs8F11new ^42' classified: 'x'."
            " 3 bugs8F11new]);"
            " add: (t value: [Object sourceCodeAt: #bugs8F11new]);"
            " add: (t value: [Object sourceCodeAt: #bugs8F11old])."
            " r asArray printString displayNl.";
        const char *read_back =
            " | t | t := [:b | b on: Error do: [:e | e return: 'ERR ', e messageText]]."
            " {t value: [(Smalltalk at: #Bugs8F11) new answer]."
            " t value: [Object sourceCodeAt: #bugs8F11new]."
            " t value: [Object sourceCodeAt: #bugs8F11old]} printString displayNl";
        FILE       *f;
        int         ok;

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL FILES-11: cannot make a scratch directory\n");
        } else {
            snprintf(path, sizeof path, "%s/ro", dir);
            mkdir(path, 0755);
            snprintf(path, sizeof path, "%s/ro/Bugs8F11.class.st", dir);
            f = fopen(path, "w");
            if (f) {
                fputs("Class { #name : 'Bugs8F11', #superclass : 'Object',"
                      " #category : 'Bugs8' }\n\n"
                      "{ #category : 'x' }\nBugs8F11 >> answer [\n\t^1\n]\n", f);
                fclose(f);
            }
            /*  An image with a method in its changes file, saved.  */
            snprintf(command, sizeof command,
                "\"$ST2026\" -bootstrap -profile " PROFILE " -startup"
                " \"Compiler evaluate: (Smalltalk arguments isEmpty"
                " ifTrue: ['nil'] ifFalse: [Smalltalk arguments first])\""
                " -o %s/ro/app.im >/dev/null 2>&1 && " ST_TEST_TIMEOUT " 120"
                " \"$ST2026\" -serve %s/ro/app.im -workers 1 \"Object compile:"
                " 'bugs8F11old ^41' classified: 'x'. Smalltalk snapshotAs:"
                " '%s/ro/app' thenQuit: true.%s\" && rm -f %s/ro/app.changes"
                " && echo made",
                dir, dir, dir, resume, dir);
            ok = bugs5_sys_output_has(dir, command, "made");
            /*  The file and its directory read-only: it loads, compiles
             *  and reads both back, and says why once; then it is saved
             *  where it can be written, and started there.  `;' and not
             *  `&&' around it, so the modes go back whatever it does.  */
            snprintf(path, sizeof path, "%s/ro", dir);
            snprintf(run, sizeof run, probe, path);
            snprintf(command, sizeof command,
                "(chmod 444 %s/app.im.changes; chmod 555 %s; "
                ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/app.im -workers 1"
                " \"%s Smalltalk snapshotAs: '%s/saved' thenQuit: true.%s\";"
                " chmod 755 %s; chmod 644 %s/app.im.changes)",
                path, path, path, run, dir, resume, path, path);
            ok = ok && bugs5_sys_output_has(dir, command,
                    "('loaded' 1 42 'bugs8F11new ^42' 'bugs8F11old ^41' )")
                 && bugs8n_output_has(dir, "is kept in memory");
            snprintf(command, sizeof command,
                ST_TEST_TIMEOUT " 120 \"$ST2026\" -serve %s/saved.im -workers 1"
                " \"%s\"", dir, read_back);
            ok = ok && bugs5_sys_output_has(dir, command,
                    "(1 'bugs8F11new ^42' 'bugs8F11old ^41' )")
                 && !bugs8n_output_has(dir, "is kept in memory");
            /*  The image alone in a read-only directory: the method
             *  accepted before has no source here (its file was not
             *  brought along, and st2026 says so), and everything else is
             *  as above.  */
            snprintf(path, sizeof path, "%s/ro2", dir);
            snprintf(run, sizeof run, probe, path);
            snprintf(command, sizeof command,
                "(mkdir %s && cp %s/ro/app.im %s/ro/Bugs8F11.class.st %s"
                " && chmod 555 %s; " ST_TEST_TIMEOUT " 120 \"$ST2026\""
                " -serve %s/app.im -workers 1 \"%s\"; chmod 755 %s)",
                path, dir, dir, path, path, path, run, path);
            ok = ok && bugs5_sys_output_has(dir, command,
                    "('loaded' 1 42 'bugs8F11new ^42' ")
                 && bugs8n_output_has(dir, "is kept in memory");
            if (!ok) {
                ++st_test_failures;
                printf("  FAIL FILES-11: an image whose changes file cannot be"
                       " written should compile into memory (output in %s)\n", dir);
            } else {
                snprintf(command, sizeof command, "rm -rf %s", dir);
                (void) system(command);
            }
        }
    } else
        printf("  skipped FILES-11: running as root\n");

    /*
     *  FILES-11, the loader's half.  A service whose first load failed
     *  after its class was defined -- the definition's own logging, the
     *  class comment going to the changes file, is where a changes file
     *  that cannot be written stopped it -- left the class in Smalltalk
     *  with no methods, and NET-26's rule then refused every later
     *  request as `a class of the image'.  The loader takes out what a
     *  cut-short first load leaves.  The check loads a service with a
     *  class comment through a changes stream that cannot be written to,
     *  then through the real one.  Before: ('refused' true 'Bugs8N11Gone
     *  is a class of the image, not a back-end class: ...').
     */
    {
        const char *dir = st_test_path("bugs8-files11b");
        char        sub[1024];
        FILE       *f;

        mkdir(dir, 0755);
        snprintf(sub, sizeof sub, "%s/services", dir);
        mkdir(sub, 0755);
        snprintf(sub, sizeof sub, "%s/services/Bugs8N11Gone.class.st", dir);
        f = fopen(sub, "w");
        if (f) {
            fputs("\"\nA service whose first load fails.\n\"\n"
                  "Class { #name : 'Bugs8N11Gone', #superclass : 'Object',"
                  " #category : 'services' }\n\n"
                  "{ #category : 'x' }\nBugs8N11Gone >> answer [\n\t^1\n]\n", f);
            fclose(f);
        }
        snprintf(expression, sizeof expression,
                 "| l saved r | l := RestServiceLoader on: '%s'. saved := SourceFiles at: 2. "
                 "r := [SourceFiles at: 2 put: (ReadStream on: String new). "
                 "  [(l classFor: 'services/Bugs8N11Gone') name] on: Error "
                 "    do: [:e | e return: 'refused']] "
                 "  ensure: [SourceFiles at: 2 put: saved]. "
                 "r := {r. Smalltalk includesKey: #Bugs8N11Gone. "
                 "  [(l classFor: 'services/Bugs8N11Gone') new answer] "
                 "    on: Error do: [:e | e return: e messageText]}. "
                 "(Smalltalk includesKey: #Bugs8N11Gone) ifTrue: [ "
                 "  TonelSource forget: (Smalltalk at: #Bugs8N11Gone). "
                 "  Smalltalk removeClassNamed: #Bugs8N11Gone]. "
                 "^r printString", dir);
        check_string(expression, "('refused' false 1 )");
        unlink(sub);
        snprintf(sub, sizeof sub, "%s/services", dir);
        rmdir(sub);
        rmdir(dir);
    }

    /*
     *  KERNA-8.  IdentityDictionary>>findKeyOrNil: began at
     *  `key asOop \\ length + 1', and a SmallInteger's oop is its value,
     *  so the keys 1 to n sat in one unbroken run of slots; removeKey:
     *  re-probes every key from the hole to the next empty slot, so
     *  removing them in order -- the order keys hands them out in -- was
     *  quadratic: 4,000 took 8.3 s.  The bucket comes from IdentitySet's mixed hash now,
     *  and MethodDictionary keeps 1983's start, which the interpreter
     *  and the bootstrap use.  The check fills an IdentityDictionary with
     *  1 to 2000 and asks for its longest run of occupied slots (2000
     *  before, 3 now), reads every key back, empties it in ascending
     *  order; then compiles a hundred methods into a class, removes every
     *  other one, and sends and looks up what is left; and asks every
     *  IdentityDictionary in the image for each of its keys.  Before:
     *  (true true false true true true ), the run 2000 long and the removals
     *  two and a half seconds.
     */
    check_string("| d run m ok c o sel | "
                 "d := IdentityDictionary new. 1 to: 2000 do: [:i | d at: i put: i * 2]. "
                 "run := 0. m := 0. 1 to: d basicSize do: [:i | (d basicAt: i) isNil "
                 "  ifTrue: [run := 0] ifFalse: [run := run + 1. m := m max: run]]. "
                 "ok := OrderedCollection new. "
                 "ok add: ((1 to: 2000) allSatisfy: [:i | (d at: i) = (i * 2)]). "
                 "d keys asSortedCollection do: [:k | d removeKey: k]. "
                 "ok add: d isEmpty; add: m < 16. "
                 "c := Object subclass: #Bugs8K8 instanceVariableNames: '' "
                 "  classVariableNames: '' poolDictionaries: '' category: 'Bugs8'. "
                 "sel := [:i | ('m', i printString) asSymbol]. "
                 "1 to: 100 do: [:i | c compile: 'm', i printString, ' ^', i printString "
                 "  classified: 'x']. "
                 "1 to: 99 by: 2 do: [:i | c removeSelector: (sel value: i)]. "
                 "o := c new. "
                 "ok add: ((2 to: 100 by: 2) allSatisfy: [:i | (o perform: (sel value: i)) = i "
                 "  and: [c includesSelector: (sel value: i)]]); "
                 "  add: ((1 to: 99 by: 2) allSatisfy: [:i | (c includesSelector: (sel value: i)) not]); "
                 "  add: ((IdentityDictionary allInstances reject: [:x | x isKindOf: MethodDictionary]) "
                 "    allSatisfy: [:x | x keys allSatisfy: [:k | x includesKey: k]]). "
                 "Smalltalk removeClassNamed: #Bugs8K8. "
                 "^ok asArray printString",
                 "(true true true true true true )");

#ifdef ST_HAVE_SDL3
    /*
     *  GUI-4.  GFX_set_cursor handed SDL the cursor's hot spot with its
     *  shape, and SDL draws the hot-spot pixel AT the pointer position
     *  that primitive 90 answers as mousePoint -- to which the image adds
     *  the hot spot again, since 1983's display drew a cursor with its
     *  top left at the mouse and Sensor cursorPoint is `mousePoint -
     *  offset'.  The image acted 14 pixels past the corner cursor's
     *  visible tip, 7 past the cross-hair's.  SDL is told 0,0 now: the
     *  shape's top left at the position, as the image's arithmetic
     *  assumes.  The check shows the corner, the cross-hair and the
     *  arrow in a window under SDL's dummy driver and reads the trace.
     *  Before: `cursor shape changed, hot spot 14,14', then `7,7'.
     */
    {
        char        dir[] = "/tmp/st2026-bugs8-gui4-XXXXXX";
        char        command[2048];

        ++st_test_checks;
        if (!mkdtemp(dir)) {
            ++st_test_failures;
            printf("  FAIL GUI-4: cannot make a scratch directory\n");
        } else {
            snprintf(command, sizeof command,
                "\"$ST2026\" -bootstrap -profile " PROFILE " -startup"
                " \"Display beDisplay. [Clipboard isAvailable] whileFalse:"
                " [(Delay forMilliseconds: 10) wait]. Cursor corner show."
                " (Delay forMilliseconds: 100) wait. Cursor crossHair show."
                " (Delay forMilliseconds: 100) wait. Cursor normal show."
                " (Delay forMilliseconds: 100) wait. Smalltalk quit\""
                " -o %s/cursor.im >/dev/null 2>&1 && SDL_VIDEODRIVER=dummy"
                " ST_DISPLAY_TRACE=1 " ST_TEST_TIMEOUT " 60 \"$ST2026\" -run"
                " %s/cursor.im 50000000", dir, dir);
            if (!bugs5_sys_output_has(dir, command,
                    "st2026: cursor shape changed, offset -14@-14, SDL hot spot 0,0\n"
                    "st2026: cursor shape changed, offset -7@-7, SDL hot spot 0,0\n")) {
                ++st_test_failures;
                printf("  FAIL GUI-4: SDL should be given a cursor's top left"
                       " as its hot spot (output in %s)\n", dir);
            } else {
                snprintf(command, sizeof command, "rm -rf %s", dir);
                (void) system(command);
            }
        }
    }
#endif

    /*
     *  GUI-6.  paste chose the system clipboard's text into
     *  CurrentSelection and then sent closeTypeIn, which ends a run of
     *  typing by making the characters just typed the shared buffer and
     *  selecting them: text copied in a terminal, `abc' typed, paste --
     *  and `abc' was replaced by itself and selected, and a second paste
     *  replaced it with the clipboard.  The type-in is closed first now,
     *  and text taken from the clipboard after typing goes in at the
     *  caret; Clipboard keeps the text the image put there last
     *  (LastPut), so its own copy pastes with its emphasis.  The check
     *  drives a ParagraphEditor whose display methods do nothing, through
     *  a Clipboard whose primitive is a variable: `abc' typed after
     *  `xyz' and then a paste of text from outside; of the image's own
     *  bold copy; and with no clipboard, which is 1983's paste.  Answers
     *  are the text, the selection, and the emphasis of character 8.
     *  Before: ('xyzabc' 4 7 1 ) all three times.
     */
    check_string(
        "| e c | e := ParagraphEditor subclass: #Bugs8G6Editor "
        "instanceVariableNames: '' classVariableNames: '' poolDictionaries: '' "
        "category: 'Bugs8'. #('deselect' 'selectAndScroll' 'updateMarker') do: "
        "[:m | e compile: m, ' ^self' classified: 'x']. e compile: 'typed: "
        "aString at: i  self selectAt: i. self replaceSelectionWith: aString "
        "asText. startBlock := stopBlock copy. beginTypeInBlock := paragraph "
        "characterBlockForIndex: i' classified: 'x'. e compile: 'state ^Array "
        "with: paragraph text asString with: startBlock stringIndex with: "
        "stopBlock stringIndex with: (paragraph text emphasisAt: 8)' "
        "classified: 'x'. c := Clipboard subclass: #Bugs8G6Clip "
        "instanceVariableNames: '' classVariableNames: '' poolDictionaries: '' "
        "category: 'Bugs8'. c class instanceVariableNames: 'held'. c class "
        "compile: 'primCommand: n with: x  n = 2 ifTrue: [held := x. ^true]. n "
        "= 1 ifTrue: [^held]. ^held notNil' classified: 'x'. c class compile: "
        "'held: x  held := x' classified: 'x'. ^'ok'",
        "ok");
    check_string(
        "| c real saved cur r ed | real := Smalltalk at: #Clipboard. saved := "
        "Clipboard classPool at: #LastPut ifAbsent: [nil]. cur := "
        "ParagraphEditor classPool at: #CurrentSelection. c := Smalltalk at: "
        "#Bugs8G6Clip. r := OrderedCollection new. ed := [:held | | x | x := "
        "(Smalltalk at: #Bugs8G6Editor) newParagraph: 'xyz' asParagraph. x "
        "typed: 'abc' at: 4. c held: held. x paste. x state]. [Smalltalk at: "
        "#Clipboard put: c. r add: (ed value: 'OUTSIDE'). c text: (Text string: "
        "'COPIED' emphasis: 2). r add: (ed value: 'COPIED'); add: (ed value: "
        "nil)] ensure: [Smalltalk at: #Clipboard put: real. (Clipboard "
        "classPool includesKey: #LastPut) ifTrue: [Clipboard classPool at: "
        "#LastPut put: saved]. ParagraphEditor classPool at: #CurrentSelection "
        "put: cur]. #(#Bugs8G6Editor #Bugs8G6Clip) do: [:n | Smalltalk "
        "removeClassNamed: n]. ^r asArray printString",
        "(('xyzabcOUTSIDE' 7 14 1 ) ('xyzabcCOPIED' 7 13 2 ) ('xyzabc' 4 7 1 ) )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, group 1b's low-medium and low findings: the network, the HTTP
 *  client and server, the REST server and the LLM client.  Image-side,
 *  in-process doIts; every socket is on 127.0.0.1 at a port the system
 *  picks, and no outside host is asked anything.
 */
static void
test_bugs8l_1b(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  NET-2.  A process ended while it waited in Socket class>>connectTo:
     *  port:timeout: left the socket being connected open for the life of
     *  the image, and HttpClient connected outside its ensure:.  A
     *  listener with a backlog of one that never accepts is filled until a
     *  connect times out, so the next connects wait for an answer that
     *  never comes; two HttpClient gets (the default connect timeout, and
     *  none) and two plain connects are forked into that and terminated.
     *  The count of open sockets must not move, none of the four may have
     *  finished, and an ordinary connect still answers an open socket.
     *  Before: (4 0 true ).
     */
    check_string("| l port fill t before url done r ok | "
                 "l := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 1. "
                 "port := l localPort. fill := OrderedCollection new. done := 0. "
                 "t := [[Socket connectTo: '127.0.0.1' port: port timeout: 300] "
                 "  on: TimedOut do: [:e | e return: nil]]. "
                 "[fill size < 20 and: [(fill add: t value) notNil]] whileTrue. "
                 "before := Socket openCount. url := 'http://127.0.0.1:', port printString, '/'. "
                 "{[HttpClient new get: url]. [HttpClient new connectTimeout: nil; get: url]. "
                 " [(Socket connectTo: '127.0.0.1' port: port timeout: 5000) close]. "
                 " [(Socket connectTo: '127.0.0.1' port: port) close]} do: [:b | | p | "
                 "  p := [b value. done := done + 1] fork. "
                 "  (Delay forMilliseconds: 50) wait. p terminate]. "
                 "r := {Socket openCount - before. done}. "
                 "fill do: [:s | s isNil ifFalse: [s close]]. l close. "
                 "l := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 4. "
                 "ok := Socket connectTo: '127.0.0.1' port: l localPort timeout: 1000. "
                 "r := r, {ok isOpen}. ok close. l close. ^r printString",
                 "(0 0 true )");

    /*
     *  NET-4.  HttpClient's readTimeout: and totalTimeout: bounded only
     *  the reads, so a POST whose body is larger than the socket buffers,
     *  to a peer that accepted and stopped reading, parked the caller for
     *  ever.  48 MB to a peer that takes nothing is a TimedOut for the
     *  per-progress bound (readTimeout, 1 s); to a peer that takes 256 KB
     *  every tenth of a second -- never idle, and twenty seconds at that
     *  rate -- a TimedOut for the deadline (totalTimeout, 3 s).  Each must
     *  come in under six seconds.  Before: neither answered in eight.
     */
    check_string("| body buf l held stop run | "
                 "body := String new: 48000000. buf := String new: 262144. "
                 "run := [:drip | | t0 done r w | "
                 "  l := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 4. "
                 "  stop := false. held := nil. "
                 "  [[held := l accept. [stop] whileFalse: [(Delay forMilliseconds: 100) wait. "
                 "    drip ifTrue: [held receiveInto: buf timeout: 10]]] on: Error do: [:e | nil]] fork. "
                 "  done := Semaphore new. r := 'no answer'. t0 := Time millisecondClockValue. "
                 "  [r := [(HttpClient new readTimeout: 1000; totalTimeout: 3000; "
                 "    post: 'http://127.0.0.1:', l localPort printString, '/' body: body "
                 "    contentType: 'text/plain') status] on: TimedOut do: [:e | e messageText]. "
                 "   done signal] fork. "
                 "  w := [(Delay forSeconds: 8) wait. done signal] fork. "
                 "  done wait. w terminate. stop := true. "
                 "  (Delay forMilliseconds: 150) wait. held notNil ifTrue: [held close]. l close. "
                 "  {r. (Time millisecondClockValue - t0) < 6000}]. "
                 "^{run value: false. run value: true} printString",
                 "(('the peer took nothing for 1000 ms' true ) "
                 "('the peer had not taken everything sent before its deadline' true ) )");

    /*
     *  NET-3.  The two socket commands that write bytes -- 16, the
     *  entropy source, and 5, a receive -- took any byte object, so
     *  `Socket primCommand: 16 with: #sym ...' answered true having
     *  overwritten an interned Symbol.  A Symbol, a Float and a
     *  LargePositiveInteger now fail the primitive (the fallback's
     *  NetError), for the entropy source and for a receive with bytes
     *  waiting, and the Symbol keeps its spelling; a String and a
     *  ByteArray are filled as before, and the bytes the refused receive
     *  would have taken are still there to read.  Before: (true false
     *  true true true true 3 'nothing' ).
     */
    check_string("| f l c a r buf n | r := OrderedCollection new. buf := String new: 3. "
                 "f := [:b | [Socket primCommand: 16 with: b with: nil with: nil] "
                 "  on: NetError do: [:e | e return: 'refused']]. "
                 "r add: (f value: #bugs8Net3Sym); "
                 "  add: #bugs8Net3Sym == ('bugs8Net3', 'Sym') asSymbol; "
                 "  add: (f value: 1.5 copy); add: (f value: (2 raisedTo: 100)); "
                 "  add: (f value: (String new: 8)); add: (f value: (ByteArray new: 8)). "
                 "l := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 4. "
                 "c := Socket connectTo: '127.0.0.1' port: l localPort. a := l accept. "
                 "c send: 'abc'. (Delay forMilliseconds: 100) wait. "
                 "r add: ([Socket primCommand: 5 with: a handle with: #bugs8Net3Rcv with: 3] "
                 "  on: NetError do: [:e | e return: 'refused']). "
                 "n := a receiveInto: buf timeout: 1000. "
                 "r add: (n isNil ifTrue: ['nothing'] ifFalse: [buf copyFrom: 1 to: n]). "
                 "c close. a close. l close. ^r asArray printString",
                 "('refused' true 'refused' 'refused' true true 'refused' 'abc' )");

    /*
     *  NET-11.  A bare CR inside a request line or a header line stayed in
     *  it: `X: a' CR `Content-Length: 37' was one header here and two to
     *  a front end that ends a line at CR, so the 37 bytes after the
     *  blank line were served as a second request.  Now a line holding a
     *  CR, or a NUL, is 400: in a header value, in Host, in the target, a
     *  NUL in a value; an ordinary request is read as before.  Before:
     *  (2 1 1 2 2 ).  Then the smuggle itself, through a socket: before,
     *  two responses and the connection left open, (2 false nil ); now
     *  one 400 and the connection closed.
     */
    check_string("| crlf cr run | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "cr := String with: (Character value: 13). "
                 "run := [:text | [(HttpRequest fromString: text) headers size] "
                 "  on: HttpError do: [:e | e status]]. "
                 "^{run value: 'POST /echo HTTP/1.1', crlf, 'Host: x', crlf, 'X: a', cr, "
                 "  'Content-Length: 5', crlf, crlf, 'hello'. "
                 "run value: 'GET /echo HTTP/1.1', crlf, 'Host: a', cr, 'b', crlf, crlf. "
                 "run value: 'GET /echo', cr, 'X HTTP/1.1', crlf, 'Host: x', crlf, crlf. "
                 "run value: 'GET /echo HTTP/1.1', crlf, 'Host: x', crlf, 'X: a', "
                 "  (String with: (Character value: 0)), 'b', crlf, crlf. "
                 "run value: 'GET /echo HTTP/1.1', crlf, 'Host: x', crlf, 'X: a', crlf, crlf} "
                 "printString",
                 "(400 400 400 400 2 )");
    check_string("| s c crlf buf n all inner | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "s := HttpServer new port: 0; bindAddress: '127.0.0.1'; yourself. "
                 "s at: '/echo' put: [:q | HttpResponse text: 'echo ', q body size printString]. "
                 "s start. buf := String new: 4096. all := ''. "
                 "inner := 'GET /echo HTTP/1.1', crlf, 'Host: x', crlf, crlf. "
                 "[c := Socket connectTo: '127.0.0.1' port: s port. "
                 " c send: 'POST /echo HTTP/1.1', crlf, 'Host: x', crlf, 'X: a', "
                 "   (String with: (Character value: 13)), 'Content-Length: ', "
                 "   inner size printString, crlf, crlf, inner. "
                 " [(n := c receiveInto: buf timeout: 2000) notNil and: [n > 0]] "
                 "   whileTrue: [all := all, (buf copyFrom: 1 to: n)]. "
                 " c close] ensure: [s stop]. "
                 "^{all size - (all copyReplaceAll: 'HTTP/1.1 ' with: '') size // 9. "
                 "(all beginsWith: 'HTTP/1.1 400'). n} printString",
                 "(1 true 0 )");

    /*
     *  NET-5.  A server that answers before it has read the whole request
     *  and closes -- 413 for a body over its limit, 401 from a proxy --
     *  was reported by HttpClient as `send: Connection reset by peer': the
     *  reply that says why was in the receive buffer and was never read.
     *  A peer of the check's own reads 100 bytes, answers 413 with a
     *  three-byte body and closes; and this project's HttpServer, at a
     *  maxRequestBytes of 1,000, answers a 20 MB POST 413 before reading
     *  it.  Each is now the reply; a peer that answers nothing is still
     *  the send's NetError.  Before: ('send: Connection reset by peer'
     *  'send:' 'send: Connection reset by peer' ).
     */
    check_string("| crlf body l buf r s post | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "body := String new: 20000000. buf := String new: 100. r := OrderedCollection new. "
                 "post := [:url | [ | p | p := HttpClient new post: url body: body "
                 "  contentType: 'text/plain'. {p status. p body size}] "
                 "  on: NetError do: [:e | e messageText]]. "
                 "l := ServerSocket listenOn: 0 address: '127.0.0.1' backlog: 4. "
                 "[[ | a | a := l accept. a receiveInto: buf. a send: 'HTTP/1.1 413 Too Big', crlf, "
                 "  'Content-Length: 3', crlf, 'Connection: close', crlf, crlf, 'big'. "
                 "  (Delay forMilliseconds: 300) wait. a close] on: Error do: [:e | nil]] fork. "
                 "r add: (post value: 'http://127.0.0.1:', l localPort printString, '/'). "
                 "[[ | a | a := l accept. a receiveInto: buf. a close] on: Error do: [:e | nil]] fork. "
                 "r add: ((post value: 'http://127.0.0.1:', l localPort printString, '/') "
                 "  copyFrom: 1 to: 5). l close. "
                 "s := HttpServer new port: 0; bindAddress: '127.0.0.1'; maxRequestBytes: 1000; yourself. "
                 "s at: '/x' put: [:q | HttpResponse text: 'ok']. s start. "
                 "[r add: (post value: 'http://127.0.0.1:', s port printString, '/x')] ensure: [s stop]. "
                 "^r asArray printString",
                 "((413 3 ) 'send:' (413 34 ) )");

    /*
     *  NET-6.  HttpClientResponse read a folded header's continuation line
     *  as a header of its own: `X-A: a' and then ` Content-Length: 3'
     *  framed the body at three bytes.  A line beginning with a space or a
     *  tab now continues the header above it; a continuation with nothing
     *  above it, and a name with whitespace before its colon, are a
     *  NetError; an ordinary reply is read as before.  Before:
     *  ((200 'hel' 'a' ) (200 'hello' 'a' ) (200 'hel' nil ) (200 'hello'
     *  'a' ) (200 'hello' 'a' ) ).
     */
    check_string("| crlf run | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "run := [:text | [ | r | r := HttpClientResponse readFrom: (ReadStream on: text). "
                 "  {r status. r body. r headerAt: 'x-a'}] on: NetError do: [:e | 'NetError']]. "
                 "^{run value: 'HTTP/1.1 200 OK', crlf, 'X-A: a', crlf, ' Content-Length: 3', crlf, crlf, 'hello'. "
                 "run value: 'HTTP/1.1 200 OK', crlf, 'X-A: a', crlf, (String with: Character tab), 'b', "
                 "  crlf, 'Content-Length: 5', crlf, crlf, 'hello'. "
                 "run value: 'HTTP/1.1 200 OK', crlf, 'Content-Length : 3', crlf, crlf, 'hello'. "
                 "run value: 'HTTP/1.1 200 OK', crlf, ' X-A: a', crlf, 'Content-Length: 5', crlf, crlf, 'hello'. "
                 "run value: 'HTTP/1.1 200 OK', crlf, 'X-A: a', crlf, 'Content-Length: 5', crlf, crlf, 'hello'} "
                 "printString",
                 "((200 'hello' 'a Content-Length: 3' ) (200 'hello' 'a b' ) 'NetError' 'NetError' "
                 "(200 'hello' 'a' ) )");

    /*
     *  NET-7.  A 2xx reply or stream event that is JSON in the wrong shape
     *  escaped lib/LLM as a MessageNotUnderstood or a JSONError, which an
     *  `on: LLMError do:' does not catch: a delta that is missing or a
     *  String, a content that is a String or holds a number, a tool_use
     *  whose input is a String, choices that are a number or hold one, a
     *  message that is a String or a number, tool calls that are not
     *  objects, and a tool call with no function, no name or arguments
     *  that are not an object.  Each is now an LLMError, from a listener
     *  of the check's own (LLMTestCase's); and Anthropic's events written
     *  `data:  {' with two spaces, which were all skipped and the answer
     *  reported cut off, are read.  Before: (MessageNotUnderstood
     *  JSONError MessageNotUnderstood JSONError MessageNotUnderstood
     *  JSONError LLMError LLMError ), (MessageNotUnderstood JSONError
     *  JSONError MessageNotUnderstood MessageNotUnderstood
     *  MessageNotUnderstood MessageNotUnderstood 'ok' ) and
     *  (MessageNotUnderstood MessageNotUnderstood MessageNotUnderstood
     *  MessageNotUnderstood MessageNotUnderstood 'ok' ).
     */
    check_string("| t run ev stop | t := AnthropicTest new. run := [:reply :streamed | t "
                 "serving: reply do: [:url | [ | c | c := (Anthropic apiKey: 'k' model: "
                 "'m') url: url; yourself. streamed ifTrue: [c send: 'hi' do: [:p | ]] "
                 "ifFalse: [c send: 'hi']] on: Error do: [:e | e class name]]]. ev := "
                 "'{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"ok\"}}'. "
                 "stop := '{\"type\":\"message_stop\"}'. ^{run value: (t events: "
                 "{'{\"type\":\"content_block_delta\",\"index\":0}'. ev. stop}) value: "
                 "true. run value: (t events: "
                 "{'{\"type\":\"content_block_delta\",\"delta\":\"x\"}'. ev. stop}) "
                 "value: true. run value: (t events: {'{\"type\":\"message_delta\"}'. ev. "
                 "stop}) value: true. run value: (t chunked: '{\"content\":\"plain\"}') "
                 "value: false. run value: (t chunked: '{\"content\":[5]}') value: false. "
                 "run value: (t chunked: "
                 "'{\"content\":[{\"type\":\"tool_use\",\"id\":\"t\",\"name\":\"x\",\"input\":\"s\"}]}') "
                 "value: false. run value: (t chunked: '5') value: false. run value: (t "
                 "events: {' ', ev. ' ', stop}) value: true} printString",
                 "(LLMError LLMError LLMError LLMError LLMError LLMError LLMError 'ok' )");
    check_string("| t run ev | t := OpenAITest new. run := [:reply :streamed | t serving: "
                 "reply do: [:url | [ | c | c := (OpenAI apiKey: 'k' model: 'm') url: "
                 "url; yourself. streamed ifTrue: [c send: 'hi' do: [:p | ]] ifFalse: [c "
                 "send: 'hi']] on: Error do: [:e | e class name]]]. ev := "
                 "'{\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}'. ^{run value: (t "
                 "events: {'{\"choices\":5}'. ev. '[DONE]'}) value: true. run value: (t "
                 "events: {'{\"choices\":[5]}'. ev. '[DONE]'}) value: true. run value: (t "
                 "chunked: '{\"choices\":[{\"message\":\"x\"}]}') value: false. run "
                 "value: (t chunked: "
                 "'{\"choices\":[{\"message\":{\"tool_calls\":[5]}}]}') value: false. run "
                 "value: (t chunked: "
                 "'{\"choices\":[{\"message\":{\"tool_calls\":\"x\"}}]}') value: false. "
                 "run value: (t chunked: "
                 "'{\"choices\":[{\"message\":{\"tool_calls\":[{\"id\":\"a\"}]}}]}') "
                 "value: false. run value: (t chunked: "
                 "'{\"choices\":[{\"message\":{\"tool_calls\":[{\"function\":{\"arguments\":\"{}\"}}]}}]}') "
                 "value: false. run value: (t chunked: "
                 "'{\"choices\":[{\"message\":{\"content\":\"ok\"}}]}') value: false} "
                 "printString",
                 "(LLMError LLMError LLMError LLMError LLMError LLMError LLMError 'ok' )");
    check_string("| t run | t := OllamaTest new. run := [:reply | t serving: reply do: "
                 "[:url | [(Ollama model: 'm') url: url; send: 'hi'] on: Error do: [:e | "
                 "e class name]]]. ^{run value: (t chunked: '{\"message\":5}'). run "
                 "value: (t chunked: '{\"message\":{\"tool_calls\":[5]}}'). run value: (t "
                 "chunked: '{\"message\":{\"tool_calls\":[{}]}}'). run value: (t chunked: "
                 "'{\"message\":{\"tool_calls\":[{\"function\":{\"name\":\"f\",\"arguments\":5}}]}}'). "
                 "run value: (t chunked: "
                 "'{\"message\":{\"tool_calls\":[{\"function\":{\"arguments\":{}}}]}}'). "
                 "run value: (t chunked: '{\"message\":{\"content\":\"ok\"}}')} "
                 "printString",
                 "(LLMError LLMError LLMError LLMError LLMError 'ok' )");

    /*
     *  NET-12.  Six departures from RFC 9110/9112.  The method is kept as
     *  sent (it was upper-cased, so `get' was served as GET) and must be a
     *  token; the version is `HTTP/' digit `.' digit (`HTTP/1.1x' was
     *  served), a minor one unknown is read as 1.1 as RFC 9110 section 2.5
     *  says, and another major one is 505; the request line has one space
     *  between its parts; the target is origin-form, absolute-form, or `*'
     *  for OPTIONS (`%2Fecho' was decoded into /echo, `echo' and
     *  `ftp://other/echo' reached the static files); an expectation is
     *  answered without a body too; a 405 says Allow; and 417 and 505
     *  have their reasons.  Before: (('GET' '/echo' ) ('G(T' '/echo' )
     *  ('GET' '/echo' ) ('GET' '/echo' ) 400 ('GET' '/echo' ) ('GET'
     *  '/echo' ) ('GET' 'echo' ) ('GET' 'ftp://other/echo' ) ('OPTIONS'
     *  '*' ) ('GET' '*' ) ('GET' '/echo' ) ('GET' '/echo' ) nil nil
     *  'Unknown' 'Unknown' ).
     */
    check_string("| crlf run st d | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "run := [:line :more | [ | r | r := HttpRequest fromString: line, crlf, "
                 "  'Host: x', crlf, more, crlf. {r method. r path}] on: HttpError do: [:e | e status]]. "
                 "st := HttpStaticFileHandler on: '/nonexistent-bugs8l'. "
                 "d := RestDispatcher on: RestServer new. "
                 "^{run value: 'get /echo HTTP/1.1' value: ''. "
                 "run value: 'G(T /echo HTTP/1.1' value: ''. "
                 "run value: 'GET /echo HTTP/1.1x' value: ''. "
                 "run value: 'GET /echo HTTP/1.9' value: ''. "
                 "run value: 'GET /echo HTTP/2.0' value: ''. "
                 "run value: 'GET  /echo  HTTP/1.1' value: ''. "
                 "run value: 'GET %2Fecho HTTP/1.1' value: ''. "
                 "run value: 'GET echo HTTP/1.1' value: ''. "
                 "run value: 'GET ftp://other/echo HTTP/1.1' value: ''. "
                 "run value: 'OPTIONS * HTTP/1.1' value: ''. "
                 "run value: 'GET * HTTP/1.1' value: ''. "
                 "run value: 'GET /echo HTTP/1.1' value: 'Expect: foo', crlf. "
                 "run value: 'GET /echo HTTP/1.1' value: 'Expect: 100-continue', crlf. "
                 "(st handle: (HttpRequest fromString: 'DELETE /x HTTP/1.1', crlf, 'Host: x', "
                 "  crlf, crlf)) headerAt: 'Allow'. "
                 "(d handle: (HttpRequest fromString: 'GET /rest HTTP/1.1', crlf, 'Host: x', "
                 "  crlf, crlf)) headerAt: 'Allow'. "
                 "HttpCodec reasonFor: 417. HttpCodec reasonFor: 505} printString",
                 "(('get' '/echo' ) 400 400 ('GET' '/echo' ) 505 400 400 400 400 "
                 "('OPTIONS' '*' ) 400 417 ('GET' '/echo' ) 'GET, HEAD' 'POST' "
                 "'Expectation Failed' 'HTTP Version Not Supported' )");

    /*
     *  NET-9.  A Login that raised anything but a RestError -- the demo's,
     *  binding a `username' that is a JSON array -- left the dispatcher as
     *  an HTTP 500 `internal server error', where every other failed login
     *  is the envelope's `Invalid login.'.  A back end's Login that raises
     *  a plain Error is now that envelope, logged; before, the Error left
     *  handle:.  Then the demo's own Login, through SQLite: a name that is
     *  an array or an object is refused before the lookup, as a password
     *  that is not text is, and costs a verify like a wrong password.
     *  Before: (Error ) and ((nil DbError DbError ) false ).
     */
    {
        const char *dir = st_test_path("bugs8l-net9");
        const char *db  = st_test_path("bugs8l-net9.db");
        char        sub[1024];
        char        expression[2048];
        FILE       *f;

        mkdir(dir, 0755);
        snprintf(sub, sizeof sub, "%s/Login.class.st", dir);
        if ((f = fopen(sub, "w")) != NULL) {
            fputs("Class { #name : 'Login', #superclass : 'Object', #category : 'bugs8l' }\n\n"
                  "{ #category : 'x' }\nLogin class >> login: u password: p outjson: o request: r [\n"
                  "\t^Error new signal: 'parameter 1 would not bind as JSONArray'\n]\n", f);
            fclose(f);
        }
        snprintf(expression, sizeof expression,
                 "| crlf srv d json r | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "srv := RestServer new backendDirectory: '%s'; requireAuthentication: true; yourself. "
                 "d := RestDispatcher on: srv. "
                 "json := '{\"_class\":\"\",\"_method\":\"Login\",\"username\":[\"x\"],\"password\":\"p\"}'. "
                 "r := [ | h | h := d handle: (HttpRequest readFrom: (ReadStream on: "
                 "  'POST /rest HTTP/1.1', crlf, 'Host: x', crlf, 'Content-Type: application/json', crlf, "
                 "  'Content-Length: ', json size printString, crlf, crlf, json) maxBodyBytes: 100000). "
                 "  {h status. (JSONObject fromString: h body) at: '_ErrorMessage'}] "
                 "  on: Error do: [:e | {e class name}]. "
                 "(Smalltalk at: #Login ifAbsent: [nil]) ifNotNil: [:c | TonelSource forget: c. "
                 "  c removeFromSystem]. "
                 "^r printString", dir);
        check_string(expression, "(200 'Invalid login.' )");

        unlink(db);
        snprintf(expression, sizeof expression,
                 "[(DbConnection open: 'DRIVER=SQLITE3;Database=%s;') close. true] "
                 "on: Error do: [:e | false]", db);
        if (evaluate(expression) == ST_TRUE) {
            snprintf(expression, sizeof expression,
                     "| c login req r t0 t1 t2 try | "
                     "c := DbConnection open: 'DRIVER=SQLITE3;Database=%s;'. "
                     "r := OrderedCollection new. "
                     "[c execute: 'create table users (user_id integer, user_name varchar(40), "
                     "user_password varchar(200), user_active char(1))'. "
                     "c execute: 'insert into users values (1, ''ada'', ?, ''Y'')' "
                     "with: {PasswordHash hash: 'secret'}. "
                     "login := (RestServiceLoader on: 'demo/backend') classFor: 'Login'. "
                     "req := (RestRequest server: RestServer new httpRequest: nil injson: nil "
                     "outjson: nil) db: c; yourself. "
                     "try := [:u :p | [login login: u password: p outjson: Dictionary new "
                     "request: req] on: Error do: [:e | e class name]]. "
                     "t0 := Time millisecondClockValue. r add: (try value: 'ada' value: 'wrong'). "
                     "t1 := Time millisecondClockValue. r add: (try value: #('ada') value: 'secret'); "
                     "add: (try value: Dictionary new value: 'secret'). "
                     "t2 := Time millisecondClockValue] "
                     "ensure: [c close. login notNil ifTrue: "
                     "[TonelSource forget: login. login removeFromSystem]]. "
                     "^{r asArray. (t2 - t1) // 2 * 4 >= (t1 - t0)} printString", db);
            check_string(expression, "((nil nil nil ) true )");
        } else
            printf("  skipped NET-9 through SQLite: no SQLITE3 driver\n");
        unlink(db);
    }

    /*
     *  NET-10.  A request was in flight from its first byte, so a stopping
     *  server waited for a client that had sent half a request and
     *  stopped -- for its whole read timeout.  stop now closes a
     *  connection still reading, as it closes an idle one, and waits only
     *  for the requests it found read: a server of the check's own with
     *  one such client and one 500 ms request is stopped 200 ms in, has
     *  none in flight well inside the 3 s it is given, and the request
     *  that was read is still answered.  Before: (1 false 'HTTP/1.1 200
     *  OK' ).
     */
    check_string("| crlf s half busy t0 r buf n | crlf := String with: (Character value: "
                 "13) with: (Character value: 10). buf := String new: 15. s := HttpServer "
                 "new port: 0; bindAddress: '127.0.0.1'; yourself. s at: '/slow' put: [:q "
                 "| (Delay forMilliseconds: 500) wait. HttpResponse text: 'done']. s "
                 "start. [half := Socket connectTo: '127.0.0.1' port: s port. half send: "
                 "'POST /slow HTTP/1.1', crlf, 'Host: x', crlf, 'Content-Le'. busy := "
                 "Socket connectTo: '127.0.0.1' port: s port. busy send: 'GET /slow "
                 "HTTP/1.1', crlf, 'Host: x', crlf, crlf. (Delay forMilliseconds: 200) "
                 "wait. t0 := Time millisecondClockValue. s stop. r := s "
                 "waitForRequestsAtMost: 3000. t0 := Time millisecondClockValue - t0. n "
                 ":= busy receiveInto: buf timeout: 2000] ensure: [s stop. half close. "
                 "busy close]. ^{r. t0 < 2500. n isNil ifTrue: [nil] ifFalse: [buf "
                 "copyFrom: 1 to: n]} printString",
                 "(0 true 'HTTP/1.1 200 OK' )");

    /*
     *  NET-13.  A directory asked for without its slash was answered 200
     *  with its index.html, so the page's relative links resolved one
     *  level too high; a file asked for with a slash after it was served
     *  as the file.  Now the first is 301 to the path with its slash, the
     *  query kept (an absolute-form target redirected by its path, and
     *  `//sub' to /sub/, not to the host sub), and the second is 404.
     *  Before: nine times (200 nil ).
     */
    {
        const char *root = st_test_path("bugs8l-net13");
        char        path[1024];
        char        expression[2048];
        FILE       *f;

        mkdir(root, 0755);
        snprintf(path, sizeof path, "%s/sub", root);
        mkdir(path, 0755);
        snprintf(path, sizeof path, "%s/sub/index.html", root);
        if ((f = fopen(path, "w")) != NULL) {
            fputs("<p>sub</p>", f);
            fclose(f);
        }
        snprintf(path, sizeof path, "%s/hello.txt", root);
        if ((f = fopen(path, "w")) != NULL) {
            fputs("hello world", f);
            fclose(f);
        }
        snprintf(expression, sizeof expression,
                 "| h crlf run | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "h := HttpStaticFileHandler on: '%s'. "
                 "run := [:t | | r | r := h handle: (HttpRequest fromString: 'GET ', t, "
                 "  ' HTTP/1.1', crlf, 'Host: x', crlf, crlf). {r status. r headerAt: 'Location'}]. "
                 "^{run value: '/sub'. run value: '/sub?a=1'. run value: '/sub/'. "
                 "run value: '/hello.txt'. run value: '/hello.txt/'. run value: '/hello.txt///'. "
                 "run value: 'http://x/sub?b=2'. run value: '//sub'. "
                 "run value: 'http://x//sub'} printString", root);
        check_string(expression,
                     "((301 '/sub/' ) (301 '/sub/?a=1' ) (200 nil ) (200 nil ) "
                     "(404 nil ) (404 nil ) (301 '/sub/?b=2' ) (301 '/sub/' ) "
                     "(301 '/sub/' ) )");
    }

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs08, group B's mediums: the scheduler and the concurrency classes.
 *  Image-side, in-process doIts, one worker.
 */
static void
test_bugs8s_sched(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  SCHED-4.  A process waiting for a Mutex and sent a Warning it
     *  resumes was put back into the wait in a frame spliced on top of
     *  Mutex>>waitFor:.  Released to it by the holder, it was made ready
     *  with that frame on top, and a terminate before it ran found
     *  neither the lock recorded nor the top context that says it was
     *  handed over: the Mutex was left `free' with its semaphore at 0,
     *  and no critical: entered it again.  Now the frame of waitFor: is
     *  set back onto its send of wait, so the process waits again in
     *  waitFor: and the terminate lets it finish the section it holds.
     *  Before: ((warned ) false false ).  The second is the same through
     *  Semaphore>>waitAndMark:, which Delay's snapshot hooks take
     *  AccessProtect by, outside any critical: section: the cell went
     *  unmarked and the ensure: gave nothing back.  Before: false.
     */
    check_string("| m gate holder v log ok | m := Mutex new. gate := Semaphore new. "
                 "log := OrderedCollection new. ok := false. "
                 "holder := [m critical: [gate wait]] forkAt: Processor activePriority + 1. "
                 "v := [[m critical: [log add: #vInside]] on: Warning do: [:e | "
                 "log add: #warned. e resume: nil]] fork. "
                 "(Delay forMilliseconds: 20) wait. v signalException: Warning new. "
                 "(Delay forMilliseconds: 20) wait. gate signal. v terminate. "
                 "[m critical: [ok := true]] forkAt: Processor activePriority + 1. "
                 "(Delay forMilliseconds: 50) wait. "
                 "^{log asArray. m isHeld. ok} printString",
                 "((warned vInside ) false true )");
    check_string("| s gate holder v cell ok | s := Semaphore forMutualExclusion. "
                 "gate := Semaphore new. cell := Array new: 1. ok := false. "
                 "holder := [s critical: [gate wait]] forkAt: Processor activePriority + 1. "
                 "v := [[[s waitAndMark: cell] on: Warning do: [:e | e resume: nil]. "
                 "Semaphore new wait] ensure: [(cell at: 1) == true ifTrue: [s signal]]] fork. "
                 "(Delay forMilliseconds: 20) wait. v signalException: Warning new. "
                 "(Delay forMilliseconds: 20) wait. gate signal. v terminate. "
                 "[s critical: [ok := true]] forkAt: Processor activePriority + 1. "
                 "(Delay forMilliseconds: 50) wait. ^ok printString",
                 "true");

    /*
     *  KERNB-8.  An exception put off to the end of a critical: section
     *  was dropped whenever another exception's unwind left the section,
     *  wherever that one's handler was: a timeout handled outermost, round
     *  work that catches its own ZeroDivide, was lost, and the work ran on
     *  -- signalException: returning as though it had delivered.  Now one
     *  whose handler is outside the unwind's is raised there.  Sent from a
     *  process of its own, above this one, for it to come while the victim
     *  is running in the section; the grace so long that no run gives the
     *  section up.  Before: (in mid zd after ranOn ).  The second is one
     *  that is still dropped -- its own handler is inside the one that
     *  unwinds -- and so was before.
     */
    check_string("| m log p | DeferredStop graceMilliseconds: 10000. ^["
                 "m := Mutex new. log := OrderedCollection new. "
                 "p := [[[m critical: [log add: #in. Processor yield. log add: #mid. 1/0]] "
                 "on: ZeroDivide do: [:e | log add: #zd. e return: nil]. "
                 "log add: #after. Processor yield. log add: #ranOn] "
                 "on: Error do: [:e | log add: e messageText]] fork. "
                 "Processor yield. [p signalException: (Error new messageText: #timeout)] "
                 "forkAt: Processor activePriority + 1. "
                 "Processor yield. Processor yield. (Delay forMilliseconds: 20) wait. "
                 "log asArray printString] "
                 "ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in mid zd timeout )");
    check_string("| m log p | DeferredStop graceMilliseconds: 10000. ^["
                 "m := Mutex new. log := OrderedCollection new. "
                 "p := [[[[m critical: [log add: #in. Processor yield. log add: #mid. 1/0]] "
                 "on: NotFound do: [:e | log add: #inner]] "
                 "on: ZeroDivide do: [:e | log add: #zd. e return: nil]. "
                 "log add: #after] on: Error do: [:e | log add: e messageText]] fork. "
                 "Processor yield. [p signalException: (NotFound new messageText: #timeout)] "
                 "forkAt: Processor activePriority + 1. "
                 "Processor yield. Processor yield. (Delay forMilliseconds: 20) wait. "
                 "log asArray printString] "
                 "ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in mid zd after )");

    /*
     *  KERNB-5 (and SCHED-7, the same fault).  A waiter Monitor>>signal
     *  chose still has to take the monitor back, and queued for it for as
     *  long as the signaller stayed in its critical:.  Terminated there,
     *  or let finish to the stable point after it, it was unwound with
     *  nothing to pass on the one wakeup the signal gave out: the other
     *  waiter slept on with the condition true.  A timed waiter its timer
     *  woke, terminated there, left its Semaphore on the list for the
     *  next signal to be spent on.  Now the wait's curtailing covers the
     *  re-acquire and the stable point after it.  The first is
     *  terminated queueing for the monitor, the second handed it and not
     *  yet run, the third the timed one; the fourth is handed it and
     *  given up -- a loop of its own priority, queued ahead of it, keeps
     *  it from running through a grace of a millisecond -- so that the
     *  terminator, which does not hold the monitor, unwinds a waiter that
     *  does.  The loop runs until the terminate has returned, which is
     *  that millisecond and the unwinding, and no longer: spinning for a
     *  fixed 100 ms spent the doIt's 20M bytecodes on a fast machine, and
     *  the doIt that did not finish answered into the checks after it.
     *  Main's 20 ms is only a backstop.  Before, each: (() 1 true ).
     */
    check_string("| m count log a b | m := Monitor new. count := 0. "
                 "log := OrderedCollection new. "
                 "a := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #aTook]] fork. "
                 "b := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #bTook]] fork. (Delay forMilliseconds: 20) wait. "
                 "m critical: [count := count + 1. m signal. "
                 "(Delay forMilliseconds: 10) wait. a terminate]. "
                 "(Delay forMilliseconds: 50) wait. "
                 "^{log asArray. count. m hasWaiters} printString",
                 "((bTook ) 0 false )");
    check_string("| m count log a b | m := Monitor new. count := 0. "
                 "log := OrderedCollection new. "
                 "a := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #aTook]] fork. "
                 "b := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #bTook]] fork. (Delay forMilliseconds: 20) wait. "
                 "m critical: [count := count + 1. m signal. "
                 "(Delay forMilliseconds: 10) wait]. a terminate. "
                 "(Delay forMilliseconds: 50) wait. "
                 "^{log asArray. count. m hasWaiters} printString",
                 "((bTook ) 0 false )");
    check_string("| m count log w b | m := Monitor new. count := 0. "
                 "log := OrderedCollection new. "
                 "w := [m critical: [m waitUntil: [count > 0] within: 30]] fork. "
                 "(Delay forMilliseconds: 10) wait. "
                 "b := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #bTook]] fork. (Delay forMilliseconds: 5) wait. "
                 "m critical: [(Delay forMilliseconds: 80) wait. w terminate]. "
                 "m critical: [count := count + 1. m signal]. "
                 "(Delay forMilliseconds: 50) wait. "
                 "^{log asArray. count. m hasWaiters} printString",
                 "((bTook ) 0 false )");
    check_string("| m count log a b stop low | DeferredStop graceMilliseconds: 1. ^["
                 "m := Monitor new. count := 0. log := OrderedCollection new. "
                 "stop := false. low := Processor activePriority - 1. "
                 "a := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #aTook]] forkAt: low. "
                 "b := [m critical: [m waitUntil: [count > 0]. count := count - 1. "
                 "log add: #bTook]] forkAt: low. (Delay forMilliseconds: 20) wait. "
                 "m critical: [count := count + 1. m signal. "
                 "(Delay forMilliseconds: 10) wait. "
                 "[[stop] whileFalse: []] forkAt: low]. "
                 "[a terminate. stop := true] forkAt: Processor activePriority + 2. "
                 "(Delay forMilliseconds: 20) wait. stop := true. "
                 "(Delay forMilliseconds: 50) wait. "
                 "{log asArray. count. m hasWaiters} printString] "
                 "ensure: [DeferredStop graceMilliseconds: nil]",
                 "((bTook ) 0 false )");

    /*
     *  KERNB-16.  MessageTally kept the spy's process, rate, block and
     *  timer in four class variables, so two spies at once shared them:
     *  the first spy's ensure: terminated the timer it found there, the
     *  second's, and its own sampled for the life of the image -- after
     *  either spy's close, a `suspendedContext' not understood by nil
     *  sixty times a second.  On workers the first also ran and answered
     *  the second's block.  Now each spy's state is its own (MessageSpy).
     *  Two overlapping spies: each answers its own block, with nothing
     *  raised on the way (an error's text would stand in its place), and
     *  no timer of theirs is left running once both have returned -- the
     *  third number counts processes at the timer's priority that were
     *  not there before, and ends any it finds.  Before: (1 2 1 ).
     */
    check_string("| s r1 r2 old new | "
                 "old := Process allInstances select: [:p | p suspendedContext notNil]. "
                 "s := Semaphore new. "
                 "[r1 := [MessageTally spyOn: [(Delay forMilliseconds: 60) wait. 1]] "
                 "on: Error do: [:e | e messageText]. "
                 "s signal] fork. (Delay forMilliseconds: 20) wait. "
                 "[r2 := [MessageTally spyOn: [(Delay forMilliseconds: 60) wait. 2]] "
                 "on: Error do: [:e | e messageText]. "
                 "s signal] fork. s wait. s wait. (Delay forMilliseconds: 40) wait. "
                 "new := Process allInstances select: [:p | p suspendedContext notNil "
                 "and: [(old identityIncludes: p) not "
                 "and: [p priority = Processor userInterruptPriority]]]. "
                 "new do: [:p | p terminate]. "
                 "^{r1. r2. new size} printString",
                 "(1 2 0 )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round 6, NET.  Image-side, in-process doIts: an HttpServer of
 *  the check's own on 127.0.0.1 and a port the system picks; no outside
 *  host.
 */
static void
test_bugs7f_net(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  NET-14.  HttpClientResponse>>json read the body variable rather
     *  than sending body, and the body is read lazily: in get:do: the
     *  block runs with it still on the wire, so `reply json' handed nil
     *  to the parser and raised, while the plain get: (which reads the
     *  body before answering) and `reply body. reply json' worked.
     *  Before: ('{"a":[1]}' 'JSONError ...' '{"a":[1]}' ).
     */
    check_string("| s url | s := HttpServer new port: 0; bindAddress: '127.0.0.1'; yourself. "
                 "s at: '/x' put: [:q | HttpResponse json: '{\"a\":[1]}']. "
                 "s start. url := 'http://127.0.0.1:', s port printString, '/x'. "
                 "^[{(HttpClient get: url) json printString. "
                 "[HttpClient new get: url do: [:p | p json printString]] "
                 "on: Error do: [:e | e class name]. "
                 "[HttpClient new post: url body: '' contentType: 'text/plain' "
                 "do: [:p | p status printString, (p json at: 'a') printString]] "
                 "on: Error do: [:e | e class name]} printString] ensure: [s stop]",
                 "('{\"a\":[1]}' '{\"a\":[1]}' '200[1]' )");

    /*
     *  NET-12.  Four of RFC 7230's MUSTs the parser skipped.  An HTTP/1.1
     *  request with no Host, and one with two, were served (the second
     *  Host winning, which allowsOrigin: compares against); now 400, and
     *  HTTP/1.0 without a Host is still read.  An absolute-form target
     *  was taken whole as the path; now its path and query are read and
     *  its authority is the Host.  A repeated header was last-wins, so
     *  `Connection: close' then `keep-alive' kept the connection; now
     *  the lines are one list and close wins.  Before: ('/x' '/x' '/x'
     *  '/x' 'http:///x' 'http://u@a/x' 'HTTP://a'
     *  'http://Example.com:8001/rest' 'a=1' 'other' 'hi' true true
     *  ('cookie'->'b=2' 'host'->'a' 'x-a'->'2' ) ).
     */
    check_string("| crlf run req | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "run := [:lines | [(HttpRequest fromString: (lines inject: '' into: "
                 "[:a :l | a, l, crlf]), crlf) path] on: HttpError do: [:e | e status]]. "
                 "req := HttpRequest fromString: 'POST http://Example.com:8001/rest?a=1 HTTP/1.1', crlf, "
                 "'Host: other', crlf, 'Content-Length: 2', crlf, crlf, 'hi'. "
                 "^{run value: #('GET /x HTTP/1.1'). "
                 "run value: #('GET /x HTTP/1.1' 'Host: a' 'Host: b'). "
                 "run value: #('GET /x HTTP/1.0'). "
                 "run value: #('GET /x HTTP/1.1' 'Host: '). "
                 "run value: #('GET http:///x HTTP/1.1' 'Host: a'). "
                 "run value: #('GET http://u@a/x HTTP/1.1' 'Host: a'). "
                 "run value: #('GET HTTP://a HTTP/1.1' 'Host: a'). "
                 "req path. req queryString. (req headerAt: 'host'). req body. "
                 "(HttpRequest fromString: 'GET / HTTP/1.1', crlf, 'Host: a', crlf, "
                 "'Connection: close', crlf, 'Connection: keep-alive', crlf, crlf) isKeepAlive. "
                 "(HttpRequest fromString: 'GET / HTTP/1.0', crlf, "
                 "'Connection: keep-alive, close', crlf, crlf) isKeepAlive. "
                 "(HttpRequest fromString: 'GET / HTTP/1.1', crlf, 'Host: a', crlf, "
                 "'X-A: 1', crlf, 'x-a: 2', crlf, 'Cookie: a=1', crlf, 'Cookie: b=2', crlf, crlf) "
                 "headers associations asSortedCollection asArray} printString",
                 "(400 400 '/x' '/x' 400 400 '/' '/rest' 'a=1' 'Example.com:8001' 'hi' "
                 "false false ('cookie'->'a=1; b=2' 'host'->'a' 'x-a'->'1, 2' ) )");
    /*
     *  NET-12, the reply.  A 204 -- every preflight's status -- carried
     *  `Content-Length: 0', which RFC 7230 section 3.3.2 forbids with a
     *  1xx or a 204; a 304 written with a body would have put that body
     *  where the next response begins.  Now neither the header nor a body
     *  is written for 1xx, 204 and 304; a 200 is as it was.  Before:
     *  (true true true true ).
     */
    check_string("| text | "
                 "text := [:r | | w | w := WriteStream on: (String new: 200). "
                 "r writeOn: w keepAlive: true. w contents]. "
                 "^{(text value: (HttpResponse status: 204)) includesSubstring: 'Content-Length'. "
                 "(text value: ((HttpResponse status: 304) body: 'xyz'; yourself)) includesSubstring: 'Content-Length'. "
                 "(text value: ((HttpResponse status: 304) body: 'xyz'; yourself)) endsWith: 'xyz'. "
                 "(text value: (HttpResponse text: 'xyz')) includesSubstring: 'Content-Length: 3'} printString",
                 "(false false false true )");
    /*
     *  NET-12 through a socket: an absolute-form POST reaches its
     *  handler (before: 404), a preflight's 204 has no Content-Length,
     *  and a request that says close on one Connection line and
     *  keep-alive on the next is answered and closed.  Before:
     *  ('HTTP/1.1 404 Not Found' false 'HTTP/1.1 204 No Content' true
     *  'HTTP/1.1 200 OK' 'open' ) -- the connection stayed open and the
     *  read timed out.
     */
    check_string("| s c crlf buf n read first r got | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "s := HttpServer new port: 0; bindAddress: '127.0.0.1'; yourself. "
                 "s at: '/rest' put: [:q | HttpResponse text: 'got ', q body]. "
                 "s start. r := OrderedCollection new. buf := String new: 4096. "
                 "read := [:sock | | all | all := ''. "
                 "[(n := sock receiveInto: buf timeout: 2000) notNil and: [n > 0]] whileTrue: "
                 "[all := all, (buf copyFrom: 1 to: n)]. "
                 "{all. n isNil ifTrue: ['open'] ifFalse: ['closed']}]. "
                 "first := [:t | t copyFrom: 1 to: (t indexOf: (Character value: 13)) - 1]. "
                 "[c := Socket connectTo: '127.0.0.1' port: s port. "
                 "c send: 'POST http://127.0.0.1:', s port printString, '/rest HTTP/1.1', crlf, "
                 "'Host: 127.0.0.1', crlf, 'Content-Length: 2', crlf, 'Connection: close', crlf, crlf, 'hi'. "
                 "got := (read value: c) first. c close. "
                 "r add: (first value: got); add: (got endsWith: 'got hi'). "
                 "c := Socket connectTo: '127.0.0.1' port: s port. "
                 "c send: 'OPTIONS /rest HTTP/1.1', crlf, 'Host: 127.0.0.1:', s port printString, crlf, "
                 "'Origin: http://127.0.0.1:8000', crlf, 'Access-Control-Request-Method: POST', crlf, "
                 "'Connection: close', crlf, crlf. "
                 "got := (read value: c) first. c close. "
                 "r add: (first value: got); add: (got includesSubstring: 'Content-Length'). "
                 "c := Socket connectTo: '127.0.0.1' port: s port. "
                 "c send: 'GET /rest HTTP/1.1', crlf, 'Host: 127.0.0.1', crlf, "
                 "'Connection: close', crlf, 'Connection: keep-alive', crlf, crlf. "
                 "got := read value: c. c close. "
                 "r add: (first value: got first); add: got last] ensure: [s stop]. "
                 "^r asArray printString",
                 "('HTTP/1.1 200 OK' true 'HTTP/1.1 204 No Content' false "
                 "'HTTP/1.1 200 OK' 'closed' )");

    /*
     *  NET-13.  stop closed the listener and nothing else: a kept-alive
     *  connection idle at the stop stayed open for its fifteen seconds,
     *  and a request on it was read and answered by the stopped server --
     *  `hello running=false' -- for as long as the client kept it busy.
     *  Now stop closes every idle connection at once (the client's read
     *  sees the close, not a two-second timeout), and a connection in the
     *  middle of a request is not closed: it answers with Connection:
     *  close and then ends -- which it did not either, since whether to
     *  keep it was decided before the handler ran and the stop came
     *  during it.  Before: ('hello running=true' 'open' 'hello
     *  running=false' 0 ) and (true false 'open' ).
     */
    check_string("| s c crlf buf n read r get | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "s := HttpServer new port: 0; bindAddress: '127.0.0.1'; yourself. "
                 "s at: '/x' put: [:q | HttpResponse text: 'hello running=', s isRunning printString]. "
                 "s start. r := OrderedCollection new. buf := String new: 4096. "
                 "get := 'GET /x HTTP/1.1', crlf, 'Host: x', crlf, crlf. "
                 "read := [:sock :want | | all | all := ''. "
                 "[(all includesSubstring: want) not and: "
                 "[(n := sock receiveInto: buf timeout: 2000) notNil and: [n > 0]]] whileTrue: "
                 "[all := all, (buf copyFrom: 1 to: n)]. "
                 "n := all size. [n > 0 and: [(all at: n) ~= (Character value: 10)]] "
                 "whileTrue: [n := n - 1]. all copyFrom: n + 1 to: all size]. "
                 "[c := Socket connectTo: '127.0.0.1' port: s port. "
                 "c send: get. r add: (read value: c value: 'running='). "
                 "s stop. "
                 "n := [c receiveInto: buf timeout: 2000] on: NetError do: [:e | 0]. "
                 "r add: (n isNil ifTrue: ['open'] ifFalse: [n = 0 ifTrue: ['closed'] ifFalse: ['data']]). "
                 "r add: ([c send: get. read value: c value: 'running='] on: NetError do: [:e | '']). "
                 "c close. (Delay forMilliseconds: 100) wait. "
                 "r add: s connectionCount] ensure: [s stop]. "
                 "^r asArray printString",
                 "('hello running=true' 'closed' '' 0 )");
    check_string("| s c crlf buf n all r | "
                 "crlf := String with: (Character value: 13) with: (Character value: 10). "
                 "s := HttpServer new port: 0; bindAddress: '127.0.0.1'; yourself. "
                 "s at: '/slow' put: [:q | (Delay forMilliseconds: 600) wait. HttpResponse text: 'done']. "
                 "s start. r := OrderedCollection new. buf := String new: 4096. "
                 "[c := Socket connectTo: '127.0.0.1' port: s port. "
                 "c send: 'GET /slow HTTP/1.1', crlf, 'Host: x', crlf, crlf. "
                 "(Delay forMilliseconds: 200) wait. s stop. all := ''. "
                 "[(n := c receiveInto: buf timeout: 3000) notNil and: [n > 0]] whileTrue: "
                 "[all := all, (buf copyFrom: 1 to: n)]. "
                 "r add: (all endsWith: 'done'); add: (all includesSubstring: 'Connection: close'); "
                 "add: (n isNil ifTrue: ['open'] ifFalse: ['closed']). c close] ensure: [s stop]. "
                 "^r asArray printString",
                 "(true true 'closed' )");

    /*
     *  NET-11.  The streamed-answer readers took every `data:' line as
     *  one whole JSON document and LF as the only line end.  In the
     *  server-sent-events format an event runs to a blank line, its data
     *  is its data lines joined by LF, and a line ends at CR LF, LF or a
     *  lone CR.  So an event whose JSON came on two data lines was an
     *  LLMError, `not JSON', and a stream ended by lone CRs was one long
     *  line with no data in it -- an LLMError that the stream ended early.
     *  Each case is a body of its own, served by LLMTestCase's listener.
     *  The first check: Anthropic with an event on two data lines, OpenAI
     *  with one, OpenAI with lone CRs.  Before: (LLMError LLMError
     *  LLMError ).  The second (split for the 63-literal limit): Anthropic
     *  with CR LF, an `event:' line, a comment and an `id:', and the CR
     *  and the LF of one line end in different chunks; and an event the
     *  body ends in before its blank line, which is not an event -- its
     *  [DONE] did not come.  Before: ('''Hello''' '''Hel''' ).
     */
    check_string("| a o run lf cr ev oe | "
                 "a := AnthropicTest new. o := OpenAITest new. "
                 "lf := String with: (Character value: 10). cr := String with: (Character value: 13). "
                 "run := [:t :llm :reply | t serving: reply do: [:url | [(llm url: url; "
                 "send: 'hi' do: [:p | ]) printString] on: LLMError do: [:e | e class name]]]. "
                 "ev := [:x | '{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\","
                 "\"text\":\"', x, '\"}}']. "
                 "oe := [:x | '{\"choices\":[{\"delta\":{\"content\":\"', x, '\"}}]}']. "
                 "^{run value: a value: (Anthropic apiKey: 'k' model: 'm') value: (a chunked: "
                 "'data: {\"type\":\"content_block_delta\",', lf, "
                 "'data: \"delta\":{\"type\":\"text_delta\",\"text\":\"Hel\"}}', lf, lf, "
                 "'data: ', (ev value: 'lo'), lf, lf, 'data: {\"type\":\"message_stop\"}', lf, lf). "
                 "run value: o value: (OpenAI apiKey: 'k' model: 'm') value: (o chunked: "
                 "'data: {\"choices\":[{\"delta\":', lf, 'data: {\"content\":\"Hel\"}}]}', lf, lf, "
                 "'data: [DONE]', lf, lf). "
                 "run value: o value: (OpenAI apiKey: 'k' model: 'm') value: (o chunked: "
                 "'data: ', (oe value: 'Hel'), cr, cr, 'data: ', (oe value: 'lo'), cr, cr, "
                 "'data: [DONE]', cr, cr)} printString",
                 "('''Hello''' '''Hel''' '''Hello''' )");
    check_string("| a o run lf cr crlf ev oe split b4a b4 | "
                 "a := AnthropicTest new. o := OpenAITest new. "
                 "lf := String with: (Character value: 10). cr := String with: (Character value: 13). "
                 "crlf := cr, lf. "
                 "run := [:t :llm :reply | t serving: reply do: [:url | [(llm url: url; "
                 "send: 'hi' do: [:p | ]) printString] on: LLMError do: [:e | e class name]]]. "
                 "ev := [:x | '{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\","
                 "\"text\":\"', x, '\"}}']. "
                 "oe := [:x | '{\"choices\":[{\"delta\":{\"content\":\"', x, '\"}}]}']. "
                 "split := [:body :at | 'HTTP/1.1 200 OK', crlf, 'Transfer-Encoding: chunked', crlf, crlf, "
                 "(a hex: at), crlf, (body copyFrom: 1 to: at), crlf, "
                 "(a hex: body size - at), crlf, (body copyFrom: at + 1 to: body size), crlf, "
                 "'0', crlf, crlf]. "
                 "b4a := 'event: content_block_delta', crlf, ': a comment', crlf, 'id: 7', crlf, "
                 "'data: ', (ev value: 'Hel'), crlf, crlf, 'data: ', (ev value: 'lo'), cr. "
                 "b4 := b4a, lf, crlf, 'data: {\"type\":\"message_stop\"}', crlf, crlf. "
                 "^{run value: a value: (Anthropic apiKey: 'k' model: 'm') value: (split value: b4 "
                 "value: b4a size). "
                 "run value: o value: (OpenAI apiKey: 'k' model: 'm') value: (o chunked: "
                 "'data: ', (oe value: 'Hel'), lf, lf, 'data: [DONE]', lf)} printString",
                 "('''Hello''' LLMError )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 6: the GUI group's low findings and the Debugger items
 *  found while fixing GUI-5 and GUI-6.
 */
static void
test_bugs7f_gui(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  GUI-7.  Form>>rotateBy: computed angle \\ 4 and then tested angle,
     *  so every angle but 0, 1 and 2 turned the form a quarter
     *  counter-clockwise: a full turn (4) answered a quarter turn back, 5
     *  was not 1 and 6 was not 2.  Both shapes, wide and tall, since the
     *  method lays its squares out differently for each; and one pixel to
     *  show that 5 turns clockwise -- a black pixel one in from the top
     *  left (3@1) lands one in from the top right.  Before: (false true
     *  false false true false false 0) for each.
     */
    check_string("| f g same r | f := Form extent: 64@40. "
                 "f black: (0@0 extent: 10@5). "
                 "g := Form extent: 20@70. g black: (3@1 extent: 4@9). "
                 "same := [:a :b | a extent = b extent and: [a bits = b bits]]. "
                 "r := OrderedCollection new. "
                 "{f. g} do: [:h | "
                 "r add: (same value: (h rotateBy: 4) value: h); "
                 "add: (same value: (h rotateBy: 4) value: (h rotateBy: 3)); "
                 "add: (same value: (h rotateBy: 5) value: (h rotateBy: 1)); "
                 "add: (same value: (h rotateBy: 6) value: (h rotateBy: 2)); "
                 "add: (same value: (h rotateBy: -1) value: (h rotateBy: 3)); "
                 "add: (same value: (h rotateBy: -3) value: (h rotateBy: 1)); "
                 "add: (same value: (h rotateBy: 8) value: h); "
                 "add: ((h rotateBy: 5) valueAt: (h height - 2)@3)]. "
                 "^r asArray printString",
                 "(true false true true true true true 1 "
                 "true false true true true true true 1 )");

    /*
     *  X-27, restart.  A method's frame started again kept whatever its
     *  first run had left in its temporaries, so a method that tests one
     *  for nil saw the first run's value: the Debugger's restart
     *  (MethodContext>>restart) and an exception's retry (primitive 251,
     *  through restartAndJump) both.  Before: ((fresh 42 ) (nil seen
     *  seen )).
     */
    check_string("| log p r | "
                 "Object compile: 'zzB7fNil: log | t | t isNil ifTrue: "
                 "[log add: #fresh] ifFalse: [log add: t]. t := 42. "
                 "Processor activeProcess suspend' classified: #probe. "
                 "Object compile: 'zzB7fRestart: log | t | log add: t. "
                 "t := #seen. log size < 3 ifTrue: [self zzB7fJump: thisContext]. "
                 "^log' classified: #probe. "
                 "Object compile: 'zzB7fJump: ctx ctx restartAndJump' "
                 "classified: #probe. "
                 "^[log := OrderedCollection new. "
                 "p := [nil zzB7fNil: log] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. p suspendedContext restart. "
                 "p resume. (Delay forMilliseconds: 30) wait. "
                 "r := Array with: log asArray "
                 "with: (nil zzB7fRestart: OrderedCollection new) asArray. "
                 "r printString] "
                 "ensure: [p terminate. #(zzB7fNil: zzB7fRestart: zzB7fJump:) "
                 "do: [:s | Object removeSelector: s]]",
                 "((fresh fresh ) (nil nil nil ) )");

    /*
     *  X-27, names.  The context inspector, and a doIt in the Debugger's
     *  code pane, named a frame's slots by the image's own Encoder, which
     *  lays every block's names into the home method's frame: a block's
     *  frame was listed with the method's temporaries, and a method's
     *  frame showed the vector holding what it shares with its blocks
     *  under the first name declared.  Now the C compiler's description
     *  of each frame: the inner block, the outer block and the method,
     *  the inspector's list and one value from it, then four doIts that
     *  read and write variables through the vectors.  Before: each frame
     *  ('log' 'a' 'b' 'c' 'x' 'z' ), the inspector's w nil, and every
     *  doIt failing or naming an undeclared variable -- the vector (9 5 )
     *  was not written.
     */
    check_string("| log p ctxs r insp ev | "
                 "Object compile: 'zzB7fNames: log | a b c | a := 0. c := 5. "
                 "#(1 2) do: [:x | | t u | t := x + c. u := t. a := a + t. "
                 "[:z | | w | w := z + u. a := w. log add: thisContext. "
                 "Processor activeProcess suspend] value: 3. log add: u]. "
                 "true ifTrue: [| k | k := 1. b := k]. "
                 "false ifFalse: [| k | k := 2. b := a + k]. ^b' "
                 "classified: #probe. "
                 "^[log := OrderedCollection new. "
                 "p := [nil zzB7fNames: log] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. "
                 "ctxs := Array with: log first with: log first sender "
                 "with: log first sender sender sender. "
                 "r := OrderedCollection new. "
                 "ctxs do: [:c | r add: c tempNames asArray]. "
                 "insp := ContextInspector new inspect: ctxs first. "
                 "r add: insp fieldList asArray. insp field: 'w'. "
                 "r add: insp fieldValue. "
                 "ev := [:s :c | Compiler new evaluate: s in: c to: c receiver "
                 "notifying: nil ifFail: [#fail]]. "
                 "r add: (ev value: 'a + c' value: (ctxs at: 3)); "
                 "add: (ev value: 'c := 7. x + t + u + c' value: (ctxs at: 2)); "
                 "add: ((ctxs at: 3) tempAt: 2); "
                 "add: (ev value: 'z + w + u + a' value: (ctxs at: 1)). "
                 "r asArray printString] "
                 "ensure: [p terminate. Object removeSelector: #zzB7fNames:]",
                 "(('z' '[u]' '[a c]' 'log' 'w' ) ('x' '[a c]' 'log' '[u]' 't' ) "
                 "('log' '[a c]' 'b' 'k' 'k(2)' ) ('z' '[u]' '[a c]' 'log' 'w' ) "
                 "9 14 20 (9 7 ) 27 )");

    /*
     *  And when the method's source no longer compiles to the bytes the
     *  frame runs -- here one byte of the running method changed, push 1
     *  to push 2 -- the names are 1983's, as before, rather than a
     *  layout that may not be this frame's.
     */
    check_string("| p m i r | "
                 "Object compile: 'zzB7fOther | q | q := 1. "
                 "#(5) do: [:x | q := q + x]. Processor activeProcess suspend. "
                 "^q' classified: #probe. "
                 "^[r := OrderedCollection new. "
                 "p := [nil zzB7fOther] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. "
                 "r add: p suspendedContext tempNames asArray. "
                 "m := Object compiledMethodAt: #zzB7fOther. "
                 "i := (m initialPC to: m endPC) detect: [:j | (m at: j) = 118]. "
                 "m at: i put: 119. "
                 "r add: p suspendedContext tempNames asArray. "
                 "r asArray printString] "
                 "ensure: [p terminate. Object removeSelector: #zzB7fOther]",
                 "(('[q]' ) ('q' 'x' ) )");

    /*
     *  X-26, the selection.  The Debugger selects the message a frame is
     *  at from a map of pcs to source ranges, and 1983's map came from
     *  the image's own compiler, which lays a block out as a blockCopy:
     *  send: past the first block every pc meant something else in the
     *  method that runs.  Now the C compiler's map (primitive 228's
     *  eighth element).  A block's frame and its method's frame, each
     *  waiting on a send; then a block inside a block, the outer block's
     *  frame, the inner one interrupted (its next send, not one in some
     *  other block's body) and the method's frame interrupted after its
     *  last send.  Before: ('+ e' 'suspend' 'activeProcess' 'value: 10'
     *  'suspend' 'do: [...]').
     */
    check_string("| hl run home | "
                 "Object compile: 'zzB7fPc: log | a | "
                 "a := #(1 2 3) collect: [:x | x + 1]. a do: [:y | log add: y]. "
                 "^log inject: 0 into: [:s :e | s + e. "
                 "Processor activeProcess suspend. s + e]' classified: #probe. "
                 "Object compile: 'zzB7fPc2: log | a | "
                 "a := OrderedCollection new add: 3; add: 4; yourself. "
                 "#(1 2) do: [:i | [:j | log add: i + j. "
                 "Processor activeProcess suspend. log add: j] value: 10]. ^a' "
                 "classified: #probe. "
                 "hl := [:p :c :int | | d r | "
                 "d := Debugger new process: p context: c interrupted: int. "
                 "d openInspectors. d context: c. r := d pcRange. "
                 "d text string copyFrom: r first to: r last]. "
                 "home := [:c | | m | m := c. "
                 "[m closure notNil or: [m method ~~ c method]] "
                 "whileTrue: [m := m sender]. m]. "
                 "run := [:sel :picks | | p out | "
                 "p := [nil perform: sel with: OrderedCollection new] newProcess. "
                 "p resume. (Delay forMilliseconds: 30) wait. "
                 "out := picks collect: [:pick | hl value: p "
                 "value: (pick first value: p suspendedContext) value: pick last]. "
                 "p terminate. out]. "
                 "^[((run value: #zzB7fPc: value: (Array "
                 "with: (Array with: [:c | c] with: false) "
                 "with: (Array with: home with: false))) , "
                 "(run value: #zzB7fPc2: value: (Array "
                 "with: (Array with: [:c | c] with: false) "
                 "with: (Array with: [:c | c sender] with: false) "
                 "with: (Array with: [:c | c] with: true) "
                 "with: (Array with: home with: true)))) printString] "
                 "ensure: [#(zzB7fPc: zzB7fPc2:) do: [:s | "
                 "Object removeSelector: s]]",
                 "('suspend' 'inject: 0 into: [:s :e | s + e. "
                 "Processor activeProcess suspend. s + e]' "
                 "'suspend' 'value: 10' 'add: j' '^a' )");

    /*
     *  X-26, the simulator.  An exception's retry and retryUsing: are
     *  primitive 251, which run for real refused the simulated frame:
     *  `a primitive has failed'.  A block inside a block answered the
     *  outer block's frame for its home.  runSimulated: stood on its
     *  caller's frame, so a handler below it ran inside the simulation
     *  and returned through live frames, and the simulation ran on
     *  through the rest of the caller's program; it now stands on a
     *  frame of its own, and a Warning the block leaves unhandled is
     *  unhandled inside it (Pharo's runSimulated: is the same).  And the
     *  Debugger's step over a send whose callee's exception is handled
     *  below the stepped frame went on showing that frame, gone from the
     *  stack; it now shows the frame the simulation reached, and the
     *  process resumed from there finishes as it would have.  Before:
     *  the retries raised, home was false, the run-loose probe simulated
     *  the rest of the doIt, and the step stayed at zzB7fRaise.
     */
    check_string("| r p d res | "
                 "Object compile: 'zzB7fHome ^Array with: thisContext "
                 "with: [[3]] value' classified: #probe. "
                 "Object compile: 'zzB7fRaise Processor activeProcess suspend. "
                 "^Error signal: ''x''' classified: #probe. "
                 "Object compile: 'zzB7fStep: log ^log add: ([self zzB7fRaise] "
                 "on: Error do: [:e | #handled])' classified: #probe. "
                 "^[r := OrderedCollection new. "
                 "r add: (ContextPart runSimulated: [ | n | n := 0. "
                 "[n := n + 1. n < 3 ifTrue: [Error signal: 'again']. n] "
                 "on: Error do: [:e | e retry]]). "
                 "r add: (ContextPart runSimulated: [ | n | n := 0. "
                 "[n := n + 1. n < 3 ifTrue: [Error signal: 'again']. n] "
                 "on: Error do: [:e | e retryUsing: [#other]]]). "
                 "res := nil zzB7fHome. r add: (res at: 2) home == (res at: 1). "
                 "r add: ([ContextPart runSimulated: [(Warning signal: 'w') isNil "
                 "ifTrue: [#inside] ifFalse: [#resumed]]] "
                 "on: Warning do: [:e | #outside]). "
                 "res := OrderedCollection new. "
                 "p := [nil zzB7fStep: res] newProcess. p resume. "
                 "(Delay forMilliseconds: 30) wait. "
                 "d := Debugger new process: p context: p suspendedContext "
                 "interrupted: true. d openInspectors. "
                 "d context: p suspendedContext. "
                 "r add: d context selector. d step. r add: d context selector. "
                 "p suspendedContext: d context. p resume. "
                 "(Delay forMilliseconds: 30) wait. r add: res asArray. "
                 "r asArray printString] "
                 "ensure: [#(zzB7fHome zzB7fRaise zzB7fStep:) do: [:s | "
                 "Object removeSelector: s]]",
                 "(3 other true inside zzB7fRaise zzB7fStep: (handled ) )");

#ifdef ST_HAVE_SDL3
    /*
     *  FIXES-5.  The desktop's resize hook (src/main.c) put the old window
     *  Rectangle back on a refusal from a C local, after the store that
     *  had released it -- so a refused resize left the screen view's
     *  window a freed entry, which the next collection put on the free
     *  chain: its class a SmallInteger, its printString an error.  A
     *  refusal for want of room cannot be forced from outside; a refusal
     *  for the shape of Rectangle can, and took the same path: the image
     *  binds the global Rectangle to a class with two fields of other
     *  names for one primitive 102, so the hook makes one of those and
     *  cannot store its origin.  Then three resizes that succeed, so the
     *  parked old window is shown to come out of the way when the corner
     *  goes in.  ST_GC_AT_CLASS=26 collects at every Point the hook makes,
     *  which is where a collection hurts.  Before: `refused false'.
     */
    {
        char    dir[] = "/tmp/st2026-bugs7f-gui-XXXXXX";
        char    command[4096];

        if (!mkdtemp(dir)) {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL cannot make a scratch directory for FIXES-5\n");
        } else {
            snprintf(command, sizeof command,
                "\"$ST2026\" -bootstrap -profile " PROFILE " -startup"
                " \"| iv v i w old real f | Display beDisplay."
                " [Clipboard isAvailable] whileFalse:"
                " [(Delay forMilliseconds: 10) wait]."
                " iv := [:o :n | o instVarAt: (o class allInstVarNames"
                " indexOf: n)]. v := iv value: (iv value: ScheduledControllers"
                " value: 'screenController') value: 'view'."
                " i := v class allInstVarNames indexOf: 'window'."
                " w := [Smalltalk garbageCollect. [(v instVarAt: i)"
                " printString] on: Error do: [:e | 'freed']]. old := w value."
                " Object subclass: #Bugs7fNotARectangle instanceVariableNames:"
                " 'left right' classVariableNames: '' poolDictionaries: ''"
                " category: 'bugs7f'. f := DisplayScreen new extent:"
                " Display width @ (Display height - 80) offset: 0 @ 0 bits:"
                " (DisplayBitmap new: Display width // 16"
                " * (Display height - 80)). real := Smalltalk at: #Rectangle."
                " Smalltalk at: #Rectangle put:"
                " (Smalltalk at: #Bugs7fNotARectangle). f beDisplay."
                " Smalltalk at: #Rectangle put: real."
                " ('FIXES-5 refused ', (w value = old) printString) printNl."
                " Display beDisplay. ('FIXES-5 kept ', w value) printNl."
                " f beDisplay. ('FIXES-5 shrunk ', w value) printNl."
                " Display beDisplay. ('FIXES-5 back ', w value) printNl."
                " Smalltalk quit\""
                " -o %s/resize.im >/dev/null 2>&1 && SDL_VIDEODRIVER=dummy"
                " ST_GC_AT_CLASS=26 " ST_TEST_TIMEOUT " 60 \"$ST2026\" -run"
                " %s/resize.im 50000000", dir, dir);
            ++st_test_checks;
            if (!bugs5_sys_output_has(dir, command,
                    "'FIXES-5 refused true'\n"
                    "'FIXES-5 kept 0@0 corner: 640@480'\n"
                    "'FIXES-5 shrunk 0@0 corner: 640@400'\n"
                    "'FIXES-5 back 0@0 corner: 640@480'\n")) {
                ++st_test_failures;
                printf("  FAIL FIXES-5: a refused resize should leave the"
                       " old window in the view, and three that succeed"
                       " the new one\n");
            }
            snprintf(command, sizeof command, "rm -rf %s", dir);
            (void) system(command);
        }
    }
#endif

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07, round 6: the KERNB group's lows -- Smalltalk's keys (KERNB-8),
 *  its class names (KERNB-9), lib/Probe's class-side state (KERNB-10),
 *  Smalltalk's last unlocked writers (X-22) and a file made between
 *  fileNamed:'s find and its add (X-28).
 *  What needs workers or another profile is in
 *  tests/unit/test_serve_faults.c, bugs7f_kernb.
 */
static void
test_bugs7f_kernb(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  KERNB-8: a global named by a String is filed under the Symbol it
     *  spells, by every way in -- at:put:, at:ifAbsentPut:, add: and
     *  declare:from:.  The name was checked and then filed as given, so
     *  Smalltalk keys held the String.  Before: (false 4 false false
     *  false 4 ); the look-ups by Symbol worked all along, because the
     *  table asks the String it holds whether it equals the Symbol.
     */
    check_string("| r | r := OrderedCollection new. "
                 "Smalltalk at: 'Bugs7fKbStrA' put: 3. "
                 "r add: (Smalltalk associationAt: #Bugs7fKbStrA) key isSymbol. "
                 "r add: (Smalltalk at: 'Bugs7fKbStrB' ifAbsentPut: [4]). "
                 "r add: (Smalltalk associationAt: #Bugs7fKbStrB) key isSymbol. "
                 "Smalltalk add: 'Bugs7fKbStrC' -> 5. "
                 "r add: (Smalltalk associationAt: #Bugs7fKbStrC) key isSymbol. "
                 "Smalltalk declare: 'Bugs7fKbStrD' from: Undeclared. "
                 "r add: (Smalltalk associationAt: #Bugs7fKbStrD) key isSymbol. "
                 "r add: (Smalltalk keys select: [:k | k isSymbol not]) size. "
                 "#(#Bugs7fKbStrA #Bugs7fKbStrB #Bugs7fKbStrC #Bugs7fKbStrD) "
                 "do: [:k | Smalltalk removeKey: k]. "
                 "^r asArray printString",
                 "(true 4 true true true 0 )");
    /*  And what is not a name is refused by each of them, with no lock
        held, so the handler may declare.  */
    check_string("^{[Smalltalk add: nil -> 3] on: Error do: [:e | e return: #add]. "
                 "[Smalltalk declare: 42 from: Undeclared] on: Error do: [:e | e return: #declare]. "
                 "[Smalltalk at: '' put: 3] on: Error do: [:e | e return: (Smalltalk at: #Bugs7fKbE put: #empty)]} printString",
                 "(add declare empty )");
    check_string("Smalltalk removeKey: #Bugs7fKbE. "
                 "^(Smalltalk keys detect: [:k | k isSymbol not] ifNone: [#none]) printString",
                 "none");

    /*
     *  KERNB-9: Smalltalk classNames.  First, a class whose name a
     *  method was compiled against before it existed: the binding comes
     *  over from Undeclared and the class is stored into it, and neither
     *  step flushed the cached names, so a classNames asked before the
     *  definition went on leaving the class out.  Before: false.
     */
    check_boolean("Object subclass: #Bugs7fKbCnHolder instanceVariableNames: '' "
                  "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f'. "
                  "(Smalltalk at: #Bugs7fKbCnHolder) compile: 'early ^Bugs7fKbCnEarly' "
                  "classified: 'probe' notifying: nil. "
                  "Smalltalk classNames size. "
                  "Object subclass: #Bugs7fKbCnEarly instanceVariableNames: '' "
                  "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f'. "
                  "^Smalltalk classNames includes: #Bugs7fKbCnEarly", 1);
    /*
     *  A class defined while classNames is being computed.  The walk
     *  sends isKindOf: to every global, and this global's isKindOf:
     *  defines a class -- the definition another worker makes part way
     *  through the walk, made deterministic.  The definition flushed
     *  nil over nil and the walk then stored its list, which did not
     *  have the class in it.  Before: false.
     */
    check_boolean("Object subclass: #Bugs7fKbCnHook instanceVariableNames: '' "
                  "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f'. "
                  "(Smalltalk at: #Bugs7fKbCnHook) compile: 'isKindOf: aClass "
                  "(Smalltalk includesKey: #Bugs7fKbCnLate) ifFalse: [Object subclass: "
                  "#Bugs7fKbCnLate instanceVariableNames: '''' classVariableNames: '''' "
                  "poolDictionaries: '''' category: ''Bugs7f'']. ^false' "
                  "classified: 'probe' notifying: nil. "
                  "Smalltalk at: #Bugs7fKbCnHookOne put: (Smalltalk at: #Bugs7fKbCnHook) new. "
                  "Smalltalk flushClassNameCache. "
                  "Smalltalk classNames size. "
                  "Smalltalk removeKey: #Bugs7fKbCnHookOne. "
                  "^Smalltalk classNames includes: #Bugs7fKbCnLate", 1);
    /*  And each caller has its own copy: an edit to one answer is not
        in the next.  Before: false.  */
    check_boolean("Smalltalk classNames remove: #Object. "
                  "^Smalltalk classNames includes: #Object", 1);

    /*
     *  KERNB-10, on one thread: what lib/Probe's two shared things still
     *  do.  Measure counts every Measure made, by compare-and-swap now;
     *  MeasureTable's default is one table, its entries are under a
     *  Mutex, and a table made without new makes its Mutex on first use.
     *  The race itself needs workers: test_serve_faults, bugs7f_kernb.
     */
    check_string("| before r t | before := Measure made. "
                 "r := OrderedCollection new. "
                 "Length of: 3. (Mass of: 4) + (Mass of: 5). "
                 "r add: Measure made - before. "
                 "r add: MeasureTable default == MeasureTable default. "
                 "t := MeasureTable new. t add: (Length of: 3); add: (Length of: 4). "
                 "r add: t total; add: t size. "
                 "t := MeasureTable basicNew. t add: (Length of: 5). "
                 "r add: t total; add: t size. "
                 "^r asArray printString",
                 "(4 true 7 2 5 1 )");

    /*
     *  X-22: Smalltalk's other writers.  removeAssociation:ifAbsent: was
     *  Set's remove:ifAbsent:, unlocked, and it dropped the binding where
     *  removeKey: moves it to Undeclared -- so a method compiled against
     *  the name went on answering the removed value through a later
     *  declaration.  Before: (unequal 3 false absent 1 ).  rehash is
     *  under the lock now, and must not take it twice: its copy goes
     *  through associationsDo:, a reader.
     */
    check_string("| r | r := OrderedCollection new. "
                 "Smalltalk at: #Bugs7fX22A put: 3. "
                 "r add: (Smalltalk removeAssociation: #Bugs7fX22A -> 4 ifAbsent: [#unequal]). "
                 "r add: (Smalltalk removeAssociation: #Bugs7fX22A -> 3 ifAbsent: [#absent]) value. "
                 "r add: (Smalltalk includesKey: #Bugs7fX22A). "
                 "r add: (Smalltalk removeAssociation: #Bugs7fX22A -> 3 ifAbsent: [#absent]). "
                 "Smalltalk at: #Bugs7fX22B put: 1. "
                 "(Smalltalk at: #Bugs7fKbCnHolder) compile: 'x22b ^Bugs7fX22B' "
                 "classified: 'probe' notifying: nil. "
                 "Smalltalk removeAssociation: (Smalltalk associationAt: #Bugs7fX22B). "
                 "Smalltalk at: #Bugs7fX22B put: 2. "
                 "r add: (Smalltalk at: #Bugs7fKbCnHolder) new x22b. "
                 "Smalltalk removeKey: #Bugs7fX22B. "
                 "^r asArray printString",
                 "(unequal 3 false absent 2 )");
    check_string("| n | n := Smalltalk size. Smalltalk rehash. "
                 "^{Smalltalk size = n. Smalltalk includesKey: #Object. "
                 "(Smalltalk at: #Bugs7fX22C ifAbsentPut: [5])} printString",
                 "(true true 5 )");
    check_integer("Smalltalk removeKey: #Bugs7fX22C. ^Smalltalk size - "
                  "(Smalltalk keys size)", 0);

    /*
     *  X-28: fileNamed: on a name another process makes between the find
     *  and the add.  1983's findOrAdd: is a find and then an addNew:, and
     *  addNew: refuses a name that is there (Bugs5 FILES-8), so the first
     *  open of a log eight workers were creating at once raised `already
     *  exists'.  A directory whose find makes the file just before it
     *  reports it absent is that moment, every time.  The add answers the
     *  file now, and the open takes what the other process wrote.
     *  Before: '<the name> already exists, '.  The many-worker form is in
     *  test_serve_faults, bugs7f_kernb.
     */
    {
        char    dir[] = "/tmp/st2026-bugs7f-x28-XXXXXX";
        char    expression[2048];
        char    path[256];

        if (mkdtemp(dir)) {
            snprintf(expression, sizeof expression,
                     "| dir name | name := '%s/x28.txt'. "
                     "PosixFileDirectory subclass: #Bugs7fX28Dir instanceVariableNames: '' "
                     "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f'. "
                     "(Smalltalk at: #Bugs7fX28Dir) compile: 'find: aFile ifAbsentDo: aBlock "
                     "^super find: aFile ifAbsentDo: [:f | (FileStream newFileNamed: "
                     "f fileName) nextPutAll: ''first''; close. aBlock value: f]' "
                     "classified: 'probe' notifying: nil. "
                     "dir := (Smalltalk at: #Bugs7fX28Dir) new. "
                     "^[| s | s := (dir findOrAddKey: name) asFileStream. "
                     "s setToEnd; nextPutAll: ' second'; close. "
                     "(FileStream oldFileNamed: name) contentsOfEntireFile] "
                     "on: Error do: [:e | e messageText]",
                     dir);
            check_string(expression, "first second");
            snprintf(path, sizeof path, "%s/x28.txt", dir);
            (void) unlink(path);
            (void) rmdir(dir);
        }  else  {
            ++st_test_checks;
            ++st_test_failures;
            printf("  FAIL X-28: cannot make a directory for the probe\n");
        }
    }
}

static void
test_bugs7f_vm(void)
{
    char        dir[] = "/tmp/st2026-bugs7f-vm-XXXXXX";
    char        command[2048];
    static char text[65536];

    if (!mkdtemp(dir)) {
        ++st_test_checks;
        ++st_test_failures;
        printf("  FAIL cannot make a scratch directory for the Bugs7f vm"
               " checks\n");
        return;
    }

    /*
     *  COMP-8.  Under the bluebook profile an unhandled error opens a
     *  NotifierView, which suspends `Processor activeProcess' -- and 1983's
     *  activeProcess read a field -eval never set, so the suspend failed,
     *  failing opened another notifier, and the run spun out its two
     *  hundred million bytecodes and said only that it did not finish.
     *  It stops at the notifier now, names it, and exits 1.
     */
    bugs7f_shell(dir, "\"$ST2026\" -bootstrap -profile profiles/bluebook.profile"
                      " -eval 'nil foo'", text, sizeof text);
    bugs7f_expect(text, "stopped in a notifier: Message not understood: foo\n",
                  "COMP-8 a bluebook -eval error names its notifier");
    bugs7f_expect(text, "rc=1", "COMP-8 a bluebook -eval error exits 1");
    /*  And a compile error with no requestor, which opens a SyntaxError.  */
    bugs7f_shell(dir, "\"$ST2026\" -bootstrap -profile profiles/bluebook.profile"
                      " -eval \"Compiler evaluate: '3 +'\"", text, sizeof text);
    bugs7f_expect(text, "stopped in a notifier: syntax error: ",
                  "COMP-8 a bluebook -eval syntax error names its notifier");
    bugs7f_expect(text, "rc=1", "COMP-8 a bluebook -eval syntax error exits 1");
    /*
     *  And the Processor's field is put back after each evaluation: an
     *  -eval that waited left its own finished process there, -o wrote
     *  it, and the image resumed that instead of its startup ("the saved
     *  process resumes at no bytecode").
     */
    snprintf(command, sizeof command,
             "\"$ST2026\" -bootstrap -profile profiles/st2026.profile"
             " -eval '(Delay forMilliseconds: 5) wait. 3'"
             " -startup \"Transcript show: 'zzB7fStartup'; cr."
             " Smalltalk quitPrimitive\" -o %s/w.im"
             " && \"$ST2026\" -serve %s/w.im -workers 1", dir, dir);
    bugs7f_shell(dir, command, text, sizeof text);
    bugs7f_expect(text, "zzB7fStartup\n",
                  "COMP-8 an image written after a waiting -eval resumes its"
                  " startup");
    bugs7f_expect(text, "rc=0", "COMP-8 that image quits cleanly");

    /*
     *  COMP-10.  -eval printed the Xerox tracer's `aArray', `aFraction'
     *  for anything but text, nil, a Boolean or a SmallInteger.  It prints
     *  the answer's printString; and when a printOn: fails, the error is
     *  reported, the answer is named by its class, and the exit is 1.
     */
    bugs7f_shell(dir, "\"$ST2026\" -bootstrap -profile profiles/st2026.profile"
                      " -eval '{3/4. #(1 $a). 1.5. Object new. Object}'",
                 text, sizeof text);
    bugs7f_expect(text, "\n((3/4) (1 $a ) 1.5 an Object Object )\n",
                  "COMP-10 -eval prints the answer's printString");
    bugs7f_expect(text, "rc=0", "COMP-10 a printed answer exits 0");
    bugs7f_shell(dir, "\"$ST2026\" -bootstrap -profile profiles/st2026.profile"
                      " -eval \"| c | c := Object subclass: #ZzB7fBad"
                      " instanceVariableNames: '' classVariableNames: ''"
                      " poolDictionaries: '' category: 'Zz'."
                      " c compile: 'printOn: s self zork'. c new\"",
                 text, sizeof text);
    bugs7f_expect(text, "Message not understood: zork",
                  "COMP-10 a failing printOn: is reported");
    bugs7f_expect(text, "\na ZzB7fBad\n",
                  "COMP-10 a failing printOn: falls back to the class");
    bugs7f_expect(text, "rc=1", "COMP-10 a failing printOn: exits 1");

    /*
     *  X-14.  The VM answered primitive 132 with one argument and no
     *  method declared it, so instVarsInclude: was a doesNotUnderstand.
     *  Identity, not equality: a second 3 @ 4 is not in the Array.  Bytes
     *  and a SmallInteger have no fields that hold objects.
     */
    check_string("{(3 @ 4) instVarsInclude: 4. (3 @ 4) instVarsInclude: 5."
                 " #(1 $a) instVarsInclude: $a."
                 " (Array with: 3 @ 4) instVarsInclude: 3 @ 4."
                 " 'abc' instVarsInclude: $a. 3 instVarsInclude: 3."
                 " Object new instVarsInclude: nil} printString",
                 "(true false true false false false false )");

    /*
     *  X-11.  The three contexts the driver makes by hand -- -eval's,
     *  -startup's and each class initializer's -- had fixed sizes, 32, 38
     *  and 64 slots, and a stack deeper than that overflowed them: a brace
     *  of twenty-eight in -eval printed nil.  Each is now as large as its
     *  method's frame.  Braces of nils, so that no literal limit is near.
     */
    {
        char    brace[512];
        char    cwd[1024];
        char    path[1200];
        size_t  n = 0;
        int     i;
        FILE   *f;

        for (i = 0; i < 70; ++i)
            n += (size_t) snprintf(brace + n, sizeof brace - n, "%snil",
                                   i ? ". " : "{");
        snprintf(brace + n, sizeof brace - n, "} size");

        snprintf(command, sizeof command,
                 "\"$ST2026\" -bootstrap -profile profiles/st2026.profile"
                 " -eval '%s'", brace);
        bugs7f_shell(dir, command, text, sizeof text);
        bugs7f_expect(text, "\n70\n", "X-11 a deep -eval has the room it needs");

        snprintf(command, sizeof command,
                 "\"$ST2026\" -bootstrap -profile profiles/st2026.profile"
                 " -eval 3 -startup \"Transcript show: 'zzX11 ',"
                 " %s printString; cr. Smalltalk quitPrimitive\""
                 " -o %s/x11.im && \"$ST2026\" -serve %s/x11.im -workers 1",
                 brace, dir, dir);
        bugs7f_shell(dir, command, text, sizeof text);
        bugs7f_expect(text, "zzX11 70\n",
                      "X-11 a deep -startup has the room it needs");

        /*  A class initializer, through a profile of one package.  */
        snprintf(path, sizeof path, "%s/pkg", dir);
        (void) mkdir(path, 0755);
        snprintf(path, sizeof path, "%s/pkg/ZzX11.class.st", dir);
        f = fopen(path, "w");
        if (f) {
            fprintf(f, "Class {\n\t#name : 'ZzX11',\n\t#superclass : 'Object',\n"
                       "\t#classVars : [ 'Deep' ],\n\t#category : 'ZzX11'\n}\n\n"
                       "{ #category : 'x' }\nZzX11 class >> initialize [\n"
                       "\tDeep := %s\n]\n\n"
                       "{ #category : 'x' }\nZzX11 class >> deep [\n\t^Deep\n]\n",
                    brace);
            fclose(f);
        }
        if (!getcwd(cwd, sizeof cwd))
            cwd[0] = '\0';
        snprintf(path, sizeof path, "%s/zz.profile", dir);
        f = fopen(path, "w");
        if (f) {
            fprintf(f, "Profile {\n\t#name : 'zzx11',\n"
                       "\t#requires : [ '%s/profiles/st2026' ],\n"
                       "\t#dialect : 'closures',\n\t#packages : [ '%s/pkg' ]\n}\n",
                    cwd, dir);
            fclose(f);
        }
        snprintf(command, sizeof command,
                 "\"$ST2026\" -bootstrap -profile %s/zz.profile"
                 " -eval 'ZzX11 deep'", dir);
        bugs7f_shell(dir, command, text, sizeof text);
        bugs7f_expect(text, "\n70\n",
                      "X-11 a deep class initializer has the room it needs");
    }

    /*
     *  X-10.  A method's literal frame written as bytes -- at:put: and
     *  replaceFrom:to:with:startingAt: reach it like the rest of the
     *  method -- held a word that is no object, and the push-literal
     *  bytecodes pushed it: running the method was SIGSEGV.  It is
     *  abandoned as a CorruptMethod now, which the caller can catch.  A
     *  word of zeros was read as `already abandoned' and skipped, the
     *  activation running on a stack one short; it is abandoned too.
     */
    snprintf(command, sizeof command,
             "\"$ST2026\" -bootstrap -profile profiles/st2026.profile -eval"
             " \"| m | Object compile: 'zzX10 ^#(1 2 3)' classified: 'zz'."
             " m := Object compiledMethodAt: #zzX10."
             " m replaceFrom: 9 to: 16 with: #[254 254 254 254 254 254 0 0]"
             " startingAt: 1."
             " {[nil zzX10] on: CorruptMethod do: [:e | #caught]. #after}\"");
    bugs7f_shell(dir, command, text, sizeof text);
    bugs7f_expect(text, "a literal constant that is not an object",
                  "X-10 a frame word that is no object is not pushed");
    bugs7f_expect(text, "\n(caught after )\n",
                  "X-10 the corrupt method is a CorruptMethod");
    bugs7f_expect(text, "rc=0", "X-10 and the run goes on");
    snprintf(command, sizeof command,
             "\"$ST2026\" -bootstrap -profile profiles/st2026.profile -eval"
             " \"| m | Object compile: 'zzX10 ^#(1 2 3)' classified: 'zz'."
             " m := Object compiledMethodAt: #zzX10."
             " 9 to: 16 do: [:i | m at: i put: 0]."
             " {[nil zzX10] on: CorruptMethod do: [:e | #caught]. #after}\"");
    bugs7f_shell(dir, command, text, sizeof text);
    bugs7f_expect(text, "a literal frame word of zeros",
                  "X-10 a frame word of zeros abandons the method");
    bugs7f_expect(text, "\n(caught after )\n",
                  "X-10 a frame of zeros is a CorruptMethod");

    /*
     *  X-18.  When primitive 234 refuses a reshape, 1983's loop does it a
     *  become: at a time, and an activation of an old method still running
     *  on one of the instances was never told which fields moved: with a
     *  variable added in front, `d := d + 1' read `c'.  The fallback now
     *  asks 234 to mark those activations (nil for the new instances), and
     *  the old method stops as a CorruptMethod at the moved field.  The
     *  class side forces the fallback by refusing every real migration.
     */
    bugs7f_shell(dir, "\"$ST2026\" -bootstrap -profile profiles/st2026.profile"
                      " -eval \"| c i s r |"
                      " Object subclass: #ZzX18 instanceVariableNames: 'a b c d'"
                      " classVariableNames: '' poolDictionaries: '' category: 'Zz'."
                      " c := Smalltalk at: #ZzX18."
                      " c class compile: 'primMigrate: o to: n permuting: m"
                      " oldNamed: k n isNil ifFalse: [^nil]. ^super primMigrate: o"
                      " to: n permuting: m oldNamed: k'."
                      " c compile: 'stepOn: s d := 1. s wait. d := d + 1. ^d'."
                      " i := c new. s := Semaphore new."
                      " [r := [i stepOn: s] on: CorruptMethod do: [:e |"
                      " #CorruptMethod]] fork. Processor yield."
                      " Object subclass: #ZzX18 instanceVariableNames: 'x a b c d'"
                      " classVariableNames: '' poolDictionaries: '' category: 'Zz'."
                      " s signal. Processor yield."
                      " {r. i instVarAt: 4. i instVarAt: 5}\"",
                 text, sizeof text);
    bugs7f_expect(text, "\n(CorruptMethod nil 1 )\n",
                  "X-18 the fallback marks the activations it migrated");
    bugs7f_expect(text, "rc=0", "X-18 and the reshape itself goes through");

    snprintf(command, sizeof command, "rm -rf %s", dir);
    (void) system(command);
}

/*
 *  Bugs07 round six, COMP: X-19 (a Class file's write-back left out a
 *  method moved into a starred category no file owns, and said nothing)
 *  and X-20 (the change list's file out wrote over its target in place,
 *  and every replacing file out removed the old file before the new one
 *  had its name).
 */
static void
test_bugs7f_comp(void)
{
    const char *dir = st_test_path("bugs7f-comp");
    char        expression[4096];
    char        command[1200];

    test_dialect = ST_DIALECT_CLOSURES;
    mkdir(dir, 0755);

    /*
     *  X-19.  A Class file and an Extension file of one class, loaded
     *  through TonelSource.  An accept into the class's own category goes
     *  to the Class file; one into the extension's category moves the
     *  method to the extension file; one into `*Nobody', which no file of
     *  the class owns, would write the Class file without it.  That was
     *  accepted and the method was gone from every file -- the Class file
     *  after it read `(three)'.  Now it is refused with the method named,
     *  the file keeps it, and putting it back in an own category writes
     *  again.
     */
    {
        static const char *const files[][2] = {
            { "Bugs7fX19.class.st",
              "Class {\n\t#name : 'Bugs7fX19',\n\t#superclass : 'Object',\n"
              "\t#category : 'Bugs7f-X19'\n}\n\n{ #category : 'probes' }\n"
              "Bugs7fX19 >> one [\n\t^1\n]\n\n{ #category : 'probes' }\n"
              "Bugs7fX19 >> two [\n\t^2\n]\n" },
            { "e/package.st", "Package { #name : 'Bugs7f-Ext' }\n" },
            { "e/Bugs7fX19.extension.st",
              "Extension { #name : 'Bugs7fX19' }\n\n{ #category : '*Bugs7f-Ext' }\n"
              "Bugs7fX19 >> ext [\n\t^9\n]\n" },
        };
        char   sub[1024];
        size_t i;

        snprintf(sub, sizeof sub, "%s/e", dir);
        mkdir(sub, 0755);
        for (i = 0; i < sizeof files / sizeof files[0]; i++) {
            FILE *f;

            snprintf(sub, sizeof sub, "%s/%s", dir, files[i][0]);
            f = fopen(sub, "w");
            if (f) {
                fputs(files[i][1], f);
                fclose(f);
            }
        }
        snprintf(expression, sizeof expression,
                 "| d c out try has | d := '%s/'. out := OrderedCollection new. "
                 "#('Bugs7fX19.class.st' 'e/Bugs7fX19.extension.st') "
                 "do: [:each | TonelSource loadFile: d, each]. "
                 "c := Smalltalk at: #Bugs7fX19. "
                 "try := [:source :category | out add: ([c compile: source classified: category "
                 "notifying: nil. #accepted] on: TonelError do: [:e | "
                 "((e messageText includesSubstring: 'Bugs7fX19>>two') "
                 "and: [e messageText includesSubstring: 'own categories']) "
                 "ifTrue: [#refused] ifFalse: [e messageText]])]. "
                 "has := [:file | | text | text := (FileStream oldFileNamed: d, file) "
                 "contentsOfEntireFile. (#(#one #two #three #ext) select: [:s | "
                 "text includesSubstring: 'Bugs7fX19 >> ', s, ' [']) asArray]. "
                 "try value: 'three ^3' value: 'probes'. "
                 "try value: 'one ^11' value: '*Bugs7f-Ext'. "
                 "try value: 'two ^22' value: '*Nobody'. "
                 "out add: (has value: 'Bugs7fX19.class.st'). "
                 "try value: 'two ^23' value: 'probes'. "
                 "out add: (has value: 'Bugs7fX19.class.st'); "
                 "add: (has value: 'e/Bugs7fX19.extension.st'). "
                 "TonelSource forget: c. ^out printString", dir);
        check_string(expression,
                     "an OrderedCollection(accepted accepted refused (two three ) "
                     "accepted (two three ) (one ext ) )");
    }

    /*
     *  X-20.  The change list's `file out' opened its file with `Disk
     *  file:' and wrote into it, so one that stopped partway -- here a
     *  change whose text cannot be read, behind one of 1,500 bytes --
     *  left an older file of the name with new bytes in front of its own,
     *  and the stream open.  It writes through replaceTextFile:using: now,
     *  so the older file is untouched and no .part file is left; a file
     *  out that finishes replaces it.  The menu item itself is driven, by
     *  a controller whose controlTerminate and controlInitialize do
     *  nothing, as it has no view to redisplay: FillInTheBlank is, for
     *  the length of the call, a class that answers the name at once by
     *  either of the prompts the two versions ask with, and Disk the
     *  test's directory.  And the replacing is one rename: a File whose
     *  name is not there cannot take the target's place, and the target
     *  is still there afterwards, where the remove that came first took
     *  it away for good.
     *
     *  Split in five, each well under a doIt's 63 literals: the older
     *  file, the prompt and a way to put a change into a list; the
     *  controller; a file out that stops partway; one that finishes; and
     *  the replace on its own.
     */
    snprintf(expression, sizeof expression,
             "| f c | f := FileStream fileNamed: '%s/bugs7f.cs'. "
             "f nextPutAll: (String new: 3000 withAll: $q). f close. "
             "Object subclass: #Bugs7fFill instanceVariableNames: '' "
             "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f'. "
             "c := Smalltalk at: #Bugs7fFill. "
             "c class compile: 'request: m displayAt: p centered: x action: b "
             "initialAnswer: s b value: ''bugs7f.cs''. ^''bugs7f.cs''' "
             "classified: 'bugs7f' notifying: nil. "
             "c class compile: 'request: m initialAnswer: s ^''bugs7f.cs''' "
             "classified: 'bugs7f' notifying: nil. "
             "ChangeList compile: 'bugs7fAdd: aChange changes add: aChange. self updateList' "
             "classified: 'bugs7f' notifying: nil. ^#ready", dir);
    check_string(expression, "ready");
    check_string("| c | ChangeListController subclass: #Bugs7fCLC instanceVariableNames: '' "
                 "classVariableNames: '' poolDictionaries: '' category: 'Bugs7f'. "
                 "c := Smalltalk at: #Bugs7fCLC. "
                 "c compile: 'controlTerminate' classified: 'bugs7f' notifying: nil. "
                 "c compile: 'controlInitialize' classified: 'bugs7f' notifying: nil. "
                 "^#ready", "ready");
    snprintf(expression, sizeof expression,
             "| d old fill cl r | r := OrderedCollection new. "
             "old := Disk. fill := FillInTheBlank. d := old directoryNamed: '%s'. "
             "cl := ChangeList new. cl bugs7fAdd: ((OtherChange file: nil position: 0) "
             "text: 'Transcript show: ''', (String new: 1500 withAll: $g), ''''; yourself); "
             "bugs7fAdd: (OtherChange file: nil position: 0). "
             "[Smalltalk at: #Disk put: d. Smalltalk at: #FillInTheBlank put: (Smalltalk at: #Bugs7fFill). "
             "r add: ([((Smalltalk at: #Bugs7fCLC) new model: cl; yourself) fileOut. #written] "
             "on: Error do: [:e | e return: #refused])] "
             "ensure: [Smalltalk at: #Disk put: old. Smalltalk at: #FillInTheBlank put: fill]. "
             "r add: (d includesKey: 'bugs7f.cs.part'); "
             "add: ((FileStream oldFileNamed: '%s/bugs7f.cs') contentsOfEntireFile "
             "= (String new: 3000 withAll: $q)). ^r printString", dir, dir);
    check_string(expression, "an OrderedCollection(refused false true )");
    snprintf(expression, sizeof expression,
             "| d old fill cl r text | r := OrderedCollection new. "
             "old := Disk. fill := FillInTheBlank. d := old directoryNamed: '%s'. "
             "cl := ChangeList new. cl bugs7fAdd: ((OtherChange file: nil position: 0) "
             "text: 'Transcript show: ''', (String new: 1500 withAll: $g), ''''; yourself). "
             "[Smalltalk at: #Disk put: d. Smalltalk at: #FillInTheBlank put: (Smalltalk at: #Bugs7fFill). "
             "r add: ([((Smalltalk at: #Bugs7fCLC) new model: cl; yourself) fileOut. #written] "
             "on: Error do: [:e | e return: #refused])] "
             "ensure: [Smalltalk at: #Disk put: old. Smalltalk at: #FillInTheBlank put: fill]. "
             "text := (FileStream oldFileNamed: '%s/bugs7f.cs') contentsOfEntireFile. "
             "r add: (text includesSubstring: 'ggggg'); add: (text includesSubstring: 'qqqqq'); "
             "add: (d includesKey: 'bugs7f.cs.part'). ^r printString", dir, dir);
    check_string(expression, "an OrderedCollection(written true false false )");
    snprintf(expression, sizeof expression,
             "| d f r before | r := OrderedCollection new. d := Disk directoryNamed: '%s'. "
             "before := (FileStream oldFileNamed: '%s/bugs7f.cs') contentsOfEntireFile. "
             "f := d findOrAddKey: 'bugs7f-ghost.part'. "
             "r add: ([d replaceFileNamed: 'bugs7f.cs' with: f. #replaced] "
             "on: Error do: [:e | e return: #refused]); "
             "add: ((d includesKey: 'bugs7f.cs') and: [(FileStream oldFileNamed: "
             "'%s/bugs7f.cs') contentsOfEntireFile = before]). "
             "ChangeList removeSelector: #bugs7fAdd:. "
             "(Smalltalk at: #Bugs7fFill) removeFromSystem. "
             "(Smalltalk at: #Bugs7fCLC) removeFromSystem. ^r printString", dir, dir, dir);
    check_string(expression, "an OrderedCollection(refused true )");

    snprintf(command, sizeof command, "rm -rf %s", dir);
    (void) system(command);
    test_dialect = ST_DIALECT_BLUE_BOOK;
}

/*
 *  Bugs07 round 6, the scheduler's that one worker shows.
 */
static void
test_bugs7f_sched(void)
{
    test_dialect = ST_DIALECT_CLOSURES;

    /*
     *  X-8: a terminate beats a signal put off to the same section, and
     *  went on beating it only for as long as the signaller's grace
     *  lasted.  When that ran out first, DeferredStop>>withdraw: took the
     *  exception back out and signalException: delivered it where the
     *  process stood -- its handler ran, in a process a terminate had
     *  already been asked of.  A terminating stop gives no exception back
     *  now.  The old image: (true true ).
     */
    check_string("| d e | d := DeferredStop for: nil guarding: [] in: nil. "
                 "e := Error new. d signal: e; terminate. "
                 "^{d withdraw: e. d hasGivenUp} printString",
                 "(false false )");
    /*
     *  And in a process.  The terminate is asked first, with a grace of
     *  two seconds, and the signal second with one of twenty
     *  milliseconds, so the signaller's runs out first however busy the
     *  machine is; the section loops until the signaller has gone.  The
     *  old image raised the timeout in the process, which never printed
     *  #out: (in timeout terminateReturned ).
     */
    check_string("| m log p go s t | m := Mutex new. go := false. "
                 "log := OrderedCollection new. "
                 "p := [[m critical: [log add: #in. [go] whileFalse: [Processor yield]. "
                 "log add: #out]] on: Error do: [:e | log add: e messageText]] fork. "
                 "Processor yield. DeferredStop graceMilliseconds: 2000. "
                 "^[t := [p terminate. log add: #terminateReturned] "
                 "forkAt: Processor activePriority + 1. "
                 "DeferredStop graceMilliseconds: 20. "
                 "s := [p signalException: (Error new messageText: #timeout)] "
                 "forkAt: Processor activePriority + 1. "
                 "[[s suspendedContext isNil] whileFalse: [(Delay forMilliseconds: 1) wait]. "
                 "go := true] forkAt: Processor activePriority + 1. "
                 "[t suspendedContext isNil] whileFalse: [(Delay forMilliseconds: 1) wait]. "
                 "log asArray printString] ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in out terminateReturned )");

    /*
     *  X-9: a SortedCollection that grows copies its elements; 1983's grow
     *  added them to the larger collection with addAll:, which re-sorted
     *  them -- a whole merge sort, the sort block called for every
     *  comparison in it, for a collection in order already, a dozen times
     *  on the way to twenty thousand elements.  The block is not called at
     *  all now, and the order and the block are kept.  The old image
     *  called it 9 times here: (9 true true 0 true ).
     */
    check_string("| n sc before blk | n := 0. "
                 "blk := [:a :b | n := n + 1. a <= b]. "
                 "sc := SortedCollection sortBlock: blk. "
                 "1 to: 10 do: [:i | sc add: i]. before := n. sc grow. "
                 "^{n - before. sc asArray = (1 to: 10) asArray. "
                 "sc basicSize > 10. (sc add: 0; first). sc sortBlock == blk} "
                 "printString",
                 "(0 true true 0 true )");

    /*
     *  And the Delay queue, which a retire left by a walk from the front
     *  with = in the interpreter: three thousand queued delays retired in
     *  random order was about forty million bytecodes, and did not finish
     *  inside this harness's twenty million (the old image: did not
     *  finish).  A binary search on the
     *  resumption time and an identity scan of the delays due in the same
     *  millisecond is a few hundred each.  Several share a millisecond
     *  here, and every one must be gone from the queue afterwards,
     *  none still marked waiting (its fourth slot, delayInProgress).
     */
    check_string("| ds r order queue | r := 1. "
                 "ds := (1 to: 3000) collect: [:i | r := r * 75 + 74 \\\\ 65537. "
                 "Delay forMilliseconds: 600000 + (r \\\\ 500)]. "
                 "ds do: [:d | d schedule]. "
                 "order := (1 to: 3000) asArray. "
                 "3000 to: 2 by: -1 do: [:i | | j x | r := r * 75 + 74 \\\\ 65537. "
                 "j := r \\\\ i + 1. x := order at: i. "
                 "order at: i put: (order at: j). order at: j put: x]. "
                 "order do: [:i | (ds at: i) retire]. "
                 "queue := Delay classPool at: #SuspendedDelays. "
                 "^{(ds select: [:d | queue includes: d]) size. "
                 "ds includes: (Delay classPool at: #ActiveDelay). "
                 "ds anySatisfy: [:d | d instVarAt: 4]} printString",
                 "(0 false false )");

    /*
     *  X-6, Blake's call of 2026-11-11: exceptions sent to a process
     *  before it runs again are raised newest first, as Pharo raises
     *  them, inside a critical: section as outside one.  Outside, each
     *  is a frame spliced on top of the last.  Inside, a DeferredStop
     *  keeps them, and raised them oldest first -- the old image:
     *  (second first) from takeEffect, (in first second out) from a
     *  section.  The handlers resume, so every one is raised.
     */
    check_string("| d log | log := OrderedCollection new. "
                 "d := DeferredStop for: nil guarding: [] in: nil. "
                 "d signal: (Warning new messageText: #first); "
                 "  signal: (Warning new messageText: #second). "
                 "[d takeEffect] on: Warning do: [:e | log add: e messageText. e resume: nil]. "
                 "^log asArray printString",
                 "(second first )");
    check_string("| log p go | log := OrderedCollection new. go := false. "
                 "p := [[log add: #in. [go] whileFalse: [Processor yield]. log add: #out] "
                 "  on: Warning do: [:e | log add: e messageText. e resume: nil]] fork. "
                 "[log isEmpty] whileTrue: [Processor yield]. "
                 "p suspend. "
                 "p signalException: (Warning new messageText: #first). "
                 "p signalException: (Warning new messageText: #second). "
                 "go := true. p resume. "
                 "500 timesRepeat: [(log includes: #out) ifFalse: [(Delay forMilliseconds: 10) wait]]. "
                 "^log asArray printString",
                 "(in second first out )");
    /*
     *  And in a section, where the two are sent from processes of their
     *  own, each waiting through a grace of ten seconds for its
     *  exception; the second is sent a tenth of a second after the
     *  first, and the section ends a tenth of a second after that.
     */
    check_string("| m log p go | DeferredStop graceMilliseconds: 10000. ^["
                 "m := Mutex new. log := OrderedCollection new. go := false. "
                 "p := [[m critical: [log add: #in. [go] whileFalse: [Processor yield]]. "
                 "  log add: #out] on: Warning do: [:e | log add: e messageText. e resume: nil]] fork. "
                 "[log isEmpty] whileTrue: [Processor yield]. "
                 "[p signalException: (Warning new messageText: #first)] "
                 "  forkAt: Processor activePriority + 1. "
                 "Processor yield. (Delay forMilliseconds: 100) wait. "
                 "[p signalException: (Warning new messageText: #second)] "
                 "  forkAt: Processor activePriority + 1. "
                 "Processor yield. (Delay forMilliseconds: 100) wait. "
                 "go := true. "
                 "500 timesRepeat: [(log includes: #out) ifFalse: [(Delay forMilliseconds: 10) wait]]. "
                 "log asArray printString] ensure: [DeferredStop graceMilliseconds: nil]",
                 "(in second first out )");

    test_dialect = ST_DIALECT_BLUE_BOOK;
}

int
main(void)
{
    ST_TEST_BEGIN("1983 image");
    /*
     *  The checks that run the binary say "$ST2026" in their shell
     *  commands, so the one this build made is the one they run (Bugs5
     *  DOCS-4): they named ./st2026, which was whatever was copied there
     *  last -- a Blue Book one after `make OM=bb', a stale one under TSAN.
     */
    setenv("ST2026", st_test_binary(), 1);

    if (!load_sources())
        return ST_TEST_END();
    if (!build_once())
        return ST_TEST_END();

    /*
     *  The screen first: Text class>>initialize asks Display how wide it is
     *  when it works out the default tab stops, so an image with no Display
     *  gets no text constants and then no text style.
     */
    CHECK(BOOT_install_display(640, 480));

    /*
     *  The step a fileIn does not do and an image build does.  Without it the
     *  library's class variables are all nil, and printString, Symbol
     *  interning and Character creation all walk into nil.
     */
    {
        st_boot_init_report init;

        BOOT_run_initializers(&init);
        printf("  %u class initializers, %u ran, %u skipped, %u unfinished",
               init.defined, init.ran, init.skipped, init.unfinished);
        if (init.unfinished)
            printf(" (first: %s)", init.first_unfinished);
        printf("\n");
        CHECK(init.defined >= 45);
        /*
         *  Every one either ran or was deliberately skipped.  Three are:
         *  Object asks the user a question, Symbol builds the table that
         *  interning reads, and FormMenuView reads Xerox files we do not
         *  ship.  never_initialize in the bootstrap says why for each.
         */
        CHECK_EQ_INT(init.ran + init.skipped, init.defined);
        CHECK_EQ_INT(init.skipped, 3);
    }

    test_classes_present();
    test_arithmetic();
    test_collections();
    test_printing();
    test_symbols();
    test_string_hash_agrees();
    test_string_hash_spreads();
    test_floats();
    test_strings();
    test_graphics_objects();
    test_bitblt();
    test_display();
    test_text();
    test_paragraph();
    test_view();
    test_scheduler();
    test_process_scheduler();
    test_processes();
    test_system_organization();
    test_modern_protocol();
    test_sunit();
    test_browsing();
    test_browser();
    test_compile_inspect_debug();
    test_globals_are_reachable_by_name();
    test_self_hosting();
    test_class_variables_from_the_image();
    test_browsing_finds_every_method();
    test_audit_what_the_image_searches();
    test_changing_the_image();
    test_class_side_instance_variables();
    test_menus_compose_as_lines();
    test_file_out_travels_between_hosts();
    test_file_out_has_no_page_padding();
    test_quit();
    test_input();
    test_where_the_ink_lands();
    test_printing_deep();
    test_mixed_arithmetic();
    test_integers_larger_than_a_smallinteger();
    test_blocks_activate_separately();
    test_every_method_can_find_its_source();
    test_closures();
    test_exceptions();
    test_a_restarted_frame_counts_its_arguments_once();
    test_weak_references();
    test_pragmas_are_objects();
    test_bugs2();
    test_bugs3_interp();
    test_bugs3_sched();
    test_bugs3_compiler();
    test_bugs3_om();
    test_bugs3_hashing();
    test_bugs3_collections();
    test_bugs3_streams();
    test_bugs3_web();
    test_bugs3_tonel();
    test_bugs4_prim();
    test_bugs4_graphics();
    test_bugs4_net();
    test_bugs4_files();
    test_bugs4_chron();
    test_bugs4_proc();
    test_bugs4_reflection();
    test_bugs4_collections();
    test_bugs4_om();
    test_bugs4_docs();
    test_bugs5_om();
    test_bugs5_interp();
    test_bugs5_kern();
    test_bugs5_tonel();
    test_bugs5_net();
    test_bugs5_sys();
    test_bugs5_low_om();
    test_bugs5_low_sched();
    test_bugs5_low_kern();
    test_bugs5_low_comp();
    test_bugs5_low_net();
    test_bugs5_low_files();
    test_bugs5_low_docs();
    test_bugs6_high_comp();
    test_bugs6_high_netgui();
    test_bugs6_high_files();
    test_bugs6_medium();
    test_bugs6_medium_comp_kern();
    test_bugs6_medium_kerna();
    test_bugs6_medium_kernb();
    test_bugs6_medium_files();
    test_bugs6_medium_gui_fixes();
    test_bugs6_low_vm_kerna();
    test_bugs6_low_kernb_files();
    test_bugs7_vm();
    test_bugs7_lib();
    test_bugs7_sched();
    test_bugs7b_lib();
    test_bugs7b_files();
    test_bugs7b_vm();
    test_bugs7c_lib();
    test_bugs7c_vm();
    test_bugs7c_gui();
    test_bugs7c_net();
    test_bugs7d_kerna();
    test_bugs7d_gui();
    test_bugs7e_kern();
    test_bugs7e_om();
    test_bugs7e_net();
    test_bugs7e_vm();
    test_bugs7f_kern();
    test_bugs8c_comp();
    test_bugs8n_vm();
    test_bugs8l_1a();
    test_bugs8m_vm();
    test_bugs8_lib();
    test_bugs8m_lib();
    test_bugs8n_lib();
    test_bugs8l_1b();
    test_bugs8s_sched();
    test_bugs7f_net();
    test_bugs7f_gui();
    test_bugs7f_kernb();
    test_bugs7f_om();
    test_bugs7f_vm();
    test_bugs7f_files();
    test_bugs7f_comp();
    test_bugs7f_sched();

    OM_shutdown();
    return ST_TEST_END();
}

#else   /*  not ST_OM_MT  */

int
main(void)
{
    printf("skipped: the bootstrap targets the 64-bit object memory\n");
    return 0;
}

#endif
