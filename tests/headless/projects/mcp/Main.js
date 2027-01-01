"use strict";

/*
 * `lib/mcp`, exercised the way a client does: a server in this process, a
 * tool, a refusal, a notification, a batch of one, a wrong token and the SSE
 * fallback, all over `Http.Post`.
 *
 * This is a `main`, so it runs in the core with no toolkit; `Http` is the
 * same global there. The guard is `Timer.After`, because a callback that never
 * comes is a hang and the suite's timeout is the wrong place to find it.
 */

const TOKEN   = "test-token";
const HEADERS = { Authorization: `Bearer ${TOKEN}`, Accept: "application/json" };

let failures = 0;

function check(ok, what) {
    if (ok) Console.WriteLine(`ok   ${what}`);
    else {
        failures++;
        Console.WriteLine(`FAIL ${what}`);
    }
}

/*
 * The stdio half: this same project, started again with `--stdio` by the step
 * that tests `Serve`, is the server a client launches as a command.
 */
function serveStdio() {
    const server = new McpServer({ Name: "mcp-stdio", Version: "0.1" });
    server.Tool("echo", "Answers the text it was given",
        { type: "object", properties: { text: { type: "string" } }, required: ["text"] },
        (args) => `echo:${args.text}`);
    server.Tool("holder", "Tries to answer later",
        { type: "object", properties: {} },
        (args, call) => { call.Hold(); });
    server.Serve();
}

