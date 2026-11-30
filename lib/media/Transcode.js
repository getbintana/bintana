/*
 * A media file into another audio format: `ffmpeg -i in.flac out.mp3`, as a
 * call.
 *
 *     Transcode.Start("in.flac", "out.mp3", {
 *         Bitrate:    192,                                 // kbit/s, lossy only
 *         OnProgress: (at, total) => bar.Value = 100 * at / total,
 *         OnDone:     (r) => print(`${r.Output}: ${r.Bytes} bytes`),
 *         OnError:    (message) => Message.Error("{0}", message),
 *     });
 *
 * Anything GStreamer reads goes in -- FLAC, MP3, Ogg, WAV, the sound of an MP4
 * or a WebM -- and the output's extension says what comes out: `.mp3`, `.ogg`,
 * `.opus`, `.flac`, `.wav` or `.m4a`. Title, artist and album travel into the
 * new file. It is the runtime's `Media` elements and nothing else, so it works
 * in a window and in a `main` alike, and where the media part is not
 * installed it says so at `Start`.
 *
 * The graph is the one gst-launch would build:
 *
 *     filesrc ! decodebin ! audioconvert ! audioresample
 *             ! progressreport ! <encoder> [! <muxer>] ! filesink
 *
 * Two decisions worth knowing:
 *
 *   refusals first   a wrong extension, a bitrate for a lossless format, an
 *                    input that is not there, an output that is (without
 *                    `Overwrite`), a missing encoder -- and, because `Start`
 *                    reads the input with `Probe.Media` first, an input that
 *                    is not media or has no sound: all thrown by `Start`,
 *                    before any file is touched. `OnError` is what only
 *                    converting shows: a file damaged halfway, a disk full.
 *   no half files    an output that did not finish is deleted, on an error and
 *                    on `Stop`: a muxer writes its index last (`mp4mux` its
 *                    `moov`, `wavenc` its sizes), and a file without it looks
 *                    finished to whoever finds it.
 */
"use strict";

/* What each output extension is made of: the encoders to try, in order --
 * the first one this machine has wins -- the property the bitrate goes in and
 * the unit it counts in, what `Set` configures on the encoder, and what goes
 * after it. A format with no `rate` is lossless. */
/* A `Map` and not an object: an extension is whatever a person typed, and
 * `{}["constructor"]` answers. */
const TRANSCODE_FORMATS = new Map([
    ["mp3",  { encoders: ["lamemp3enc"], set: { target: "bitrate", cbr: true },
               rate: ["bitrate", 1], after: ["id3v2mux"] }],
    ["ogg",  { encoders: ["vorbisenc"], rate: ["bitrate", 1000], after: ["oggmux"] }],
    ["opus", { encoders: ["opusenc"],   rate: ["bitrate", 1000], after: ["oggmux"] }],
    ["flac", { encoders: ["flacenc"] }],
    ["wav",  { encoders: ["wavenc"] }],
    ["m4a",  { encoders: ["fdkaacenc", "avenc_aac"], rate: ["bitrate", 1000],
               after: ["mp4mux"] }],
]);

function transcodeExtension(path) {
    const name = File.Name(path);
    const dot  = name.lastIndexOf(".");
    return dot < 0 ? "" : name.slice(dot + 1).toLowerCase();
}

/* The first of `names` this machine has, or null. */
function transcodeElement(names) {
    for (const name of names) {
        try {
            return Media.Element(name);
        } catch (e) {
            /* not installed here: try the next */
        }
    }
    return null;
}

export class Transcode {

    _pipe; _output; _options; _info; _running = false; _watch;

    /**
     * the extensions an output may have -- `["mp3", "ogg", "opus", "flac",
     * "wav", "m4a"]` -- whether or not this machine has their encoders; ask
     * `Encoder` for that
     */
    static Formats() {
        return [...TRANSCODE_FORMATS.keys()];
    }

    /**
     * the GStreamer encoder this machine would use for an extension
     * (`"lamemp3enc"` for `"mp3"`), or `null` when it has none of the ones
     * that format takes, or the extension is not one of `Formats()`. A
     * leading dot is accepted
     */
    static Encoder(extension) {
        let ext = String(extension).toLowerCase();

        if (ext.startsWith("."))
            ext = ext.slice(1);

        const format = TRANSCODE_FORMATS.get(ext);

        if (!format || !Media.Available)
            return null;
        return format.encoders.find((name) => transcodeElement([name]) !== null) || null;
    }

