# Http, TLS and sockets

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Http

- **On Windows a closing WebSocket often ends in a reset, not an EOF.** After a
  client's own `Close()` and after a server's `Stop()`, libsoup raised
  "Error receiving data: Se ha anulado una conexión..." into `OnError`;
  `testWebSocket` was red four runs in four there and green on Linux. An I/O
  error once a close frame has gone or come is the close and is not raised
  (`on_ws_error`); a protocol error still is. Windows also takes ~2 s to
  report a refused connect to a closed `127.0.0.1` port (it retries the SYN):
  a test that wants `Refused` gives it more than 2000 ms.
- **A port `Port: 0` gave is not yours after `Stop()`.** It is ephemeral, and
  on Windows every outgoing connection draws from the same range: inside the
  suite a restart on it was refused "already in use" now and then. Alone it
  never was -- straight away, a second later, after a 200, a 401 or a 403
  (2026-11-12) -- so it is not the runtime holding the port. **Do not "fix"
  `testHttpServer`'s TLS step with `srv.Port = 0`**: the steps after it ask
  the old port through `api`'s `BaseUrl`, and the step itself runs `python3`
  with no `Timeout` -- on Windows that can be the Store's stub, and the path
  had never run there because the restart always threw first. Tried, and the
  suite hung. `testNetwork`'s probe of a stopped
  server once answered `Error` instead of `Refused` in the suite and never in
  six runs alone, which may be the same port taken by another server; not
  proven.
- **A request body with no limit is a hole, and the declared length is the
  cheap half of the answer.** `Http.Server` flattened whatever arrived, so a
  body grew until the process died (R4 of the October audit). `MaxBody` is a
  property now -- 1 MiB when nothing is said, `0` for the explicit *no limit* --
  and both refusal points answer `413` with the limit in the body. **The check
  cannot live in the handler**: soup calls `soup_server_add_handler`'s callback
  only once the whole body is in memory, so the first version refused a 4 GB
  upload after holding it (twice, with the flatten). It is an *early* handler
  (`soup_server_add_early_handler`), which runs on the headers: a declared
  `Content-Length` past the limit gets its status there and soup then skips the
  body and sends no `100 Continue`; a chunked body is counted in `got-chunk`
  and, once past the limit, `soup_message_body_set_accumulate(FALSE)` stops it
  being kept -- the bytes are read and dropped, the handler answers `413` on the
  mark. Measured with `curl` against `MaxBody: 16` (RelWithDebInfo build): a
  300 MB chunked body took the process's peak to 621 MB before and leaves it at
  31 MB now, and `Content-Length: 4000000000` with `Expect: 100-continue` was
  told `100` before and `413` now. The handler never runs for either.
  `tests/widgets`' `HttpServer` holds
  the refusal and the property, and the check was taken out to watch it go
  red.
- **A download went to memory twice, and a blocking one died at 30 s.** The
  client read every answer with `send_and_read` into a `GBytes`, and
  `bta_bytes_new` copied that into the `Bytes` handed back: `examples/downloads`
  held a 4 GB image as 8 GB at the peak before `File.SaveBytes` wrote it, and
  its `GetWait` had no `Timeout`, so the default 30 s *of total length* cut any
  download longer than that. `SaveTo` (2026-11-16) takes the `Stream` road --
  `soup_session_send`, the headers, then decide -- and hands a 2xx to
  `HttpSave`, a chain of `read_bytes_async` / `write_all_async` into
  `<path>.<hex>.part` beside the destination, closed and `g_file_move`d over it
  at the end, deleted on any other end. Three decisions worth keeping:
  **`Timeout` is silence on that road** (`http_job_rearm`, `http_wait_arm`: the
  headers and every block arm the guard again), because a download's length is
  the line's business and a stall is the caller's; **the chain owns and frees
  itself**, and an owner that goes first only sets `orphan` and cancels -- the
  `HttpJob` can be freed by a `Stop` inside `Progress`, by teardown, or by its
  own delivery, and each completion asks before touching anything; and
  **`got-body-data` was not used**, though it would have been the smaller
  change: it is `SOUP_AVAILABLE_IN_3_4` and the build asks for no minimum.
  `Progress` is at most one call per 100 ms plus the last: a 4 GB file in 64 KiB
  blocks is 65,536 blocks, and each `this.Report` from a task is a hop to the
  window. A compressed answer's `Content-Length` is not the decoded size, so
  `total` is `-1` there. **The test's steps are guarded**: with the old runtime
  the first blocking download threw inside the chain, which hung the run to the
  suite's timeout instead of going red -- each step catches, and `File.Hash` of
  a file that is not there is read through `hashOf`, which does not throw. The
  `HttpSave` test is red in 22 assertions with the C taken out, and clean under
  ASan.
- **"cannot reach" is for a server that was not reached** (2026-11-29,
  `http_failure_text`). A status that arrived before the failure makes the
  sentence *'…' answered 200 and then stopped: …*, with `Status` set:
  examples/uptime said *cannot reach* of a local server streaming slower than
  its `Timeout`, which sends the reader to the network. And a `Wait`'s
  deadline said GLib's *the operation was cancelled* where the callback
  spelling said *timeout*; it says *timeout* now (`testHttpWait`, with a
  python server that sends its headers and ten bytes and then sleeps).
