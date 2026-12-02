/*
 * What the elements API answers -- `Media.Element` and the three classes
 * behind it: the conversions, the refusals, the graph rules, the bus
 * messages, signals, and the accounting that ends a console program.
 *
 *   tests/media.sh               from the repository root
 *
 * A console project, and one of the things it checks *is* the console loop: a
 * pipeline asked Playing keeps the program alive until EOS or an error
 * answers it. The `silent` scenario has no handler at all, so the accounting
 * is the only thing that can answer it -- and a regression there hangs, which
 * the `.sh`'s timeout turns into a red run.
 *
 * Paths are relative to the repository root, which `media.sh` guarantees;
 * `examples/tictactoe/win.wav` is the suite's own audio fixture.
 */

let checks = 0;
let fails  = 0;
let owed   = 0;
/* Scenarios that cannot call `done` themselves -- the silent one, whose whole
 * point is that only the runtime's accounting answers it. The summary is
 * printed when those are all that is left, and the exit status of a *clean*
 * run is the console loop ending at all: a regression there hangs, and the
 * `.sh` timeout is the red run. */
let quiet  = 0;
let said   = false;

function ok(name, note) {
    checks++;
    Console.WriteLine("  ok    " + name + (note ? " -- " + note : ""));
}
function fail(name, why) {
    checks++;
    fails++;
    Console.WriteLine("  FAIL  " + name + " -- " + why);
}
function check(name, cond, why) {
    if (cond)
        ok(name);
    else
        fail(name, why || "false");
}
function refused(name, fn) {
    checks++;
    try {
        fn();
        fails++;
        Console.WriteLine("  FAIL  " + name + " -- no refusal");
    } catch (e) {
        Console.WriteLine("  ok    " + name + " -- " + e.message.slice(0, 68));
    }
}

/* A scenario may be answered by an error, an EOS and a guard timer, and only
 * the first of them counts. */
function once(fn) {
    let used = false;

    return function () {
        if (used)
            return;
        used = true;
        fn();
    };
}

/* Every asynchronous scenario is counted: one that never answers is a hang
 * (the `.sh` says how long), and one that answers early is a smaller count
 * that is still printed. The exit status is the failures and nothing else;
 * on success there is no `Quit` at all, because the console loop ending by
 * itself is one of the assertions. */
function done() {
    owed--;
    if (owed > quiet || said)
        return;
    said = true;
    Console.WriteLine("");
    Console.WriteLine("media: " + checks + " checks, " + fails + " failed");
    if (fails)
        Application.Quit(1);
}

/* ------------------------------------------------------------- sync half */

