/*
 * Extending Bintana: a library of the project's own, and a native half for it.
 *
 * Everything this window does is `Fuzzy.Closest(word, names)`, and `Fuzzy` is
 * not the runtime's: it is `lib/fuzzy/Fuzzy.js`, in this project's own `lib/`
 * folder and named in `"uses"`. Read that file first -- it says where a
 * library is looked for, what its manifest may say, and how it finds its
 * native half.
 *
 * ## The two halves
 *
 *   lib/fuzzy/Fuzzy.js   the library. Works everywhere, in JavaScript.
 *   lib/fuzzy/fuzzy.c    a plugin with the same arithmetic in C, built by
 *                        `lib/fuzzy/build.sh` into `fuzzy.so` beside it. When
 *                        that file is there the runtime loads it before
 *                        `Fuzzy.js`, and `Fuzzy` uses it.
 *
 * The status line says which half answered and how long it took, so building
 * `fuzzy.so` and opening the window again is the whole experiment. **When not
 * to write one**: if a `.js` library can do it, it should -- a plugin is a
 * compiler on every machine that builds it and a file per platform. It earns
 * its place for a C library the runtime does not carry, or, as here, a tight
 * loop that runs often.
 *
 * ## The words
 *
 * The names it searches are this runtime's own, asked of the runtime: every
 * global (`Application.Globals()`) and every property, method and event of
 * every control (`Widget.Types()` and `Widget.Members(type)`) -- the answer
 * to *what was that property called?*
 *
 *   bintana examples/extend
 *   bintana examples/extend --selftest    # either half; says which
 */
"use strict";

class ExtendForm extends Form {

    Form_Open() {
        this.test = Application.Arguments.includes("--selftest");
        if (this.test) this.Remember = false;

        this.owners = ExtendForm.apiNames();
        this.names  = [...this.owners.keys()];
        LblEngine.Text = Fuzzy.Native
            ? Locale.Text("Answered by the native half: lib/fuzzy/fuzzy.so, loaded before Fuzzy.js.")
            : Locale.Text("Answered in JavaScript. Run lib/fuzzy/build.sh and open this again " +
                          "to have the native half answer instead.");
        this.look();

        if (this.test) Timer.After(0, () => this.selfTest());
    }

    TxtWord_Change() { this.look(); }

    look() {
        const word = TxtWord.Text.trim() || TxtWord.Placeholder;
        const clock = new Stopwatch().Start();
        const found = Fuzzy.Closest(word, this.names, 12);
        const ms = clock.Elapsed;

        LstMatches.Items = found.map((f) => {
            const owners = this.owners.get(f.Word);
            return `${f.Distance}  ${f.Word}  (${owners.slice(0, 3).join(", ")}` +
                   `${owners.length > 3 ? ", …" : ""})`;
        });
        LblTime.Text = Locale.Text("{0} names compared in {1} ms", this.names.length,
                                   Locale.Number(ms, 1));
        this.found = found;
    }

    /* Every name the runtime answers to, once each, and who has it: a Map
     * from the name to the classes (or "global") that answer to it. */
    static apiNames() {
        const owners = new Map();
        const add = (name, owner) => {
            if (!owners.has(name)) owners.set(name, []);
            if (!owners.get(name).includes(owner)) owners.get(name).push(owner);
        };
        for (const g of Application.Globals())
            if (/^[A-Z]/.test(g)) add(g, "global");
        for (const type of Widget.Types()) {
            add(type, "control");
            for (const m of Widget.Members(type)) add(m.Name, type);
        }
        return owners;
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * Whichever half is loaded: the misspelling finds the name, and the
     * distances are the textbook ones -- the JavaScript half's own, which is
     * also what the native half must agree with, character for character.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`extend: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };

        TxtWord.Text = "Placehodler";
        check("a misspelling finds the name", this.found[0].Word === "Placeholder" &&
                                              this.found[0].Distance === 2);
        check(`hundreds of names to look in (${this.names.length})`, this.names.length > 300);

        const pairs = [["kitten", "sitting", 3], ["", "abc", 3], ["café", "cafe", 1],
                       ["ñandú", "nandu", 2], ["same", "same", 0], ["flaw", "lawn", 2]];
        for (const [a, b, d] of pairs) {
            check(`Distance("${a}", "${b}") is ${d}`, Fuzzy.Distance(a, b) === d);
            check(`and the JavaScript half agrees on it`, Fuzzy.distanceJs(a, b) === d);
        }
        const list = ["text", "texts", "next", "tex", "café"];
        check("a list answers as the JavaScript half does, word for word",
              JSON.stringify(Fuzzy.Distances("text", list)) ===
              JSON.stringify(list.map((w) => Fuzzy.distanceJs("text", w))));
        const half = Fuzzy.Native ? "native" : "javascript";
        print(wrong.length ? `extend (${half}): wrong: ${wrong.join("; ")}` : `extend: ok (${half})`);
        Application.Quit(wrong.length ? 1 : 0);
    }
}
