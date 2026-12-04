# The REST server

Kiss's JSON-RPC protocol, served from this image on every core, with the
services loaded from Tonel files on first use.

```smalltalk
Smalltalk at: #Rest put: (RestServer new
    port: 8080;
    backendDirectory: 'backend';
    documentRoot: 'frontend';
    database: 'DSN=shop;UID=app;PWD=secret';
    yourself).
Rest start                                     "and later, Rest stop"
```

A global and not a temporary, so that a later doit can reach the server to
stop it. The bare name works in the same doit: a name nothing has defined
compiles quietly as a global, and `Smalltalk at:put:` fills that binding.
An image saved with the server running keeps the global and not the
listener: in the image resumed, `Rest isRunning` is false and `Rest start`
starts it again, or `Rest stop` lets go of what the saved start claimed --
its back end's class names, its session purge, its pool -- so that another
server's back end in that image can load its own `Login` and `Init`. `stop`
lets go of those whether or not the server is listening (Bugs11 NET-2); it
once answered at once for a server not listening, and the claim made by a
server saved running then refused every other back end for the life of the
image.

```
backend/services/Adder.class.st

Class { #name : 'Adder', #superclass : 'RestService', #category : 'services' }
Adder >> addNumbers [
    outjson at: 'num3' put: (injson integerAt: 'num1') + (injson integerAt: 'num2')
]
```

```
$ curl -d '{"_class":"services.Adder","_method":"addNumbers","num1":3,"num2":4}' http://localhost:8080/rest
{"num3":7,"_Success":true,"_ErrorCode":0,"_BootId":"fcec7be8-66e8-4a7b-905d-8bae66cf6d23"}
```

Three categories: `JSON-RPC-Server` is what Tomcat was to Kiss — the
listener, the process per connection, the request parser, the static files;
`Rest-Server` is Kiss's `org.kissweb.restServer` — the envelope, sessions,
login, service loading, one transaction per request; and `Tonel` reads a
service's file into the running image and writes it back when the class is
edited. Below them all is `lib/Network` (`doc/NETWORK.md`).

## Where Kiss stops and this begins

Kiss's `restServer/` is 3,976 lines of Java in fourteen files, and
`lib/Database/PROVENANCE.md` said it would not be ported because it was
servlet-container and JVM-reflection architecture rather than functionality.
That was half right. The container half — `HttpServlet`, `AsyncContext`,
`@MultipartConfig`, the thread pool in `QueueManager`, Tomcat's default
servlet serving `index.html` — is architecture, and it was not ported; it was
replaced, by `HttpServer`, which is what this system has instead of Tomcat.
The reflection half — `GroovyClassLoader`, `javax.tools` compiling `.java`
files in memory, ABCL — is how a JVM loads code it did not have at start, and
in Smalltalk that is a message: `TonelReader` and `compile:classified:`.

What crossed is the protocol, and it crossed unchanged so that Kiss's
`Server.js` works as it is:

| request | |
|---|---|
| `_class` | the service, as `services.Adder` |
| `_method` | the method |
| `_uuid` | the session, from `Login` |
| `_file-0`, `_file-1`... | uploads, as multipart parts |

| reply | |
|---|---|
| `_Success` | true or false |
| `_ErrorCode` | 0; 2 for *log in first*; −1 or the service's own otherwise |
| `_ErrorMessage` | when `_Success` is false |
| `_BootId` | a uuid made at start, so a front end can tell the server restarted |

Always HTTP 200; errors are in the document. A multipart form's scalars are
decoded the way `Server.js` encodes them — strings prefixed with `S`, and
`true`, `false`, `null` and numbers bare. A value is a number only when it is
one in JSON's grammar, and then it is exact, as in a JSON body: `-1.5` is
`(-3/2)`, and `12abc`, `0x10` or `007` stay the Strings they arrived as. A binary reply is
`application/octet-stream`: the JSON, one byte 3, the bytes. An upload's
`uploadFileName:` is the client's name with any directory taken off — what
follows its last `/` or `\` — or nil when that is empty, begins with a dot or
holds a control character, since RFC 7578 says a recipient must not trust a
directory in it; `saveUploadFile:to:` writes the path it is given, and the
client's text as sent is `(request uploadPart: n) rawFileName`, for showing
only. Three methods on
the empty class are the framework's — `LoginRequired`, `Login`, `Logout` —
and the application's `backend/Login.class.st` does the actual checking:

```smalltalk
Login class >> login: username password: password outjson: out request: request
    ...answer a RestUserData from request server userCache newUser:..., or nil
Login class >> checkLogin: aUser request: request
    ...answer whether the user is still allowed in; asked again every two minutes
