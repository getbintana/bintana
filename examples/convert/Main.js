"use strict";

/*
 * A media file into another audio format, from the command line:
 *
 *     bintana examples/convert [-i] in.flac out.mp3 [-b 192k] [-y]
 *
 * the shape of `ffmpeg -i in.flac out.mp3`. Anything GStreamer can read goes
 * in -- FLAC, MP3, Ogg, WAV, the sound of an MP4 or a WebM -- and the
 * extension of the output says what comes out: `.mp3`, `.ogg`, `.opus`,
 * `.flac`, `.wav` or `.m4a`. `-b` is the bitrate of a lossy one, `-y`
 * overwrites a file that is already there.
 *
 * ## What to read it for
 *
 *   - **A console program decodes.** This is a `main`: it runs in the core,
 *     `bintana`, with no window and no toolkit. `Media` is the core's media
 *     part (`bintana-media`), opened the first time the program touches it --
 *     a `main` that never does never loads GStreamer.
 *   - **The graph is the one gst-launch would build**, one element per name:
 *
 *         filesrc ! decodebin ! audioconvert ! audioresample
 *                 ! progressreport ! <encoder> [! <muxer>] ! filesink
 *
 *     `decodebin` finds the demuxer and the decoder by itself, which is what
 *     makes "anything goes in" true. `audioconvert` and `audioresample` turn
 *     its samples into what the encoder takes: Opus wants 48 kHz, an MP3
 *     encoder will not take 24-bit FLAC as it comes.
 *   - **`decodebin` has no source pad until it has read the file.** Its pads
 *     arrive through `pad-added`, one per stream, and the first audio one is
 *     linked to the chain. The others -- a video's picture, a second
 *     soundtrack -- go to a `fakesink` each, since a stream nobody takes would
 *     stop the whole graph.
 *   - **The tags travel by themselves.** Title, artist and album are events in
 *     the stream, and every element passes them on; the muxer or tagger at
 *     the end (`id3v2mux` for an MP3, `oggmux`, `mp4mux`, `flacenc` itself)
 *     writes them into the new file.
 *   - **`eos` on the bus is the end, and the file is only complete then.** A
 *     muxer writes its index last -- `mp4mux` its `moov`, `wavenc` its sizes
 *     -- so the program reports the result there and not before. A playing
 *     pipeline is something the console program is owed an answer by, so it
 *     does not end while the conversion runs.
 *   - `progressreport` passes the audio through untouched and posts a
 *     `progress` message once a second, which `Bus.On("element", ...)`
 *     receives as `(name, fields)`: `current` and `total` are seconds.
 */

/* What each output extension is made of: the encoders to try, in order --
 * the first one this machine has wins -- the property the bitrate goes in and
 * the unit it counts in, what `Set` configures on the encoder, and what goes
 * after it. A format with no `rate` is lossless and `-b` is refused there. */
const FORMATS = {
    mp3:  { encoders: ["lamemp3enc"], set: { target: "bitrate", cbr: true },
            rate: ["bitrate", 1], after: ["id3v2mux"] },
    ogg:  { encoders: ["vorbisenc"], rate: ["bitrate", 1000], after: ["oggmux"] },
    opus: { encoders: ["opusenc"],   rate: ["bitrate", 1000], after: ["oggmux"] },
    flac: { encoders: ["flacenc"] },
    wav:  { encoders: ["wavenc"] },
    m4a:  { encoders: ["fdkaacenc", "avenc_aac"], rate: ["bitrate", 1000],
            after: ["mp4mux"] },
};

function Main() {
    let options;
    try {
        options = parse(Application.Arguments);
    } catch (e) {
        Logger.Error(e.message);
        if (e instanceof UsageError)
            Logger.Error("usage: bintana examples/convert [-i] in.flac out.mp3 [-b 192k] [-y]");
        Application.Quit(2);
        return;
    }

    try {
        convert(options);
    } catch (e) {
        Logger.Error(e.message);
        Application.Quit(1);
    }
}

/* A command line of the wrong shape, as against one naming the wrong file:
 * only the first is answered with the usage line. */
class UsageError extends Error {}

/* The command line: an input and an output, in that order, `-i` before the
 * input if you like, `-b <kbit/s>` and `-y` anywhere. */
