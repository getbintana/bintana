/*
 * A media file into another: `ffmpeg -i in.flac out.mp3`, as a call.
 *
 *     Transcode.Start("in.flac", "out.mp3", {
 *         Bitrate:    192,                                 // kbit/s, lossy only
 *         OnProgress: (at, total) => bar.Value = 100 * at / total,
 *         OnDone:     (r) => Console.WriteLine(`${r.Output}: ${r.Bytes} bytes`),
 *         OnError:    (message) => Message.Error("{0}", message),
 *     });
 *     Transcode.Start("clip.mp4", "clip.webm", { Width: 640 });
 *     Transcode.Start("clip.mp4", "thumb.png", { At: 10, Width: 320 });
 *
 * Anything GStreamer reads goes in, and the output's extension says what comes
 * out: sound (`.mp3`, `.ogg`, `.opus`, `.flac`, `.wav`, `.m4a`), a video
 * (`.webm`, `.mkv`, `.mp4`) or **one picture** (`.png`, `.jpg`) -- the frame at
 * `At`, a thumbnail. Title, artist and album travel into a new sound or video
 * file. It is the runtime's `Media` elements and nothing else, so it works in
 * a window and in a `main` alike, and where the media part is not installed it
 * says so at `Start`.
 *
 * The graph is the one gst-launch would build, a branch per kind of stream the
 * output keeps:
 *
 *     filesrc ! decodebin
 *       sound:   ! queue ! audioconvert ! audioresample ! <encoder> ! queue
 *       picture: ! queue ! videoconvert ! videoscale ! capsfilter ! <encoder>
 *                [! <parser>] ! queue
 *     ... ! <muxer> ! filesink
 *
 * and it starts the way a player does: Paused, `async-done`, `Seek(At)` when
 * there is one -- a picture's only -- and `async-done` again, then Playing. A
 * picture's encoder is in snapshot mode: one frame, then the end of the stream.
 *
 * Three decisions worth knowing:
 *
 *   refusals first   a wrong extension, a bitrate for a lossless format, an
 *                    input that is not there, an output that is (without
 *                    `Overwrite`), a missing encoder -- and, because `Start`
 *                    reads the input with `Probe.Media` first, an input that
 *                    is not media, has no sound for a sound file or no picture
 *                    for a picture, or is shorter than `At`: all thrown by
 *                    `Start`, before any file is touched. `OnError` is what
 *                    only converting shows: a file damaged halfway, a disk full.
 *   no half files    an output that did not finish is deleted, on an error and
 *                    on `Stop`: a muxer writes its index last (`mp4mux` its
 *                    `moov`, `wavenc` its sizes), and a file without it looks
 *                    finished to whoever finds it.
 *   only what it has a branch is built only for a stream the input has: a
 *                    muxer waits for every pad it was given, so a picture
 *                    branch into a sound-only input would wait for ever. A
 *                    `.webm` of a song is a WebM with sound and no picture.
 */
"use strict";

/* The encoders a branch may use, in order -- the first one this machine has
 * wins -- each with the property its bitrate goes in and the unit that counts
 * in, what `Set` configures on it, and the parser that goes after it. */
const TRANSCODE_H264 = [
    { name: "x264enc", rate: ["bitrate", 1], set: { "speed-preset": "veryfast" },
      parse: "h264parse" },
    { name: "openh264enc", rate: ["bitrate", 1000], set: { bitrate: 2000000 },
      parse: "h264parse" },
];
const TRANSCODE_VP8 = [
    { name: "vp8enc", rate: ["target-bitrate", 1000],
      set: { deadline: 1, "target-bitrate": 2000000 } },
];
const TRANSCODE_OPUS   = [{ name: "opusenc", rate: ["bitrate", 1000] }];
const TRANSCODE_VORBIS = [{ name: "vorbisenc", rate: ["bitrate", 1000] }];
const TRANSCODE_AAC    = [{ name: "fdkaacenc", rate: ["bitrate", 1000] },
                          { name: "avenc_aac", rate: ["bitrate", 1000] }];

/* What each output extension is made of: its kind, the encoders of the
 * branches it keeps, and what goes after them -- the muxer, or a tagger. A
 * sound format with no `rate` on its encoder is lossless.
 *
 * A `Map` and not an object: an extension is whatever a person typed, and
 * `{}["constructor"]` answers. */
