"use strict";

/* The library's project.btp says `"plugin": "lazy"`, so its `.so` is not
 * mapped at boot; `Runtime.LoadPlugin` opens it and installs `TestPlug`, and a
 * second call is a no-op. */
function Main() {
    Console.WriteLine(`before: ${typeof TestPlug === "undefined" ? "absent" : "present"}`);
    Console.WriteLine(`loaded: ${Runtime.LoadPlugin("testplug")}`);
    Console.WriteLine(`after: ${TestPlug.Echo("lazy")}`);
    Console.WriteLine(`again: ${Runtime.LoadPlugin("testplug")}`);
}
