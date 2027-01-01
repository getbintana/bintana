"use strict";

/*
 * An MCP server inside a running Bintana application.
 *
 * The application owns the tools; this library owns the protocol and its
 * transports, and **nothing else**: no command-line flag, no stored token, no
 * window, no log. When the server starts, which port it asks for, where a
 * token is kept and what the person is shown are each application's to
 * decide -- the IDE's `ControlPort` and `AgentForm` are one such decision. An
 * app names `"mcp"` in its `uses`, makes an `McpServer`, registers what it
 * allows and starts it:
 *
 *     this.mcp = new McpServer({ Name: "notes", Version: Application.Version,
 *                                Token: token });
 *     this.mcp.Tool("notes_list", "Every note", { type: "object",
 *                     properties: {} }, () => this.listNotes());
 *     this.mcp.Start(7333);
 *
 * The transport is the Streamable HTTP half of MCP: one `Http.Server` on
 * loopback, at `/mcp`; a POST carries one JSON-RPC message (or a batch) and
 * the answer is `application/json`, a notification is `202`, and a client
 * that will only read `text/event-stream` gets the one event and the
 * connection closes. There is no session id: every call reads the
 * application as it is at that moment.
 *
 * **Why HTTP and not stdio.** A client launches a stdio server, and an
 * application is already running; a stdio bridge would have to read the
 * client's stdin and the application's answers at once, and `Console.ReadLine`
 * blocks the loop that would deliver them. A remote server connects to the
 * process that is already there. `Http.Server` is a global every Bintana
 * application has; this library adds no privileged API, only the protocol and
 * a registry of tools.
 *
 * **What a tool is.** The application's own function, with a JSON Schema for
 * its arguments. Returning a string writes it as the text content; anything
 * else is written as indented JSON. A thrown error is `isError: true` with
 * its message, which is what the model reads and corrects -- not a transport
 * failure. A handler runs on the GTK loop, so one that has to wait -- a
 * child process, a `Task`, another request -- does not wait there: it asks
 * `call.Hold()` (its second argument, an `McpCall`), returns, and answers with
 * `call.Answer` or `call.Fail` from the callback, as `HttpRequest.Hold` does
 * one level down. The HTTP request is held until then; a batch answers when
 * its last held call has.
 *
 * **The schema is checked, here, for every application.** The arguments are
 * held to the tool's schema before its handler runs -- `type`, `required`,
 * `properties`, `additionalProperties: false`, `enum`, `items` -- and a call
 * that does not fit is a tool error naming the argument, which the model reads
 * and corrects; the handler only ever sees the shape it declared. A keyword
 * this does not know is not checked rather than refused.
 *
 * **A tool says what kind it is**: `Tool`'s fifth argument (`Title`,
 * `ReadOnly`, `Destructive`, `Idempotent`, `OpenWorld`) becomes its `title`
 * and `annotations`, which a client reads to decide what to ask the person
 * before calling. Only what the application said is published.
 *
 * **An answer can be data or a picture.** A plain object returned is also
 * `structuredContent`; `McpServer.Image(bytes)` is image content, alone or in
 * an array beside text.
 *
 * **Versions.** `initialize` keeps the client's protocol version when it is
 * one of `VERSIONS` and offers the newest otherwise; a later request whose
 * `MCP-Protocol-Version` header names one never offered is `400`.
 *
 * **Who may connect.** `Host` is `"local"` unless it is explicitly `"any"`,
 * and `Token` (when set) requires `Authorization: Bearer <token>` on every
 * request. Without a token the boundary is the loopback interface and the
 * fact that somebody asked for the port -- enough for a tool on a person's
 * own machine, not enough to publish.
 *
 * **Loopback is not a boundary against a browser.** Any page the person has
 * open can POST to `127.0.0.1`: a `text/plain` body needs no preflight, the
 * page never reads the answer, and the tool runs anyway. And a name the page
 * controls can be pointed at `127.0.0.1` after it loaded (DNS rebinding), so
 * the request is even same-origin. Two checks close both, before the token
 * is read and whatever it says, as the MCP transport asks:
 *
 * - a request carrying an `Origin` is refused with `403` unless the origin is
 *   one of `Origins` (none by default: an MCP client is not a web page, and
 *   sends no `Origin`);
 * - on a loopback TCP port, the `Host:` must name loopback -- `127.0.0.1`,
 *   `localhost` or `[::1]`, with this port -- or it is `403`. A rebound name
 *   arrives as the attacker's host name, and that is what this sees. A Unix
 *   socket and `Host: "any"` skip it: a browser does not reach the one, and
 *   the other has no single name to hold the request to.
 */