- **The grace of an expired deadline is counted in loop that was free**
  (`bta_deadline_waits`, `bta_util.c`; since 2026-12-30 one for `Http`,
  `Network.Reach`, `Socket` and `ServerSocket`, which had three). It was a clock,
  and a program busy in stretches with a turn of the loop between them spent it:
  with a `Timeout` of 100 ms and three stretches of 250, five answers of five
  already made were a `Timeout` in `Http` and in `Reach`; with eight of 150, in
  `Socket` too. **What is counted is the time the loop slept**, which a source that
  is never ready reads between its `prepare` and its `check`, plus 10 ms at most of
  each turn's work. The first version looked every 50 ms and took a look that was
  on time for a loop that had been free: stretches of 60 ms passed for it, and 3 of
  5 were lost in `Http` (and, most likely, three checks of CI's Windows the same day).
  The price is a mute server and a busy program: a `Timeout` of 100 ms in `Http`,
  0.6 s with the loop free, takes 3.4 s in turns of 60 ms and 8.3 in turns of 150.
- **A guard that expires is confirmed before it cancels** (`on_http_guard`).
  The guard and the reads it measures are sources of one main loop: a loop the
  program holds past the `Timeout` comes back to an expired guard *and* a block
  waiting in the socket, both ready, and GLib dispatched whichever came first in
  its list -- the guard, since the read is started after `Progress` returns.
  CI's runners lost `testHttpSave`'s `/slow` (a block every 100 ms, Timeout
  500 then) at random once the suite was busy; here it took two CPUs (`docker
  --cpus=2`, the `no-libxml` job's packages): 7 failures in 10 full runs, never
  alone. A trace of every arm, free and fire settled it: the guard dispatched
  70 ms past its own deadline, the loop having been held, with the stream's
  next block already sent. Now the first expiry queues a confirmation, and a
  block that arrives rearms the guard and removes it (0 in 12 runs). The last
  `HttpSave` step makes the race certain -- 800 ms of spinning in `Progress`
  against a Timeout of 300 -- and fails 3 in 3 without the confirmation.
  Rearming when a block *arrives* rather than once it is written was tried
  first, because the write goes through GIO's thread pool; it is right and
  stays, but alone it still lost 2 in 6.
  **The confirmation is a 500 ms timeout, and the first version was a
  `G_PRIORITY_DEFAULT_IDLE` source -- which an always-ready source starves.**
  A `Timer` of 0 ms keeps the loop from ever going idle, so the confirmation
  ran after the server's 3 s stall, the answer arrived, and the stalled
  download completed instead of timing out: CI's sanitizer run on `v0.4.0`
  (2026-11-20) failed exactly that way. Measured in a project with nothing else
  in it -- a 0 ms `Timer` and `/stall` with `Timeout` 500 finished with its
  100000 bytes, the same program with a 1 ms `Timer` timed out. The grace is a
  delay, not a priority; `HttpSave`'s `starved.bin` step keeps the 0 ms timer
  and fails on the idle revision. On 2026-12-25 Windows CI's full run lost
  `/slow` again at Timeout 500 under the suite's load; the route now sends four
  seconds of blocks against 2000 ms, and the handshake-timeout test gives its
  good client 2000 ms where it gave 400, so a held loop is not mistaken for
  silence. On 2026-12-26 Windows still lost `HttpSave`'s 800 ms held-loop step
  at Timeout 300: the 100 ms confirmation was not enough for Windows' loaded
  I/O completion after the loop returned, so the confirmation grace is 500 ms.
  The `starved.bin` stall still ends at 300 + 500 ms, and the held-loop step is
  the assertion that keeps it honest. **The server's stall has no clock since
  2026-12-29**: it was three seconds, a sanitized run held the loop past them,
  and the client came back to the rest of the file already there and rightly
  finished it. `/stall` is silent until the client hangs up; holding the loop
  for 4 s after the request fails the old one every time.
- **The client had no ceiling at all, on any road.** `send_and_read` filled
  a `GBytes` with whatever came, an error page was spliced whole into memory,
  and `GDataInputStream` grew a line with no newline until the process died --
  while `Socket`, `SerialPort`, `Gzip`, `Zip` and the server's `MaxBody` all
  had one. Every answer that goes to memory now goes through `HttpSave` in
  memory mode (`dest` NULL, `mem` filled, `max` checked per block, decoded):
  the buffered verbs, `Stream`'s and `SaveTo`'s error pages, and the `…Wait`
  spellings, so `send_and_read` is gone and every road is `send` and then a
  decision. `MaxSize` is 256 MiB unless asked and `0` is none (`MaxBody`'s
  spelling, not `Gzip`'s, where `0` is zero bytes and `Infinity` none -- the
  client takes `Infinity` as none too). A declared length past it is refused
  before a byte is read (`http_save_total`, which says -1 for a compressed
  answer, so the count catches those). **Two traps the change walked into**:
  soup ends a message, and its logger prints the response body, when the body
  stream is *closed* -- `send_and_read` did that before its callback, and with
  the chain the close came with the free, after `onDone`, so `Log: "body"`
  printed nothing in time (`testHttp`'s logger assertion went red); the chain
  closes `in` at EOF now, before anybody is told. And `Stream` cuts its own
  lines from 64 KiB blocks (`http_stream_lines`): `\n`, `\r\n` and a lone `\r`,
  with a `\r` that ends one block and a `\n` that opens the next counted once
  (`after_cr`), a `Stop()` inside `onLine` leaving the rest of the block unread
  so the next read answers `Cancelled` a turn later, and the last line handed
  over at EOF newline or not -- what `GDataInputStream` in `ANY` mode did, and
  what `testHttpSave`'s `/ends` route holds. **A test server left on its port
  by a run that was cut short answered the next run's probe** with the routes
  it had then: four assertions went red for routes that were not there.
  `testHttpSave` hands its server a per-run token and waits for that token
  back.
- **libsoup3 has no session `authenticate` signal, and connecting one is a
  `GLib-GObject-CRITICAL`, not a `NULL` or a no-op.** The plan assumed the
  soup2 shape; measured, the signal is in neither `soup-session.h` nor any
  other header (nor on `SoupAuthManager`, per `gi` introspection), and the
  replacement (`use_auth` off a challenge) is a second round trip. So `Auth`
  is Basic preemptive in the header -- the same bytes with no signal -- and a
  401 from anything else is answered. Check a signal exists (`g_signal_lookup`)
  before designing on the assumption that it does.
- **The two famous echo services sit on the Public Suffix List, where no
  cookie may live.** `httpbin.org` and `postman-echo.com` are both in
  `public_suffix_list.dat` (15291, 15294), so soup's jar -- like any
  PSL-respecting client -- refuses their `Set-Cookie`, and it looks exactly
  like a jar that never stores: manual `set_cookie` answers 0 while
  `localhost` answers 1. `httpbingo.org` is not listed, and
  `examples/http` keeps its login cookie against a server of its own on
  loopback, which needs no list at all. When cookies vanish only on one domain, read the list
  before reading the code.
- **Soup normalizes a request's dot-segments before the handler runs, so a
  `".."` refusal in a file server is dead code that teaches the wrong
  lesson.** `/a/../../x` arrives as `/x`, encoded or not -- measured with a
  probe echoing `req.Path` -- which means `Path.Join` under a root cannot
  escape it, and a test asserting the `400` fails. `examples/http`'s file half relies on
  the normalization and says so, instead of carrying a guard that never fires.
  The reference claimed the opposite for a while (`routing, Bytes, statuses,
  and the ".." refusal`), copied out of the plan that predated the
  measurement: a sentence describing a guard nobody wrote, sitting in the
  file people read to find out what the runtime does.
- **`Stop()` asks, it does not undo, and the answer still arrives.** A
  cancelled request calls back a turn of the loop later -- by which time the
  request that replaced it is already flying. A control that stays enabled
  (`examples/jokes`' category combo; the button cannot do it, since it
  disables itself) is used twice before the first answer lands, and the stale
  `Cancelled` overwrote what the live request was doing: the status read a
  failure with the button re-enabled while a good request was on its way.
  What makes a stale answer droppable is the handle each callback is handed
  as its second argument -- compare it against the one being waited for.
  Reproduced both ways against a 3 s server before it was believed: without
  the check the status showed `Cancelled` twice, with it never.
- **A listening server holds itself, till `Stop`** ([lifetimes.md](lifetimes.md#who-keeps-what-is-running)).
  It lived as long as its object until 2026-12-27: a `const` inside `Main` died
  with the return, before the first request ever arrived, and it looked exactly
  like `Start` never listened.
- **One feature instance on two sessions corrupts the heap on the way out.**
  A `SoupCookieJar` added to both of a client's sessions dies twice -- once
  per session finalizer -- and the crash lands in `soup_session_finalize`,
  pages away from the `add_feature` that caused it, with wrong answers (open
  gates, empty parts) as the first symptom. A `Wait` borrows the jar for the
  flight instead, which is exclusive by construction since a `Wait` freezes
  the loop every async flight is parked on.
- **Two argument splits reading the same object with two key lists is one
  call answering two ways.** `Http`'s async spelling decided "body or
  options?" by looking for seven names; the blocking one looked for six, and
  the one it lacked was `FollowRedirects` -- so `PostWait(url, {
  FollowRedirects: false })` serialized its own options and posted them as
  JSON, configuring nothing, with nothing saying so. It is one `static const`
  table now, read by both. Where the same question is answered twice, the
  answer is a table, not a second copy of the list.
- **A `Kind` matched on `err->message` is right only where it was written.**
  Three arms of `http_kind_for` compared English substrings (`"Connection
  refused"`, `"Name or service not known"`), which on a Spanish desktop match
  nothing -- and a `Kind` that is wrong only on some machines is worse than
  `Error`, because it looks reliable. The domain and the code say the same
  thing in every locale. The same function also called every error in soup's
  domain a `Redirect`, `ftp://` included.
- **`GDataInputStream`'s default newline is LF, and HTTP is a CRLF
  protocol.** `Exec` never had to know: a pipe ends its lines with `\n`. A
  conforming server-sent-event stream is allowed `\r\n`, so `Http.Stream`
  read with the default handed every line back with a carriage return still
  on the end of it -- `JSON.parse` failing on the last character, and the
  blank line that separates two events never comparing equal to `""`.
  `g_data_input_stream_set_newline_type(..., G_DATA_STREAM_NEWLINE_TYPE_ANY)`,
  the moment the reader is made. The test that catches it is `/crlf` in
  `testHttpStream`, and it exists because the LF-only feed passed happily.
- **`on_http_stream_line`'s `CANCELLED` branch is *not* `on_exec_line`'s**,
  and the two functions otherwise read as twins. In `Exec` a cancelled read
  means the teardown already freed the job, so the callback returns and says
  nothing. In `Http` only the guard and `Stop()` cancel: the job is alive and
  owes an answer, so that branch *delivers* `Timeout`/`Cancelled` like the
  buffered road. The teardown case is caught by `http_job_alive` instead --
  membership of `http_jobs`, checked first thing in every streaming
  completion, because a stream has a read armed on it for its whole life and
  the teardown frees jobs with those reads outstanding.
- **A stream is routinely stopped from inside its own line callback**, which
  is the `File.Watch` segfault again -- the line that says the turn ended is
  exactly where an application stops following. The `calling`/`dead` pair
  lives **inside `http_job_free`** and not at each caller: there are three
  callers already (both deliverers and the teardown) and a fourth added later
  would reopen it in silence. Coming off `http_jobs` before the mark is what
  keeps the teardown's `while (http_jobs)` terminating.
- **The next read is armed after the JS callback returns, not before**, and
  that is the whole of the back-pressure: one read outstanding at a time, so a
  slow handler slows the feed instead of queueing it. It is also why nothing
  needs a reassembly buffer -- `GDataInputStream` holds the partial line, the
  way it already does for `Exec`.
- **`HTTP_OPT_KEYS` was deliberately not touched.** Streaming is a verb
  (`Stream`) and not an option, so there is no new key to keep in step across
  the two argument splits, no rejection to invent in the seven `*Wait`
  spellings -- and, unlike an option, `tests/api.sh` can *see* it: the check
  reads member tables, so an option would have been the one large capability
  the documentation was not obliged to name.
- **`Stop` from inside a handler waits for the handler.** `Answer` fills the
  message in; soup sends it when the handler returns. Disconnecting during the
  dispatch -- `req.Answer(200, "bye"); srv.Stop();`, which is every `/shutdown`
  endpoint -- answered the client with a closed connection. The disconnect is
  an idle now, `Running` stays true until it runs (the port is still held,
  which is the truth about the socket). **What it waits for is its own
  server's** (`s->in_handler`, which keeps the struct through the call). The
  counter was global, "because it is decremented after a call that may have
  freed the server", and that cost every other server's traffic: a server
  stopped while another one's handler ran or another one's answer streamed
  stayed `Running`, its port held. `HttpServerStopOther` (2026-12-01) is red
  on the global counters.
  **The finaliser was a second door to the same disconnect**, and closing it took
  a deferred stop of its own and a struct that outlived its wrapper, each found
  by ASan as a use after free (2026-11-30). A listening server holds itself now,
  so a handler that lets go of the last name finalises nothing, and all of that
  went. `testHttpServerDropped`, `...DroppedQueued` and `...WebSocketDropped`
  walk the same roads. The rule it left: **a deferral written into a verb is
  owed by every other road to the same effect** -- or the road is closed.

## Proxies: one resolver, and Windows answers for itself

Every session that asks the system gets `bta_system_proxy_resolver()`
(`bta_proxy.c`): the shorthands' two sessions, a `Task`'s, a `WebSocket`'s, and
an `Http.Client` whose `Proxy` is `"default"`. **A `Socket` and `Network.Reach`
ask it too** (`bta_socket_client_new`; no other call makes a `GSocketClient`):
they were left on GIO's until 2026-12-30, so the first connection of a process on
Windows cost it the seconds below, longer than its deadline, and on every platform
one to `127.0.0.1` went through `ALL_PROXY` (`testSocketProxy`). Measured 2026-11-24, Windows 11,
MSYS2 UCRT64 (glib-networking 2.90.1, libproxy 0.5.12, libsoup3 3.8.1):

- **GIO's resolver cost every process's first request 2.4-3 s on Windows**,
  `127.0.0.1` included, and nothing after it. Both modules MSYS2 ships
  (`libproxy` 2774 ms, `gnome` 2415 ms) discover on their own when Windows'
  default *Automatically detect settings* is on (`DefaultConnectionSettings`
  flags `0x09`); `GIO_USE_PROXY_RESOLVER=dummy` was 14 ms, and
  `WinHttpGetProxyForUrl` with auto-detect 8 ms in a fresh process -- it asks
  the WinHTTP Auto-Proxy service, which keeps what detection found. The
  upstream half is
  [`UPSTREAM-windows-proxy-wpad.md`](../issues/UPSTREAM-windows-proxy-wpad.md).
- **The order on Windows**: the machine's own addresses direct; then
  `HTTP_PROXY`/`HTTPS_PROXY`/`ALL_PROXY` with `NO_PROXY` (curl's spelling: a
  comma list, `.example.com` and `example.com` alike, `*` for everything);
  then `WinHttpGetIEProxyConfigForCurrentUser` -- automatic detection or a PAC
  URL through `WinHttpGetProxyForUrl`, and if that cannot answer, the fixed
  `ProxyServer` with its `<local>`/wildcard bypass list; otherwise direct.
  Elsewhere only the loopback answer is ours, and GIO's default does the rest.
- **libsoup 3 reads a NULL resolver as *no proxy*** (its GIR: *If
  proxy_resolver is NULL then no proxies will be used*). `http_client_apply_session`
  passed NULL for `"default"` under a comment saying the opposite, so an
  `Http.Client` built with any option went direct whatever the system said,
  while one built with none -- whose apply never ran -- used GIO's default.
  Both get the resolver at birth now.
- **A refused connect to `127.0.0.1` still takes ~2 s on Windows**: that is
  Windows retrying the SYN, not the resolver (4811 ms before, 2017 ms after).
  It is what `LOOPBACK` in `tests/widgets` was written around.
- **The test runs in a child** (`testHttpProxy`): the variables are the
  process's and the tests overlap. Two servers -- the destination and a
  stand-in proxy that says it was one -- tell which way a request went. The
  user's registry is never written; `HTTP_PROXY` is how the fixed-proxy path
  is reached.

## Http.Server: what it does not do, and what was rejected

The stance is the client's and does not move: callbacks are canonical, and there
is no `Promise`, `async` or `fetch` to seat anything on. A request arrives as an
event with a handler; a deferred answer is `req.Hold()` (below) and WebSocket is
`Http.Server.WebSocket`.

- **CGI/WSGI shapes**: a process per request is `Exec`'s shape, not this one's,
  and anybody who wants it can already write it in the handler.
- **`GSocketService` and HTTP of our own**: reinventing soup, for the reason the
  client does not hand-roll over `GSocketClient` -- parsing, framing, keep-alive
  and chunked would be ours to get wrong.
- **A third-party QuickJS server module**: the client's door again, a second
  vocabulary plus `Promise` seating.
- **`Exec.Run(["python3", "-m", "http.server", …])`** was the workaround before, and
  is no API: no routing, no verbs answered on purpose, no status or headers
  chosen, a process per server.
- **Per-path `Add(path, handler)` registrations**: two registration vocabularies
  for one dispatch, soup's paths living in C while the decision lives in JS. One
  door -- a single `Request` handler dispatching on `req.Path`, the way events
  dispatch by name.

`Server` never spends `Client`'s names, and `Client` never spends its.

## A held request: `Hold`, and what a paused message cannot see

`req.Hold([timeout])` lets a handler return without the `500` and answer from
a callback later (audit R4). The message is paused with
`soup_server_message_pause` (libsoup 3.2; CI has 3.4) when the handler
returns unanswered -- **not at `Hold`**, so a `Hold` and an `Answer` in the
same handler need no pause at all -- and `HttpReqData` keeps our reference,
the deadline timer and a `disconnected` handler until `http_req_release`, the
one exit every ending goes through.

- **A paused message reads nothing, so a client that closes its end is not
  seen.** Measured: a client with a 150 ms `Timeout` gave up, and the late
  `Answer` still answered `true` -- soup notices only when it writes. What
  does end a held request is the deadline (`503`, *no answer within N ms*),
  the server stopping (`disconnected` fires for a paused message on
  `soup_server_disconnect`, measured), and the wrapper's finaliser (`500`).
  `Answer` says `false` for those, and `true` means *handed to the
  connection*.
- **A `Stop` after a late `Answer` waits for it**, the way it waits for a
  handler on the stack: unpaused messages are counted on **their own**
  `SoupServer` (`HTTP_LATE_COUNT`, as object data) until `finished` or
  `disconnected`, each message holding a reference to the server so the count
  outlives a finalised struct, and the stop idle looks again every 10 ms --
  also while the server's own handler is still on the stack, since an idle
  runs inside a nested loop too.
  Without it the `/shutdown`-answered-later case got *connection refused*
  (`HttpServerHold` goes red that way).
- **A test whose callback throws hangs instead of failing**: the chain ends
  with `waiting` owed. The first `HttpServerHold` hung the suite for ten
  minutes on an `until` whose condition threw on its second call; its
  callbacks catch and call `done` now.

## Tls on a client: the abort was ours, and the hole was the cache

`Http.Client`'s `Tls: { Ca, Cert }` shipped believing that **a second TLS
handshake in one process corrupts the heap** -- `malloc(): unaligned tcache chunk
detected`, `G_BOX_MAGIC` at teardown, `corrupted double-linked list` after a
`Stop()` -- "pre-existing, reproduced with a bare `Http.Client()`", and the suite
asserted no handshake at all because of it. All three were one line of the new
code: `http_on_accept_certificate` called `g_uri_unref` on what
`soup_message_get_uri` returns, which is **transfer none** -- the message's own
`GUri`, freed while soup still used it. A `GUri` is an atomic rc box, which is
the `G_BOX_MAGIC`. It only ran on the `Ca` road (a `Cert` pin returns before
reading the URI), which is why "twelve pinned handshakes" was always clean and
one `Ca` handshake against an *external* server was enough to abort.
**AddressSanitizer saw nothing** for the reason the arena note above gives for
`JSValue`s: glib's rc boxes recycle. Read the transfer annotation of every GLib
or soup getter you free; `get` usually lends.

**The reproducer's "Connection refused" was not TLS either.** Its server was a
`const` the remaining callbacks did not mention, so it was collected, and a
collected server disconnects -- the documented "a server lives as long as its
object", seen with gdb on `close()`: the listening descriptors closed from
`http_server_finalizer`. Held, every combination of plain and https, before and
after a `Stop()`/`Start()`, answers. Before believing a listener died, ask
whether its object did.

**And a review found the real hole: a resumed session is never verified.**
glib-networking caches the TLS sessions of a process by server, and a resumed
handshake presents no certificate, so `accept-certificate` never fires. A server
one client accepted with its `Ca` or `Cert` was then reachable by **every other
client in the process** -- a bare `Http.Client()` included, and one with a wrong
CA -- which is precisely the "accept-anything" this feature promises not to be.
Measured against Python's `ssl` (TLS 1.3 tickets by default), and gone against
the same server with `num_tickets = 0`. `http_tls_no_resume` turns
`session-resumption-enabled` off on the connections of a client that set `Tls`,
from `SoupMessage::network-event` at `TLS_HANDSHAKING`; the property is
glib-networking's (2.72+) and not in GIO's headers, so it is looked up first.
**`Http.Server` issues no tickets**, so the suite's own server cannot show this:
`tests/widgets`' `HttpServer` starts a `python3` https child for the one
assertion that can, and it is red with the call removed. The step now does
every handshake the feature needs -- a bare client refused, `Ca` and `Cert`
accepted, a wrong `Ca` and a wrong `Cert` refused, and a bare client after an
acceptance still refused.

**`Socket` had the same hole, and it was found by asking a second client.** It
wraps its own `GTlsClientConnection`, so the fix above never reached it: after
a socket accepted a server with its `Cert` or `Ca`, a `Tls: true` socket and a
bare `Http.Client()` were answered by that server too (2026-12-23, 200 with a
certificate nothing trusts). `on_connect` turns resumption off the same way. **A
third place that opens a TLS connection with a trust of its own has to do it as
well.**

**And a connection kept open skips the question altogether.** A client whose
`Tls` was set to `null`, or to another pin, went on being answered over the
pooled connection the old trust had accepted. Assigning `Tls` replaces the async
session (`http_client_drop_pool`); a request in flight ends on the old one, and
its reply sets no cookie, since a jar cannot be on two sessions. The `…Wait`
verbs never borrow a connection. **A test of this needs a server that keeps the
connection**: against Python's default HTTP/1.0 it passes with the bug in.

**What a redirect carries.** Measured on libsoup 3.6.6: `Authorization`, from
`Auth` or from a header, is dropped when the host *or the port* changes, and a
`Cookie` written in `Headers` went along to whatever host the redirect named,
from `https` to `http` as well. `http_guard_cookie` drops it on the message's
`restarted`, which runs with the new URI in place and before the jar writes its
own; `http` on 80 to `https` on 443 of one host keeps it. RFC 9110, 15.4, names
the two headers together.

## Network: what the monitor knows, measured

`Network` (`runtime/src/bta_network.c`) sits on `GNetworkMonitor`, and stage 0
of [docs/plans/network-plan.md](../plans/network-plan.md) is the evidence for
each rule below; read it before changing a level.

- **Every backend said FULL on a half-broken network** (one DNS server dead:
  `github.com` resolved, `example.com` did not). So `"Full"` is reported only
  where somebody checked: NetworkManager with `ConnectivityCheckEnabled`
  (read from NM itself over the system bus), or the portal inside a sandbox.
  Everything else with a route is `"Routed"`, and `Online` is `false` there.
- **On Windows that rule left `Online` false forever**: GLib's Win32 monitor
  is route-only. Windows' own check is NCSI, published by
  `INetworkListManager::GetConnectivity` (an `*_INTERNET` bit), so on Windows
  the Network List Manager answers before GLib -- `"Full"`, `"Local"` or
  `"None"` -- and GLib's answer stands only when COM cannot be asked. NCSI
  settling after a route change raises no GLib notice, so `OnChange` can miss
  that one step. The GUIDs are spelled in the file because the graphical host
  links no `libuuid`. Measured 2026-11-14 on Windows 11: `Full`/`true`. One
  question cost 2.3 ms of COM, so the answer is kept for a second
  (`net_win32_connectivity`, under a mutex for a `Task`); the public
  description of `OnChange` tells a program to poll on a `Timer`.
- **Force a backend with `GIO_USE_NETWORK_MONITOR`** (`networkmanager`,
  `netlink`, `base`) to see what each answers on the same machine. `portal` is
  refused outside a sandbox and falls back silently.
- **The portal backend's first read is false/LOCAL**, filled by an async
  `GetStatus` a few milliseconds later: `"Unknown"` until the first notify. A
  Flatpak without `--share=network` never gets an answer (GLib ignores the
  portal's signals then), so `/.flatpak-info` is read for `shared=network`, as
  GLib's private `glib_network_available_in_sandbox` does, and the answer is
  `"None"`.
- **Running a build inside Flatpak to check this**: the host binary needs the
  libraries of `io.github.getbintana.Hello`'s sandbox, which has no VTE and
  another libxml2 soname. A scratch build with both hidden (the `pkg-config`
  wrapper of [build-and-tools.md](build-and-tools.md)) runs there with
  `flatpak run --filesystem=<dir> --command=<binary> io.github.getbintana.Hello <project>`.
- **`Reach` is a real connection**, because the inherited `can_reach` (netlink
  and NM) is a route lookup that said yes to a host whose name did not
  resolve. Inside the sandbox the portal's `CanReach` is the road, and it
  answers *unreachable* for a name that does not exist.
- **`Probe` must not follow redirects**: the redirect is the answer. Put
  `FollowRedirects: true` back in it and `testNetwork` goes red on the portal
  rows.
- **A throw inside an `Http` callback does not end a console `main`.** The
  error is reported and the program goes on waiting for what it still owes --
  a listening `Http.Server` counts -- so a narrative chained through callbacks
  that throws halfway hangs until whoever runs it gives up (`tests/widgets`'
  `ExampleHttp` sat at its 30 s timeout with 7 of 13 lines). `examples/http`
  looks inside an answer only when its status was the expected one, and every
  path ends in `Application.Quit`.
- **A `Task` worker runs `rad.js` and has no `Network`**, and only the blocking
  `Http.*Wait` verbs -- each on a `SoupSession` of that thread; handed
  `this.Cancellable` last, `Stop` cancels the flight. The first
  `Network.Probe = …` stopped every worker at load, and the xlsx and task tests
  went red with *Network is not defined*; the asynchronous `Http` is not there
  because its source belongs to the main loop. Anything `rad.js` hangs on a C
  global is guarded with `typeof … !== "undefined"`.
- **Over HTTP/2 a cancel is seen only when the stream next has traffic.**
  libsoup's `soup_client_message_io_http2_run_until_read_async` (3.6.6, and
  still in 3.8.1) puts the `GCancellable` in a `GTask` and never connects to
  it; `soup_http2_message_data_check_status` asks `is_cancelled` only when a
  frame arrives for that stream. HTTP/1.1 polls with sources made on the
  cancellable and answers at once. Measured against
  `https://httpbin.org/delay/6`, cancelled at 1.5 s: HTTP/2 answers at 7.1 s,
  HTTP/1.1 at 1.5 s -- in a 20-line C program on libsoup alone, in `Http.GetWait`
  on the main thread and in a task, and in the callback `Http.Get` with `Stop()`
  or `{ Timeout }`. So every way of cancelling a flight (`Stop`, `Timeout`,
  a `Cancellable` argument, a task's `Stop`/`Timeout`/shared token) reports the right
  ending late, and a server that never answers is never left. **It is not ours
  to fix and we do not force HTTP/1.1**: the application opts in per request
  or per client with `Http1` (`soup_message_set_force_http1`), measured the
  same way -- a task stopped at 1.5 s ends at 1502 ms with it and 6889 ms
  without. The process-wide road is `SOUP_FORCE_HTTP1`, which libsoup reads
  once (`soup-connection-manager.c`, a `static`) at the first connection, so
  `Environment.Set` before the first request covers worker threads too.
  `bintana-docs` documents both in `Http.md#cancelling-over-http2`;
  `examples/downloads` uses `Http1`. The suite cannot assert the timing: its
  servers are local and speak HTTP/1.1. `soup_message_set_force_http1` is
  `SOUP_AVAILABLE_IN_3_4` and the build asks for no minimum, so it is behind
  `SOUP_CHECK_VERSION(3, 4, 0)`; below that, a request asking for `Http1` is
  refused naming `SOUP_FORCE_HTTP1` (exercised by forcing the check). Searched on
  2026-11-02: no libsoup issue or MR covers it; the nearest is #367 (*HTTP/2:
  Socket I/O timeout not reported to app*), the same `check_status` not being
  called. When an upstream report exists, link it here and in `Http.md`.
- **A timeout in a `tests/widgets` test is measured against the whole suite's
  blocking calls.** Tests run in order but their waits overlap, and later tests
  hold the main loop for seconds in `*Wait`; a connection that completed and a
  timeout that expired during the block are both ready afterwards, and the
  timeout was dispatched first. `testNetwork` passed alone and read `Timeout`
  on every row in the full run until its timeouts became a minute.

## A server's gate, and a handler that ends it

- **`Allow` and `MaxBody` are asked on each message's `got-headers`**
  (`on_server_headers`), which every server installs. `Allow` was in `on_server_request`, and a server with a `WebSocket` handler and no
  `Request` never registers that one: any peer was let in. A status set
  there ends the request before the handler and before the upgrade.
- **soup never calls an early handler where an auth domain covers the path**
  (3.6.6), whether the password was right or not. Both questions lived in one,
  so `Auth` switched them off: 200 MB against `MaxBody = 1000` took the server
  from 25 to 435 MB, with no password and with the right one, and a peer
  outside `Allow` opened a `WebSocket` with it (2026-12-26). The order now is
  `Allow` (`403`, with no `WWW-Authenticate`), `Auth` (`401`, which does not say
  the limit), `MaxBody` (`413`), and a refused body is read and not kept.
  `testHttpServerAuthGate` and `testHttpServerAuthBody` hold it. The message
  asks the `SoupServer` for its struct and does not carry it: every road that
  lets go of the server calls `http_server_disown`, since the headers may come
  after.
- **`on_server_websocket` counts itself in `in_handler`**, as the request does:
  a `WebSocket` handler may stop its server inside soup's own call. And `websocket_emit` and its callers take the context
  first: an `OnMessage` that stops the server leaves `self` as the last
  reference to the connection (`HttpServerWebSocketEnds`, red under ASan only).

## What a socket's handler changes under the runtime

- **A failure closes the connection it was about**, which the handler may have
  replaced: `OnError` that closes and connects again is what reconnecting looks
  like, and `socket_fail` then closed by state and took the new one down. Each
  `Connect` counts an `epoch`, and what comes back from an emit -- or from a TLS
  handshake started before it -- compares it first.
- **`Line = false` inside `OnLine` hands over what is buffered.** A header in
  lines and then a raw body arrive in one packet; the rest of it was dropped.
- **An accept that fails is tried again in 100 ms, and said once** until one gets
  in. Out of descriptors the connection is still waiting, so the listener is
  ready again at once: 74 569 `OnError` in 4 s, with the loop held. The retry's
  job holds the server, and `Stop` removes the source last, since that job may
  be its last reference.

## SerialPort

- **`GSerialPort` does not exist.** The transports plan named it as if it were
  a GIO class; GLib 2.88's headers and the upstream tree have no
  `gunixserialport.h`, and `docs.gtk.org/gio` has no `SerialPort`. A serial
  port on Unix is a tty, and the interface is the C library's `<termios.h>` --
  the one `stty` uses -- not a library to install. `libserialport` (sigrok)
  exists and wraps the same ioctls; it is a dependency this runtime did not
  need.
- **A serial read is not a message.** `OnData` hands the bytes one `read`
  returned; `Line: true` is the same buffer-and-split the socket does, with
  the same 1 MiB cap. A chunk is not a frame.
- **`O_NONBLOCK`, a write queue and `G_IO_OUT`.** A serial port can take fewer
  bytes than `write` was given, and `EAGAIN` is normal when the kernel buffer
  is full. `Write` queues a `GBytes`; the fd is drained by a second
  `GUnixFDSource` that exists only while the queue is non-empty. It is removed
  when the queue empties, or the level-triggered `G_IO_OUT` would spin.
- **The source holds the wrapper, as `UdpSocket` does.** The `GSource` is C
  data and holds no `JSValue`; `keep` is a strong reference while the port is
  open, and the source callback takes another for the length of a delivery (a
  handler may `Close`). `Close` removes the sources, closes the fd, and drops
  `keep` last -- freeing it can finalize the wrapper, and nothing reads the
  struct after it.
- **`tcgetattr` is the "is this a serial port" question.** `open` succeeds on
  `/dev/null`; `tcgetattr` answers `ENOTTY`, and `Open` says so. It is also why
  a pty is a real test of this code: it is a tty, and the same
  `tcgetattr`/`tcsetattr` path runs. The modem lines are what a pty cannot
  prove, and they are the by-hand half.
- **Mark/space parity and hardware flow control are compile-time.**
  `CMSPAR` and `CRTSCTS` are not on every Unix; `Open` refuses with a sentence
  when the platform's headers do not offer the bit, rather than opening with a
  different parity and no warning.
- **The Windows half is a different API.** `CreateFile`/`SetCommState`/
  overlapped I/O; the class exists there, its properties answer and a form
  loads, and `Open` says the half is not written. `Terminal` without VTE is
  the precedent.

## Sockets and ServerSocket

- **A TCP read is not a message.** `OnData` hands the bytes one `read`
  returned: two writes can arrive as one chunk and one write as two. The
  reference says so, and `Line: true` is the only framing the runtime does --
  it buffers and raises `OnLine` per `EndOfLine`. `socket_start_read` chooses
  the handler from `Line`: with line mode on, `OnData` alone never starts a
  read.
- **Every async operation owns a `JS_DupValue` of the wrapper.** The job is on
  `socket_jobs`, the reference is invisible to the collector, and it is freed
  on every exit -- the answer, the cancellation, the teardown. That is what
  makes the C struct safe under a completion; the finalizer runs only when
  nothing is in flight. A connected socket therefore keeps itself alive, and
  dropping the last JS reference is not what closes it -- `Close` is.
- **Closing from inside `OnLine` clears the line buffer.** The first version
  removed the measured range *after* the handler, and a handler that closed
  the socket made `socket_close_full` clear the `GByteArray` first, so
  `g_byte_array_remove_range` asserted (`index_ + length <= array->len`).
  Remove the range only while `state == SOCKET_CONNECTED`, re-checked after
  the call.
- **The server owns its connections, but not as JS references.** `clients` is
  a `GPtrArray` of `SocketData *`; a client that the program drops is
  collected and its finalizer removes it, and `Stop` closes the copy of the
  list. The client's `Server` property is the only JS reference, held by the
  client, so the server cannot be finalized while one of its connections is
  alive.
- **A Unix `Socket` connects through `g_socket_client_connect_async` and
  answers with `g_socket_client_connect_finish`.** There is no
  `connect_to_socket_address_async` in `GSocketClient` (the compiler said so);
  `connect_to_host_async`/`_finish` is the TCP road. `g_socket_listener_accept_finish`
  takes `(listener, result, source_object, error)`, not the other way round.
- **`Host: "local"` binds IPv4 loopback only**, through a
  `GInetSocketAddress` for `127.0.0.1`; `"any"` uses
  `g_socket_listener_add_inet_port`, or `add_any_inet_port` when the port is
  `0`. The chosen port is read back into `Port`.
- **A Unix socket file is ours to unlink.** `Stop` and the finalizer remove
  the path a `ServerSocket` created. What is already at the path when
  `Listen` starts is asked with `bta_unix_clear_stale`, the same as
  `Http.Server` (below): a stale socket goes, a live one and a file that is
  not a socket are refused and left. A refused `Listen` never set
  `owns_path`, so its finalizer does not unlink the other server's file.
- **A timeout in `tests/widgets` is measured against the whole suite's
  blocking calls.** The socket test passed alone with `Timeout: 3000` and
  connected into its own timeout in the full run: the test loop runs every
  synchronous test inside one `Form_Open` before the loop is back, so the
  completion and the guard were both ready and the guard was dispatched
  first. `testSockets` uses a minute, exactly as `testNetwork` does.
- **An accepted client needs a reference of its own, not only the server's
  list.** The list is `SocketData *` and `OnConnection` frees the local
  `JSValue` when it returns; the first version therefore finalized the client,
  which removed it from `Count`, and the program was left with a connection the
  server had already closed. Each accepted socket holds `keep`, a strong
  reference to its own wrapper; `Close` and `Stop` drop it last.
  **Neither `gc_mark` reports it** (2026-12-23). The server used to mark each
  `c->self`, a value its list never counted, and the collector died on the
  first server that only wrote (`JS_REF_COUNT(p) > 0`); and a `keep` that is
  reported is an ordinary cycle, so an open `UdpSocket`, `WebSocket` client or
  port nobody else held was collected, in silence. Unreported it is a root,
  which is what *an open connection keeps itself alive* means, and the live
  lists are what teardown closes them from. Freeing that reference can be what finalizes the
  wrapper, so `socket_close_full` clears `keep` **before** `JS_FreeValue` and
  touches nothing after it.
- **`g_socket_listener_close` before dropping the listener.** The accept in
  flight holds its own reference to the listener, so `g_clear_object` alone
  leaves the port bound until the cancellation is dispatched -- a `Listen`
  right after a `Stop` answered `address already in use`. Closing the listener
  releases the port at once; the completion then sees `s->listener` changed and
  ignores its connection.
- **`Stop` is re-entrant.** Closing a connection raises `OnClosed`, and that
  handler may call `Stop` or `Listen` again. `stopping` makes the nested `Stop`
  a no-op and refuses `Listen` with a sentence until the close sweep is done;
  without it the nested `Listen` started a new listener that the outer sweep
  then cleared, leaving `Listening` true with no socket behind it.
- **A bound `UdpSocket` holds itself alive, for the same reason a server does.**
  The `GSource` that watches the socket is C data and holds no `JSValue`; the
  first version let the wrapper be finalized while the port was still open, and
  the source then fired into freed memory. `keep` is a reference to the wrapper
  while `bound`, the source callback takes another for the length of the
  delivery (a handler may `Close`), and the close drops `keep` **after** the
  source and the socket are gone.
- **`Send` takes an IP address, not a name.** A resolver call on the loop is
  the freeze this file exists to avoid; `Socket` resolves because
  `GSocketClient` does it asynchronously. `UdpSocket.Send("x", "localhost", 1)`
  refuses with that sentence. A caller with a name resolves it where it can
  wait, or uses `Socket` for a stream.
- **A datagram is one `OnData`.** Unlike `Socket`, there is no line mode and no
  chunk arithmetic: `g_socket_receive_from` answers one datagram and `from` is
  its sender as `{ Host, Port }`; `Send(data, from)` is the reply. The local
  port is the one `Bind` read back, which is also what the peer sees as the
  source.
- **`GSocketClient`'s TLS is the system's store and nothing else.** It has
  `set_tls` and deprecated validation flags, but no database and no pinned
  certificate. The client therefore connects plain, wraps the
  `GSocketConnection` with `g_tls_client_connection_new`, sets the CA database
  there, and handshakes before `OnConnected` -- the same shape the server uses.
  A pinned certificate is accepted by setting validation flags to zero and
  comparing `g_tls_connection_get_peer_certificate` with
  `g_tls_certificate_is_same` after the handshake; the CA road leaves the
  library's own chain check on.
- **The connect timeout has to outlive the TCP connection.** It used to be
  removed in `on_connect`, before a TLS handshake could start, so a peer that
  accepted the socket and then said nothing left `Connect` waiting forever. It
  stays armed through the handshake and is removed when that finishes.
- **A TLS connection is two objects.** `SocketData` keeps the raw
  `GSocketConnection` for `LocalHost`/`RemoteHost` and a `GIOStream` for
  reading and writing; a plain socket has both pointing at the same connection
  (two references), a TLS one has the `GTlsClientConnection` or
  `GTlsServerConnection` on top. Closing closes and drops the stream, then the
  raw connection; the read and write jobs compare `src` against the streams,
  so a reconnect cannot accept an old completion.
- **`ServerSocket.Tls` wraps every accepted connection, not the listener.** The
  listener has no TLS of its own: `g_tls_server_connection_new` takes the
  accepted connection and a `GTlsCertificate`, the handshake is asynchronous,
  and the accept loop is re-armed before it finishes so one slow handshake does
  not stop the next client. `Stop` cancels the handshakes through the server's
  cancellable; their completions see `listening` false and drop the connection.
- **A handshake has a clock of its own** (`ServerSocket.Timeout`, 30 s): the
  cancellable is the server's, so ending one client by it would end them all.
  The guard shuts the raw socket and the handshake fails by itself; the job's
  flag is what makes the error a `"Timeout"` and not the backend's *does not
  speak TLS*.
- **Every deadline of a socket is confirmed before it acts**, as
  `on_http_guard`'s is: `Socket.Timeout`, `ServerSocket.Timeout`
  and `Network.Reach` (`bta_deadline_waits`). A loop held past the deadline finds it
  and the finished connection due in one turn, and the deadline went first. On
  the server the socket was shut and then handed over as connected, 27 of 61
  with the loop held for 150 ms; on the client thirty connections of thirty,
  already made, were a `Timeout`. CI's sanitizer found both, the machine being
  slow enough. **The first fix was a lower priority
  and it was wrong** (`ff9a6f50`, for a day): with a `Timer` of 0 ms in the
  program a mute client was never let go, which is what the note above already
  said about the idle. What it does not cover is a TLS client whose connection
  is made in the grace: its handshake has what is left of it.
- **An open connection holds itself, and a read in flight is not that.** A client
  `Socket` with no `OnData` starts no read, so nothing held it: collected while
  connected, with no `OnClosed` (`socket_hold`). It showed as a handshake that
  failed with `Tls` where a `Timeout` was due. The other half stands: **a socket
  nobody reads does not see its peer leave**, since the end arrives by reading.
- **`g_tls_file_database_new` takes two arguments**, the file and the error --
  not the `(path, NULL, &err)` shape the other constructors have. And the
  deprecated validation setter is reached with `g_object_set(tls,
  "validation-flags", 0, NULL)` so the build does not warn.
- **`Http.Server` can be a WebSocket-only listener.** `Start` requires
  `Request` **or** `WebSocket`; the early body guard and the HTTP handler are
  added only when `Request` is a function, so a WebSocket server has no HTTP
  route at all. `WebSocket` is the upgrade handler at `/`, which matches every
  path; the handler itself is the open event, and the socket it is handed
  already has `State: "Open"` and `Url` set to the path it arrived on.
- **An `Upgrade: websocket` the `Request` handler leaves unanswered is the
  WebSocket handler's.** soup runs the normal handler first, and Bintana used
  to answer an unanswered request `500` there, so the upgrade never reached
  the socket. Measured 2026-11-29 with a probe that set both: a `GET /ws`
  carrying `Upgrade: websocket` arrived at `Request`, and the client failed
  with `soup-websocket-error-quark 1`; `req.Hold()` did not help. Since
  2026-11-30 the unanswered upgrade is handed to `WebSocket`, while an answer
  (`401`, `404`, a page) still wins. Only the `websocket` token is offered:
  `h2c` and custom upgrades remain ordinary requests, and an unanswered one is
  still a `500`.
- **A refused upgrade says what the server answered.** soup reports it as
  `SOUP_WEBSOCKET_ERROR_NOT_WEBSOCKET`, which `bta_gerror_text` cannot name --
  it is linked into targets with no soup -- so the client's `OnError` said
  `soup-websocket-error-quark 1` for a `401`, a `404` and a `500` alike. The
  handshake message's status is read before it is dropped, and the error
  carries `Kind: "Handshake"`, `Status` and a sentence (`websocket_error_text`);
  a frame that breaks the protocol once open is `"Protocol"`.
- **The server-side `WebSocket` keeps the handshake's `Headers`, `Query` and
  `Origin`.** They are JSValues built from the `SoupServerMessage` before the
  handler runs, and are marked and freed with the rest. `WebSocketOrigin` and
  `WebSocketProtocols` are registration-time, so setting them while running is
  refused; `WebSocketKeepalive` is set per connection from the current value.
- **`Allow` takes CIDR blocks as well as exact addresses.** An entry with a
  `/` is a `GInetAddressMask` matched against `Remote`; an invalid mask is
  refused at assignment, with the entry named.
- **mTLS is two checks, not one.** The server's `tls-database` (from
  `ClientCA`) validates the client chain, and the message's
  `accept-certificate` must return true for `errors == 0`; without that handler
  libsoup asks for a certificate and then drops the connection after the
  handshake — a reset on the first request, not an HTTP error. The server
  connects the handler per `request-started` when a `ClientCA` is set. On the
  client, `Tls.ClientCert` is set at `TLS_HANDSHAKING`; `Tls.Cert` remains a
  pinned **server** certificate.
- **A Unix socket listener owns its file.** `SocketPath` binds and listens a
  `GSocket` and hands it to `soup_server_listen_socket`; `Url` reads
  `unix:<path>`; `Stop` and the finaliser unlink the file. Windows refuses at
  `Start`, and `SocketPath` is fixed before `Start` because the listener holds it.
- **`HttpServer.Url` ends with `/`; a path is concatenated, not joined.**
  `examples/dash` writes `${srv.Url}api/state`; `${srv.Url}/mcp` is
  `http://…//mcp`, and a handler that compares `req.Path` to `/mcp` answers
  `404 not here`. Measured by `lib/mcp` (2026-12-04); the library trims the
  slash and appends `/mcp` once.
- **A request's `Headers: { Host: … }` is what the server receives**, not
  the URL's host: soup sends the caller's `Host:` and still connects to the
  URL. That is how `tests/headless/projects/mcp` plays a DNS-rebound page
  against `127.0.0.1` without a resolver (`rebound.example:<port>`, refused by
  `lib/mcp`'s `Host` check; measured 2026-12-19). And the server's
  `req.Headers` names arrive lower-case, `host` and `origin` included.
- **What is at the path when it starts is asked, not guessed**
  (`bta_unix_clear_stale` in `bta_socket.c`, shared with `ServerSocket`). A
  live socket and a stale one look the same to `lstat`, but not to
  `connect`: one accepts, and the other is `ECONNREFUSED`, which is what a
  crashed server leaves -- and every `Start` after the crash said "address
  in use" until somebody deleted the file. The stale one is unlinked; a live
  one and a file that is not a socket are refused and left.
- **GLib cuts a Unix socket path that does not fit `sun_path` and says
  nothing** (107 bytes on Linux): a server bound somewhere other than its
  `SocketPath`, and a second one was told "address in use" about a file that
  did not exist. Found with a scratch directory's path, 2026-11-30.
  `Http.Server`, `Http.Client`, `Socket.Connect` and `ServerSocket.Listen`
  refuse the long path (`bta_unix_path_max`). Before that, a 120-byte
  `ServerSocket.Path` listened on a file of 103 bytes under `/tmp`, and
  when it was collected its finalizer unlinked the long name and left the
  short one there (measured 2026-11-30).
- **`Http.Client`'s `SocketPath` is soup's `remote-connectable`**, a
  construct-only session property: both sessions are born with a
  `GUnixSocketAddress`, every connection goes there, and the URL's host is
  only the `Host:` header. A proxy is never asked. A `GetWait` against an
  `Http.Server` in the same process hangs until its timeout, over a socket
  as over TCP: the server answers on the loop the Wait is blocking.
- **The server holds its WebSocket wrappers in a `GPtrArray` of `JSValue *`,
  not `JSValue`.** A `JSValue` is a struct, which `g_ptr_array_add` cannot
  take; the slot is allocated, duplicated, marked in `gc_mark`, and freed when
  the wrapper closes or the server stops. `http_server_free` and
  `http_server_finish_stop` both call `websocket_server_close_all`; without it
  a `Stop` left the connections open and the wrappers' references behind.
- **libsoup's WebSocket signals are not uniform.** `"message"` is
  `(gint type, GBytes *message)`, `"error"` is `(GError *)`, and `"closed"`
  has **no parameters** -- the close code and reason are read with
  `soup_websocket_connection_get_close_code/data` inside it. A handler that
  assumed a `code, data` signature would take the user data as the code.
- **A client connection keeps itself alive while it is connecting or open, and
  is counted in `bta_http_pending`.** `websocket_live` is what
  `bta_http_cleanup` closes at teardown, since a self-reference is invisible to
  the collector; a console `main` with an open WebSocket does not exit before
  the messages arrive. `Send` queues through
  `soup_websocket_connection_send_message`, whose `GBytes` is transfer none:
  the caller unrefs its own.
- **`Close` starts the close handshake and does not free the connection.** The
  `"closed"` signal is what releases `keep`, the connection and the server's
  array slot; freeing at `Close` would cut the frame that is still queued.
- **SMTP is a line protocol, so the client is JavaScript over `Socket`.**
  `SmtpClient` sets `Line: true`, `EndOfLine: "\r\n"`, walks greeting/EHLO/
  AUTH LOGIN/MAIL/RCPT/DATA/QUIT, and builds the MIME body itself. The DATA
  body is dot-stuffed (`.line` -> `..line`) and ends with `\r\n.\r\n`; a
  message with attachments is `multipart/mixed`, base64 wrapped at 76
  columns. A subject that is not printable ASCII is RFC 2047 encoded, in
  UTF-8 chunks of 45 bytes so no word passes 75 characters and no character
  is split. A reply timeout is armed on every line, so a server that accepts
  the socket and then says nothing is an error rather than a hang.
- **STARTTLS is refused, not half-done.** `Socket` is TLS from the first byte
  or plain; upgrading a live connection mid-stream is a different mechanism.
  `SmtpClient.Tls` accepts `"None"` and `"Tls"` (implicit, port 465) and
  refuses `"StartTls"` with a sentence until that road exists.
- **Credentials are not a `.form` property.** The `SmtpClient` part serialises
  `Host`, `Port`, `Tls`, `From` and `Timeout`; `User` and `Password` are
  getters/setters outside `static Properties`, set in `Form_Open` from
  `Settings` or `Keyring`. The fake server in `testSmtp` is a `ServerSocket`
  with the same line mode, plain and wrapped in `ServerSocket.Tls`.
- **libsoup's WebSocket limit is 128 KiB, both ways, and nothing said so**: a byte more was
  "broke the protocol" here and a broken pipe there. `MaxSize` sets it. A server's half may have
  a second one that cannot be set ([UPSTREAM-libsoup-websocket-128k](../issues/UPSTREAM-libsoup-websocket-128k.md)).
- **A `WebSocket` lets go of its connection before `OnClosed` runs**, or the `Open` in that
  handler is undone by the letting go. After `OnError` it asks `closed` again: the handler may
  be connecting already, and the `OnClosed` that follows is not that connection's.
- **libsoup drops a header it does not like and prints the value**: a line break in it, a
  space or a colon in the name, and `replace` has already taken the good one out. A key read
  from a file ended in a newline and the only sign was a 401. Every text on its way to a
  header goes through `http_header_cstring` or `http_headers_put`, which refuse it without
  quoting the value and put nothing until all of it is read (`HttpHeaderText`).
