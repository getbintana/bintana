# Media and the desktop

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Media

- **A playbin3 owns the sink it was given, so unref-ing after the set is a
  double free.** `g_object_set(playbin, "video-sink", sink)` takes the sink
  into one of its own bins, sinking the floating reference the factory gave --
  the `gst_bin_add` ownership, not a `gst_object_replace` one. The tutorial
  pattern of set-then-unref destroys the sink while the playbin still points
  at it, and the playbin's own finalizer then touches freed memory: two
  `GStreamer-CRITICAL`s (`set_state` on a non-element, `unref` past zero) at
  teardown, nothing while playing. Measured with a three-variant C probe
  (`/tmp` never kept it): flags-only finalises clean, flags+fakesink dies,
  and skipping the unref both lives and finalises the sink with the pipeline
  (weak-ref proved, so it is ownership and not a leak wearing a fix).
- **Teardown waits for NULL, capped, before the unref.** The state change is
  async, and finalising a playbin with one still in flight tears its children
  down under it. Two seconds, so a wedged network source cannot hold teardown
  hostage -- the same shape as every other guard here.
- **Length and seekability arrive after the first frame, not with it -- and
  the frame's own size after that.** `Playing` flips true while `Duration`
  still answers -1 and `Seekable` false; the demuxer has not seen the stream
  yet. A test asserting seekability the moment playback starts fails about one
  way in one; `until(Duration > 0)` first, and `until(SourceWidth > 0)` before
  measuring or saving a frame, because the paintable has nothing in it until
  something is decoded. The same async lag is why `Seek(0.2)` reads
  `Position 0` back on the next line.
- **A player that plays must hold its own JS object.** `function ding() {
  const a = new AudioPlayer(); a.Uri = "done.ogg"; a.Play(); }` played
  *nothing*: the local went out of scope, the refcount hit zero, and the
  finalizer stopped the pipeline -- while the reference documentation said a
  player left playing keeps the program alive. The keepalive is taken in
  `Play` and released at the end, at an error, and at `Pause`/`Stop`, and it
  is deliberately absent from `gc_mark`: it is the pipeline's claim on the
  object, and a cycle detector that could see it would collect exactly what it
  protects. It also closed a segfault -- an `OnEnded` that dropped the last
  reference freed the struct under the emit, and the next line read `m->ctx`
  (`list_del` on 0x0, in `bta_drain_jobs`).
  **A `Video` has no keepalive, so it had the same hole left open.** Its
  engine state is the picture's qdata, not a JS reference, and `media_on_eos`
  and `media_on_error` both ended in `media_drop_self(m)` -- written for the
  AudioPlayer, whose `self` keeps `m` alive across the emit. A handler that
  takes the Video out (`Vid_Ended() { this.Vid.Remove(); this.Vid =
  undefined; }`) finalised the widget, the qdata and `m` inside the emit, and
  the drop read freed memory: `heap-use-after-free` under build-asan, on both
  roads. Whether it is a video is read before the event and nothing after it
  touches `m` for one. `testVideoDroppedInHandler` runs the error road as a
  child, which needs no clip.
- **Never ask a pipeline whether it is playing.** `gst_element_get_state`
  with a zero timeout reads not-PLAYING during a flushing seek -- which is
  what `Loop` is -- and while a network stream refills. The console loop asks
  "is anything still owed an answer" 50 times a second, so a looping cue
  ended the program at a loop boundary, at random: a 0.3 s clip exited after
  2.5 s, 4.3 s and 4.6 s in three runs, and a 5.8 s clip once at 11.8 s and
  once not at all in 40 s. `Playing` is now what `Play` asked for, cleared by
  `Pause`, `Stop`, the end and an error -- one flag, and the same answer for
  JS and for the loop.
- **A `Stop` before the clip has started met two defects of GStreamer's**
  (2026-12-23): a deadlock between the main thread and a sink that asks it for a
  GL context, and an abort in the next `Play`. `engine_prime` and `engine_park`
  are the answers, and
  [the issue](../issues/UPSTREAM-gst-playsink-stopped-early.md) has the stacks,
  the numbers and what was rejected. **Whatever takes a playbin out of NULL calls
  `engine_prime` first**, and whatever takes it back goes through `engine_park`
  or `engine_teardown`. Measured with `ALSA_CONFIG_PATH` naming a file that says
  `pcm.!default { type null }`: with no sound server the third hang there, which
  is `libpipewire`'s, is mixed in with the other two. Since 2026-12-30
  `engine_prime` also takes the decodebin3 to PAUSED before the pipeline starts:
  playbin3 starts its source first, and on one processor data arrived before
  there was a decoder and the clip never began
  ([the issue](../issues/UPSTREAM-gst-playbin3-stuck-start.md), which also says why
  the older `playbin` is not the answer).
- **GStreamer is a runtime part, and neither host links it** (2026-11-29).
  `bta_media.c` builds three ways: `bintana-gui-media` (the engine with
  `Video`), `bintana-media` (the engine with `BTA_HEADLESS`: `Media`,
  elements, devices and `AudioPlayer`, no toolkit -- `MEDIA_VIDEO` guards the
  rest), and, linked into both hosts, the refusing half with no flag. The
  graphical host opens its part while the class table is assembled; the core
  opens its part on the first touch of `Media` or `AudioPlayer`
  (`bta_part_lazy`), with the refusing half as the fallback, so
  `Media.Available` answers false in both rather than throwing in one. Before
  this the core stubbed `Media` as an empty object and `tests/media.sh` could
  only name `bintana-gui`; now **both hosts pass all its checks**, and
  `examples/convert` is a `main` that converts audio like `ffmpeg -i`.
  Measured: `tests/media.sh` 75 checks in each host (78 with `Parts`); with the parts absent (a
  host copied to a scratch directory) both say `media is not installed:
  bintana[-gui]-media.so is in none of:` and the two paths. On Fedora
  `ldd bintana-gui` still lists libgstreamer -- through `libgtk-4.so.1`, whose
  own media backend links `gstplay`; `readelf -d` shows no GStreamer in the
  host's own `NEEDED`. Whether MSYS2's GTK does the same decides whether a
  Windows application without media still needs GStreamer's base DLLs; the
  plugins and the encoders they pull in are the parts' alone either way.
