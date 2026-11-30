/*
 * lib/fuzzy -- the names closest to a misspelled one, by edit distance.
 *
 * **A library of the project's own.** It lives in `<project>/lib/fuzzy`, the
 * first of the six places `uses` looks, so `"uses": ["fuzzy"]` in the
 * project's manifest finds it before any installed library of that name. Its
 * sources are loaded before the project's, and what it `export`s is reached by
 * bare name: the form says `Fuzzy.Closest(…)` with no import.
 *
 * **With a native half it does not need.** `fuzzy.c` beside this file is a
 * plugin: built as `fuzzy.so` (`build.sh`), the runtime loads it *before* this
 * file and it installs the global `FuzzyNative`. This file asks whether that
 * global is there and uses it when it is, and does the same arithmetic in
 * JavaScript when it is not -- so the library works on a machine with no
 * compiler, and a machine that has one gets the same answers faster. The
 * self-test compares the two answer for answer.
 *
 * The distance is Levenshtein's: how many characters inserted, deleted or
 * replaced turn one word into the other. Characters, not UTF-16 units and not
 * bytes -- both halves count code points, so `café` is one from `cafe` in
 * either.
 */
"use strict";

export class Fuzzy {

    /* Whether the native half was built and loaded. */
    static get Native() {
        return typeof FuzzyNative !== "undefined";
    }

    /* How many edits turn `a` into `b`. */
    static Distance(a, b) {
        return Fuzzy.Native ? FuzzyNative.Distance(a, b) : Fuzzy.distanceJs(a, b);
    }

    /* How many edits turn `word` into each of `words`, in one call: the
     * native half crosses from JavaScript to C once for the whole list. */
    static Distances(word, words) {
        return Fuzzy.Native ? FuzzyNative.Distances(word, words)
                            : words.map((w) => Fuzzy.distanceJs(word, w));
    }

    /*
     * The `count` entries of `words` closest to `word`, nearest first, as
     * `{ Word, Distance }`; ties keep the order of `words`. Case is ignored:
     * both are compared in lower case.
     */
    static Closest(word, words, count = 10) {
        const lower = words.map((w) => w.toLowerCase());
        const needle = word.toLowerCase();
        const scored = Fuzzy.Distances(needle, lower);

        return words.map((w, i) => ({ Word: w, Distance: scored[i], at: i }))
            .sort((x, y) => x.Distance - y.Distance || x.at - y.at)
            .slice(0, count)
            .map(({ Word, Distance }) => ({ Word, Distance }));
    }

    /* The JavaScript half: two rows of the classic table, over code points. */
    static distanceJs(a, b) {
        const s = [...a], t = [...b];
        let prev = Array.from({ length: t.length + 1 }, (_, j) => j);
        for (let i = 1; i <= s.length; i++) {
            const row = [i];
            for (let j = 1; j <= t.length; j++) {
                const cost = s[i - 1] === t[j - 1] ? 0 : 1;
                row[j] = Math.min(prev[j] + 1, row[j - 1] + 1, prev[j - 1] + cost);
            }
            prev = row;
        }
        return prev[t.length];
    }
}