export class McpServer {

    /**
     * A server that is not listening yet.
     *
     * `Name` and `Version` are what `serverInfo` answers; `Instructions` is
     * the sentence a client shows its model; `Host` is `"local"` or `"any"`;
     * `Token` is the string a request must carry in
     * `Authorization: Bearer <token>`, or `""` for an open loopback;
     * `Origins` lists the web origins (`"http://localhost:5173"`) whose pages
     * may call the server -- none by default, so a request that says it comes
     * from a page is refused.
     *
     * @options Name, Version, Instructions, Host, Token, Origins
     */
    constructor(options = {}) {
        const bag = options || {};

        this.name         = typeof bag.Name === "string" ? bag.Name : "bintana";
        this.version      = typeof bag.Version === "string" ? bag.Version : "1.0";
        this.instructions = typeof bag.Instructions === "string" ? bag.Instructions : "";
        this.host         = bag.Host === "any" ? "any" : "local";
        this.token        = typeof bag.Token === "string" ? bag.Token : "";
        this.origins      = Array.isArray(bag.Origins)
            ? bag.Origins.filter((o) => typeof o === "string" && o)
                         .map((o) => o.toLowerCase())
            : [];

        this.tools  = [];
        this.server = null;
        this.url    = "";
        /* The `Host:` values a loopback port answers to; empty when no name is
           held to (a Unix socket, `Host: "any"`, or not started). */
        this.hosts  = [];
        /* The calls a handler held and has not answered yet. */
        this.held   = new Set();
        /* Whether `Serve` is reading stdin. */
        this.stdio  = false;
    }

    /**
     * The address a client connects to, `http://127.0.0.1:<port>/mcp` or
     * `unix:<path>`, and `""` before `Start` and after `Stop`.
     */
    get Url() { return this.url; }

    /**
     * The token every request must carry in `Authorization: Bearer <token>`, or
     * it is `401`; `""` for an open loopback. It can be changed while the server
     * listens: it is compared on every request, so a
     * client holding the old one is refused from its next, and the port and a
     * call already being answered stay as they are. Anything that is not a
     * string is refused, rather than read as no token.
     */
    get Token() { return this.token; }
    set Token(value) {
        if (typeof value !== "string")
            throw new TypeError("McpServer.Token takes a string, \"\" for no token");
        this.token = value;
    }

    /**
     * Adds a tool the client can call. `schema` is the JSON Schema of its
     * arguments, and **the arguments are checked against it** before the
     * handler runs; `handler(args, call)` is the application's function, and
     * what it returns is the tool's answer -- or, after `call.Hold()`, what it
     * later passes to `call.Answer`. `options` says what kind of tool it is,
     * which a client uses to decide what to ask the person first: `Title` is
     * a name for people, `ReadOnly` that it changes nothing, `Destructive`
     * that what it changes is lost, `Idempotent` that calling it twice is
     * calling it once, `OpenWorld` that it reaches outside the application.
     * A name is one per server; a handler is required.
     *
     * @options Title, ReadOnly, Destructive, Idempotent, OpenWorld
     */
    Tool(name, description, schema, handler, options = {}) {
        if (typeof name !== "string" || !name)
            throw new Error("a tool needs a name");
        if (typeof handler !== "function")
            throw new Error(`${name} needs a handler`);
        if (this.tools.some((tool) => tool.name === name))
            throw new Error(`there is already a tool called ${name}`);

        const bag = options && typeof options === "object" ? options : {};
        /* Only what the application said: the protocol's defaults (not read
           only, destructive, open world) are the client's to assume, and a
           hint written here that nobody chose would be a claim. */
        const annotations = {};
        const hints = [["ReadOnly", "readOnlyHint"], ["Destructive", "destructiveHint"],
                       ["Idempotent", "idempotentHint"], ["OpenWorld", "openWorldHint"]];
        for (const [key, hint] of hints)
            if (typeof bag[key] === "boolean") annotations[hint] = bag[key];
        const title = typeof bag.Title === "string" ? bag.Title : "";
        if (title) annotations.title = title;

        this.tools.push({
            name: name,
            title: title,
            description: typeof description === "string" ? description : "",
            inputSchema: schema && typeof schema === "object"
                ? schema : { type: "object", properties: {} },
            annotations: annotations,
            handler: handler
        });
        return this;
    }

