/*
 * What a hand from the browser or Node writes, for `bintana check` to answer
 * with the replacement: a bare call, a call through the missing object, a
 * constructor, a retired member of Object, and the print this runtime had --
 * and what this runtime renamed: a member, a file verb that moved to another
 * object, and the version global -- and a regular expression literal run by
 * itself, which is a `Regex`'s pattern and nothing else (a division and a
 * literal handed to `new Regex` are not reported) -- and a key a verb's
 * options do not have, which it names with the nearest one.
 * The class at the end declares methods with two of those names, which are
 * the class's own and are not reported; so is a local named `document` and
 * called through, which is the program's and not the browser's.
 */
function Main() {
    fetch("https://example.org");
    console.log("a");
    process.exit(0);
    const p = new Promise(() => {});
    const keys = Object.keys({});
    print("b");
    Text.Escape("<");
    File.Open("a.txt");
    const runtime = BTA_VERSION;
    const digit = /\d/.test(runtime) && "a,b".split(/,/).length / 2 / 1;
    const clean = "x".replace(/x/g, "y") + new Regex(/\d/).IsMatch(runtime);
    Exec.Wait(["true"], { Timout: 1000, Directory: "/" });
}

class Mailbox {
    alert(text) { return text; }
    fetch(done) { done(); }
}

function pages() {
    const document = { names: [] };
    document.names.push("one");
    return document;
}
