"use strict";

/*
 * The words most used in a text -- a filter, the way `sort` and `wc` are.
 *
 *     cat notes.txt | bintana examples/tally
 *     bintana examples/tally chapter-1.md chapter-2.md --top 5
 *     bintana examples/tally *.md > words.txt
 *
 * ## Three streams, each for what it is
 *
 *   stdin    the text, when no file is named: `Console.ReadAll()`. With no
 *            file and nothing piped -- stdin is a terminal, a person waiting
 *            for the program -- it says how to use it instead of sitting
 *            there (`Console.InputIsTerminal`). Reading a terminal would wait
 *            for Ctrl+D, which nobody guesses.
 *   stdout   the answer, with `Console.WriteLine`: a line per word. **What it looks like
 *            depends on who reads it.** On a terminal (`Console.OutputIsTerminal`)
 *            the counts get a bar as wide as the terminal allows
 *            (`Console.Width`) and the header is bold (`Console.Style`, which
 *            does nothing where colour is not allowed). Piped or redirected,
 *            it is `count<TAB>word` and nothing else -- what the next program
 *            in the pipe can read.
 *   stderr   for the person: the usage and the refusals (`Console.Error`,
 *            with the program's name in front), and the progress while files
 *            are read (`Console.Status`, drawn only when stderr is a terminal
 *            -- so `tally *.md > words.txt` shows it and the file gets none).
 *
 * `Console` is the terminal, the answer included, and `Logger` -- not used
 * here -- would be the diagnosis of a program somebody supervises.
 *
 * Words are letters and digits in any script (`\p{L}` and `\p{N}`, which is
 * why the pattern is `{ Unicode: true }`), compared in lower case, and a tie is
 * broken in the order this desktop sorts names (`Locale.Compare`).
 */

const WORD = new Regex("[\\p{L}\\p{N}]+(?:'[\\p{L}]+)?", { Unicode: true });
const USAGE = "usage: bintana examples/tally [file ...] [--top N]   (or pipe text in)";

function Main() {
    let top = 10;
    const files = [];
    const args = Application.Arguments;

    for (let i = 0; i < args.length; i++) {
        if (args[i] === "--top") {
            top = Number(args[++i]);
            if (!(top > 0) || !Number.isInteger(top)) {
                Console.Error(`tally: --top takes a whole number, not "${args[i] || ""}"`);
                Application.Quit(2);
                return;
            }
        } else if (args[i].startsWith("--")) {
            Console.Error(`tally: unknown option ${args[i]}`);
            Console.Error(USAGE);
            Application.Quit(2);
            return;
        } else {
            files.push(args[i]);
        }
    }

    if (!files.length && Console.InputIsTerminal) {
        Console.Error(USAGE);
        Application.Quit(2);
        return;
    }

    const counts = new Map();
    let words = 0;
    const add = (text) => {
        for (const m of WORD.Matches(text)) {
            const w = m.Group(0).toLowerCase();
            counts.set(w, (counts.get(w) || 0) + 1);
            words++;
        }
    };

    if (files.length) {
        for (let i = 0; i < files.length; i++) {
            Console.Status(`reading ${i + 1} of ${files.length}: ${Path.Name(files[i])}`);
            try {
                add(File.Load(files[i]));
            } catch (e) {
                Console.Status();
                Console.Error(`tally: ${e.message}`);
                Application.Quit(1);
                return;
            }
        }
        Console.Status();
    } else {
        add(Console.ReadAll());
    }

    const ranked = [...counts.entries()]
        .sort((a, b) => b[1] - a[1] || Locale.Compare(a[0], b[0]))
        .slice(0, top);

    if (!Console.OutputIsTerminal) {
        for (const [w, n] of ranked) Console.WriteLine(`${n}\t${w}`);
        return;
    }

    /* For a person: a header, and a bar per word as wide as the room left
     * once the count and the longest word have theirs. */
    Console.WriteLine(Console.Style(Locale.Plural("{0} word", "{0} words", words) + ", " +
                        Locale.Plural("{0} different", "{0} different", counts.size), "bold"));
    if (!ranked.length) return;
    const most  = ranked[0][1];
    const wide  = Math.max(...ranked.map(([w]) => w.length));
    const digits = String(most).length;
    const room  = Math.max(0, (Console.Width || 80) - wide - digits - 5);
    for (const [w, n] of ranked) {
        const bar = "█".repeat(Math.max(1, Math.round(room * n / most)));
        Console.WriteLine(`${String(n).padStart(digits)}  ${w.padEnd(wide)}  ${Console.Style(bar, "cyan")}`);
    }
}