    /**
     * An image for a tool to answer with: `bytes` are the file's, `mimeType`
     * says what they are (`"image/png"` unless told). A handler returns it as
     * its answer, or in an array beside strings -- `["the form", image]` --
     * and the client shows the model the picture, not its bytes.
     */
    static Image(bytes, mimeType = "image/png") {
        if (!(bytes instanceof Bytes))
            throw new TypeError("McpServer.Image takes the image's Bytes");
        return new McpImage(bytes, typeof mimeType === "string" && mimeType
            ? mimeType : "image/png");
    }

    /**
     * Starts listening. `port` is a TCP port, `0` (the default) for one the
     * system picks, or a Unix socket path; the answer is `Url`. A second
     * `Start` is refused.
     */
    Start(port = 0) {
        if (this.server || this.stdio) throw new Error("the MCP server is already running");

        const value  = String(port === null || port === undefined ? "0" : port).trim();
        const server = Http.Server();

        server.Host    = this.host;
        server.MaxBody = 8 * 1024 * 1024;
        if (value.startsWith("/")) server.SocketPath = value;
        else                       server.Port = new Regex("^[0-9]+$").IsMatch(value)
            ? Number(value) : 0;

        server.Request = (req) => this.answer(req);
        server.Start();

        this.server = server;
        if (value.startsWith("/")) {
            this.url = `unix:${value}`;
        } else {
            /* `HttpServer.Url` ends with a slash on the builds measured; the
               address a client needs is the one with one slash before `mcp`. */
            let origin = server.Url;
            if (origin.endsWith("/")) origin = origin.slice(0, -1);
            this.url = `${origin}/mcp`;

            /* The port the system gave, read back from the address, since `0`
               asked for any. */
            if (this.host === "local") {
                const bound = origin.slice(origin.lastIndexOf(":") + 1);
                this.hosts = [`127.0.0.1:${bound}`, `localhost:${bound}`,
                              `[::1]:${bound}`];
            }
        }
        return this.url;
    }

    /**
     * Serves on stdin and stdout, for a `main` project an MCP client launches
     * as a command: one JSON-RPC message (or batch) a line in, one answer a
     * line out, nothing else on stdout -- diagnostics go to stderr through
     * `Logger` or `Console.Error`. **It answers when the input ends**, the
     * client gone, so it is the last thing `Main` does. The origin, host and
     * token checks are the HTTP transport's: here the client owns the
     * process. A tool answers when it returns: stdin is read one line at a
     * time, so a held call (`call.Hold`) is refused rather than left waiting
     * for a loop that is not turning.
     */
    Serve() {
        if (this.server || this.stdio)
            throw new Error("the MCP server is already running");
        this.stdio = true;
        try {
            while (true) {
                const line = Console.ReadLine();
                if (line === null || line === undefined) break;
                if (!line.trim()) continue;

                let message = null;
                try {
                    message = JSON.parse(line);
                } catch (e) {
                    this.writeLine({ jsonrpc: "2.0", id: null,
                                     error: { code: -32700,
                                              message: `the line is not JSON: ${e.message}` } });
                    continue;
                }
                const result = this.handle(message, (late) => this.writeLine(late));
                if (result !== null && result !== PENDING) this.writeLine(result);
            }
        } finally {
            this.stdio = false;
        }
    }

    /* One answer, one line: JSON.stringify writes no newline of its own, and
       Console.WriteLine flushes it, so it leaves when it is written. */
    writeLine(message) {
        Console.WriteLine(JSON.stringify(message));
    }

    /**
     * Stops listening and drops every connection. Answers `true` when it was
     * running; a second `Stop` is not an error.
     */
    Stop() {
        const was = this.server !== null;
        /* A held call can no longer be answered: its connection goes with the
           server. Ended here so its timer does not fire into a dead request,
           and a late `Answer` says `false` as `HttpRequest.Answer` does. */
        for (const call of [...this.held]) call.end();
        if (this.server) this.server.Stop();
        this.server = null;
        this.url = "";
        this.hosts = [];
        return was;
    }