function conversions() {
    const pipe = Media.Element("pipeline", { name: "conv" });
    const vid  = pipe.Add(Media.Element("videotestsrc", { "num-buffers": 4 }));
    const aud  = pipe.Add(Media.Element("audiotestsrc"));
    const txt  = pipe.Add(Media.Element("textoverlay"));
    const cap  = pipe.Add(Media.Element("capsfilter"));
    const rtsp = Media.Element("rtspsrc");
    const sink = pipe.Add(Media.Element("fakesink"));

    Console.WriteLine("conversions:");
    check("Get of a whole number", vid.Get("num-buffers") === 4);
    check("Get of a boolean", vid.Get("is-live") === false);
    check("Get of a 64-bit number", vid.Get("timestamp-offset") === 0);
    check("Get of a decimal number", Math.abs(aud.Get("volume") - 0.8) < 1e-9);
    check("Get of a string", pipe.Get("name") === "conv");
    check("Get of an enum", vid.Get("pattern") === "smpte");
    check("Get of a fraction", txt.Get("scale-pixel-aspect-ratio") === "1/1");

    vid.Set("pattern", "ball");
    check("Set and Get of an enum", vid.Get("pattern") === "ball");
    vid.Set("timestamp-offset", 123456789);
    check("Set and Get of a 64-bit number", vid.Get("timestamp-offset") === 123456789);
    aud.Set("volume", 0.5);
    check("Set and Get of a decimal number", aud.Get("volume") === 0.5);
    txt.Set("scale-pixel-aspect-ratio", "4/3");
    check("Set and Get of a fraction", txt.Get("scale-pixel-aspect-ratio") === "4/3");
    rtsp.Set("protocols", "tcp+udp");
    check("Set and Get of flags", rtsp.Get("protocols") === "udp+tcp",
          "answered " + rtsp.Get("protocols"));
    cap.Set("caps", "video/x-raw,format=RGB");
    check("Set and Get of caps", cap.Get("caps").startsWith("video/x-raw"),
          "answered " + cap.Get("caps").slice(0, 40));

    Console.WriteLine("refusals:");
    refused("an element type nobody has", () => Media.Element("nope-does-not-exist"));
    refused("a property nobody has", () => vid.Set("bogus", 1));
    refused("an enum value that is not a nick", () => vid.Set("pattern", "nope"));
    refused("a number where a number cannot be", () => vid.Set("num-buffers", "three"));
    refused("a Set of a read-only property", () => sink.Set("stats", 1));
    refused("a Get of an object value", () => sink.Get("stats"));
    refused("text that is not a fraction", () => txt.Set("scale-pixel-aspect-ratio", "abc"));
    refused("a 64-bit number past 2^53", () => vid.Set("timestamp-offset", 9007199254740994));
    /* Outside the spec's own range: GObject answers with a CRITICAL and
     * keeps the old value, so the refusal has to happen first. */
    refused("a decimal number outside its range", () => aud.Set("volume", 20));
    check("a refused number leaves the value as it was", aud.Get("volume") === 0.5,
          "answered " + aud.Get("volume"));
    refused("an unsigned 64-bit number below its minimum",
            () => Media.Element("level").Set("interval", 0));
    const q = Media.Element("queue");

    try {
        q.Set("max-size-bytes", 3000000000);
        check("an unsigned number past what an int32 holds",
              q.Get("max-size-bytes") === 3000000000,
              "answered " + q.Get("max-size-bytes"));
    } catch (e) {
        fail("an unsigned number past what an int32 holds", e.message);
    }

    /* A construct-only property is given where the element is made -- which
     * is what the refusal of `Set` tells a program to do. */
    let mixer = null;

    try {
        mixer = Media.Element("audiomixer", { "force-live": true });
    } catch (e) {
        fail("a construct-only property in the table of Element", e.message);
    }
    if (mixer) {
        check("a construct-only property in the table of Element",
              mixer.Get("force-live") === true);
        refused("a construct-only property through Set", () => mixer.Set("force-live", false));
    }

    Console.WriteLine("graph:");
    const free  = Media.Element("audiotestsrc");
    const free2 = Media.Element("fakesink");

    const extra = Media.Element("fakesink");

    check("Add answers the child", pipe.Add(extra) === extra);
    refused("Add into a non-bin", () => sink.Add(Media.Element("fakesink")));
    refused("Add of a child that has a parent", () => pipe.Add(sink));
    refused("Link of two free elements", () => free.Link(free2));
    const other  = Media.Element("pipeline");
    const other2 = other.Add(Media.Element("fakesink"));
    refused("Link across pipelines", () => sink.Link(other2));
    refused("Link of ends with no pads between them", () => vid.Link(cap, "sink", "src"));

    check("Pad of a name that exists", vid.Pad("src") !== null);
    check("Pad of a name that does not", pipe.Pad("nope") === null);
    check("Pad.Name", vid.Pad("src").Name === "src");
    check("Pad.Caps is text", vid.Pad("src").Caps.startsWith("video/x-raw"));
    check("State answers what was asked", pipe.State === "Null");
    refused("State of a word that is not one", () => { pipe.State = "Running"; });

    Console.WriteLine("signals and the bus:");
    refused("a bus type nobody has", () => pipe.Bus.On("taggy", () => {}));
    refused("a bus handler that is not a function", () => pipe.Bus.On("eos", 3));
    refused("a signal nobody has", () => vid.On("pad-addedd", () => {}));
    refused("a bus message as a signal", () => vid.On("eos", () => {}));
    refused("a signal that answers a value", () => {
        if (Media.Element("decodebin").On("autoplug-continue", () => {}) === null)
            throw new Error("unreachable");
    });
    refused("a signal whose value is not carried", () => {
        if (Media.Element("identity").On("handoff", () => {}) === null)
            throw new Error("unreachable");
    });
    /* typefind declares its caps with G_SIGNAL_TYPE_STATIC_SCOPE, which a
     * plain comparison of the type took for something else. */
    try {
        const tf = Media.Element("typefind");

        check("a signal whose caps are static-scope", tf.On("have-type", () => {}) === tf);
        tf.On("have-type", null);
    } catch (e) {
        fail("a signal whose caps are static-scope", e.message);
    }
}

/* ------------------------------------------------------------ async half */

/* No handler at all: only the EOS accounting answers this one. */
function silent() {
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 2 }));
    const sink = pipe.Add(Media.Element("fakesink"));

    quiet++;
    owed++;
    src.Link(sink);
    pipe.State = "Playing";
}

function plain() {
    const settle = once(() => done());
    const pipe = Media.Element("pipeline", { name: "plain" });
    const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 3 }));
    const sink = pipe.Add(Media.Element("fakesink"));
    let playing = false;

    owed++;
    src.Link(sink);
    pipe.Bus.On("state-changed", (name, state) => {
        if (name === "plain" && state === "Playing")
            playing = true;
    });
    pipe.Bus.On("error", (m, k) => {
        fail("a pipeline runs to EOS", m + " (" + k + ")");
        pipe.State = "Null";
        settle();
    });
    pipe.Bus.On("eos", () => {
        check("a pipeline runs to EOS", true);
        check("the bus saw it reach Playing", playing);
        pipe.State = "Null";
        settle();
    });
    pipe.State = "Playing";
}

