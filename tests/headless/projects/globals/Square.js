"use strict";

/* A worker: the core runs it on a thread of its own, as the graphical host
 * does, with the same `Application.Arguments` the main thread has. It also
 * asks what a task sees: `Key` is real, and the desktop names that need the
 * main loop are objects whose verbs say so instead of `ReferenceError`s. */
class Square extends Task {
    Run(n) {
        const said = (fn) => {
            try {
                fn();
                return "accepted";
            } catch (e) {
                return e.message;
            }
        };
        return {
            square: n * n,
            args: Application.Arguments.join("|"),
            names: [Key, Keyring, Desktop, Network, Message, Dialog, Screen, Clipboard]
                   .map((g) => typeof g).join(" "),
            keyring: said(() => Keyring.Lookup("service", "key", () => {})),
            desktop: said(() => Desktop.OpenFile("/tmp")),
            network: said(() => Network.Reach("127.0.0.1", 1, () => {})),
        };
    }
}
