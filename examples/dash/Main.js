/*
 * Bintana Dash: a live dashboard in the browser, served by Http.Server.
 *
 * One server, one port, and two handlers:
 *
 *   Request     page, /api/state, /api/history, and the upgrade's gate
 *   WebSocket   /live/<token>, after Request leaves the upgrade unanswered
 *
 * **`Request` runs first for an upgrade too.** It can answer `401`, `404` or a
 * page to refuse it; returning without an answer hands an `Upgrade: websocket`
 * to the `WebSocket` handler. Other upgrades (`h2c`, a custom protocol) are
 * ordinary requests this server cannot switch, and are answered here.
 *
 * **The token is not a login.** It is written into the page, and the page is
 * served to whoever reaches `/` -- with `--any`, anybody on the network. What
 * it stops is another site's page opening this socket from a browser that can
 * reach the dashboard: that page cannot read ours, so it never learns the
 * token. It sits in the path because a browser's WebSocket constructor cannot
 * set an `Authorization` header. A dashboard with something to protect puts
 * `Auth` on the server or a proxy in front; on a server-side socket, `Headers`,
 * `Query` and `Origin` are there for a handshake that checks a cookie or an
 * origin.
 *
 * Data is simulated: a `Timer` walks temperature and pressure, keeps two
 * minutes of history and broadcasts each point. The page draws two value
 * cards, a chart and a button; the button sends an action back over the same
 * socket.
 *
 * Run:
 *   ./build/bintana examples/dash
 *   ./build/bintana examples/dash --any       # listen on the LAN, not loopback
 *   ./build/bintana examples/dash --selftest  # page, API, WS, action, no browser
 *
 * This is an example, not a server framework: one process, one JS loop, a
 * handful of clients. A public dashboard wants Caddy/nginx in front, or a
 * real backend.
 */
"use strict";

const TITLE      = "Bintana Dash";
const SELFTEST   = Application.Arguments.includes("--selftest");
const LAN        = Application.Arguments.includes("--any");
const HOST       = LAN ? "any" : "local";
const TOKEN      = Random.Bytes(16).ToHex();
const MAX_POINTS = 120;

const CARDS = [
    { id: "temp",     type: "value",  title: "Temperature", unit: "°C" },
    { id: "pressure", type: "value",  title: "Pressure",    unit: "hPa" },
    { id: "chart",    type: "chart",  title: "Temperature · last 2 min", source: "temp" },
    { id: "reset",    type: "button", title: "Control",     label: "Reset series" }
];

const state   = { temp: 21.5, pressure: 1013.2 };
const history = { temp: [], pressure: [] };
const clients = [];

const srv = Http.Server({ Host: HOST, Port: 0 });

let page = "";
let presenceTimer = null;

/* --- the model ---------------------------------------------------------- */

function clamp(value, low, high) {
    return value < low ? low : (value > high ? high : value);
}

function sendTo(client, message) {
    if (!client.open) return;

    try {
        client.ws.Send(JSON.stringify(message));
    } catch (e) {
        client.open = false;
        removeClient(client);
    }
}

function removeClient(client) {
    const at = clients.indexOf(client);

    if (at < 0) return;
    clients.splice(at, 1);
    schedulePresence();
}

/* One presence message per burst of joins and leaves, not one per client:
 * a hundred tabs opening at once should not make ten thousand messages. */
function schedulePresence() {
    if (presenceTimer) return;
    presenceTimer = Timer.After(100, () => {
        presenceTimer = null;
        broadcast({ type: "presence", clients: clients.length });
    });
}

function broadcast(message) {
    const text = JSON.stringify(message);
    let removed = false;

    for (let i = clients.length - 1; i >= 0; i--) {
        const client = clients[i];

        if (!client.open) continue;
        try {
            client.ws.Send(text);
        } catch (e) {
            client.open = false;
            clients.splice(i, 1);
            removed = true;
        }
    }
    if (removed) schedulePresence();
}

function snapshot() {
    return {
        type: "hello",
        title: TITLE,
        cards: CARDS,
        values: { temp: state.temp, pressure: state.pressure },
        history: { temp: history.temp, pressure: history.pressure },
        clients: clients.length,
        time: Date.now()
    };
}