function tee() {
    const settle = once(() => done());
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 5 }));
    const t    = pipe.Add(Media.Element("tee"));
    const q1   = pipe.Add(Media.Element("queue"));
    const q2   = pipe.Add(Media.Element("queue"));
    const s1   = pipe.Add(Media.Element("fakesink"));
    const s2   = pipe.Add(Media.Element("fakesink"));
    let ends = 0;

    owed++;
    src.Link(t);
    t.Link(q1).Link(s1);
    t.Link(q2).Link(s2);
    pipe.Bus.On("error", (m, k) => {
        fail("a tee with a queue per branch ends", m + " (" + k + ")");
        pipe.State = "Null";
        settle();
    });
    pipe.Bus.On("eos", () => {
        ends++;
        if (ends === 1) {
            check("a tee with a queue per branch ends", true);
            pipe.State = "Null";
            settle();
        }
    });
    pipe.State = "Playing";
}

/* `Eos` and nothing else: the file must come back with exact header sizes.
 * With `State = "Null"` the same run leaves the placeholder sizes
 * (measured, ~2 GiB) -- which is why this is the shape the docs show. */
function recorder() {
    const path   = "/tmp/bintana-media-rec.wav";
    const settle = once((why) => {
        if (why)
            fail("a recorder flushes on Eos", why);
        done();
    });
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "is-live": true }));
    const conv = pipe.Add(Media.Element("audioconvert"));
    const enc  = pipe.Add(Media.Element("wavenc"));
    const out  = pipe.Add(Media.Element("filesink", { location: path }));

    owed++;
    try {
        File.Delete(path);
    } catch (e) {
        /* there was nothing to delete */
    }
    src.Link(conv).Link(enc).Link(out);
    pipe.Bus.On("error", (m, k) => {
        pipe.State = "Null";
        settle(m + " (" + k + ")");
    });
    pipe.Bus.On("eos", () => {
        pipe.State = "Null";
        try {
            const b = File.LoadBytes(path);
            const d = data_chunk(b);
            const riff  = u32(b, 4);
            const said  = u32(b, d + 4);
            const real  = b.Length - d - 8;
            /* **GStreamer 1.24's `wavenc` counts 12 bytes short.** Measured
             * with no Bintana in it -- `gst-launch-1.0 audiotestsrc
             * num-buffers=1000 ! audioconvert ! wavenc ! filesink` on the
             * runner's 1.24.2 writes 8192000 where the data is 8192012 -- and
             * exact on 1.28 here. The RIFF size is right either way, so the
             * file *was* finalized; this check is about our EOS ordering, not
             * about the encoder's arithmetic, and a runner that inherits the
             * bug must not fail it. */
            const short = real - said === 12;

            check("a recorder flushes on Eos",
                  d > 0 && riff === b.Length - 8 && (said === real || short),
                  "header says " + riff + "/" + said +
                  ", the file is " + (b.Length - 8) + "/" + real);
            if (short)
                Console.WriteLine("  note  the data chunk's size is 12 bytes short: " +
                      "GStreamer 1.24's wavenc, measured without the runtime");
        } catch (e) {
            fail("a recorder flushes on Eos", e.message);
        }
        settle();
    });
    pipe.State = "Playing";
    Timer.After(600, () => pipe.Eos());
}

/* The `element` bus message, which is how `level` reports: one per interval,
 * `(name, fields)`, and a VU meter is arithmetic on `peak`. Two channels are
 * asked for so the arrays have something to count. */
function levels() {
    const settle = once((why) => {
        if (why)
            fail("level posts element messages", why);
        done();
    });
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "is-live": true }));
    const cap  = pipe.Add(Media.Element("capsfilter",
                     { caps: "audio/x-raw,channels=2" }));
    const conv = pipe.Add(Media.Element("audioconvert"));
    const lvl  = pipe.Add(Media.Element("level", { "post-messages": true }));
    const sink = pipe.Add(Media.Element("fakesink"));
    let seen  = 0;
    let last  = null;

    owed++;
    src.Link(cap).Link(conv).Link(lvl).Link(sink);
    pipe.Bus.On("error", (m, k) => {
        pipe.State = "Null";
        settle(m + " (" + k + ")");
    });
    pipe.Bus.On("element", (name, fields) => {
        if (name === "level") {
            seen++;
            last = fields;
        }
    });
    pipe.Bus.On("eos", () => {
        pipe.State = "Null";
        if (!last) {
            settle("no level message arrived");
            return;
        }
        check("level posts element messages", seen > 0, "saw " + seen);
        check("the fields arrive as one object, an array per channel",
              typeof last.peak === "object" && last.peak.length === 2,
              "answered " + last.peak.length + " peaks");
        check("the numbers are dB",
              last.peak[0] <= 0 && last.peak[0] > -20 &&
              last.peak[1] <= 0 && last.peak[1] > -20,
              "peak " + last.peak[0] + "/" + last.peak[1]);
        check("endtime and duration arrive as numbers",
              typeof last.endtime === "number" && last.endtime > 0 &&
              typeof last.duration === "number" && last.duration > 0);
        settle();
    });
    pipe.State = "Playing";
    Timer.After(600, () => pipe.Eos());
}