- **A signal with no arguments was dropped.** `elem_signal_marshal` returned
  for fewer than two parameter values -- the emitter plus one -- so
  `decodebin`'s `no-more-pads`, which carries only the emitter, subscribed
  without complaint and never ran. Found writing `examples/convert`, whose
  "this file has no sound" check waited on it and hung; `tests/media`'s
  `decodebin` scenario asserts it now, red with the old floor.
- **`Probe.Media` is a synchronous graph, and four things about one bit while
  it was written**: a `fakesink` per stream needs a `queue` before it or a
  two-stream file never prerolls; a `typefind` ahead of `parsebin` is pulled
  through and answers nothing; GStreamer's `container-format` and codec tags
  are translated prose (an MP3 was "Etiqueta ID3"), so a program gets this
  runtime's names instead; and a track's name is not the file's title. The
  evidence and the numbers are in [`docs/notes/probe.md`](../notes/probe.md).
- **A thumbnail is JavaScript over `Element.Seek`, not a C verb** (2026-11-30).
  A synchronous `Media.Frame` was written first and taken out before it was
  committed: the rule is a general piece the runtime lacks, and the piece was
  `Seek`. `lib/media`'s `Transcode` pauses, waits for the pipeline's
  `async-done`, seeks (flushing, **accurate** -- the keyframe before 10 s is
  not the frame at 10 s), waits again and plays; `pngenc snapshot=true` ends
  the stream after one frame, and it does so again after the flush (frames at
  0, 0.5 and 0.9 s of `tests/media/clip.webm` all differ). Three things it
  cost:
  - **A paused pipeline owed a `main` nothing**, so the program ended at the
    pause and the PNG was empty. `elem_set_state` now holds a pipeline asked
    `Paused` whose change is `ASYNC` until its own `async-done`
    (`hold_preroll`, released in `media_watch_cb` before the handlers, as an
    `eos` is), and `Seek` on a paused one holds it again. `tests/headless.sh`'s
    thumbnail goes red without it.
  - **A seek through a muxer breaks the file.** After the preroll a muxer has
    written its header, and a flushing seek -- sent from the top of a branch,
    since the pipeline's own is refused by the muxer -- throws it away: every
    WebM, MKV, MP4, Ogg and M4A came out unreadable, and only MP3, WAV and
    Opus (no muxer) whole. So `At` is a picture's and nothing else's, refused
    with a sentence for a sound or video output.
  - **GStreamer accepts a seek on a pipeline in Null** -- an empty one answered
    true -- and keeps it for a preroll that may never come. `Seek` refuses
    unless the wrapper was asked Paused or Playing.
- **An optional dependency may not break the *designer*.** Without GStreamer
  every `Video` getter threw, which sounds like the sqlite mold and is not:
  the property grid reads every value of the selected control and the
  serialiser reads them all again to save, so a runtime built without
  GStreamer could not draw, save or even *load* a form with a `Video` in it (a
  declared `Uri` is assigned like any other property, and the load died with a
  dialog). The rule the optional-dependency mold actually needs: the verbs
  refuse, the state is kept, the properties answer.
- **One surface, two engines.** `Video` and `AudioPlayer` are the same
  seventeen members over the same struct, so the accessors are written once
  and both `JSCFunctionListEntry` tables point at them -- the resolver answers
  for either (opaque first, then the picture's qdata). What differs by build
  is behind ten `engine_*` functions with a GStreamer version and a version
  that refuses. Written the other way it was 230 lines of accessor said twice
  and a 200-line stub saying it a third time.
- **`gst_init` is 6 ms warm and 573 ms cold**, measured with a three-line
  probe against a thrown-away registry, so it happens on first use and not in
  `bta_media_init`. It was a bill every program in the tree paid, the IDE
  included, for a feature most of them never call.
- **`Buffering` is a percentage of the queue's target, not of the download.**
  Held at PAUSED until it reads 100, a stream served *below* its own bitrate
  never starts at all -- the percentage sat at 1 for as long as it was
  watched. That is not the holding logic being wrong: `gst-launch` on the same
  URL does not reach the end either, because there is nothing there to play
  through. Served just *above* the bitrate, the same clip read 1, 2, 12, 22,
  ..., 81 and then started, and the picture ran to the end. Both measured
  against a local server throttled by hand, which is the only way to see any
  of this -- and worth rebuilding (`python3` + `time.sleep`) before touching
  the buffering path again. Two things that will waste an afternoon there: the
  throttling server must be threaded (a single-threaded one blocks on the
  probe connection souphttpsrc abandons, which looks exactly like a stream
  that never fills), and `pkill -f serve.py` kills the shell that is editing
  `serve.py`.
- **An event dispatched through a variable is an event nothing checks.**
  `media_emit(m, "Ended", ...)` calling `bta_emit(w, event, argc, argv)` was
  invisible to `tests/api/Check.js`, whose regex wants `bta_emit` beside a
  literal name -- so `Error` grew a second argument with nothing to notice
  that three documents said `Error(message)`. Both events are now emitted with
  their names spelled out at the call site.
- **A Video keeps its picture when the audio endpoint cannot open.** On a
  virtualized Windows session `wasapi2`, `wasapi` and `waveform` all failed
  with `GST_RESOURCE_ERROR_SETTINGS`, and `playbin3` reported that as the whole
  pipeline's error: the first clip played nothing. The bus handler now
  recognises an error whose source is an `audiosink-*`, rebuilds **once** with
  `audio-sink=fakesink` and the AUDIO flag off, and lets the video run silently.
  Measured on Windows 11 (2026-11-10): the Bunny clip that had failed read
  `POS=1.41 DUR=10.07` after the fallback. A second audio failure is reported
  as before, because then it is not the missing device.
- **The engine is playbin3 plus the paintable sink, and neither GstPlayer nor
  GtkVideo.** `GstPlayer` (`gstreamer-player-1.0`) is the deprecated API
  `GstPlay` replaces, and neither ships a GTK4 renderer -- both would still be
  handed a `gtk4paintablesink` through an adapter of our own, a dependency for
  no feature this surface uses. `GtkVideo` takes a `GFile` and nothing else:
  no RTSP URI, no digest credentials, no pipeline to tune. What a camera needs
  is `source-setup` into `rtspsrc`'s `user-id`/`user-pw`, which only a pipeline
  of our own has.

### The elements API (`Media.Element`)

Each of these was measured while building it, and each one shaped a rule.

- **`gst_element_get_bus` on a child answers the bin's *internal* bus.**
  `gst_element_get_bus(pipeline)` and `gst_pipeline_get_bus(pipeline)` are one
  object; a child's is a different one (`gst_bin_init` builds it,
  `gst_bin_add_func` distributes it), and a timed pop on it refuses the way a
  bus with no poll does -- while the application's bus answers
  `state-changed`. `Element.Bus` walks up to the first pipeline instead.