const TRANSCODE_FORMATS = new Map([
    ["mp3",  { kind: "sound", after: ["id3v2mux"],
               audio: [{ name: "lamemp3enc", rate: ["bitrate", 1],
                         set: { target: "bitrate", cbr: true } }] }],
    ["ogg",  { kind: "sound", after: ["oggmux"], audio: TRANSCODE_VORBIS }],
    ["opus", { kind: "sound", after: ["oggmux"], audio: TRANSCODE_OPUS }],
    ["flac", { kind: "sound", audio: [{ name: "flacenc" }] }],
    ["wav",  { kind: "sound", audio: [{ name: "wavenc" }] }],
    ["m4a",  { kind: "sound", after: ["mp4mux"], audio: TRANSCODE_AAC }],
    ["webm", { kind: "video", after: ["webmmux"], video: TRANSCODE_VP8,
               audio: [...TRANSCODE_OPUS, ...TRANSCODE_VORBIS] }],
    ["mkv",  { kind: "video", after: ["matroskamux"],
               video: [...TRANSCODE_H264, ...TRANSCODE_VP8],
               audio: [...TRANSCODE_OPUS, ...TRANSCODE_VORBIS] }],
    ["mp4",  { kind: "video", after: ["mp4mux"], video: TRANSCODE_H264,
               audio: TRANSCODE_AAC }],
    ["png",  { kind: "picture", video: [{ name: "pngenc", set: { snapshot: true } }] }],
    ["jpg",  { kind: "picture", video: [{ name: "jpegenc", set: { snapshot: true } }] }],
    ["jpeg", { kind: "picture", video: [{ name: "jpegenc", set: { snapshot: true } }] }],
]);

function transcodeExtension(path) {
    const name = Path.Name(path);
    const dot  = name.lastIndexOf(".");
    return dot < 0 ? "" : name.slice(dot + 1).toLowerCase();
}

/* An element by name, or null when this machine has none. */
function transcodeElement(name, props) {
    try {
        return Media.Element(name, props);
    } catch (e) {
        return null;   /* not installed here */
    }
}

/* The first encoder of a list this machine has: `{ spec, element }`, or null. */
function transcodePick(specs) {
    for (const spec of specs || []) {
        const element = transcodeElement(spec.name);
        if (element)
            return { spec, element };
    }
    return null;
}

/* A number option: absent, or positive. */
function transcodePositive(o, name, unit) {
    const v = o[name];
    if (v === undefined || v === null)
        return;
    if (typeof v !== "number" || !(v > 0))
        throw new TypeError(`${name} is ${unit}, a positive number -- not ${v}`);
}

export class Transcode {

    _pipe; _output; _options; _info; _running = false; _watch;

    /**
     * the extensions an output may have -- sound (`mp3`, `ogg`, `opus`,
     * `flac`, `wav`, `m4a`), video (`webm`, `mkv`, `mp4`) and one picture
     * (`png`, `jpg`) -- whether or not this machine has their encoders; ask
     * `Encoder` for that
     */
    static Formats() {
        return [...TRANSCODE_FORMATS.keys()];
    }

    /**
     * the GStreamer encoder this machine would use for an extension -- the
     * picture's for a video or a picture (`"vp8enc"` for `"webm"`), the
     * sound's for a sound file (`"lamemp3enc"` for `"mp3"`) -- or `null` when
     * it has none of the ones that format takes, or the extension is not one
     * of `Formats()`. A leading dot is accepted
     */
    static Encoder(extension) {
        let ext = String(extension).toLowerCase();

        if (ext.startsWith("."))
            ext = ext.slice(1);

        const format = TRANSCODE_FORMATS.get(ext);

        if (!format || !Media.Available)
            return null;

        const picked = transcodePick(format.video || format.audio);
        return picked ? picked.spec.name : null;
    }

