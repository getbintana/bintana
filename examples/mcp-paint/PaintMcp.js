/*
 * The paint canvas's MCP tools: an agent sends a whole drawing, and the window
 * draws it.
 *
 *     ./build/bintana examples/mcp-paint --mcp 7333
 *
 * `draw_batch` is the point: a floor plan or a sketch is thirty primitives, and
 * they go in one call and one repaint, not thirty round trips. `canvas_view`
 * answers the canvas as a picture, so the agent looks at what it drew;
 * `draw_clear` empties it, `canvas_state` answers what is on it, and
 * `draw_export` writes the same frame as a PNG. Each tool says what kind it is
 * (read only, destructive), and the server takes a token made for the run. Everything is validated before any of it is
 * added, so a bad figure in the middle leaves the canvas as it was.
 *
 * The figures are the application's model, not a second one: `PaintForm.add`
 * saves `paint.json` and calls `Canvas.Redraw`, which is the same `Draw` the
 * window uses. Nothing here touches a painter or a widget.
 */

const KIND = ["point", "line", "arrow", "text"];

function McpText(description) {
    return { type: "string", description: description };
}

function McpNumber(description) {
    return { type: "number", description: description };
}

function McpSchema(properties, required) {
    return {
        type: "object",
        properties: properties,
        required: required || [],
        additionalProperties: false
    };
}

const FIGURE = {
    type: "object",
    properties: {
        kind: { type: "string", enum: KIND,
                description: "point, line, arrow or text." },
        x: McpNumber("point/text: the x, in canvas pixels."),
        y: McpNumber("point/text: the y, in canvas pixels."),
        x1: McpNumber("line/arrow: the start x."),
        y1: McpNumber("line/arrow: the start y."),
        x2: McpNumber("line/arrow: the end x."),
        y2: McpNumber("line/arrow: the end y."),
        text: McpText("text: the words."),
        color: McpText("Optional: a CSS colour, #rrggbb or a name. Dark grey by default."),
        size: McpNumber("point/text: pixels. Default 8 for a point, 16 for text."),
        width: McpNumber("line/arrow: pixels. Default 2.")
    },
    required: ["kind"]
};

export class PaintMcp {

    /** @param {PaintForm} form */
    constructor(form) {
        this.form   = form;
        this.server = null;
        this.url    = "";
        this.port   = "";
        this.token  = "";
    }

    get Url() { return this.url; }

    /* What a client sends as `Authorization: Bearer <token>`: made for this
       run, and logged with the address, since the tools change the drawing. */
    get Token() { return this.token; }

    start(port) {
        this.token = Random.Bytes(16).ToHex();
        const server = new McpServer({
            Name: "mcp-paint",
            Version: Application.Version,
            Token: this.token,
            Instructions:
                "This is a paint canvas of points, lines, arrows and text. " +
                "Send a whole drawing with draw_batch: coordinates are canvas " +
                "pixels and colours are CSS. Use text for labels; arrows for " +
                "a direction or a door. canvas_view shows you the result; " +
                "draw_clear empties it, canvas_state answers what is there, " +
                "and draw_export writes a PNG."
        });

        server.Tool("canvas_state", "The canvas size and every figure on it",
                    McpSchema({}), () => this.state(),
                    { Title: "What is on the canvas", ReadOnly: true, OpenWorld: false });

        server.Tool("canvas_view", "The canvas as a picture, exactly as the " +
                    "window shows it: look at it after a draw_batch.",
                    McpSchema({}), () => this.view(),
                    { Title: "Look at the canvas", ReadOnly: true, OpenWorld: false });

        server.Tool("draw_batch", "Draws a whole list of figures at once: " +
                    "each item is a point, line, arrow or text. Every item is " +
                    "validated before any of them lands, and the canvas is " +
                    "saved and repainted once.",
                    McpSchema({
                        items: {
                            type: "array",
                            description: "The figures, painted in order.",
                            items: FIGURE
                        }
                    }, ["items"]),
                    (args) => this.batch(args),
                    { Title: "Draw figures", Destructive: false, OpenWorld: false });

        server.Tool("draw_clear", "Empties the canvas and saves that.",
                    McpSchema({}), () => this.clear(),
                    { Title: "Clear the canvas", Destructive: true, Idempotent: true,
                      OpenWorld: false });

        server.Tool("draw_export", "Writes the canvas as a PNG and answers " +
                    "the path. Without one, paint.png in the application's " +
                    "data directory.",
                    McpSchema({
                        path: McpText("Optional: where the PNG goes.")
                    }), (args) => this.exportPng(args),
                    { Title: "Export a PNG", Destructive: true, Idempotent: true,
                      OpenWorld: false });

        this.server = server;
        this.port   = String(port);
        this.url    = server.Start(port);
        return this.url;
    }