/* The canonical dynamic graph: decodebin has no src pad until the file is
 * typefound, and the pad must be linked before the stream pushes into it. */
function decodebin() {
    const settle = once((why) => {
        if (why)
            fail("decodebin's pad-added links a branch", why);
        done();
    });
    const pipe = Media.Element("pipeline");
    const fs   = pipe.Add(Media.Element("filesrc",
                       { location: "examples/tictactoe/win.wav" }));
    const dec  = pipe.Add(Media.Element("decodebin"));
    const conv = pipe.Add(Media.Element("audioconvert"));
    const sink = pipe.Add(Media.Element("fakesink"));
    let added  = false;
    let more   = false;

    owed++;
    fs.Link(dec);
    conv.Link(sink);
    /* A signal that carries nothing but its emitter: the floor used to be one
     * argument, and this one was subscribed and never called. */
    dec.On("no-more-pads", () => { more = true; });
    dec.On("pad-added", pad => {
        added = true;
        check("decodebin's pad-added carries a Pad",
              pad.Caps.startsWith("audio/x-raw"), pad.Caps.slice(0, 40));
        pad.Link(conv);
    });
    pipe.Bus.On("error", (m, k) => {
        pipe.State = "Null";
        settle(m + " (" + k + ")");
    });
    pipe.Bus.On("eos", () => {
        check("decodebin's no-more-pads, a signal with no arguments, is delivered",
              more);
        if (!added)
            settle("the pad was never announced");
        else
            settle();
        pipe.State = "Null";
    });
    pipe.State = "Playing";
}

/* Too many EOS handlers early: this one ends in an error, and the kind is the
 * players' word for it. */
function missing() {
    const settle = once(() => done());
    const pipe = Media.Element("pipeline");
    const fs   = pipe.Add(Media.Element("filesrc",
                       { location: "/no/such/file-anywhere.wav" }));
    const sink = pipe.Add(Media.Element("fakesink"));

    owed++;
    fs.Link(sink);
    pipe.Bus.On("error", (m, k) => {
        check("an error answers with its kind", k === "NotFound", "kind " + k);
        pipe.State = "Null";
        settle();
    });
    pipe.Bus.On("eos", () => {
        fail("an error answers with its kind", "EOS instead of an error");
        pipe.State = "Null";
        settle();
    });
    pipe.State = "Playing";
}

/* A branch added to a running pipeline follows it into Playing -- the sync
 * `Add` does for the caller; the guard is what a regression looks like. */
function lateChild() {
    const settle = once(() => done());
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "is-live": true }));
    const t    = pipe.Add(Media.Element("tee"));
    const q1   = pipe.Add(Media.Element("queue"));
    const s1   = pipe.Add(Media.Element("fakesink"));
    let played = false;
    let guard;

    owed++;
    src.Link(t);
    t.Link(q1).Link(s1);
    guard = Timer.After(4000, () => {
        fail("a late child follows the pipeline", "it never reached Playing");
        pipe.State = "Null";
        settle();
    });
    pipe.Bus.On("state-changed", (name, state) => {
        if (played || name !== "latesink" || state !== "Playing")
            return;
        played = true;
        guard.Stop();
        check("a late child follows the pipeline", true);
        pipe.Eos();
    });
    pipe.Bus.On("error", (m, k) => {
        fail("a late child follows the pipeline", m + " (" + k + ")");
        pipe.State = "Null";
        settle();
    });
    pipe.Bus.On("eos", () => {
        if (played) {
            check("the late-child run reaches EOS", true);
            pipe.State = "Null";
            settle();
        }
    });
    pipe.State = "Playing";

    Timer.After(300, () => {
        const q2 = pipe.Add(Media.Element("queue"));
        const s2 = pipe.Add(Media.Element("fakesink", { name: "latesink" }));

        t.Link(q2).Link(s2);
    });
}

/* Three Bus wrappers on one bus, and the handler that runs first takes
 * another one off: the dispatch walks a list that handler changes, and once
 * walked into the freed link. Wrappers are dispatched newest first. */
function busDrop() {
    const settle = once(() => done());
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 2 }));
    const sink = pipe.Add(Media.Element("fakesink"));
    const b1   = pipe.Bus;
    const b3   = pipe.Bus;
    const b2   = pipe.Bus;
    let first  = false;
    let third  = false;

    owed++;
    src.Link(sink);
    b1.On("eos", () => {
        check("a Bus handler may take another Bus off mid-dispatch",
              first && !third, "first " + first + ", third " + third);
        pipe.State = "Null";
        settle();
    });
    b3.On("eos", () => { third = true; });
    b2.On("eos", () => {
        first = true;
        b3.On("eos", null);
    });
    pipe.State = "Playing";
}