    /**
     * starts turning `input` into `output`, whose extension says what it is,
     * and answers the running `Transcode`. `options`: `Bitrate` (the sound's,
     * kbit/s, a lossy format only), `VideoBitrate` (kbit/s), `Width` (pixels
     * across, the picture's shape kept), `At` (for a `.png` or `.jpg`, the
     * second the frame is taken at; refused for anything else), `Overwrite`
     * (write over an output that is there), `OnProgress(seconds, total)` about
     * once a second, `OnDone({ Output, Bytes, Seconds })` once the file is
     * complete, `OnError(message)` when it failed -- the half-written output
     * is deleted then. **What is wrong before converting is thrown here**,
     * before any file is touched: an extension it does not write, a bitrate
     * for a lossless one, an input that is not there, not media, with no
     * sound for a sound file or no picture for a picture, shorter than `At`,
     * an output that is there (without `Overwrite`), an encoder this machine
     * lacks, a runtime without its media part. A running conversion keeps a
     * `main` going until it ends
     * @options Bitrate, VideoBitrate, Width, At, Overwrite, OnProgress, OnDone, OnError
     */
    static Start(input, output, options = undefined) {
        __bta_refuse(options, "Transcode", "Start");
        const o      = options || {};
        const ext    = transcodeExtension(output);
        const format = TRANSCODE_FORMATS.get(ext);

        if (!format)
            throw new Error(`${output}: Transcode cannot tell what to write from ".${ext}" ` +
                            `-- name it ${Transcode.Formats().map((e) => "." + e).join(", ")}`);
        transcodePositive(o, "Bitrate", "kbit/s");
        transcodePositive(o, "VideoBitrate", "kbit/s");
        transcodePositive(o, "Width", "pixels");
        if (o.At !== undefined && o.At !== null &&
            (typeof o.At !== "number" || !(o.At >= 0)))
            throw new TypeError(`At is seconds into the input, 0 or more -- not ${o.At}`);
        /* **`At` is a picture's, not a cut.** A conversion starting from `At`
         * seeks a graph that has prerolled, and a muxer has written its header
         * by then: the flush throws it away and the file is broken -- measured,
         * every WebM, MKV, MP4, Ogg and M4A unreadable, and only the formats
         * with no muxer (MP3, WAV, Opus) whole. Refused rather than written. */
        if (o.At && format.kind !== "picture")
            throw new Error(`At is the frame a .png or .jpg is taken from; .${ext} ` +
                            "cannot start part way into its input");
        if (o.Bitrate && !(format.audio || []).some((s) => s.rate))
            throw new Error(`.${ext} has no sound bitrate to choose: it is lossless or a picture`);
        if (o.VideoBitrate && format.kind !== "video")
            throw new Error(`.${ext} has no video bitrate to choose: it is not a video`);
        if (!File.Exists(input))
            throw new Error(`${input}: no such file`);
        if (Path.Absolute(input) === Path.Absolute(output))
            throw new Error("the input and the output are the same file");
        if (File.Exists(output) && !o.Overwrite)
            throw new Error(`${output} is already there -- Overwrite: true writes over it`);
        if (!Media.Available)
            throw new Error("this runtime has no media engine (Media.Available is false; " +
                            "Runtime.Parts() says why)");

        /* What the input is, before a file is touched: a text file and a
         * video with no sound used to be found by the graph, after the output
         * was created, and arrive at `OnError`. `Probe.Media` reads it up to
         * its first frame -- tens of milliseconds -- and says these now. */
        const info = Probe.Media(input);
        if (!info)
            throw new Error(`${input} is not a media file this machine can read`);
        if (format.kind === "sound" && !info.Audio.length)
            throw new Error(`${input} has no sound in it`);
        if (format.kind === "picture" && !info.Video.length)
            throw new Error(`${input} has no picture in it`);
        if (format.kind === "video" && !info.Audio.length && !info.Video.length)
            throw new Error(`${input} has neither sound nor picture in it`);
        if (o.At && info.Duration > 0 && o.At >= info.Duration)
            throw new RangeError(`At: ${o.At} s is past the end of ${input}, ` +
                                 `which is ${info.Duration.toFixed(2)} s long`);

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

    /* An encoder, configured, or the sentence that says there is none. */
    _encoder(specs, ext, what, bitrate) {
        const picked = transcodePick(specs);

        if (!picked)
            throw new Error(`no .${ext} ${what} encoder on this machine: GStreamer has ` +
                            `none of ${specs.map((s) => s.name).join(", ")}`);
        for (const name of Dictionary.Keys(picked.spec.set || {}))
            picked.element.Set(name, picked.spec.set[name]);
        if (bitrate && picked.spec.rate)
            picked.element.Set(picked.spec.rate[0], bitrate * picked.spec.rate[1]);
        return picked;
    }

    /* The sound branch, first element to last: queue, convert, resample,
     * encoder, and a queue before a muxer. */
    _soundBranch(pipe, format, ext) {
        const first    = pipe.Add(Media.Element("queue"));
        const resample = first.Link(pipe.Add(Media.Element("audioconvert")))
                              .Link(pipe.Add(Media.Element("audioresample")));
        const picked   = this._encoder(format.audio, ext, "sound", this._options.Bitrate);
        let   last     = resample.Link(pipe.Add(picked.element));

        if (format.kind === "video")
            last = last.Link(pipe.Add(Media.Element("queue")));
        return { first, last };
    }

    /* The picture branch: queue, convert, scale to `Width` with square pixels
     * and the shape kept, encoder, its parser, and a queue before a muxer. */
    _pictureBranch(pipe, format, ext) {
        const first  = pipe.Add(Media.Element("queue"));
        const caps   = this._options.Width
                     ? `video/x-raw,width=${Math.round(this._options.Width / 2) * 2},` +
                       "pixel-aspect-ratio=1/1"
                     : "video/x-raw,pixel-aspect-ratio=1/1";
        const scaled = first.Link(pipe.Add(Media.Element("videoconvert")))
                            .Link(pipe.Add(Media.Element("videoscale")))
                            .Link(pipe.Add(Media.Element("capsfilter", { caps })));
        const picked = this._encoder(format.video, ext, "picture", this._options.VideoBitrate);
        let   last   = scaled.Link(pipe.Add(picked.element));

        if (picked.spec.parse) {
            const parser = transcodeElement(picked.spec.parse);
            if (!parser)
                throw new Error(`no ${picked.spec.parse} on this machine, which .${ext} needs`);
            last = last.Link(pipe.Add(parser));
        }
        if (format.kind === "video")
            last = last.Link(pipe.Add(Media.Element("queue")));
        return { first, last };
    }

    _build(input, format, ext) {
        const pipe    = Media.Element("pipeline");
        const source  = pipe.Add(Media.Element("filesrc", { location: input }));
        const decoder = pipe.Add(Media.Element("decodebin"));
        const info    = this._info;

        /* A branch only for a stream the input has: a muxer waits for every
         * pad it was given. */
        const sound   = format.audio && format.kind !== "picture" && info.Audio.length
                      ? this._soundBranch(pipe, format, ext) : null;
        const picture = format.video && format.kind !== "sound" && info.Video.length
                      ? this._pictureBranch(pipe, format, ext) : null;

        /* Progress is read where the stream the output is about passes. */
        const main = picture && format.kind === "video" ? picture : sound;
        if (main && format.kind !== "picture") {
            const progress = pipe.Add(Media.Element("progressreport",
                                                    { silent: true, "update-freq": 1 }));
            const head     = main.first;

            main.first = progress;
            progress.Link(head);
        }

        /* After the branches: the muxer or tagger the format names, then the
         * file; each branch goes into the head of that chain -- a muxer takes
         * both, on pads it makes for them. A picture, or a sound format with
         * nothing after its encoder, goes straight into the file. */
        const after = [];
        for (const name of format.after || []) {
            const next = transcodeElement(name);
            if (!next)
                throw new Error(`no ${name} on this machine, which .${ext} needs`);
            after.push(pipe.Add(next));
        }
        const sink = pipe.Add(Media.Element("filesink", { location: this._output }));
        let   head = sink;

        for (let i = after.length - 1; i >= 0; i--) {
            after[i].Link(head);
            head = after[i];
        }
        for (const branch of [sound, picture])
            if (branch)
                branch.last.Link(head);
        source.Link(decoder);

        /* One pad per stream, once the file has been read: the first sound
         * and the first picture go to their branches, and every other stream
         * -- one the output does not keep, a second soundtrack -- to a sink
         * that takes no part in the preroll, since a stream nobody takes would
         * stop the whole graph. */
        let soundTaken = false, pictureTaken = false;
        decoder.On("pad-added", (pad) => {
            if (sound && !soundTaken && pad.Caps.startsWith("audio/")) {
                soundTaken = true;
                pad.Link(sound.first.Pad("sink"));
            } else if (picture && !pictureTaken && pad.Caps.startsWith("video/")) {
                pictureTaken = true;
                pad.Link(picture.first.Pad("sink"));
            } else {
                pad.Link(pipe.Add(Media.Element("fakesink",
                                                { sync: false, async: false })).Pad("sink"));
            }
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

        /* Paused first, so a seek has a graph to move: `async-done` once it
         * has prerolled, `Seek(At)` and another `async-done` when there is an
         * `At`, then Playing. */
        let sought = !this._options.At;
        pipe.Bus.On("async-done", () => {
            if (!this._running || pipe.State === "Playing")
                return;
            if (!sought) {
                sought = true;
                try {
                    pipe.Seek(this._options.At);
                } catch (e) {
                    this._fail(`${input}: ${e.message}`);
                }
                return;
            }
            pipe.State = "Playing";
        });

        this._pipe    = pipe;
        this._running = true;
        this._watch   = new Stopwatch().Start();
        pipe.State = "Paused";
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