```

Requests that carry one `_uuid` run one at a time (`RestDispatcher>>forSession:do:`,
the session's own lock), and each finds its session again once it holds the
lock: one that waited behind a `Logout` of its session — or a second `Logout`
— is refused with code 2, as a request sent after the logout is. It was
looked up only before the wait, and such a request ran after the logout as
the user who had just left, with a session the table no longer had (Bugs11
NET-4).

## A service is a class, and its method has no arguments

Kiss hands a service method four parameters — `injson`, `outjson`, the
`Connection`, the `ProcessServlet` — because Java has no other way to give a
method its context. A Smalltalk service is a subclass of `RestService`, and
those four are instance variables the dispatcher sets on a **new instance for
every request** before it sends `_method` as a unary selector. State that
belongs to nobody else needs no lock; a service that keeps something in a
class variable is choosing to share it and must lock it, like everything else
on this system.

Only a unary method defined in a subclass of `RestService` can be reached
from outside. `printString`, `halt`, the package's own `requireLogin`, and
anything with a colon in it answer *No such method*. The four faults in
Kiss's dispatcher this one does not repeat: a request without `_class` hung
the client for ever (an error reply here); a method registered as allowed
without authentication converted its dots to slashes on the way in and not on
the way out, so the exemption could never match (matched as registered here);
a call that failed the login check when no login was required ran the
service anyway after writing a failure (here it runs, on purpose, with no
user); and `checkLogin` was asked again only after two minutes of
*idleness*, so a user disabled while their session was busy was never
logged out (here it is asked two minutes after its last answer, busy or
not; a `checkLogin` that raises instead of answering fails that call in the
envelope with code -1 and keeps the session, and the next call asks again).

## Loaded on first use, reloaded on change, written back on edit

`services.Adder` names `backend/services/Adder.class.st`, and so does
`services/Adder` — the spelling Kiss's front end sends, and one Kiss reads
the same way (`_className.replace(".", "/")`). The first request
for it reads the file into the image through `TonelSource`, which records the
file's time and size; every later request compares them and reads the file
again if either changed. The time is in whole seconds, so a stamp read before
its second was over comes with the text read beside it, and a request that
finds the same stamp compares the text on disk too: a second save in the
second of the first, at the same length, is read as well (Bugs10 NET-1).
That is Kiss's microservice property — edit the file
on a running server and the next call runs the new code — with a whole class
as the unit. Removing the file withdraws the service: a class whose file is
gone is answered `No back-end code found`, as a service never written is,
and a file put back at its path is read again, whatever its time and size.
The other direction is the Browser: a method accepted or removed
in it, on a class that came from a file, writes the file, through hooks on
the three messages the Browser sends. A write that would lose something is
refused with a `TonelError` instead: the file changed on disk since it was
read, the file cannot be written (it may only be read, or its directory is
gone), or the method's source holds a line feed, which no text file can carry
inside a literal. `doc/TONEL.md` is not a file; the
package's class comments are the document, and `lib/Tonel/TonelReader.class.st`
is where to start.

The name is checked before it is a path: only letters, digits and underscores
between the dots reach the file system, so `../../etc/passwd` is refused by
name. Two requests arriving for a class nobody has loaded load it once; the
loader holds its lock across the load. A first load that fails part way
leaves nothing behind: the class it had defined is taken out again, so the
next request reads the file afresh rather than finding a class with no
methods.

The server does not need to write where it is installed. Every method the
image compiles has its source appended to the changes file beside the image,
and a server is often installed where the account that runs it cannot
write — a root-owned `/opt/app`, a container with a read-only root, a
systemd unit with `ProtectSystem=`. Started there, `st2026` says once on
standard error that the changes file cannot be written, and keeps the
source of what that run compiles in memory instead, the file's existing
contents with it, so every method's source still reads back. A service's
source is its file, so nothing is lost when such a server stops; an image
saved from such a run (to somewhere it can write) carries that source
inside itself. Install the image's changes file with it, `app.im.changes`
beside `app.im`: the source of every method accepted since the image was
built is there, and an image started without it says so on standard error
and shows those methods with no source.

A service's name must not be a name the image already uses. The back end
shares the image's one namespace, so a file `services/Bag.class.st` read in
would rebuild the image's `Bag` as a `RestService` for every caller in the
image, and `services/Message` would break every `doesNotUnderstand:`. Before
a file is read for the first time the loader reads its header: a file that is
not a Class file, or defines a class not named after the file, is refused
untouched, and so is a name held by a class of the image (`Bag is a class of
the image, not a back-end class: ...`). Within one back end a class name has
one file: a second file defining a class that another file of the same back
end defines, while that file is still there -- `admin/Users` beside
`services/Users` -- is refused, naming both.

Between back ends the rule depends on whether the other server is running.
A class some other back end's Tonel Class file defined, read by a server that
has since stopped, is a file's class, and a back end's file of that name
replaces it: the old class is taken out and the file defines a new one, so its
shape need not match (Bugs10 TESTS-4: the demo's `Init`, which keeps its server
in a class variable, made every later `Init` without one unloadable --
`Server is still used in code of class Init class`); from then on the class is
that file's alone, and a Browser edit
writes that file and not the one it replaced. While the other server is
running, its back end's classes are its own, and a file of another back end
defining one of them is refused, naming both files (Bugs10 NET-6). The class
is one object in the image's one namespace and a reload replaces its methods
in place, so two servers busy at once ran each other's code: a request to A
handed A's `Login` had B's file read into it before its send, and ran B's
`login:password:outjson:request:` against A's sessions -- 24 strangers let in
to a server whose `Login` lets nobody in, in thirty seconds on eight workers.
`RestServer>>start` marks its loader as serving before it reads `Init`, and
`stop` releases it once the requests in flight are done; one class-wide lock
covers the question and the load, so two servers' first requests for `Login`
cannot both find the name free. Every authenticating back end has a `Login`,
so two of them run at the same time in two images -- two `-serve`
processes -- and not in one.

Two things the in-image compiler could not do until this needed them: read
`:=` as assignment — every file in `lib/` is written that way and every one
was compiled by the C bootstrap, so nothing had ever compiled that spelling
*here* — and fail a compile without opening a window. A syntax error with no
requestor opened 1983's `SyntaxError` notifier and suspended the process,
which in a headless server is a hang; `TonelReader` is the compiler's
requestor now and a compile error is a `TonelError` naming the file, the
method and the character.

Two more, found when the demo ran under a real `-serve` — a loaded image,
which no test suite runs in. A method sending a selector defined later in
its own file compiled in every test and would not compile on the server:
1983's `Parser>>makeNewSymbol:startingAt:` puts a selector no method has yet
to the editor's user (*proceed / correct / abort*) and skips the menu only
for an editor of nil, and `TonelReader` answered no `editor` at all, so the
outcome was whatever an unhandled `doesNotUnderstand:` answered — nil in the
bootstrap process, not nil in a loaded image. A reader that
`internsNewSelectors` now gets the selector interned
(`lib/Tonel/Parser.extension.st`). And the image's own compiler is 1983's,
with no block-local temporaries: a service declares `| row |` at the method,
not inside `[:each | ...]`, which the bootstrap's closures dialect accepts
and every test therefore passed. Both are in `TonelReaderTest`.

And one found only by a browser, after every test, the manual's `curl` and
the smoke runs had passed: the loader took `services.Adder` and refused
`services/Adder` as *not a class name*, and the slash is what every screen
of Kiss's front end sends — so on a browser every screen but the login
failed, while the CRUD grid simply stayed empty. The loader takes both now,
`RestServerTest` sends both, and the demo's tests send what the front end
sends.

## One transaction per request

A connection is taken from `RestConnectionPool` before the service runs and
put back after; the service's method runs inside a transaction that is
committed when it returns and rolled back when it raises. A commit the
database refuses is an error reply carrying the driver's message, with the
transaction rolled back (`DbConnection>>commit` raises), never a success the
database did not keep. A service that
wants the connection gone sooner sends `request closeConnection: aBoolean`
(`closeConnection`, with none, rolls back), which sets the service's `db` to
`nil` as well as the request's, since the pool may lend the connection to
another request at once (Bugs11 SIDE-8): a `db` used after it is a
`MessageNotUnderstood` sent to `nil` in the service's own request, never a
write inside another request's transaction. It once cleared only the
request's, and a service had to set its own `db` to `nil`. Every connection
goes back into the pool with no transaction open: `RestConnectionPool>>release:`
rolls back what is left before it asks whether the connection is alive, so
no path a connection comes back by hands one request's transaction to the next
(Bugs11 NET-3). `closeConnection` once handed it back with neither a commit
nor a rollback, and the next request to draw it committed or threw away the
earlier writes, or, after a read on SQLite, left the shared lock held for a
write on the other connection to be refused `database is locked`.
One that waits on anything but the database — another server, a model, a
slow client — sends it before the wait, and so does one that never uses `db`
at all: the connection is taken for every service call, and as many such
waits as the pool has connections leave every other request, `Login`
included, waiting thirty seconds and refused. The demo's `OllamaQuery` gives
its connection back before it asks the model (Bugs10 NET-12).
The pool is a `SharedQueue` of open `DbConnection`s, which bounds the
requests inside the database at once to the pool's size; `lib/Database` asks
that a connection belong to one process at a time, and that is what the
queue enforces. A connection that is no longer alive (`DbConnection>>isAlive`)
when a request hands it back is closed, and the pool keeps a place for it
that the next `acquire` to draw it opens a connection for, or gives back
when the database is down, so the pool never shrinks; the hand-back is made
whole inside an `ensure:` block, where the VM puts off the errors it would
raise (Bugs10 SIDE-33) -- the question whether the connection is alive
included, and an error while it is asked counts the connection dead (Bugs11
NET-5): asked before the block, a refusal there left the connection lent to
nobody and the pool a connection smaller for good -- and `open` closes a
connection cut short on its way into the queue; and an `acquire` that has waited
`waitSeconds` (thirty) is refused with a `RestLogError` rather than left
waiting for ever. What an `acquire` draws from the queue goes back to it on
every way out but the one that hands it to the request, an `OutOfMemory`
raised at any send between the two included (Bugs10 SIDE-8): drawn and then lost there, a connection was in no queue
and no request, and at the pool's size of them every request waited its
thirty seconds and was refused. `stop` closes the listener and every kept-alive connection
waiting for its next request or still reading one (a request that begins
after the stop is not read, and one not yet read whole is not handled; one
in flight is answered with `Connection: close`), waits up to ten
seconds for the requests in flight (`stopWaitingAtMost:` takes another bound), and then
closes the pool for good: a connection still out in a request is closed when
that request hands it back, after its transaction is decided, and a request
that asks for one after the close is refused with `the server has stopped`
before its service runs. Login is required when the configuration says so, and
otherwise whenever there is a database — Kiss's rule.

The login check, when it is due, is a transaction of its own on a
connection of its own, committed before the service's connection is taken,
so a service begins holding no lock. That matters on SQLite, which locks
the whole file and whose transactions upgrade their locks: a transaction
that reads (a SHARED lock, held to its end) and then writes (RESERVED, then
EXCLUSIVE to commit) waits for every other reader to finish, and two
requests doing so at once wait on each other until the driver's busy
timeout — a hundred seconds by default — and one is refused `database is
locked`. So a service on SQLite writes in one statement, `update … where
id = ?` with the row count saying whether the row was there, or writes
before it reads, and never reads a row and then writes it back; the demo's
`Crud` and `Users` are written that way. A lone `UPDATE` takes its locks
together and lets them go while it waits, so a second writer waits for the
first one's commit and no longer. Give the connection string a busy timeout
that says how long that may be — the demo's is `Timeout=5000`, five
seconds. A record's first `insert` into a table on a connection reads the
catalogue first, to check its column names, and that read was a read in
exactly this sense: two users pressing Add at once after a start, each on a
connection that had not inserted into the table yet, and one was refused
(Bugs10 NET-13). A catalogue read that finds the transaction has run no
statement yet ends it when it is done, so the `INSERT` after it starts with
no lock held.

`lib/Rest-Server-Live-Tests`, in the `database-live` profile with the rest of
that kind, watches a row inserted by a request that returned stay and a row
inserted by a request that raised go.

## Startup

Kiss's `KissInit.groovy` has two static methods the container calls on the
way up: `init()` before the database is opened and `init2(db)` after, with
a connection — or null when there is no database. Here that is
`backend/Init.class.st`, optional, and two class-side messages
`RestServer>>start` sends if the file exists:

```smalltalk
Init class >> init: aRestServer
    "before anything is opened: a logout handler, an exemption, a setting read"
    aRestServer logoutHandler: [:user | ...].
    aRestServer allowWithoutAuthentication: 'services.Catalog' method: 'list'

