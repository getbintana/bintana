/*
 * The packaging step, from a shell or from a build:
 *
 *   ./build/bintana tools/pack <project> <out> [--finish-args <a,b,c>]
 *   tools/pack.sh <project> <out> [--finish-args <a,b,c>]
 *   tools/pack.sh --nsis <project> <out> [--exe <file>] [--prefix <tree>]
 *                        [--with <path>]... [--file <ext>[=<description>]]...
 *                        [--scheme <name>]...
 *
 * The first form writes the files a Flatpak is built from -- the metainfo,
 * the `.desktop`, the icon and the manifest -- into `<out>`, which is then a
 * build context: `flatpak-builder <out>/<id>.json` builds it. The second
 * builds the Windows installer instead: the NSIS script out of the metainfo,
 * the payload staged from `--prefix` (or the tree this runtime runs from)
 * and the setup compiled with `makensis` -- on Windows, where both halves
 * run. What each file has to say is `lib/package`'s, and so are the refusals;
 * this is the command line.
 *
 * **`--with` is what an installer carries of the tree besides the runtime**,
 * one path relative to it per flag: the IDE's takes the examples, the
 * runtime's documentation and the bundled NSIS. A path the tree does not have
 * is refused, never skipped.
 *
 * **`--file` and `--scheme` are what the installed application opens**: an
 * extension (`invoice`, or `invoice=Invoice` to name the type) or a URL scheme
 * (`myapp`), registered for the user and removed by the uninstaller. The
 * project format has no word for them, so they are the installer's.
 *
 * **`--finish-args` is how an application asks for more than a window.**  The
 * default is the four permissions an ordinary application needs, and a program
 * that opens the user's files adds `--filesystem=home` (or a narrower one) --
 * without it its file dialog browses a sandbox that has nothing in it.
 *
 * A console project, so it needs no display and can run in a build.
 */
"use strict";

function Main() {
    const args = Application.Arguments;

    if (args[0] === "--nsis")
        return nsis(args.slice(1));

    let project = "";
    let out     = "";
    let finish  = null;

    for (let i = 0; i < args.length; i++) {
        if (args[i] === "--finish-args") {
            finish = (args[++i] || "").split(",").filter((a) => a !== "");
        } else if (!project) {
            project = args[i];
        } else if (!out) {
            out = args[i];
        } else {
            project = "";
            break;
        }
    }

    if (!project || !out) {
        Console.WriteLine("usage: pack <project> <out> [--finish-args <a,b,c>]");
        Console.WriteLine("       pack --nsis <project> <out> [--exe <file>] [--prefix <tree>] [--with <path>]...\n" +
              "            [--file <ext>[=<description>]]... [--scheme <name>]...");
        Application.Quit(2);
        return;
    }

    let written;
    try {
        written = Package.Write(project, out, finish ? { FinishArgs: finish } : {});
    } catch (e) {
        Console.WriteLine(`pack: ${e.message}`);
        Application.Quit(1);
        return;
    }

    Console.WriteLine(`id:       ${written.Id}`);
    Console.WriteLine(`command:  ${written.Command}`);
    Console.WriteLine(`manifest: ${written.Manifest}`);
    Console.WriteLine(`metainfo: ${written.Metainfo}`);
    Console.WriteLine(`desktop:  ${written.Desktop}`);
    if (written.Icon)
        Console.WriteLine(`icon:     ${written.Icon}`);
    carries(written.Data);
    Application.Quit(0);
}

/*
 * The Windows installer, for a build: script, payload and compiler, out of
 * `lib/package/Nsis.js`. `<out>` is the build context the three share; the
 * setup executable goes to `--exe`, or beside the script under the name the
 * script itself defaults to. A refusal is `pack: ` and the sentence, like the
 * Flatpak half above.
 */
function nsis(args) {
    let project = "";
    let out     = "";
    let exe     = "";
    let prefix  = "";
    const extra = [];
    const files = [], schemes = [];

    for (let i = 0; i < args.length; i++) {
        if (args[i] === "--exe")
            exe = args[++i] || "";
        else if (args[i] === "--prefix")
            prefix = args[++i] || "";
        else if (args[i] === "--with")
            extra.push(args[++i] || "");
        else if (args[i] === "--file") {
            /* `invoice` or `invoice=Invoice`: the extension, and the name
             * Explorer gives the type when the application has one for it. */
            const spec = args[++i] || "";
            const eq   = spec.indexOf("=");
            files.push(eq < 0 ? { Extension: spec }
                              : { Extension: spec.substring(0, eq),
                                  Description: spec.substring(eq + 1) });
        }
        else if (args[i] === "--scheme")
            schemes.push(args[++i] || "");
        else if (!project)
            project = args[i];
        else if (!out)
            out = args[i];
        else {
            project = "";
            break;
        }
    }

    if (!project || !out) {
        Console.WriteLine("usage: pack --nsis <project> <out> [--exe <file>] [--prefix <tree>] " +
              "[--with <path>]... [--file <ext>[=<description>]]... [--scheme <name>]...");
        Application.Quit(2);
        return;
    }

    let ctx;
    try {
        ctx = Nsis.Script(project, out, { Files: files, Schemes: schemes });
        Nsis.Stage(project, out, { Prefix: prefix || undefined, With: extra });
        if (!exe)
            exe = Path.Join(out, ctx.Setup);
        Nsis.Build(ctx.Script, Path.Absolute(exe));
    } catch (e) {
        Console.WriteLine(`pack: ${e.message}`);
        Application.Quit(1);
        return;
    }

    Console.WriteLine(`id:      ${ctx.Id}`);
    Console.WriteLine(`command: ${ctx.Command}`);
    Console.WriteLine(`script:  ${ctx.Script}`);
    if (ctx.Icon)
        Console.WriteLine(`icon:    ${ctx.Icon}`);
    if (ctx.Note)
        Console.WriteLine(`note:    ${ctx.Note}`);
    Console.WriteLine(`setup:   ${Path.Absolute(exe)}`);
    carries(Package.dataFiles(project));
    Application.Quit(0);
}

/* The databases the package carries, one `carries:` line each, beside what
 * else it wrote: so whoever ships one sees it (`Package.dataFiles`). */
function carries(files) {
    for (const file of files || [])
        Console.WriteLine(`carries: ${file}`);
}
