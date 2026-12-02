/*
 * Both ends of HTTP in one program, and no network needed.
 *
 *   bintana examples/http            the server, a visit, a report, then exit
 *   bintana examples/http --serve    the server alone, on port 8080, until Ctrl-C
 *
 * **The server** is `Http.Server` on this thread. One handler routes by path:
 *
 *   POST /login          Basic credentials in, a session cookie out
 *   GET  /me             who the session cookie says you are, or 401
 *   /notes, /notes/<id>  a list kept in memory: GET, POST, PUT, DELETE,
 *                        with JSON both ways
 *   GET  /files/...      this example's own folder, as a static file server
 *
 * **The client** is an `Http.Client` on the same thread, with a cookie jar,
 * and it uses the callback verbs. That is not a matter of taste: the handler
 * above runs on this thread's loop, and a blocking `GetWait` made here would
 * wait for an answer only this thread could give -- it hangs until its
 * timeout. (A `Task` could block, but a worker has only the blocking
 * `Http.*Wait` shorthands: no `Client`, so no jar to keep a login in.) The
 * visit is a list of steps run one after the other, each started by the
 * answer to the one before (`visit` at the bottom); the program's exit status
 * says whether every answer was the one the story expects.
 *
 * The server listens on port `0` -- whatever the system has free -- and on
 * loopback only, which is `Http.Server`'s default: opening a port to the
 * network is `Host: "any"`, something somebody has to type.
 *
 * `srv` is at module scope on purpose: a server lives as long as its object,
 * and one held in a `const` inside `Main` would be collected after `Main`
 * returned -- before the first request ever arrived.
 *
 * **`Console` is the output, `Logger` is the diagnosis.** The story of the
 * visit is what this program is run for, so it is printed; a request that
 * fails to arrive is an error and goes to `Logger.Error` (stderr), and the
 * server's own record of what it served is `Logger.Info`.
 *
 * Credentials are in code because both ends are this program. A real one
 * reads them from its own dialog or from `Keyring` -- never from a `.form`,
 * where they would land in version control.
 */
"use strict";

const USERS = { ada: "lovelace" };

const root     = Application.Directory;
const sessions = new Map();        /* cookie value -> user name */
const notes    = new Map();        /* id -> { id, text, done } */
let   nextId   = 1;
let   srv      = null;
let   serving  = false;

function Main() {
    serving = Application.Arguments.includes("--serve");

    srv = Http.Server({ Port: serving ? 8080 : 0 });
    srv.Request = route;
    srv.Start();
    Console.WriteLine(`serving at ${srv.Url}`);

    if (serving) {
        /* A listening server counts like a watch: `main` stays for its
         * requests instead of returning before the first one. */
        Console.WriteLine(`try ${srv.Url}files/ in a browser, or:`);
        Console.WriteLine(`  curl -u ada:lovelace -X POST -c jar ${srv.Url}login`);
        Console.WriteLine(`  curl -b jar ${srv.Url}me`);
        return;
    }

    visit(srv.Url, "ada", "lovelace");
}

/* ------------------------------------------------------------- the server */

function route(req) {
    const path = req.Path;

    /* What a server did is a log line, not the program's output: `Info` goes
     * to stdout under a terminal and to the journal or a file when `Target`
     * says so. The visit below prints its own story instead. */
    if (serving) Logger.Info(req.Remote, req.Method, path);

    if (path === "/login" && req.Method === "POST") return login(req);
    if (path === "/me" && req.Method === "GET") return me(req);
    if (path === "/notes" || path.startsWith("/notes/")) return note(req);
    if (path === "/files" || path.startsWith("/files/")) return file(req);
    req.Answer(404, { error: `no ${path} here` });
}

/* `Authorization: Basic <base64 of user:password>`. The client sends it
 * before it is asked (`Auth` is preemptive), so there is no challenge round
 * trip; the `WWW-Authenticate` on a refusal is for a browser or `curl`. */