- **Adding an element to a bin unlinks its pads** -- "If the element's pads
  are linked to other pads, the pads will be unlinked before the element is
  added to the bin", its documentation. So the order is `Add` then `Link`, and
  `Link` refuses two elements that do not share a parent rather than making a
  link the next `Add` throws away in silence.
- **A child added to a PLAYING pipeline stays in NULL** until
  `gst_element_sync_state_with_parent` -- `gst_bin_add` leaves it to the
  caller -- which `Element.Add` calls for it. Measured right after the add, and
  reaching PLAYING with data linked.
- **A pipeline set to NULL without EOS leaves a writer's placeholders.** A
  one-second `wavenc` run wrote 360 kB whose header fields said ~2 GiB
  (`0x7FFFFFE4`) in both sizes; with `Eos()` first they are exact. `Eos` exists
  because of that, and `gst-launch-1.0` carries `-e` for the same reason.
- **An asynchronous-only signal delivery loses `pad-added`.** Measured in C
  and in the runtime: the emitting thread pushes into the pad before the main
  loop gets there, and `wavparse` stops with "streaming stopped, reason
  not-linked". The marshal runs the handler *inline* when the emission is
  already on the main thread, and otherwise queues it and **blocks the
  emitting thread** until it has run -- capped at two seconds, after which it
  runs late. `source-setup` cannot be deferred either, for the credentials'
  sake.
  **Except inside a teardown the runtime started**: `elem_teardown` runs
  from the finaliser, and taking a pipeline to Null there makes a
  `decodebin` emit `pad-removed` on the main thread. Delivered inline, the
  handler ran inside the QuickJS finaliser, and one that allocated (two
  thousand small objects) segfaulted right after the EOS that let go of the
  pipeline. `media_no_inline` counts those C-initiated state changes and
  unrefs (the teardown, a Bus's last reference to its pipeline, the error
  accounting), and a main-thread emission inside one is queued and not
  waited for. `tests/media`'s `removedInTeardown` crashes without it.
- **The closure owns a reference to its subscription.** A
  `g_signal_handler_disconnect` on the main thread does not wait for an
  emission another thread is already running, and the marshal read
  `closure->data` before taking its own reference -- a decodebin announcing
  two streams from two threads, the first handler unsubscribing, was a
  use-after-free in the second's prologue. The count is the table's, the
  closure's (dropped by a finalize notifier: GLib holds the closure across
  every invocation) and one per delivery, and the detached check and the
  delivery's reference are one step under `media_sig_mutex`.
- **One watch per bus, because bus sources consume what they see.** Two
  `gst_bus_add_watch` calls on one bus *split* the messages -- a program
  subscribed to `eos` missed it every other run, which is how it was found.
  `media_watches` keeps one source per bus, with the playing elements and the
  `Bus` wrappers as its listeners.
  **The dispatch walks a copy, each wrapper held.** `pipe.Bus` is a new
  wrapper per read, so one bus has several, and a handler that took
  *another* one off (`b3.On("eos", null)`) unlinked the very link the walk
  had read as its next: a segfault under `MALLOC_PERTURB_`. And an element
  answered by an EOS leaves the watch after the handlers only if none of them
  played it again -- an `eos` handler that restarted the pipeline was taken
  out for good, its next EOS answered nothing, and a console program never
  ended (`busDrop` and `restart` in `tests/media`).
- **`GstState` numbers VOID_PENDING 0 and NULL 1**, so the four words are not
  a dense array from zero; `MEDIA_STATES` is indexed by the enum itself, after
  a `State` getter answered "Ready" for `"Null"`.