function Main() {
    if (Application.Arguments.includes("--stdio")) {
        serveStdio();
        return;
    }
    const server = new McpServer({
        Name: "mcp-test",
        Version: "0.1",
        Token: TOKEN,
        Origins: ["http://localhost:5173"]
    });

    server.Tool("echo", "Answers the text it was given",
        { type: "object", properties: { text: { type: "string" } },
          required: ["text"] },
        (args) => `echo:${args.text}`,
        { Title: "Echo", ReadOnly: true, Idempotent: true });

    /* A schema with the keywords the library checks: a closed object, an
       enum, an integer, and a nested object with its own required key. */
    let strictRan = 0;
    server.Tool("strict", "Checks its arguments",
        { type: "object", additionalProperties: false, required: ["size"],
          properties: {
              size:  { type: "string", enum: ["small", "large"] },
              count: { type: "integer" },
              at:    { type: "object", required: ["x"],
                       properties: { x: { type: "number" }, y: { type: "number" } } },
              tags:  { type: "array", items: { type: "string" } }
          } },
        (args) => { strictRan++; return "ran"; });

    server.Tool("data", "Answers an object", { type: "object", properties: {} },
        () => ({ Count: 2, Names: ["a", "b"] }));
    server.Tool("list", "Answers an array", { type: "object", properties: {} },
        () => [1, 2]);
    /* The eight bytes every PNG starts with, which is enough to be one. */
    const png = Bytes.FromHex("89504e470d0a1a0a");
    server.Tool("picture", "Answers an image", { type: "object", properties: {} },
        () => McpServer.Image(png));
    server.Tool("captioned", "Answers a caption and an image",
        { type: "object", properties: {} },
        () => ["the canvas", McpServer.Image(png, "image/x-test")]);

    server.Tool("fail", "Always throws",
        { type: "object", properties: {} },
        () => { throw new Error("boom"); });

    /* Held calls: answered from a timer, the way an `Exec`'s exit or a
       `Task`'s `Done` would answer one. */
    server.Tool("later", "Answers after a moment",
        { type: "object", properties: { text: { type: "string" } } },
        (args, call) => {
            call.Hold();
            Timer.After(50, () => call.Answer(`later:${args.text}`));
        });

    server.Tool("laterfail", "Fails after a moment",
        { type: "object", properties: {} },
        (args, call) => {
            call.Hold();
            Timer.After(50, () => call.Fail(new Error("it went wrong later")));
        });

    /* Held for 100 ms and never answered in time; the answer that comes
       afterwards is told it is too late. */
    let lateAnswer = null;
    server.Tool("slow", "Takes too long",
        { type: "object", properties: {} },
        (args, call) => {
            call.Hold(100);
            Timer.After(300, () => { lateAnswer = call.Answer("too late"); });
        });

    server.Tool("quick", "Holds and answers before returning",
        { type: "object", properties: {} },
        (args, call) => {
            call.Hold();
            call.Answer(`quick:${call.Tool}`);
            return "the return is not the answer once held";
        });

    server.Tool("unheld", "Answers without holding",
        { type: "object", properties: {} },
        (args, call) => {
            try {
                call.Answer("x");
                return "Answer without Hold was taken";
            } catch (e) {
                return `refused: ${e.message}`;
            }
        });

    let url = "";
    try {
        url = server.Start(0);
    } catch (e) {
        /* A build without libsoup has no Http.Server; that is that build's
           answer, and tests/headless.sh says so rather than failing. */
        if (String(e).includes("libsoup")) {
            Console.WriteLine("mcp: this build has no Http.Server");
            return;
        }
        throw e;
    }

    const steps = [];
    let at = 0;

    const next = () => {
        if (at >= steps.length) {
            server.Stop();
            Application.Quit(failures ? 1 : 0);
            return;
        }
        steps[at++](next);
    };

    const post = (body, headers, done) => {
        Http.Post(url, body, { Headers: headers, Timeout: 10000 },
            /* A step that throws -- an answer without the shape it reads -- is
               a failure that names itself, and the run goes on to the next;
               left to propagate, it stopped the chain and only the 20 s guard
               said anything. */
            (r) => {
                try { done(r); }
                catch (e) {
                    failures++;
                    Console.WriteLine(`FAIL a step threw: ${e.message}`);
                    next();
                }
            },
            (e) => {
                failures++;
                Console.WriteLine(`FAIL request: ${e.Message}`);
                next();
            });
    };

    const parsed = (r) => JSON.parse(r.Body.ToText());

    steps.push((go) => post(
        { jsonrpc: "2.0", id: 1, method: "initialize",
          params: { protocolVersion: "2025-06-18", capabilities: {} } },
        HEADERS, (r) => {
            const d = parsed(r);
            check(r.Status === 200, "initialize answers 200");
            check(d.result.serverInfo.name === "mcp-test", "initialize names the server");
            check(d.result.protocolVersion === "2025-06-18", "initialize echoes the version");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", id: 2, method: "tools/list" },
        HEADERS, (r) => {
            const names = parsed(r).result.tools.map((t) => t.name).sort();
            check(names.join(",") ===
                  "captioned,data,echo,fail,later,laterfail,list,picture,quick,slow,strict,unheld",
                  "tools/list lists every tool");
            check(!("handler" in parsed(r).result.tools[0]), "the handler is not published");
            const echo = parsed(r).result.tools.find((t) => t.name === "echo");
            const fail = parsed(r).result.tools.find((t) => t.name === "fail");
            check(echo.title === "Echo" && echo.annotations.title === "Echo" &&
                  echo.annotations.readOnlyHint === true &&
                  echo.annotations.idempotentHint === true,
                  "a tool's options are published as its title and annotations");
            check(echo.annotations.destructiveHint === undefined &&
                  fail.annotations === undefined && fail.title === undefined,
                  "...and only what the application said");
            go();
        }));

    steps.push((go) => post(
        { jsonrpc: "2.0", id: 3, method: "tools/call",
          params: { name: "echo", arguments: { text: "hi" } } },
        HEADERS, (r) => {
            const d = parsed(r);
            check(d.result.content[0].text === "echo:hi", "tools/call answers the handler");
            check(!d.result.isError, "a good call is not an error");
            go();
        }));

    steps.push((go) => post(
        { jsonrpc: "2.0", id: 4, method: "tools/call",
          params: { name: "fail", arguments: {} } },
        HEADERS, (r) => {
            const d = parsed(r);
            check(d.result.isError === true, "a throw is isError");
            check(d.result.content[0].text === "boom", "the throw's sentence is the content");
            go();
        }));

    steps.push((go) => post(
        { jsonrpc: "2.0", id: 5, method: "tools/call",
          params: { name: "nope", arguments: {} } },
        HEADERS, (r) => {
            check(parsed(r).result.isError === true, "an unknown tool is isError");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", method: "notifications/initialized" },
        HEADERS, (r) => {
            check(r.Status === 202, "a notification answers 202");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", id: 6, method: "ping" },
        { Authorization: "Bearer wrong", Accept: "application/json" }, (r) => {
            check(r.Status === 401, "a wrong token answers 401");
            go();
        }));

    /* The token changed while the server listens: the old one is refused from
       the next request, the new one let in, and what is not text changes
       nothing -- `undefined` read as no token would open the server. */
    steps.push((go) => {
        server.Token = "second-token";
        post({ jsonrpc: "2.0", id: 60, method: "ping" }, HEADERS, (r) => {
            check(r.Status === 401, "a token changed while listening refuses the old one");
            go();
        });
    });
    steps.push((go) => {
        let said = "";
        try { server.Token = undefined; } catch (e) { said = e.message; }
        check(said.includes("takes a string") && server.Token === "second-token",
              "a token that is not text is refused and changes nothing");
        post({ jsonrpc: "2.0", id: 61, method: "ping" },
            { Authorization: "Bearer second-token", Accept: "application/json" }, (r) => {
                check(r.Status === 200 && server.Url === url,
                      "...and the new one is let in, at the same address");
                server.Token = TOKEN;
                go();
            });
    });

    steps.push((go) => post({ jsonrpc: "2.0", id: 7, method: "ping" },
        { Authorization: `Bearer ${TOKEN}`, Accept: "text/event-stream" }, (r) => {
            const text = r.Body.ToText();
            check(text.startsWith("event: message"), "the SSE fallback sends an event");
            const data = text.split("data: ")[1].trim();
            check(JSON.parse(data).result !== undefined, "the SSE data is the answer");
            go();
        }));

    steps.push((go) => post(
        [{ jsonrpc: "2.0", id: 8, method: "ping" }, { jsonrpc: "2.0", id: 9, method: "ping" }],
        HEADERS, (r) => {
            const d = parsed(r);
            check(Array.isArray(d) && d.length === 2, "a batch answers each request");
            go();
        }));

    const tool = (id, name, args) => ({ jsonrpc: "2.0", id: id, method: "tools/call",
                                         params: { name: name, arguments: args || {} } });
    const textOf = (r) => parsed(r).result.content[0].text;

    steps.push((go) => post(tool(20, "later", { text: "hi" }), HEADERS, (r) => {
        check(r.Status === 200 && textOf(r) === "later:hi",
              "a held call is answered when the handler answers it");
        check(!parsed(r).result.isError, "...and is not an error");
        go();
    }));

    steps.push((go) => post(tool(21, "laterfail"), HEADERS, (r) => {
        check(parsed(r).result.isError === true &&
              textOf(r) === "it went wrong later", "a held call's Fail is the error");
        go();
    }));

    steps.push((go) => post(tool(22, "slow"), HEADERS, (r) => {
        check(parsed(r).result.isError === true &&
              textOf(r) === "slow did not answer within 0.1 s",
              "a held call past its time is an error naming the tool");
        Timer.After(400, () => {
            check(lateAnswer === false, "...and the answer that comes after says false");
            go();
        });
    }));

    steps.push((go) => post(tool(23, "quick"), HEADERS, (r) => {
        check(textOf(r) === "quick:quick",
              "a call held and answered before the handler returns answers at once");
        go();
    }));

    steps.push((go) => post(tool(24, "unheld"), HEADERS, (r) => {
        check(textOf(r).startsWith("refused: unheld: Answer answers a held call"),
              "Answer without Hold is refused");
        go();
    }));

    steps.push((go) => post([tool(25, "later", { text: "a" }), tool(26, "echo", { text: "b" })],
        HEADERS, (r) => {
            const d = parsed(r);
            check(Array.isArray(d) && d.length === 2 &&
                  d[0].id === 25 && d[0].result.content[0].text === "later:a" &&
                  d[1].id === 26 && d[1].result.content[0].text === "echo:b",
                  "a batch with a held call waits for it, in the batch's order");
            go();
        }));

    steps.push((go) => post(
        { jsonrpc: "2.0", id: 27, method: "initialize",
          params: { protocolVersion: "2025-03-26", capabilities: {} } },
        HEADERS, (r) => {
            check(parsed(r).result.protocolVersion === "2025-03-26",
                  "initialize keeps a version it speaks");
            go();
        }));

    steps.push((go) => post(
        { jsonrpc: "2.0", id: 28, method: "initialize",
          params: { protocolVersion: "1999-01-01", capabilities: {} } },
        HEADERS, (r) => {
            check(parsed(r).result.protocolVersion === "2025-06-18",
                  "...and offers its newest for one it does not");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", id: 29, method: "ping" },
        { ...HEADERS, "MCP-Protocol-Version": "1999-01-01" }, (r) => {
            check(r.Status === 400, "a request in a version it never offered answers 400");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", id: 30, method: "ping" },
        { ...HEADERS, "MCP-Protocol-Version": "2025-06-18" }, (r) => {
            check(r.Status === 200, "...and one in a version it speaks is answered");
            go();
        }));

    /* The arguments are checked against the schema before the handler runs:
       each wrong call names what is wrong, and the handler never sees it. */
    const refused = (id, args, what, expect) => steps.push((go) =>
        post(tool(id, "strict", args), HEADERS, (r) => {
            check(parsed(r).result.isError === true && textOf(r) === expect,
                  `${what} is refused naming it`);
            go();
        }));
    refused(40, {}, "a missing argument", "strict: size is required");
    refused(41, { size: 5 }, "a wrong type",
            "strict: size must be a string, not a number (5)");
    refused(42, { size: "medium" }, "a value outside the enum",
            "strict: size must be one of \"small\", \"large\"");
    refused(43, { size: "small", colour: "red" }, "an argument the schema does not have",
            "strict: colour is not an argument; the arguments are size, count, at, tags");
    refused(44, { size: "small", count: 1.5 }, "a fraction for an integer",
            "strict: count must be an integer, not a number (1.5)");
    refused(45, { size: "small", at: { y: 1 } }, "a nested missing key",
            "strict: at.x is required");
    refused(46, { size: "small", tags: ["a", 2] }, "a wrong item",
            "strict: tags[1] must be a string, not a number (2)");
    steps.push((go) => post(tool(47, "strict", { size: "large", count: 3, at: { x: 1 },
                                                  tags: ["a"] }),
        HEADERS, (r) => {
            check(textOf(r) === "ran" && strictRan === 1,
                  "...and a call that fits runs, once, after seven that did not");
            go();
        }));

    steps.push((go) => post(tool(48, "data"), HEADERS, (r) => {
        const result = parsed(r).result;
        check(result.structuredContent && result.structuredContent.Count === 2 &&
              result.structuredContent.Names.join() === "a,b",
              "an object answered is structuredContent");
        check(JSON.parse(result.content[0].text).Count === 2,
              "...and its JSON is still the text");
        go();
    }));

    steps.push((go) => post(tool(49, "list"), HEADERS, (r) => {
        check(parsed(r).result.structuredContent === undefined &&
              JSON.parse(textOf(r)).join() === "1,2",
              "an array is only text: structuredContent is an object");
        go();
    }));

    steps.push((go) => post(tool(50, "picture"), HEADERS, (r) => {
        const c = parsed(r).result.content;
        check(c.length === 1 && c[0].type === "image" && c[0].mimeType === "image/png" &&
              c[0].data === png.ToBase64(),
              "an image answered is image content, base64, PNG by default");
        go();
    }));

    steps.push((go) => post(tool(51, "captioned"), HEADERS, (r) => {
        const c = parsed(r).result.content;
        check(c.length === 2 && c[0].type === "text" && c[0].text === "the canvas" &&
              c[1].type === "image" && c[1].mimeType === "image/x-test",
              "an array with an image is each item its own content, in order");
        go();
    }));

    /* Serve: this project again as a child with `--stdio`, a session written
       to its stdin and its stdin closed, as a client that launches a command
       does. */
    steps.push((go) => {
        const lines = [];
        const line = (id, method, params) =>
            `${JSON.stringify({ jsonrpc: "2.0", id: id, method: method, params: params })}\n`;
        const child = Exec.Run([Application.Executable, Application.Directory, "--stdio"],
            { Stderr: "separate" },
            (out) => lines.push(out),
            (code) => {
                const messages = lines.map((l) => { try { return JSON.parse(l); }
                                                    catch (e) { return null; } });
                const by = (id) => messages.find((m) => m && m.id === id) || {};
                const said = (id) => (by(id).result && by(id).result.content)
                    ? by(id).result.content[0].text : "";
                check(code === 0 && messages.every((m) => m !== null),
                      "Serve writes only JSON lines, and ends when stdin does");
                check(by(1).result && by(1).result.serverInfo.name === "mcp-stdio",
                      "Serve answers initialize on stdout");
                check(said(2) === "echo:hi", "...and a tool, one line a call");
                check(by(3).result && by(3).result.isError === true &&
                      said(3).includes("answer by returning"),
                      "a held call is refused on stdio, saying why", said(3));
                check(said(4) === "echo: text is required",
                      "...and the schema is checked there too", said(4));
                go();
            });
        child.Write(line(1, "initialize", { protocolVersion: "2025-06-18" }));
        child.Write(line(2, "tools/call", { name: "echo", arguments: { text: "hi" } }));
        child.Write(line(3, "tools/call", { name: "holder", arguments: {} }));
        child.Write(line(4, "tools/call", { name: "echo", arguments: {} }));
        child.CloseInput();
    });

    /* No token is a server too: an application may leave the boundary at
       loopback. It answers a client that sends no Authorization -- and the
       checks that are about the browser, not about the token, still hold. */
    let open = null;
    let openUrl = "";
    const openPost = (body, headers, done) => {
        Http.Post(openUrl, body, { Headers: headers, Timeout: 10000 },
            (r) => {
                try { done(r); }
                catch (e) {
                    failures++;
                    Console.WriteLine(`FAIL a step threw: ${e.message}`);
                    next();
                }
            },
            (e) => {
                failures++;
                Console.WriteLine(`FAIL request: ${e.Message}`);
                next();
            });
    };
    steps.push((go) => {
        open = new McpServer({ Name: "mcp-open" });
        open.Tool("echo", "Answers the text it was given",
            { type: "object", properties: { text: { type: "string" } }, required: ["text"] },
            (args) => `open:${args.text}`);
        openUrl = open.Start(0);
        openPost({ jsonrpc: "2.0", id: 60, method: "initialize",
                   params: { protocolVersion: "2025-06-18" } },
            { Accept: "application/json" }, (r) => {
                check(r.Status === 200 && parsed(r).result.serverInfo.name === "mcp-open",
                      "a server with no Token answers a client that sends none");
                go();
            });
    });
    steps.push((go) => openPost(tool(61, "echo", { text: "hi" }),
        { Accept: "application/json" }, (r) => {
            check(textOf(r) === "open:hi", "...and runs its tools");
            go();
        }));
    steps.push((go) => openPost({ jsonrpc: "2.0", id: 62, method: "ping" },
        { Accept: "application/json", Authorization: "Bearer whatever" }, (r) => {
            check(r.Status === 200, "...whatever Authorization a client sends");
            go();
        }));
    steps.push((go) => openPost({ jsonrpc: "2.0", id: 63, method: "ping" },
        { Accept: "application/json", Origin: "http://evil.example" }, (r) => {
            check(r.Status === 403, "with no Token, a page's Origin is still refused");
            go();
        }));
    steps.push((go) => {
        const openPort = openUrl.slice(openUrl.lastIndexOf(":") + 1, openUrl.lastIndexOf("/"));
        openPost({ jsonrpc: "2.0", id: 64, method: "ping" },
            { Accept: "application/json", Host: `rebound.example:${openPort}` }, (r) => {
                check(r.Status === 403, "...and so is a Host that is not loopback");
                open.Stop();
                go();
            });
    });

    /* A page's request: the token is right, and that is the point -- a page
       that somehow had it is still not a client. */
    const as = (extra) => ({ ...HEADERS, ...extra });

    steps.push((go) => post({ jsonrpc: "2.0", id: 10, method: "ping" },
        as({ Origin: "http://evil.example" }), (r) => {
            check(r.Status === 403, "a page's Origin answers 403, token or not");
            check(r.Body.ToText().includes("http://evil.example"),
                  "the refusal names the origin");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", id: 11, method: "ping" },
        as({ Origin: "http://localhost:5173" }), (r) => {
            check(r.Status === 200, "an origin in Origins is answered");
            go();
        }));

    const port = url.slice(url.lastIndexOf(":") + 1, url.lastIndexOf("/"));

    /* DNS rebinding: the request reaches 127.0.0.1, under a name the page
       owns, and that name is what arrives in Host. */
    steps.push((go) => post({ jsonrpc: "2.0", id: 12, method: "ping" },
        as({ Host: `rebound.example:${port}` }), (r) => {
            check(r.Status === 403, "a Host that is not loopback answers 403");
            go();
        }));

    steps.push((go) => post({ jsonrpc: "2.0", id: 13, method: "ping" },
        as({ Host: `localhost:${port}` }), (r) => {
            check(r.Status === 200, "Host: localhost is loopback too");
            go();
        }));

    Timer.After(20000, () => {
        Console.WriteLine("FAIL the MCP test did not finish in 20 s");
        Application.Quit(1);
    });

    next();
}