function push(id, value) {
    state[id] = value;

    const list = history[id];

    if (list) {
        list.push({ t: Date.now(), v: value });
        while (list.length > MAX_POINTS) list.shift();
    }
    broadcast({ type: "update", id: id, value: value, t: Date.now() });
}

function reset() {
    state.temp = 21.5;
    state.pressure = 1013.2;
    history.temp.length = 0;
    history.pressure.length = 0;
    broadcast(snapshot());
    broadcast({ type: "toast", text: "Series reset" });
}

function tick() {
    const temp = clamp(state.temp + Random.Int(-15, 15) / 100, 18, 28);
    const pressure = clamp(state.pressure + Random.Int(-4, 4) / 10, 1000, 1025);

    push("temp", Math.round(temp * 100) / 100);
    push("pressure", Math.round(pressure * 10) / 10);
}

/* --- the server --------------------------------------------------------- */

function start() {
    page = File.Load(Path.Join(Application.Directory, "dash.html"))
        .split("__TITLE__").join(TITLE)
        .split("__TOKEN__").join(TOKEN);

    srv.MaxBody = 16 * 1024;
    srv.WebSocketKeepalive = 30;

    srv.Request = (req) => {
        const upgrade = String(req.Headers["upgrade"] || "").toLowerCase();

        if (upgrade.includes("websocket")) {
            if (req.Path.indexOf("/live/") === 0)
                return;                  /* the WebSocket handler takes it */
            req.Answer(404, "not here");
            return;
        }

        if (req.Method !== "GET" && req.Method !== "HEAD") {
            req.Answer(405, "read-only");
            return;
        }

        const noStore = { "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff" };

        if (req.Path === "/" || req.Path === "/index.html") {
            req.Answer(200, page, { ContentType: "text/html; charset=utf-8", Headers: noStore });
            return;
        }
        if (req.Path === "/api/state") {
            req.Answer(200, {
                title: TITLE,
                cards: CARDS,
                values: { temp: state.temp, pressure: state.pressure },
                clients: clients.length,
                time: Date.now()
            }, { Headers: noStore });
            return;
        }
        if (req.Path === "/api/history") {
            req.Answer(200, { temp: history.temp, pressure: history.pressure },
                       { Headers: noStore });
            return;
        }
        if (req.Path === "/health") {
            req.Answer(200, "ok", { Headers: noStore });
            return;
        }
        req.Answer(404, "not here");
    };

    srv.WebSocket = (ws) => {
        const parts = (ws.Url || "").split("/");
        const token = parts[parts.length - 1];

        if (token !== TOKEN) {
            ws.Close(1008, "forbidden");
            return;
        }

        const client = { ws: ws, open: true };
        const drop = () => {
            if (!client.open) return;
            client.open = false;
            removeClient(client);
        };

        clients.push(client);

        ws.OnMessage = (bytes, isText) => {
            if (!isText) return;

            let message;

            try {
                message = JSON.parse(bytes.ToText());
            } catch (e) {
                return;
            }

            if (message.type === "ping")
                sendTo(client, { type: "pong", time: Date.now() });
            else if (message.type === "action" && message.id === "reset")
                reset();
        };
        ws.OnClosed = drop;
        ws.OnError = drop;

        sendTo(client, snapshot());
        schedulePresence();
    };

    srv.Start();
    Timer.Every(1000, tick);

    Console.WriteLine(`dash: ${srv.Url}`);
    Console.WriteLine(`dash: live at /live/${TOKEN.slice(0, 8)}… on the same port`);
    if (LAN) {
        Console.WriteLine(`dash: from another device open http://<this-machine>:${srv.Port}/`);
        Console.WriteLine("dash: listening on the LAN (--any); use TLS and a proxy before exposing it");
    }
}

/* --- a headless check of page, API, socket and action ------------------- */