- **A subscription is a claim on the element's life -- held by the
  pipeline's wrapper, not by nobody.** A `decodebin` in a local variable is
  collected the moment the function that built the graph returns -- its
  `pad-added` subscription with it -- and the pad is never linked; so `On`
  (and `Bus.On`) holds the wrapper. The first version held it from C,
  invisible to the collector, until the last handler was taken off, which no
  program does: every recording of `examples/recorder` left its Bus
  wrappers, its bus and watch (two descriptors) and the form its handlers
  named, for the life of the process -- 20 pipelines, 40 descriptors. Now the
  claim (`MediaClaim`) is held by a live wrapper of the element's pipeline,
  which *marks* it: the subscription lives while the pipeline plays (its
  play keepalive) or the program holds it, and the cycle a handler naming
  `pipe` makes is one the collector breaks. An element in no pipeline holds
  its own claim until `Add` hands it over; a pipeline's own handlers need no
  claim at all. The pipeline's finaliser lets its claims go *first*, so its
  children are finalised before it is taken to Null under them.
  `subscriptionsGo` in `tests/media` counts the descriptors.
- **`Set` validates against the spec before it sets.** `g_object_set_property`
  answers a value outside the range with a GLib-CRITICAL and keeps the old one
  (`volume` set to 20 read back 1); `g_param_value_validate` first makes it a
  RangeError. A `guint` goes through a number, not `bta_to_int` (3e9 is a
  legal `max-size-bytes`), and a construct-only property in the table of
  `Media.Element` goes into `gst_element_factory_create_with_properties`
  (1.20; CI has 1.24) -- the refusal of `Set` had pointed there while the
  table refused it the same way. A signal's parameter types carry
  `G_SIGNAL_TYPE_STATIC_SCOPE` when declared with it (typefind's
  `have-type`), and are masked before they are compared.
- **`gst_util_set_object_arg` silently returns**, and `gst_value_serialize` is
  not its inverse (caps come back escaped in the launch form, flags as the
  long name). `Set`/`Get` borrow the *syntax* (`ball`, `tcp+udp`, `30/1`) and
  build the text themselves; every conversion it cannot make is a sentence.
- **`level` has no signal left, only messages -- and `element` is the ninth
  bus kind because of it.** Measured on GStreamer 1.28: `gst-inspect-1.0
  level` lists no signals and `gi` answers "unknown signal name: level";
  `decodebin`'s signals still print, so it is the element, not the tool. The
  numbers arrive the modern way instead -- one `element` message per
  `interval` (100 ms by default), `rms`/`peak`/`decay` as `GValueArray` of dB
  doubles, one per channel. `Bus.On` dispatched eight message kinds and
  dropped `element` at its `default: return`; the recorder's meter is why it
  is the ninth, `handler(name, fields)` with the structure's name and its
  fields as one object -- numbers, strings, booleans and arrays of numbers,
  and a field this surface carries no value for is left out rather than
  guessed at. `tests/media`'s `levels` scenario holds it to two channels'
  peaks in dB.
- **`textoverlay` is in the pango plugin, packaged as `gstreamer1.0-x` on
  Debian and Ubuntu -- not in `plugins-base` beside `videotestsrc` and
  `audiotestsrc`.** The media test's first conversion builds it, so a runner
  with only base and good stops there with "there is no element type
  'textoverlay'" (CI, 2026-11-15); the elements test needs all three packages.
- **GStreamer 1.24's `wavenc` writes the `data` chunk's size 12 bytes short.**
  Measured with no Bintana in it -- `gst-launch-1.0 audiotestsrc
  num-buffers=1000 ! audioconvert ! wavenc ! filesink` on 1.24.2 gives 8192000
  where the data is 8192012 -- and exact on 1.28. The RIFF size is right on
  both, so the file was finalized. `tests/media`'s recorder accepts the 12 and
  prints a note naming the encoder, because the check is about the EOS
  ordering and not about wavenc's arithmetic.

#### What was rejected, and what waits for a caller

Rejected while designing it, so they are not proposed again:

- **`gst_parse_launch`** (`Media.Launch("rtspsrc location=… ! …")`): the
  source a description builds cannot be reached before it starts, which is
  where `source-setup` sets credentials; a parse error can come back as a
  `GError` *and* an element; and there is nothing to subscribe to until it
  runs. Reopen it for an application that wants a pipeline pasted from a
  manual.
- **A generic GObject bridge** (boxed types, object properties, signals with
  returns, `notify::`): bigger than the four verbs.
- **Deferred linking** (remember a failed `Link`, retry it on the first
  `pad-added`): it cannot tell two pads apart, and it hides the decision the
  signal exists to make.
- **A class per element kind** (`Camera`, `Tee`): it does not scale to 1168
  names, and the names are what a program wants to type.

Deliberately absent, each with what reopens it:

- **`Element.Remove`, releasing pads, `Unlink`**: a program that takes a branch
  out of a running graph; `Remove` owes its own measurement of what the bin
  does to the child's state.
- **`Element.Request(template)`**: a graph with several request pads whose
  order the program has to choose (`Link` already asks for one when it needs
  one).
- **The other bus messages** (`tag`, `duration-changed`, `progress`,
  `stream-start`, `latency`, `qos`, and a subscription to all): a program that
  shows now-playing metadata or a progress bar from the bus.
- **Object-valued `Get`/`Set`**: another object a program has to hold
  (`Video.Attach` wires the paintable without it).
- **Events other than `Eos`** (seek, flush, gap): a caller that seeks a
  pipeline it built; the players' `Seek` answers playback.
- **Discovery** (`Media.Elements(filter)`, factory metadata, an element's
  property list): a program that offers a list rather than naming an element.
- **Two handlers for one name**: `On` replaces; a case that wants two
  listeners.
- **A construct-only property**: `Media.Element` applies its table after the
  make; `gst_element_factory_make_with_properties` (GStreamer 1.20) is the
  answer when a caller needs one.

### Cameras: `Media.Devices` and `Video.Attach`

Windows.Media.Capture was the model asked about (2026-11-11): a device list,
a preview, a photo, a recording. What it took here was two pieces, and the
rest is JavaScript over the elements API.