    /* ------------------------------------------------------------- transport */

    answer(req) {
        try {
            /* Before the token: a page must not learn from a 401 that the
               port is there, and a good token does not make a page welcome. */
            const refusal = this.refusal(req.Headers || {});
            if (refusal) {
                req.Answer(403, refusal);
                return;
            }

            if (this.token) {
                const auth = String((req.Headers && req.Headers["authorization"]) || "");
                if (auth !== `Bearer ${this.token}`) {
                    req.Answer(401, "unauthorized", {
                        Headers: { "WWW-Authenticate": "Bearer" }
                    });
                    return;
                }
            }

            /* After `initialize` a client names the version it agreed to on
               every request; one this server never offered is a 400, as the
               transport asks. No header is the client that predates it. */
            const spoken = String(Dictionary.Get(req.Headers || {},
                                                 "mcp-protocol-version") || "").trim();
            if (spoken && !VERSIONS.includes(spoken)) {
                req.Answer(400, `this MCP server speaks ${VERSIONS.join(", ")}, ` +
                                `not ${spoken}`);
                return;
            }

            const path = String(req.Path || "/");
            if (path !== "/mcp" && path !== "/") {
                req.Answer(404, "not here");
                return;
            }

            const method = String(req.Method || "GET").toUpperCase();
            if (method === "DELETE") { req.Answer(204, ""); return; }
            if (method !== "POST") {
                req.Answer(405, "this MCP server speaks POST", {
                    Headers: { Allow: "POST" }
                });
                return;
            }

            let message = null;
            try {
                message = JSON.parse(req.Body ? req.Body.ToText() : "");
            } catch (e) {
                this.send(req, { jsonrpc: "2.0", id: null,
                                 error: { code: -32700,
                                          message: `the body is not JSON: ${e.message}` } });
                return;
            }

            /* A held tool answers later: the request is held with no deadline
               of its own, because each held call keeps its own and answers
               with an error when it passes -- a JSON-RPC answer the client can
               read, where the request's own deadline would be a bare 503. */
            /* The late answer runs inside the application's own callback (an
               `Exec`'s exit, a `Task`'s `Done`): a transport that cannot take
               it any more is not that callback's error. */
            const result = this.handle(message, (late) => {
                try { this.send(req, late); }
                catch (ignored) { /* the connection is gone; nothing left to say */ }
            });
            if (result === PENDING) { req.Hold(0); return; }
            if (result === null) { req.Answer(202, ""); return; }
            this.send(req, result);
        } catch (e) {
            try { req.Answer(500, e && e.message ? e.message : String(e)); }
            catch (ignored) { /* the connection is gone; nothing left to say */ }
        }
    }

    /* Why a request may not be answered at all, or `""`. The header names
       arrive lower-case. */
    refusal(headers) {
        const origin = String(Dictionary.Get(headers, "origin") || "").trim().toLowerCase();
        if (origin && !this.origins.includes(origin))
            return `a web page from ${origin} may not call this MCP server`;

        if (this.hosts.length) {
            const host = String(Dictionary.Get(headers, "host") || "").trim().toLowerCase();
            if (!this.hosts.includes(host))
                return `this MCP server answers ${this.hosts[0]}, not ` +
                       `${host || "a request with no Host"}`;
        }
        return "";
    }

    send(req, result) {
        const body   = JSON.stringify(result);
        const accept = String((req.Headers && req.Headers["accept"]) || "");
        if (accept.includes("text/event-stream") && !accept.includes("application/json")) {
            req.Answer(200, `event: message\ndata: ${body}\n\n`, {
                ContentType: "text/event-stream",
                Headers: { "Cache-Control": "no-store" }
            });
            return;
        }
        req.Answer(200, body, { ContentType: "application/json" });
    }

    /*
     * The answer to a message or a batch: a response, `null` for nothing to
     * say, or `PENDING` when a tool held its call -- and then `done(response)`
     * is called once, when the last held call of it has answered.
     */
    handle(message, done) {
        if (!Array.isArray(message)) return this.one(message, done);

        /* A batch answers as one: each slot is filled now or when its call
           answers, and the response goes when no slot is left waiting. */
        const slots   = [];
        let   waiting = 0;
        let   started = false;
        const finish  = () => {
            const out = slots.filter((s) => s !== null);
            return out.length ? out : null;
        };
        for (let i = 0; i < message.length; i++) {
            const at = i;
            const result = this.one(message[i], (late) => {
                slots[at] = late;
                if (--waiting === 0 && started) done(finish() || []);
            });
            slots.push(result === PENDING ? null : result);
            if (result === PENDING) waiting++;
        }
        started = true;
        return waiting ? PENDING : finish();
    }

