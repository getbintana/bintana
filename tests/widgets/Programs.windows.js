/* `Programs.js`, in Windows' words. */
"use strict";

export class Programs {

    /* `ping` is the `sleep` a machine always has, an echo a second. Behind `cmd`
     * it is silent, and a grandchild that holds the pipe: a job object is what
     * ends it, and the read of its output is over only then. */
    static get Long() { return ["cmd", "/c", "ping -n 121 127.0.0.1 >nul"]; }

    /* The line ends with CRLF, which the assertions trim. */
    static Say(word) { return ["cmd", "/c", `echo ${word}`]; }

    static get Reader() { return ["cmd", "/q", "/k", "prompt $S"]; }
}