- **On Linux a camera already was a `Uri`.** `playbin3` takes
  `v4l2:///dev/video0` (v4l2src is a URI handler), and a `Video` played the
  desk's camera at 1920x1080 with `Duration` -1 and `Seekable` false, and
  `Save` wrote the frame. That is Linux only -- the Windows and macOS sources
  register no URI scheme -- and it bypasses PipeWire, so a Flatpak needs
  `--device=all` for it.
- **A device monitor only probed answers each device once per provider.**
  `gst_device_monitor_get_devices` on a monitor never started asked
  PipeWire, V4L2, PulseAudio and ALSA each for themselves: 2 cameras where
  there is 1 (`pipewiresrc` and `v4l2src`), 13 microphones where there are 3.
  Started, the providers' `hidden-providers` apply (PipeWire hides the rest)
  and the answer is 1 and 3. `Media.Devices` starts, asks and stops;
  `tests/media`'s "each device once" goes red without the start (measured).
- **No filter is not "every device".** With none, PipeWire also lists each
  application's open stream (`Stream/Output/Audio`, mostly named `unknown`),
  which the de-duplication check caught as two identical rows. No argument
  is the three classes a person chooses from: `Video/Source`,
  `Audio/Source`, `Audio/Sink`.
- **It costs a probe each time**: 16 ms for the sinks, 30 for the
  microphones, 105 for the camera (PipeWire's round trip) and about 220 for
  all three on this desk. Nothing is cached, because a device plugged in
  since is the reason to ask again; the description says to ask on a button.
- **`Attach` is a method, not a property**, because the serialiser saves
  every accessor with a getter and a setter, and an `Element` in a `.form`
  means nothing. It hands the GtkPicture the sink's `paintable` and holds
  **nothing else** -- not the element, not a JSValue -- so there is no
  `gc_mark` to add and no lifetime to get wrong: the pipeline dropped, the
  paintable keeps its last frame. Everything is checked before the Video's
  own playbin is parked, so a refused `Attach` leaves it playing.
- **The picture has one owner at a time, so `Play` takes it back.** A playbin
  built before the `Attach` had set its own paintable once, at
  construction; without `video_reclaim` a `Play` after an `Attach` ran the
  Video's clip into a sink nobody shows, and `testMediaAttach` waited for
  160-wide frames that never came (red, measured).
- **A camera's larger sizes are often JPEG only.** This desk's
  (`Integrated Camera`, uvcvideo) offers 1920x1080 at 30 fps as
  `image/jpeg` and as raw YUYV only at 5 fps, so a preview is `decodebin`
  and not a bare `videoconvert`; `Device.Modes` is where a program reads
  that. The documented example's shape (`decodebin` with `pad-added`, then
  `Attach`) was run against `videotestsrc ! jpegenc`, not the camera:
  turning a person's camera on for a test needs their say-so.
- **`examples/camera` is the whole form**: the list, `bestCaps` over
  `Modes`, a preview, `Save` as the photograph, and a recording through a
  `tee` into VP8 and Opus in WebM. Recording *rebuilds* the pipeline with
  the second branch instead of adding it to the running tee, which needs pad
  probes this surface does not carry -- the preview blinks at Record and at
  Stop. `vp8enc` needs `deadline` 1 (real time) or it falls behind a
  camera. It was run on Xvfb from a copy whose device list was a stand-in
  over `videotestsrc` and whose microphone was `audiotestsrc`: 2.5 s of VP8
  and 48 kHz Opus, a duration in the file (the `Eos` wrote the index), the
  preview back after; and with no device at all, "No camera found." and
  every control off. The example carries no test pattern of its own -- a
  fake row in a list of cameras is the kind of thing that gets copied.


## Desktop integration

- **A `.desktop` entry's `Exec` is quoted twice, and the outer layer is not the
  one you think.** `Exec` has a quoting of its own -- every argument in double
  quotes, with `"`, `` ` ``, `$` and `\` escaped inside them, and `%` doubled
  because a single one is the format's field-code marker (`%f`, `%u`) -- and all
  of *that* is a string value in a key file, which escapes the backslashes again
  on the way out. So the file a hand-written command produces is either rejected
  by `desktop-file-validate` (`contains a non-escaped character '$' in a quote,
  but it should be escaped with two backslashes`) or accepted and splits the
  argument in two at launch. **The parser to test against is `gio launch`**, a
  real `GDesktopAppInfo` and the same road a menu takes; `desktop-file-validate`
  is the other half, and it only checks the file. `Desktop.Entries.ExecLine(argv)`
  is that whole job, and `tests/widgets` (`Desktop`) installs an entry, launches
  it with `gio` and reads the arguments back -- space, `%`, `"`, `$`, `\` and an
  accent in one command. Writing the string by hand in JS is the regression to
  watch for, and it is the build-another-parser mistake this file keeps warning
  about.
- **A generated menu entry is a file a test can leave in somebody's menu.**
  `tests/ide`'s `apps` phase installs a real `.desktop` under
  `$XDG_DATA_HOME/applications`, which without care is the developer's own menu
  -- surviving the run as an entry for a project in `/tmp`. The runner points
  `XDG_DATA_HOME` at a scratch directory (`bta-suite-<pid>/data`) for exactly
  this, and the test still removes what it installs, because `tests/try.sh` has
  no runner to isolate it.
