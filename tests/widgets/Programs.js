/*
 * The programs the tests start, in this platform's words. `Programs.windows.js`
 * says the same ones in Windows', and the loader takes one file or the other: a
 * member added here is added there.
 */
"use strict";

export class Programs {

    /* Two minutes, saying nothing. **Far longer than any run is late**: that
     * nobody waits for it is asked with half of it, so a slow machine and a call
     * that waits cannot be confused. */
    static get Long() { return ["/bin/sh", "-c", "sleep 120"]; }

    /* Prints `word` and ends. */
    static Say(word) { return ["/bin/sh", "-c", `printf ${word}`]; }

    /* Stays till its input closes. */
    static get Reader() { return ["cat"]; }
}