Init class >> init2: aConnectionOrNil
    "once the pool is open and before the listener is: schema, seed rows"
    (aConnectionOrNil tableExists: 'users') ifFalse: [...]
```

`init2:` runs with a pooled connection in a transaction of its own,
committed when it returns and rolled back when it raises, and gets nil when
the server has no database. Either method raising **stops the start**: the
pool is closed again, nothing is listening, and the error reaches whoever
sent `start` — an application that could not initialise must not be taking
requests. A class that defines only one of the two is sent only that one.
A start that fails anywhere after the pool is opened — `init2:`, or the
listen itself, a port already in use — closes the pool again before the
error goes on, so a start retried in a workspace holds no more database
connections than one that never ran.
`RestServerTest` and `RestLiveTest` check all of it against
`tests/rest-init-backend`, including that a row written before `init2:`
raised is not there afterwards.

The demo's `Init` (`doc/WebDemo.md`) uses `init2:` to create its tables from
`schema.sqlite` the first time the server starts, which is why the demo has
no separate database step.

## What is shared, and what guards it

Kiss keeps its server state in static fields, some of them plain `HashSet`s
read by every request and written at startup on the assumption that startup
is over. Here every piece is an object with a lock, or immutable after start:

| | |
|---|---|
| the environment (what the configuration file said) | `Dictionary` under a `Mutex`, reads too |
| the methods allowed without a login | `Set` under a `Mutex` |
| the sessions (`RestUserCache`) | `Dictionary` under a `Mutex`; a purge process every minute |
| a user's own data (`RestUserData`) | its own `Mutex` |
| the loader | a `Mutex`, held across a load |
| the connections | a `SharedQueue` |
| `bootId` | written once at start |
| a request, a service instance | nobody's but the process serving it |

`HttpServer`'s own table of handlers is under a `Mutex` too, and its count of
open connections. Nothing in either package is a class variable written after
`initialize`.

## The HTTP server

`HttpServer` is HTTP/1.1 with what a JSON-RPC front end needs and nothing
else: `Content-Length` bodies (chunked is refused with 411, since a JSON-RPC
client always knows how long its document is), `Expect: 100-continue`
answered with `100 Continue` once the declared length is accepted (413 at once
when it is not, any other expectation 417), so curl and libcurl do not wait
a second before each large upload, keep-alive with an idle
timeout, multipart/form-data, and files under a document root for every path
no handler claims — `..` refused, a directory answering its `index.html`
(asked for without its trailing slash, a 301 to the path with it, so the
page's relative links resolve under it; a file asked for with a slash
after it is 404, and a final `/.` is that slash, as RFC 3986 reduces it), the content type by extension. Every reading is bounded: a line over 8,192
bytes, more than a hundred headers, a body over the limit (64 MB by default)
are refused before they are read — a `Content-Length` with more digits than
the limit is 413 by its digit count, before it is converted, and the body
still arriving after a refusal is read and thrown away before the close
(a lingering close: two seconds of silence, thirty in all), since closing
on unread bytes makes TCP reset the connection and a reset can destroy the
413 before an ordinary client reads it; a request not complete 120 seconds after
its first byte is cut off, a client that takes nothing of its reply for 30
seconds is dropped, and above 1,024 open connections the answer is 503 —
fewer where the process's descriptor limit, raised toward its hard limit at
start, would not leave room for the rest; and a connection the process has no
descriptor for is answered 503 too, by a descriptor kept spare for it
(`requestSeconds`, `writeSeconds` and `maxConnections` in `server.json`
change the three; a `maxConnections` past the descriptor limit is logged at
start). A connection's place in that count is given back however its
process ends, and however the accept that counted it ends before that
process runs (Bugs10 SIDE-8). A multipart boundary is 1 to 70 characters
(RFC 2046) and a body has at most 10,000 parts, each refused with 400 past
its limit, and the search for the boundary is linear in the body — it was
body × boundary, scanned before authentication, until Bugs6 NET-1. Kiss's
`SecurityHeadersFilter` headers are sent with every response.

**Framing is strict**, because the documented way to run this is behind a
reverse proxy and two parsers that divide the same bytes into different
messages is the whole of request smuggling. Each of these is 400: a line ended
by a bare line feed, a bare carriage return or a NUL anywhere in the request
line or a header line, a field name with whitespace in it (`Content-Length : 25`),
a second `Content-Length`, a `Content-Length` that is not all digits
(`5, 5`), and `Transfer-Encoding` together with `Content-Length`. A malformed
percent escape in the target — `%zz`, `%2`, a trailing `%` — is 400 as well,
rather than passed through as the characters that spell it. So is an HTTP/1.1
request with no `Host`, and a request with two (RFC 7230 §5.4): with two, a
proxy routing by one and the origin rule reading the other would disagree
about which host the request is for. So is a `Host` whose value is not a
host (RFC 9112 §3.2): the host is a name of letters, digits, `-`, `.`, `_`
and `~`, or an IP literal in brackets, with a port of 1 to 65535 or none,
so `x y`, `x/y` and `localhost:8080, evil` — what a front end that joins two
`Host` lines forwards — are refused, and an absolute-form target's
authority is held to the same rule. So is a request line that is not three
parts with one space between each, a method that is not a token (the method
is kept as sent: `get` is not `GET`), a version that is not `HTTP/` digit `.`
digit (a major version other than 1 is 505; `HTTP/1.9` is read as
HTTP/1.1, as RFC 9110 §2.5 says), and a target that does not begin with `/` unless it is in
absolute form or is the `*` of `OPTIONS *`. A target in absolute form —
`POST http://host:8001/rest HTTP/1.1` — is served by its path, and its
authority is the request's `Host`. A 405 says which methods are allowed
(`Allow: GET, HEAD` from the files, `Allow: POST` from `/rest`). A header sent on two lines is one value,
the lines joined by `, ` (`; ` for `Cookie`), so `Connection: close` on one
line and `keep-alive` on the next closes the connection. A `204` — every
preflight's answer — and any `1xx` or `304` reply carries neither
`Content-Length` nor a body.