    one(message, done) {
        if (!message || typeof message !== "object" || Array.isArray(message)) {
            return { jsonrpc: "2.0", id: null,
                     error: { code: -32600, message: "a message is a JSON object" } };
        }

        const method = typeof message.method === "string" ? message.method : "";
        const hasId  = Dictionary.Has(message, "id") &&
                       message.id !== null && message.id !== undefined;
        const id     = hasId ? message.id : null;

        if (!method) {
            /* A response to a request this server did not make: nothing to do. */
            if (Dictionary.Has(message, "result") || Dictionary.Has(message, "error"))
                return null;
            return hasId ? this.fail(id, -32600, "not a request: no method") : null;
        }

        /* A notification has no id and is never answered. */
        if (!hasId) return null;

        const params = message.params && typeof message.params === "object"
            ? message.params : {};

        if (method === "initialize") {
            /* The client's version when this server speaks it, else the
               newest this one does: the client then decides whether it can
               talk to that, which is how MCP negotiates. */
            const asked = typeof params.protocolVersion === "string"
                ? params.protocolVersion : "";
            const result = {
                protocolVersion: VERSIONS.includes(asked) ? asked : VERSIONS[0],
                capabilities: { tools: {} },
                serverInfo: { name: this.name, version: this.version }
            };
            if (this.instructions) result.instructions = this.instructions;
            return this.ok(id, result);
        }
        if (method === "ping")       return this.ok(id, {});
        if (method === "tools/list") return this.ok(id, { tools: this.list() });
        if (method === "tools/call") return this.call(id, params, done);
        return this.fail(id, -32601, `unknown method: ${method}`);
    }

    /* The list the protocol publishes: the handler is the application's and
       never leaves the process. */
    list() {
        return this.tools.map((tool) => {
            const out = { name: tool.name, description: tool.description,
                          inputSchema: tool.inputSchema };
            if (tool.title) out.title = tool.title;
            if (Dictionary.Count(tool.annotations)) out.annotations = tool.annotations;
            return out;
        });
    }

    call(id, params, done) {
        const name = params && typeof params.name === "string" ? params.name : "";
        const args = params && params.arguments && typeof params.arguments === "object"
            ? params.arguments : {};
        const tool = this.tools.find((t) => t.name === name);
        if (!tool) {
            return this.toolError(id, `no tool called ${name}; the tools are ` +
                                      `${this.tools.map((t) => t.name).join(", ")}`);
        }

        /* The schema is checked here, once, for every application: what the
           handler reads is then the shape it declared, and a wrong call is
           an answer the model reads and corrects, naming the argument. */
        const wrong = invalid(tool.inputSchema, args, "");
        if (wrong) return this.toolError(id, `${tool.name}: ${wrong}`);

        const call = new McpCall(this, tool.name, (response) => done(response(id)));
        let value;
        try {
            value = tool.handler(args, call);
        } catch (e) {
            /* A throw is the answer even after `Hold`: the call is over, and
               an `Answer` that comes later says `false`. */
            call.end();
            return this.toolError(id, messageOf(e));
        } finally {
            call.inside = false;
        }

        if (!call.held) return this.toolAnswer(id, value);
        if (call.response) {
            /* Held and answered before the handler returned. */
            return call.response(id);
        }
        return PENDING;
    }

    /*
     * What a tool answered, as the protocol's result: a string is the text; an
     * image, or an array with one in it, is content of its own; anything else
     * is its JSON as text, and a plain object is also `structuredContent`,
     * which a client reads as data without parsing the text.
     */
    toolAnswer(id, value) {
        if (value instanceof McpImage)
            return this.ok(id, { content: [value.content()] });
        if (Array.isArray(value) && value.some((v) => v instanceof McpImage))
            return this.ok(id, { content: value.map((v) => v instanceof McpImage
                ? v.content() : { type: "text", text: this.text(v) }) });

        const result = { content: [{ type: "text", text: this.text(value) }] };
        if (value !== null && typeof value === "object" && !Array.isArray(value))
            result.structuredContent = value;
        return this.ok(id, result);
    }