function parse(args) {
    const files = [];
    let kbps = 0, overwrite = false;

    for (let i = 0; i < args.length; i++) {
        const a = args[i];

        if (a === "-i") {
            continue;
        } else if (a === "-y") {
            overwrite = true;
        } else if (a === "-b") {
            const text = (args[++i] || "").toLowerCase();
            kbps = Number(text.endsWith("k") ? text.slice(0, -1) : text);
            if (!(kbps > 0))
                throw new UsageError(`-b takes a bitrate in kbit/s, like 192k -- not "${args[i] || ""}"`);
        } else if (a.startsWith("-")) {
            throw new UsageError(`unknown option ${a}`);
        } else {
            files.push(a);
        }
    }
    if (files.length !== 2)
        throw new UsageError("give one file to read and one to write");

    const [input, output] = files;
    const ext    = extension(output);
    const format = FORMATS[ext];

    if (!format)
        throw new Error(`${output}: cannot tell what to write from ".${ext}" -- ` +
                        `name it ${Dictionary.Keys(FORMATS).map((e) => "." + e).join(", ")}`);
    if (kbps && !format.rate)
        throw new Error(`.${ext} is lossless: there is no bitrate to choose`);
    if (!File.Exists(input))
        throw new Error(`${input}: no such file`);
    if (File.Absolute(input) === File.Absolute(output))
        throw new Error("the input and the output are the same file");
    if (File.Exists(output) && !overwrite)
        throw new Error(`${output} is already there -- -y writes over it`);

    return { input, output, format, kbps };
}

function extension(path) {
    const name = File.Name(path);
    const dot  = name.lastIndexOf(".");
    return dot < 0 ? "" : name.slice(dot + 1).toLowerCase();
}

/* The first of `names` this machine has, or the sentence that says none. */
function element(names, what) {
    for (const name of names) {
        try {
            return Media.Element(name);
        } catch (e) {
            /* not installed here: try the next */
        }
    }
    throw new Error(`no ${what} on this machine: GStreamer has none of ${names.join(", ")}`);
}

function convert({ input, output, format, kbps }) {
    if (!Media.Available)
        throw new Error("this runtime has no media engine (Media.Available is false)");

    const pipe     = Media.Element("pipeline");
    const source   = pipe.Add(Media.Element("filesrc", { location: input }));
    const decoder  = pipe.Add(Media.Element("decodebin"));
    const convert  = pipe.Add(Media.Element("audioconvert"));
    const resample = pipe.Add(Media.Element("audioresample"));
    const progress = pipe.Add(Media.Element("progressreport",
                                            { silent: true, "update-freq": 1 }));
    const encoder  = pipe.Add(element(format.encoders, `.${extension(output)} encoder`));
    const tail     = (format.after || []).map((name) => pipe.Add(element([name], name)));
    const sink     = pipe.Add(Media.Element("filesink", { location: output }));

    for (const name of Dictionary.Keys(format.set || {}))
        encoder.Set(name, format.set[name]);
    if (kbps)
        encoder.Set(format.rate[0], kbps * format.rate[1]);

    source.Link(decoder);
    convert.Link(resample).Link(progress).Link(encoder);
    let last = encoder;
    for (const next of tail)
        last = last.Link(next);
    last.Link(sink);

    const watch = new Stopwatch();
    let linked  = false;

    /* One pad per stream, once the file has been read: the first sound is
     * the one converted, and every other stream is taken and dropped. */
    decoder.On("pad-added", (pad) => {
        if (!linked && pad.Caps.startsWith("audio/")) {
            pad.Link(convert.Pad("sink"));
            linked = true;
        } else {
            pad.Link(pipe.Add(Media.Element("fakesink", { sync: false })).Pad("sink"));
        }
    });
    decoder.On("no-more-pads", () => {
        if (!linked)
            fail(`${input} has no sound in it`);
    });

    pipe.Bus.On("element", (name, fields) => {
        if (name === "progress" && fields.total > 0)
            print(`  ${clock(fields.current)} of ${clock(fields.total)}  (${fields.percent}%)`);
    });
    pipe.Bus.On("error", (message) => fail(`${input}: ${message}`));
    pipe.Bus.On("eos", () => {
        pipe.State = "Null";
        const size = File.Info(output).Size;
        print(`${output}: ${(size / 1048576).toFixed(1)} MB in ` +
              `${(watch.Elapsed / 1000).toFixed(1)} s`);
    });

    function fail(message) {
        pipe.State = "Null";
        /* What a half-written file would be is a file that lies about being
         * done: it goes. */
        if (File.Exists(output))
            File.Delete(output);
        Logger.Error(message);
        Application.Quit(1);
    }

    print(`${input} -> ${output}`);
    watch.Start();
    pipe.State = "Playing";
}

function clock(seconds) {
    const s = Math.max(0, Math.round(seconds));
    return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}