    /**
     * starts turning `input` into `output`, whose extension says the format,
     * and answers the running `Transcode`. `options`: `Bitrate` (kbit/s, a
     * lossy format only), `Overwrite` (write over an output that is there),
     * `OnProgress(seconds, total)` about once a second, `OnDone({ Output,
     * Bytes, Seconds })` once the file is complete, `OnError(message)` when
     * it failed -- the half-written output is deleted then. **What is wrong
     * before converting is thrown here**, before any file is touched: an
     * extension it does not write, a bitrate for a lossless one, an input
     * that is not there, not media or has no sound (`Probe.Media` reads it
     * first), an output that is there (without `Overwrite`), an encoder this
     * machine lacks, a runtime without its media part. A playing conversion
     * keeps a `main` running until it ends
     */
    static Start(input, output, options) {
        const o      = options || {};
        const ext    = transcodeExtension(output);
        const format = TRANSCODE_FORMATS.get(ext);

        if (!format)
            throw new Error(`${output}: Transcode cannot tell what to write from ".${ext}" ` +
                            `-- name it ${Transcode.Formats().map((e) => "." + e).join(", ")}`);
        if (o.Bitrate !== undefined && o.Bitrate !== null) {
            if (!format.rate)
                throw new Error(`.${ext} is lossless: there is no bitrate to choose`);
            if (typeof o.Bitrate !== "number" || !(o.Bitrate > 0))
                throw new TypeError(`Bitrate is kbit/s, a positive number -- not ${o.Bitrate}`);
        }
        if (!File.Exists(input))
            throw new Error(`${input}: no such file`);
        if (File.Absolute(input) === File.Absolute(output))
            throw new Error("the input and the output are the same file");
        if (File.Exists(output) && !o.Overwrite)
            throw new Error(`${output} is already there -- Overwrite: true writes over it`);
        if (!Media.Available)
            throw new Error("this runtime has no media engine (Media.Available is false; " +
                            "Application.Parts() says why)");

        /* What the input is, before a file is touched: a text file and a
         * video with no sound used to be found by the graph, after the output
         * was created, and arrive at `OnError`. `Probe.Media` reads it up to
         * its first frame -- tens of milliseconds -- and says both now. */
        const info = Probe.Media(input);
        if (!info)
            throw new Error(`${input} is not a media file this machine can read`);
        if (!info.Audio.length)
            throw new Error(`${input} has no sound in it`);

        const job = new Transcode();
        job._output  = output;
        job._options = o;
        job._info    = info;
        job._build(input, format, ext);
        return job;
    }

    /**
     * the file being written. Read-only
     */
    get Output() { return this._output; }

    /**
     * what the input is, as `Probe.Media` answered it before converting:
     * its length (`Input.Duration`, the total a progress bar needs from the
     * start), its streams, its title and cover. Read-only
     */
    get Input() { return this._info; }

    /**
     * whether it is still converting: from `Start` until `OnDone`, `OnError`
     * or `Stop`. Read-only
     */
    get Running() { return this._running; }

    /**
     * gives up: the conversion stops, the half-written output is deleted, and
     * neither `OnDone` nor `OnError` is called. Nothing when it is not running
     */
    Stop() {
        if (!this._running)
            return;
        this._finish();
        this._discard();
    }

    /* ------------------------------------------------------------ the graph */

    _build(input, format, ext) {
        const pipe     = Media.Element("pipeline");
        const source   = pipe.Add(Media.Element("filesrc", { location: input }));
        const decoder  = pipe.Add(Media.Element("decodebin"));
        const convert  = pipe.Add(Media.Element("audioconvert"));
        const resample = pipe.Add(Media.Element("audioresample"));
        const progress = pipe.Add(Media.Element("progressreport",
                                                { silent: true, "update-freq": 1 }));
        const enc      = transcodeElement(format.encoders);

        if (!enc)
            throw new Error(`no .${ext} encoder on this machine: GStreamer has none of ` +
                            format.encoders.join(", "));

        const encoder = pipe.Add(enc);
        let   last    = encoder;

        for (const name of format.after || []) {
            const next = transcodeElement([name]);
            if (!next)
                throw new Error(`no ${name} on this machine, which .${ext} needs`);
            last = last.Link(pipe.Add(next));
        }
        last.Link(pipe.Add(Media.Element("filesink", { location: this._output })));

        for (const name of Dictionary.Keys(format.set || {}))
            encoder.Set(name, format.set[name]);
        if (this._options.Bitrate)
            encoder.Set(format.rate[0], this._options.Bitrate * format.rate[1]);

        source.Link(decoder);
        convert.Link(resample).Link(progress).Link(encoder);

        /* One pad per stream, once the file has been read: the first sound is
         * the one converted, and every other stream -- a video's picture, a
         * second soundtrack -- goes to a fakesink, since a stream nobody takes
         * would stop the whole graph. */
        let linked = false;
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
                this._fail(`${input} has no sound in it`);
        });

        pipe.Bus.On("element", (name, fields) => {
            if (name === "progress" && fields.total > 0 && this._options.OnProgress)
                this._options.OnProgress(fields.current, fields.total);
        });
        pipe.Bus.On("error", (message) => this._fail(`${input}: ${message}`));
        pipe.Bus.On("eos", () => {
            const seconds = this._watch.Elapsed / 1000;

            this._finish();
            if (this._options.OnDone)
                this._options.OnDone({ Output: this._output,
                                       Bytes: File.Info(this._output).Size,
                                       Seconds: seconds });
        });

        this._pipe    = pipe;
        this._running = true;
        this._watch   = new Stopwatch().Start();
        pipe.State = "Playing";
    }

    _finish() {
        this._running = false;
        if (this._pipe)
            this._pipe.State = "Null";
    }

    _discard() {
        if (File.Exists(this._output))
            File.Delete(this._output);
    }

    _fail(message) {
        if (!this._running)
            return;
        this._finish();
        this._discard();
        if (this._options.OnError)
            this._options.OnError(message);
        else
            Logger.Error(message);
    }
}