    toolError(id, text) {
        return this.ok(id, { content: [{ type: "text", text: text }], isError: true });
    }

    text(value) {
        if (typeof value === "string") return value;
        return JSON.stringify(value === undefined ? null : value, null, 2);
    }

    ok(id, result) {
        return { jsonrpc: "2.0", id: id, result: result };
    }

    fail(id, code, message) {
        return { jsonrpc: "2.0", id: id, error: { code: code, message: message } };
    }
}

/**
 * One call of a tool, handed to its handler as the second argument -- what a
 * handler that cannot answer at once holds, and answers later.
 *
 * A handler that returns has answered; one that has to wait for something --
 * an `Exec`'s exit, a `Task`'s `Done`, an `Http` reply, a person -- asks
 * `call.Hold()` before it returns and passes the answer to `call.Answer` (or
 * an error to `call.Fail`) from that callback. It is `HttpRequest.Hold`'s
 * bargain, one level up: the window keeps repainting while the tool waits,
 * and the client gets its answer when there is one.
 *
 *     (args, call) => {
 *         call.Hold(120000);
 *         Exec.Run(["make", "check"], {}, null,
 *                  (code) => code === 0 ? call.Answer("passed")
 *                                       : call.Fail(`make check exited ${code}`));
 *     }
 */
export class McpCall {

    constructor(server, tool, deliver) {
        this.server   = server;
        this.tool     = tool;
        this.deliver  = deliver;
        this.inside   = true;     /* the handler has not returned yet */
        this.held     = false;
        this.ended    = false;
        this.answered = false;
        this.response = null;     /* (id) => response, when it ended inside */
        this.timer    = null;
    }

    /** The name of the tool this call is for. */
    get Tool() { return this.tool; }

    /**
     * Answer this call later: asked inside the handler, once, it lets the
     * handler return without answering, and `Answer` or `Fail` gives the
     * answer from a callback. **Gives up after 30 s** with an error that names
     * the tool; `timeout` is in milliseconds, and `0` waits for ever. Answers
     * the call.
     */
    Hold(timeout = 30000) {
        if (!this.inside)
            throw new Error(`${this.tool}: Hold is asked inside the tool's handler`);
        if (this.held) throw new Error(`${this.tool}: the call is already held`);
        if (this.server.stdio)
            throw new Error(`${this.tool}: this server answers on stdin and stdout, one ` +
                            "line at a time, and a held call would wait for a loop that " +
                            "is not turning; answer by returning");
        if (typeof timeout !== "number" || !(timeout >= 0))
            throw new RangeError(`${this.tool}: Hold takes milliseconds, 0 or more`);

        this.held = true;
        this.server.held.add(this);
        if (timeout > 0 && timeout !== Infinity) {
            const seconds = Math.round(timeout / 100) / 10;
            this.timer = Timer.After(timeout, () => {
                this.timer = null;
                this.settle((id) => this.server.toolError(id,
                    `${this.tool} did not answer within ${seconds} s`));
            });
        }
        return this;
    }

    /**
     * The answer to a held call: a string as it is, anything else as JSON,
     * like a handler's return. `true` when it reached the call; **`false`
     * when the call had already ended** -- its time ran out, or the server
     * stopped. Only after `Hold`; a second `Answer` or `Fail` throws.
     */
    Answer(value) {
        if (!this.ready("Answer")) return false;
        return this.settle((id) => this.server.toolAnswer(id, value));
    }

    /**
     * Ends a held call with an error: `error` is an `Error` or a sentence,
     * and its message is what the model reads, as a handler's throw would be.
     * Answers like `Answer`.
     */
    Fail(error) {
        if (!this.ready("Fail")) return false;
        return this.settle((id) => this.server.toolError(id, messageOf(error)));
    }

    /* Whether an `Answer` or `Fail` may go on, `false` for a call already
       ended, and a throw for one that was never held or already answered. */
    ready(verb) {
        if (!this.held)
            throw new Error(`${this.tool}: ${verb} answers a held call; a handler ` +
                            "that did not Hold answers by returning");
        if (this.answered)
            throw new Error(`${this.tool}: the call was already answered`);
        if (this.ended) return false;
        this.answered = true;
        return true;
    }