/* An eos handler that plays the pipeline again: the second EOS must still be
 * answered by the accounting, or a console program never ends. No `Null`
 * after the second one -- the accounting is the only thing that can end it,
 * so a regression is the `.sh` timeout. */
function restart() {
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 2 }));
    const sink = pipe.Add(Media.Element("fakesink"));
    let runs = 0;

    owed++;
    src.Link(sink);
    pipe.Bus.On("eos", () => {
        runs++;
        if (runs === 1) {
            pipe.State = "Null";
            pipe.State = "Playing";
            return;
        }
        check("a pipeline played again from its eos handler ends again", runs === 2);
        done();
    });
    pipe.State = "Playing";
}

/* A signal raised on the main thread while the runtime takes a pipeline down
 * -- here, from the pipeline's own finaliser, when the EOS lets go of the last
 * reference -- is delivered from the main loop afterwards, not inside the
 * finaliser: a handler that allocates there crashed the process. The
 * decodebin is kept by a module variable, so it outlives the pipeline. */
let keptDecoder = null;

function removedInTeardown() {
    const settle = once((why) => {
        if (why)
            fail("a signal raised by a teardown is delivered after it", why);
        done();
    });
    let guard;

    owed++;
    (function build() {
        const pipe = Media.Element("pipeline");
        const fs   = pipe.Add(Media.Element("filesrc",
                           { location: "examples/tictactoe/win.wav" }));
        const dec  = pipe.Add(Media.Element("decodebin"));
        const sink = pipe.Add(Media.Element("fakesink"));

        fs.Link(dec);
        dec.On("pad-added", pad => pad.Link(sink));
        dec.On("pad-removed", pad => {
            const junk = [];

            for (let i = 0; i < 2000; i++)
                junk.push({ at: [i, pad.Name] });
            guard.Stop();
            keptDecoder.On("pad-removed", null);
            keptDecoder = null;
            check("a signal raised by a teardown is delivered after it",
                  junk.length === 2000);
            settle();
        });
        pipe.Bus.On("error", (m, k) => settle(m + " (" + k + ")"));
        keptDecoder = dec;
        pipe.State = "Playing";
    })();
    guard = Timer.After(5000, () => settle("pad-removed never arrived"));
}

/* How many descriptors the process has: a GstBus holds two, so a pipeline
 * that is never freed is two more for good. */
function descriptors() {
    let n = 0;

    for (let i = 0; i < 1024; i++)
        if (File.Exists("/proc/self/fd/" + i))
            n++;
    return n;
}

/*
 * `Media.Devices`: what the desktop has, each once. A runner has no camera and
 * may have no sound card either, so the per-device half reads whatever is
 * there and says so when nothing is -- the shape and the refusals hold on
 * any machine.
 *
 * **No two devices share a name and a class.** That is the effect of
 * starting the monitor rather than only probing it: probed, every provider
 * answers for itself and this desk listed its camera twice (PipeWire and
 * V4L2) and each microphone up to four times (PipeWire, PulseAudio, ALSA).
 * Two identical cameras on one machine would read as a false red here; no
 * desk the suite runs on has them.
 */
