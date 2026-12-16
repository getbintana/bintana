/*
 * Only the running platform's file is loaded, by the logical name `Main.js` in
 * project.btp. Each one compares Environment.Platform with its own hardcoded
 * tag, so a change that made Platform answer the wrong word (or made `OS`'s
 * machine word leak in) is red on that system.
 */
function Main() {
    const expected = "windows";

    if (Environment.Platform !== expected) {
        Console.WriteLine(`Environment.Platform is ${JSON.stringify(Environment.Platform)}, ` +
                          `expected ${JSON.stringify(expected)}`);
        Application.Quit(1);
        return;
    }
    Console.WriteLine(`Environment.Platform is ${expected}`);
}