function login(req) {
    const header = req.Headers.authorization || "";
    let   user = "", password = "";

    if (header.startsWith("Basic ")) {
        const pair = Bytes.FromBase64(header.slice(6)).ToText();
        const colon = pair.indexOf(":");
        user = pair.slice(0, colon);
        password = pair.slice(colon + 1);
    }
    if (!Dictionary.Has(USERS, user) || USERS[user] !== password) {
        req.Answer(401, { error: "who are you?" },
                   { Headers: { "WWW-Authenticate": 'Basic realm="notes"' } });
        return;
    }
    /* A session id is a secret: from the operating system's random source,
     * never from `Math.random`. */
    const id = Random.Bytes(16).ToHex();
    sessions.set(id, user);
    req.Answer(200, { user },
               { Headers: { "Set-Cookie": `session=${id}; Path=/; HttpOnly` } });
}

/* The user the request's session cookie names, or "". */
function sessionUser(req) {
    for (const part of (req.Headers.cookie || "").split(";")) {
        const [name, value] = part.trim().split("=");
        if (name === "session" && sessions.has(value)) return sessions.get(value);
    }
    return "";
}

function me(req) {
    const user = sessionUser(req);
    if (user) req.Answer(200, { user });
    else req.Answer(401, { error: "not logged in" });
}

/* The notes are a session's business: nobody else reads or writes them. */
function note(req) {
    if (!sessionUser(req)) {
        req.Answer(401, { error: "not logged in" });
        return;
    }
    const id = Number(req.Path.slice("/notes/".length));

    if (req.Path === "/notes") {
        if (req.Method === "GET") {
            req.Answer(200, [...notes.values()]);
            return;
        }
        if (req.Method === "POST") {
            const body = JSON.parse(req.Body.ToText());
            const made = { id: nextId++, text: String(body.text || ""), done: false };
            notes.set(made.id, made);
            req.Answer(201, made, { Headers: { Location: `/notes/${made.id}` } });
            return;
        }
        req.Answer(405, { error: `${req.Method} /notes` });
        return;
    }
    if (!notes.has(id)) {
        req.Answer(404, { error: `no note ${id}` });
        return;
    }
    if (req.Method === "GET") {
        req.Answer(200, notes.get(id));
    } else if (req.Method === "PUT") {
        const body = JSON.parse(req.Body.ToText());
        const kept = { id, text: String(body.text || ""), done: body.done === true };
        notes.set(id, kept);
        req.Answer(200, kept);
    } else if (req.Method === "DELETE") {
        notes.delete(id);
        req.Answer(204);
    } else {
        req.Answer(405, { error: `${req.Method} /notes/${id}` });
    }
}

/*
 * A static file server over this example's folder. `/files/` lists it; a
 * path below is the file, as `Bytes` straight from disk, with the type the
 * desktop knows it by. There is deliberately no `..` refusal: `req.Path`
 * arrives with dot-segments already resolved (`/files/../../x` is `/x`
 * before the handler runs, encoded or not), so a path under `/files/` joined
 * to `root` cannot leave it.
 */
function file(req) {
    if (req.Method !== "GET") {
        req.Answer(405, "read-only");
        return;
    }
    const rel = req.Path.slice("/files/".length);

    if (rel === "") {
        let out = "<html><body><ul>";
        for (const f of Directory.Files(root, { Recursive: true })) {
            const name = Path.Relative(f, root);
            out += `<li><a href="/files/${name}">${name}</a></li>`;
        }
        req.Answer(200, `${out}</ul></body></html>`, { ContentType: "text/html" });
        return;
    }
    const path = Path.Join(root, rel);
    if (!File.Exists(path) || File.IsDir(path)) {
        req.Answer(404, `no ${rel}`);
        return;
    }
    req.Answer(200, File.LoadBytes(path), { ContentType: File.Info(path).Type });
}

/* ------------------------------------------------------------- the client */