- **`GKeyFile` drops the translations the desktop does not speak, unless it is
  told not to.** Without `G_KEY_FILE_KEEP_TRANSLATIONS`, a `Key[locale]` is
  kept only when the locale is one of `g_get_language_names()`'s -- so
  `Name[es]` is a key on a desktop set to Spanish and is **not** on one set to
  English, and `Desktop.Entries.Read` lost every translation on CI's `C` locale
  while passing in `es_AR` here. A read-and-write-back is how a file loses what
  nobody looked at, and this one is invisible where it is written: any
  `GKeyFile` a program means to write back loads with the flag. Caught by the
  first CI run that got as far as the suite (`tests/widgets`'s `Desktop`).
- **`GtkUriLauncher` goes through the OpenURI portal outside a sandbox too**
  (GTK 4.22.5 here), so a test that calls `Desktop.OpenUri` -- or
  `Desktop.OpenFile`, which is `GtkFileLauncher` -- reaches the **person's own
  desktop**: the suite shared the user's session bus (until the runner gave
  each project an empty one, 2026-12-01), and the portal behind it draws its chooser on the session's display, not on the Xvfb. Measured by
  running a probe under a private `dbus-run-session` started outside `try.sh`:
  `xdg-desktop-portal-gtk` was activated with the shell's `DISPLAY=:0.0` and
  tried to put an application chooser there. `GDK_DEBUG=no-portals` sends GTK
  to `g_app_info_launch_default_for_uri_async` instead. `testDesktopOpenUri`
  runs its launch in a child with that, **no session bus at all**
  (`DBUS_SESSION_BUS_ADDRESS` at a socket that is not there, so no portal is
  reachable even by a GTK that stopped reading the flag), and `XDG_DATA_HOME`/
  `XDG_CONFIG_HOME` of its own whose only handler for `x-scheme-handler/
  bta-uri-probe` is a script that writes down its argument. A real `https:` is
  never launched by the suite. The same holds for `Document.follow` in the
  IDE, which only logs an address because `tests/ide` follows
  `https://example.org` through it.
- **`Desktop.OpenFile` from the suite's own process opened the person's
  editor**, the paragraph above notwithstanding: `testFileInfo` handed
  `WidgetsForm.js` to it, from the process that shares their bus, and GNOME
  Builder was D-Bus-activated on their screen at every run of `tests/widgets`
  (seven times in one day, 2026-12-01, found in `journalctl --user`). The launch
  is `testDesktopOpenFile`'s now, in a child built like `testDesktopOpenUri`'s
  with a private `text/plain` handler; `FileInfo` keeps only the refusals,
  which throw before anything launches. **The check that it holds is the
  journal**: count `Started dbus-:1.2-org.gnome.Builder` (or whatever opens the
  type) before and after a run. And `OpenFile` takes `OpenUri`'s no-bus road
  too -- GTK's file launcher goes through the same `gtk_show_uri_full`.
- **A child is no better than the suite if it keeps the bus.**
  `testPrintAtQuit` ran its child on a virtual display and still showed a
  print dialog on the person's screen: the child inherited the session bus,
  and the print portal draws where *its* display is
  (`xdg-desktop-portal-gtk: Failed to associate portal window with parent
  window`, at every run). A child that opens a dialog, a chooser or a launcher
  gets `DBUS_SESSION_BUS_ADDRESS` at a socket that is not there and
  `GDK_DEBUG=no-portals`. Counted the same day: one run of `tests/widgets`
  reached the desktop twice before, none after.
- **And with no session bus, GTK 4.14's launcher crashes.** The first push of
  `Desktop.OpenUri` was red on CI's `no-libxml` job: the child exited -1 with
  nothing printed. Reproduced in `ubuntu:24.04` with that job's packages
  (GTK 4.14.5, GLib 2.80.0) and read under gdb: SIGSEGV in
  `gtk_show_uri_full` under `gtk_uri_launcher_launch`, after its own
  "Cannot connect to session bus when initializing OpenURI portal", with
  `GDK_DEBUG=no-portals` or without, with the bus address at a missing socket
  or unset. 4.22.5 falls back to GIO by itself. So `desktop_open_uri` asks
  `g_bus_get_sync` first (not on Windows, whose launcher has no portal and
  whose GLib could try to start a `dbus-daemon`) and, with no bus, calls
  `g_app_info_launch_default_for_uri_async` itself. The child's lost
  `Console.WriteLine("requested")` was stdout in a pipe, buffered, in a process that
  crashed: an empty output from a dead child says nothing about how far it got.
  Kept as an upstream issue, `UPSTREAM-gtk-uri-launcher-no-bus.md`. **Reproducing
  a CI job in Docker here** takes `--security-opt label=disable` (SELinux
  refuses the bind mount otherwise; `:Z` would relabel the checkout), and the
  container lacks the runner's locales, so `testLocaleOrder`'s "a locale that
  collates" fails there and only there.

## Keyring: the vault, and what it does not promise

`Keyring.Provider`, `Store`, `Lookup` and `Delete`, in `bta_keyring.c`, over
**one provider per build** -- the same three verbs and one answer shape on every
platform:

| platform | `Provider` | where the secret goes |
|---|---|---|
| Linux with libsecret | `"SecretService"` | the freedesktop Secret Service |
| Linux without it | `"File"` | `Application.ConfigDirectory/secrets/…`, `0600` under `0700` |
| Windows | `"CredentialManager"` | `CredWriteW`/`CredReadW`/`CredDeleteW`, one generic credential per name |
| macOS | `"Keychain"` | `SecItemAdd`/`SecItemCopyMatching`/`SecItemDelete` |

What bit and what to know:

- **`Provider` is the build and the platform, and there is no runtime
  fallback.** A secret is seen only by the provider that stored it, so a call
  never straddles two stores. `File` is the floor of a Linux build without
  libsecret, not a choice; Windows and macOS have a vault that is always there.
  A Secret Service that is not answering fails the call, and a caller treats
  that like an empty vault.
- **The names are percent-encoded once in every provider**, refuse at 255 bytes
  encoded, and a value over 2560 bytes is refused uniformly (Windows'
  `CRED_MAX_CREDENTIAL_BLOB_SIZE`) so one program stores the same secrets
  everywhere. The `File` provider writes a temporary beside the destination and
  renames over it; a failed store leaves nothing.