function devices() {
    Console.WriteLine("devices:");
    const all = Media.Devices();

    check("Devices answers an array", Array.isArray(all), typeof all);
    const none = Media.Devices("Nope/Nothing");

    check("a class nothing has answers none", none.length === 0, String(none.length));
    refused("a class that is not text", () => Media.Devices(42));

    const seen = new Set();
    let   twice = "";

    for (const d of all) {
        const key = d.Class + " " + d.Name;

        if (seen.has(key))
            twice = key;
        seen.add(key);
    }
    check("each device once", twice === "", twice);

    const sinks = Media.Devices("Audio/Sink");

    check("a class keeps to its class",
          sinks.every((d) => d.Class.indexOf("Audio/Sink") >= 0),
          JSON.stringify(sinks.map((d) => d.Class)));

    if (!all.length) {
        Console.WriteLine("  (no devices on this machine: the per-device checks are skipped)");
        return;
    }

    const d = all[0];

    check("a device has a name", typeof d.Name === "string" && d.Name !== "", d.Name);
    check("and a class", new Regex(/\//).IsMatch(d.Class), d.Class);
    check("its modes are an array of typed modes, each with its caps",
          Array.isArray(d.Modes) &&
          d.Modes.every((m) => typeof m.Type === "string" && typeof m.Caps === "string" &&
                               m.Caps.indexOf(m.Type) === 0 && !m.Caps.endsWith(";")),
          JSON.stringify(d.Modes.slice(0, 2)));
    check("its properties are an object", typeof d.Properties === "object" && d.Properties !== null);

    const e1 = d.Element();
    const e2 = d.Element();

    check("Element makes an element, not yet started", e1.State === "Null", e1.State);
    check("and another one each time", e1.Get("name") !== e2.Get("name"),
          e1.Get("name") + " " + e2.Get("name"));
    Console.WriteLine("  (" + all.length + " devices; the first is a " + d.Class + ")");
}

/* A subscription is held by the pipeline's wrapper and goes with it: twenty
 * pipelines in a row, each with three Bus handlers that do not name it, and
 * the process must end where it began. Before, each one left its Bus
 * wrappers, its bus and its watch alive for good (two descriptors apiece).
 * Run alone, before the rest, so their pipelines are not in the count. */
function subscriptionsGo(then) {
    const start = descriptors();
    const N     = 20;
    let   cur   = null;
    let   runs  = 0;

    owed++;
    function one() {
        const pipe = Media.Element("pipeline");
        const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 1 }));
        const sink = pipe.Add(Media.Element("fakesink"));

        cur = pipe;
        src.Link(sink);
        pipe.Bus.On("element", () => {});
        pipe.Bus.On("error", (m, k) => finish(m + " (" + k + ")"));
        pipe.Bus.On("eos", () => {
            cur.State = "Null";
            cur = null;
            if (++runs < N)
                Timer.After(1, one);
            else
                Timer.After(20, () => finish());
        });
        pipe.State = "Playing";
    }
    function finish(why) {
        if (cur) {
            cur.State = "Null";
            cur = null;
        }
        if (why) {
            fail("subscriptions go with their pipeline", why);
        } else {
            const end = descriptors();

            check("subscriptions go with their pipeline", end <= start + 2,
                  start + " descriptors before " + N + " pipelines, " + end + " after");
        }
        then();     /* first: the rest is owed before this answers */
        done();
    }
    one();
}

/* --------------------------------------------------------------- helpers */

function u32(bytes, at) {
    return bytes.At(at) + bytes.At(at + 1) * 256 + bytes.At(at + 2) * 65536 +
           bytes.At(at + 3) * 16777216;
}

function data_chunk(bytes) {
    for (let i = 12; i + 8 < bytes.Length; i++) {
        if (bytes.At(i) === 100 && bytes.At(i + 1) === 97 &&
            bytes.At(i + 2) === 116 && bytes.At(i + 3) === 97)
            return i;
    }
    return -1;
}

function Main() {
    /* The runtime says whether its media part is here, and that agrees with
     * what `Media` answers: ready where the part opened, and otherwise a
     * sentence -- not installed, or built without GStreamer. */
    const part = Runtime.Parts().find((p) => p.Name === "media");
    check("Runtime.Parts() names the media part", part !== undefined);
    if (part) {
        check("...ready exactly when Media is available", part.Ready === Media.Available,
              `Ready ${part.Ready}, Available ${Media.Available}`);
        check("...with a file when ready and a reason when not",
              part.Ready ? typeof part.File === "string" && part.Error === null
                         : typeof part.Error === "string" && part.Error.length > 0,
              JSON.stringify(part));
    }

    if (!Media.Available) {
        /* A runtime built without GStreamer: the global is there, `Available`
         * is false, and the verbs refuse with the one sentence. */
        check("Media.Available is false", Media.Available === false);
        refused("Element refuses with no engine", () => Media.Element("fakesink"));
        refused("Devices refuses with no engine", () => Media.Devices());
        refused("Probe.Media refuses with no engine, rather than answer null",
                () => Probe.Media("examples/tictactoe/win.wav"));
        Console.WriteLine("");
        Console.WriteLine("media: " + checks + " checks, " + fails + " failed");
        Application.Quit(fails ? 1 : 0);
        return;
    }
    check("Media.Available is true", Media.Available === true);

    conversions();
    devices();

    Console.WriteLine("the graph, running:");
    subscriptionsGo(rest);
}

/* `Probe.Media` on what the suite already has: a WAV is a container, one PCM
 * stream, its rate and channels from the parser, a length off the header;
 * what is not there and what is not media are `null`, as `Probe.Image`'s
 * are; a path that is not text is refused. */