/*
 * The visit, as a story:
 *
 *   1. nobody: a fresh client has no cookie, so `/me` is 401; a wrong
 *      password is 401 too
 *   2. login: `Auth` sends the credentials (before being asked: it is
 *      preemptive), the answer sets a cookie, and the jar (`Cookies: true`)
 *      sends it from then on -- `/me` knows who we are
 *   3. the notes: POST creates, GET reads, PUT replaces, DELETE removes; an
 *      object as the body goes out as JSON
 *   4. the contrast: a second client, with a jar of its own, is still nobody
 *   5. the static half: a file, with the type it was served as
 *
 * Each step is `[what, status, call, then]`: `call(done, fail)` makes one
 * request, `status` is the answer the story expects, and `then(answer)`
 * looks inside it when it came with that status. A step's `call` runs only when the step before it has
 * its answer, so a later step can use what an earlier one learnt (`id`).
 */
function visit(url, user, password) {
    const opts = { BaseUrl: url, Timeout: 5000, UserAgent: "bintana-example" };
    const api      = Http.Client({ ...opts, Cookies: true });
    const wrong    = Http.Client({ ...opts, Auth: { User: user, Password: "guess" } });
    const stranger = Http.Client({ ...opts, Cookies: true });
    const json     = (answer) => JSON.parse(answer.Body.ToText());
    let   id       = 0;

    const story = [
        ["nobody asks who they are", 401, (done, fail) => api.Get("me", done, fail)],
        ["a wrong password", 401, (done, fail) => wrong.Post("login", "", done, fail)],
        ["login", 200, (done, fail) => {
            api.Auth = { User: user, Password: password };
            api.Post("login", "", done, fail);
            api.Auth = null;            /* the cookie speaks from now on */
        }],
        ["and now the cookie says", 200, (done, fail) => api.Get("me", done, fail),
         (a) => Console.WriteLine(`    -> ${json(a).user}`)],

        ["POST a note", 201, (done, fail) => api.Post("notes", { text: "buy milk" }, done, fail),
         (a) => { id = json(a).id; Console.WriteLine(`    -> it lives at ${a.Headers.location}`); }],
        ["POST another", 201, (done, fail) => api.Post("notes", { text: "write the docs" }, done, fail)],
        ["GET the list", 200, (done, fail) => api.Get("notes", done, fail),
         (a) => { for (const n of json(a)) Console.WriteLine(`    #${n.id} ${n.done ? "[x]" : "[ ]"} ${n.text}`); }],
        ["PUT it back, done", 200,
         (done, fail) => api.Put(`notes/${id}`, { text: "buy milk", done: true }, done, fail),
         (a) => Console.WriteLine(`    -> ${JSON.stringify(json(a))}`)],
        ["DELETE it", 204, (done, fail) => api.Delete(`notes/${id}`, done, fail)],
        ["and it is gone", 404, (done, fail) => api.Get(`notes/${id}`, done, fail)],

        ["a stranger reads the notes", 401, (done, fail) => stranger.Get("notes", done, fail)],

        ["a file", 200, (done, fail) => api.Get("files/project.btp", done, fail),
         (a) => Console.WriteLine(`    -> ${a.Headers["content-type"]}, ${a.Body.Length} bytes`)],
        ["a file that is not there", 404, (done, fail) => api.Get("files/nothing.txt", done, fail)],
    ];

    let wrongs = 0;
    const step = (i) => {
        if (i === story.length) {
            Console.WriteLine(`--- ${story.length} requests, ${wrongs} not as expected`);
            srv.Stop();
            Application.Quit(wrongs ? 1 : 0);
            return;
        }
        const [what, status, call, then] = story[i];
        call((answer) => {
            const ok = answer.Status === status;
            if (!ok) wrongs++;
            Console.WriteLine(`${ok ? "ok " : "BAD"} ${what}: ${answer.Status} ${answer.Reason}`);
            /* Only an answer of the expected kind is looked inside: a 401
             * where a list was expected has no list to print. */
            if (ok && then) then(answer);
            step(i + 1);
        }, (error) => {
            Logger.Error(`${what}: ${error.Message} (${error.Kind})`);
            srv.Stop();
            Application.Quit(1);
        });
    };
    step(0);
}
