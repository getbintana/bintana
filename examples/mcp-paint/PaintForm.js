/*
 * A canvas of points, lines, arrows and text -- and an MCP server so an agent
 * can draw on it.
 *
 *     ./build/bintana examples/mcp-paint --mcp 7333
 *
 * The agent sends a whole drawing in one `draw_batch`: a floor plan, a sketch,
 * a diagram with labels. The window is the answer, and the figures are saved
 * as `paint.json` in the application's data directory so a restart keeps them.
 * `draw_export` writes the same frame as a PNG.
 *
 * **Why this example.** A person asking for a technical plan is not asking to
 * drag thirty lines: the work is deciding *where* they go, which is what the
 * agent does best. One prompt and one batch beat drawing it by hand, and the
 * canvas shows the result as it arrives. It is also the smallest useful shape
 * MCP can take: a model of a few primitives, a renderer, and tools that are
 * the application's own.
 *
 * The renderer is a `Painter` in `Canvas_Draw`; there is no second drawing
 * engine and no image file involved unless `draw_export` is asked for one.
 */
"use strict";

/*
 * The port of `--mcp <port>`, `"0"` for a bare `--mcp` (the system picks one),
 * or `null` when the person did not ask: this example's own flag. The library
 * knows no command line -- when to listen is the application's decision.
 */
function mcpPort(args) {
    for (let i = 0; i < args.length; i++) {
        if (args[i] !== "--mcp") continue;
        const next = i + 1 < args.length ? String(args[i + 1]) : "";
        return next && !next.startsWith("--") ? next : "0";
    }
    return null;
}

class PaintForm extends Form {

    /* The drawing: `{ Kind, X, Y, ... }`, the shape `PaintMcp` validates and
     * `Canvas_Draw` renders. Nothing else is kept: the canvas is a view. */
    items = [];

    /* Where the figures live and the server, once `--mcp` started one. */
    file = "";
    mcp  = null;

    Form_Open() {
        this.file = Path.Join(Application.DataDirectory, "paint.json");

        try {
            if (File.Exists(this.file)) {
                const data = File.LoadJson(this.file);
                if (data && Array.isArray(data.Items)) this.items = data.Items;
            }
        } catch (e) {
            /* A drawing that cannot be read is an empty canvas, not a window
             * that refuses to open. */
            Logger.Error(`mcp-paint: ${e.message}`);
            this.items = [];
        }

        const port = mcpPort(Application.Arguments);
        if (port !== null) {
            try {
                this.mcp = new PaintMcp(this);
                this.mcp.start(port);
                Logger.Info(`MCP: ${this.mcp.Url}, Authorization: Bearer ${this.mcp.Token}`);
            } catch (e) {
                this.mcp = null;
                Logger.Error(`MCP: ${e.message}`);
            }
        }
        this.status();
    }

    Form_Close() {
        if (this.mcp) this.mcp.stop();
    }

    /* ------------------------------------------------------------- the model */

    status() {
        LblStatus.Text = this.mcp
            ? Locale.Text("MCP on port {0} · {1} figures", this.mcp.port, this.items.length)
            : Locale.Text("No MCP · {0} figures · start with --mcp <port>",
                          this.items.length);
    }

    save() {
        File.SaveJson(this.file, { Items: this.items });
    }

    add(list) {
        for (const one of list) this.items.push(one);
        this.save();
        Canvas.Redraw();
        this.status();
    }

    clear() {
        this.items = [];
        this.save();
        Canvas.Redraw();
        this.status();
    }

    BtnClear_Click() { this.clear(); }

    /* ------------------------------------------------------------ the canvas */

    /* One paper, then the figures. Each one is guarded: a colour the CSS
     * parser refuses, or a figure a hand-edited `paint.json` broke, leaves the
     * rest of the drawing alone. */
    Canvas_Draw(p, width, height) {
        p.Color = "#ffffff";
        p.Rectangle(0, 0, width, height);
        p.Fill();

        p.LineCap  = "Round";
        p.LineJoin = "Round";

        for (const item of this.items) {
            try { this.figure(p, item); }
            catch (e) { /* one bad figure is not the whole canvas */ }
        }
    }

    figure(p, item) {
        if (item.Kind === "point") {
            this.color(p, item.Color);
            p.Arc(item.X, item.Y, item.Size / 2, 0, 360);
            p.Fill();
            return;
        }
        if (item.Kind === "text") {
            this.color(p, item.Color);
            p.Font  = `Sans ${item.Size}`;
            p.Text(item.Text, item.X, item.Y);
            return;
        }

        /* line and arrow */
        this.color(p, item.Color);
        p.LineWidth = item.Width;
        p.MoveTo(item.X1, item.Y1);
        p.LineTo(item.X2, item.Y2);
        p.Stroke();
        if (item.Kind !== "arrow") return;

        const angle  = Math.atan2(item.Y2 - item.Y1, item.X2 - item.X1);
        const length = Math.max(10, item.Width * 4);
        const spread = Math.PI / 7;

        p.MoveTo(item.X2, item.Y2);
        p.LineTo(item.X2 - length * Math.cos(angle - spread),
                 item.Y2 - length * Math.sin(angle - spread));
        p.MoveTo(item.X2, item.Y2);
        p.LineTo(item.X2 - length * Math.cos(angle + spread),
                 item.Y2 - length * Math.sin(angle + spread));
        p.Stroke();
    }

    /* A colour the CSS parser refuses draws in the default ink, not nowhere:
       an agent's typo should not erase a wall. */
    color(p, value) {
        try { p.Color = value; }
        catch (e) { p.Color = "#1f2937"; }
    }
}