function probeFiles() {
    const wav = Probe.Media("examples/tictactoe/win.wav");

    check("Probe.Media reads a WAV", wav !== null);
    if (wav) {
        check("...its container", wav.Container === "WAV", String(wav.Container));
        check("...one PCM stream, mono at 22050 Hz",
              wav.Audio.length === 1 && wav.Audio[0].Codec === "PCM" &&
              wav.Audio[0].Channels === 1 && wav.Audio[0].Rate === 22050,
              JSON.stringify(wav.Audio));
        check("...no picture", wav.Video.length === 0);
        check("...half a second long", Math.abs(wav.Duration - 0.51) < 0.01, String(wav.Duration));
        check("...no title is an empty one", wav.Title === "" && wav.Artist === "");
        check("...and no cover is null", wav.Cover === null && wav.CoverType === "");
    }
    /* The cover, both ways a file carries one: an ID3 picture (a tag of the
     * whole file) and a FLAC picture block (a tag of its one stream). The
     * fixtures are 0.3 s of a tone with a 16x16 PNG, made with ffmpeg. */
    for (const name of ["cover.mp3", "cover.flac"]) {
        const r = Probe.Media(`tests/media/${name}`);

        check(`Probe.Media gives ${name}'s cover as Bytes, with its type`,
              r !== null && r.Cover !== null && r.CoverType === "image/png" &&
              r.Cover.Length > 8 && r.Cover.Slice(1, 3).ToText() === "PNG",
              r ? `${r.CoverType} ${r.Cover ? r.Cover.Length : "null"}` : "null");
        check(`...and ${name}'s tags leave the picture out`,
              r !== null && r.Tags.image === undefined && r.Title === "Cover test",
              r ? Dictionary.Keys(r.Tags).join(",") : "null");
    }
    check("Probe.Media of a file that is not there is null",
          Probe.Media("/no/such/file-anywhere.ogg") === null);
    check("Probe.Media of a file that is not media is null",
          Probe.Media("tests/media/project.btp") === null);
    refused("Probe.Media of no path", () => Probe.Media(undefined));
}

/* A file the suite writes with tags in it, then probes: the title and the
 * artist come out of the stream's comments (a lone stream's tags are the
 * file's), the container and the codec by their own names -- never the
 * translated descriptions GStreamer writes, which `Tags` leaves out. */
/* `Seek` is a thumbnail's road, the one `lib/media` takes: Paused, its
 * `async-done`, `Seek`, the next `async-done`, Playing, and `pngenc` in
 * snapshot mode ends the stream after one frame. The fixture is a second of a
 * moving ball, so the frame at 0.5 s is not the one at 0 -- the seek happened,
 * and it was exact enough to move. Refusals: a time that is not one, and a
 * graph that is not Paused or Playing. */
function seekFrame() {
    const first = "/tmp/bintana-media-frame0.png";
    const later = "/tmp/bintana-media-frame5.png";
    const settle = once((why) => {
        if (why)
            fail("Seek moves a paused graph to the frame asked for", why);
        done();
    });
    let shots = 0;

    refused("Seek of a time that is not one",
            () => Media.Element("pipeline").Seek(-1));
    refused("Seek of a graph that is not Paused or Playing",
            () => Media.Element("pipeline").Seek(0.5));

    function shoot(path, at, then) {
        const pipe = Media.Element("pipeline");
        const src  = pipe.Add(Media.Element("filesrc", { location: "tests/media/clip.webm" }));
        const dec  = pipe.Add(Media.Element("decodebin"));
        const q    = pipe.Add(Media.Element("queue"));
        const conv = pipe.Add(Media.Element("videoconvert"));
        const enc  = pipe.Add(Media.Element("pngenc", { snapshot: true }));
        const sink = pipe.Add(Media.Element("filesink", { location: path }));
        let sought = !at;

        src.Link(dec);
        q.Link(conv).Link(enc).Link(sink);
        dec.On("pad-added", (pad) => {
            if (pad.Caps.startsWith("video/"))
                pad.Link(q.Pad("sink"));
            else
                pad.Link(pipe.Add(Media.Element("fakesink",
                                  { sync: false, async: false })).Pad("sink"));
        });
        pipe.Bus.On("error", (m, k) => {
            pipe.State = "Null";
            settle(m + " (" + k + ")");
        });
        pipe.Bus.On("async-done", () => {
            if (pipe.State === "Playing")
                return;
            if (!sought) {
                sought = true;
                pipe.Seek(at);
                return;
            }
            pipe.State = "Playing";
        });
        pipe.Bus.On("eos", () => {
            pipe.State = "Null";
            then();
        });
        pipe.State = "Paused";
    }

    owed++;
    for (const p of [first, later]) {
        try {
            File.Delete(p);
        } catch (e) {
            /* there was nothing to delete */
        }
    }
    shoot(first, 0, () => shoot(later, 0.5, () => {
        const a = File.Exists(first) ? File.LoadBytes(first) : null;
        const b = File.Exists(later) ? File.LoadBytes(later) : null;

        check("Seek moves a paused graph to the frame asked for",
              a !== null && b !== null && a.Length > 8 && b.Length > 8 &&
              b.Slice(1, 3).ToText() === "PNG" && a.ToHex() !== b.ToHex(),
              `${a ? a.Length : "no"} and ${b ? b.Length : "no"} bytes`);
        settle();
    }));
}

/* The bus's `tag` message: the tags an element finds, as `Probe.Media`'s
 * `Tags` (GStreamer's names, no picture, no translated description), with
 * their scope. `cover.mp3`'s title is an ID3 tag of the whole file, and it
 * arrives from the sink, scoped to the stream and more than once -- measured,
 * thirteen messages for 0.3 s, each with what had been found so far. */
