/*
 * A desk clock: a round face on the desktop and nothing else -- no title bar,
 * no frame, no square of window around the circle -- and the time in other
 * cities too.
 *
 * Three declarations in the `.form` make that window, and none of them is code:
 *
 *   - `Decorated: false` -- the desktop draws no title bar and no frame;
 *   - `Background: "rgba(0,0,0,0)"` -- the window paints nothing of its own, so
 *     on a compositing desktop what is not the face is the desktop;
 *   - `DragToMove: true` -- with no title bar there is nothing to grab, so a
 *     press dragged anywhere on the face moves the window. A press that does
 *     not move is still a click.
 *
 * What is left is the drawing, which is a `DrawingArea` and its `Draw`, and a
 * `Timer` that asks for it again once a second. The time is read *in* `Draw`
 * and not kept by the timer: a tick that arrives late only repaints late, and
 * the hands are never wrong -- the same separation `examples/stopwatch` is
 * about.
 *
 * ## Other cities
 *
 * A click, or ← and →, turns the face to the next city on its list, and the
 * right button's menu chooses the list (`CitiesForm`). The cities are IANA
 * time zones, and **the arithmetic is `Zone`'s, never this file's**: what the
 * clock in Tokyo reads at this instant is `Zone.Time(id, now)`, its offset
 * from Greenwich `Zone.At(id, now).Offset`, the date there `Zone.Day(id, now)`
 * -- which is how *tomorrow* gets written under Auckland's hands -- and when
 * its clocks next go forward or back is `Zone.Next(id, now)`. An offset
 * typed into a table by hand is right until the next government changes it;
 * the database is updated with the system.
 *
 * Local time is the empty id: the machine's own, `Zone.Local`. The list is
 * kept in `Settings`.
 *
 * Escape or `q` closes it, since there is no close button either.
 *
 *   bintana examples/clock
 *   bintana examples/clock --selftest
 */
"use strict";

class ClockForm extends Form {

    Form_Open() {
        this.test  = Application.Arguments.includes("--selftest");
        this.zones = this.test ? [""] : Settings.Get("zones", ["", "Europe/Madrid", "Asia/Tokyo"]);
        this.at    = 0;
        this.tick  = Timer.Every(1000, () => Face.Redraw());
        if (this.test) Timer.After(0, () => this.selfTest());
    }

    Form_Close() {
        this.tick.Enabled = false;
    }

    Form_KeyPress(key) {
        if (key === "Escape" || key === "q") {
            this.Close();
            return true;
        }
        if (key === "Right" || key === "Left") {
            this.turn(key === "Right" ? 1 : -1);
            return true;
        }
        return false;
    }

    /* A press that did not move the window is a click: the next city. */
    Face_MouseUp(x, y, button) {
        if (button === 1) this.turn(1);
    }

    MnuNext_Click()   { this.turn(1); }
    MnuCities_Click() {
        CitiesForm.Ask(this.zones, (list) => {
            this.zones = list;
            this.at = 0;
            if (!this.test) Settings.Set("zones", list);
            Face.Redraw();
        });
    }
    MnuQuit_Click() { this.Close(); }

    turn(by) {
        this.at = (this.at + by + this.zones.length) % this.zones.length;
        Face.Redraw();
    }

    /* --- what the face says ------------------------------------------------ */

    /* `America/Argentina/Buenos_Aires` is Buenos Aires: the last part, with
     * the underscores the database uses for spaces. */
    static city(id) {
        const parts = id.split("/");
        return parts[parts.length - 1].split("_").join(" ");
    }

    /*
     * Everything the face shows for zone `id` ("" for here) at the instant
     * `when`, worked out by `Zone`: the time, the city, `+9` or `+5:45`, the
     * day there against the day here, and the next change of the clocks.
     */
    static reading(id, when) {
        const zone  = id || Zone.Local;
        const at    = Zone.At(zone, when);
        const hours = Math.trunc(Math.abs(at.Offset) / 60), mins = Math.abs(at.Offset) % 60;
        const sign  = at.Offset < 0 ? "−" : "+";
        const day   = Zone.Day(zone, when), here = Zone.Day(Zone.Local, when);
        const next  = Zone.Next(zone, when);

        return {
            Time:   Zone.Time(zone, when),
            City:   id ? ClockForm.city(id) : Locale.Text("here"),
            Offset: `UTC${sign}${hours}${mins ? `:${String(mins).padStart(2, "0")}` : ""}`,
            Day:    day === here ? "" : day > here ? Locale.Text("tomorrow") : Locale.Text("yesterday"),
            Next:   next ? Locale.Text("clocks change {0}", Locale.Date(Zone.Day(zone, next.When))) : "",
            Dst:    at.Dst,
        };
    }