- **The callbacks take one value, on purpose.** `Store`/`Delete` answer
  `cb(ok)` and `Lookup` `cb(value)`, so there is no error protocol to document:
  an error is folded into the value. The alternative -- two callbacks like
  `Http`, or `(value, error)` -- is more surface for an application whose next
  move is the same either way: fall back.
- **The schema is made with `secret_schema_new`, not a static initializer.** A
  written-out `SecretSchema` warns on the library's private tail (`reserved` and
  seven `reservedN`) with `-Wmissing-field-initializers`, and initializing those
  fields by hand is a build that breaks the day libsecret grows one. It is
  created once at init and released in cleanup, after the calls are cancelled.
- **A `main` project waits for the answer and a worker cannot ask.** The vault
  is not a window, so `bta_keyring_pending` is summed into the console loop like
  `bta_http_pending`; a `Task` does not install the global at all, because the
  callback belongs to the main loop -- the `Http` bargain, not the sqlite one.
- **Windows never takes libsecret, even though MSYS2 packages a port.** CMake
  looks for it on Linux only; the provider's `#if` order puts `G_OS_WIN32`
  first as well. A Windows build that found the port imported the Secret
  Service calls while `Keyring.Provider` said `"CredentialManager"`, and every
  store answered false -- the second Windows pass found it.
- **A private session bus starts a keyring of its own, and it asks.** Under
  `dbus-run-session` (what `tests/try.sh` uses) the first `Keyring` call
  activates a fresh `gnome-keyring-daemon` with its files under the session's
  `HOME`, and its first `Store` opens *Choose password for new keyring* on the
  private display -- several seconds after the call, while `Lookup`'s callback
  waits. `examples/vault` measured it (2026-11-30): the window stays disabled
  on *Asking SecretService for the key…* until the prompt is answered. A second
  try in the same scratch tree failed earlier, with *couldn't bind to control
  socket* under an `XDG_RUNTIME_DIR` some 100 characters long -- a Unix socket
  path has a ceiling of 108 bytes -- and then nothing answered at all.
- **The suite writes only to vaults that need no service.** `testKeyring`
  forks on `Provider`: with `"File"` it does the whole round trip and checks
  the file, and with `"CredentialManager"` it stores, reads and deletes a
  secret under a name unique to the process. A `"SecretService"` or
  `"Keychain"` vault is left to the by-hand list. The `no-libsecret` job is the
  File build, and `tests/keyring.sh` is the half JavaScript cannot see: `0600`
  under `0700`, and no temporary left by a failed store. The real vault round
  trip was measured on Windows 11 (2026-11-10): `Provider=CredentialManager`,
  Store → Lookup `s3cr3t-✓` → Delete → `null` → Delete `false`.

## Notification: watched on a bus of its own

**`Notification.Send` from `tests/widgets`' own process used to put a toast on the
developer's desktop.** The runner moved `XDG_DATA_HOME` and the display, and not
the D-Bus session, and a notification daemon was listening on it (the runner
gives every project an empty bus now, docs/testing.md; the test still keeps
its sending to a child, which it needs anyway for `dbus-monitor`) -- the same shape
as every "the suite opened a window over somebody's work" note here, from a
direction nobody had a rule for. So `testNotification` only calls what refuses
before it sends, and the sending is a **child on a private bus**
(`dbus-run-session --config-file=…`) watched with `dbus-monitor`, which sees the
`Notify` call whether or not anyone answers.

**The configuration is the point, and a bare `dbus-run-session` is not safe.** It
uses the default service directories, so the private bus *activated the system's
real services*: `xdg-desktop-portal`, the desktop's notification daemon and **the
desktop's settings daemon** -- seen in the monitor's log as "Activating service
name=…" lines, on a spike that was only meant to look. A `<busconfig>`
with a `<listen>`, an `<auth>` and one permissive `<policy>` and **no `<servicedir>`**
makes the bus empty; calls to a name nobody owns fail and the monitor still sees
them. Do that for anything that needs a bus.

Three more, measured with it:
- **A project with no `id` sends nothing and is told nothing.** `gtk_application_new
  (NULL, …)` is what an id-less project gets, and `g_application_send_notification`
  answers with a `GLib-GIO-CRITICAL` assertion: five calls, zero on the bus. The
  verb refuses, naming `project.btp`'s `id`.
- **`High` and `Normal` are the same urgency on a freedesktop daemon** (hint byte
  1 for both; `Low` is 0 and `Urgent` is 2), because the protocol has three levels.
  The four stay, since a portal tells them apart, and the page says so. The test
  asserts Normal, Low and Urgent and deliberately not High -- asserting it would
  pin a GLib version's mapping.
- **A same-`Id` replace and a `Withdraw` cannot be seen on a bus with no daemon**:
  GLib tracks the daemon's reply id and there is no reply, so `replaces_id` is 0 and
  no `CloseNotification` is sent. Both are by-hand checks on a real desktop.