**A header is one header.** A response header value holding a CR, an LF or a
NUL, and a header name holding whitespace or a colon, raise — so a handler that
copies request data into a `Location` or a `Set-Cookie` gets a 500 and a line on
standard error rather than a reply with headers of the client's choosing. A
reason phrase given to `HttpResponse>>reason:` is held to the same rule, since
it ends the status line. The refusal is deliberate: stripping the line ending would leave a redirect to a URL
the handler did not write, with nothing anywhere saying so. `Content-Length`,
`Transfer-Encoding` and `Connection` raise as well: the server writes those
three itself, and a handler's beside them made a reply with two lengths, or
one claiming chunks it did not have, which a client or a proxy must reject.

**A file must really be under the document root.** `..` is caught by reading
the path's segments; a symbolic link inside the root that points out of it is
not visible in the path at all, so the file's resolved name and the root's are
asked of the file system and compared, and anything outside is 403. The
file's name must be the root's or the root's followed by a separator, so that
`/srv/www` does not admit `/srv/www-old`; a root that already ends in its
separator -- `/` or `C:\`, the root of a file system -- admits every name
that resolves (Bugs10 SIDE-35: a root of `/` refused every file, the
character after it being a letter).

**A `HEAD` answers the length a `GET` would have.** The response is built
exactly as the `GET`'s and sent without its body.

One `Process` per connection, forked by the accept loop and picked up by
whichever worker is idle: that is the whole of the threading. The socket
reaches the process as a method argument, because `whileTrue:` is inlined and
a temporary declared in its body is one variable for every iteration — the
gate on the socket layer found a forked process reading the socket the next
iteration accepted.

**An error in the accept loop loses one connection, never the server**
(Bugs10 SIDE-15). The loop ends only when its listener is closed — a stop —
or is not the server's any more. A failed accept, and any other `Error`
raised in accepting a connection or handing it to its process — an
`OutOfMemory` beside requests that have filled the object table, most of
all — is that connection lost: its socket is closed and its place in the
count given back, a line goes to the log (`accept failed: ...` or
`accept loop: <class>: <text>`), and the loop goes round again after a
back-off that doubles from 10 ms to a second and is forgotten once a
connection is served. It caught only the accept's `NetError`, and an
`OutOfMemory` in handing a connection over ended the loop with the listener
still open: the server said it was running, the kernel's backlog took every
connection after it, and nothing ever read one.

**A start either starts whole or leaves nothing behind** (Bugs10 SIDE-30).
`start` makes the accept process itself, its first frame the loop's own
`on: Error do:`, so that the loop's handler is in place from the process's
first bytecode; the loop's `Delay` and blocks are made by `start`, where an
error is `start`'s. They were made in the new process, where an `OutOfMemory`
was nobody's to handle and ended it with the server running and nothing
accepting. And everything `start` does is inside a protection that gives back
what it took: an error after the server was running, at a line in the log,
left `start` raising with the server listening.

### Another port is another origin

Kiss's development layout serves the front end from its own static server on
port 8000 and expects the back end on 8001. To the browser those are two
origins, so it sends `Origin` with every request, a preflight `OPTIONS`
before a `POST` with a JSON body, and shows the page the reply only if the
response says the origin is allowed. Kiss gets that from Tomcat's
`CorsFilter`, set to `*` for development with a warning not to ship it.

The rule here is fixed, not configured — Blake's, 2026-08-26: **the same
host, on any port.** An `Origin` whose host equals the host of the request's
own `Host` header (port stripped, case ignored) is allowed and echoed back in
`Access-Control-Allow-Origin` — never `*` — with `Origin` added to its
`Vary` (to the handler's own list, when it set one); its
preflight is answered 204 with `Allow-Methods: POST, GET, OPTIONS`, the
headers it asked for, and a day's `Max-Age`, before any handler sees it. Any
other host gets its response with no such header, which is what makes the
browser withhold it from the page, and a 403 for its preflight. A request
with no `Origin` is served exactly as before. `index.js` builds the back-end
address from the page's own hostname, so the two name the same host by
construction; `localhost` and `127.0.0.1` are different names to the rule.
The scheme is not compared, because a page on `https:` calling `http:` is
stopped by the browser as mixed content before it arrives.
`HttpCodec class>>hostOf:` is the comparison; `HttpServerTest`'s origin
tests are the contract on the wire.

TLS is not here; put a reverse proxy in front. Server-sent events, which Kiss
has, are not here yet.

## Running it

```
./st2026 -bootstrap -profile profiles/st2026.profile -startup 'RestServer serve' -o server.im
./st2026 -serve server.im -workers 8 server.json
```

`server.json`:

```json
{ "port": 8080, "bindAddress": "0.0.0.0", "backendDirectory": "backend",
  "documentRoot": "frontend", "database": "DSN=shop;UID=app;PWD=secret",
  "requireAuthentication": true, "userInactiveSeconds": 3600,
  "maxSessions": 10000, "connectionPoolSize": 12, "keepAliveSeconds": 15,
  "requestSeconds": 120, "writeSeconds": 30, "maxConnections": 1024,
  "allowWithoutAuthentication": [ "services.Catalog:list" ] }