    Face_Draw(p, width, height) {
        const now = new Date();
        const r0  = ClockForm.reading(this.zones[this.at], now);
        const [h, m, s] = r0.Time.split(":").map(Number);

        const x = width / 2, y = height / 2;
        const r = Math.min(width, height) / 2 - 10;

        /* The face, and its rim. `Fill` and `Stroke` both use the path up, so
         * the circle is laid down once for each. */
        p.Color = "rgba(26,26,26,0.85)";
        p.Arc(x, y, r, 0, 360);
        p.Fill();
        p.Color = "rgba(255,255,255,0.9)";
        p.LineWidth = 4;
        p.Arc(x, y, r, 0, 360);
        p.Stroke();

        /* What city it is, and how it stands to here -- above and below the
         * centre, where no hand rests for long. */
        p.Color = "rgba(255,255,255,0.9)";
        p.Font = "Sans Bold 12";
        p.Text(r0.City, x - r, y - r * 0.45, { Width: 2 * r, Align: "Center" });
        p.Color = "rgba(255,255,255,0.6)";
        p.Font = "Sans 9";
        const under = [r0.Offset + (r0.Dst ? Locale.Text(" summer") : ""), r0.Day]
            .filter((t) => t).join(" · ");
        p.Text(under, x - r, y + r * 0.3, { Width: 2 * r, Align: "Center" });
        if (r0.Next) p.Text(r0.Next, x - r, y + r * 0.42, { Width: 2 * r, Align: "Center" });

        /* A hand at `degrees` clockwise from twelve, `length` of the radius. */
        const hand = (degrees, length, thickness, colour) => {
            const a = (degrees - 90) * Math.PI / 180;
            p.Color = colour;
            p.LineWidth = thickness;
            p.MoveTo(x, y);
            p.LineTo(x + r * length * Math.cos(a), y + r * length * Math.sin(a));
            p.Stroke();
        };

        p.LineCap = "Round";
        hand((h % 12 + m / 60) * 30, 0.5, 6, "white");
        hand((m + s / 60) * 6, 0.75, 4, "rgb(204,204,204)");
        p.LineCap = "Butt";
        hand(s * 6, 0.85, 2, "rgb(255,51,51)");

        p.Color = "white";
        p.Arc(x, y, 5, 0, 360);
        p.Fill();
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * Fixed instants, so the answers are the database's and not the day's:
     * noon in Greenwich on 15 January 2026 is nine in the evening in Tokyo,
     * seven in the morning in New York, a quarter to six in Kathmandu and
     * already the next day in Auckland at one in the morning. Then the face:
     * a city chosen is the city drawn (`Dump` reads the last frame).
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`clock: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const done = () => {
            Console.WriteLine(wrong.length ? `clock: wrong: ${wrong.join("; ")}` : "clock: ok");
            Application.Quit(wrong.length ? 1 : 0);
        };
        if (!Zone.Directory) {
            Console.WriteLine("clock: ok (no time zone database here; nothing to check)");
            Application.Quit(0);
            return;
        }

        const noon = Date.UTC(2026, 0, 15, 12, 0, 0);
        const tokyo = ClockForm.reading("Asia/Tokyo", noon);
        check(`Tokyo reads 21:00 (${tokyo.Time})`, tokyo.Time === "21:00:00" && tokyo.Offset === "UTC+9");
        const ny = ClockForm.reading("America/New_York", noon);
        check(`New York reads 07:00, five behind (${ny.Time} ${ny.Offset})`,
              ny.Time === "07:00:00" && ny.Offset === "UTC−5" && !ny.Dst);
        check("and its clocks go forward on 8 March",
              Zone.Next("America/New_York", noon).When.getTime() === Date.UTC(2026, 2, 8, 7, 0, 0));
        const ktm = ClockForm.reading("Asia/Kathmandu", noon);
        check(`Kathmandu is quarter past the hour off (${ktm.Offset})`, ktm.Offset === "UTC+5:45" &&
                                                                       ktm.Time === "17:45:00");
        const akl = Zone.Day("Pacific/Auckland", noon);
        check(`Auckland is already the 16th (${akl})`, akl === "2026-01-16");
        check("Buenos Aires is a city of its name",
              ClockForm.city("America/Argentina/Buenos_Aires") === "Buenos Aires");

        this.zones = ["", "Asia/Tokyo"];
        this.Emit("KeyPress", "Right", false, false, false);
        check("→ turns to the next city", this.at === 1);
        const wait = (left) => {
            if (Face.Dump().includes("Tokyo") || left === 0) {
                check("and the face draws its name", Face.Dump().includes("Tokyo"));
                done();
            } else {
                Timer.After(100, () => wait(left - 1));
            }
        };
        Face.Redraw();
        wait(30);
    }
}
