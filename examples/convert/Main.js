"use strict";

/*
 * A media file into another, from the command line:
 *
 *     bintana examples/convert [-i] in.flac out.mp3 [-b 192k] [-y]
 *     bintana examples/convert clip.mp4 clip.webm -w 640 -b:v 1500k
 *     bintana examples/convert clip.mp4 thumb.png -ss 12.5 -w 320
 *
 * the shape of `ffmpeg -i in.flac out.mp3`. Anything GStreamer can read goes
 * in, and the extension of the output says what comes out: sound (`.mp3`,
 * `.ogg`, `.opus`, `.flac`, `.wav`, `.m4a`), a video (`.webm`, `.mkv`,
 * `.mp4`), or one picture (`.png`, `.jpg`) -- the frame at `-ss` seconds.
 * `-w` scales the picture to that width keeping its shape,
 * `-b` (or `-b:a`) and `-b:v` are the sound's and the picture's bitrates, and
 * `-y` overwrites a file that is already there.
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
 *   - **What a person reads goes to the terminal, not to a log.** The usage
 *     line and a refusal are `Console.Error`: stderr, with the program's name
 *     in front the way a Unix tool says it, and no `Error:` level -- a typo on
 *     a command line is not a diagnosis. The progress is `Console.Status`, one
 *     line rewritten in place on stderr and nothing at all when stderr is not
 *     a terminal, so `convert … > log.txt` keeps the log to the one line that
 *     says what was written.
 *   - **The program does not wait.** `Main` returns as soon as the conversion
 *     has started; a playing pipeline is something the console program is
 *     owed an answer by, so it does not end until `OnDone` or `OnError`.
 */
function Main() {
    let options;
    try {
        options = parse(Application.Arguments);
    } catch (e) {
        Console.Error(`convert: ${e.message}`);
        if (e instanceof UsageError)
            Console.Error("usage: bintana examples/convert [-i] in out [-ss 12.5] [-w 640] [-b 192k] [-b:v 2000k] [-y]");
        Application.Quit(2);
        return;
    }

    const { input, output, kbps, videoKbps, at, width, overwrite } = options;

    /* `Start` would refuse it too, in the library's words (`Overwrite`); a
     * person at a shell typed `-y`. */
    if (File.Exists(output) && !overwrite) {
        Console.Error(`convert: ${output} is already there -- -y writes over it`);
        Application.Quit(1);
        return;
    }
    try {
        Transcode.Start(input, output, {
            Bitrate:      kbps || undefined,
            VideoBitrate: videoKbps || undefined,
            At:           at || undefined,
            Width:        width || undefined,
            Overwrite:    overwrite,
            OnProgress: (at, total) =>
                Console.Status(`${clock(at)} of ${clock(total)}  (${Math.round(100 * at / total)}%)`),
            OnDone: (r) => {
                Console.Status();
                Console.WriteLine(`${r.Output}: ${(r.Bytes / 1048576).toFixed(1)} MB in ${r.Seconds.toFixed(1)} s`);
            },
            OnError: (message) => {
                Console.Status();
                Console.Error(`convert: ${message}`);
                Application.Quit(1);
            },
        });
    } catch (e) {
        Console.Error(`convert: ${e.message}`);
        Application.Quit(1);
        return;
    }
    Console.WriteLine(`${input} -> ${output}`);
}

/* A command line of the wrong shape, as against one naming the wrong file:
 * only the first is answered with the usage line. */
class UsageError extends Error {}

/* The command line: an input and an output, in that order, `-i` before the
 * input if you like, `-b <kbit/s>` and `-y` anywhere. */
function parse(args) {
    const files = [];
    let kbps = 0, videoKbps = 0, at = 0, width = 0, overwrite = false;

    /* The number after an option, positive (or 0 where `zero` says so); a
     * bitrate may end in `k`, as ffmpeg's do. */
    const number = (i, option, unit, zero) => {
        const text  = (args[i] || "").toLowerCase();
        const value = Number(text.endsWith("k") ? text.slice(0, -1) : text);
        if (text === "" || !(zero ? value >= 0 : value > 0))
            throw new UsageError(`${option} takes ${unit} -- not "${args[i] || ""}"`);
        return value;
    };

    for (let i = 0; i < args.length; i++) {
        const a = args[i];

        if (a === "-i") {
            continue;
        } else if (a === "-y") {
            overwrite = true;
        } else if (a === "-b" || a === "-b:a") {
            kbps = number(++i, a, "a bitrate in kbit/s, like 192k");
        } else if (a === "-b:v") {
            videoKbps = number(++i, a, "a bitrate in kbit/s, like 2000k");
        } else if (a === "-ss") {
            at = number(++i, a, "seconds into the input, like 12.5", true);
        } else if (a === "-w") {
            width = number(++i, a, "a width in pixels, like 640");
        } else if (a.startsWith("-")) {
            throw new UsageError(`unknown option ${a}`);
        } else {
            files.push(a);
        }
    }
    if (files.length !== 2)
        throw new UsageError("give one file to read and one to write");

    return { input: files[0], output: files[1], kbps, videoKbps, at, width, overwrite };
}

function clock(seconds) {
    const s = Math.max(0, Math.round(seconds));
    return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}