function busTags() {
    const settle = once((why) => {
        if (why)
            fail("the bus's tag message carries the file's tags", why);
        done();
    });
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("filesrc", { location: "tests/media/cover.mp3" }));
    const dec  = pipe.Add(Media.Element("decodebin"));
    const seen = [];

    owed++;
    src.Link(dec);
    dec.On("pad-added", (pad) =>
        pad.Link(pipe.Add(Media.Element("fakesink", { sync: false, async: false })).Pad("sink")));
    pipe.Bus.On("tag", (name, tags, scope) => seen.push({ name, tags, scope }));
    pipe.Bus.On("error", (m, k) => {
        pipe.State = "Null";
        settle(m + " (" + k + ")");
    });
    pipe.Bus.On("eos", () => {
        pipe.State = "Null";
        const titled = seen.find((s) => s.tags.title === "Cover test");

        check("the bus's tag message carries the file's tags",
              titled !== undefined && titled.tags.artist === "Bintana" &&
              (titled.scope === "Global" || titled.scope === "Stream"),
              JSON.stringify(seen.map((s) => [s.name, s.scope, Dictionary.Keys(s.tags)])));
        check("...with no picture and no translated description in them",
              seen.every((s) => s.tags.image === undefined &&
                                s.tags["container-format"] === undefined &&
                                s.tags["audio-codec"] === undefined));
        settle();
    });
    pipe.State = "Playing";
}

/* `Duration` and `Position`, asked of a paused graph: once it has prerolled
 * it knows the length, and it stands at the start; before, neither is known
 * -- or the answer is a guess `-1` must not pretend to be. */
function durationPosition() {
    const settle = once((why) => {
        if (why)
            fail("Duration and Position answer after the preroll", why);
        done();
    });
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("filesrc", { location: "tests/media/clip.webm" }));
    const dec  = pipe.Add(Media.Element("decodebin"));

    check("Duration of a graph that has not started is -1", pipe.Duration === -1,
          String(pipe.Duration));
    owed++;
    src.Link(dec);
    dec.On("pad-added", (pad) =>
        pad.Link(pipe.Add(Media.Element("fakesink", { async: false })).Pad("sink")));
    pipe.Bus.On("error", (m, k) => {
        pipe.State = "Null";
        settle(m + " (" + k + ")");
    });
    pipe.Bus.On("async-done", () => {
        const length = pipe.Duration, at = pipe.Position;

        pipe.State = "Null";
        check("Duration and Position answer after the preroll",
              Math.abs(length - 1.02) < 0.05 && at >= 0 && at < 0.1,
              `Duration ${length}, Position ${at}`);
        settle();
    });
    pipe.State = "Paused";
}

function probeTagged() {
    const path   = "/tmp/bintana-media-probe.ogg";
    const settle = once((why) => {
        if (why)
            fail("Probe.Media reads the tags of an Ogg it was written", why);
        done();
    });
    const pipe = Media.Element("pipeline");
    const src  = pipe.Add(Media.Element("audiotestsrc", { "num-buffers": 40 }));
    const tag  = pipe.Add(Media.Element("taginject",
                     { tags: "title=\"Probe\",artist=\"Bintana\"" }));
    const conv = pipe.Add(Media.Element("audioconvert"));
    const enc  = pipe.Add(Media.Element("vorbisenc"));
    const mux  = pipe.Add(Media.Element("oggmux"));
    const out  = pipe.Add(Media.Element("filesink", { location: path }));

    owed++;
    src.Link(tag).Link(conv).Link(enc).Link(mux).Link(out);
    pipe.Bus.On("error", (m, k) => {
        pipe.State = "Null";
        settle(m + " (" + k + ")");
    });
    pipe.Bus.On("eos", () => {
        pipe.State = "Null";
        const r = Probe.Media(path);

        if (!r) {
            settle("it answered null");
            return;
        }
        check("Probe.Media reads the tags of an Ogg it was written",
              r.Title === "Probe" && r.Artist === "Bintana",
              `"${r.Title}" by "${r.Artist}"`);
        check("...its container and codec by name",
              r.Container === "Ogg" && r.Audio.length === 1 && r.Audio[0].Codec === "Vorbis",
              `${r.Container} ${JSON.stringify(r.Audio)}`);
        check("...and no translated description in Tags",
              r.Tags["container-format"] === undefined && r.Tags["audio-codec"] === undefined,
              Dictionary.Keys(r.Tags).join(","));
        settle();
    });
    pipe.State = "Playing";
}

function rest() {
    probeFiles();
    probeTagged();
    seekFrame();
    busTags();
    durationPosition();
    silent();
    busDrop();
    restart();
    removedInTeardown();
    plain();
    tee();
    recorder();
    levels();
    decodebin();
    missing();
    lateChild();
}
