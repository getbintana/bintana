"use strict";

/* A library the project does not carry is a capability it can do without; a
 * `?` in `uses` says so.  The one that is there loads as usual, and
 * `Runtime.Uses` answers what the run really loaded. */
function Main() {
    Console.WriteLine(Greeting.Of("optional"));
    Console.WriteLine(`libraries: ${Runtime.Uses().length}`);
}
