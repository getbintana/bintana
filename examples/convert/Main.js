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
 *   - **The conversion is a library call**, `Transcode.Start` from
 *     `lib/media` (named in `uses`), and what is left here is the command
 *     line. `lib/media/Transcode.js` is where the graph is built -- `filesrc !
 *     decodebin ! audioconvert ! audioresample ! <encoder> [! <muxer>] !
 *     filesink` -- and is the file to read for how `decodebin`'s late pads,
 *     the tags and the end of stream work.
 *   - **Three kinds of failure, three roads.** A command line of the wrong
 *     shape is answered with the usage line; a file that cannot be had -- not
 *     there, already written, not media, with no sound, of a kind nothing
 *     encodes here -- is what `Start` throws, having read the input with
 *     `Probe.Media`; and what only converting shows -- a file damaged
 *     halfway -- arrives at `OnError`, after which the half written output is
 *     already gone.
 *   - **The program does not wait.** `Main` returns as soon as the conversion
 *     has started; a playing pipeline is something the console program is
 *     owed an answer by, so it does not end until `OnDone` or `OnError`.
 */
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

    const { input, output, kbps, overwrite } = options;

    /* `Start` would refuse it too, in the library's words (`Overwrite`); a
     * person at a shell typed `-y`. */
    if (File.Exists(output) && !overwrite) {
        Logger.Error(`${output} is already there -- -y writes over it`);
        Application.Quit(1);
        return;
    }
    try {
        Transcode.Start(input, output, {
            Bitrate:    kbps || undefined,
            Overwrite:  overwrite,
            OnProgress: (at, total) =>
                print(`  ${clock(at)} of ${clock(total)}  (${Math.round(100 * at / total)}%)`),
            OnDone: (r) =>
                print(`${r.Output}: ${(r.Bytes / 1048576).toFixed(1)} MB in ` +
                      `${r.Seconds.toFixed(1)} s`),
            OnError: (message) => {
                Logger.Error(message);
                Application.Quit(1);
            },
        });
    } catch (e) {
        Logger.Error(e.message);
        Application.Quit(1);
        return;
    }
    print(`${input} -> ${output}`);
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

    return { input: files[0], output: files[1], kbps, overwrite };
}

function clock(seconds) {
    const s = Math.max(0, Math.round(seconds));
    return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}