```

An `allowWithoutAuthentication` entry is `class:method`, the class named
either way a request may name it: `services.Catalog` and `services/Catalog`
are one class, so an exemption written with dots applies to the slashes the
Kiss front end sends.

`maxSessions` caps the users logged in at once (10,000); the three after
`keepAliveSeconds` are the HTTP server's limits above, and may be left out.
`maxJsonBytes` (8 MB by default) caps the JSON one request to `/rest` may
carry — the body, or the text fields of a multipart form, its files not
counted — and a larger request is answered 413 before any of it is parsed.
The document is parsed before the login is checked, because the session token
is inside it, and a document of small numbers is read at about 80 KB a
second, so this limit is what one request from anyone can cost a worker:
about a hundred seconds at the default. `maxRequestBytes` (64 MB) still
bounds the whole body, uploads included.

Every name in the file is also in `request environment`, so a service reads
its own settings from the same place. `RestServer class>>serve` starts the
server and stays up until `SIGINT` or `SIGTERM`. Then it closes the listener,
lets the requests in flight finish and be answered (`stopWaitingAtMost:`),
closes the database pool and quits with exit code 0. The wait is bounded by
the grace `-serve` gives an image that has been asked to stop — thirty
seconds, or `ST_STOP_GRACE_SECONDS` — less a second, and the log says how
many requests were still in flight if any were. A second signal stops the
process at once. The log is standard error, one line per event, timestamped;
any byte from a client that is not printable ASCII is written as `\xHH`, so
a request cannot forge a line of its own.

## Testing

| | where | what |
|---|---|---|
| `HttpRequestTest`, `HttpResponseTest` | `st2026` | the parser on text — more than a third of it refusals — and the writer |
| `HttpServerTest` | `st2026` | a server on the loopback interface driven by a client written on the raw socket |
| `RestServerTest` | `st2026` | the whole stack against `tests/rest-backend`: the envelope, sessions, uploads, a binary reply, error codes, a service edited and reloaded, sixteen calls at once |
| `RestLiveTest` | `database-live` | commit on return, rollback on raise, through SQLite |
| `tests/unit/test_parallel_rest.c` | `make test` | 31 workers, 62 native clients, 1,240 requests on kept-alive connections, the world stopped 3,000 times meanwhile; every sum checked, every worker seen |
| `HttpServerTest`'s origin tests | `st2026` | a preflight answered with no handler run, this host on another port echoed, another host given no permission |
| `WebDemoTest` | `st2026` | the demo without a database: Kiss's front end served by the browser's paths, `addNumbers`, an upload, the one-button REST Services screen, what the database screens say — the services spelt as the front end spells them, `services/…` |
| `WebDemoLiveTest` | `database-live` | the demo with SQLite: Kiss's user logging in with the hash Java made, the phone list and the users screen through a session, legacy passwords, a second start finding its tables |
| `HttpClientTest` | `st2026` | the client against `HttpServer` and against a listener of the test's own: chunked, to-the-close, 204, not HTTP, a body read by the line, https to a plain peer refused |
| `AnthropicTest`, `OpenAITest`, `OpenRouterTest`, `OllamaTest`, `LLMConversationTest`, `QdrantTest` | `st2026` | each service's wire against a listener that keeps every request: headers, bodies, streams, tool round trips, embeddings, errors — `doc/LLM.md` |
| `CryptoTest`, `Base64Test`, `PasswordHashTest`, `tests/unit/test_crypto.c` | `st2026`, `make test` | the published answers, and the Kiss hash |

### What the tests found

**The idle keep-alive test** found that Linux `close()` does not release a
descriptor another thread is blocked in `poll()` on — `doc/NETWORK.md` has
it — and, before that, that a timed wait must let the receive decide.

**The Tonel round trip** found that a bootstrapped image logged every method
compiled in it over the last one's source: 1983's `ReadWriteStream>>setToEnd`
goes to a `readLimit` that only `contents` ever raised. `sourceCodeAt:`
answered the last method compiled whatever it was asked for, in every test
run since the bootstrap was written.

**Ten connections at once**, run after Pharo's chronology tests, found that
the scheduler's list removal cleared a link's `nextLink` before the list had
taken hold of what it pointed at. A process in the middle of a list is held by
nothing but the link before it, so with three or more queued the second
one's only reference went, and releasing it released its next, and so on down
the chain: the list's new head named a freed object, and the scheduler later
resumed a `MethodContext`'s instruction pointer as a suspended context. It had
been there since the first commit; it needed a heap busy enough to reuse the
slots before the processes ran, which is what several hundred chronology
tests supplied. `set_active_context` now reports a non-context and stops
instead of dereferencing it.

**The 31-worker gate, with the collector forced along**, found that the
directory-listing primitive (command 3 of 131) made every name a String
first and the Array to hold them last, keeping the Strings meanwhile in a C
array with a count of zero. An allocation in this object memory can run a
full collection, which frees whatever no root reaches, and a C array is not
a root. `TonelSource reloadIfChanged:` lists the back-end directory on every
request, so 1,240 requests on 31 workers found the window: a listing came
back with a name that was no longer an object, the worker died inside the
loader's critical section, and every other request queued behind the lock
for ever. The Array is now made first and pushed on the stack — the pattern
`Smalltalk arguments` already used — and each String stored the moment it
exists; the ODBC column-describe primitive had the same shape and was fixed
with it.

**The same gate, once the listing was fixed**, still stopped one run in
three with every worker idle, the timer disarmed and 31 drivers asleep in
`Delay forMilliseconds: 5`: the Delay timing process — the one process every
worker runs in turn — had been freed while linked on a semaphore. Tracing its
reference count through every scheduling event found the count going down
by two on one switch and by one with no event at all. The decrement nobody
traced was the `Processor activeProcess` instance variable: one slot in one
object, written by every worker on every switch through `OM_store_pointer`,
which reads the old value, stores the new and releases the old as three
steps. Two workers switching at once both read the same old occupant and
both released it — one count lost, about once a minute on 31 workers — and
the value one of them stored in between was never released at all. The slot
is now exchanged atomically (`OM_exchange_pointer`), so each old value is
released once, by one worker. The same run showed a smaller hazard that
`-serve` cannot meet but the harness can: a worker whose run ends with a
nominee pending went home holding it; `SCHED_check_process_switch` no
longer drains or switches on a run that has ended, and `ST_interp_run` hands
a nominee back to its ready list on the way out.

**ThreadSanitizer over the same gates** reported two more: `someInstance`
walking the object table while other workers allocated into headers reused
in place (`Symbol rehash` does that walk; it is at a safepoint now), and the
Delay timer's once-init flag read by idle workers as a plain int (atomic
now). `doc/CONCURRENCY.md` has all of them.

**The same run under `pharo-weak`** found that the bootstrap resolved the
file-mode pool variables — `Read`, `Write`, `Shorten` — by reading a pool
`Dictionary`'s indexed part, which is where 1983's keeps its associations and
not where Pharo's does. Every profile that superseded `Dictionary` had a
`FileStream` that could not open a file, and no test in those profiles had
opened one.

## The demo

Kiss's demo application runs on all of this, under `demo/`: the back end in
Smalltalk (`demo/backend`, category `Web-Demo`), Kiss's own front end copied
whole (`demo/frontend`, one line stamped and the name on its pages changed,
`PROVENANCE.md` beside it), one
`RestServer` serving both from one port. `make demo-image`, then
`./st2026 -serve demo.im demo/server.json`, then `http://localhost:8080` and
`smalltalk` / `password`. The first start makes the database from Kiss's
`schema.sqlite` through the `Init` hook, and the user's stored password is
the PBKDF2 hash Java made, verified byte for byte by `lib/Crypto`.
`demo/README.md` is the guide; `doc/WebDemo.md` is the plan it was built
from, with every decision and everything the building found.

## Provenance

`lib/Rest-Server/PROVENANCE.md`. The protocol is Kiss's; the code is not a
translation of any file in it.