    settle(response) {
        if (this.ended) return false;
        this.end();
        if (this.inside) this.response = response;
        else             this.deliver(response);
        return true;
    }

    end() {
        this.ended = true;
        if (this.timer) {
            this.timer.Stop();
            this.timer = null;
        }
        this.server.held.delete(this);
    }
}

/* What `handle` answers for a message a held call has not finished. */
const PENDING = { pending: true };

/* The protocol versions this server speaks, newest first. The tools half of
   MCP is the same in all three; a client asking for another is offered the
   first. */
const VERSIONS = ["2025-06-18", "2025-03-26", "2024-11-05"];

function messageOf(error) {
    if (error && typeof error.message === "string") return error.message;
    return String(error);
}

/* What `McpServer.Image` answers: a picture a tool returns, written as the
   protocol's image content. Not exported -- it is made, not named. */
class McpImage {
    constructor(bytes, mimeType) {
        this.bytes    = bytes;
        this.mimeType = mimeType;
    }

    content() {
        return { type: "image", data: this.bytes.ToBase64(), mimeType: this.mimeType };
    }
}

/*
 * Why `value` does not fit `schema`, as a sentence, or `""`. The part of JSON
 * Schema a tool's arguments use: `type` (one or a list), `enum`, and for an
 * object `properties`, `required` and `additionalProperties`; for an array
 * `items`. A keyword this does not know is not checked, rather than refused:
 * the schema is the application's, and the handler still reads what it reads.
 * `path` names the place, `""` for the arguments themselves.
 */
function invalid(schema, value, path) {
    if (!schema || typeof schema !== "object") return "";
    const here = path || "the arguments";

    if (schema.type !== undefined) {
        const types = Array.isArray(schema.type) ? schema.type : [schema.type];
        if (!types.some((t) => isType(t, value)))
            return `${here} must be ${types.map(article).join(" or ")}, not ${kindOf(value)}`;
    }
    if (Array.isArray(schema.enum) && !schema.enum.some((e) => e === value))
        return `${here} must be one of ${schema.enum.map((e) => JSON.stringify(e)).join(", ")}`;

    if (isType("object", value)) {
        const props = schema.properties && typeof schema.properties === "object"
            ? schema.properties : {};
        for (const key of Array.isArray(schema.required) ? schema.required : [])
            if (!Dictionary.Has(value, key) || value[key] === undefined)
                return `${at(path, key)} is required`;
        for (const key of Dictionary.Keys(value)) {
            if (Dictionary.Has(props, key)) {
                const wrong = invalid(props[key], value[key], at(path, key));
                if (wrong) return wrong;
            } else if (schema.additionalProperties === false) {
                const known = Dictionary.Keys(props);
                return `${at(path, key)} is not ` + (path ? `a key of ${path}` : "an argument") +
                       (known.length ? `; ${path ? "they are" : "the arguments are"} ${known.join(", ")}`
                                     : "; it takes none");
            } else if (schema.additionalProperties && typeof schema.additionalProperties === "object") {
                const wrong = invalid(schema.additionalProperties, value[key], at(path, key));
                if (wrong) return wrong;
            }
        }
    }
    if (Array.isArray(value) && schema.items && typeof schema.items === "object") {
        for (let i = 0; i < value.length; i++) {
            const wrong = invalid(schema.items, value[i], `${here}[${i}]`);
            if (wrong) return wrong;
        }
    }
    return "";
}

function isType(type, value) {
    switch (type) {
    case "string":  return typeof value === "string";
    case "boolean": return typeof value === "boolean";
    case "number":  return typeof value === "number" && Number.isFinite(value);
    case "integer": return Number.isInteger(value);
    case "null":    return value === null;
    case "array":   return Array.isArray(value);
    case "object":  return value !== null && typeof value === "object" && !Array.isArray(value);
    }
    return true;     /* a type this does not know is not checked */
}

function kindOf(value) {
    if (value === null) return "null";
    if (Array.isArray(value)) return "an array";
    if (typeof value === "object") return "an object";
    return `${article(typeof value)} (${JSON.stringify(value)})`;
}

function article(type) {
    return ("aeiou".includes(type.charAt(0)) ? "an " : "a ") + type;
}

function at(path, key) {
    return path ? `${path}.${key}` : key;
}