    stop() {
        if (this.server) this.server.Stop();
        this.server = null;
        this.url = "";
    }

    /* ------------------------------------------------------------- the tools */

    state() {
        return {
            Canvas: {
                Width: this.form.Canvas.Width,
                Height: this.form.Canvas.Height
            },
            Count: this.form.items.length,
            Items: this.form.items
        };
    }

    /* What the window shows, as the PNG `Capture` takes of the canvas: the
       agent sees its drawing rather than reading its own coordinates back. */
    view() {
        return ["The canvas, " + this.form.Canvas.Width + " by " +
                this.form.Canvas.Height + " pixels:",
                McpServer.Image(this.form.Canvas.Capture())];
    }

    clear() {
        this.form.clear();
        return { Cleared: true, Count: 0 };
    }

    batch(args) {
        const list = Array.isArray(args.items) ? args.items : [];
        if (!list.length)
            throw new Error("items is required: a list of figures");

        const figures = [];
        for (let i = 0; i < list.length; i++) {
            try { figures.push(this.figure(list[i])); }
            catch (e) { throw new Error(`items[${i}]: ${e.message}`); }
        }

        this.form.add(figures);
        return {
            Added: figures.length,
            Count: this.form.items.length
        };
    }

    exportPng(args) {
        const given = typeof args.path === "string" ? args.path.trim() : "";
        const path  = Path.Absolute(given ||
            Path.Join(Application.DataDirectory, "paint.png"));
        const dir   = Path.Parent(path);
        if (!File.IsDir(dir)) Directory.Make(dir);

        this.form.Canvas.Save(path);
        return {
            Saved: path,
            Width: this.form.Canvas.Width,
            Height: this.form.Canvas.Height
        };
    }

    /* ------------------------------------------------------------ validation */

    figure(one) {
        if (!one || typeof one !== "object")
            throw new Error("a figure is a JSON object");

        const kind  = typeof one.kind === "string" ? one.kind.toLowerCase() : "";
        const color = typeof one.color === "string" && one.color.trim()
            ? one.color.trim() : "#1f2937";

        if (kind === "point") {
            return {
                Kind: "point",
                X: number(one.x, "x"), Y: number(one.y, "y"),
                Color: color,
                Size: clamp(optional(one.size, 8, "size"), 2, 60)
            };
        }
        if (kind === "line" || kind === "arrow") {
            return {
                Kind: kind,
                X1: number(one.x1, "x1"), Y1: number(one.y1, "y1"),
                X2: number(one.x2, "x2"), Y2: number(one.y2, "y2"),
                Color: color,
                Width: clamp(optional(one.width, 2, "width"), 1, 20)
            };
        }
        if (kind === "text") {
            const text = typeof one.text === "string" ? one.text : "";
            if (!text) throw new Error("text is required");
            if (text.length > 200) throw new Error("text is longer than 200 characters");
            return {
                Kind: "text",
                X: number(one.x, "x"), Y: number(one.y, "y"),
                Text: text, Color: color,
                Size: clamp(optional(one.size, 16, "size"), 6, 96)
            };
        }
        throw new Error(`kind is ${KIND.join(", ")}, not "${one.kind}"`);
    }
}

function number(value, what) {
    const n = Number(value);
    if (!Number.isFinite(n)) throw new Error(`${what} must be a number`);
    if (n < -10000 || n > 10000) throw new Error(`${what} is outside the canvas`);
    return n;
}

function optional(value, fallback, what) {
    return value === undefined || value === null || value === ""
        ? fallback : number(value, what);
}

function clamp(value, low, high) {
    return value < low ? low : (value > high ? high : value);
}