- **"Is the user looking at this window" is `Form.Focused`, and nobody had said so.**
  `Widget.Focused` is `gtk_event_controller_focus_contains_focus`, which GTK4 turns
  `false` when the toplevel stops being the active window. Measured on an `Xvfb` with
  a window manager and two windows: `Focused=true` on the one activated, `false` on the other,
  swapping with `xdotool windowactivate`. **Without a window manager it never turns
  false** (nothing takes the focus away), so a headless run of `examples/backup`
  correctly sends nothing -- seeing its notification needs the window manager, a
  second window brought forward mid-run, and the private bus above. The first draft
  asked for a `Form.Active` that does not exist; the lesson is the usual one, that
  the missing feature was a missing sentence, now in the member's own comment.
  **And it was wrong for the window in front with nothing focused in it**
  (2026-11-29). `contains_focus` turns `false` the moment the control that had
  the focus is disabled, while the window is still active -- synchronous, with
  or without a window manager -- and `examples/backup` disables Back up while
  it runs, so its toast went to the person watching it. A form now answers
  `gtk_window_is_active` first and `contains_focus` after (a bare Xvfb never
  activates a window, so `contains_focus` is still what answers there).
  `Application.ActiveForm()` is GTK's `get_active_window`: the last window
  focused, which stays the same while **another application** is in front --
  the IDE asked it alone and never sent a notification. Both are asserted in
  `tests/windowing.sh`, the second against `tests/windowing/other`, a process
  of its own (a second form of the same application would be what
  `ActiveForm()` answers with).
  `examples/backup` and `examples/webhook` are the callers for `Gzip`/`Notification`
  and for `Random`/`Hmac`/`Verify`; the second is a test (`ExampleWebhook`), the first
  is by hand because a window does not end.

**The click is an application action, not a callback held by the notification.**
`Notification.Send` installs `app.notification` with `(id, action)` as its target;
the daemon or Cocoa backend turns a click back into that action, and
`Notification.OnActivate` is looked up when it arrives. That avoids a tenth async
job shape and a callback the desktop could keep for days. The title, body and
button labels are not translated by `Send`; the caller wraps them in `Locale.Text`.

**Windows uses a WinRT toast, and it carries the interaction.** GLib's
`gwin32notificationbackend.c` is `Shell_NotifyIcon(NIF_INFO)` and says
"Notification actions are unsupported by this Windows backend"; it also warns
when an action is set. The runtime therefore sends through
`Windows.UI.Notifications` instead: a `ToastNotification` with up to three
`<action>` buttons. A WinRT toast belongs to an AppUserModelID, and an
unpackaged app's AUMID is registered by a Start Menu shortcut; the first `Send`
writes `%APPDATA%\Microsoft\Windows\Start Menu\Programs\Bintana\<id>.lnk`
pointing at the runtime with the project directory. Measured on Windows 11
(2026-11-10): without the shortcut `CreateToastNotifier` answers "element not
found" (`0x80070490`); with it the toast arrived with Open/Dismiss, `OnActivate`
received `action=open`, and `Withdraw` hid it. `CanActivate` is true and
`MaxButtons` is 3. A click that launches a closed program carries no action yet
(the COM activator half is not implemented).
macOS supports the body click and one button (`button0`), which is what
`MaxButtons` reports. The test observes the button labels and action names in
the private bus's `Notify` call; the click itself is by hand on a real desktop,
because a bus with no daemon has nothing to click.

## Tray: a D-Bus server, not a client

- **GTK4 has no tray.** `GtkStatusIcon` is GTK3 and gone; `libayatana-appindicator`
  is GTK3 and would put a second toolkit in the process. The Linux backend is
  `org.kde.StatusNotifierItem` plus `com.canonical.dbusmenu` over GDBus.
- **`Ipc.DBus` is a client and does not help.** The tray exports objects and
  answers methods; that is the opposite direction. The generic `Ipc.DBus` plan
  stays waiting for an application `Call`/`OnSignal`.
- **The menu ids are assigned by the backend, not by JS.** `menu_assign_ids`
  walks the validated `BtaTrayItem` tree and writes `item->id`; `GetLayout`,
  `GetGroupProperties`, `GetProperty` and `Event` all read that tree. A menu
  change bumps `revision` and emits `LayoutUpdated`.
- **A menu is data, never callbacks.** The desktop keeps it for the life of the
  icon; `OnMenu(action)` is looked up when `Event("clicked")` arrives. The same
  rule as `Notification.OnActivate`.
- **The separator parse found a double free.** `Separator: true` with a `Text`
  was freed inside the branch and again at `done`; the test crashed in
  `JS_FreeRuntime`. The branch now only throws; the common exit frees once.
- **`Show` checks the watcher, not the constructor.** `Tray.Available` is a
  static bool asked at start-up; the `StatusNotifierWatcher` can be absent on
  GNOME without the AppIndicator extension. `Show` asks the backend again and
  refuses with a sentence; the no-host child on a private bus is the test.
- **A visible tray holds the application alive.** `g_application_hold` in
  `Show`, released in `Hide` and `bta_tray_cleanup`; a hidden form does not end
  a program whose menu is the way back. **And it holds itself** (`keep`), or the
  icon went with the object. So a click whose handler says `Hide` may free the
  tray, and the backend's struct with it: nothing reads either after an emit.
- **`WindowId` is 0 and `IconName` is a theme name.** A path is split into an
  icon theme name and a directory for `IconThemePath`; the panel resolves it.
- **macOS is a stub for now.** It compiles, `Tray.Available` is `false` and
  `Show` names the missing backend; the plan and the native shape are in
  `docs/plans/tray-plan.md`.
- **Windows is `Shell_NotifyIcon`.** A hidden top-level window owns the icon and
  hears `TaskbarCreated` after an Explorer restart. `Icon` is a theme name
  (resolved through `GtkIconTheme`, including the project's own `icons/`, and
  converted with `GdkPixbuf` -> `CreateIconIndirect`), a `.ico`/PNG/SVG path, or
  the executable's own icon when empty. The menu is an `HMENU` rebuilt from the
  validated tree, and a right click shows it with `TrackPopupMenu`.
  `Tray.Available` and `CanMenu` are true when built.
  Measured on a real Windows 11 desktop (2026-11-10): the icon appeared (a
  project SVG, not the generic Windows icon), the left click raised the form,
  the menu dispatched, and restarting Explorer brought the icon back. A DPI
  change and a notification beside it are still unchecked.