function selftest() {
    let finished = false;
    let failed = 0;
    let wsTest = null;
    let badWs = null;
    let badStarted = false;
    let watchdog = null;

    const fail = (why) => {
        failed++;
        Console.WriteLine(`FAIL ${why}`);
    };

    const done = (why) => {
        if (finished) return;
        finished = true;
        if (watchdog) watchdog.Stop();
        if (why) fail(why);
        /* A close handshake that was just started needs a turn before the
         * server takes the socket away; stopping inside it makes libsoup
         * complain about a second close. */
        Timer.After(150, () => {
            srv.Stop();
            Console.WriteLine(failed ? `dash selftest: ${failed} failed` : "dash selftest: ok");
            Application.Quit(failed ? 1 : 0);
        });
    };

    watchdog = Timer.After(20000, () => done("timeout"));

    const checkBadToken = () => {
        badWs = new WebSocket({ Url: `ws://127.0.0.1:${srv.Port}/live/nope` });
        badWs.OnClosed = (code) => {
            if (code === 1008) Console.WriteLine("ok   bad token refused");
            else fail(`bad token closed ${code}`);
            done();
        };
        badWs.OnError = () => { /* a close follows */ };
        badWs.Open();
    };

    const checkWs = () => {
        wsTest = new WebSocket({ Url: `ws://127.0.0.1:${srv.Port}/live/${TOKEN}` });

        let hello = false;
        let update = false;
        let toast = false;
        let sentReset = false;

        const maybeDone = () => {
            if (hello && update && toast && !badStarted) {
                badStarted = true;
                Console.WriteLine("ok   ws hello/update/action");
                checkBadToken();
            }
        };

        wsTest.OnMessage = (bytes, isText) => {
            if (!isText) return;

            let message;

            try {
                message = JSON.parse(bytes.ToText());
            } catch (e) {
                return;
            }

            if (message.type === "hello") {
                if (!hello) {
                    hello = true;
                    Console.WriteLine("ok   ws hello");
                }
                if (!sentReset) {
                    sentReset = true;
                    wsTest.Send(JSON.stringify({ type: "action", id: "reset" }));
                }
            } else if (message.type === "update" && message.id === "temp") {
                if (!update) {
                    update = true;
                    Console.WriteLine("ok   ws update");
                }
            } else if (message.type === "toast") {
                if (!toast) {
                    toast = true;
                    Console.WriteLine("ok   ws action");
                }
            }
            maybeDone();
        };
        wsTest.OnError = (e) => done(`ws: ${e.Kind}: ${e.Message}`);
        wsTest.OnClosed = (code) => {
            if (!finished) done(`ws closed ${code}`);
        };
        wsTest.Open();
    };

    const checkHistory = () => {
        Http.Get(`${srv.Url}api/history`, { Timeout: 5000 }, (r) => {
            if (r.Status !== 200) {
                done(`api/history: ${r.Status}`);
                return;
            }

            let historyDoc;

            try {
                historyDoc = JSON.parse(r.Body.ToText());
            } catch (e) {
                done(`api/history json: ${e.message}`);
                return;
            }

            if (!historyDoc.temp || !historyDoc.pressure)
                fail("api/history has no series");
            else
                Console.WriteLine("ok   api/history");
            checkWs();
        }, (e) => done(`api/history: ${e.Message}`));
    };

    const checkState = () => {
        Http.Get(`${srv.Url}api/state`, { Timeout: 5000 }, (r) => {
            if (r.Status !== 200) {
                done(`api/state: ${r.Status}`);
                return;
            }

            let stateDoc;

            try {
                stateDoc = JSON.parse(r.Body.ToText());
            } catch (e) {
                done(`api/state json: ${e.message}`);
                return;
            }

            if (!stateDoc.values || typeof stateDoc.values.temp !== "number")
                fail("api/state has no temp");
            if (!stateDoc.cards || stateDoc.cards.length < 3)
                fail("api/state has no cards");
            if (!failed) Console.WriteLine("ok   api/state");
            checkHistory();
        }, (e) => done(`api/state: ${e.Message}`));
    };

    Http.Get(srv.Url, { Timeout: 5000 }, (r) => {
        if (r.Status !== 200) {
            done(`page: ${r.Status}`);
            return;
        }

        const body = r.Body.ToText();

        if (!body.includes(TITLE) || body.includes("__TOKEN__"))
            done("page was not built");
        else {
            Console.WriteLine("ok   page");
            checkState();
        }
    }, (e) => done(`page: ${e.Message}`));
}

function Main() {
    start();

    if (SELFTEST) selftest();
}
